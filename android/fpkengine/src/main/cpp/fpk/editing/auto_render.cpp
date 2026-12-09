#include "auto_render.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "grade.h"
#include "npy.h"
#include "panel.h"
#include "pyjson.h"

namespace fpk::edit {

namespace {

using Json = fpk::editjson::Json;

[[noreturn]] void notPorted(const char *reason) { throw std::runtime_error(std::string("NOT-PORTED: ") + reason); }

bool isObject(const Json &value) { return value.type == Json::Type::Object; }

bool dictTruthy(const Json &value) { return isObject(value) && !value.o.empty(); }

bool dictTruthy(const std::optional<Json> &value) { return value && dictTruthy(*value); }

const Json *findNumber(const Json &obj, const std::string &key) {
    if (!isObject(obj)) return nullptr;
    const Json *node = obj.find(key);
    if (!node || node->type != Json::Type::Number) return nullptr;
    return node;
}

double getNumber(const Json &obj, const std::string &key, double fallback) {
    const Json *node = findNumber(obj, key);
    if (!node) return fallback;
    if (!std::isfinite(node->n)) notPorted("non-finite slider");
    return node->n;
}

// Python int(x): truncate toward zero. Slider values fit in a 32-bit int.
int pyTrunc(double value) {
    if (!std::isfinite(value) || value > 2147483647.0 || value < -2147483648.0) notPorted("slider int out of range");
    return static_cast<int>(value);
}

// int(mapping.get(key, 0))
int pyIntGet(const Json &obj, const std::string &key) { return pyTrunc(getNumber(obj, key, 0)); }

// int(mapping.get(key) or 0). Zero and a missing key are both 0. A non-zero float is truncated.
int pyIntOrZero(const Json &obj, const std::string &key) {
    const Json *node = findNumber(obj, key);
    if (!node || node->n == 0.0) return 0;
    return pyTrunc(node->n);
}

void setNumber(Json &obj, const std::string &key, double value) {
    if (!isObject(obj)) {
        obj = Json{};
        obj.type = Json::Type::Object;
    }
    for (auto &item : obj.o) {
        if (item.first == key) {
            item.second = Json{};
            item.second.type = Json::Type::Number;
            item.second.n = value;
            return;
        }
    }
    Json number;
    number.type = Json::Type::Number;
    number.n = value;
    obj.o.emplace_back(key, std::move(number));
}

Json emptyObject() {
    Json obj;
    obj.type = Json::Type::Object;
    return obj;
}

// dict(parametric or {})
Json copyParamOrEmpty(const std::optional<Json> &parametric) {
    if (dictTruthy(parametric)) return *parametric;
    return emptyObject();
}

std::string joinPieces(const std::string &left, const std::string &right, char sep) {
    if (left.empty()) return right;
    if (right.empty()) return left;
    std::string out;
    out.reserve(left.size() + right.size() + 1);
    out += left;
    out.push_back(sep);
    out += right;
    return out;
}

// np.asarray(uint8 RGB, dtype=float32) / 255.0, and the same divide after apply_grade.
// NumPy 2 keeps this in float32. Each byte widens exactly, then one float32 divide.
cv::Mat u8ToUnit(const cv::Mat &u8) {
    if (u8.type() != CV_8UC3) notPorted("image is not RGB uint8");
    cv::Mat out(u8.rows, u8.cols, CV_32FC3);
    for (int y = 0; y < u8.rows; ++y) {
        const cv::Vec3b *in = u8.ptr<cv::Vec3b>(y);
        cv::Vec3f *row = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < u8.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float widened = static_cast<float>(in[x][c]);
                row[x][c] = widened / 255.0f;
            }
        }
    }
    return out;
}

void requireF32(const cv::Mat &rgb, const char *what) {
    if (rgb.type() != CV_32FC3 || rgb.rows < 1 || rgb.cols < 1) notPorted(what);
}

// np.clip(rgb, 0.0, 1.0).astype(float32). NaN stays NaN, matching np.clip.
cv::Mat clip01(const cv::Mat &rgb) {
    requireF32(rgb, "rgb is not float32 RGB");
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *row = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float v = in[x][c];
                if (v < 0.f) row[x][c] = 0.f;
                else if (v > 1.f) row[x][c] = 1.f;
                else row[x][c] = v;
            }
        }
    }
    return out;
}

