#include "auto_color.h"

#include "edit_source.h"
#include "grade.h"
#include "grade_geometry.h"
#include "grade_parse.h"
#include "jpeg_save.h"
#include "portrait.h"

#include "open_image.h"
#include "pil_image.h"
#include "raw_file.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

#include <opencv2/imgproc.hpp>

namespace fpk::edit {

namespace {

constexpr const char *kFixNames[] = {
    "whiteBalance", "exposure", "contrast", "highlights", "shadows", "crop", "subject", "skin",
};

float f32(double value) { return static_cast<float>(value); }

cv::Mat asRgb8(const cv::Mat &image, const char *where) {
    if (image.empty() || image.type() != CV_8UC3)
        throw std::runtime_error(std::string(where) + " wants uint8 RGB");
    if (image.isContinuous()) return image;
    return image.clone();
}

// NumPy 2.4.4 on this desktop (X86_V3 / AVX2) reduces a contiguous float32
// vector like this. Written as scalar adds so the same association runs on ARM.
// n <= 128: an 8-lane accumulator, then (v0+v1)+(v2+v3) added to (v4+v5)+(v6+v7).
// A tail shorter than 8 is added after that, in order. n < 8 is a plain sum.
// n > 128: split at (n/2) rounded down to a multiple of 8, add the two float32 sums.
float hadd8(const float v[8]) {
    const float a = v[0] + v[1];
    const float b = v[2] + v[3];
    const float c = v[4] + v[5];
    const float d = v[6] + v[7];
    return (a + b) + (c + d);
}

float leafSum(const float *data, std::size_t n) {
    if (n < 8) {
        float h = 0.f;
        for (std::size_t i = 0; i < n; ++i) h += data[i];
        return h;
    }
    float acc[8] = {};
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        for (int k = 0; k < 8; ++k) acc[k] += data[i + static_cast<std::size_t>(k)];
    }
    float h = hadd8(acc);
    for (; i < n; ++i) h += data[i];
    return h;
}

float pairSum(const float *data, std::size_t n) {
    if (n <= 128) return leafSum(data, n);
    std::size_t n2 = n / 2;
    n2 -= n2 % 8;
    if (n2 == 0 || n2 >= n) n2 = n / 2;
    return pairSum(data, n2) + pairSum(data + n2, n - n2);
}

// 1d ndarray.mean() on float32. The divisor is float32(count).
float mean1d(const float *data, std::size_t n) {
    if (n == 0) throw std::runtime_error("mean of empty");
    return pairSum(data, n) / f32(static_cast<double>(n));
}

// C-contiguous (N, 3) .mean(axis=0) on this NumPy is a sequential sum per channel,
// not the 1d AVX reduction. Confirmed on the desktop venv for N up to 20000.
void meanAxis0(const float *rgb, std::size_t n, float out[3]) {
    float s0 = 0.f, s1 = 0.f, s2 = 0.f;
    for (std::size_t i = 0; i < n; ++i) {
        s0 += rgb[i * 3];
        s1 += rgb[i * 3 + 1];
        s2 += rgb[i * 3 + 2];
    }
    const float inv = f32(static_cast<double>(n));
    out[0] = s0 / inv;
    out[1] = s1 / inv;
    out[2] = s2 / inv;
}

float clipF(float value, float lo, float hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

double clipD(double value, double lo, double hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

// np.percentile(data, q) for one Python int/float q. The result stays float32:
// gamma is a Python float, so the lerp is float32 (NumPy 2 weak promotion).
float percentileScalar(const float *sorted, std::size_t n, double q) {
    if (n == 0) throw std::runtime_error("percentile of empty");
    const double virt = static_cast<double>(n - 1) * (q / 100.0);
    if (!(virt < static_cast<double>(n - 1))) return sorted[n - 1];
    if (virt < 0.0) return sorted[0];
    const auto prev = static_cast<std::size_t>(std::floor(virt));
    const std::size_t next = prev + 1;
    const double gamma = virt - static_cast<double>(prev);
    const float a = sorted[prev];
    const float b = sorted[next];
    const float d = b - a;
    if (gamma >= 0.5) return b - d * f32(1.0 - gamma);
    return a + d * f32(gamma);
}

// np.percentile(data, [q0, q1]). The quantiles are a float64 array, so the lerp is float64.
// diff = b - a stays float32, then that difference is promoted.
double percentileLerp64(float a, float b, double gamma) {
    const float d = b - a;
    if (gamma >= 0.5) return static_cast<double>(b) - static_cast<double>(d) * (1.0 - gamma);
    return static_cast<double>(a) + static_cast<double>(d) * gamma;
}

void percentilePair(const float *sorted, std::size_t n, double q0, double q1, double &out0, double &out1) {
    auto one = [&](double q) -> double {
        if (n == 0) throw std::runtime_error("percentile of empty");
        const double virt = static_cast<double>(n - 1) * (q / 100.0);
        if (!(virt < static_cast<double>(n - 1))) return static_cast<double>(sorted[n - 1]);
        if (virt < 0.0) return static_cast<double>(sorted[0]);
        const auto prev = static_cast<std::size_t>(std::floor(virt));
        const float a = sorted[prev];
        const float b = sorted[prev + 1];
        return percentileLerp64(a, b, virt - static_cast<double>(prev));
    };
    out0 = one(q0);
    out1 = one(q1);
}

// auto_color.py:76. Left to right, float32. The coefficients are Python floats.
void lumaOf(const float *rgb, std::size_t n, std::vector<float> &luma) {
    luma.resize(n);
    const float rW = f32(0.2126);
    const float gW = f32(0.7152);
    const float bW = f32(0.0722);
    for (std::size_t i = 0; i < n; ++i) {
        float s = rgb[i * 3] * rW;
        s = s + rgb[i * 3 + 1] * gW;
        s = s + rgb[i * 3 + 2] * bW;
        luma[i] = s;
    }
}

// np.linspace(-1, 1, n, dtype=float32). Computed in float64, then one cast.
// The last sample is the stop value, not the stepped one.
std::vector<float> linspaceUnit(int n) {
    std::vector<float> y(static_cast<std::size_t>(std::max(n, 0)));
    if (n <= 0) return y;
    if (n == 1) {
        y[0] = -1.f;
        return y;
    }
    const double step = 2.0 / static_cast<double>(n - 1);
    for (int i = 0; i < n - 1; ++i) y[static_cast<std::size_t>(i)] = f32(static_cast<double>(i) * step + -1.0);
    y[static_cast<std::size_t>(n - 1)] = f32(1.0);
    return y;
}

std::string trimmedLower(const std::string &text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    while (begin < end && space(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && space(static_cast<unsigned char>(text[end - 1]))) --end;
    std::string out = text.substr(begin, end - begin);
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool knownStrength(const std::string &text) { return text == "low" || text == "medium" || text == "high"; }

double strengthAmount(const std::optional<std::string> &strength) {
    const std::string name = normalizeStrength(strength);
    if (name == "low") return kStrengthLow;
    if (name == "high") return kStrengthHigh;
    return kStrengthMedium;
}

std::vector<std::string> fixList(const std::set<std::string> &fixes) {
    return std::vector<std::string>(fixes.begin(), fixes.end());
}

// auto_color.py:80. Returns the sample rows (N, 3) and a Python-float confidence.
struct Neutral {
    std::vector<float> sample;
    double confidence = 0;
};

Neutral neutralSample(const float *rgb, const float *luma, std::size_t n) {
    auto collect = [&](float lumaLo, float lumaHi, float peakHi) {
        std::vector<float> rows;
        for (std::size_t i = 0; i < n; ++i) {
            const float r = rgb[i * 3];
            const float g = rgb[i * 3 + 1];
            const float b = rgb[i * 3 + 2];
            const float peak = std::max(r, std::max(g, b));
            if (luma[i] > lumaLo && luma[i] < lumaHi && peak < peakHi) {
                rows.push_back(r);
                rows.push_back(g);
                rows.push_back(b);
            }
        }
        return rows;
    };
    std::vector<float> rows = collect(f32(0.2), f32(0.94), f32(0.98));
    if (static_cast<long long>(rows.size() / 3) < 256) rows = collect(f32(0.06), f32(0.97), 2.f);
    const std::size_t count = rows.size() / 3;
    if (static_cast<long long>(count) < 64) {
        Neutral all;
        all.sample.assign(rgb, rgb + n * 3);
        all.confidence = 0.0;
        return all;
    }
    std::vector<float> chroma(count);
    const float floor = f32(1e-3);
    for (std::size_t i = 0; i < count; ++i) {
        const float r = rows[i * 3];
        const float g = rows[i * 3 + 1];
        const float b = rows[i * 3 + 2];
        const float peak = std::max(floor, std::max(r, std::max(g, b)));
        const float low = std::min(r, std::min(g, b));
        chroma[i] = (peak - low) / peak;
    }
    std::vector<float> sorted = chroma;
    std::sort(sorted.begin(), sorted.end());
    const float cutoff = percentileScalar(sorted.data(), count, static_cast<double>(kNeutralShare));
    std::vector<float> neutral;
    std::vector<float> kept;
    neutral.reserve(rows.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (!(chroma[i] <= cutoff)) continue;
        kept.push_back(chroma[i]);
        neutral.push_back(rows[i * 3]);
        neutral.push_back(rows[i * 3 + 1]);
        neutral.push_back(rows[i * 3 + 2]);
    }
    const double spread = static_cast<double>(mean1d(kept.data(), kept.size()));
    const double confidence = clipD((0.55 - spread) / 0.3, 0.2, 1.0);
    Neutral out;
    out.sample = std::move(neutral);
    out.confidence = confidence;
    return out;
}

cv::Mat rgbFromPil(const fpk::img::PilImage &image) {
    if (image.empty()) throw std::runtime_error("auto_color picture is empty");
    if (image.mode() != fpk::img::Mode::RGB && image.mode() != fpk::img::Mode::L)
        throw std::runtime_error("NOT-PORTED: auto_color convert('RGB') from this mode");
    // Image.convert('RGB'): L expands, RGB is copied. Thumbnail callers pass that copy.
    const fpk::img::PilImage rgb = image.toRgb();
    const std::vector<std::uint8_t> packed = rgb.packed();
    if (packed.size() != static_cast<std::size_t>(rgb.width()) * static_cast<std::size_t>(rgb.height()) * 3)
        throw std::runtime_error("auto_color RGB packing");
    cv::Mat out(rgb.height(), rgb.width(), CV_8UC3);
    if (!packed.empty()) std::memcpy(out.data, packed.data(), packed.size());
    return out;
}

std::vector<float> rgbFloat(const cv::Mat &rgb) {
    const std::size_t n = static_cast<std::size_t>(rgb.rows) * static_cast<std::size_t>(rgb.cols);
    std::vector<float> out(n * 3);
    const float scale = f32(255.0);
    for (int y = 0; y < rgb.rows; ++y) {
        const std::uint8_t *row = rgb.ptr<std::uint8_t>(y);
        float *dst = out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rgb.cols) * 3;
        for (int x = 0; x < rgb.cols * 3; ++x) dst[x] = static_cast<float>(row[x]) / scale;
    }
    return out;
}

cv::Mat pointLut(const cv::Mat &rgb, const std::vector<int> &table) {
    if (table.size() != 768) throw std::runtime_error("curve table is not 768 entries");
    std::uint8_t lut[768];
    for (int i = 0; i < 768; ++i) {
        const int value = table[static_cast<std::size_t>(i)];
        lut[i] = static_cast<std::uint8_t>(value);
    }
    cv::Mat out(rgb.rows, rgb.cols, CV_8UC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const std::uint8_t *in = rgb.ptr<std::uint8_t>(y);
        std::uint8_t *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            dst[x * 3] = lut[in[x * 3]];
            dst[x * 3 + 1] = lut[256 + in[x * 3 + 1]];
            dst[x * 3 + 2] = lut[512 + in[x * 3 + 2]];
        }
    }
    return out;
}

// Pillow SMOOTH_MORE. Interior only; a 2-pixel border is copied.
// (sum of pixel*weight + 50) // 100, then clipped to 0..255. Weights sum to 100.
cv::Mat smoothMore(const cv::Mat &rgb) {
    static constexpr int kKernel[5][5] = {
        {1, 1, 1, 1, 1}, {1, 5, 5, 5, 1}, {1, 5, 44, 5, 1}, {1, 5, 5, 5, 1}, {1, 1, 1, 1, 1},
    };
    cv::Mat out = rgb.clone();
    if (rgb.rows < 5 || rgb.cols < 5) return out;
    for (int y = 2; y < rgb.rows - 2; ++y) {
        std::uint8_t *dst = out.ptr<std::uint8_t>(y);
        for (int x = 2; x < rgb.cols - 2; ++x) {
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int yy = 0; yy < 5; ++yy) {
                    const std::uint8_t *row = rgb.ptr<std::uint8_t>(y + yy - 2);
                    for (int xx = 0; xx < 5; ++xx) sum += static_cast<int>(row[(x + xx - 2) * 3 + c]) * kKernel[yy][xx];
                }
                int value = (sum + 50) / 100;
                if (value < 0) value = 0;
                if (value > 255) value = 255;
                dst[x * 3 + c] = static_cast<std::uint8_t>(value);
            }
        }
    }
    return out;
}

// Image.composite(smooth, original, mask). (a*m + b*(255-m) + 127) // 255 per channel.
cv::Mat compositeMask(const cv::Mat &smooth, const cv::Mat &original, const cv::Mat &mask) {
    cv::Mat out(original.rows, original.cols, CV_8UC3);
    for (int y = 0; y < original.rows; ++y) {
        const std::uint8_t *a = smooth.ptr<std::uint8_t>(y);
        const std::uint8_t *b = original.ptr<std::uint8_t>(y);
        const std::uint8_t *m = mask.ptr<std::uint8_t>(y);
        std::uint8_t *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < original.cols; ++x) {
            const int mv = m[x];
            const int inv = 255 - mv;
            for (int c = 0; c < 3; ++c) {
                const int blended = (static_cast<int>(a[x * 3 + c]) * mv + static_cast<int>(b[x * 3 + c]) * inv + 127) / 255;
                dst[x * 3 + c] = static_cast<std::uint8_t>(blended);
            }
        }
    }
    return out;
}

