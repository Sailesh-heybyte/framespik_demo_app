#include "portrait.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "npy.h"
#include "pyjson.h"

namespace fpk::edit {
namespace {

constexpr int kWorkEdge = 900;

const char *kControls[] = {
    "blemishes", "faceBrighten", "faceSmoothen", "removeShine", "eyeBrighten",
    "eyeBags",   "teethBrighten", "teethWhiten",  "neckBrighten", "neckSmoothen",
};

const char *kTone[] = {
    "faceBrighten", "removeShine", "eyeBrighten", "eyeBags", "teethBrighten", "teethWhiten", "neckBrighten",
};

// NEP 50: a Python float meets a float32 array as float32. Cast the double, then do the op.
inline float f32(double value) { return static_cast<float>(value); }

// Python int() truncates toward 0.
inline int pyTrunc(double value) { return static_cast<int>(value); }

// np.clip. NaN stays NaN. inf lands on the bound it is past.
inline float clipF(float value, float lo, float hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

inline float npMax(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
    return a > b ? a : b;
}

// np.rint for finite values (half to even). Non-finite values pass through.
// Signed zero on a negative round-to-zero differs from NumPy; the uint8 cast of either is 0.
inline float npRint(float x) {
    if (!std::isfinite(x)) return x;
    const float y = std::floor(x);
    const float diff = x - y;
    if (diff > 0.5f) return y + 1.f;
    if (diff < 0.5f) return y;
    const float half = y * 0.5f;
    const bool even = half == std::floor(half);
    return even ? y : y + 1.f;
}

// np.clip(..., 0, 255).astype(uint8). Truncates. NaN becomes 0, matching NumPy's cast.
inline std::uint8_t u8FromUnit(float value) {
    if (std::isnan(value)) return 0;
    if (value < 0.f) value = 0.f;
    else if (value > 255.f) value = 255.f;
    return static_cast<std::uint8_t>(value);
}

float npMaxOf(const cv::Mat &mask) {
    if (mask.empty()) throw std::runtime_error("portrait max of an empty mask");
    float peak = 0.f;
    bool saw = false;
    for (int y = 0; y < mask.rows; ++y) {
        const float *row = mask.ptr<float>(y);
        for (int x = 0; x < mask.cols; ++x) {
            const float value = row[x];
            if (std::isnan(value)) return std::numeric_limits<float>::quiet_NaN();
            if (!saw || value > peak) {
                peak = value;
                saw = true;
            }
        }
    }
    return peak;
}

void requireRgb(const cv::Mat &rgb, const char *where) {
    if (rgb.type() != CV_8UC3)
        throw std::runtime_error(std::string("NOT-PORTED: ") + where + " image is not RGB uint8");
}

int ctrlOf(const std::map<std::string, int> &on, const char *key) {
    const auto it = on.find(key);
    return it == on.end() ? 0 : it->second;
}

double amountOf(const std::map<std::string, int> &on, const char *key, double scale) {
    return (static_cast<double>(ctrlOf(on, key)) / 100.0) * scale;
}

bool pythonFloat(const std::string &text, double &out) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    auto space = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
    };
    while (begin < end && space(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && space(static_cast<unsigned char>(text[end - 1]))) --end;
    if (begin == end) return false;
    for (std::size_t i = begin; i < end; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c > 127) throw std::runtime_error("NOT-PORTED: Python float() non-ASCII string");
        if (c == '_') throw std::runtime_error("NOT-PORTED: Python float() with underscores");
    }
    std::string body = text.substr(begin, end - begin);
    std::string low = body;
    for (char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    int sign = 1;
    std::string bare = low;
    if (!bare.empty() && (bare[0] == '+' || bare[0] == '-')) {
        sign = bare[0] == '-' ? -1 : 1;
        bare = bare.substr(1);
    }
    if (bare == "nan") {
        out = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (bare == "inf" || bare == "infinity") {
        out = sign < 0 ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
        return true;
    }
    try {
        std::size_t used = 0;
        out = std::stod(body, &used);
        return used == body.size();
    } catch (const std::exception &) {
        return false;
    }
}

// portrait.py _clamp_amount, line 73. None / bad text → 0. NaN → 0 (ValueError).
// inf raises, matching OverflowError, which the Python try does not catch.
int clampAmount(const PyScalar *value) {
    if (value == nullptr || value->kind == PyScalar::Kind::Null || value->kind == PyScalar::Kind::Bad) return 0;
    double number = 0;
    if (value->kind == PyScalar::Kind::Bool) number = value->flag ? 1.0 : 0.0;
    else if (value->kind == PyScalar::Kind::Number) number = value->number;
    else if (!pythonFloat(value->text, number)) return 0;
    if (std::isnan(number)) return 0;
    if (std::isinf(number))
        throw std::runtime_error("OverflowError: cannot convert float infinity to integer");
    // min(100, round(v)) is 100 for every finite v >= 100.5, and max(0, round(v)) is 0 below -0.5.
    if (number >= 100.5) return 100;
    if (number <= -0.5) return 0;
    const std::int64_t rounded = roundInt(number);
    if (rounded < 0) return 0;
    if (rounded > 100) return 100;
    return static_cast<int>(rounded);
}

const PyScalar *fieldOf(const PortraitInput &values, const char *key) {
    const auto it = values.fields.find(key);
    return it == values.fields.end() ? nullptr : &it->second;
}

cv::Mat feather(const cv::Mat &mask, double size) {
    const double sigma = std::max(1.5, size * 0.06);
    cv::Mat out;
    cv::GaussianBlur(mask, out, cv::Size(0, 0), sigma, 0.0, cv::BORDER_DEFAULT);
    return out;
}

void drawEllipse(cv::Mat &mask, double cx, double cy, double rx, double ry, double angle) {
    cv::ellipse(mask, cv::Point(pyTrunc(cx), pyTrunc(cy)), cv::Size(std::max(2, pyTrunc(rx)), std::max(2, pyTrunc(ry))),
                angle, 0.0, 360.0, cv::Scalar(1.0), -1, cv::LINE_8, 0);
}

cv::Mat ellipseMask(int rows, int cols, int x, int y, int w, int h, double wide, double tall) {
    cv::Mat mask(rows, cols, CV_32F, cv::Scalar(0));
    drawEllipse(mask, x + w / 2.0, y + h / 2.0, w * wide, h * tall, 0.0);
    return feather(mask, static_cast<double>(std::max(w, h)));
}

cv::Mat spotMask(int rows, int cols, double cx, double cy, double rx, double ry, double angle) {
    cv::Mat mask(rows, cols, CV_32F, cv::Scalar(0));
    drawEllipse(mask, cx, cy, rx, ry, angle);
    return feather(mask, std::max(rx, ry) * 2.2);
}

cv::Mat mulF(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *ar = a.ptr<float>(y);
        const float *br = b.ptr<float>(y);
        float *dr = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) dr[x] = ar[x] * br[x];
    }
    return out;
}

// portrait.py _skin_gate, line 277.
cv::Mat skinGate(const cv::Mat &rgb) {
    cv::Mat ycrcb;
    cv::cvtColor(rgb, ycrcb, cv::COLOR_RGB2YCrCb);
    cv::Mat keep(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3b *row = ycrcb.ptr<cv::Vec3b>(y);
        float *out = keep.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const int luma = row[x][0];
            const int cr = row[x][1];
            const int cb = row[x][2];
            const bool on = cr >= 130 && cr <= 185 && cb >= 74 && cb <= 136 && luma > 34;
            out[x] = on ? 1.f : 0.f;
        }
    }
    cv::Mat blurred;
    cv::GaussianBlur(keep, blurred, cv::Size(0, 0), 2.5, 0.0, cv::BORDER_DEFAULT);
    return blurred;
}

