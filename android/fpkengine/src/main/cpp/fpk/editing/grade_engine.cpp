#include "grade_engine.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

#include <opencv2/imgproc.hpp>

#if defined(__has_include)
#if __has_include("pyjson.h")
#include "pyjson.h"
#else
#include "pending/pyjson_api.h"
#endif
#else
#include "pending/pyjson_api.h"
#endif

namespace fpk::edit {

namespace {

// grade.py TUNING. Python floats. Each one is cast to float32 at the moment it meets a float32 array.
constexpr double kWarmthStops = 0.7;
constexpr double kTintGreen = 0.5;
constexpr double kTintSide = 0.25;
constexpr double kExposureKnee = 0.3;
constexpr double kContrastPower = 0.6;
constexpr double kContrastFlatten = 0.45;
constexpr double kHighlightsDown = 0.25;
constexpr double kHighlightsUp = 0.2;
constexpr double kShadowsUp = 0.9;
constexpr double kShadowsDown = 0.5;
constexpr double kWhitesUp = 0.3;
constexpr double kWhitesDown = 0.22;
constexpr double kBlacksUp = 0.16;
constexpr double kBlacksDown = 0.14;
constexpr double kSaturation = 1.0;
constexpr double kVibrance = 0.8;
constexpr double kClarity = 1.6;
constexpr double kTexture = 2.4;
constexpr double kDehazeSpread = 0.55;
constexpr double kDehazeColour = 0.35;
constexpr double kHslHue = 30.0;
constexpr double kHslLum = 0.55;
constexpr double kGradeTint = 0.45;
constexpr double kGradeLum = 0.4;
constexpr double kGrayMixer = 1.2;

const char *kGrayBands[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const double kHslCenter[] = {0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 275.0, 315.0};

bool pyTruth(double value) { return value != 0.0; }

float f32(double value) { return static_cast<float>(value); }

// np.minimum / np.maximum. A NaN in either argument is a NaN result.
float nmin(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::nanf("");
    return a < b ? a : b;
}

float nmax(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::nanf("");
    return a > b ? a : b;
}

// np.clip(..., 0, 1) on one float32. NaN stays NaN. ±inf land on the ends.
float clip01(float v) {
    if (std::isnan(v)) return v;
    if (v < 0.f) return 0.f;
    if (v > 1.f) return 1.f;
    return v;
}

// NumPy remainder for a finite divisor. The sign follows the divisor, unlike std::fmod.
float npRemainder(float a, float b) {
    if (!(b != 0.f) || std::isnan(a) || std::isnan(b) || std::isinf(a)) return std::numeric_limits<float>::quiet_NaN();
    float r = std::fmod(a, b);
    if (r != 0.f && (r < 0.f) != (b < 0.f)) r += b;
    return r;
}

double npRemainder(double a, double b) {
    if (!(b != 0.0) || std::isnan(a) || std::isnan(b) || std::isinf(a)) return std::numeric_limits<double>::quiet_NaN();
    double r = std::fmod(a, b);
    if (r != 0.0 && (r < 0.0) != (b < 0.0)) r += b;
    return r;
}

// grade.py `_luma` for one pixel. s = r*m0; s = s+g*m1; s = s+b*m2, each coefficient cast to float32.
float luma3(float r, float g, float b) {
    float s = r * f32(0.2126);
    s = s + g * f32(0.7152);
    s = s + b * f32(0.0722);
    return s;
}

float toLinear1(float encoded) {
    // grade.py `_to_linear`. No clip. `** 2.4` is float32 np.power.
    if (encoded <= f32(0.04045)) return encoded / f32(12.92);
    const float base = (encoded + f32(0.055)) / f32(1.055);
    return powf(base, f32(2.4));
}

float toSrgb1(float linear) {
    // grade.py `_to_srgb`. Clip first. The exponent is float32(float64(1/2.4)).
    const float x = clip01(linear);
    if (x <= f32(0.0031308)) return x * f32(12.92);
    return f32(1.055) * powf(x, f32(1.0 / 2.4)) - f32(0.055);
}

void requireFloat(const cv::Mat &image, int channels, const char *what) {
    const int type = channels == 1 ? CV_32FC1 : CV_32FC3;
    if (image.type() != type) throw std::runtime_error(what);
}

double needAmount(const std::map<std::string, double> &amount, const char *name) {
    const auto found = amount.find(name);
    if (found == amount.end()) throw std::out_of_range(std::string("amount ") + name);
    return found->second;
}

float smooth1(double edge0, double edge1, float value) {
    // grade.py `_smoothstep`. (edge1 - edge0) is one Python subtraction, then one float32 cast.
    const float t = clip01((value - f32(edge0)) / f32(edge1 - edge0));
    const float tt = t * t;
    return tt * (f32(3.0) - f32(2.0) * t);
}

float band1(float hue, double center) {
    float distance = std::fabs(hue - f32(center));
    distance = nmin(distance, f32(360.0) - distance);
    return clip01(f32(1.0) - nmax(distance - f32(12.0), 0.f) / f32(38.0));
}

bool hslCenter(const std::string &color, double &center) {
    for (int i = 0; i < 8; ++i) {
        if (color == kGrayBands[i]) {
            center = kHslCenter[i];
            return true;
        }
    }
    return false;
}

void hsv1(float red, float green, float blue, float &hue, float &sat, float &val) {
    // grade.py `_to_hsv`. Ties stay with the earlier channel.
    const float maxc = nmax(nmax(red, green), blue);
    const float minc = nmin(nmin(red, green), blue);
    const float delta = maxc - minc;
    const float tiny = f32(1e-6);
    const float safe = nmax(delta, tiny);
    float h = 0.f;
    if (maxc == red) h = npRemainder((green - blue) / safe, f32(6.0));
    else if (maxc == green) h = (blue - red) / safe + f32(2.0);
    else if (maxc == blue) h = (red - green) / safe + f32(4.0);
    if (delta <= tiny) h = 0.f;
    else h = npRemainder(h * f32(60.0), f32(360.0));
    hue = h;
    sat = maxc <= tiny ? 0.f : delta / nmax(maxc, tiny);
    val = maxc;
}

void fromHsv1(float hue, float sat, float val, float &red, float &green, float &blue) {
    // grade.py `_from_hsv`. floor then astype(int32) truncates toward zero; `% 6` follows.
    const float sectorPos = npRemainder(hue, f32(360.0)) / f32(60.0);
    const float chroma = val * clip01(sat);
    const float cross = chroma * (f32(1.0) - std::fabs(npRemainder(sectorPos, f32(2.0)) - f32(1.0)));
    const float floor = val - chroma;
    const float floored = std::floor(sectorPos);
    int sector = 0;
    if (std::isfinite(floored)) {
        sector = static_cast<int>(floored) % 6;
        if (sector < 0) sector += 6;
    }
    float r = 0.f, g = 0.f, b = 0.f;
    switch (sector) {
    case 0: r = chroma; g = cross; b = 0.f; break;
    case 1: r = cross; g = chroma; b = 0.f; break;
    case 2: r = 0.f; g = chroma; b = cross; break;
    case 3: r = 0.f; g = cross; b = chroma; break;
    case 4: r = cross; g = 0.f; b = chroma; break;
    default: r = chroma; g = 0.f; b = cross; break;
    }
    red = r + floor;
    green = g + floor;
    blue = b + floor;
}

void purePaint(double hue, float paint[3]) {
    // grade.py `_pure`. The hue maths stays float64. np.array(..., dtype=float32) casts once.
    const double position = npRemainder(hue, 360.0) / 60.0;
    if (!std::isfinite(position)) throw std::invalid_argument("pure");
    const double cross = 1.0 - std::fabs(npRemainder(position, 2.0) - 1.0);
    int sector = static_cast<int>(position) % 6;
    if (sector < 0) sector += 6;
    const float c = f32(cross);
    const float table[6][3] = {{1.f, c, 0.f}, {c, 1.f, 0.f}, {0.f, 1.f, c}, {0.f, c, 1.f}, {c, 0.f, 1.f}, {1.f, 0.f, c}};
    paint[0] = table[sector][0];
    paint[1] = table[sector][1];
    paint[2] = table[sector][2];
}

float smoothMask(float t) {
    const float tt = t * t;
    return tt * (f32(3.0) - f32(2.0) * t);
}

}  // namespace

// Thread-local stop_when stack. Internal linkage so it is not a second copy of anyone else's symbol.
static thread_local std::vector<std::function<bool()>> gStopStack;

// The top check, as a plain function pointer for setGuardStop.
static bool publishedStop() {
    if (gStopStack.empty() || !gStopStack.back()) return false;
    return gStopStack.back()();
}

StopWhen::StopWhen(std::function<bool()> check) {
    gStopStack.push_back(std::move(check));
    setGuardStop(&publishedStop);
    armed_ = true;
}

StopWhen::~StopWhen() {
    if (!armed_) return;
    if (!gStopStack.empty()) gStopStack.pop_back();
    setGuardStop(gStopStack.empty() ? nullptr : &publishedStop);
}

StopWhen::StopWhen(StopWhen &&other) noexcept : armed_(other.armed_) { other.armed_ = false; }

StopWhen stopWhen(std::function<bool()> check) { return StopWhen(std::move(check)); }

cv::Mat guard(const cv::Mat &rgb, const std::function<cv::Mat()> &stage) {
    // grade.py `_guard`. The stop check runs before the stage. A wrong shape keeps the picture.
    if (!gStopStack.empty() && gStopStack.back() && gStopStack.back()()) throw RenderStopped();
    try {
        cv::Mat out = stage();
        if (out.dims != 2 || out.rows != rgb.rows || out.cols != rgb.cols || out.channels() != rgb.channels()) return rgb;
        return out;
    } catch (const RenderStopped &) {
        throw;
    } catch (const std::exception &) {
        return rgb;
    }
}

cv::Mat luma(const cv::Mat &rgb) {
    requireFloat(rgb, 3, "luma expects float32 RGB");
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = luma3(in[x][0], in[x][1], in[x][2]);
    }
    return out;
}

cv::Mat gradeEngineToLinear(const cv::Mat &rgb) {
    if (rgb.type() != CV_32FC1 && rgb.type() != CV_32FC3) throw std::runtime_error("toLinear expects float32");
    cv::Mat out(rgb.rows, rgb.cols, rgb.type());
    if (rgb.channels() == 1) {
        for (int y = 0; y < rgb.rows; ++y) {
            const float *in = rgb.ptr<float>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < rgb.cols; ++x) o[x] = toLinear1(in[x]);
        }
        return out;
    }
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toLinear1(in[x][c]);
    }
    return out;
}

