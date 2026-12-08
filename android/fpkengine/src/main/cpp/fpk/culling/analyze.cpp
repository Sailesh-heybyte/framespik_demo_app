#include "cull.h"

#include "eyes.h"
#include "json_util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "exif_read.h"
#include "measure.h"
#include "open_image.h"

namespace fpk::cull {

namespace {

constexpr double SHARP_REFERENCE = 180.0;

double clip01(double value) { return std::max(0.0, std::min(1.0, value)); }

double unitSharp(double laplacian) { return clip01(laplacian / SHARP_REFERENCE); }

std::string fileNameOf(const std::string &path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

double fileMtime(const std::string &path) {
    std::error_code error;
    const auto stamp = std::filesystem::last_write_time(path, error);
    if (error) return 0.0;
    const auto delta = stamp - decltype(stamp)::clock::now();
    const auto system = std::chrono::system_clock::now() + std::chrono::duration_cast<std::chrono::system_clock::duration>(delta);
    return std::chrono::duration<double>(system.time_since_epoch()).count();
}

cv::Mat toRgb(const fpk::img::PilImage &image) {
    const std::vector<uint8_t> packed = image.packed();
    cv::Mat mat(image.height(), image.width(), CV_8UC3);
    if (!packed.empty()) std::memcpy(mat.data, packed.data(), std::min(packed.size(), static_cast<size_t>(mat.total() * mat.elemSize())));
    return mat;
}

bool hasFlag(const std::vector<std::string> &flags, const char *name) {
    return std::find(flags.begin(), flags.end(), name) != flags.end();
}

void addFlag(std::vector<std::string> &flags, const char *name) {
    if (!hasFlag(flags, name)) flags.push_back(name);
}

struct FaceBox {
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    std::vector<cv::Point2d> kps;
    double area() const { return std::max(0.0, x2 - x1) * std::max(0.0, y2 - y1); }
};

double numberAt(const Json &node, size_t index) {
    if (index >= node.a.size() || node.a[index].type != Json::Type::Number) return 0.0;
    return node.a[index].n;
}

std::vector<FaceBox> readFaces(const Json &doc, int width, int height) {
    double srcW = width;
    double srcH = height;
    if (const Json *wh = doc.find("WH"); wh && wh->type == Json::Type::Array && wh->a.size() >= 2) {
        if (wh->a[0].type == Json::Type::Number && wh->a[0].n > 1) srcW = wh->a[0].n;
        if (wh->a[1].type == Json::Type::Number && wh->a[1].n > 1) srcH = wh->a[1].n;
    }
    const double scaleX = srcW > 1 ? width / srcW : 1.0;
    const double scaleY = srcH > 1 ? height / srcH : 1.0;
    std::vector<FaceBox> faces;
    const Json *list = doc.find("faces");
    if (!list || list->type != Json::Type::Array) return faces;
    for (const Json &face : list->a) {
        if (face.type != Json::Type::Object) continue;
        FaceBox box;
        if (const Json *kps = face.find("landmarks5"); kps && kps->type == Json::Type::Array) {
            if (!kps->a.empty() && kps->a[0].type == Json::Type::Array) {
                for (const Json &point : kps->a) {
                    if (point.type == Json::Type::Array && point.a.size() >= 2) {
                        box.kps.emplace_back(numberAt(point, 0) * scaleX, numberAt(point, 1) * scaleY);
                    }
                }
            } else {
                for (size_t i = 0; i + 1 < kps->a.size(); i += 2) {
                    box.kps.emplace_back(numberAt(*kps, i) * scaleX, numberAt(*kps, i + 1) * scaleY);
                }
            }
        }
        if (const Json *pos = face.find("facePosition"); pos && pos->type == Json::Type::Array && pos->a.size() >= 3 &&
                                                           pos->a[0].type == Json::Type::Array && pos->a[2].type == Json::Type::Array) {
            box.x1 = numberAt(pos->a[0], 0) * scaleX;
            box.y1 = numberAt(pos->a[0], 1) * scaleY;
            box.x2 = numberAt(pos->a[2], 0) * scaleX;
            box.y2 = numberAt(pos->a[2], 1) * scaleY;
        } else if (box.kps.size() >= 2) {
            double minX = box.kps[0].x, maxX = minX, minY = box.kps[0].y, maxY = minY;
            for (const auto &point : box.kps) {
                minX = std::min(minX, point.x);
                maxX = std::max(maxX, point.x);
                minY = std::min(minY, point.y);
                maxY = std::max(maxY, point.y);
            }
            const double padX = (maxX - minX) * 0.45;
            const double padY = (maxY - minY) * 0.55;
            box.x1 = minX - padX;
            box.y1 = minY - padY;
            box.x2 = maxX + padX;
            box.y2 = maxY + padY;
        }
        box.x1 = std::max(0.0, std::min(box.x1, static_cast<double>(width)));
        box.x2 = std::max(0.0, std::min(box.x2, static_cast<double>(width)));
        box.y1 = std::max(0.0, std::min(box.y1, static_cast<double>(height)));
        box.y2 = std::max(0.0, std::min(box.y2, static_cast<double>(height)));
        if (box.x2 < box.x1) std::swap(box.x1, box.x2);
        if (box.y2 < box.y1) std::swap(box.y1, box.y2);
        if (box.area() < 20.0 * 20.0) continue;
        faces.push_back(std::move(box));
    }
    return faces;
}

double regionLaplacian(const cv::Mat &gray, cv::Rect rect) {
    rect &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (rect.width < 8 || rect.height < 8) return 0.0;
    const cv::Mat crop = gray(rect);
    cv::Scalar mean, sd;
    cv::meanStdDev(crop, mean, sd);
    if (sd[0] < 6.0) return 0.0;
    cv::Mat lap;
    cv::Laplacian(crop, lap, CV_64F);
    cv::meanStdDev(lap, mean, sd);
    return sd[0] * sd[0];
}

double redEyeScore(const cv::Mat &rgb, double cx, double cy, int radius) {
    const int x1 = std::max(0, static_cast<int>(cx - radius));
    const int y1 = std::max(0, static_cast<int>(cy - radius));
    const int x2 = std::min(rgb.cols, static_cast<int>(cx + radius));
    const int y2 = std::min(rgb.rows, static_cast<int>(cy + radius));
    if (x2 - x1 < 2 || y2 - y1 < 2) return 0.0;
    const cv::Mat patch = rgb(cv::Rect(x1, y1, x2 - x1, y2 - y1));
    double pupilSum = 0.0;
    double surroundSum = 0.0;
    int pupilCount = 0;
    int surroundCount = 0;
    for (int y = 0; y < patch.rows; ++y) {
        const uint8_t *row = patch.ptr<uint8_t>(y);
        for (int x = 0; x < patch.cols; ++x) {
            const double r = row[x * 3];
            const double g = row[x * 3 + 1];
            const double b = row[x * 3 + 2];
            const double excess = r - std::max(g, b);
            const bool pupil = r > 150 && r > g * 1.65 && r > b * 1.65 && g < 90 && b < 90;
            if (pupil) {
                pupilSum += excess;
                ++pupilCount;
            } else {
                surroundSum += excess;
                ++surroundCount;
            }
        }
    }
    if (pupilCount < 4) return 0.0;
    const double surround = surroundCount ? surroundSum / surroundCount : 0.0;
    if (pupilSum / pupilCount < surround + 45.0) return 0.0;
    return static_cast<double>(pupilCount) / static_cast<double>(patch.rows * patch.cols);
}

double halfLaplacian(const fpk::img::GrayU8 &gray) {
    if (gray.width < 16 || gray.height < 16) return 0.0;
    fpk::img::GrayU8 half;
    half.width = gray.width / 2;
    half.height = gray.height / 2;
    half.pixels.reserve(static_cast<size_t>(half.width * half.height));
    for (int y = 0; y < half.height; ++y) {
        const uint8_t *row = gray.pixels.data() + static_cast<size_t>(y * 2) * gray.width;
        for (int x = 0; x < half.width; ++x) half.pixels.push_back(row[x * 2]);
    }
    return fpk::img::laplacianVar(half);
}

bool motionBlur(const cv::Mat &gray, double laplacian) {
    if (laplacian >= 18 || gray.total() < 400) return false;
    cv::Mat gx, gy;
    cv::Sobel(gray, gx, CV_32F, 1, 0, 3);
    cv::Sobel(gray, gy, CV_32F, 0, 1, 3);
    const cv::Mat absX = cv::abs(gx);
    const cv::Mat absY = cv::abs(gy);
    const double meanX = cv::mean(absX)[0];
    const double meanY = cv::mean(absY)[0];
    const double aniso = std::max(meanX, meanY) / (std::min(meanX, meanY) + 1e-6);
    return aniso >= 2.4;
}

std::string failedRecord(const std::string &path, bool analysisFailed) {
    std::ostringstream json;
    json << "{\"stage\":\"4.2\",\"fileName\":" << quote(fileNameOf(path));
    json << ",\"decodeFailed\":" << (analysisFailed ? "false" : "true");
    json << ",\"analysisFailed\":" << (analysisFailed ? "true" : "false");
    json << ",\"width\":0,\"height\":0,\"laplacian\":0,\"lumaMean\":0,\"lumaStd\":0";
    json << ",\"capturedAt\":null,\"capturedAtMicros\":null,\"mtimeSec\":" << num(fileMtime(path));
    json << ",\"ahash\":\"0\",\"dhash\":\"0\",\"faceCount\":0,\"primaryFaceCount\":0";
    json << ",\"eyesOpenWeighted\":0.7,\"mainEyesOpen\":0.7,\"lookingStraight\":0.7,\"mouthClosed\":0.7";
    json << ",\"subjectSharp\":0,\"groupEyesOpenRate\":1,\"closedPrimaryCount\":0,\"standingClosedCount\":0";
    json << ",\"colorRich\":0,\"flags\":[" << (analysisFailed ? "" : "\"decodeFail\"") << "]}";
    return json.str();
}

std::string flagsJson(const std::vector<std::string> &flags) {
    std::ostringstream out;
    out << '[';
    for (size_t i = 0; i < flags.size(); ++i) out << (i ? "," : "") << quote(flags[i]);
    out << ']';
    return out.str();
}

}  // namespace

std::string analyzePhoto(const std::string &path, const std::string &facesJson) {
    fpk::img::PilImage rgb;
    try {
        rgb = fpk::img::decodeThumb(path);
    } catch (const std::exception &) {
        return failedRecord(path, false);
    }
    if (rgb.empty()) return failedRecord(path, false);
    try {
        const fpk::img::GrayU8 gray = fpk::img::grayU8(rgb);
        const double laplacian = fpk::img::laplacianVar(gray);
        const auto luma = fpk::img::lumaStats(gray);
        const fpk::img::ExifFields exif = fpk::img::readExif(path);
        const cv::Mat mat = toRgb(rgb);
        cv::Mat grayMat;
        cv::cvtColor(mat, grayMat, cv::COLOR_RGB2GRAY);

        Json facesDoc;
        if (!facesJson.empty() && facesJson != "{}") {
            try {
                facesDoc = parseJson(facesJson);
            } catch (const std::exception &) {
                facesDoc = Json{};
            }
        }
        std::vector<FaceBox> faces = readFaces(facesDoc, mat.cols, mat.rows);
        std::sort(faces.begin(), faces.end(), [](const FaceBox &left, const FaceBox &right) { return left.area() > right.area(); });

        double subjectSharp = unitSharp(laplacian);
        double eyesWeighted = 0.7;
        double mainEyes = 0.7;
        double looking = 0.7;
        double groupOpen = 1.0;
        int closedPrimary = 0;
        int standingClosed = 0;
        bool mainUncertain = false;
        std::vector<std::string> flags;

        if (!faces.empty()) {
            const double mainArea = faces.front().area();
            double eyeWeight = 0.0;
            double eyeSum = 0.0;
            double gazeWeight = 0.0;
            double gazeSum = 0.0;
            int primary = 0;
            int primaryOpen = 0;
            const cv::Rect mainRect(static_cast<int>(faces.front().x1), static_cast<int>(faces.front().y1),
                                    std::max(1, static_cast<int>(faces.front().x2 - faces.front().x1)),
                                    std::max(1, static_cast<int>(faces.front().y2 - faces.front().y1)));
            subjectSharp = unitSharp(regionLaplacian(grayMat, mainRect));
            for (size_t i = 0; i < faces.size(); ++i) {
                const FaceBox &face = faces[i];
                const bool isPrimary = face.area() >= 0.42 * mainArea;
                EyeScore eyes;
                if (face.kps.size() >= 2) eyes = measureEyes(mat, face.kps, face.x2 - face.x1, face.y2 - face.y1);
                const double area = std::max(face.area(), 1.0);
                eyeSum += eyes.eyesOpen * area;
                eyeWeight += area;
                if (eyes.hasGaze) {
                    gazeSum += eyes.gaze * area;
                    gazeWeight += area;
                }
                if (i == 0) {
                    mainEyes = eyes.eyesOpen;
                    mainUncertain = eyes.uncertain;
                    if (eyes.hasGaze) looking = eyes.gaze;
                }
                if (isPrimary) {
                    ++primary;
                    if (eyes.closed && !eyes.uncertain) ++closedPrimary;
                    else ++primaryOpen;
                    if (i > 0 && eyes.closed && !eyes.uncertain) ++standingClosed;
                }
                if (face.kps.size() >= 2) {
                    const double radius = std::max(6.0, cv::norm(face.kps[1] - face.kps[0]) * 0.18);
                    if (redEyeScore(mat, face.kps[0].x, face.kps[0].y, static_cast<int>(radius)) > 0.01) addFlag(flags, "redEye");
                    if (face.kps.size() > 1 && redEyeScore(mat, face.kps[1].x, face.kps[1].y, static_cast<int>(radius)) > 0.01) {
                        addFlag(flags, "redEye");
                    }
                }
            }
            if (eyeWeight > 0) eyesWeighted = eyeSum / eyeWeight;
            if (gazeWeight > 0) looking = gazeSum / gazeWeight;
            groupOpen = primary ? static_cast<double>(primaryOpen) / primary : 1.0;
            if (!mainUncertain && mainEyes < BLINK_ABS) addFlag(flags, "subjectBlink");
            if (!mainUncertain && looking < 0.28) addFlag(flags, "lookingAway");
            if (subjectSharp < 0.32) addFlag(flags, "softSubject");
        }

        int highlight = 0;
        int shadow = 0;
        for (uint8_t pixel : gray.pixels) {
            if (pixel > 248) ++highlight;
            if (pixel < 12) ++shadow;
        }
        const double highlightFrac = gray.pixels.empty() ? 0.0 : static_cast<double>(highlight) / gray.pixels.size();
        (void)shadow;
        if (luma.first < 26 && luma.second < 28) addFlag(flags, "tooDark");
        if (luma.first > 230 || highlightFrac > 0.22) addFlag(flags, "tooBright");
        if (laplacian < 8 && luma.second > 10 && subjectSharp < 0.28) addFlag(flags, "missedFocus");
        if (motionBlur(grayMat, laplacian)) addFlag(flags, "motionBlur");
        const double noise = halfLaplacian(gray);
        if (exif.iso && *exif.iso >= 2500 && noise > 80) addFlag(flags, "noisy");

        cv::Mat hsv;
        cv::cvtColor(mat, hsv, cv::COLOR_RGB2HSV);
        const double colorRich = cv::mean(hsv)[1] / 255.0;
        int primaryCount = 0;
        if (!faces.empty()) {
            const double mainArea = faces.front().area();
            for (const FaceBox &face : faces) {
                if (face.area() >= 0.42 * mainArea) ++primaryCount;
            }
        }
        std::ostringstream out;
        out << "{\"stage\":\"4.2\",\"fileName\":" << quote(fileNameOf(path));
        out << ",\"width\":" << mat.cols << ",\"height\":" << mat.rows;
        out << ",\"laplacian\":" << num(laplacian) << ",\"lumaMean\":" << num(luma.first) << ",\"lumaStd\":" << num(luma.second);
        out << ",\"capturedAt\":" << (exif.capturedAt ? quote(exif.capturedAt->iso()) : "null");
        out << ",\"capturedAtMicros\":" << (exif.capturedAt ? quote(i64(exif.capturedAt->ordinalMicros())) : "null");
        out << ",\"mtimeSec\":" << num(fileMtime(path));
        out << ",\"iso\":" << (exif.iso ? num(*exif.iso) : "null");
        out << ",\"exposureBias\":" << (exif.exposureBias ? num(*exif.exposureBias) : "null");
        out << ",\"exposureTime\":" << (exif.exposureTime ? num(*exif.exposureTime) : "null");
        out << ",\"fNumber\":" << (exif.fNumber ? num(*exif.fNumber) : "null");
        out << ",\"focalLength\":" << (exif.focalLength ? num(*exif.focalLength) : "null");
        out << ",\"ahash\":" << quote(u64(fpk::img::ahash64(gray)));
        out << ",\"dhash\":" << quote(u64(fpk::img::dhash64(gray)));
        out << ",\"faceCount\":" << faces.size();
        out << ",\"primaryFaceCount\":" << primaryCount;
        out << ",\"eyesOpenWeighted\":" << num(eyesWeighted);
        out << ",\"mainEyesOpen\":" << num(mainEyes);
        out << ",\"lookingStraight\":" << num(looking);
        out << ",\"mouthClosed\":0.7";
        out << ",\"subjectSharp\":" << num(subjectSharp);
        out << ",\"groupEyesOpenRate\":" << num(groupOpen);
        out << ",\"closedPrimaryCount\":" << closedPrimary;
        out << ",\"standingClosedCount\":" << standingClosed;
        out << ",\"colorRich\":" << num(colorRich);
        out << ",\"decodeFailed\":false,\"analysisFailed\":false";
        out << ",\"highlightFrac\":" << num(highlightFrac);
        out << ",\"noise\":" << num(noise);
        out << ",\"flags\":" << flagsJson(flags) << "}";
        return out.str();
    } catch (const std::exception &) {
        return failedRecord(path, true);
    }
}

}  // namespace fpk::cull