double workScale(int rows, int cols) {
    const int edge = std::max(rows, cols);
    if (!edge) return 1.0;
    return std::min(1.0, static_cast<double>(kWorkEdge) / static_cast<double>(edge));
}

template <typename F>
cv::Mat atWorkScale(const cv::Mat &rgb, const F &filt) {
    const double ratio = workScale(rgb.rows, rgb.cols);
    if (ratio >= 1.0) return filt(rgb);
    const int width = rgb.cols;
    const int height = rgb.rows;
    const int smallW = std::max(8, pyTrunc(static_cast<double>(width) * ratio));
    const int smallH = std::max(8, pyTrunc(static_cast<double>(height) * ratio));
    cv::Mat small;
    cv::resize(rgb, small, cv::Size(smallW, smallH), 0, 0, cv::INTER_AREA);
    const cv::Mat done = filt(small);
    cv::Mat back;
    cv::resize(done, back, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
    return back;
}

int spotKernel(int rows, int cols) {
    const int size = pyTrunc(static_cast<double>(std::min(rows, cols)) * 0.035);
    return std::max(5, std::min(31, size)) | 1;
}

cv::Mat blend(const cv::Mat &base, const cv::Mat &other, const cv::Mat &mask) {
    cv::Mat out(base.rows, base.cols, CV_8UC3);
    for (int y = 0; y < base.rows; ++y) {
        const cv::Vec3b *b = base.ptr<cv::Vec3b>(y);
        const cv::Vec3b *o = other.ptr<cv::Vec3b>(y);
        const float *w = mask.ptr<float>(y);
        cv::Vec3b *d = out.ptr<cv::Vec3b>(y);
        for (int x = 0; x < base.cols; ++x) {
            const float weight = clipF(w[x], f32(0.0), f32(1.0));
            const float keep = f32(1.0) - weight;
            for (int c = 0; c < 3; ++c) {
                const float left = static_cast<float>(b[x][c]) * keep;
                const float right = static_cast<float>(o[x][c]) * weight;
                d[x][c] = u8FromUnit(left + right);
            }
        }
    }
    return out;
}

cv::Mat scaleMask(const cv::Mat &mask, double factor) {
    cv::Mat out(mask.rows, mask.cols, CV_32F);
    const float k = f32(factor);
    for (int y = 0; y < mask.rows; ++y) {
        const float *s = mask.ptr<float>(y);
        float *d = out.ptr<float>(y);
        for (int x = 0; x < mask.cols; ++x) d[x] = s[x] * k;
    }
    return out;
}

// portrait.py _soften, line 314.
cv::Mat soften(const cv::Mat &rgb, const cv::Mat &mask, double amount) {
    if (amount <= 0.0) return rgb;
    if (npMaxOf(mask) <= f32(0.02)) return rgb;
    const int radius = std::max(3, pyTrunc(static_cast<double>(std::min(rgb.rows, rgb.cols)) * 0.012));
    const cv::Mat smooth = atWorkScale(rgb, [&](const cv::Mat &small) {
        cv::Mat out;
        cv::bilateralFilter(small, out, 0, 42.0, static_cast<double>(std::max(3, radius)), cv::BORDER_DEFAULT);
        return out;
    });
    return blend(rgb, smooth, scaleMask(mask, std::min(0.8, amount)));
}

cv::Mat grayF32(const cv::Mat &rgb) {
    cv::Mat gray;
    cv::cvtColor(rgb, gray, cv::COLOR_RGB2GRAY);
    cv::Mat out(gray.rows, gray.cols, CV_32F);
    for (int y = 0; y < gray.rows; ++y) {
        const std::uint8_t *s = gray.ptr<std::uint8_t>(y);
        float *d = out.ptr<float>(y);
        for (int x = 0; x < gray.cols; ++x) d[x] = static_cast<float>(s[x]);
    }
    return out;
}

inline float redExcess(float r, float g, float b) { return r - (g + b) / f32(2.0); }

// portrait.py _clear_spots, line 324.
cv::Mat clearSpots(const cv::Mat &rgb, const cv::Mat &faceMask, double amount) {
    if (amount <= 0.0) return rgb;
    const cv::Mat clean = atWorkScale(rgb, [](const cv::Mat &small) {
        cv::Mat out;
        cv::medianBlur(small, out, spotKernel(small.rows, small.cols));
        return out;
    });
    const cv::Mat luma = grayF32(rgb);
    const cv::Mat base = grayF32(clean);
    cv::Mat spots(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const float *lumaRow = luma.ptr<float>(y);
        const float *baseRow = base.ptr<float>(y);
        const cv::Vec3b *pix = rgb.ptr<cv::Vec3b>(y);
        const cv::Vec3b *cleanPix = clean.ptr<cv::Vec3b>(y);
        const float *face = faceMask.ptr<float>(y);
        float *dst = spots.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float darker = clipF((baseRow[x] - lumaRow[x]) / f32(14.0), f32(0.0), f32(1.0));
            const float red = redExcess(pix[x][0], pix[x][1], pix[x][2]);
            const float baseRed = redExcess(cleanPix[x][0], cleanPix[x][1], cleanPix[x][2]);
            const float redder = clipF((red - baseRed) / f32(12.0), f32(0.0), f32(1.0));
            dst[x] = npMax(darker, redder) * face[x];
        }
    }
    cv::Mat blurred;
    cv::GaussianBlur(spots, blurred, cv::Size(0, 0), 1.6, 0.0, cv::BORDER_DEFAULT);
    return blend(rgb, clean, scaleMask(blurred, amount));
}

