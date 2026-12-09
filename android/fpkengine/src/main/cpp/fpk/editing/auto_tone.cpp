#include "auto_tone.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

#include <opencv2/imgproc.hpp>

#include "grade.h"
#include "npy.h"
#include "pil_image.h"

namespace fpk::edit {

namespace {

constexpr int kExposureStepsPerStop = 20;
constexpr double kFaceTarget = 0.30;
constexpr double kFaceFloor = 0.15;
constexpr double kFaceBright = 0.55;
constexpr double kKeyRangeLo = 1.0 / 1.6;
constexpr double kKeyRangeHi = 1.8;

constexpr float kLinCut = static_cast<float>(0.04045);
constexpr float kLinDiv = static_cast<float>(12.92);
constexpr float kLinAdd = static_cast<float>(0.055);
constexpr float kLinScale = static_cast<float>(1.055);
constexpr float kLinGamma = static_cast<float>(2.4);
constexpr float kInv22 = static_cast<float>(1.0 / 2.2);
constexpr float kLumR = static_cast<float>(0.2126);
constexpr float kLumG = static_cast<float>(0.7152);
constexpr float kLumB = static_cast<float>(0.0722);

struct PresenceRow {
    const char *scene;
    bool clarity;
    int clarityValue;
    bool texture;
    int textureValue;
};

// auto_settings.py:93. An unknown scene uses general. night and highKey set nothing.
const PresenceRow kPresence[] = {
    {"portrait", true, -4, true, -8}, {"group", true, 2, false, 0},   {"landscape", true, 12, true, 10},
    {"sunset", true, 6, false, 0},    {"night", false, 0, false, 0},  {"indoorWarm", true, 2, false, 0},
    {"backlit", true, 4, false, 0},   {"highKey", false, 0, false, 0}, {"lowKey", true, 6, false, 0},
    {"hazy", true, 8, false, 0},      {"general", true, 5, false, 0},
};

double sceneKey(const std::string &scene) {
    // auto_settings.py:53. Missing scenes use 0.15, the same fallback as _tone.
    if (scene == "portrait" || scene == "group") return 0.17;
    if (scene == "sunset") return 0.11;
    if (scene == "night") return 0.05;
    if (scene == "indoorWarm") return 0.13;
    if (scene == "backlit") return 0.16;
    if (scene == "highKey") return 0.30;
    if (scene == "lowKey") return 0.07;
    return 0.15;
}

bool peopleScene(const std::string &scene) { return scene == "portrait" || scene == "group" || scene == "backlit"; }

double valueOr(const std::map<std::string, double> &values, const std::string &key, double fallback) {
    const auto it = values.find(key);
    return it == values.end() ? fallback : it->second;
}

cv::Mat continuous(const cv::Mat &image) { return image.isContinuous() ? image : image.clone(); }

void requireU8Rgb(const cv::Mat &image, const char *where) {
    if (image.type() != CV_8UC3 || image.dims != 2) throw std::runtime_error(std::string(where) + " wants RGB uint8");
}

void requireF32Rgb(const cv::Mat &image, const char *where) {
    if (image.type() != CV_32FC3 || image.dims != 2) throw std::runtime_error(std::string(where) + " wants RGB float32");
}

void requireMask(const cv::Mat &mask, int rows, int cols, const char *where) {
    if (mask.empty()) return;
    if (mask.type() != CV_8UC1 || mask.rows != rows || mask.cols != cols)
        throw std::runtime_error(std::string(where) + " mask shape");
}

bool maskAny(const cv::Mat &mask) {
    if (mask.empty()) return false;
    const cv::Mat flat = continuous(mask);
    const auto *p = flat.ptr<uint8_t>();
    const size_t n = flat.total();
    for (size_t i = 0; i < n; ++i)
        if (p[i]) return true;
    return false;
}

// Python round(value) for a finite value in the slider range: ties to even.
double roundHalfEven(double value) {
    if (!std::isfinite(value)) return value;
    const double lower = std::floor(value);
    const double diff = value - lower;
    if (diff > 0.5) return lower + 1.0;
    if (diff < 0.5) return lower;
    if (std::fmod(std::fabs(lower), 2.0) == 0.0) return lower;
    return lower + 1.0;
}

// Python round(value, 1). Exact integer significand times 5, then half-even.
// pyjson.h (agent 44) is not in the tree; this is CPython 3.12 round to one decimal place.
double roundTenths(double value) {
    if (!std::isfinite(value)) return value;
    if (value == 0.0) return std::copysign(0.0, value);
    int exponent = 0;
    const double mantissa = std::frexp(value, &exponent);
    const long long significand = static_cast<long long>(std::nearbyint(std::ldexp(mantissa, 53)));
    const int shift = exponent - 53 + 1;
    const bool negative = significand < 0;
    const unsigned long long magnitude =
        static_cast<unsigned long long>(negative ? -significand : significand) * 5ULL;
    unsigned long long quotient = 0;
    if (shift >= 0) {
        if (shift >= 64) throw std::runtime_error("NOT-PORTED: round(value, 1) shift overflow");
        quotient = magnitude << static_cast<unsigned>(shift);
    } else {
        const int places = -shift;
        if (places < 64) {
            const unsigned long long divisor = 1ULL << static_cast<unsigned>(places);
            quotient = magnitude / divisor;
            const unsigned long long remainder = magnitude % divisor;
            const unsigned long long half = divisor >> 1;
            if (remainder > half || (remainder == half && (quotient & 1ULL) != 0)) ++quotient;
        }
    }
    if (quotient == 0) return std::copysign(0.0, value);
    const double rounded = static_cast<double>(quotient) / 10.0;
    return negative ? -rounded : rounded;
}

float toLinear1(float encoded) {
    // np.where evaluates both arms. The selected arm is this pair of float32 ops.
    const float straight = encoded / kLinDiv;
    const float curved = powf((encoded + kLinAdd) / kLinScale, kLinGamma);
    return encoded <= kLinCut ? straight : curved;
}

float luminance1(float r, float g, float b) {
    const float red = r * kLumR;
    const float green = g * kLumG;
    const float blue = b * kLumB;
    return (red + green) + blue;
}

cv::Mat toLinear(const cv::Mat &rgb) {
    requireF32Rgb(rgb, "_to_linear");
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toLinear1(in[x][c]);
    }
    return out;
}

cv::Mat luminance(const cv::Mat &linear) {
    requireF32Rgb(linear, "_luminance");
    cv::Mat out(linear.rows, linear.cols, CV_32F);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) o[x] = luminance1(in[x][0], in[x][1], in[x][2]);
    }
    return out;
}