cv::Mat toSrgb(const cv::Mat &linear) {
    if (linear.type() != CV_32FC1 && linear.type() != CV_32FC3) throw std::runtime_error("toSrgb expects float32");
    cv::Mat out(linear.rows, linear.cols, linear.type());
    if (linear.channels() == 1) {
        for (int y = 0; y < linear.rows; ++y) {
            const float *in = linear.ptr<float>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < linear.cols; ++x) o[x] = toSrgb1(in[x]);
        }
        return out;
    }
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toSrgb1(in[x][c]);
    }
    return out;
}

cv::Mat balance(const cv::Mat &linear, double warmth, double tint) {
    // grade.py `_balance`. `2.0 ** expr` is float64, then dtype=float32 casts each gain once.
    requireFloat(linear, 3, "balance expects float32 RGB");
    if (!pyTruth(warmth) && !pyTruth(tint)) return linear;
    const float gains[3] = {f32(std::pow(2.0, warmth * kWarmthStops + tint * kTintSide)),
                            f32(std::pow(2.0, -tint * kTintGreen)),
                            f32(std::pow(2.0, -warmth * kWarmthStops + tint * kTintSide))};
    cv::Mat out(linear.rows, linear.cols, CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(in[x][c] * gains[c]);
    }
    return out;
}