struct Pt {
    double x;
    double y;
};

Pt shiftPoint(double x, double y, int shiftX, int shiftY) { return {x - shiftX, y - shiftY}; }

// portrait.py _mouth_mask, line 418.
cv::Mat mouthMask(int rows, int cols, const Face &face, int shiftX, int shiftY) {
    const Pt left = shiftPoint(face.mouthA.first, face.mouthA.second, shiftX, shiftY);
    const Pt right = shiftPoint(face.mouthB.first, face.mouthB.second, shiftX, shiftY);
    const double cx = (left.x + right.x) / 2.0;
    const double cy = (left.y + right.y) / 2.0;
    const double dx = right.x - left.x;
    const double dy = right.y - left.y;
    const double span = std::hypot(dx, dy);
    const double pi = std::acos(-1.0);
    const double angle = std::atan2(dy, dx) * (180.0 / pi);
    return spotMask(rows, cols, cx, cy, span * 0.46, std::max(3.0, span * 0.26), angle);
}

float weightedAverage(const cv::Mat &light, const cv::Mat &faceMask) {
    const std::size_t n = static_cast<std::size_t>(light.rows) * static_cast<std::size_t>(light.cols);
    std::vector<float> prod(n);
    std::vector<float> weights(n);
    const float floorW = f32(1e-6);
    std::size_t i = 0;
    for (int y = 0; y < light.rows; ++y) {
        const float *l = light.ptr<float>(y);
        const float *m = faceMask.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x, ++i) {
            const float weight = npMax(m[x], floorW);
            weights[i] = weight;
            prod[i] = l[x] * weight;
            if (!std::isfinite(l[x]) || !std::isfinite(weight))
                throw std::runtime_error("NOT-PORTED: np.average of non-finite Lab");
        }
    }
    const float num = fpk::npy::pairwiseF32(prod.data(), n);
    const float den = fpk::npy::pairwiseF32(weights.data(), n);
    if (den == 0.f) throw std::runtime_error("Weights sum to zero, can't be normalized");
    return num / den;
}

