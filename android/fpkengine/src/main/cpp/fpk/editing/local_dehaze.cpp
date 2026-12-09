#include "local_dehaze.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "edit_blob.h"
#include "json_util.h"
#include "npy.h"
#include "working_space.h"

namespace fpk::edit {

namespace {

// Python 3 round() with ndigits omitted: half to even.
// pyjson.h (agent 44) is not in this tree. This is that round for _pixels only.
int pythonRoundInt(double value) {
    if (!std::isfinite(value)) throw std::runtime_error("NOT-PORTED: Python round() of a non-finite number");
    if (value >= 2147483648.0 || value <= -2147483649.0)
        throw std::runtime_error("NOT-PORTED: Python round() does not fit in int");
    const double down = std::floor(value);
    const double diff = value - down;
    long whole;
    if (diff > 0.5) whole = static_cast<long>(std::ceil(value));
    else if (diff < 0.5) whole = static_cast<long>(down);
    else {
        const long floorInt = static_cast<long>(down);
        whole = (floorInt % 2 == 0) ? floorInt : floorInt + 1;
    }
    return static_cast<int>(whole);
}

// _pixels: max(1, int(round(fraction * max(rgb.shape[:2])))).
int pixels(double fraction, const cv::Mat &rgb) {
    const double product = fraction * static_cast<double>(std::max(rgb.rows, rgb.cols));
    return std::max(1, pythonRoundInt(product));
}

// _box: cv2.blur(x, (size, size)). Default anchor, BORDER_DEFAULT (BORDER_REFLECT_101).
cv::Mat box(const cv::Mat &x, int size) {
    if (x.type() != CV_32F || x.channels() != 1)
        throw std::runtime_error("NOT-PORTED: dehaze box blur expects a float32 plane");
    if (size < 1) throw std::runtime_error("NOT-PORTED: cv2.blur kernel size < 1");
    cv::Mat out;
    cv::blur(x, out, cv::Size(size, size));
    if (out.type() != CV_32F) throw std::runtime_error("NOT-PORTED: cv::blur did not keep float32");
    return out;
}

cv::Mat mul(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *pa = a.ptr<float>(y);
        const float *pb = b.ptr<float>(y);
        float *po = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) po[x] = pa[x] * pb[x];
    }
    return out;
}

cv::Mat sub(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *pa = a.ptr<float>(y);
        const float *pb = b.ptr<float>(y);
        float *po = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) po[x] = pa[x] - pb[x];
    }
    return out;
}

cv::Mat add(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *pa = a.ptr<float>(y);
        const float *pb = b.ptr<float>(y);
        float *po = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) po[x] = pa[x] + pb[x];
    }
    return out;
}

cv::Mat divf(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *pa = a.ptr<float>(y);
        const float *pb = b.ptr<float>(y);
        float *po = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) po[x] = pa[x] / pb[x];
    }
    return out;
}

// var + eps. The Python float is cast to float32 at this add (NumPy 2 / NEP 50).
cv::Mat addScalar(const cv::Mat &a, float s) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *pa = a.ptr<float>(y);
        float *po = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) po[x] = pa[x] + s;
    }
    return out;
}

// guided(). The trailing astype(float32) does not change values already computed in float32.
cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius, double eps) {
    if (guide.type() != CV_32F || source.type() != CV_32F || guide.size() != source.size())
        throw std::runtime_error("NOT-PORTED: guided expects two float32 planes of the same size");
    if (radius > (std::numeric_limits<int>::max() - 1) / 2)
        throw std::runtime_error("NOT-PORTED: guided radius does not fit in the blur kernel");
    const int size = 2 * radius + 1;
    const cv::Mat meanI = box(guide, size);
    const cv::Mat meanP = box(source, size);
    const cv::Mat cov = sub(box(mul(guide, source), size), mul(meanI, meanP));
    const cv::Mat var = sub(box(mul(guide, guide), size), mul(meanI, meanI));
    const cv::Mat a = divf(cov, addScalar(var, static_cast<float>(eps)));
    const cv::Mat b = sub(meanP, mul(a, meanI));
    return add(mul(box(a, size), guide), box(b, size));
}

