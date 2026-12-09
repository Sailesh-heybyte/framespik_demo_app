#include "auto_balance.h"

#if defined(__has_include)
#  if __has_include("pyjson.h")
#    include "pyjson.h"
#  else
#    include "pending/pyjson_api.h"
#  endif
#else
#  include "pending/pyjson_api.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "grade.h"
#include "json_util.h"
#include "measure.h"
#include "npy.h"

namespace fpk::edit {

namespace {

constexpr double kPi = 0x1.921fb54442d18p+1;
constexpr double kSkinHue = 50.0;
constexpr double kWarmDeadband = 0.15;
constexpr double kGreenDeadband = 0.08;
constexpr double kSkinWedgeLo = 34.0;
constexpr double kSkinWedgeHi = 62.0;

// Python float % positive divisor. (-0.0) % 360 is 0.0.
double pyMod(double value, double divisor) {
    double remainder = std::fmod(value, divisor);
    if ((remainder < 0.0 && divisor > 0.0) || (remainder > 0.0 && divisor < 0.0)) remainder += divisor;
    if (remainder == 0.0) return 0.0;
    return remainder;
}

double radians(double degrees) { return degrees * kPi / 180.0; }

double degreesOf(double radiansValue) { return radiansValue * 180.0 / kPi; }

// np.clip of a Python float, then float(). NaN stays NaN (the comparisons fail).
double clipDouble(double value, double lo, double hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

// auto_settings.py:145 on one float32 sample. NEP 50 casts each Python float to float32.
float toLinear1(float value) {
    const float threshold = static_cast<float>(0.04045);
    if (value <= threshold) return value / static_cast<float>(12.92);
    const float lifted = (value + static_cast<float>(0.055)) / static_cast<float>(1.055);
    return std::pow(lifted, static_cast<float>(2.4));
}

// Bool mask: nonzero is True. sum() is the count, not the byte total.
std::int64_t maskCount(const cv::Mat &mask) {
    std::int64_t count = 0;
    for (int y = 0; y < mask.rows; ++y) {
        const std::uint8_t *row = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x)
            if (row[x]) ++count;
    }
    return count;
}

// bool.mean() is float64: True counts as 1.
double maskMean(const cv::Mat &mask) {
    const double total = static_cast<double>(mask.rows) * static_cast<double>(mask.cols);
    if (total == 0.0) return 0.0;
    return static_cast<double>(maskCount(mask)) / total;
}

void requireFloatRgb(const cv::Mat &rgb, const char *what) {
    if (rgb.type() != CV_32FC3 || rgb.dims != 2)
        throw std::runtime_error(std::string("NOT-PORTED: ") + what + " rgb is not float32 RGB");
}

void requireBoolMask(const cv::Mat &mask, const cv::Mat &rgb, const char *what) {
    if (mask.empty()) return;
    if (mask.type() != CV_8UC1 || mask.rows != rgb.rows || mask.cols != rgb.cols)
        throw std::runtime_error(std::string(what) + " mask shape");
}

// Python repr of an int stored in a double. balance's cache key sorts these.
std::string reprInt(double value) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(value));
    return buf;
}

std::string prefixed(const std::string &text) { return std::to_string(text.size()) + ":" + text; }

// Python repr(value). An int is decimal; a float goes through pyjson repr so 25 and 25.0 differ.
std::string valuesKey(const PanelValues &values) {
    std::vector<std::pair<std::string, std::string>> items;
    items.reserve(values.size());
    for (const auto &item : values) {
        const std::string text = item.second.isInt ? reprInt(item.second.n) : repr(item.second.n);
        items.emplace_back(item.first, text);
    }
    std::sort(items.begin(), items.end());
    std::string out;
    for (const auto &item : items) out += prefixed(item.first) + prefixed(item.second);
    return out;
}