float medianInside(const cv::Mat &light, const cv::Mat &mouth) {
    std::vector<float> values;
    values.reserve(static_cast<std::size_t>(light.rows) * static_cast<std::size_t>(light.cols) / 8);
    const float gate = f32(0.08);
    for (int y = 0; y < light.rows; ++y) {
        const float *l = light.ptr<float>(y);
        const float *m = mouth.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            if (!(m[x] > gate)) continue;
            if (!std::isfinite(l[x])) throw std::runtime_error("NOT-PORTED: np.median of non-finite Lab");
            values.push_back(l[x]);
        }
    }
    if (values.empty()) return 0.f;
    std::sort(values.begin(), values.end());
    const std::size_t n = values.size();
    if (n % 2) return values[n / 2];
    // np.mean of the two middle float32 values, which stays float32 in NumPy 2.4.4.
    return (values[n / 2 - 1] + values[n / 2]) / 2.f;
}

// light += (100 - light) * mask * factor * amount, left to right, each Python float cast on its own multiply.
void addLift(cv::Mat &light, const cv::Mat &mask, double factor, double amount) {
    for (int y = 0; y < light.rows; ++y) {
        float *l = light.ptr<float>(y);
        const float *w = mask.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float rhs = (f32(100.0) - l[x]) * w[x];
            rhs = rhs * f32(factor);
            rhs = rhs * f32(amount);
            l[x] = l[x] + rhs;
        }
    }
}