// _key. log and exp stay float32 (np.log / np.exp of a float32 array). The Python float() widens.
double keyOf(const cv::Mat &light) {
    if (light.type() != CV_32F) throw std::runtime_error("_key wants float32");
    const cv::Mat flat = continuous(light);
    const size_t n = flat.total();
    if (n == 0) return std::numeric_limits<double>::quiet_NaN();
    std::vector<float> logs(n);
    const float *in = flat.ptr<float>();
    const float lo = static_cast<float>(1e-4);
    for (size_t i = 0; i < n; ++i) {
        float sample = in[i];
        if (sample < lo) sample = lo;
        if (sample > 1.f) sample = 1.f;
        logs[i] = logf(sample);
    }
    const float mean = fpk::npy::pairwiseF32(logs.data(), n) / static_cast<float>(n);
    return static_cast<double>(expf(mean));
}

float meanF32(const float *data, size_t n) {
    if (n == 0) return std::numeric_limits<float>::quiet_NaN();
    return fpk::npy::pairwiseF32(data, n) / static_cast<float>(n);
}

double widenedMean(const std::vector<float> &values) {
    if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
    return static_cast<double>(meanF32(values.data(), values.size()));
}

// np.mean(axis=2) on float32 HxWx3. Three lanes are below numpy's pairwise block of 8, so they add in order.
cv::Mat channelMean(const cv::Mat &rgb) {
    requireF32Rgb(rgb, "mean");
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float sum = -0.0f;
            sum += in[x][0];
            sum += in[x][1];
            sum += in[x][2];
            o[x] = sum / 3.0f;
        }
    }
    return out;
}

cv::Mat channelMax(const cv::Mat &rgb) {
    requireF32Rgb(rgb, "max");
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = std::max(in[x][0], std::max(in[x][1], in[x][2]));
    }
    return out;
}