std::vector<std::uint8_t> imageBytes(const cv::Mat &image) {
    if (image.type() != CV_8UC3 || image.empty())
        throw std::runtime_error("grade key: work image is not uint8 RGB");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(image.rows) * static_cast<std::size_t>(image.cols) * 3u);
    std::size_t at = 0;
    for (int y = 0; y < image.rows; ++y) {
        const cv::Vec3b *row = image.ptr<cv::Vec3b>(y);
        for (int x = 0; x < image.cols; ++x)
            for (int c = 0; c < 3; ++c) bytes[at++] = row[x][c];
    }
    return bytes;
}

fpk::editjson::Json panelJson(const PanelValues &values) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    for (const auto &item : values) {
        fpk::editjson::Json number;
        number.type = fpk::editjson::Json::Type::Number;
        number.n = item.second.n;
        out.o.emplace_back(item.first, std::move(number));
    }
    return out;
}

// np.asarray(uint8, float32) / 255.0, the 255.0 cast to float32.
cv::Mat unitFromU8(const cv::Mat &graded) {
    if (graded.type() != CV_8UC3) throw std::runtime_error("gradeRgb: apply_grade did not return uint8 RGB");
    cv::Mat rgb(graded.rows, graded.cols, CV_32FC3);
    for (int y = 0; y < graded.rows; ++y) {
        const cv::Vec3b *in = graded.ptr<cv::Vec3b>(y);
        cv::Vec3f *out = rgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < graded.cols; ++x)
            for (int c = 0; c < 3; ++c) out[x][c] = static_cast<float>(in[x][c]) / 255.0f;
    }
    return rgb;
}

// auto_settings.py:375 and 382. The 12-entry cache is the module cache _GRADE_CACHE.
cv::Mat gradeRgb(const cv::Mat &image, const PanelValues &values, const std::string &curve, const std::string &develop) {
    struct Entry {
        std::string key;
        cv::Mat rgb;
    };
    static std::vector<Entry> cache;
    const std::string key = prefixed(fpk::img::sha256Hex(imageBytes(image))) + prefixed(std::to_string(image.cols)) +
                            prefixed(std::to_string(image.rows)) + prefixed(valuesKey(values)) + prefixed(curve) +
                            prefixed(develop);
    for (const Entry &entry : cache) {
        // A cropped grade is stored but not reused: Python checks the cached shape against image.size.
        if (entry.key == key && entry.rgb.cols == image.cols && entry.rgb.rows == image.rows) return entry.rgb.clone();
    }
    const std::string curveArg = curve.empty() ? std::string() : curve;
    const std::string developArg = develop.empty() ? std::string() : develop;
    const cv::Mat graded = applyGrade(image, panelJson(values), curveArg, developArg, 0);
    cv::Mat rgb = unitFromU8(graded);
    cache.push_back(Entry{key, rgb.clone()});
    if (cache.size() > 12) cache.erase(cache.begin());
    return rgb.clone();
}

// dict(values) then bias added in bias insertion order. 0 is a Python int.
PanelValues combine(const PanelValues &values, const PanelValues &bias) {
    PanelValues combined = values;
    for (const auto &item : bias) {
        bool found = false;
        for (auto &have : combined) {
            if (have.first != item.first) continue;
            have.second.n = have.second.n + item.second.n;
            have.second.isInt = have.second.isInt && item.second.isInt;
            found = true;
            break;
        }
        if (!found) combined.push_back(item);
    }
    return combined;
}

std::string hslDevelop(const std::string &develop, const Hsl *hsl) {
    if (hsl == nullptr || hsl->empty()) return develop;
    std::string rows;
    for (std::size_t i = 0; i < hsl->size(); ++i) {
        if (i) rows += ';';
        const auto &band = (*hsl)[i];
        rows += band.first + ":" + std::to_string(band.second.hue) + "," + std::to_string(band.second.saturation) + "," +
                std::to_string(band.second.luminance);
    }
    const std::string hslPart = "hsl=" + rows;
    if (develop.empty()) return hslPart;
    return develop + "|" + hslPart;
}