std::uint8_t quantize255(float value) {
    float clipped = value;
    if (clipped < 0.f) clipped = 0.f;
    if (clipped > 255.f) clipped = 255.f;
    return static_cast<std::uint8_t>(clipped);
}

PortraitInput portraitFromJson(const std::optional<fpk::editjson::Json> &values) {
    PortraitInput input;
    if (!values || values->type != fpk::editjson::Json::Type::Object) return input;
    input.isDict = true;
    for (const auto &item : values->o) {
        PyScalar value;
        switch (item.second.type) {
        case fpk::editjson::Json::Type::Null:
            value.kind = PyScalar::Kind::Null;
            break;
        case fpk::editjson::Json::Type::Number:
            value.kind = PyScalar::Kind::Number;
            value.number = item.second.n;
            break;
        case fpk::editjson::Json::Type::Bool:
            value.kind = PyScalar::Kind::Bool;
            value.flag = item.second.b;
            break;
        case fpk::editjson::Json::Type::String:
            value.kind = PyScalar::Kind::String;
            value.text = item.second.s;
            break;
        default:
            value.kind = PyScalar::Kind::Bad;
            break;
        }
        input.fields[item.first] = std::move(value);
    }
    return input;
}

fpk::editjson::Json gradeOrNull(const std::optional<fpk::editjson::Json> &grade) {
    if (!grade) {
        fpk::editjson::Json none;
        return none;
    }
    return *grade;
}