// _erode: cv2.erode(x, np.ones((2*window+1, 2*window+1), np.uint8)).
// Default border is BORDER_CONSTANT with the morphology default (outside does not win the minimum).
cv::Mat erodeMin(const cv::Mat &x, int window) {
    if (x.type() != CV_32F || x.channels() != 1)
        throw std::runtime_error("NOT-PORTED: dehaze erode expects a float32 plane");
    if (window < 0 || window > (std::numeric_limits<int>::max() - 1) / 2)
        throw std::runtime_error("NOT-PORTED: erode window does not fit in the kernel");
    const int size = 2 * window + 1;
    cv::Mat out;
    cv::erode(x, out, cv::Mat::ones(size, size, CV_8U));
    if (out.type() != CV_32F) throw std::runtime_error("NOT-PORTED: cv::erode did not keep float32");
    return out;
}

// _luma. Unknown space is KeyError in Python (LUMA[space]).
cv::Mat luma(const cv::Mat &linear, const std::string &space) {
    if (space != SRGB && space != PROPHOTO) throw std::invalid_argument("KeyError: space");
    return lumaSpace(linear, space);
}

// _with_saturation, scalar factor. factor == 1.0 is the Python float compare, before any float32 cast.
cv::Mat withSaturation(const cv::Mat &rgb, double factor, const std::string &space) {
    if (factor == 1.0) return rgb;
    const cv::Mat light = luma(rgb, space);
    const float f = static_cast<float>(factor);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                float d = in[x][c] - L[x];
                d = d * f;
                o[x][c] = L[x] + d;
            }
        }
    }
    return out;
}

// np.power on a float32 image. The exponent is a Python float, cast to float32 (NEP 50), then powf.
void powerF32(cv::Mat &image, double exponent) {
    const float e = static_cast<float>(exponent);
    for (int y = 0; y < image.rows; ++y) {
        cv::Vec3f *p = image.ptr<cv::Vec3f>(y);
        for (int x = 0; x < image.cols; ++x)
            for (int c = 0; c < 3; ++c) p[x][c] = powf(p[x][c], e);
    }
}

// linear.min(axis=2). Three finite values: min(min(r, g), b).
cv::Mat channelMin(const cv::Mat &linear) {
    cv::Mat dark(linear.rows, linear.cols, CV_32F);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *o = dark.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) o[x] = std::min(in[x][0], std::min(in[x][1], in[x][2]));
    }
    return dark;
}

// NumPy 2.4.4 selection.cpp introselect_<float, arg=true>, pivots unused.
// x86 with X86_V3 calls x86simdsortStatic::argselect first and can return a different index order.
// This is the path argquickselect_dispatch does not take (X86_V3 off, or not x86).
int msb(int64_t n) {
    int depth = 0;
    auto unum = static_cast<uint64_t>(n);
    while ((unum >>= 1) != 0) ++depth;
    return depth;
}

void introselect(const float *values, std::vector<int64_t> &tosort, int64_t num, int64_t kth);

void introselectRange(const float *values, std::vector<int64_t> &tosort, int64_t base, int64_t count, int64_t kLocal) {
    std::vector<int64_t> sub(tosort.begin() + base, tosort.begin() + base + count);
    introselect(values, sub, count, kLocal);
    std::copy(sub.begin(), sub.end(), tosort.begin() + base);
}