// Householder QR for the m×2 lstsq in balance. The ridge makes both singular values
// >= 0.004, so gelsd's rcond cutoff does not drop a column.
// The same sequence in the desktop venv (NumPy 2.4.4), 200 balance-like 3-row
// systems plus the 0.004 ridge: worst relative 8.1e-15, 0 round() flips.
// The C++ of that sequence was NOT RUN.
void lstsq2(std::vector<std::array<double, 2>> &matrix, std::vector<double> &wanted, double &x0, double &x1) {
    const int m = static_cast<int>(matrix.size());
    const int n = 2;
    for (int k = 0; k < n; ++k) {
        double norm = 0.0;
        for (int i = k; i < m; ++i) norm = std::hypot(norm, matrix[static_cast<std::size_t>(i)][k]);
        if (norm == 0.0) continue;
        const double sign = matrix[static_cast<std::size_t>(k)][k] >= 0.0 ? 1.0 : -1.0;
        std::vector<double> reflector(static_cast<std::size_t>(m - k));
        for (int i = k; i < m; ++i) reflector[static_cast<std::size_t>(i - k)] = matrix[static_cast<std::size_t>(i)][k];
        reflector[0] += sign * norm;
        double reflectorNorm = 0.0;
        for (double value : reflector) reflectorNorm = std::hypot(reflectorNorm, value);
        if (reflectorNorm == 0.0) continue;
        const double inv = 1.0 / reflectorNorm;
        for (double &value : reflector) value *= inv;
        for (int j = k; j < n; ++j) {
            double dot = 0.0;
            for (int i = 0; i < static_cast<int>(reflector.size()); ++i)
                dot += reflector[static_cast<std::size_t>(i)] * matrix[static_cast<std::size_t>(k + i)][j];
            dot *= 2.0;
            for (int i = 0; i < static_cast<int>(reflector.size()); ++i)
                matrix[static_cast<std::size_t>(k + i)][j] -= dot * reflector[static_cast<std::size_t>(i)];
        }
        double dot = 0.0;
        for (int i = 0; i < static_cast<int>(reflector.size()); ++i)
            dot += reflector[static_cast<std::size_t>(i)] * wanted[static_cast<std::size_t>(k + i)];
        dot *= 2.0;
        for (int i = 0; i < static_cast<int>(reflector.size()); ++i)
            wanted[static_cast<std::size_t>(k + i)] -= dot * reflector[static_cast<std::size_t>(i)];
    }
    x1 = matrix[1][1] != 0.0 ? wanted[1] / matrix[1][1] : 0.0;
    x0 = matrix[0][0] != 0.0 ? (wanted[0] - matrix[0][1] * x1) / matrix[0][0] : 0.0;
}

double warmKept(const std::string &light) {
    if (light == "sunset") return 0.7;
    if (light == "warm") return 0.6;
    if (light == "night") return 0.55;
    if (light == "stage") return 0.7;
    if (light == "mixed") return 0.5;
    if (light == "daylight") return 0.45;
    return 0.12;
}

double wbReach(const std::string &light) {
    if (light == "stage") return 0.35;
    if (light == "mixed") return 0.7;
    return 1.0;
}

std::pair<double, double> wbLimit(const std::string &light) {
    if (light == "stage") return {15.0, 12.0};
    if (light == "mixed") return {28.0, 14.0};
    return {40.0, 16.0};
}

bool peopleScene(const std::string &scene) {
    return scene == "portrait" || scene == "group" || scene == "backlit";
}

// math.copysign(max(0, abs(value) - band), value). A zero excess keeps the sign of value.
double beyond(double value, double band) {
    return std::copysign(std::max(0.0, std::fabs(value) - band), value);
}