std::string textOrEmpty(const std::optional<std::string> &text) { return text ? *text : std::string(); }

std::optional<std::array<int, 2>> orientOf(const DevelopValue &spec) {
    const DevelopValue *orient = spec.find("orient");
    if (!orient || orient->kind != DevelopValue::Kind::List || orient->list.size() < 2) return std::nullopt;
    auto asInt = [](const DevelopValue &value) -> int {
        if (value.kind != DevelopValue::Kind::Int || value.integer.big)
            throw std::runtime_error("NOT-PORTED: orient does not fit in int");
        return static_cast<int>(value.integer.small);
    };
    std::array<int, 2> out{asInt(orient->list[0]), asInt(orient->list[1])};
    return out;
}

// open_for_edit only reads develop['base']. The full string is parsed again by apply_grade.
// The object is built here.
std::optional<fpk::editjson::Json> developForOpen(const DevelopValue &spec) {
    fpk::editjson::Json object;
    object.type = fpk::editjson::Json::Type::Object;
    const DevelopValue *base = spec.find("base");
    if (base && base->kind == DevelopValue::Kind::String) {
        fpk::editjson::Json text;
        text.type = fpk::editjson::Json::Type::String;
        text.s = base->text;
        object.o.emplace_back("base", std::move(text));
    }
    return object;
}