// _lab, auto_settings.py:153. Private: other auto_* units share this name, and
// auto_settings.h does not declare it. Same cvtColor, same dtype.
cv::Mat labOf(const cv::Mat &rgb) {
    const cv::Mat clipped = clip01(rgb);
    cv::Mat lab;
    cv::cvtColor(clipped, lab, cv::COLOR_RGB2Lab);
    if (lab.type() != CV_32FC3) notPorted("COLOR_RGB2LAB did not return float32");
    return lab;
}

// (np.clip(rgb, 0, 1) * 255.0).astype(np.uint8). Truncate, and NaN becomes 0
// (NumPy's cast, which warns). Values are in [0, 255] after the clip.
uint8_t peakChannel(float v) {
    if (v < 0.f) v = 0.f;
    else if (v > 1.f) v = 1.f;
    else if (!std::isfinite(v)) return 0;
    const float scaled = v * 255.0f;
    if (!std::isfinite(scaled) || scaled <= 0.f) return 0;
    if (scaled >= 255.0f) return 255;
    return static_cast<uint8_t>(scaled);
}

uint8_t peakOf(const cv::Vec3f &pix) {
    return std::max(peakChannel(pix[0]), std::max(peakChannel(pix[1]), peakChannel(pix[2])));
}

// np.percentile(..., 99.0) on a float32 array. NumPy 2.4:
//   q = true_divide(99.0, 100) in float64
//   virtual index = (n - 1) * q in float64
//   lerp of the two float32 order statistics, Python float weight, result stays float32
//   (b - (b - a) * (1 - t) when t >= 0.5, else a + (b - a) * t)
float percentile99(const cv::Mat &shown) {
    requireF32(shown, "percentile image is not float32 RGB");
    const size_t n = static_cast<size_t>(shown.rows) * static_cast<size_t>(shown.cols);
    std::vector<float> peaks;
    peaks.reserve(n);
    for (int y = 0; y < shown.rows; ++y) {
        const cv::Vec3f *row = shown.ptr<cv::Vec3f>(y);
        for (int x = 0; x < shown.cols; ++x) {
            const float a = row[x][0], b = row[x][1], c = row[x][2];
            if (std::isnan(a) || std::isnan(b) || std::isnan(c)) return std::numeric_limits<float>::quiet_NaN();
            peaks.push_back(std::max(a, std::max(b, c)));
        }
    }
    for (float v : peaks)
        if (std::isnan(v)) return std::numeric_limits<float>::quiet_NaN();
    if (peaks.empty()) return std::numeric_limits<float>::quiet_NaN();
    std::sort(peaks.begin(), peaks.end());
    const double q = 99.0 / 100.0;
    const double virtualIndex = (static_cast<double>(peaks.size()) - 1.0) * q;
    if (!(virtualIndex < static_cast<double>(peaks.size() - 1))) return peaks.back();
    if (virtualIndex < 0.0) return peaks.front();
    const double previous = std::floor(virtualIndex);
    const size_t lo = static_cast<size_t>(previous);
    const size_t hi = lo + 1;
    const double t = virtualIndex - previous;
    const float left = peaks[lo];
    const float right = peaks[hi];
    const float diff = right - left;
    if (t >= 0.5) {
        const float scale = static_cast<float>(1.0 - t);
        const float prod = diff * scale;
        return right - prod;
    }
    const float scale = static_cast<float>(t);
    const float prod = diff * scale;
    return left + prod;
}

// PIL Image.tobytes() for RGB: packed rows, no stride padding.
std::vector<uint8_t> packedBytes(const cv::Mat &image) {
    if (image.type() != CV_8UC3) notPorted("grade image is not RGB uint8");
    std::vector<uint8_t> bytes(static_cast<size_t>(image.rows) * static_cast<size_t>(image.cols) * 3u);
    const size_t rowBytes = static_cast<size_t>(image.cols) * 3u;
    for (int y = 0; y < image.rows; ++y)
        std::memcpy(bytes.data() + static_cast<size_t>(y) * rowBytes, image.ptr(y), rowBytes);
    return bytes;
}