PanelValues overrideSliders(const PanelValues &values, const std::optional<double> &warmth,
                            const std::optional<double> &tint) {
    PanelValues out = values;
    auto set = [&](const char *name, double number) {
        for (auto &item : out) {
            if (item.first != name) continue;
            item.second.n = number;
            item.second.isInt = false;
            return;
        }
        out.emplace_back(name, PanelNumber{number, false});
    };
    if (warmth) set("warmth", *warmth);
    if (tint) set("tint", *tint);
    return out;
}

double taken(const std::map<std::string, double> &values, const std::string &name, double fallback) {
    const auto it = values.find(name);
    return it == values.end() ? fallback : it->second;
}

// Python round(value) with no ndigits, via pyjson.h roundInt. Ties to even.
int pythonRoundToInt(double value) {
    const std::int64_t rounded = roundInt(value);
    if (rounded > static_cast<std::int64_t>(std::numeric_limits<int>::max()) ||
        rounded < static_cast<std::int64_t>(std::numeric_limits<int>::min()))
        throw std::runtime_error("OverflowError: Python int exceeds C int");
    return static_cast<int>(rounded);
}

std::vector<float> channel(const cv::Mat &rgb, const cv::Mat &mask, int index, bool linear) {
    std::vector<float> values;
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *row = rgb.ptr<cv::Vec3f>(y);
        const std::uint8_t *keep = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            if (!keep[x]) continue;
            float sample = row[x][index];
            if (linear) sample = toLinear1(sample);
            values.push_back(sample);
        }
    }
    return values;
}

}  // namespace

// auto_settings.py:397. hsl nullptr is None. Defined here because balance renders through it
// and pending/auto_settings_api.h declares this exact function with no definition yet.
cv::Mat render(const WorkCopy &work, const PanelValues &values, const Hsl *hsl) {
    if (work.image.empty() || (work.image.type() != CV_8UC3 && work.image.type() != CV_32FC3))
        throw std::runtime_error("render: work image is not RGB");
    if (work.image.type() != CV_8UC3)
        throw std::runtime_error("NOT-PORTED: render image is not uint8 RGB (PIL Image.tobytes)");
    const PanelValues combined = combine(values, work.bias);
    const std::string develop = hslDevelop(work.develop, hsl);
    return gradeRgb(work.image, combined, "", develop);
}

// auto_settings.py:409
std::map<std::string, double> cast(const cv::Mat &rgb, const WorkCopy &work) {
    requireFloatRgb(rgb, "cast");
    requireBoolMask(work.greyMask, rgb, "cast grey");
    requireBoolMask(work.skinMask, rgb, "cast skin");
    std::map<std::string, double> out;
    if (!work.greyMask.empty() && maskCount(work.greyMask) > 0) {
        float means[3];
        for (int c = 0; c < 3; ++c) {
            const std::vector<float> linear = channel(rgb, work.greyMask, c, true);
            means[c] = std::max(fpk::npy::meanF32(linear), static_cast<float>(1e-4));
        }
        float logs[3];
        for (int c = 0; c < 3; ++c) logs[c] = std::log2(means[c]);
        out["warm"] = static_cast<double>(logs[0] - logs[2]);
        const float mid = (logs[0] + logs[2]) / 2.0f;
        out["green"] = static_cast<double>(logs[1] - mid);
    }
    if (!work.skinMask.empty()) {
        std::vector<cv::Vec3f> picked;
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3f *row = rgb.ptr<cv::Vec3f>(y);
            const std::uint8_t *keep = work.skinMask.ptr<std::uint8_t>(y);
            for (int x = 0; x < rgb.cols; ++x)
                if (keep[x]) picked.push_back(row[x]);
        }
        cv::Mat row(1, static_cast<int>(picked.size()), CV_32FC3);
        if (!picked.empty()) {
            cv::Vec3f *dst = row.ptr<cv::Vec3f>(0);
            for (std::size_t i = 0; i < picked.size(); ++i) dst[i] = picked[i];
        }
        // _lab(rgb[mask][None, :, :]). lab() is auto_settings.py:153, defined in auto_colour.cpp.
        const cv::Mat labImage = lab(row);
        std::vector<float> aChannel;
        std::vector<float> bChannel;
        aChannel.reserve(picked.size());
        bChannel.reserve(picked.size());
        if (!labImage.empty()) {
            const cv::Vec3f *labRow = labImage.ptr<cv::Vec3f>(0);
            for (int x = 0; x < labImage.cols; ++x) {
                aChannel.push_back(labRow[x][1]);
                bChannel.push_back(labRow[x][2]);
            }
        }
        const double a = static_cast<double>(fpk::npy::meanF32(aChannel));
        const double b = static_cast<double>(fpk::npy::meanF32(bChannel));
        const double theta = radians(kSkinHue);
        const double sine = std::sin(theta);
        const double cosine = std::cos(theta);
        out["skin"] = a * sine - b * cosine;
        out["skinAlong"] = a * cosine + b * sine;
        out["skinHue"] = pyMod(degreesOf(std::atan2(b, a)), 360.0);
        out["skinChroma"] = std::hypot(a, b);
    }
    return out;
}

