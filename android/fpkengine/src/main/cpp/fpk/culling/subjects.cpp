#include "subjects.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

#include <opencv2/imgproc.hpp>

#include "measure.h"
#include "npy.h"
#include "open_image.h"

namespace fpk::cull {

namespace {

constexpr double MIN_FACE_PX = 36;
constexpr double MIN_FACE_AREA_FRAC = 0.002;
constexpr double MAX_FACE_AREA_FRAC = 0.45;
constexpr double CENTER_SIGMA = 0.22;
constexpr double OPEN_FLOOR = 0.38;
constexpr size_t MARK_FACE_CAP = 64;
constexpr double SHARP_REFERENCE = 180.0;
constexpr double FOCUS_PICK_RATIO = 3.0;
constexpr double FOCUS_PICK_MIN = 0.45;
constexpr double ALBUM_MIN_CONFIDENCE = 0.70;

double meanU8(const cv::Mat &gray) {
    const cv::Mat c = gray.isContinuous() ? gray : gray.clone();
    return img::numpyMeanU8(c.ptr<uint8_t>(), c.total() * c.channels());
}

double stdU8(const cv::Mat &gray) {
    const cv::Mat c = gray.isContinuous() ? gray : gray.clone();
    return img::numpyStdU8(c.ptr<uint8_t>(), c.total() * c.channels());
}

cv::Mat grayOf(const cv::Mat &rgbPatch) {
    cv::Mat gray;
    cv::cvtColor(rgbPatch, gray, cv::COLOR_RGB2GRAY);
    return gray;
}

// Mean of one channel of an HSV conversion (a strided view in numpy, same order).
double channelMean(const cv::Mat &rgbPatch, int conversion, int channel) {
    cv::Mat converted;
    cv::cvtColor(rgbPatch, converted, conversion);
    std::vector<cv::Mat> planes;
    cv::split(converted, planes);
    return meanU8(planes[channel]);
}

double eyeSpan(const faces::Kps &k) {
    // max(8.0, float(np.hypot(re[0] - le[0], re[1] - le[1]))): float32 throughout.
    return std::max(8.0, static_cast<double>(std::hypot(k[1].x - k[0].x, k[1].y - k[0].y)));
}

bool darkGlasses(const cv::Mat &rgb, const faces::Kps &k) {
    const double cx = (static_cast<double>(k[0].x) + k[1].x) * 0.5;
    const double cy = (static_cast<double>(k[0].y) + k[1].y) * 0.5;
    const double span = eyeSpan(k);
    auto meanLuma = [&](double yCenter, double halfHeight) {
        const int x1 = std::max(0, static_cast<int>(cx - span * 0.58));
        const int x2 = std::min(rgb.cols, static_cast<int>(cx + span * 0.58));
        const int y1 = std::max(0, static_cast<int>(yCenter - span * halfHeight));
        const int y2 = std::min(rgb.rows, static_cast<int>(yCenter + span * halfHeight));
        if (x2 <= x1 || y2 <= y1) return 0.0;
        return meanU8(grayOf(rgb(cv::Rect(x1, y1, x2 - x1, y2 - y1))));
    };
    const double eyes = meanLuma(cy, 0.24);
    const double upperCheeks = meanLuma(cy + 0.62 * span, 0.18);
    return eyes < 85.0 && upperCheeks > 45.0 && eyes < 0.74 * upperCheeks;
}

double eyeBandLuma(const cv::Mat &rgb, const faces::Kps &k) {
    const double cx = (static_cast<double>(k[0].x) + k[1].x) * 0.5;
    const double cy = (static_cast<double>(k[0].y) + k[1].y) * 0.5;
    const double span = eyeSpan(k);
    const int x1 = std::max(0, static_cast<int>(cx - span * 0.55));
    const int y1 = std::max(0, static_cast<int>(cy - span * 0.28));
    const int x2 = std::min(rgb.cols, static_cast<int>(cx + span * 0.55));
    const int y2 = std::min(rgb.rows, static_cast<int>(cy + span * 0.28));
    if (x2 <= x1 || y2 <= y1) return 0.0;
    return meanU8(grayOf(rgb(cv::Rect(x1, y1, x2 - x1, y2 - y1))));
}

double lookingScore(const faces::Kps &k, std::optional<double> irisGazeValue) {
    const double eyeDx = static_cast<double>(k[1].x - k[0].x);
    const double eyeDy = static_cast<double>(k[1].y - k[0].y);
    const double eyeDist = std::hypot(eyeDx, eyeDy);
    if (eyeDist < 1e-6) return 0.5;
    const double eyeCx = (static_cast<double>(k[0].x) + k[1].x) * 0.5;
    const double yaw = std::fabs(static_cast<double>(k[2].x) - eyeCx) / eyeDist;
    const double roll = std::fabs(eyeDy / (std::fabs(eyeDx) > 1e-6 ? eyeDx : 1e-6));
    const double yawOk = std::max(0.0, 1.0 - yaw / 0.28);
    const double rollOk = std::max(0.0, 1.0 - roll / 0.35);
    const double eyeCy = (static_cast<double>(k[0].y) + k[1].y) * 0.5;
    const double pitch = (static_cast<double>(k[2].y) - eyeCy) / eyeDist;
    const double pitchOk = std::max(0.0, 1.0 - std::fabs(pitch - 0.40) / 0.42);
    if (!irisGazeValue) {
        if (yaw >= 0.22) return npy::clip(0.40 - (yaw - 0.22), 0.12, 0.40);
        return 0.84;
    }
    const double gaze = *irisGazeValue;
    if (yaw >= 0.16 && gaze >= 0.62) return npy::clip(0.28 + 0.72 * gaze, 0.0, 1.0);
    return npy::clip(0.22 * yawOk + 0.10 * rollOk + 0.13 * pitchOk + 0.55 * gaze, 0.0, 1.0);
}

double mouthClosedScore(const cv::Mat &rgb, const faces::Kps &k, double fw, double fh) {
    const double mx = (static_cast<double>(k[3].x) + k[4].x) * 0.5;
    const double my = (static_cast<double>(k[3].y) + k[4].y) * 0.5;
    const double mouthW = std::fabs(static_cast<double>(k[4].x - k[3].x));
    const int radius = std::max(5, static_cast<int>(std::max(mouthW * 0.45, fh * 0.10)));
    const int x1 = std::max(0, static_cast<int>(mx - radius));
    const int y1 = std::max(0, static_cast<int>(my + radius * 0.15 - radius));
    const int x2 = std::min(rgb.cols, static_cast<int>(mx + radius));
    const int y2 = std::min(rgb.rows, static_cast<int>(my + radius * 0.15 + radius));
    if (x2 <= x1 || y2 <= y1) return 0.6;
    const cv::Mat gray = grayOf(rgb(cv::Rect(x1, y1, x2 - x1, y2 - y1)));
    const double contrast = stdU8(gray);
    const double mean = meanU8(gray);
    const double wide = mouthW / std::max(fw, 1.0);
    const bool smile = wide > 0.42 && mean > 90;
    const bool talking = contrast > 28 && mean < 95 && !smile;
    if (talking) return 0.15;
    if (smile) return 0.75;
    return 0.9;
}

double colorRich(const cv::Mat &rgb) {
    const double sat = channelMean(rgb, cv::COLOR_RGB2HSV, 1) / 255.0;
    return npy::clip((sat - 0.12) / 0.45, 0.0, 1.0);
}

std::optional<Face> measureFace(const cv::Mat &rgb, const faces::Detection &box, const std::vector<float> &embedding,
                                const std::vector<cv::Point2f> *outline) {
    const int h = rgb.rows, w = rgb.cols;
    const double x1 = box.x1, y1 = box.y1, x2 = box.x2, y2 = box.y2;
    const double fw = x2 - x1, fh = y2 - y1;
    if (fw < 8 || fh < 8) return std::nullopt;
    const faces::Kps &points = box.kps;
    const int ix1 = std::max(0, static_cast<int>(x1));
    const int iy1 = std::max(0, static_cast<int>(y1));
    const int ix2 = std::min(w, static_cast<int>(x2));
    const int iy2 = std::min(h, static_cast<int>(y2));
    if (ix2 <= ix1 || iy2 <= iy1) return std::nullopt;
    const cv::Mat crop = rgb(cv::Rect(ix1, iy1, ix2 - ix1, iy2 - iy1));
    const cv::Mat gray = grayOf(crop);
    img::GrayU8 g{gray.cols, gray.rows, std::vector<uint8_t>(gray.datastart, gray.dataend)};
    Face face;
    face.sharpRaw = img::laplacianVar(g);
    face.glasses = darkGlasses(rgb, points);
    face.profile = !faces::faceTopologyOk(points);
    std::optional<double> gaze;
    if (outline) {
        const LidReading lids = measureLids(rgb, *outline, points, fw, fh, face.glasses, face.profile);
        face.eyesOpen = lids.eyesOpen;
        face.eyeClosed = lids.closed;
        face.eyeUncertain = lids.uncertain;
        face.eyeSignals = lids.signals;
        gaze = lids.gaze;
        face.eyesExcused = lids.excused;
        face.lidOpen = lids.lidOpen;
        face.pitch = lids.pitch;
        face.mouthOpen = lids.mouthOpen;
    } else {
        // eyes_open_from_landmarks (no 106-point model). The desktop ships the landmark
        // model, so culling never reaches this; until the older eye reader is ported the
        // face counts as unreadable, which is what that reader returns for small or dark faces.
        face.eyesOpen = 0.62;
        face.eyeUncertain = true;
    }
    face.cx = ((x1 + x2) * 0.5) / w;
    face.cy = ((y1 + y2) * 0.5) / h;
    face.nx1 = x1 / w;
    face.ny1 = y1 / h;
    face.nx2 = x2 / w;
    face.ny2 = y2 / h;
    const float fwF = static_cast<float>(w), fhF = static_cast<float>(h);
    for (const auto &p : points) face.kpsN.emplace_back(p.x / fwF, p.y / fhF);
    face.area = fw * fh;
    face.minDim = std::min(fw, fh);
    face.embedding = embedding;
    face.looking = lookingScore(points, gaze);
    face.yaw = faceYaw(points);
    face.mouthClosed = mouthClosedScore(rgb, points, fw, fh);
    face.sharp = unitSharp(face.sharpRaw);
    face.eyeBandMean = eyeBandLuma(rgb, points);
    face.colorSat = channelMean(crop, cv::COLOR_RGB2HSV, 1) / 255.0;
    return face;
}

cv::Mat toBgr(const cv::Mat &rgb) {
    cv::Mat bgr;
    cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
    return bgr;
}

std::vector<Face> albumMarkFaces(const cv::Mat &image, const faces::FaceModels &models) {
    std::vector<Face> out;
    if (image.empty()) return out;
    const cv::Mat bgr = toBgr(image);
    std::vector<faces::Detection> boxes;
    try {
        boxes = models.detect(bgr, ALBUM_MIN_CONFIDENCE, true);
    } catch (const std::exception &) {
        return out;
    }
    if (boxes.size() > MARK_FACE_CAP) boxes.resize(MARK_FACE_CAP);
    std::optional<std::vector<std::vector<cv::Point2f>>> outlines;
    try {
        outlines = models.landmarks106(bgr, boxes);
    } catch (const std::exception &) {
        outlines = std::nullopt;
    }
    std::vector<faces::Kps> kept;
    for (size_t i = 0; i < boxes.size(); ++i) {
        const std::vector<cv::Point2f> *outline = outlines ? &(*outlines)[i] : nullptr;
        auto face = measureFace(image, boxes[i], {}, outline);
        if (!face) continue;
        out.push_back(std::move(*face));
        kept.push_back(boxes[i].kps);
    }
    std::vector<std::vector<float>> vecs;
    try {
        vecs = models.embed(bgr, kept);
    } catch (const std::exception &) {
        vecs.assign(kept.size(), {});
    }
    for (size_t i = 0; i < out.size() && i < vecs.size(); ++i) {
        if (!vecs[i].empty()) out[i].embedding = vecs[i];
    }
    return out;
}

std::vector<Face> detectFacesOnThumb(const cv::Mat &rgb, const faces::FaceModels &models) {
    std::vector<Face> out;
    std::vector<std::pair<faces::Detection, std::vector<float>>> found;
    try {
        found = models.scrfdArcface(toBgr(rgb), ALBUM_MIN_CONFIDENCE);
    } catch (const std::exception &) {
        return out;
    }
    for (const auto &[box, vec] : found) {
        if (auto face = measureFace(rgb, box, vec, nullptr)) out.push_back(std::move(*face));
    }
    return out;
}

cv::Mat albumDetectImage(const cv::Mat &rgb, const std::string &sourcePath) {
    if (sourcePath.empty()) return rgb;
    try {
        img::PilImage image = img::openRgb(sourcePath);
        image.thumbnail(DETECT_EDGE, DETECT_EDGE, img::Filter::Bilinear);
        const auto packed = image.packed();
        cv::Mat full(image.height(), image.width(), CV_8UC3);
        std::memcpy(full.data, packed.data(), packed.size());
        return full;
    } catch (const std::exception &) {
        return rgb;
    }
}

double frameShare(const Face &f) { return std::max(0.0, f.nx2 - f.nx1) * std::max(0.0, f.ny2 - f.ny1); }

double subjectness(const Face &f, double medianArea) {
    const double centerX = std::max(0.0, 1.0 - std::fabs(f.cx - 0.50) / 0.48);
    const double seated = (0.46 <= f.cy && f.cy <= 0.80) ? 1.18 : 1.0;
    const double size = npy::clip(f.area / std::max(medianArea, 1.0), 0.4, 2.2);
    const double sat = f.colorSat != 0.0 ? f.colorSat : 0.35;  // face.get('colorSat') or 0.35
    const double jewelry = 1.0 + 0.50 * sat;
    const double brideZone = (0.48 <= f.cx && f.cx <= 0.70) ? 1.14 : 1.0;
    return size * (0.30 + 0.70 * centerX) * seated * jewelry * brideZone;
}

int focusedFace(const std::vector<Face> &faces) {
    const double left = faces[0].sharpRaw, right = faces[1].sharpRaw;
    if (left <= 0.0 || right <= 0.0) return -1;
    if (left >= FOCUS_PICK_RATIO * right && unitSharp(left) >= FOCUS_PICK_MIN) return 0;
    if (right >= FOCUS_PICK_RATIO * left && unitSharp(right) >= FOCUS_PICK_MIN) return 1;
    return -1;
}

int pickMainFace(const std::vector<Face> &sized) {
    if (sized.size() == 1) return 0;
    const Face &first = sized[0], &second = sized[1];
    const double firstArea = first.area != 0.0 ? first.area : 1.0;
    if (second.area < 0.42 * firstArea) return 0;
    const int focused = focusedFace(sized);
    if (focused >= 0) return focused;
    if (second.subjectness < 0.88 * first.subjectness) return 0;
    auto rank = [](const Face &f) {
        return std::make_tuple(f.eyeUncertain ? 0 : 1, 0.55 * f.eyesOpen + 0.45 * f.looking, f.subjectness);
    };
    // max() keeps the first of equals.
    return rank(second) > rank(first) ? 1 : 0;
}

bool faceBurned(const cv::Mat &rgb, const Face &f) {
    const int h = rgb.rows, w = rgb.cols;
    const int x1 = std::max(0, static_cast<int>((f.nx1 != 0.0 ? f.nx1 : 0.0) * w));
    const int y1 = std::max(0, static_cast<int>((f.ny1 != 0.0 ? f.ny1 : 0.0) * h));
    const int x2 = std::min(w, static_cast<int>((f.nx2 != 0.0 ? f.nx2 : 1.0) * w));
    const int y2 = std::min(h, static_cast<int>((f.ny2 != 0.0 ? f.ny2 : 1.0) * h));
    if (x2 <= x1 || y2 <= y1) return false;
    const cv::Mat gray = grayOf(rgb(cv::Rect(x1, y1, x2 - x1, y2 - y1)));
    if (!(meanU8(gray) > 190.0)) return false;
    size_t bright = 0;
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x) bright += gray.at<uint8_t>(y, x) > 248;
    return static_cast<double>(bright) / static_cast<double>(gray.total()) > 0.18;
}

bool groupPrayer(const std::vector<const Face *> &primaries, int closedPrimaries, double mainLook) {
    if (primaries.size() < 3 || closedPrimaries < 2) return false;
    if (mainLook >= 0.45) return false;
    std::vector<double> looks;
    for (const Face *f : primaries)
        if (!f->eyeUncertain) looks.push_back(f->looking);
    if (looks.empty() || closedPrimaries < 0.6 * static_cast<double>(looks.size())) return false;
    std::sort(looks.begin(), looks.end());
    const size_t n = looks.size();
    const double median = n % 2 ? looks[n / 2] : (looks[n / 2 - 1] + looks[n / 2]) / 2.0;
    return median < 0.45;
}

double compositionScore(const Face *main, size_t faceCount) {
    if (!main) return 0.55;
    const double cx = main->cx != 0.0 ? main->cx : 0.5;
    const double cy = main->cy != 0.0 ? main->cy : 0.5;
    const double center = std::max(0.0, 1.0 - std::fabs(cx - 0.5) / 0.42);
    const double height = std::max(0.0, 1.0 - std::fabs(cy - 0.55) / 0.40);
    const double fill = std::min(1.0, main->area / 9000.0);
    const double crowd = std::min(1.0, static_cast<double>(faceCount) / 8.0);
    return 0.40 * center + 0.25 * height + 0.25 * fill + 0.10 * (1.0 - 0.4 * crowd);
}

}  // namespace