std::string itemKey(const Json &values) {
    std::vector<std::pair<std::string, uint64_t>> rows;
    if (isObject(values)) {
        rows.reserve(values.o.size());
        for (const auto &item : values.o) {
            if (item.second.type != Json::Type::Number) notPorted("grade value is not a number");
            uint64_t bits = 0;
            const double number = item.second.n;
            std::memcpy(&bits, &number, sizeof bits);
            rows.emplace_back(item.first, bits);
        }
    }
    std::sort(rows.begin(), rows.end());
    std::string text;
    for (const auto &row : rows) {
        text += row.first;
        text.push_back('=');
        for (int shift = 60; shift >= 0; shift -= 4)
            text.push_back("0123456789abcdef"[static_cast<int>((row.second >> shift) & 0xfull)]);
        text.push_back('\n');
    }
    return text;
}

// _grade_rgb cache, auto_settings.py:370-394. The key is the packed RGB bytes
// (PIL tobytes, the same bytes sha256 covers) plus the sorted slider bits, curve,
// and develop. Equality of those bytes is the same hit test as a correct digest.
// The 12-slot list is this unit's calls only. apply_grade reseeds grain from
// GRAIN_SEED (grade.py), so a hit returns the same float32 pixels as computing again.
// The shape-mismatch path that appends a duplicate key and then drops the live
// entry on eviction is not reproduced: this render does not crop, so the result
// keeps the source size and the hit path is the one that runs.
struct GradeCache {
    struct Entry {
        std::vector<uint8_t> bytes;
        int width = 0;
        int height = 0;
        std::string items;
        std::string curve;
        std::string develop;
        cv::Mat rgb;
    };
    std::vector<Entry> order;
};

GradeCache &gradeCache() {
    static GradeCache cache;
    return cache;
}

bool sameKey(const GradeCache::Entry &entry, const std::vector<uint8_t> &bytes, int width, int height,
             const std::string &items, const std::string &curve, const std::string &develop) {
    return entry.width == width && entry.height == height && entry.bytes == bytes && entry.items == items &&
           entry.curve == curve && entry.develop == develop;
}

// _grade_rgb miss path: apply_grade, then float32(uint8) / 255.0, then a copy.
cv::Mat gradeRgb(const cv::Mat &image, const Json &values, const std::string &curve, const std::string &develop) {
    const std::vector<uint8_t> bytes = packedBytes(image);
    const std::string items = itemKey(values);
    const std::string curveKey = curve;
    const std::string developKey = develop;
    GradeCache &cache = gradeCache();
    for (auto it = cache.order.rbegin(); it != cache.order.rend(); ++it) {
        if (!sameKey(*it, bytes, image.cols, image.rows, items, curveKey, developKey)) continue;
        if (it->rgb.cols == image.cols && it->rgb.rows == image.rows) return it->rgb.clone();
    }
    const cv::Mat graded = applyGrade(image, values, curve, develop, 0);
    cv::Mat rgb = u8ToUnit(graded);
    GradeCache::Entry entry;
    entry.bytes = bytes;
    entry.width = image.cols;
    entry.height = image.rows;
    entry.items = items;
    entry.curve = curveKey;
    entry.develop = developKey;
    entry.rgb = rgb;
    cache.order.push_back(std::move(entry));
    if (cache.order.size() > 12) cache.order.erase(cache.order.begin());
    return rgb.clone();
}

Json addBias(const Json &values, const Json &bias) {
    Json combined = isObject(values) ? values : emptyObject();
    if (!isObject(combined)) combined = emptyObject();
    if (!isObject(bias)) return combined;
    for (const auto &item : bias.o) {
        if (item.second.type != Json::Type::Number || !std::isfinite(item.second.n)) notPorted("bias value is not a finite number");
        const double current = getNumber(combined, item.first, 0);
        setNumber(combined, item.first, current + item.second.n);
    }
    return combined;
}