cv::Mat exposure(const cv::Mat &linear, double stops) {
    // grade.py `_exposure`. gain = float(2.0 ** (stops * 5)) is float64, then cast once onto the array.
    requireFloat(linear, 3, "exposure expects float32 RGB");
    if (!pyTruth(stops)) return linear;
    const double gain = std::pow(2.0, stops * 5.0);
    const float g = f32(gain);
    cv::Mat out(linear.rows, linear.cols, CV_32FC3);
    if (stops < 0.0) {
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = clip01(in[x][c] * g);
        }
        return out;
    }
    const double knee = 1.0 - kExposureKnee * std::min(1.0, stops * 5.0);
    const double room = std::max(1.0 - knee, 1e-3);
    const double top = (gain - knee) / room;
    const float kneeF = f32(knee);
    const float roomF = f32(room);
    const float den = f32(top / (1.0 + top));
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float v = in[x][c] * g;
                float chosen = v;
                if (v > kneeF) {
                    const float excess = nmax(v - kneeF, 0.f) / roomF;
                    const float frac = excess / (1.f + excess);
                    chosen = kneeF + (roomF * frac) / den;
                }
                o[x][c] = clip01(chosen);
            }
        }
    }
    return out;
}

cv::Mat gradeEngineSmoothstep(double edge0, double edge1, const cv::Mat &value) {
    requireFloat(value, 1, "smoothstep expects float32");
    cv::Mat out(value.rows, value.cols, CV_32F);
    for (int y = 0; y < value.rows; ++y) {
        const float *in = value.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < value.cols; ++x) o[x] = smooth1(edge0, edge1, in[x]);
    }
    return out;
}