double boolMean(const cv::Mat &flags) {
    if (flags.empty()) return std::numeric_limits<double>::quiet_NaN();
    const cv::Mat flat = continuous(flags);
    const size_t n = flat.total();
    size_t count = 0;
    const auto *p = flat.ptr<uint8_t>();
    for (size_t i = 0; i < n; ++i) count += p[i] ? 1 : 0;
    return static_cast<double>(count) / static_cast<double>(n);
}

std::vector<float> flattenF32(const cv::Mat &image) {
    const cv::Mat flat = continuous(image);
    const size_t n = flat.total();
    std::vector<float> out(n);
    if (n) std::memcpy(out.data(), flat.ptr<float>(), n * sizeof(float));
    return out;
}

std::vector<float> gather(const cv::Mat &light, const cv::Mat &mask) {
    std::vector<float> out;
    out.reserve(static_cast<size_t>(cv::countNonZero(mask)));
    for (int y = 0; y < light.rows; ++y) {
        const float *row = light.ptr<float>(y);
        const uint8_t *keep = mask.ptr<uint8_t>(y);
        for (int x = 0; x < light.cols; ++x)
            if (keep[x]) out.push_back(row[x]);
    }
    return out;
}

// np.percentile(float32, q) with a Python int or float q (weak_q). Linear method, lerp in float32.
float percentileF32(const float *data, size_t n, double qPercent) {
    if (n == 0) throw std::runtime_error("percentile of an empty array");
    std::vector<float> sorted(data, data + n);
    std::sort(sorted.begin(), sorted.end());
    const double q = qPercent / 100.0;
    const double index = static_cast<double>(n - 1) * q;
    size_t previous = 0;
    size_t next = 0;
    if (index >= static_cast<double>(n - 1)) {
        previous = next = n - 1;
    } else if (index < 0.0) {
        previous = next = 0;
    } else {
        previous = static_cast<size_t>(std::floor(index));
        next = previous + 1;
    }
    const float left = sorted[previous];
    const float right = sorted[next];
    const float diff = right - left;
    const double gamma = index - static_cast<double>(previous);
    const float below = diff * static_cast<float>(gamma);
    float result = left + below;
    if (gamma >= 0.5) {
        const float above = diff * static_cast<float>(1.0 - gamma);
        result = right - above;
    }
    return result;
}

float percentileOf(const cv::Mat &image, double qPercent) {
    const std::vector<float> values = flattenF32(image);
    return percentileF32(values.data(), values.size(), qPercent);
}

float percentileOf(const std::vector<float> &values, double qPercent) {
    return percentileF32(values.data(), values.size(), qPercent);
}

cv::Mat unitFromU8(const cv::Mat &image) {
    requireU8Rgb(image, "image");
    cv::Mat out(image.rows, image.cols, CV_32FC3);
    for (int y = 0; y < image.rows; ++y) {
        const cv::Vec3b *in = image.ptr<cv::Vec3b>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < image.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = static_cast<float>(in[x][c]) / 255.f;
                if (v < 0.f) v = 0.f;
                if (v > 1.f) v = 1.f;
                o[x][c] = v;
            }
    }
    return out;
}

fpk::editjson::Json gradeJson(const std::map<std::string, double> &values) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    for (const auto &item : values) {
        fpk::editjson::Json number;
        number.type = fpk::editjson::Json::Type::Number;
        number.n = item.second;
        out.o.emplace_back(item.first, std::move(number));
    }
    return out;
}

std::map<std::string, double> withBias(const std::map<std::string, double> &values, const WorkCopy &work) {
    std::map<std::string, double> combined = values;
    for (const auto &item : work.bias) combined[item.first] = valueOr(combined, item.first, 0.0) + item.second;
    return combined;
}

// _grade_rgb without the 12-entry cache. The cache returns the same pixels; apply_grade is deterministic.
// _render then divides the uint8 grade by 255 in float32.
cv::Mat gradeRgb(const cv::Mat &image, const std::map<std::string, double> &values, const std::string &develop) {
    const cv::Mat graded = applyGrade(image, gradeJson(values), "", develop, 0);
    if (graded.type() != CV_8UC3) throw std::runtime_error("apply_grade did not return RGB uint8");
    cv::Mat rgb(graded.rows, graded.cols, CV_32FC3);
    for (int y = 0; y < graded.rows; ++y) {
        const cv::Vec3b *in = graded.ptr<cv::Vec3b>(y);
        cv::Vec3f *o = rgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < graded.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = static_cast<float>(in[x][c]) / 255.f;
    }
    return rgb;
}