cv::Mat statPixels(const fpk::img::PilImage &image) {
    if (image.empty()) throw std::runtime_error("auto_color picture is empty");
    if (image.mode() != fpk::img::Mode::RGB && image.mode() != fpk::img::Mode::L)
        throw std::runtime_error("NOT-PORTED: auto_color convert('RGB') from this mode");
    fpk::img::PilImage small = image.toRgb();
    small.thumbnail(kStatEdge, kStatEdge, fpk::img::Filter::Bilinear, 2.0);
    return rgbFromPil(small);
}

std::filesystem::path withJpgSuffix(const std::filesystem::path &dest) {
    std::filesystem::path out = dest;
    out.replace_extension(".jpg");
    return out;
}

}  // namespace

std::string normalizeStrength(const std::optional<std::string> &value) {
    // auto_color.py:49. (value or 'medium').strip().lower()
    const std::string text = trimmedLower(value && !value->empty() ? *value : std::string("medium"));
    return knownStrength(text) ? text : std::string("medium");
}

std::set<std::string> normalizeFixes(const std::optional<std::vector<std::string>> &value) {
    // auto_color.py:54. None is the first three names.
    if (!value) return {"whiteBalance", "exposure", "contrast"};
    std::set<std::string> allowed(std::begin(kFixNames), std::end(kFixNames));
    std::set<std::string> out;
    for (const std::string &item : *value) {
        if (allowed.count(item)) out.insert(item);
    }
    return out;
}

