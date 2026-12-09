#include "measure.h"

#include "adobe_tables.h"
#include "baseline.h"
#include "color.h"
#include "dcp.h"
#include "jpeg_file.h"
#include "npy.h"
#include "pending/color_spec_api.h"
#include "pending/pipeline_camera_api.h"
#include "pil_image.h"
#include "raw_decode.h"
#include "raw_file.h"
#include "tone.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace fpk::edit {

namespace {

const float kClipLow = static_cast<float>(2.0 / 255.0);
const float kClipHigh = static_cast<float>(252.0 / 255.0);
const float kPeakCap = static_cast<float>(0.995);

std::string fileName(const std::string &path) { return std::filesystem::path(path).filename().string(); }

std::optional<Matrix9> matrix9(const std::optional<cv::Mat> &matrix) {
    if (!matrix) return std::nullopt;
    const cv::Mat &m = *matrix;
    if (m.rows != 3 || m.cols != 3 || m.type() != CV_64F)
        throw std::runtime_error("NOT-PORTED: capture color matrix is not 3x3 float64");
    Matrix9 out{};
    for (int row = 0; row < 3; ++row) {
        const double *src = m.ptr<double>(row);
        for (int col = 0; col < 3; ++col) out[static_cast<std::size_t>(row * 3 + col)] = src[col];
    }
    return out;
}

void multiplyByTranspose(const cv::Mat &rgb, const Mat3 &matrix, cv::Mat &out, bool clip) {
    if (rgb.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: camera RGB is not CV_32FC3");
    out.create(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float r = in[x][0];
            const float g = in[x][1];
            const float b = in[x][2];
            for (int c = 0; c < 3; ++c) {
                float s = r * matrix.m[c * 3];
                s = s + g * matrix.m[c * 3 + 1];
                s = s + b * matrix.m[c * 3 + 2];
                if (clip) {
                    if (s < 0.f) s = 0.f;
                    else if (s > 1.f) s = 1.f;
                }
                dst[x][c] = s;
            }
        }
    }
}

float encodeSrgb64(double linear) {
    double x = linear;
    if (x < 0.0) x = 0.0;
    else if (x > 1.0) x = 1.0;
    double y;
    if (x <= 0.0031308) y = x * 12.92;
    else {
        const double powered = std::pow(x, 1.0 / 2.4);
        y = 1.055 * powered - 0.055;
    }
    return static_cast<float>(y);
}

template <class T>
std::vector<T> flatten(const cv::Mat &values) {
    if (values.depth() != cv::DataType<T>::depth)
        throw std::runtime_error("fit value dtype does not match");
    std::vector<T> out;
    out.reserve(static_cast<std::size_t>(values.rows) * static_cast<std::size_t>(values.cols) * values.channels());
    for (int y = 0; y < values.rows; ++y) {
        const T *row = values.ptr<T>(y);
        const int n = values.cols * values.channels();
        out.insert(out.end(), row, row + n);
    }
    return out;
}

int searchRight(const double *edges, int n, double x) {
    int lo = 0;
    int hi = n;
    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        if (edges[mid] <= x) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

std::vector<double> binEdges() {
    std::vector<float> encoded(static_cast<std::size_t>(measureBins + 1));
    const double step = 1.0 / static_cast<double>(measureBins);
    for (int i = 0; i < measureBins; ++i) encoded[static_cast<std::size_t>(i)] = static_cast<float>(static_cast<double>(i) * step);
    encoded.back() = 1.f;
    std::vector<float> decoded(encoded.size());
    srgbDecodeInto(encoded.data(), decoded.data(), encoded.size());
    std::vector<double> edges(decoded.size());
    for (std::size_t i = 0; i < decoded.size(); ++i) edges[i] = static_cast<double>(decoded[i]);
    return edges;
}

double runningMax(double running, double value) {
    if (std::isnan(running) || std::isnan(value)) return std::numeric_limits<double>::quiet_NaN();
    return value > running ? value : running;
}

template <class T>
void encodeColumn(const std::vector<T> &values, std::vector<float> &encoded) {
    encoded.resize(values.size());
    if constexpr (std::is_same_v<T, float>) {
        srgbEncodeInto(values.data(), encoded.data(), values.size());
    } else {
        for (std::size_t i = 0; i < values.size(); ++i) encoded[i] = encodeSrgb64(values[i]);
    }
}

}  // namespace

cv::Mat preCurve(const std::string &rawPath) {
    const RawCapture capture = decode(rawPath, measureEdge);
    const std::string cam = camera(rawPath);
    const std::optional<CameraProfile> profile = findProfile(cam, STANDARD_NAME, matrix9(capture.colorMatrix));
    const std::string who = cam.empty() ? fileName(rawPath) : cam;
    if (!profile) throw std::runtime_error("No Adobe Standard profile found for " + who + ".");
    if (profile->toneCurve) {
        throw std::runtime_error(profile->name +
                                 " carries its own tone curve; pick a camera whose Adobe Standard has none.");
    }
    Vec3d neutral{};
    neutral.v[0] = capture.asShotNeutral[0];
    neutral.v[1] = capture.asShotNeutral[1];
    neutral.v[2] = capture.asShotNeutral[2];
    const std::pair<double, double> white = temperatureForNeutral(*profile, neutral);
    const ColorTransform transform = colorTransform(*profile, white.first, white.second);
    cv::Mat prophoto;
    multiplyByTranspose(capture.cameraRgb, transform.cameraToProphoto, prophoto, true);
    if (transform.hueSatMap) prophoto = applyLookTableProphoto(prophoto, *transform.hueSatMap);
    const double stops = baselineExposure(rawPath, cam) + profile->baselineExposureOffset;
    prophoto = exposureGain(prophoto, stops);
    if (profile->lookTable) prophoto = applyLookTableProphoto(prophoto, *profile->lookTable);
    return prophoto;
}

cv::Mat lightroom(const std::string &exportPath, int width, int height) {
    if (!fpk::img::isJpegPath(exportPath)) {
        throw std::runtime_error(
            "NOT-PORTED: measure._lightroom opens non-JPEG with Pillow; phone imaging decodes JPEG only");
    }
    const std::vector<std::uint8_t> bytes = fpk::img::readFile(exportPath);
    const fpk::img::JpegInfo info = fpk::img::readJpegInfo(bytes.data(), bytes.size());
    fpk::img::PilImage decoded = fpk::img::decodeJpeg(bytes.data(), bytes.size(), info, 1);
    fpk::img::SrgbResult srgb = fpk::img::toSrgb(std::move(decoded), info.icc);
    fpk::img::PilImage resized = srgb.image.resize(width, height, fpk::img::Filter::Lanczos);
    if (resized.mode() != fpk::img::Mode::RGB)
        throw std::runtime_error("NOT-PORTED: Lightroom export did not become RGB");
    const std::vector<std::uint8_t> packed = resized.packed();
    const std::size_t expect = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u;
    if (packed.size() != expect) throw std::runtime_error("Lightroom export packed size does not match");
    cv::Mat out(height, width, CV_32FC3);
    for (int y = 0; y < height; ++y) {
        cv::Vec3f *row = out.ptr<cv::Vec3f>(y);
        const std::uint8_t *src = packed.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 3u;
        for (int x = 0; x < width; ++x) {
            row[x][0] = static_cast<float>(src[x * 3]) / 255.f;
            row[x][1] = static_cast<float>(src[x * 3 + 1]) / 255.f;
            row[x][2] = static_cast<float>(src[x * 3 + 2]) / 255.f;
        }
    }
    return out;
}

std::pair<cv::Mat, cv::Mat> samples(const std::string &rawPath, const std::string &exportPath) {
    const cv::Mat before = preCurve(rawPath);
    const cv::Mat encoded = lightroom(exportPath, before.cols, before.rows);
    const double encodedAspect = static_cast<double>(encoded.rows) / static_cast<double>(encoded.cols);
    const double beforeAspect = static_cast<double>(before.rows) / static_cast<double>(before.cols);
    if (std::fabs(encodedAspect - beforeAspect) > 0.01) {
        throw std::runtime_error(fileName(exportPath) + " is not framed like " + fileName(rawPath) +
                                 "; export without cropping.");
    }
    if (encoded.rows != before.rows || encoded.cols != before.cols || encoded.type() != CV_32FC3 || before.type() != CV_32FC3)
        throw std::runtime_error("NOT-PORTED: measured preview and export are not the same CV_32FC3 shape");
    const cv::Mat linear = srgbDecode(encoded);
    cv::Mat after;
    multiplyByTranspose(linear, fromSrgbMatrix("prophoto"), after, false);
    std::vector<float> xs;
    std::vector<float> ys;
    xs.reserve(static_cast<std::size_t>(before.rows) * static_cast<std::size_t>(before.cols));
    ys.reserve(xs.capacity());
    for (int y = 0; y < before.rows; ++y) {
        const cv::Vec3f *b = before.ptr<cv::Vec3f>(y);
        const cv::Vec3f *e = encoded.ptr<cv::Vec3f>(y);
        const cv::Vec3f *a = after.ptr<cv::Vec3f>(y);
        for (int x = 0; x < before.cols; ++x) {
            bool inRange = true;
            for (int c = 0; c < 3; ++c) {
                if (!(e[x][c] > kClipLow && e[x][c] < kClipHigh)) inRange = false;
            }
            float peak = b[x][0];
            if (b[x][1] > peak) peak = b[x][1];
            if (b[x][2] > peak) peak = b[x][2];
            if (!std::isfinite(b[x][0]) || !std::isfinite(b[x][1]) || !std::isfinite(b[x][2]))
                peak = std::numeric_limits<float>::quiet_NaN();
            if (!(inRange && peak < kPeakCap)) continue;
            float mapped = a[x][0];
            if (a[x][1] > mapped) mapped = a[x][1];
            if (a[x][2] > mapped) mapped = a[x][2];
            if (!std::isfinite(a[x][0]) || !std::isfinite(a[x][1]) || !std::isfinite(a[x][2]))
                mapped = std::numeric_limits<float>::quiet_NaN();
            if (mapped < 0.f) mapped = 0.f;
            else if (mapped > 1.f) mapped = 1.f;
            xs.push_back(peak);
            ys.push_back(mapped);
        }
    }
    cv::Mat x(static_cast<int>(xs.size()), 1, CV_32F);
    cv::Mat yOut(static_cast<int>(ys.size()), 1, CV_32F);
    if (!xs.empty()) {
        std::copy(xs.begin(), xs.end(), x.ptr<float>(0));
        std::copy(ys.begin(), ys.end(), yOut.ptr<float>(0));
    }
    return {x, yOut};
}

cv::Mat fit(const cv::Mat &x, const cv::Mat &y) {
    if (x.depth() != y.depth() || (x.depth() != CV_32F && x.depth() != CV_64F))
        throw std::runtime_error("NOT-PORTED: fit x and y must both be float32 or both float64");
    if (x.total() * x.channels() != y.total() * y.channels())
        throw std::runtime_error("fit: x and y lengths differ");
    const std::vector<double> edges = binEdges();
    std::vector<std::pair<double, double>> points;
    points.emplace_back(0.0, 0.0);
    if (x.depth() == CV_32F) {
        const std::vector<float> xs = flatten<float>(x);
        const std::vector<float> ys = flatten<float>(y);
        std::vector<std::vector<float>> binX(static_cast<std::size_t>(measureBins));
        std::vector<std::vector<float>> binY(static_cast<std::size_t>(measureBins));
        for (std::size_t i = 0; i < xs.size(); ++i) {
            int bin = searchRight(edges.data(), static_cast<int>(edges.size()), static_cast<double>(xs[i])) - 1;
            if (bin < 0) bin = 0;
            if (bin > measureBins - 1) bin = measureBins - 1;
            binX[static_cast<std::size_t>(bin)].push_back(xs[i]);
            binY[static_cast<std::size_t>(bin)].push_back(ys[i]);
        }
        for (int bin = 0; bin < measureBins; ++bin) {
            auto &chosenX = binX[static_cast<std::size_t>(bin)];
            auto &chosenY = binY[static_cast<std::size_t>(bin)];
            if (static_cast<int>(chosenX.size()) < measureMinSamples) continue;
            points.emplace_back(static_cast<double>(fpk::npy::medianF32(chosenX)),
                                static_cast<double>(fpk::npy::medianF32(chosenY)));
        }
    } else {
        const std::vector<double> xs = flatten<double>(x);
        const std::vector<double> ys = flatten<double>(y);
        std::vector<std::vector<double>> binX(static_cast<std::size_t>(measureBins));
        std::vector<std::vector<double>> binY(static_cast<std::size_t>(measureBins));
        for (std::size_t i = 0; i < xs.size(); ++i) {
            int bin = searchRight(edges.data(), static_cast<int>(edges.size()), xs[i]) - 1;
            if (bin < 0) bin = 0;
            if (bin > measureBins - 1) bin = measureBins - 1;
            binX[static_cast<std::size_t>(bin)].push_back(xs[i]);
            binY[static_cast<std::size_t>(bin)].push_back(ys[i]);
        }
        for (int bin = 0; bin < measureBins; ++bin) {
            auto &chosenX = binX[static_cast<std::size_t>(bin)];
            auto &chosenY = binY[static_cast<std::size_t>(bin)];
            if (static_cast<int>(chosenX.size()) < measureMinSamples) continue;
            points.emplace_back(fpk::npy::medianF64(std::move(chosenX)), fpk::npy::medianF64(std::move(chosenY)));
        }
    }
    points.emplace_back(1.0, 1.0);
    double running = points.front().second;
    for (auto &point : points) {
        running = runningMax(running, point.second);
        point.second = running;
    }
    cv::Mat curve(static_cast<int>(points.size()), 2, CV_64F);
    for (int row = 0; row < curve.rows; ++row) {
        curve.at<double>(row, 0) = points[static_cast<std::size_t>(row)].first;
        curve.at<double>(row, 1) = points[static_cast<std::size_t>(row)].second;
    }
    return curve;
}

double residual(const cv::Mat &x, const cv::Mat &y, const cv::Mat &curve) {
    if (x.depth() != y.depth() || (x.depth() != CV_32F && x.depth() != CV_64F))
        throw std::runtime_error("NOT-PORTED: residual x and y must both be float32 or both float64");
    if (x.total() * x.channels() != y.total() * y.channels())
        throw std::runtime_error("residual: x and y lengths differ");
    const cv::Mat table = curveTable(curve);
    if (x.depth() == CV_32F) {
        const std::vector<float> xs = flatten<float>(x);
        const std::vector<float> ys = flatten<float>(y);
        if (xs.empty()) return std::numeric_limits<double>::quiet_NaN();
        cv::Mat rgb(static_cast<int>(xs.size()), 3, CV_32F);
        for (int i = 0; i < rgb.rows; ++i) {
            float *row = rgb.ptr<float>(i);
            row[0] = row[1] = row[2] = xs[static_cast<std::size_t>(i)];
        }
        const cv::Mat predicted = applyRgbTone(rgb, table);
        std::vector<float> pred(xs.size());
        for (int i = 0; i < predicted.rows; ++i) pred[static_cast<std::size_t>(i)] = predicted.ptr<float>(i)[0];
        std::vector<float> encodedPred;
        std::vector<float> encodedY;
        encodeColumn<float>(pred, encodedPred);
        encodeColumn<float>(ys, encodedY);
        std::vector<float> squares(pred.size());
        for (std::size_t i = 0; i < squares.size(); ++i) {
            const float diff = encodedPred[i] - encodedY[i];
            squares[i] = diff * diff;
        }
        const float mean = fpk::npy::meanF32(squares);
        const float root = std::sqrt(mean);
        return static_cast<double>(root * 255.f);
    }
    const std::vector<double> xs = flatten<double>(x);
    const std::vector<double> ys = flatten<double>(y);
    if (xs.empty()) return std::numeric_limits<double>::quiet_NaN();
    cv::Mat rgb(static_cast<int>(xs.size()), 3, CV_64F);
    for (int i = 0; i < rgb.rows; ++i) {
        double *row = rgb.ptr<double>(i);
        row[0] = row[1] = row[2] = xs[static_cast<std::size_t>(i)];
    }
    const cv::Mat predicted = applyRgbTone(rgb, table);
    std::vector<float> pred(xs.size());
    for (int i = 0; i < predicted.rows; ++i) pred[static_cast<std::size_t>(i)] = predicted.ptr<float>(i)[0];
    std::vector<float> encodedPred;
    std::vector<float> encodedY;
    encodeColumn<float>(pred, encodedPred);
    encodeColumn<double>(ys, encodedY);
    std::vector<float> squares(pred.size());
    for (std::size_t i = 0; i < squares.size(); ++i) {
        const float diff = encodedPred[i] - encodedY[i];
        squares[i] = diff * diff;
    }
    const float mean = fpk::npy::meanF32(squares);
    const float root = std::sqrt(mean);
    return static_cast<double>(root * 255.f);
}

int main(const std::vector<std::string> &argv) {
    bool save = false;
    std::vector<std::string> pairs;
    for (const std::string &arg : argv) {
        if (arg == "--save") {
            save = true;
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unrecognized arguments: " << arg << '\n';
            return 2;
        }
        pairs.push_back(arg);
    }
    if (pairs.empty()) {
        std::cerr << "error: the following arguments are required: pairs\n";
        return 2;
    }
    if (pairs.size() % 2) {
        std::cerr << "error: pass raw files and Lightroom exports in pairs\n";
        return 2;
    }
    std::vector<float> xs;
    std::vector<float> ys;
    for (std::size_t i = 0; i < pairs.size(); i += 2) {
        const auto [x, y] = samples(pairs[i], pairs[i + 1]);
        std::cout << fileName(pairs[i]) << ": " << x.rows << " usable pixels\n";
        if (x.rows == 0) continue;
        const float *xp = x.ptr<float>(0);
        const float *yp = y.ptr<float>(0);
        xs.insert(xs.end(), xp, xp + x.rows);
        ys.insert(ys.end(), yp, yp + y.rows);
    }
    cv::Mat x(static_cast<int>(xs.size()), 1, CV_32F);
    cv::Mat y(static_cast<int>(ys.size()), 1, CV_32F);
    if (!xs.empty()) {
        std::copy(xs.begin(), xs.end(), x.ptr<float>(0));
        std::copy(ys.begin(), ys.end(), y.ptr<float>(0));
    }
    const cv::Mat curve = fit(x, y);
    const double err = residual(x, y, curve);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.2f", err);
    std::cout << curve.rows << " curve points, RMS error " << buf << " levels of 255\n";
    if (save) {
        std::string names;
        for (std::size_t i = 0; i < pairs.size(); i += 2) {
            if (!names.empty()) names += ", ";
            names += fileName(pairs[i]);
        }
        const std::filesystem::path path = saveBaseCurve(curve, "measured from " + names);
        std::cout << "Saved to " << path.string() << '\n';
    }
    return 0;
}

}  // namespace fpk::edit