void introselect(const float *values, std::vector<int64_t> &tosort, int64_t num, int64_t kth) {
    int64_t low = 0;
    int64_t high = num - 1;
    auto at = [&](int64_t i) -> float { return values[tosort[static_cast<size_t>(i)]]; };
    auto swapAt = [&](int64_t i, int64_t j) { std::swap(tosort[static_cast<size_t>(i)], tosort[static_cast<size_t>(j)]); };

    if (kth - low < 3) {
        const int64_t subN = high - low + 1;
        const int64_t subK = kth - low;
        for (int64_t i = 0; i <= subK; ++i) {
            int64_t minidx = i;
            float minval = at(low + i);
            for (int64_t k = i + 1; k < subN; ++k) {
                const float v = at(low + k);
                if (v < minval) {
                    minidx = k;
                    minval = v;
                }
            }
            swapAt(low + i, low + minidx);
        }
        return;
    }
    if (kth == num - 1) {
        int64_t maxidx = low;
        float maxval = at(low);
        for (int64_t k = low + 1; k < num; ++k) {
            const float v = at(k);
            if (!(v < maxval)) {
                maxidx = k;
                maxval = v;
            }
        }
        swapAt(kth, maxidx);
        return;
    }

    int depthLimit = msb(num) * 2;

    auto median3 = [&](int64_t a, int64_t mid, int64_t b) {
        if (at(b) < at(mid)) swapAt(b, mid);
        if (at(b) < at(a)) swapAt(b, a);
        if (at(a) < at(mid)) swapAt(a, mid);
        swapAt(mid, a + 1);
    };

    auto median5 = [&](int64_t base) -> int64_t {
        auto lessAt = [&](int64_t i, int64_t j) { return at(base + i) < at(base + j); };
        auto swap5 = [&](int64_t i, int64_t j) { swapAt(base + i, base + j); };
        if (lessAt(1, 0)) swap5(1, 0);
        if (lessAt(4, 3)) swap5(4, 3);
        if (lessAt(3, 0)) swap5(3, 0);
        if (lessAt(4, 1)) swap5(4, 1);
        if (lessAt(2, 1)) swap5(2, 1);
        if (lessAt(3, 2)) {
            if (lessAt(3, 1)) return 1;
            return 3;
        }
        return 2;
    };

    auto medianOfMedian5 = [&](int64_t base, int64_t count) -> int64_t {
        const int64_t right = count - 1;
        const int64_t nmed = (right + 1) / 5;
        for (int64_t i = 0; i < nmed; ++i) {
            const int64_t subleft = i * 5;
            const int64_t m = median5(base + subleft);
            swapAt(base + subleft + m, base + i);
        }
        if (nmed > 2) introselectRange(values, tosort, base, nmed, nmed / 2);
        return nmed / 2;
    };

    auto unguarded = [&](float pivot, int64_t ll, int64_t hh) -> std::pair<int64_t, int64_t> {
        for (;;) {
            ++ll;
            while (at(ll) < pivot) ++ll;
            --hh;
            while (pivot < at(hh)) --hh;
            if (hh < ll) break;
            swapAt(ll, hh);
        }
        return {ll, hh};
    };

    while (low + 1 < high) {
        int64_t ll = low + 1;
        int64_t hh = high;
        if (depthLimit > 0 || hh - ll < 5) {
            const int64_t mid = low + (high - low) / 2;
            median3(low, mid, high);
        } else {
            const int64_t mid = ll + medianOfMedian5(ll, hh - ll);
            swapAt(mid, low);
            --ll;
            ++hh;
        }
        --depthLimit;
        const float pivot = at(low);
        const std::pair<int64_t, int64_t> part = unguarded(pivot, ll, hh);
        ll = part.first;
        hh = part.second;
        swapAt(low, hh);
        if (hh >= kth) high = hh - 1;
        if (hh <= kth) low = ll;
    }
    if (high == low + 1 && at(high) < at(low)) swapAt(high, low);
}

// np.argpartition(flat, -count)[-count:], in that order. count is in 1..n.
std::vector<int64_t> argpartitionLargest(const float *values, int64_t n, int64_t count) {
    if (count < 1 || count > n) throw std::runtime_error("kth out of bounds");
    std::vector<int64_t> idx(static_cast<size_t>(n));
    for (int64_t i = 0; i < n; ++i) idx[static_cast<size_t>(i)] = i;
    introselect(values, idx, n, n - count);
    return std::vector<int64_t>(idx.end() - count, idx.end());
}

double need(const DehazeParams &p, const char *key) {
    const auto it = p.find(key);
    if (it == p.end()) throw std::runtime_error(std::string("KeyError: ") + key);
    return it->second;
}

// _airlight. mean(axis=0) of the selected rows is float32 pairwise (npy.h meanF32).
// grey = float(air.mean()) is that float32 widened to float64, then cast back at each op.
cv::Vec3f airlight(const cv::Mat &linear, const cv::Mat &dark, const DehazeParams &p) {
    if (!dark.isContinuous() || !linear.isContinuous())
        throw std::runtime_error("NOT-PORTED: airlight expects continuous arrays");
    const int64_t n = static_cast<int64_t>(dark.rows) * static_cast<int64_t>(dark.cols);
    const double airTop = need(p, "air_top");
    if (!std::isfinite(airTop)) throw std::runtime_error("NOT-PORTED: air_top is not finite");
    const double prod = static_cast<double>(n) * airTop;
    if (!std::isfinite(prod)) throw std::runtime_error("NOT-PORTED: air_top count is not finite");
    long long cut = 0;
    if (prod > static_cast<double>(std::numeric_limits<long long>::max()) ||
        prod < static_cast<double>(std::numeric_limits<long long>::min()))
        throw std::runtime_error("NOT-PORTED: air_top count does not fit in int");
    cut = static_cast<long long>(prod);
    const int64_t count = std::max<int64_t>(1, cut);
    const std::vector<int64_t> haziest = argpartitionLargest(dark.ptr<float>(), n, count);
    const int cols = linear.cols;
    cv::Vec3f air(0.f, 0.f, 0.f);
    for (int c = 0; c < 3; ++c) {
        std::vector<float> column(static_cast<size_t>(count));
        for (int64_t i = 0; i < count; ++i) {
            const int64_t pix = haziest[static_cast<size_t>(i)];
            const int y = static_cast<int>(pix / cols);
            const int x = static_cast<int>(pix % cols);
            column[static_cast<size_t>(i)] = linear.at<cv::Vec3f>(y, x)[c];
        }
        air[c] = fpk::npy::meanF32(column);
    }
    std::vector<float> channels = {air[0], air[1], air[2]};
    const double grey = static_cast<double>(fpk::npy::meanF32(channels));
    const float greyF = static_cast<float>(grey);
    const float tint = static_cast<float>(need(p, "air_tint"));
    const float gain = static_cast<float>(need(p, "air_gain"));
    const float lo = static_cast<float>(0.02);
    const float hi = static_cast<float>(1.5);
    for (int c = 0; c < 3; ++c) {
        float d = air[c] - greyF;
        d = d * tint;
        d = greyF + d;
        d = d * gain;
        if (d < lo) d = lo;
        if (d > hi) d = hi;
        air[c] = d;
    }
    return air;
}