double unitSharp(double value) { return std::max(0.0, std::min(1.0, value / SHARP_REFERENCE)); }

double redEyeScore(const cv::Mat &rgb, double cx, double cy, int radius) {
    const int x1 = std::max(0, static_cast<int>(cx - radius));
    const int y1 = std::max(0, static_cast<int>(cy - radius));
    const int x2 = std::min(rgb.cols, static_cast<int>(cx + radius));
    const int y2 = std::min(rgb.rows, static_cast<int>(cy + radius));
    if (x2 <= x1 || y2 <= y1) return 0.0;
    std::vector<float> pupilExcess, surround;
    size_t total = 0, pupilCount = 0;
    for (int y = y1; y < y2; ++y) {
        for (int x = x1; x < x2; ++x) {
            const auto &px = rgb.at<cv::Vec3b>(y, x);
            const float r = px[0], g = px[1], b = px[2];
            const bool pupil = r > 150 && r > g * 1.65f && r > b * 1.65f && g < 90 && b < 90;
            const float excess = r - std::max(g, b);
            (pupil ? pupilExcess : surround).push_back(excess);
            pupilCount += pupil;
            ++total;
        }
    }
    if (pupilCount < 4) return 0.0;
    const double pupilMean = static_cast<double>(npy::meanF32(pupilExcess));
    const double surroundMedian = surround.empty() ? 0.0 : static_cast<double>(npy::medianF32(surround));
    if (pupilMean < surroundMedian + 45.0) return 0.0;
    return static_cast<double>(pupilCount) / static_cast<double>(total);
}