PyJson ColorPlan::toJson() const {
    // auto_color.py:68. round(value, 4) is a Python float.
    PyJson gains = pyArr({pyFloat(pyRound(this->gains[0], 4)), pyFloat(pyRound(this->gains[1], 4)),
                          pyFloat(pyRound(this->gains[2], 4))});
    return pyObj({
        {"gains", std::move(gains)},
        {"black", pyFloat(pyRound(black, 4))},
        {"white", pyFloat(pyRound(white, 4))},
        {"gamma", pyFloat(pyRound(gamma, 4))},
    });
}

ColorPlan planForPixels(const cv::Mat &rgbU8, const std::optional<std::string> &strength,
                        const std::optional<std::vector<std::string>> &fixes) {
    // auto_color.py:102-135.
    const cv::Mat rgb8 = asRgb8(rgbU8, "plan_for_pixels");
    const double amount = strengthAmount(strength);
    const std::set<std::string> on = normalizeFixes(fixes);
    const std::size_t n = static_cast<std::size_t>(rgb8.rows) * static_cast<std::size_t>(rgb8.cols);
    if (n == 0) throw std::runtime_error("plan_for_pixels on an empty picture");
    const std::vector<float> rgb = rgbFloat(rgb8);
    std::vector<float> luma;
    lumaOf(rgb.data(), n, luma);

    const Neutral neutral = neutralSample(rgb.data(), luma.data(), n);
    const std::size_t sampleCount = neutral.sample.size() / 3;
    if (sampleCount == 0) throw std::runtime_error("plan_for_pixels sample is empty");
    float means[3];
    meanAxis0(neutral.sample.data(), sampleCount, means);
    const float floor = f32(1e-3);
    for (float &mean : means) mean = std::max(mean, floor);
    const float meanOfMeans = mean1d(means, 3);
    float rawGains[3];
    const float gainLo = f32(kGainMin);
    const float gainHi = f32(kGainMax);
    for (int c = 0; c < 3; ++c) rawGains[c] = clipF(meanOfMeans / means[c], gainLo, gainHi);

    ColorPlan plan;
    const bool whiteBalance = on.count("whiteBalance") != 0;
    for (int c = 0; c < 3; ++c) {
        float gain = 1.f;
        if (whiteBalance) {
            // 1 + (raw - 1) * amount * 0.85 * confidence, each Python float cast to float32.
            float t = rawGains[c] - 1.f;
            t = t * f32(amount);
            t = t * f32(0.85);
            t = t * f32(neutral.confidence);
            gain = 1.f + t;
        }
        plan.gains[c] = static_cast<double>(gain);
    }

    std::vector<float> balanced(n);
    {
        float gains[3] = {f32(plan.gains[0]), f32(plan.gains[1]), f32(plan.gains[2])};
        std::vector<float> scaled(n * 3);
        for (std::size_t i = 0; i < n; ++i) {
            for (int c = 0; c < 3; ++c) scaled[i * 3 + static_cast<std::size_t>(c)] = clipF(rgb[i * 3 + static_cast<std::size_t>(c)] * gains[c], 0.f, 1.f);
        }
        std::vector<float> balancedLuma;
        lumaOf(scaled.data(), n, balancedLuma);
        balanced.swap(balancedLuma);
    }
    std::vector<float> sortedBalanced = balanced;
    std::sort(sortedBalanced.begin(), sortedBalanced.end());
    double low = 0;
    double high = 0;
    percentilePair(sortedBalanced.data(), n, 0.4, 99.6, low, high);
    plan.black = static_cast<double>(std::min(low, 0.08)) * amount;
    plan.white = 1.0 - (1.0 - static_cast<double>(std::max(high, 0.85))) * amount;
    if (plan.white - plan.black < 0.5 || on.count("exposure") == 0) {
        plan.black = 0.0;
        plan.white = 1.0;
    }

    const float blackF = f32(plan.black);
    const float span = f32(plan.white - plan.black);
    std::vector<float> stretched(n);
    const float stretchLo = f32(1e-4);
    for (std::size_t i = 0; i < n; ++i) stretched[i] = clipF((balanced[i] - blackF) / span, stretchLo, 1.f);
    const double mean = static_cast<double>(clipF(mean1d(stretched.data(), n), f32(0.05), f32(0.95)));
    const double target = clipD(mean, kMidtoneLow, kMidtoneHigh);
    double gamma = clipD(std::log(target) / std::log(mean), 0.72, 1.15);
    gamma = 1.0 + (gamma - 1.0) * amount * 0.7;
    if (on.count("contrast") == 0) gamma = 1.0;
    plan.gamma = gamma;
    return plan;
}