// _render, auto_settings.py:397. hsl insertion order is the develop string order.
cv::Mat renderWork(WorkCopy &work, const Json &values, const Json &hsl) {
    const Json combined = addBias(values, work.bias);
    std::string develop = work.develop;
    if (dictTruthy(hsl)) {
        std::string rows;
        for (const auto &band : hsl.o) {
            if (!isObject(band.second)) notPorted("hsl row is not an object");
            if (!rows.empty()) rows.push_back(';');
            rows += band.first;
            rows.push_back(':');
            rows += std::to_string(pyIntGet(band.second, "hue"));
            rows.push_back(',');
            rows += std::to_string(pyIntGet(band.second, "saturation"));
            rows.push_back(',');
            rows += std::to_string(pyIntGet(band.second, "luminance"));
        }
        develop = joinPieces(develop, "hsl=" + rows, '|');
    }
    return gradeRgb(work.image, combined, "", develop);
}

struct DevelopRestore {
    std::string &slot;
    std::string saved;
    explicit DevelopRestore(std::string &slot) : slot(slot), saved(slot) {}
    ~DevelopRestore() { slot = saved; }
};

bool endOn(const Json &parametric) {
    for (const char *name : {"shadows", "darks", "lights", "highlights"}) {
        const Json *node = findNumber(parametric, name);
        if (node && node->n != 0.0) return true;
    }
    return false;
}

}  // namespace

std::optional<Json> evenParametric(std::optional<Json> parametric) {
    // if not parametric: return parametric. None and {} are both false.
    if (!dictTruthy(parametric)) return parametric;
    const int lights = pyIntOrZero(*parametric, "lights");
    const int darks = pyIntOrZero(*parametric, "darks");
    const int floor = -(lights + 4);
    if (darks < floor) setNumber(*parametric, "darks", static_cast<double>(floor));
    return parametric;
}

double meanL(const cv::Mat &rgb) {
    const cv::Mat lab = labOf(rgb);
    std::vector<float> ell;
    ell.reserve(static_cast<size_t>(lab.rows) * static_cast<size_t>(lab.cols));
    for (int y = 0; y < lab.rows; ++y) {
        const cv::Vec3f *row = lab.ptr<cv::Vec3f>(y);
        for (int x = 0; x < lab.cols; ++x) ell.push_back(row[x][0]);
    }
    if (ell.empty()) notPorted("mean of an empty picture");
    return static_cast<double>(fpk::npy::meanF32(ell));
}

std::pair<double, double> detailLost(const cv::Mat &before, const cv::Mat &after) {
    requireF32(before, "detailLost before is not float32 RGB");
    requireF32(after, "detailLost after is not float32 RGB");
    if (before.rows != after.rows || before.cols != after.cols) notPorted("detailLost pictures differ in size");
    std::int64_t blownCount = 0;
    std::int64_t crushedCount = 0;
    const std::int64_t n = static_cast<std::int64_t>(before.rows) * static_cast<std::int64_t>(before.cols);
    for (int y = 0; y < before.rows; ++y) {
        const cv::Vec3f *startRow = before.ptr<cv::Vec3f>(y);
        const cv::Vec3f *endRow = after.ptr<cv::Vec3f>(y);
        for (int x = 0; x < before.cols; ++x) {
            const int start = peakOf(startRow[x]);
            const int end = peakOf(endRow[x]);
            if (end >= 254 && start < 250) ++blownCount;
            if (end <= 4 && start > 8) ++crushedCount;
        }
    }
    if (n == 0) {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        return {nan, nan};
    }
    // bool.mean() is the integer count divided by n in float64, then Python does * 100.0.
    // (count / n) * 100, not 100 / n: those differ by 1 ulp (NumPy 2.4).
    const double blown = (static_cast<double>(blownCount) / static_cast<double>(n)) * 100.0;
    const double crushed = (static_cast<double>(crushedCount) / static_cast<double>(n)) * 100.0;
    return {blown, crushed};
}

cv::Mat panelRgb(WorkCopy &work, const Json &panel) {
    const EngineInputs inputs = panelToEngine(panel);
    const Json grade = addBias(inputs.grade, work.bias);
    std::string develop = inputs.develop;
    if (!work.develop.empty()) develop = joinPieces(work.develop, develop, '|');
    return gradeRgb(work.image, grade, inputs.curve, develop);
}