DehazeParams defaultsUp() {
    return {{"omega", 0.6}, {"window", 0.01}, {"smooth", 0.03}, {"t_min", 0.25}, {"saturation", 0.15},
            {"gamma", 1.0}, {"air_top", 0.001}, {"air_tint", 1.0}, {"air_gain", 1.0}};
}

DehazeParams defaultsDown() {
    return {{"haze", 0.5}, {"saturation", 0.3}, {"gamma", 1.0}, {"air_top", 0.001}, {"air_tint", 1.0}, {"air_gain", 1.0}};
}

void takeNumber(const fpk::editjson::Json &op, const char *key, DehazeParams &dest) {
    const fpk::editjson::Json *value = op.find(key);
    if (!value) return;
    if (value->type == fpk::editjson::Json::Type::Array)
        throw std::runtime_error(std::string("NOT-PORTED: dehaze tuning list for ") + key);
    if (value->type != fpk::editjson::Json::Type::Number)
        throw std::runtime_error(std::string("NOT-PORTED: dehaze tuning value for ") + key);
    dest[key] = value->n;
}

void applyUp(DehazeParams &dest, const fpk::editjson::Json &op) {
    for (const char *key : {"omega", "window", "smooth", "t_min", "saturation", "gamma", "air_top", "air_tint", "air_gain"})
        takeNumber(op, key, dest);
}

void applyDown(DehazeParams &dest, const fpk::editjson::Json &op) {
    for (const char *key : {"haze", "saturation", "gamma", "air_top", "air_tint", "air_gain"}) takeNumber(op, key, dest);
}

struct TunePair {
    DehazeParams up;
    DehazeParams down;
};

TunePair loadTune(const std::string &text) {
    TunePair ops{defaultsUp(), defaultsDown()};
    if (text.empty()) return ops;
    try {
        const fpk::editjson::Json root = fpk::editjson::parseJson(text);
        const fpk::editjson::Json *operators = root.find("operators");
        if (!operators || operators->type != fpk::editjson::Json::Type::Object) return ops;
        if (const fpk::editjson::Json *up = operators->find("dehaze_up")) {
            if (up->type == fpk::editjson::Json::Type::Object) applyUp(ops.up, *up);
        }
        if (const fpk::editjson::Json *down = operators->find("dehaze_down")) {
            if (down->type == fpk::editjson::Json::Type::Object) applyDown(ops.down, *down);
        }
    } catch (const std::runtime_error &err) {
        if (std::string(err.what()).rfind("NOT-PORTED:", 0) == 0) throw;
        return TunePair{defaultsUp(), defaultsDown()};
    }
    return ops;
}

enum class TuneSource { Blob, Json, Defaults };

struct TuneState {
    bool ready = false;
    TuneSource source = TuneSource::Blob;
    std::string json;
    TunePair ops;
};

TuneState gTune;
std::mutex gTuneMu;

std::string sourceText() {
    if (gTune.source == TuneSource::Defaults) return {};
    if (gTune.source == TuneSource::Json) return gTune.json;
    if (const BlobArray *blob = blobFind("local_tuning.json")) return blobUtf8(*blob);
    return {};
}

// Copy under the lock. Python's tuning() holds _lock around the same load.
DehazeParams tuningCopy(bool up) {
    std::lock_guard<std::mutex> lock(gTuneMu);
    if (!gTune.ready) {
        gTune.ops = loadTune(sourceText());
        gTune.ready = true;
    }
    return up ? gTune.ops.up : gTune.ops.down;
}

}  // namespace