std::vector<int> curveTable(const ColorPlan &plan) {
    // auto_color.py:138-145.
    std::vector<int> table;
    table.reserve(768);
    const float black = f32(plan.black);
    const float span = f32(plan.white - plan.black);
    const float gamma = f32(plan.gamma);
    const float scale = f32(255.0);
    for (int c = 0; c < 3; ++c) {
        const float gain = f32(plan.gains[c]);
        for (int i = 0; i < 256; ++i) {
            const float ramp = static_cast<float>(i) / scale;
            float mapped = (ramp * gain - black) / span;
            mapped = clipF(mapped, 0.f, 1.f);
            mapped = std::pow(mapped, gamma);
            const float rounded = std::nearbyint(mapped * scale);
            table.push_back(static_cast<int>(static_cast<std::uint8_t>(static_cast<long long>(rounded))));
        }
    }
    return table;
}

cv::Mat _applyTone(const cv::Mat &rgbIn, const std::optional<std::string> &strength, const std::set<std::string> &fixes) {
    // auto_color.py:148-177.
    const cv::Mat rgb = asRgb8(rgbIn, "_apply_tone");
    const double amount = strengthAmount(strength);
    const int h = rgb.rows;
    const int w = rgb.cols;
    const std::size_t n = static_cast<std::size_t>(h) * static_cast<std::size_t>(w);
    std::vector<float> pixels = rgbFloat(rgb);
    std::vector<float> luma;
    lumaOf(pixels.data(), n, luma);

    if (fixes.count("highlights")) {
        const float lo = f32(0.72);
        const float span = f32(0.28);
        const float mix = f32(0.18);
        const float amountF = f32(amount);
        for (std::size_t i = 0; i < n; ++i) {
            const float lift = clipF((luma[i] - lo) / span, 0.f, 1.f);
            float scale = lift * mix;
            scale = scale * amountF;
            const float factor = 1.f - scale;
            pixels[i * 3] *= factor;
            pixels[i * 3 + 1] *= factor;
            pixels[i * 3 + 2] *= factor;
        }
    }
    if (fixes.count("shadows")) {
        const float hi = f32(0.28);
        const float span = f32(0.28);
        const float mix = f32(0.16);
        const float amountF = f32(amount);
        for (std::size_t i = 0; i < n; ++i) {
            const float lift = clipF((hi - luma[i]) / span, 0.f, 1.f);
            for (int c = 0; c < 3; ++c) {
                float term = (1.f - pixels[i * 3 + static_cast<std::size_t>(c)]) * lift;
                term = term * mix;
                term = term * amountF;
                pixels[i * 3 + static_cast<std::size_t>(c)] += term;
            }
        }
    }
    if (fixes.count("subject")) {
        const std::vector<float> ys = linspaceUnit(h);
        const std::vector<float> xs = linspaceUnit(w);
        const float amountF = f32(amount);
        const float mix = f32(0.08);
        const float reach = f32(0.55);
        for (int y = 0; y < h; ++y) {
            const float yy = ys[static_cast<std::size_t>(y)] * ys[static_cast<std::size_t>(y)];
            for (int x = 0; x < w; ++x) {
                const float xx = xs[static_cast<std::size_t>(x)] * xs[static_cast<std::size_t>(x)];
                const float falloff = clipF(1.f - std::sqrt(xx + yy) * reach, 0.f, 1.f);
                float extra = falloff * mix;
                extra = extra * amountF;
                const float factor = 1.f + extra;
                const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 3;
                pixels[i] *= factor;
                pixels[i + 1] *= factor;
                pixels[i + 2] *= factor;
            }
        }
    }

    const float scale = f32(255.0);
    cv::Mat out(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y) {
        std::uint8_t *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < w; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 3;
            for (int c = 0; c < 3; ++c) dst[x * 3 + c] = quantize255(pixels[i + static_cast<std::size_t>(c)] * scale);
        }
    }

    if (fixes.count("skin")) {
        cv::Mat hsv;
        cv::cvtColor(out, hsv, cv::COLOR_RGB2HSV);
        cv::Mat mask(h, w, CV_8UC1, cv::Scalar(0));
        long long count = 0;
        for (int y = 0; y < h; ++y) {
            const std::uint8_t *row = hsv.ptr<std::uint8_t>(y);
            std::uint8_t *m = mask.ptr<std::uint8_t>(y);
            for (int x = 0; x < w; ++x) {
                const int hue = row[x * 3];
                const int sat = row[x * 3 + 1];
                const int val = row[x * 3 + 2];
                if ((hue <= 25 || hue >= 170) && sat > 25 && val > 50) {
                    m[x] = 180;
                    ++count;
                }
            }
        }
        if (count > 80) {
            const cv::Mat smooth = smoothMore(out);
            out = compositeMask(smooth, out, mask);
        }
    }
    if (fixes.count("crop")) {
        const int side = std::min(w, h);
        const double scaled = static_cast<double>(side) * 0.02 * amount;
        const int truncated = static_cast<int>(scaled);
        const int pad = truncated > 2 ? truncated : 2;
        if (w > pad * 2 && h > pad * 2) out = out(cv::Rect(pad, pad, w - pad * 2, h - pad * 2)).clone();
    }
    return out;
}