cv::Mat render(const WorkCopy &work, const std::map<std::string, double> &values) {
    // _tone calls _render without hsl, so the hsl join in _render is not taken.
    return gradeRgb(work.image, withBias(values, work), work.develop);
}

const cv::Mat &skinOrFace(const WorkCopy &work) { return !work.skinMask.empty() ? work.skinMask : work.faceMask; }

cv::Mat resizeMask(const cv::Mat &mask, int width, int height) {
    if (mask.empty()) return cv::Mat();
    cv::Mat small;
    cv::resize(mask, small, cv::Size(width, height), 0, 0, cv::INTER_NEAREST);
    cv::Mat bits(small.rows, small.cols, CV_8UC1);
    for (int y = 0; y < small.rows; ++y) {
        const uint8_t *in = small.ptr<uint8_t>(y);
        uint8_t *o = bits.ptr<uint8_t>(y);
        for (int x = 0; x < small.cols; ++x) o[x] = in[x] ? 1 : 0;
    }
    return bits;
}

void applyPresence(std::map<std::string, double> &values, const std::string &scene) {
    const PresenceRow *chosen = nullptr;
    for (const PresenceRow &row : kPresence)
        if (scene == row.scene) chosen = &row;
    if (chosen == nullptr) {
        for (const PresenceRow &row : kPresence)
            if (std::string(row.scene) == "general") chosen = &row;
    }
    if (chosen == nullptr) return;
    if (chosen->clarity) values["clarity"] = chosen->clarityValue;
    if (chosen->texture) values["texture"] = chosen->textureValue;
}

}  // namespace

Shown shown(const WorkCopy &work, double stops) {
    const cv::Mat encoded = unitFromU8(work.image);
    const float scale = static_cast<float>(std::pow(2.0, stops));
    cv::Mat linear = toLinear(encoded);
    for (int y = 0; y < linear.rows; ++y) {
        cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = row[x][c] * scale;
                if (v < 0.f) v = 0.f;
                if (v > 1.f) v = 1.f;
                row[x][c] = v;
            }
    }
    Shown out;
    out.light = luminance(linear);
    out.rgb = cv::Mat(linear.rows, linear.cols, CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.rgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = in[x][c];
                if (v < 0.f) v = 0.f;
                if (v > 1.f) v = 1.f;
                o[x][c] = powf(v, kInv22);
            }
    }
    return out;
}

PictureIntent pictureIntent(const WorkCopy &work, const SceneReading &reading, double stops) {
    const Shown pair = shown(work, stops);
    PictureIntent stats;
    stats.grey = channelMean(pair.rgb);
    const cv::Mat &mask = skinOrFace(work);
    requireMask(mask, pair.light.rows, pair.light.cols, "_picture_intent");
    if (!mask.empty() && maskAny(mask)) stats.face = widenedMean(gather(pair.light, mask));
    else stats.face = -1.0;
    stats.key = keyOf(pair.light);
    cv::Mat peak = channelMax(pair.rgb);
    cv::Mat hot(peak.rows, peak.cols, CV_8U);
    const float clipAt = static_cast<float>(0.985);
    for (int y = 0; y < peak.rows; ++y) {
        const float *row = peak.ptr<float>(y);
        uint8_t *o = hot.ptr<uint8_t>(y);
        for (int x = 0; x < peak.cols; ++x) o[x] = row[x] > clipAt ? 1 : 0;
    }
    stats.clip = boolMean(hot);
    const std::vector<float> grey = flattenF32(stats.grey);
    stats.mean = static_cast<double>(meanF32(grey.data(), grey.size()));
    const bool dark = stats.key < 0.07 || reading.scene == "night" || reading.scene == "lowKey" || reading.light == "night";
    if (dark && (stats.face < 0.0 || (stats.face > stats.key * 1.15 && stats.face < 0.42))) {
        stats.intent = "low";
        return stats;
    }
    const bool airy = stats.key > 0.24 || reading.scene == "highKey" || reading.scene == "hazy";
    if (airy && (stats.face < 0.0 || stats.face < 0.72)) {
        stats.intent = "high";
        return stats;
    }
    stats.intent = "normal";
    return stats;
}