cv::Mat tone(const cv::Mat &linear, double contrast, double highlights, double shadows, double whites, double blacks) {
    // grade.py `_tone`. Highlights and shadows blur with cv2.GaussianBlur(light, (0, 0), sigma).
    requireFloat(linear, 3, "tone expects float32 RGB");
    if (!pyTruth(contrast) && !pyTruth(highlights) && !pyTruth(shadows) && !pyTruth(whites) && !pyTruth(blacks))
        return linear;
    cv::Mat lumaPic = luma(linear);
    cv::Mat light(lumaPic.rows, lumaPic.cols, CV_32F);
    for (int y = 0; y < lumaPic.rows; ++y) {
        float *L = lumaPic.ptr<float>(y);
        float *p = light.ptr<float>(y);
        for (int x = 0; x < lumaPic.cols; ++x) {
            L[x] = nmax(L[x], 0.f);
            p[x] = powf(L[x], f32(1.0 / 2.2));
        }
    }
    cv::Mat region;
    if (pyTruth(highlights) || pyTruth(shadows)) {
        const double sigma = std::max(2.0, std::min(light.rows, light.cols) * 0.02);
        cv::Mat blurred;
        cv::GaussianBlur(light, blurred, cv::Size(0, 0), sigma);
        region = cv::Mat(light.rows, light.cols, CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *a = light.ptr<float>(y);
            const float *b = blurred.ptr<float>(y);
            float *o = region.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) o[x] = 0.5f * a[x] + 0.5f * b[x];
        }
    }
    cv::Mat target = light.clone();
    if (pyTruth(contrast)) {
        if (contrast > 0.0) {
            const float power = f32(1.0 + contrast * kContrastPower);
            for (int y = 0; y < target.rows; ++y) {
                float *t = target.ptr<float>(y);
                for (int x = 0; x < target.cols; ++x) {
                    const float lifted = powf(t[x], power);
                    const float other = powf(1.f - t[x], power);
                    t[x] = lifted / nmax(lifted + other, f32(1e-6));
                }
            }
        } else {
            const float flatK = f32(1.0 - kContrastFlatten);
            const float neg = f32(-contrast);
            for (int y = 0; y < target.rows; ++y) {
                float *t = target.ptr<float>(y);
                for (int x = 0; x < target.cols; ++x) {
                    const float flat = 0.5f + (t[x] - 0.5f) * flatK;
                    t[x] = t[x] + (flat - t[x]) * neg;
                }
            }
        }
    }
    auto scaleBy = [&](const cv::Mat &weight, double coef) {
        const float k = f32(coef);
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            const float *w = weight.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] = t[x] * (1.f + k * w[x]);
        }
    };
    if (pyTruth(highlights)) {
        cv::Mat weight(light.rows, light.cols, CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *r = region.ptr<float>(y);
            float *w = weight.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) w[x] = smooth1(0.35, 0.95, r[x]);
        }
        scaleBy(weight, highlights * (highlights < 0.0 ? kHighlightsDown : kHighlightsUp));
    }
    if (pyTruth(shadows)) {
        cv::Mat weight(light.rows, light.cols, CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *r = region.ptr<float>(y);
            float *w = weight.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) w[x] = 1.f - smooth1(0.0, 0.6, r[x]);
        }
        scaleBy(weight, shadows * (shadows > 0.0 ? kShadowsUp : kShadowsDown));
    }
    if (pyTruth(whites)) {
        cv::Mat weight(light.rows, light.cols, CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *r = light.ptr<float>(y);
            float *w = weight.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) w[x] = smooth1(0.4, 1.0, r[x]);
        }
        scaleBy(weight, whites * (whites > 0.0 ? kWhitesUp : kWhitesDown));
    }
    if (pyTruth(blacks)) {
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            const float *r = light.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) {
                const float weight = 1.f - smooth1(0.0, 0.45, r[x]);
                if (blacks > 0.0) {
                    const float k = f32(blacks * kBlacksUp);
                    t[x] = t[x] + (k * weight) * (1.f - t[x]);
                } else {
                    t[x] = t[x] + f32(blacks * kBlacksDown) * weight;
                }
            }
        }
    }
    cv::Mat out(linear.rows, linear.cols, CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *t = target.ptr<float>(y);
        const float *L = lumaPic.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x) {
            const float clipped = clip01(t[x]);
            const float newLuma = powf(clipped, f32(2.2));
            const float ratio = newLuma / nmax(L[x], f32(1e-5));
            const float mix = clip01(L[x] / f32(1e-3));
            const float keep = 1.f - mix;
            for (int c = 0; c < 3; ++c) {
                const float scaled = in[x][c] * ratio;
                const float added = in[x][c] + (newLuma - L[x]);
                o[x][c] = clip01(scaled * mix + added * keep);
            }
        }
    }
    return out;
}

cv::Mat fade(const cv::Mat &rgb, double amount) {
    // grade.py `_fade`. `1.0 - floor` stays float64 and is cast on its own, apart from `floor`.
    requireFloat(rgb, 3, "fade expects float32 RGB");
    if (amount <= 0.0) return rgb;
    const double floor = amount * 0.16;
    const float add = f32(floor);
    const float gain = f32(1.0 - floor);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = add + in[x][c] * gain;
    }
    return out;
}