cv::Mat chromaOf(const cv::Mat &green, const cv::Mat &blue) {
    cv::Mat chroma(green.rows, green.cols, CV_32F);
    for (int y = 0; y < green.rows; ++y) {
        const float *g = green.ptr<float>(y);
        const float *b = blue.ptr<float>(y);
        float *d = chroma.ptr<float>(y);
        for (int x = 0; x < green.cols; ++x) {
            const float g2 = g[x] * g[x];
            const float b2 = b[x] * b[x];
            d[x] = std::sqrt(g2 + b2);
        }
    }
    return chroma;
}

// portrait.py _tone_pass, line 342. neck is null when Python's neck_mask is None.
cv::Mat tonePass(const cv::Mat &rgb, const Face &face, int shiftX, int shiftY, const cv::Mat &faceMask,
                 const cv::Mat *neck, const std::map<std::string, int> &on, double scale) {
    bool wants = false;
    for (const char *key : kTone) {
        if (ctrlOf(on, key)) wants = true;
    }
    if (!wants) return rgb;

    cv::Mat unit(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3b *s = rgb.ptr<cv::Vec3b>(y);
        cv::Vec3f *d = unit.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) d[x][c] = static_cast<float>(s[x][c]) / f32(255.0);
        }
    }
    cv::Mat lab;
    cv::cvtColor(unit, lab, cv::COLOR_RGB2Lab);
    if (lab.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: COLOR_RGB2Lab did not return float32");
    std::vector<cv::Mat> ch(3);
    cv::split(lab, ch);
    cv::Mat &light = ch[0];
    cv::Mat &green = ch[1];
    cv::Mat &blue = ch[2];
    const int boxW = face.box[2];
    const int boxH = face.box[3];

    if (ctrlOf(on, "faceBrighten"))
        addLift(light, faceMask, 0.20, amountOf(on, "faceBrighten", scale));

    if (ctrlOf(on, "removeShine")) {
        const cv::Mat chroma = chromaOf(green, blue);
        const double amt = amountOf(on, "removeShine", scale);
        for (int y = 0; y < light.rows; ++y) {
            float *l = light.ptr<float>(y);
            const float *c = chroma.ptr<float>(y);
            const float *face = faceMask.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) {
                const float hi = clipF((l[x] - f32(80.0)) / f32(18.0), f32(0.0), f32(1.0));
                const float dull = clipF((f32(22.0) - c[x]) / f32(22.0), f32(0.0), f32(1.0));
                float rhs = (hi * dull) * face[x];
                rhs = rhs * f32(14.0);
                rhs = rhs * f32(amt);
                l[x] = l[x] - rhs;
            }
        }
    }

    if (ctrlOf(on, "eyeBrighten") || ctrlOf(on, "eyeBags")) {
        const Pt eyes[2] = {{face.eyeA.first, face.eyeA.second}, {face.eyeB.first, face.eyeB.second}};
        for (const Pt &eye : eyes) {
            const Pt point = shiftPoint(eye.x, eye.y, shiftX, shiftY);
            if (ctrlOf(on, "eyeBrighten")) {
                const cv::Mat eyeMask = spotMask(rgb.rows, rgb.cols, point.x, point.y, boxW * 0.20, boxH * 0.10, 0.0);
                const cv::Mat chroma = chromaOf(green, blue);
                const double amt = amountOf(on, "eyeBrighten", scale);
                for (int y = 0; y < rgb.rows; ++y) {
                    float *l = light.ptr<float>(y);
                    const float *c = chroma.ptr<float>(y);
                    const float *e = eyeMask.ptr<float>(y);
                    for (int x = 0; x < rgb.cols; ++x) {
                        const float bright = clipF((l[x] - f32(45.0)) / f32(40.0), f32(0.0), f32(1.0));
                        const float pale = clipF((f32(26.0) - c[x]) / f32(26.0), f32(0.0), f32(1.0));
                        const float white = bright * pale;
                        float rhs = (f32(100.0) - l[x]) * e[x];
                        rhs = rhs * white;
                        rhs = rhs * f32(0.34);
                        rhs = rhs * f32(amt);
                        l[x] = l[x] + rhs;
                    }
                }
            }
            if (ctrlOf(on, "eyeBags")) {
                const cv::Mat under =
                    spotMask(rgb.rows, rgb.cols, point.x, point.y + boxH * 0.11, boxW * 0.19, boxH * 0.075, 0.0);
                const float reference = weightedAverage(light, faceMask);
                const double amt = amountOf(on, "eyeBags", scale);
                for (int y = 0; y < rgb.rows; ++y) {
                    float *l = light.ptr<float>(y);
                    const float *u = under.ptr<float>(y);
                    for (int x = 0; x < rgb.cols; ++x) {
                        const float deficit = clipF(reference - l[x], f32(0.0), f32(30.0));
                        float rhs = deficit * u[x];
                        rhs = rhs * f32(0.55);
                        rhs = rhs * f32(amt);
                        l[x] = l[x] + rhs;
                    }
                }
            }
        }
    }

    if (ctrlOf(on, "teethBrighten") || ctrlOf(on, "teethWhiten")) {
        const cv::Mat mouth = mouthMask(rgb.rows, rgb.cols, face, shiftX, shiftY);
        const float gate = f32(0.08);
        bool any = false;
        for (int y = 0; y < mouth.rows && !any; ++y) {
            const float *m = mouth.ptr<float>(y);
            for (int x = 0; x < mouth.cols; ++x) {
                if (m[x] > gate) any = true;
            }
        }
        if (any) {
            const float median = medianInside(light, mouth);
            cv::Mat teeth(rgb.rows, rgb.cols, CV_32F);
            for (int y = 0; y < rgb.rows; ++y) {
                const float *l = light.ptr<float>(y);
                const float *m = mouth.ptr<float>(y);
                float *t = teeth.ptr<float>(y);
                for (int x = 0; x < rgb.cols; ++x)
                    t[x] = clipF((l[x] - median) / f32(22.0), f32(0.0), f32(1.0)) * m[x];
            }
            if (ctrlOf(on, "teethBrighten"))
                addLift(light, teeth, 0.26, amountOf(on, "teethBrighten", scale));
            if (ctrlOf(on, "teethWhiten")) {
                const double amt = amountOf(on, "teethWhiten", scale);
                for (int y = 0; y < rgb.rows; ++y) {
                    const float *t = teeth.ptr<float>(y);
                    float *g = green.ptr<float>(y);
                    float *b = blue.ptr<float>(y);
                    for (int x = 0; x < rgb.cols; ++x) {
                        float pull = t[x] * f32(0.5);
                        pull = pull * f32(amt);
                        const float bluePull = b[x] * pull;
                        b[x] = b[x] - bluePull;
                        float prod = g[x] * pull;
                        prod = prod * f32(0.5);
                        g[x] = g[x] - prod;
                    }
                }
            }
        }
    }

    if (neck != nullptr && ctrlOf(on, "neckBrighten"))
        addLift(light, *neck, 0.18, amountOf(on, "neckBrighten", scale));

    for (int y = 0; y < light.rows; ++y) {
        float *l = light.ptr<float>(y);
        float *g = green.ptr<float>(y);
        float *b = blue.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            l[x] = clipF(l[x], f32(0.0), f32(100.0));
            g[x] = clipF(g[x], f32(-127.0), f32(127.0));
            b[x] = clipF(b[x], f32(-127.0), f32(127.0));
        }
    }
    cv::Mat merged;
    cv::merge(ch, merged);
    cv::Mat rgbF;
    cv::cvtColor(merged, rgbF, cv::COLOR_Lab2RGB);
    cv::Mat out(rgb.rows, rgb.cols, CV_8UC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *s = rgbF.ptr<cv::Vec3f>(y);
        cv::Vec3b *d = out.ptr<cv::Vec3b>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) d[x][c] = u8FromUnit(npRint(s[x][c] * f32(255.0)));
        }
    }
    return out;
}

}  // namespace