double faceTarget(const WorkCopy &work, const SceneReading &reading) {
    (void)reading;
    const cv::Mat &mask = skinOrFace(work);
    requireU8Rgb(work.image, "_face_target");
    requireMask(mask, work.image.rows, work.image.cols, "_face_target");
    if (mask.empty() || !maskAny(mask)) return kFaceTarget;
    const cv::Mat encoded = unitFromU8(work.image);
    const cv::Mat light = luminance(toLinear(encoded));
    const cv::Mat peak = channelMax(encoded);
    std::vector<float> unclipped;
    unclipped.reserve(light.total());
    for (int y = 0; y < light.rows; ++y) {
        const float *l = light.ptr<float>(y);
        const float *p = peak.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x)
            if (p[x] < static_cast<float>(0.98)) unclipped.push_back(l[x]);
    }
    const float whites = unclipped.size() > 100 ? percentileOf(unclipped, 97.0) : percentileOf(light, 97.0);
    const double face = widenedMean(gather(light, mask));
    double ratio = face / std::max(static_cast<double>(whites), 1e-4);
    ratio = std::min(std::max(ratio, 0.12), 0.45);
    return std::min(kFaceTarget, std::max(kFaceFloor, kFaceTarget * std::sqrt(ratio / 0.4)));
}

Measure measure(const cv::Mat &rgb, const WorkCopy &work) {
    requireF32Rgb(rgb, "_measure");
    const cv::Mat &mask = skinOrFace(work);
    requireMask(mask, rgb.rows, rgb.cols, "_measure");
    const cv::Mat light = luminance(toLinear(rgb));
    const cv::Mat peak = channelMax(rgb);
    const cv::Mat grey = channelMean(rgb);
    cv::Mat broad;
    cv::blur(peak, broad, cv::Size(9, 9));
    Measure out;
    out.key = keyOf(light);
    if (!mask.empty() && maskAny(mask)) out.face = widenedMean(gather(light, mask));
    else out.face = -1.0;
    out.top = static_cast<double>(percentileOf(peak, 99.7));
    cv::Mat bright(peak.rows, peak.cols, CV_8U);
    cv::Mat clipped(peak.rows, peak.cols, CV_8U);
    const float brightAt = static_cast<float>(0.94);
    const float broadAt = static_cast<float>(0.9);
    const float clipAt = static_cast<float>(0.985);
    for (int y = 0; y < peak.rows; ++y) {
        const float *p = peak.ptr<float>(y);
        const float *b = broad.ptr<float>(y);
        uint8_t *brightRow = bright.ptr<uint8_t>(y);
        uint8_t *clipRow = clipped.ptr<uint8_t>(y);
        for (int x = 0; x < peak.cols; ++x) {
            brightRow[x] = (p[x] > brightAt && b[x] > broadAt) ? 1 : 0;
            clipRow[x] = p[x] > clipAt ? 1 : 0;
        }
    }
    out.bright = boolMean(bright);
    out.clip = boolMean(clipped);
    out.floor = static_cast<double>(percentileOf(grey, 0.3));
    out.low = static_cast<double>(percentileOf(grey, 5.0));
    return out;
}

double search(const WorkCopy &work, const std::map<std::string, double> &values, const std::string &name,
              const std::vector<double> &candidates, const std::function<double(const Measure &, double)> &score) {
    double bestValue = valueOr(values, name, 0.0);
    std::optional<double> bestScore;
    for (double candidate : candidates) {
        std::map<std::string, double> trial = values;
        trial[name] = candidate;
        const Measure measured = measure(render(work, trial), work);
        const double current = score(measured, candidate);
        if (!bestScore.has_value() || current < *bestScore) {
            bestValue = candidate;
            bestScore = current;
        }
    }
    return bestValue;
}