void setDehazeTuningJson(const std::string &json) {
    std::lock_guard<std::mutex> lock(gTuneMu);
    gTune.ready = false;
    gTune.ops = {};
    if (json.empty()) {
        gTune.source = TuneSource::Defaults;
        gTune.json.clear();
    } else {
        gTune.source = TuneSource::Json;
        gTune.json = json;
    }
}

DehazeParams tunedDehaze(const std::string &name) {
    if (name == "dehaze_up") return tuningCopy(true);
    if (name == "dehaze_down") return tuningCopy(false);
    throw std::runtime_error("KeyError: " + name);
}

cv::Mat dehaze(const cv::Mat &rgb, double amount, const DehazeParams *params, const std::string &space) {
    // `if not amount` is false for NaN and true for 0.0 and -0.0.
    if (amount == 0.0) return rgb;
    if (rgb.dims != 2 || rgb.type() != CV_32FC3)
        throw std::runtime_error("NOT-PORTED: dehaze expects a float32 RGB picture (CV_32FC3)");
    if (rgb.rows < 1 || rgb.cols < 1) throw std::runtime_error("NOT-PORTED: empty picture");

    const bool positive = amount > 0.0;
    const bool useTuning = params == nullptr || params->empty();
    const DehazeParams tuned = useTuning ? tuningCopy(positive) : DehazeParams{};
    const DehazeParams &p = useTuning ? tuned : *params;

    cv::Mat linear = decodeSpace(rgb, space);
    if (linear.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: decode did not return float32 RGB");
    powerF32(linear, need(p, "gamma"));

    cv::Mat clear;
    if (positive) {
        const int window = pixels(need(p, "window"), rgb);
        const cv::Mat dark = erodeMin(channelMin(linear), window);
        const cv::Vec3f air = airlight(linear, dark, p);
        cv::Mat normalised(linear.rows, linear.cols, CV_32F);
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            float *o = normalised.ptr<float>(y);
            for (int x = 0; x < linear.cols; ++x) {
                const float q0 = in[x][0] / air[0];
                const float q1 = in[x][1] / air[1];
                const float q2 = in[x][2] / air[2];
                o[x] = std::min(q0, std::min(q1, q2));
            }
        }
        normalised = erodeMin(normalised, window);
        normalised = guided(luma(linear, space), normalised, pixels(need(p, "smooth"), rgb), 1e-3);
        const float scale = static_cast<float>(need(p, "omega") * amount);
        const float one = static_cast<float>(1.0);
        const float lo = static_cast<float>(need(p, "t_min"));
        const float hi = static_cast<float>(1.0);
        clear = cv::Mat(linear.rows, linear.cols, CV_32FC3);
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            const float *n = normalised.ptr<float>(y);
            cv::Vec3f *o = clear.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x) {
                float transmission = one - scale * n[x];
                if (transmission < lo) transmission = lo;
                if (transmission > hi) transmission = hi;
                for (int c = 0; c < 3; ++c) {
                    float t = (in[x][c] - air[c]) / transmission;
                    t = t + air[c];
                    o[x][c] = t;
                }
            }
        }
        clear = withSaturation(clear, 1.0 + need(p, "saturation") * amount, space);
    } else {
        const double haze = -amount;
        const cv::Mat dark = channelMin(linear);
        const cv::Vec3f air = airlight(linear, dark, p);
        const double transmission = 1.0 - need(p, "haze") * haze;
        const float t = static_cast<float>(transmission);
        const float oneMinus = static_cast<float>(1.0 - transmission);
        clear = cv::Mat(linear.rows, linear.cols, CV_32FC3);
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = clear.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x) {
                for (int c = 0; c < 3; ++c) {
                    const float scaled = in[x][c] * t;
                    const float addend = air[c] * oneMinus;
                    o[x][c] = scaled + addend;
                }
            }
        }
        clear = withSaturation(clear, 1.0 - need(p, "saturation") * haze, space);
    }

    for (int y = 0; y < clear.rows; ++y) {
        cv::Vec3f *p = clear.ptr<cv::Vec3f>(y);
        for (int x = 0; x < clear.cols; ++x)
            for (int c = 0; c < 3; ++c)
                if (p[x][c] < 0.f) p[x][c] = 0.f;
    }
    powerF32(clear, 1.0 / need(p, "gamma"));
    return encodeSpace(clear, space);
}

}  // namespace fpk::edit