cv::Mat clarity(const cv::Mat &rgb, double amount) {
    // grade.py `_clarity`. Radius is int(round(min(shape) * 0.01)) | 1, then at least 3.
    requireFloat(rgb, 3, "clarity expects float32 RGB");
    if (!pyTruth(amount)) return rgb;
    const cv::Mat light = luma(rgb);
    // Python round() with no ndigits: fpk::edit::pyRound (pending/pyjson_api.h until pyjson.h exists).
    const int rounded = static_cast<int>(pyRound(std::min(light.rows, light.cols) * 0.01));
    const int radius = std::max(3, rounded | 1);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(radius, radius), 0);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float delta = (L[x] - s[x]) * f32(amount);
            delta = delta * f32(kClarity);
            const float lifted = clip01(L[x] + delta);
            const float ratio = lifted / nmax(L[x], f32(1e-3));
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(in[x][c] * ratio);
        }
    }
    return out;
}

cv::Mat colour(const cv::Mat &rgb, double vibrance, double saturation) {
    // grade.py `_colour`. global_factor is one float64, then np.full casts it to float32.
    requireFloat(rgb, 3, "colour expects float32 RGB");
    if (!pyTruth(vibrance) && !pyTruth(saturation)) return rgb;
    const cv::Mat light = luma(rgb);
    const float global = f32(1.0 + saturation * (saturation < 0.0 ? 1.0 : kSaturation));
    const float vib = f32(vibrance * kVibrance);
    const bool useVibrance = pyTruth(vibrance);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float factor = global;
            if (useVibrance) {
                const float peak = nmax(nmax(nmax(in[x][0], in[x][1]), in[x][2]), f32(1e-3));
                const float mn = nmin(nmin(in[x][0], in[x][1]), in[x][2]);
                const float already = (peak - mn) / peak;
                factor = factor * (1.f + vib * (1.f - already));
            }
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(L[x] + (in[x][c] - L[x]) * factor);
        }
    }
    return out;
}

cv::Mat texture(const cv::Mat &rgb, double amount) {
    // grade.py `_texture`. cv2.GaussianBlur(light, (3, 3), 0).
    requireFloat(rgb, 3, "texture expects float32 RGB");
    if (!pyTruth(amount)) return rgb;
    const cv::Mat light = luma(rgb);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(3, 3), 0);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float delta = (L[x] - s[x]) * f32(amount);
            delta = delta * f32(kTexture);
            const float lifted = clip01(L[x] + delta);
            const float ratio = lifted / nmax(L[x], f32(1e-3));
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(in[x][c] * ratio);
        }
    }
    return out;
}

cv::Mat dehaze(const cv::Mat &rgb, double amount) {
    // grade.py `_dehaze`. spread and colour are finished Python floats, each cast once.
    requireFloat(rgb, 3, "dehaze expects float32 RGB");
    if (!pyTruth(amount)) return rgb;
    const cv::Mat light = luma(rgb);
    const float spread = f32(1.0 + amount * kDehazeSpread);
    const float colourK = f32(1.0 + amount * kDehazeColour);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float base = (L[x] - 0.5f) * spread + 0.5f;
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(base + (in[x][c] - L[x]) * colourK);
        }
    }
    return out;
}

cv::Mat splitTone(const cv::Mat &rgb, double highlights, double shadows) {
    // grade.py `_split_tone`. warm is float32. The weight chain casts each Python factor on its own.
    requireFloat(rgb, 3, "splitTone expects float32 RGB");
    if (!pyTruth(highlights) && !pyTruth(shadows)) return rgb;
    const cv::Mat light = luma(rgb);
    const float warm[3] = {f32(1.0), f32(0.1), f32(-1.0)};
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            cv::Vec3f p = in[x];
            if (pyTruth(highlights)) {
                const float weight = clip01((L[x] - 0.5f) / 0.5f);
                const float gain = (weight * f32(highlights)) * f32(0.10);
                for (int c = 0; c < 3; ++c) p[c] = p[c] + warm[c] * gain;
            }
            if (pyTruth(shadows)) {
                const float weight = clip01((0.5f - L[x]) / 0.5f);
                const float gain = (weight * f32(shadows)) * f32(0.10);
                for (int c = 0; c < 3; ++c) p[c] = p[c] + warm[c] * gain;
            }
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(p[c]);
        }
    }
    return out;
}

cv::Mat throughTable(const cv::Mat &linear, const BakedLut &lut) {
    // grade.py `_through_table`: srgb_decode(apply_baked(srgb_encode(linear), lut)).
    return srgbDecode(applyBaked(srgbEncode(linear), lut));
}

void toHsv(const cv::Mat &rgb, cv::Mat &hue, cv::Mat &sat, cv::Mat &val) {
    requireFloat(rgb, 3, "toHsv expects float32 RGB");
    hue.create(rgb.rows, rgb.cols, CV_32F);
    sat.create(rgb.rows, rgb.cols, CV_32F);
    val.create(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *h = hue.ptr<float>(y);
        float *s = sat.ptr<float>(y);
        float *v = val.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) hsv1(in[x][0], in[x][1], in[x][2], h[x], s[x], v[x]);
    }
}