WorkCopy previewWork(const WorkCopy &work) {
    requireU8Rgb(work.image, "_preview_work");
    fpk::img::PilImage image = fpk::img::PilImage::fromRgb(work.image.ptr<uint8_t>(), work.image.cols, work.image.rows,
                                                           static_cast<int>(work.image.step));
    image.thumbnail(240, 240, fpk::img::Filter::Bilinear);
    const std::vector<uint8_t> packed = image.packed();
    WorkCopy out;
    out.image = cv::Mat(image.height(), image.width(), CV_8UC3);
    if (!packed.empty()) std::memcpy(out.image.data, packed.data(), packed.size());
    out.faceMask = resizeMask(work.faceMask, out.image.cols, out.image.rows);
    out.skinMask = resizeMask(work.skinMask, out.image.cols, out.image.rows);
    out.greyMask = resizeMask(work.greyMask, out.image.cols, out.image.rows);
    out.bias = work.bias;
    out.develop = work.develop;
    out.clipped = work.clipped;
    out.whiteNeutral = work.whiteNeutral;
    return out;
}

double exposureStep(const Measure &measured, const SceneReading &reading, double faceTargetValue, double allowedClip,
                    double target) {
    const double keyNow = std::max(measured.key, 1e-4);
    const double keyAim = std::min(std::max(keyNow, target * kKeyRangeLo), target * kKeyRangeHi);
    double ratio;
    if (measured.face > 0.0 && (peopleScene(reading.scene) || reading.faces)) {
        const double faceNow = std::max(measured.face, 1e-4);
        const double floor = faceTargetValue * 0.75;
        double faceAim;
        if (faceNow < faceTargetValue) {
            const double pull = std::min(1.0, (faceTargetValue - faceNow) / std::max(faceTargetValue - floor, 1e-4));
            faceAim = faceNow + (faceTargetValue - faceNow) * pull;
        } else if (faceNow > kFaceBright) {
            faceAim = kFaceBright + (faceNow - kFaceBright) * 0.75;
        } else {
            faceAim = faceNow;
        }
        ratio = std::pow(faceAim / faceNow, 0.8) * std::pow(keyAim / keyNow, 0.2);
    } else {
        ratio = keyAim / keyNow;
    }
    double step = std::log2(std::max(ratio, 1e-3));
    if (reading.scene == "night" || reading.scene == "lowKey" || reading.light == "stage") step *= 0.5;
    if (step > 0.0 && measured.clip > allowedClip) step = -std::min(0.35, (measured.clip - allowedClip) * 20.0);
    return step;
}

void takeExposureStep(std::map<std::string, double> &values, double step) {
    const double stops = valueOr(values, "exposure", 0.0) / static_cast<double>(kExposureStepsPerStop) + step;
    const double clamped = std::max(-3.0, std::min(3.0, stops));
    values["exposure"] = roundTenths(clamped * static_cast<double>(kExposureStepsPerStop));
}