cv::Mat budgetedRender(WorkCopy &work, const Json *values, const Json *hsl, const Json *panel) {
    if (panel) return panelRgb(work, *panel);
    const Json noValues = emptyObject();
    const Json noHsl = emptyObject();
    const Json &useValues = (values && dictTruthy(*values)) ? *values : noValues;
    const Json &useHsl = hsl ? *hsl : noHsl;
    return renderWork(work, useValues, useHsl);
}

cv::Mat renderNatural(WorkCopy &work, const Json &values, const Json &hsl, const std::optional<Json> &parametric) {
    DevelopRestore restore(work.develop);
    if (dictTruthy(parametric) && endOn(*parametric)) {
        Json edit = emptyObject();
        Json curvesOn;
        curvesOn.type = Json::Type::Bool;
        curvesOn.b = true;
        edit.o.emplace_back("curvesOn", std::move(curvesOn));
        edit.o.emplace_back("parametric", *parametric);
        const std::string part = parametricPart(edit);
        if (!part.empty()) work.develop = joinPieces(restore.saved, part, '|');
    }
    return budgetedRender(work, &values, &hsl, nullptr);
}

cv::Mat naturalRenderCheck(WorkCopy &work, Json &values, const Json &hsl, std::optional<Json> &parametric,
                           const std::string &intent) {
    if (!isObject(values)) notPorted("values is not an object");
    const cv::Mat before = u8ToUnit(work.image);
    cv::Mat shown = renderNatural(work, values, hsl, parametric);
    const std::pair<double, double> lost = detailLost(before, shown);
    const double blown = lost.first;
    const double crushed = lost.second;
    const double plainL = meanL(before);
    const double gradedL = meanL(shown);
    const bool needsClip = blown > 0.3 || crushed > 0.5;
    const bool needsLift = intent != "low" && plainL < 75.0 && (plainL - gradedL) > 1.0;
    if (needsClip || needsLift) {
        const Json savedValues = values;
        // dict(parametric) if parametric else None. {} is false, so it saves None.
        std::optional<Json> savedParametric;
        if (dictTruthy(parametric)) savedParametric = *parametric;
        if (blown > 0.3 || crushed > 0.5) {
            Json fresh = copyParamOrEmpty(parametric);
            setNumber(fresh, "lights", 0);
            if (getNumber(values, "whites", 0) > 0.0) setNumber(values, "whites", 0);
            if (pyIntGet(fresh, "highlights") < -10) setNumber(fresh, "highlights", -10);
            const int held = std::min(pyIntGet(values, "highlights"), -40);
            setNumber(values, "highlights", static_cast<double>(held));
            parametric = std::move(fresh);
        }
        if (needsLift && blown <= 0.3) {
            Json fresh = copyParamOrEmpty(parametric);
            const int darks = std::min(16, pyIntGet(fresh, "darks") + 8);
            setNumber(fresh, "darks", static_cast<double>(darks));
            if (blown == 0.0) {
                const int lights = std::min(10, pyIntGet(fresh, "lights") + 4);
                setNumber(fresh, "lights", static_cast<double>(lights));
            }
            if (blown == 0.0) {
                const double top = static_cast<double>(percentile99(shown));
                if (top < 0.90) {
                    const double exposure = getNumber(values, "exposure", 0);
                    const double bumped = std::min(100.0, exposure + 3.0);
                    setNumber(values, "exposure", fpk::edit::round(bumped, 1));
                }
            }
            parametric = std::move(fresh);
        }
        parametric = evenParametric(std::move(parametric));
        cv::Mat retried = renderNatural(work, values, hsl, parametric);
        const std::pair<double, double> after = detailLost(before, retried);
        const bool worseWhite = after.first > 0.3 && after.first > blown + 0.05;
        const bool worseBlack = after.second > 0.5 && after.second > crushed + 0.05;
        if (worseWhite || worseBlack) {
            values = savedValues;
            parametric = std::move(savedParametric);
        } else {
            shown = std::move(retried);
        }
    }
    return shown;
}

}  // namespace fpk::edit