cv::Mat fromHsv(const cv::Mat &hue, const cv::Mat &sat, const cv::Mat &val) {
    requireFloat(hue, 1, "fromHsv hue expects float32");
    requireFloat(sat, 1, "fromHsv sat expects float32");
    requireFloat(val, 1, "fromHsv val expects float32");
    if (hue.size() != sat.size() || hue.size() != val.size()) throw std::runtime_error("fromHsv shape");
    cv::Mat out(hue.rows, hue.cols, CV_32FC3);
    for (int y = 0; y < hue.rows; ++y) {
        const float *h = hue.ptr<float>(y);
        const float *s = sat.ptr<float>(y);
        const float *v = val.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < hue.cols; ++x) fromHsv1(h[x], s[x], v[x], o[x][0], o[x][1], o[x][2]);
    }
    return out;
}

cv::Mat bandWeight(const cv::Mat &hue, double center) {
    requireFloat(hue, 1, "bandWeight expects float32");
    cv::Mat out(hue.rows, hue.cols, CV_32F);
    for (int y = 0; y < hue.rows; ++y) {
        const float *in = hue.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < hue.cols; ++x) o[x] = band1(in[x], center);
    }
    return out;
}

std::array<float, 3> pure(double hue) {
    float paint[3];
    purePaint(hue, paint);
    return {paint[0], paint[1], paint[2]};
}

std::vector<double> mergedMixer(const std::vector<double> *own, const std::map<std::string, double> &profile) {
    // grade.py `_merged_mixer`. None and an empty list are eight zeros. A short list raises outside `_guard`.
    std::vector<double> mixer;
    if (own == nullptr || own->empty()) mixer.assign(8, 0.0);
    else mixer = *own;
    if (mixer.size() < 8) throw std::out_of_range("mono mixer");
    for (int index = 0; index < 8; ++index) {
        double extra = 0.0;
        const auto found = profile.find(kGrayBands[index]);
        if (found != profile.end()) extra = found->second;
        const double sum = mixer[static_cast<size_t>(index)] + extra;
        mixer[static_cast<size_t>(index)] = std::max(-100.0, std::min(100.0, sum));
    }
    return mixer;
}

cv::Mat monochrome(const cv::Mat &rgb, const std::vector<double> &mixer, double scale) {
    // grade.py `_monochrome`. The gray mix reads the sRGB hue, then scales the linear grey.
    requireFloat(rgb, 3, "monochrome expects float32 RGB");
    const cv::Mat linear = gradeEngineToLinear(rgb);
    bool any = false;
    for (double value : mixer)
        if (pyTruth(value)) any = true;
    const bool mix = pyTruth(scale) && any;
    const int bands = std::min(8, static_cast<int>(mixer.size()));
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const cv::Vec3f *lin = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float grey = luma3(lin[x][0], lin[x][1], lin[x][2]);
            if (mix) {
                float hue = 0.f, sat = 0.f, val = 0.f;
                hsv1(in[x][0], in[x][1], in[x][2], hue, sat, val);
                float stops = 0.f;
                for (int i = 0; i < bands; ++i) {
                    const double value = mixer[static_cast<size_t>(i)];
                    if (!pyTruth(value)) continue;
                    stops = stops + band1(hue, kHslCenter[i]) * f32(value / 100.0);
                }
                float exponent = stops * sat;
                exponent = exponent * f32(kGrayMixer);
                exponent = exponent * f32(scale);
                grey = grey * powf(f32(2.0), exponent);
            }
            const float encoded = toSrgb1(clip01(grey));
            o[x] = cv::Vec3f(encoded, encoded, encoded);
        }
    }
    return out;
}