std::map<std::string, int> normalizePortrait(const PortraitInput &values) {
    std::map<std::string, int> out;
    if (!values.isDict) return out;
    for (const char *key : kControls) {
        const int amount = clampAmount(fieldOf(values, key));
        if (amount) out.emplace(key, amount);
    }
    const PyScalar *strength = fieldOf(values, "strength");
    if (strength == nullptr || strength->kind == PyScalar::Kind::Null) out.emplace("strength", 100);
    else out.emplace("strength", clampAmount(strength));
    return out;
}

bool portraitIsOff(const std::map<std::string, int> &values) {
    if (values.empty()) return true;
    for (const char *key : kControls) {
        if (ctrlOf(values, key)) return false;
    }
    return true;
}

cv::Mat neckMask(int rows, int cols, int x, int y, int w, int h) {
    cv::Mat mask(rows, cols, CV_32F, cv::Scalar(0));
    drawEllipse(mask, x + w / 2.0, y + h * 1.28, w * 0.40, h * 0.38, 0.0);
    mask = feather(mask, static_cast<double>(std::max(w, h)));
    const double jaw = static_cast<double>(y) + static_cast<double>(h) * 0.96;
    const double span = static_cast<double>(h) * 0.10;
    const float jawF = f32(jaw);
    const float spanF = f32(span);
    for (int row = 0; row < rows; ++row) {
        const float ramp = clipF((static_cast<float>(row) - jawF) / spanF, f32(0.0), f32(1.0));
        float *line = mask.ptr<float>(row);
        for (int col = 0; col < cols; ++col) line[col] = line[col] * ramp;
    }
    return mask;
}