// auto_settings.py:430
double hueGap(double hue) { return pyMod(hue - kSkinHue + 180.0, 360.0) - 180.0; }

// auto_settings.py:435
BalanceResult balance(const WorkCopy &work, const SceneReading &reading, const PanelValues &values,
                      const std::optional<std::pair<double, double>> &anchor) {
    const double step = 25.0;
    const std::map<std::string, double> base = cast(render(work, values, nullptr), work);
    BalanceResult early;
    if (base.empty()) return early;
    const std::map<std::string, double> warmProbe =
        cast(render(work, overrideSliders(values, step, std::nullopt), nullptr), work);
    const std::map<std::string, double> tintProbe =
        cast(render(work, overrideSliders(values, std::nullopt, step), nullptr), work);

    const double greyShare = work.greyMask.empty() ? 0.0 : maskMean(work.greyMask);
    const double greyWeight = base.count("warm") ? std::min(1.0, greyShare / 0.04) : 0.0;
    double skinWeight = 0.0;
    if (base.count("skin") && !work.skinMask.empty()) {
        skinWeight = std::min(1.0, static_cast<double>(maskCount(work.skinMask)) / 150.0);
        skinWeight *= peopleScene(reading.scene) ? 1.4 : 1.0;
        const double gap = std::fabs(hueGap(base.at("skinHue")));
        skinWeight *= clipDouble(1.0 - (gap - 20.0) / 30.0, 0.0, 1.0);
        skinWeight *= clipDouble((base.at("skinChroma") - 6.0) / 8.0, 0.0, 1.0);
    }
    if (greyWeight == 0.0 && skinWeight == 0.0) {
        early.cast = base;
        return early;
    }

    double kept = warmKept(reading.light);
    if (reading.scene == "sunset") kept = std::max(kept, warmKept("sunset"));
    if (reading.scene == "indoorWarm") kept = std::max(kept, warmKept("warm"));

    std::vector<std::array<double, 2>> slopes;
    std::vector<double> targets;
    std::vector<double> weights;
    auto add = [&](const std::string &name, double target, double weight, double scale) {
        if (!base.count(name) || weight <= 0.0) return;
        slopes.push_back({(warmProbe.at(name) - base.at(name)) / step, (tintProbe.at(name) - base.at(name)) / step});
        targets.push_back(target - base.at(name));
        weights.push_back(weight / scale);
    };

    const double warmNow = taken(base, "warm", 0.0);
    const double greenNow = taken(base, "green", 0.0);
    const double warmExcess = beyond(warmNow, kWarmDeadband);
    add("warm", warmNow - warmExcess * (1.0 - (warmNow > 0.0 ? kept : 0.15)), greyWeight, 0.25);
    add("green", greenNow - beyond(greenNow, kGreenDeadband) * 0.7, greyWeight, 0.15);
    if (base.count("skin")) {
        const double hueNow = pyMod(base.at("skinHue") + 180.0, 360.0) - 180.0;
        const double hueWant = std::min(std::max(hueNow, kSkinWedgeLo), kSkinWedgeHi);
        const double skinWant = base.at("skinChroma") * std::sin(radians(kSkinHue - hueWant));
        add("skin", skinWant, skinWeight, 9.0);
    }
    if (slopes.empty()) {
        early.cast = base;
        return early;
    }

    std::vector<std::array<double, 2>> matrix;
    std::vector<double> wanted;
    matrix.reserve(slopes.size() + 2);
    wanted.reserve(slopes.size() + 2);
    for (std::size_t i = 0; i < slopes.size(); ++i) {
        matrix.push_back({slopes[i][0] * weights[i], slopes[i][1] * weights[i]});
        wanted.push_back(targets[i] * weights[i]);
    }
    matrix.push_back({0.004, 0.0});
    matrix.push_back({0.0, 0.004});
    wanted.push_back(0.0);
    wanted.push_back(0.0);
    double solvedWarm = 0.0;
    double solvedTint = 0.0;
    lstsq2(matrix, wanted, solvedWarm, solvedTint);

    const double reach = wbReach(reading.light);
    const std::pair<double, double> limits = wbLimit(reading.light);
    double warmth = clipDouble(solvedWarm * reach, -limits.first, limits.first);
    double tint = clipDouble(solvedTint * reach, -limits.second, limits.second);
    if (anchor && std::fabs(warmth - anchor->first) <= 15.0 && std::fabs(tint - anchor->second) <= 12.0) {
        warmth = 0.3 * warmth + 0.7 * anchor->first;
        tint = 0.3 * tint + 0.7 * anchor->second;
    }
    std::map<std::string, double> final =
        cast(render(work, overrideSliders(values, warmth, tint), nullptr), work);
    for (int pass = 0; pass < 2; ++pass) {
        if (!final.count("skinHue") || final.at("skinChroma") < 6.0) break;
        const bool tooCold = final.at("skinAlong") < 8.0 && warmth < 0.0;
        const bool tooGreen = hueGap(final.at("skinHue")) > 22.0 && tint < 0.0;
        const bool tooGrey = final.at("skinChroma") < 0.65 * taken(base, "skinChroma", 0.0);
        if (!(tooCold || tooGreen || tooGrey)) break;
        if (tooCold || tooGrey) warmth *= 0.5;
        if (tooGreen || tooGrey) tint *= 0.5;
        final = cast(render(work, overrideSliders(values, warmth, tint), nullptr), work);
    }
    BalanceResult result;
    result.warmth = pythonRoundToInt(warmth);
    result.tint = pythonRoundToInt(tint);
    result.cast = std::move(final);
    return result;
}

// auto_settings.py:326. Defined in auto_exposure.cpp. This unit does not include that
// header: it declares a second SceneReading.
cv::Mat greyPixels(const cv::Mat &rgb, const cv::Mat *exclude);

// auto_settings.py:535
std::pair<int, int> neutralBalance(const cv::Mat &rgb, const SceneReading &reading) {
    requireFloatRgb(rgb, "neutralBalance");
    cv::Mat image(rgb.rows, rgb.cols, CV_8UC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3b *out = image.ptr<cv::Vec3b>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                float value = in[x][c];
                if (std::isnan(value)) {
                    out[x][c] = 0;
                    continue;
                }
                if (value < 0.0f) value = 0.0f;
                if (value > 1.0f) value = 1.0f;
                const float scaled = value * 255.0f;
                int byte = static_cast<int>(scaled);
                if (byte < 0) byte = 0;
                if (byte > 255) byte = 255;
                out[x][c] = static_cast<std::uint8_t>(byte);
            }
        }
    }
    WorkCopy work;
    work.image = image;
    work.greyMask = greyPixels(rgb, nullptr);
    const BalanceResult solved = balance(work, reading, {}, std::nullopt);
    return {solved.warmth, solved.tint};
}

}  // namespace fpk::edit