std::string tone(const WorkCopy &work, std::map<std::string, double> &values, const SceneReading &reading) {
    const double stops = valueOr(values, "exposure", 0.0) / static_cast<double>(kExposureStepsPerStop);
    PictureIntent stats = pictureIntent(work, reading, stops);
    if (stats.intent == "low" && !(stats.face >= 0.11)) stats.intent = "normal";
    if (stats.intent == "low") return stats.intent;

    const double target = sceneKey(reading.scene);
    const double faceAim = faceTarget(work, reading);
    const double allowedClip = work.clipped + (reading.light == "stage" ? 0.004 : 0.012);
    const WorkCopy probe = previewWork(work);
    for (int pass = 0; pass < 4; ++pass) {
        const double step = exposureStep(measure(render(probe, values), probe), reading, faceAim, allowedClip, target);
        if (std::fabs(step) < 0.04) break;
        takeExposureStep(values, step);
    }
    for (int pass = 0; pass < 4; ++pass) {
        const double step = exposureStep(measure(render(work, values), work), reading, faceAim, allowedClip, target);
        if (std::fabs(step) < 0.04) break;
        takeExposureStep(values, step);
    }

    const cv::Mat reference = render(probe, values);
    const cv::Mat referenceLight = channelMean(reference);
    cv::Mat lit(referenceLight.rows, referenceLight.cols, CV_8U);
    const float litAt = static_cast<float>(0.2);
    for (int y = 0; y < referenceLight.rows; ++y) {
        const float *row = referenceLight.ptr<float>(y);
        uint8_t *o = lit.ptr<uint8_t>(y);
        for (int x = 0; x < referenceLight.cols; ++x) o[x] = row[x] > litAt ? 1 : 0;
    }
    const bool anyLit = maskAny(lit);
    auto crushed = [&](const cv::Mat &rendered) -> double {
        if (!anyLit) return 0.0;
        const cv::Mat mean = channelMean(rendered);
        cv::Mat flags(mean.rows, mean.cols, CV_8U);
        const float keep = static_cast<float>(0.45);
        for (int y = 0; y < mean.rows; ++y) {
            const float *m = mean.ptr<float>(y);
            const float *ref = referenceLight.ptr<float>(y);
            const uint8_t *on = lit.ptr<uint8_t>(y);
            uint8_t *o = flags.ptr<uint8_t>(y);
            for (int x = 0; x < mean.cols; ++x) {
                const float scaled = ref[x] * keep;
                o[x] = (m[x] < scaled && on[x]) ? 1 : 0;
            }
        }
        return boolMean(flags);
    };

    double best = 0.0;
    std::optional<double> bestScore;
    const double highlights[] = {0.0, -10.0, -20.0, -30.0, -40.0};
    for (double candidate : highlights) {
        std::map<std::string, double> trial = values;
        trial["highlights"] = candidate;
        const cv::Mat rendered = render(probe, trial);
        const Measure measured = measure(rendered, probe);
        const double squashed = crushed(rendered);
        if (candidate != 0.0 && squashed > 0.001) break;
        const double score =
            std::max(0.0, measured.bright - std::max(0.004, work.clipped * 1.5)) * 250.0 + std::fabs(candidate) / 60.0;
        if (!bestScore.has_value() || score < *bestScore) {
            best = candidate;
            bestScore = score;
        }
    }
    values["highlights"] = best;

    double shadowWant = 0.07;
    if (reading.scene == "night" || reading.scene == "lowKey") shadowWant = 0.03;
    if (reading.scene == "backlit") shadowWant = 0.11;
    if (reading.light == "stage" || reading.light == "night") shadowWant = 0.03;
    values["shadows"] = search(probe, values, "shadows", {0.0, 10.0, 20.0, 30.0, 45.0},
                               [shadowWant](const Measure &measured, double candidate) {
                                   return std::max(0.0, shadowWant - measured.low) * 30.0 + std::fabs(candidate) / 140.0;
                               });
    values["whites"] = search(probe, values, "whites", {-20.0, -10.0, 0.0, 10.0, 20.0},
                              [allowedClip](const Measure &measured, double candidate) {
                                  const double over = std::max(0.0, measured.clip - allowedClip) * 60.0;
                                  return std::fabs(measured.top - 0.975) * 10.0 + std::fabs(candidate) / 120.0 + over;
                              });
    const double blackWant = reading.scene == "hazy" ? 0.015 : 0.02;
    values["blacks"] = search(probe, values, "blacks", {-18.0, -10.0, 0.0, 8.0},
                              [blackWant](const Measure &measured, double candidate) {
                                  return std::fabs(measured.floor - blackWant) * 12.0 + std::fabs(candidate) / 100.0;
                              });
    return stats.intent;
}

void toneAfter(std::map<std::string, double> &values, const SceneReading &reading, const cv::Mat &rgb,
               const std::string &intent) {
    requireF32Rgb(rgb, "tone contrast");
    const cv::Mat grey = channelMean(rgb);
    const float high = percentileOf(grey, 95.0);
    const float low = percentileOf(grey, 5.0);
    const double spread = static_cast<double>(high - low);
    double contrast = (0.62 - spread) * 60.0;
    if (reading.light == "stage") contrast = std::min(contrast, 5.0);
    values["contrast"] = roundHalfEven(std::max(-4.0, std::min(18.0, contrast)));
    if (reading.scene == "hazy" && intent != "low") values["dehaze"] = 18.0;
    applyPresence(values, reading.scene);
}

std::string toneSection(const WorkCopy &work, std::map<std::string, double> &values, const SceneReading &reading,
                        const cv::Mat &rgb) {
    const std::string intent = tone(work, values, reading);
    toneAfter(values, reading, rgb, intent);
    return intent;
}

}  // namespace fpk::edit