ColorPlan planForFile(const std::string &path, const std::optional<std::string> &strength,
                      const std::optional<std::vector<std::string>> &fixes) {
    // auto_color.py:186-189.
    fpk::img::PilImage image = fpk::img::openRgb(path);
    image.thumbnail(kStatEdge * 2, kStatEdge * 2, fpk::img::Filter::Bilinear, 2.0);
    return planForPixels(statPixels(image), strength, fixes);
}

cv::Mat _finish(const cv::Mat &toned, const std::optional<fpk::editjson::Json> &portrait,
                const std::optional<fpk::editjson::Json> &grade, const std::optional<std::string> &curve,
                const std::optional<std::string> &develop, std::optional<int> sourceEdge) {
    // auto_color.py:221-223. Retouch first, grade last.
    const cv::Mat rgb = asRgb8(toned, "_finish");
    const cv::Mat retouched = applyPortrait(rgb, portraitFromJson(portrait));
    const int edge = sourceEdge.value_or(0);
    return applyGrade(retouched, gradeOrNull(grade), textOrEmpty(curve), textOrEmpty(develop), edge);
}

cv::Mat correctedPreview(const std::string &path, const std::optional<std::string> &strength, int maxEdge, bool corrected,
                         const std::optional<std::vector<std::string>> &fixes, const std::optional<fpk::editjson::Json> &portrait,
                         const std::optional<fpk::editjson::Json> &grade, const std::optional<std::string> &curve,
                         const std::optional<std::string> &develop) {
    // auto_color.py:192-218.
    const std::string developText = textOrEmpty(develop);
    const DevelopValue spec = parseDevelop(developText);
    const std::optional<int> edge = maxEdge;
    if (!corrected) {
        EditSource source = openForEdit(path, edge, std::nullopt, developForOpen(spec));
        return applyOrientation(rgbFromPil(source.image), orientOf(spec));
    }
    EditSource source = openForEdit(path, edge, grade, developForOpen(spec));
    std::set<std::string> on = normalizeFixes(fixes);
    on.erase("crop");
    const cv::Mat upright = rgbFromPil(source.image);
    if (on.empty()) return _finish(upright, portrait, source.grade, curve, developText, source.sourceEdge);
    const ColorPlan plan = planForPixels(upright, strength, fixList(on));
    const cv::Mat toned = pointLut(upright, curveTable(plan));
    return _finish(_applyTone(toned, strength, on), portrait, source.grade, curve, developText, source.sourceEdge);
}