void retouchFace(cv::Mat &rgb, const Face &face, const std::map<std::string, int> &on, double scale) {
    requireRgb(rgb, "retouchFace");
    const int height = rgb.rows;
    const int width = rgb.cols;
    const int x = face.box[0];
    const int y = face.box[1];
    const int w = face.box[2];
    const int h = face.box[3];
    const int left = pyTrunc(std::max(0.0, static_cast<double>(x) - static_cast<double>(w) * 0.35));
    const int top = pyTrunc(std::max(0.0, static_cast<double>(y) - static_cast<double>(h) * 0.30));
    const int right = pyTrunc(std::min(static_cast<double>(width), static_cast<double>(x) + static_cast<double>(w) * 1.35));
    const int bottom = pyTrunc(std::min(static_cast<double>(height), static_cast<double>(y) + static_cast<double>(h) * 1.85));
    if (right <= left || bottom <= top) return;

    const cv::Rect cropRect(left, top, right - left, bottom - top);
    const cv::Mat crop = rgb(cropRect).clone();
    const cv::Mat skin = skinGate(crop);
    const int sx = x - left;
    const int sy = y - top;
    const cv::Mat faceMask = mulF(ellipseMask(crop.rows, crop.cols, sx, sy, w, h, 0.52, 0.62), skin);
    if (npMaxOf(faceMask) <= f32(0.02)) return;

    cv::Mat work = crop;
    if (ctrlOf(on, "blemishes")) work = clearSpots(work, faceMask, amountOf(on, "blemishes", scale));
    if (ctrlOf(on, "faceSmoothen"))
        work = soften(work, faceMask, amountOf(on, "faceSmoothen", scale) * 0.8);

    cv::Mat neck;
    const cv::Mat *neckPtr = nullptr;
    if (ctrlOf(on, "neckSmoothen") || ctrlOf(on, "neckBrighten")) {
        neck = mulF(neckMask(crop.rows, crop.cols, sx, sy, w, h), skin);
        neckPtr = &neck;
        if (ctrlOf(on, "neckSmoothen"))
            work = soften(work, neck, amountOf(on, "neckSmoothen", scale) * 0.7);
    }
    work = tonePass(work, face, left, top, faceMask, neckPtr, on, scale);
    if (work.type() != CV_8UC3 || work.rows != crop.rows || work.cols != crop.cols)
        throw std::runtime_error("portrait retouch changed the crop");
    work.copyTo(rgb(cropRect));
}

cv::Mat applyPortrait(const cv::Mat &image, const PortraitInput &values) {
    const std::map<std::string, int> on = normalizePortrait(values);
    if (portraitIsOff(on)) return image;
    const auto strength = on.find("strength");
    const int strengthValue = strength == on.end() ? 100 : strength->second;
    const double scale = static_cast<double>(strengthValue) / 100.0;
    if (scale <= 0.0) return image;
    requireRgb(image, "apply_portrait");
    const cv::Mat rgb = image.isContinuous() ? image : image.clone();
    const std::vector<Face> faces = detectFaces(rgb);
    if (faces.empty()) return image;
    cv::Mat out = rgb.clone();
    for (const Face &face : faces) retouchFace(out, face, on, scale);
    return out;
}

}  // namespace fpk::edit