Subjects analyzeSubjects(const cv::Mat &rgb, const std::string &sourcePath, const cv::Mat &detect,
                         const faces::FaceModels &models) {
    Subjects out;
    if (rgb.empty()) return out;
    out.colorRich = colorRich(rgb);

    const cv::Mat image = !detect.empty() ? detect : albumDetectImage(rgb, sourcePath);
    std::vector<Face> markFaces = albumMarkFaces(image, models);
    std::vector<Face> found;
    if (!markFaces.empty()) {
        found = markFaces;
    } else {
        found = detectFacesOnThumb(rgb, models);
        // _refine_from_original runs only on a thumb under 1100 px; the cull thumb is 1400.
    }
    out.markFaces = markFaces;
    out.hasMarkFaces = !markFaces.empty();
    if (found.empty()) return out;

    std::vector<Face> sized;
    for (const auto &face : found) {
        if (face.minDim < MIN_FACE_PX) continue;
        const double share = frameShare(face);
        if (share < MIN_FACE_AREA_FRAC || share > MAX_FACE_AREA_FRAC) continue;
        sized.push_back(face);
    }
    if (sized.empty()) return out;

    std::vector<double> areas;
    for (const auto &f : sized) areas.push_back(f.area);
    std::sort(areas.begin(), areas.end());
    const size_t na = areas.size();
    const double medianArea = na % 2 ? areas[na / 2] : (areas[na / 2 - 1] + areas[na / 2]) / 2.0;
    for (auto &f : sized) {
        const double centerW = std::exp(-((f.cx - 0.5) * (f.cx - 0.5) + (f.cy - 0.58) * (f.cy - 0.58)) /
                                        (2 * CENTER_SIGMA * CENTER_SIGMA));
        const double sizeW = npy::clip(f.area / std::max(medianArea, 1.0), 0.45, 2.2);
        f.weight = std::pow(sizeW, 1.35) * (0.55 + 0.45 * centerW);
    }
    for (auto &f : sized) {
        f.clipped = f.nx1 < 0.01 || f.ny1 < 0.01 || f.nx2 > 0.99 || f.ny2 > 0.99;
        f.subjectness = subjectness(f, medianArea);
    }
    std::stable_sort(sized.begin(), sized.end(), [](const Face &a, const Face &b) { return a.subjectness > b.subjectness; });
    const int mainIndex = pickMainFace(sized);
    const Face &main = sized[mainIndex];

    for (int i = 0; i < static_cast<int>(sized.size()); ++i) {
        const Face &f = sized[i];
        if (i == mainIndex) continue;
        const double looking = f.looking != 0.0 ? f.looking : 0.5;
        if (f.cy < 0.42 && f.area >= 0.35 * medianArea && 0.08 <= f.cx && f.cx <= 0.92 && !f.clipped && looking >= 0.18)
            out.standing.push_back(i);
    }
    std::vector<const Face *> primaries = {&main};
    for (int i = 0; i < static_cast<int>(sized.size()) && primaries.size() < 5; ++i) {
        if (i != mainIndex && sized[i].area >= 0.35 * medianArea) primaries.push_back(&sized[i]);
    }

    auto weighted = [&](auto key) {
        if (primaries.size() > 1) {
            double sum = 0.0;
            for (size_t i = 1; i < primaries.size(); ++i) sum += key(*primaries[i]);
            const double other = sum / static_cast<double>(primaries.size() - 1);
            return 0.62 * key(main) + 0.38 * other;
        }
        return key(main);
    };
    const double eyes = weighted([](const Face &f) { return f.eyesOpen; });
    const double look = main.looking;
    const double mouth = main.mouthClosed;
    const double sharpRaw = weighted([](const Face &f) { return f.sharpRaw; });
    const double sharp = weighted([](const Face &f) { return f.sharp; });
    size_t openCount = 0;
    for (const auto &f : sized) openCount += f.eyesOpen >= OPEN_FLOOR;
    const double groupRate = static_cast<double>(openCount) / static_cast<double>(sized.size());
    int closedPrimaries = 0;
    for (const Face *f : primaries)
        if (!f->eyeUncertain && (f->eyeClosed || f->eyesOpen < BLINK_ABS + 0.08)) ++closedPrimaries;
    bool partnerOpen = false;
    for (const Face *f : primaries)
        if (f != &main && !f->eyeUncertain && f->eyesOpen >= OPEN_FLOOR) partnerOpen = true;
    const bool mainClosed = !main.eyeUncertain && (main.eyeClosed || main.eyesOpen < BLINK_ABS + 0.08);
    bool posedBlink = false;
    if (primaries.size() >= 2 && primaries.size() <= 5 && look >= 0.58) {
        for (const Face *f : primaries)
            if (f != &main && f->eyeClosed && !f->eyeUncertain) posedBlink = true;
    }

    std::vector<std::string> flags;
    if (main.looking < 0.58) flags.push_back("lookingAway");
    if (mainClosed && !partnerOpen) {
        if (look < 0.40 && primaries.size() <= 2 && main.eyesOpen < BLINK_ABS) {
            flags.push_back("prayerClosedEyes");
        } else if (groupPrayer(primaries, closedPrimaries, look)) {
            flags.push_back("prayerClosedEyes");
        } else {
            flags.push_back("subjectBlink");
        }
    } else if (posedBlink) {
        flags.push_back("subjectBlink");
    }
    double smileScore = 0.0;
    if (0.62 <= mouth && mouth <= 0.82) {
        flags.push_back("smile");
        smileScore = 0.85;
    }
    if (sharp < 0.30) flags.push_back("softSubject");
    double red = 0.0;
    for (size_t i = 0; i < primaries.size() && i < 2; ++i) {
        const Face *f = primaries[i];
        if (f->eyeUncertain || f->kpsN.size() < 2) continue;
        for (int e = 0; e < 2; ++e) {
            red = std::max(red, redEyeScore(rgb, static_cast<double>(f->kpsN[e].x) * rgb.cols,
                                            static_cast<double>(f->kpsN[e].y) * rgb.rows, 6));
        }
    }
    if (red > 0.34) flags.push_back("redEye");
    if (faceBurned(rgb, main)) flags.push_back("faceBurn");

    out.faceCount = static_cast<int>(sized.size());
    out.primaryFaceCount = static_cast<int>(primaries.size());
    out.eyesOpenWeighted = eyes;
    out.lookingStraight = look;
    out.mouthClosed = mouth;
    out.smileScore = smileScore;
    out.subjectSharp = sharp;
    out.subjectSharpRaw = sharpRaw;
    out.groupEyesOpenRate = groupRate;
    out.closedPrimaryCount = closedPrimaries;
    out.eyeBandMean = main.eyeBandMean;
    out.flags = flags;
    out.composeScore = compositionScore(&main, sized.size());
    out.faces = sized;
    out.mainIndex = mainIndex;
    return out;
}

}  // namespace fpk::cull