std::string outputFolderFor(const std::string &folder) {
    // auto_color.py:226-227.
    const std::filesystem::path path(folder);
    const std::filesystem::path out = path.parent_path() / (path.filename().string() + kOutputSuffix);
    return out.string();
}

ColorPlan writeCorrected(const std::string &source, const std::string &dest, const std::optional<std::string> &strength,
                         const std::optional<std::vector<std::string>> &fixes, const std::optional<fpk::editjson::Json> &portrait,
                         const std::optional<fpk::editjson::Json> &grade, const std::optional<std::string> &curve,
                         const std::optional<std::string> &develop) {
    // auto_color.py:230-251.
    const std::set<std::string> on = normalizeFixes(fixes);
    const std::string developText = textOrEmpty(develop);
    const DevelopValue spec = parseDevelop(developText);
    EditSource start = openForEdit(source, std::nullopt, grade, developForOpen(spec));
    const ColorPlan plan = planForPixels(statPixels(start.image), strength, fixList(on));
    cv::Mat toned = rgbFromPil(start.image);
    if (!on.empty()) toned = _applyTone(pointLut(toned, curveTable(plan)), strength, on);
    const cv::Mat fixed = _finish(toned, portrait, start.grade, curve, developText, start.sourceEdge);

    namespace fs = std::filesystem;
    const fs::path destPath = withJpgSuffix(fs::path(dest));
    const fs::path parent = destPath.parent_path();
    if (!parent.empty()) fs::create_directories(parent);

    std::vector<std::uint8_t> exif;
    if (!fpk::img::isRawPath(source)) exif = uprightExif(source);
    const JpegSaveOptions options = jpegSaveOptions(exif.empty() ? nullptr : exif.data(), exif.size());
    const std::vector<std::uint8_t> bytes = save(fixed, 95, true, options);
    std::ofstream file(destPath, std::ios::binary);
    if (!file) throw std::runtime_error("could not write " + destPath.string());
    if (!bytes.empty()) file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) throw std::runtime_error("could not write " + destPath.string());
    return plan;
}

}  // namespace fpk::edit