cv::Mat hsl(const cv::Mat &rgb, const std::vector<HslRow> *rows, double scale) {
    // grade.py `_hsl`. An unknown colour raises inside the stage, and `_guard` drops the whole stage.
    requireFloat(rgb, 3, "hsl expects float32 RGB");
    if (rows == nullptr || rows->empty() || !pyTruth(scale)) return rgb;
    cv::Mat hue, sat, val;
    toHsv(rgb, hue, sat, val);
    for (const HslRow &row : *rows) {
        double center = 0.0;
        if (!hslCenter(row.first, center)) throw std::out_of_range("hsl " + row.first);
        const double shift = row.second[0];
        const double satAmount = row.second[1];
        const double lumAmount = row.second[2];
        for (int y = 0; y < hue.rows; ++y) {
            float *h = hue.ptr<float>(y);
            float *s = sat.ptr<float>(y);
            float *v = val.ptr<float>(y);
            for (int x = 0; x < hue.cols; ++x) {
                const float weight = band1(h[x], center);
                if (pyTruth(shift)) {
                    float delta = weight * f32(shift / 100.0);
                    delta = delta * f32(kHslHue);
                    delta = delta * f32(scale);
                    h[x] = npRemainder(h[x] + delta, f32(360.0));
                }
                if (pyTruth(satAmount)) {
                    float delta = weight * f32(satAmount / 100.0);
                    delta = delta * f32(scale);
                    s[x] = clip01(s[x] * (1.f + delta));
                }
                if (pyTruth(lumAmount)) {
                    float delta = weight * f32(lumAmount / 100.0);
                    delta = delta * f32(kHslLum);
                    delta = delta * f32(scale);
                    v[x] = clip01(v[x] * (1.f + delta));
                }
            }
        }
    }
    cv::Mat out = fromHsv(hue, sat, val);
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x)
            for (int c = 0; c < 3; ++c) p[x][c] = clip01(p[x][c]);
    }
    return out;
}

cv::Mat wheels(const cv::Mat &rgb, const EngineWheels *spec, double scale) {
    // grade.py `_wheels`. Region order is the dict order. Unknown names are skipped.
    requireFloat(rgb, 3, "wheels expects float32 RGB");
    if (spec == nullptr || !spec->present || !pyTruth(scale) || spec->regions.empty()) return rgb;
    const cv::Mat light = luma(rgb);
    const double blend = std::max(0.0, std::min(100.0, spec->blend)) / 100.0;
    const double balance = std::max(-100.0, std::min(100.0, spec->balance)) / 100.0;
    const float pivot = f32(0.5 + balance * 0.28);
    const float width = f32(0.16 + blend * 0.5);
    cv::Mat out = rgb.clone();
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < out.cols; ++x) {
            const float shadow = clip01((pivot - L[x]) / width);
            const float highlight = clip01((L[x] - pivot) / width);
            const float mid = clip01(f32(1.0) - std::fabs(L[x] - pivot) / width);
            const float masks[4] = {smoothMask(shadow), smoothMask(highlight), smoothMask(mid), 1.f};
            const float body = f32(0.25) + f32(0.75) * clip01(L[x] * f32(4.0));
            for (const EngineWheel &region : spec->regions) {
                int which = -1;
                if (region.name == "shadows") which = 0;
                else if (region.name == "highlights") which = 1;
                else if (region.name == "midtones") which = 2;
                else if (region.name == "global") which = 3;
                if (which < 0) continue;
                const float mask = masks[which];
                if (pyTruth(region.sat)) {
                    float paint[3];
                    purePaint(region.hue, paint);
                    const float paintLuma = luma3(paint[0], paint[1], paint[2]);
                    float factor = mask * body;
                    factor = factor * f32(region.sat / 100.0);
                    factor = factor * f32(kGradeTint);
                    factor = factor * f32(scale);
                    for (int c = 0; c < 3; ++c) p[x][c] = p[x][c] + (paint[c] - paintLuma) * factor;
                }
                if (pyTruth(region.lum)) {
                    float factor = mask * f32(region.lum / 100.0);
                    factor = factor * f32(kGradeLum);
                    factor = factor * f32(scale);
                    for (int c = 0; c < 3; ++c) p[x][c] = p[x][c] + factor;
                }
            }
            for (int c = 0; c < 3; ++c) p[x][c] = clip01(p[x][c]);
        }
    }
    return out;
}

cv::Mat calibration(const cv::Mat &rgb, const std::vector<double> *values, double scale) {
    // grade.py `_calibration`. A list that is not seven numbers raises inside the stage.
    // Light is read once, before the primaries rewrite channels. The result is always clipped.
    requireFloat(rgb, 3, "calibration expects float32 RGB");
    if (values == nullptr || values->empty() || !pyTruth(scale)) return rgb;
    if (values->size() != 7) throw std::runtime_error("calibration");
    const double shadowTint = (*values)[0];
    const double primaries[3][4] = {
        {0, (*values)[1], (*values)[2], 0},
        {1, (*values)[3], (*values)[4], 0},
        {2, (*values)[5], (*values)[6], 0},
    };
    const int towardPlus[3] = {2, 0, 1};
    const int towardMinus[3] = {1, 2, 0};
    const cv::Mat light = luma(rgb);
    cv::Mat out = rgb.clone();
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < out.cols; ++x) {
            for (int index = 0; index < 3; ++index) {
                const int channel = static_cast<int>(primaries[index][0]);
                const double hue = primaries[index][1];
                const double sat = primaries[index][2];
                if (pyTruth(sat)) {
                    const float k = f32(1.0 + (sat / 100.0) * scale);
                    p[x][channel] = L[x] + (p[x][channel] - L[x]) * k;
                }
                if (pyTruth(hue)) {
                    const double mix = (hue / 100.0) * 0.22 * scale;
                    const double am = std::fabs(mix);
                    const int donor = hue > 0.0 ? towardPlus[index] : towardMinus[index];
                    const float donorVal = p[x][donor];
                    float add = donorVal * f32(am);
                    add = add * f32(0.35);
                    p[x][channel] = p[x][channel] + add;
                    p[x][donor] = donorVal * f32(1.0 - am * 0.15);
                }
            }
            if (pyTruth(shadowTint)) {
                const float weight = clip01((f32(0.45) - L[x]) / f32(0.45));
                const double tint = (shadowTint / 100.0) * scale;
                const float bias[3] = {f32(tint * 0.08), f32(-tint * 0.16), f32(tint * 0.08)};
                for (int c = 0; c < 3; ++c) p[x][c] = p[x][c] + bias[c] * weight;
            }
            for (int c = 0; c < 3; ++c) p[x][c] = clip01(p[x][c]);
        }
    }
    return out;
}

cv::Mat engineDevelop(const cv::Mat &rgb, const std::map<std::string, double> &amount, const EngineLayer *layer,
                      const EngineExtra &extra, const EngineSpec &spec,
                      const std::map<std::string, std::vector<float>> &tables, const std::vector<double> *cal,
                      const std::vector<HslRow> *hslRows, bool mono, double scale) {
    // grade.py `_engine_develop` lines 239–277. Amount lookups sit outside `_guard`, as KeyError does.
    requireFloat(rgb, 3, "engineDevelop rgb is not float32 RGB");
    cv::Mat linear = gradeEngineToLinear(rgb);
    const double warmth = needAmount(amount, "warmth");
    const double tint = needAmount(amount, "tint");
    linear = guard(linear, [&] { return balance(linear, warmth, tint); });
    const double exposureAmount = needAmount(amount, "exposure");
    linear = guard(linear, [&] { return exposure(linear, exposureAmount); });
    if (layer != nullptr && layer->lookLut.has_value()) {
        const BakedLut look = *layer->lookLut;
        linear = guard(linear, [&] { return throughTable(linear, look); });
    }
    const double contrast = needAmount(amount, "contrast");
    const double highlights = needAmount(amount, "highlights");
    const double shadows = needAmount(amount, "shadows");
    const double whites = needAmount(amount, "whites");
    const double blacks = needAmount(amount, "blacks");
    linear = guard(linear, [&] { return tone(linear, contrast, highlights, shadows, whites, blacks); });
    cv::Mat picture = toSrgb(linear);
    if (layer != nullptr && layer->rgbLut.has_value()) {
        const BakedLut rgbLut = *layer->rgbLut;
        picture = guard(picture, [&] { return applyBaked(picture, rgbLut); });
    }
    const double fadeAmount = needAmount(amount, "fade");
    picture = guard(picture, [&] { return fade(picture, fadeAmount); });
    const double textureAmount = needAmount(amount, "texture");
    picture = guard(picture, [&] { return texture(picture, textureAmount); });
    const double clarityAmount = needAmount(amount, "clarity");
    picture = guard(picture, [&] { return clarity(picture, clarityAmount); });
    const double dehazeAmount = needAmount(amount, "dehaze");
    picture = guard(picture, [&] { return dehaze(picture, dehazeAmount); });
    const double highlightTone = needAmount(amount, "highlightTone");
    const double shadowTone = needAmount(amount, "shadowTone");
    picture = guard(picture, [&] { return splitTone(picture, highlightTone, shadowTone); });
    picture = guard(picture, [&] { return applyCurves(picture, extra.tables); });
    picture = guard(picture, [&] { return applyCurves(picture, tables); });
    const double vibrance = needAmount(amount, "vibrance");
    const double saturation = needAmount(amount, "saturation");
    picture = guard(picture, [&] { return colour(picture, vibrance, saturation); });
    if (mono) {
        // `_merged_mixer` is an argument of `_guard`, so a short list escapes the stage.
        const std::vector<double> mixer = mergedMixer(spec.mono ? &*spec.mono : nullptr, extra.mixer);
        picture = guard(picture, [&] { return monochrome(picture, mixer, scale); });
    } else {
        picture = guard(picture, [&] { return hsl(picture, hslRows, scale); });
    }
    const EngineWheels &profileWheels = extra.wheels;
    picture = guard(picture, [&] { return wheels(picture, &profileWheels, scale); });
    const EngineWheels &specWheels = spec.wheels;
    picture = guard(picture, [&] { return wheels(picture, &specWheels, scale); });
    picture = guard(picture, [&] { return calibration(picture, cal, scale); });
    return picture;
}

}  // namespace fpk::edit
