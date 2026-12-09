#include "auto_polish.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "auto_balance.h"
#include "npy.h"
#include "pyjson.h"

namespace fpk::edit {
namespace {

constexpr double kPi = 0x1.921fb54442d18p+1;
constexpr double kSkinChromaLow = 12.0;
constexpr double kSkinChromaHigh = 36.0;
constexpr double kSkinWedgeLow = 34.0;
constexpr double kSkinWedgeHigh = 62.0;

PanelNumber asInt(long long v) { return PanelNumber{static_cast<double>(v), true}; }

PanelNumber asFloat(double v) { return PanelNumber{v, false}; }

PanelNumber pyMin(PanelNumber a, PanelNumber b) { return b.n < a.n ? b : a; }

PanelNumber pyMax(PanelNumber a, PanelNumber b) { return a.n < b.n ? b : a; }

PanelNumber pyAdd(PanelNumber a, PanelNumber b) { return PanelNumber{a.n + b.n, a.isInt && b.isInt}; }

long long pyTrunc(double value) {
    if (!std::isfinite(value)) throw std::runtime_error("int() of a non-finite float");
    return static_cast<long long>(value);
}

// Python float % . (-0.0) % 360 is +0.0, the same rule hueGap uses.
double pyMod(double a, double b) {
    double r = std::fmod(a, b);
    if (r != 0.0 && ((b > 0.0 && r < 0.0) || (b < 0.0 && r > 0.0))) r += b;
    if (r == 0.0) return 0.0;
    return r;
}

double degrees(double radians) { return radians * (180.0 / kPi); }

float f32(double value) { return static_cast<float>(value); }

int64_t pixelCount(const cv::Mat &image) { return static_cast<int64_t>(image.rows) * image.cols; }

double boolMean(int64_t count, int64_t n) {
    if (n <= 0) throw std::runtime_error("mean of an empty array");
    return static_cast<double>(count) / static_cast<double>(n);
}

bool maskOn(const cv::Mat &mask) { return !mask.empty(); }

bool anyOn(const cv::Mat &mask) {
    if (mask.empty()) return false;
    for (int y = 0; y < mask.rows; ++y) {
        const std::uint8_t *row = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x)
            if (row[x]) return true;
    }
    return false;
}

void requireRgb32(const cv::Mat &image) {
    if (image.empty() || image.type() != CV_32FC3)
        throw std::runtime_error("NOT-PORTED: render is not RGB float32");
}

PanelNumber getNum(const PanelValues &values, const std::string &key, PanelNumber fallback) {
    for (const auto &item : values)
        if (item.first == key) return item.second;
    return fallback;
}

void setNum(PanelValues &values, const std::string &key, PanelNumber value) {
    for (auto &item : values)
        if (item.first == key) {
            item.second = value;
            return;
        }
    values.emplace_back(key, value);
}

HslRow getHsl(const Hsl &hsl, const std::string &band) {
    for (const auto &item : hsl)
        if (item.first == band) return item.second;
    return {};
}

void setHsl(Hsl &hsl, const std::string &band, HslRow row) {
    for (auto &item : hsl)
        if (item.first == band) {
            item.second = row;
            return;
        }
    hsl.emplace_back(band, row);
}

// _to_linear, auto_settings.py:145. NumPy 2 keeps this float32. polish does not
// read the fields that use it; np.power may differ by 1 ulp from std::pow.
cv::Mat toLinear(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    const float cut = f32(0.04045);
    const float slope = f32(12.92);
    const float a = f32(0.055);
    const float b = f32(1.055);
    const float gamma = f32(2.4);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = in[x][c];
                if (v <= cut) o[x][c] = v / slope;
                else {
                    const float lifted = (v + a) / b;
                    o[x][c] = std::pow(lifted, gamma);
                }
            }
    }
    return out;
}

// _luminance, auto_settings.py:141. ((c0*0.2126) + (c1*0.7152)) + (c2*0.0722) in float32.
cv::Mat luminance(const cv::Mat &linear) {
    cv::Mat out(linear.rows, linear.cols, CV_32FC1);
    const float r = f32(0.2126);
    const float g = f32(0.7152);
    const float b = f32(0.0722);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) o[x] = (in[x][0] * r + in[x][1] * g) + in[x][2] * b;
    }
    return out;
}

// _key, auto_settings.py:149. mean and exp stay float32, then float() promotes.
double keyOf(const cv::Mat &light) {
    const float lo = f32(1e-4);
    const float hi = f32(1.0);
    std::vector<float> logs;
    logs.reserve(static_cast<size_t>(pixelCount(light)));
    for (int y = 0; y < light.rows; ++y) {
        const float *row = light.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float v = row[x];
            if (v < lo) v = lo;
            if (v > hi) v = hi;
            logs.push_back(std::log(v));
        }
    }
    return static_cast<double>(std::exp(fpk::npy::meanF32(logs)));
}

double floatOfF32Percentile(const cv::Mat &plane, double q) {
    std::vector<double> values;
    values.reserve(static_cast<size_t>(pixelCount(plane)));
    for (int y = 0; y < plane.rows; ++y) {
        const float *row = plane.ptr<float>(y);
        for (int x = 0; x < plane.cols; ++x) values.push_back(static_cast<double>(row[x]));
    }
    const float narrowed = static_cast<float>(fpk::npy::percentile(std::move(values), q));
    return static_cast<double>(narrowed);
}

cv::Mat maxAxis2(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC1);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = std::max(in[x][0], std::max(in[x][1], in[x][2]));
    }
    return out;
}

// rendered.mean(axis=2) on float32: ((r + g) + b) / 3 in float32. NumPy 2 matched this.
cv::Mat meanAxis2(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC1);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = ((in[x][0] + in[x][1]) + in[x][2]) / 3.0f;
    }
    return out;
}

double meanWhere(const cv::Mat &plane, const cv::Mat &mask) {
    std::vector<float> values;
    for (int y = 0; y < plane.rows; ++y) {
        const float *row = plane.ptr<float>(y);
        const std::uint8_t *on = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < plane.cols; ++x)
            if (on[x]) values.push_back(row[x]);
    }
    return static_cast<double>(fpk::npy::meanF32(values));
}

struct Measured {
    double key = 0;
    double face = -1;
    double top = 0;
    double bright = 0;
    double clip = 0;
    double floor = 0;
    double low = 0;
};

// _measure, auto_settings.py:543. polish reads clip only. The other fields are
// computed in the same order so a throw still happens where the desktop throws.
// Kept inside this file: auto_tone.cpp already exports measure() for its own WorkCopy.
Measured measure(const cv::Mat &rgb, const WorkCopy &work) {
    requireRgb32(rgb);
    const cv::Mat light = luminance(toLinear(rgb));
    const cv::Mat peak = maxAxis2(rgb);
    const cv::Mat grey = meanAxis2(rgb);
    const cv::Mat &face = maskOn(work.skinMask) ? work.skinMask : work.faceMask;
    if (maskOn(face) && (face.type() != CV_8UC1 || face.rows != rgb.rows || face.cols != rgb.cols))
        throw std::runtime_error("face mask does not match the render");
    cv::Mat broad;
    cv::blur(peak, broad, cv::Size(9, 9));
    const int64_t n = pixelCount(peak);
    int64_t bright = 0;
    int64_t clip = 0;
    const float hi = f32(0.94);
    const float broadCut = f32(0.9);
    const float clipCut = f32(0.985);
    for (int y = 0; y < peak.rows; ++y) {
        const float *p = peak.ptr<float>(y);
        const float *b = broad.ptr<float>(y);
        for (int x = 0; x < peak.cols; ++x) {
            if (p[x] > hi && b[x] > broadCut) ++bright;
            if (p[x] > clipCut) ++clip;
        }
    }
    Measured out;
    out.key = keyOf(light);
    out.face = maskOn(face) && anyOn(face) ? meanWhere(light, face) : -1.0;
    out.top = floatOfF32Percentile(peak, 99.7);
    out.bright = boolMean(bright, n);
    out.clip = boolMean(clip, n);
    out.floor = floatOfF32Percentile(grey, 0.3);
    out.low = floatOfF32Percentile(grey, 5);
    return out;
}

// _lab on the skin pixels, auto_settings.py:153 and the index at 817 / 798.
// Boolean index is row-major. The (1, N, 3) image is what lab() receives.
void skinChannels(const cv::Mat &rgb, const cv::Mat &mask, std::vector<float> &l, std::vector<float> &a,
                  std::vector<float> &b) {
    requireRgb32(rgb);
    if (!maskOn(mask) || mask.rows != rgb.rows || mask.cols != rgb.cols || mask.type() != CV_8UC1)
        throw std::runtime_error("skin mask does not match the render");
    std::vector<cv::Vec3f> picked;
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *row = rgb.ptr<cv::Vec3f>(y);
        const std::uint8_t *on = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x)
            if (on[x]) picked.push_back(row[x]);
    }
    const int n = static_cast<int>(picked.size());
    cv::Mat src(1, n, CV_32FC3);
    if (n > 0) {
        cv::Vec3f *dst = src.ptr<cv::Vec3f>(0);
        for (int i = 0; i < n; ++i) dst[i] = picked[static_cast<size_t>(i)];
    }
    const cv::Mat labImage = lab(src);
    l.resize(static_cast<size_t>(n));
    a.resize(static_cast<size_t>(n));
    b.resize(static_cast<size_t>(n));
    const cv::Vec3f *row = n > 0 ? labImage.ptr<cv::Vec3f>(0) : nullptr;
    for (int i = 0; i < n; ++i) {
        l[static_cast<size_t>(i)] = row[i][0];
        a[static_cast<size_t>(i)] = row[i][1];
        b[static_cast<size_t>(i)] = row[i][2];
    }
}

struct LabMean {
    double l = 0;
    double a = 0;
    double b = 0;
    double chroma = 0;
    double hue = 0;
};

LabMean labMean(const cv::Mat &rgb, const cv::Mat &mask) {
    std::vector<float> l, a, b;
    skinChannels(rgb, mask, l, a, b);
    LabMean out;
    out.l = static_cast<double>(fpk::npy::meanF32(l));
    out.a = static_cast<double>(fpk::npy::meanF32(a));
    out.b = static_cast<double>(fpk::npy::meanF32(b));
    out.chroma = std::hypot(out.a, out.b);
    out.hue = pyMod(degrees(std::atan2(out.b, out.a)), 360.0);
    return out;
}

int clamp100(int value) {
    if (value < -100) return -100;
    if (value > 100) return 100;
    return value;
}

int pyIntRounded(double value) {
    const std::int64_t rounded = roundInt(value);
    if (rounded > static_cast<std::int64_t>(2147483647) || rounded < static_cast<std::int64_t>(-2147483647 - 1))
        throw std::runtime_error("OverflowError: Python int exceeds C int");
    return static_cast<int>(rounded);
}

double finishBand(const std::string &key) {
    if (key == "exposure") return 14.0;
    if (key == "contrast") return 12.0;
    if (key == "blacks") return 20.0;
    if (key == "whites") return 20.0;
    if (key == "vibrance") return 12.0;
    throw std::runtime_error("finish anchor key is not in _FINISH_BAND: " + key);
}

}  // namespace

PanelValues &polish(const WorkCopy &work, PanelValues &values, const SceneReading &reading) {
    const cv::Mat rendered = render(work, values, nullptr);
    const Measured measured = measure(rendered, work);
    const cv::Mat peak = maxAxis2(rendered);
    const cv::Mat light = meanAxis2(rendered);
    cv::Mat broad;
    cv::blur(peak, broad, cv::Size(9, 9));
    const int64_t n = pixelCount(peak);
    int64_t whiteCount = 0;
    int64_t darkCount = 0;
    const float whiteLo = f32(0.82);
    const float whiteHi = f32(0.985);
    const float whiteBroad = f32(0.8);
    const float darkCut = f32(0.12);
    for (int y = 0; y < peak.rows; ++y) {
        const float *p = peak.ptr<float>(y);
        const float *b = broad.ptr<float>(y);
        const float *g = light.ptr<float>(y);
        for (int x = 0; x < peak.cols; ++x) {
            if (p[x] > whiteLo && p[x] < whiteHi && b[x] > whiteBroad) ++whiteCount;
            if (g[x] < darkCut) ++darkCount;
        }
    }
    const double whites = boolMean(whiteCount, n);
    const double dark = boolMean(darkCount, n);
    const bool gentle = reading.light == "stage" || reading.light == "night" || reading.scene == "night" ||
                        reading.scene == "lowKey" || reading.scene == "sunset";
    const double strength = gentle ? 0.5 : 1.0;

    if (whites > 0.03 && !gentle) {
        const long long hold = -roundInt(std::min(22.0, 8.0 + whites * 70.0));
        setNum(values, "highlights", pyMin(getNum(values, "highlights", asInt(0)), asInt(hold)));
    }
    if (dark > 0.04) {
        const long long lift = roundInt(std::min(18.0, 6.0 + dark * 60.0) * strength);
        setNum(values, "shadows", pyMax(getNum(values, "shadows", asInt(0)), asInt(lift)));
    }
    const double moved = std::fabs(getNum(values, "highlights", asInt(0)).n) + std::fabs(getNum(values, "shadows", asInt(0)).n);
    const PanelNumber contrast = pyAdd(getNum(values, "contrast", asInt(0)), asInt(roundInt((6.0 + moved * 0.15) * strength)));
    const PanelNumber contrastClamped = pyMax(asInt(-100), pyMin(asInt(100), contrast));
    setNum(values, "contrast", asInt(pyTrunc(contrastClamped.n)));
    if (reading.light != "stage") {
        const long long cap = reading.faces ? 16 : 26;
        const PanelNumber vibrance =
            pyAdd(getNum(values, "vibrance", asInt(0)), asInt(roundInt(static_cast<double>(6) * strength)));
        const PanelNumber capped = pyMin(asInt(cap), vibrance);
        setNum(values, "vibrance", asInt(pyTrunc(capped.n)));
    }
    const int presence = reading.scene == "portrait" ? 3 : 6;
    const PanelNumber clarity =
        pyAdd(getNum(values, "clarity", asInt(0)), asInt(roundInt(static_cast<double>(presence) * strength)));
    setNum(values, "clarity", asInt(pyTrunc(clarity.n)));
    if (measured.clip > work.clipped + 0.01)
        setNum(values, "whites", pyMin(getNum(values, "whites", asInt(0)), asInt(-8)));
    return values;
}

void applyFinishAnchor(PanelValues &values, const std::optional<std::vector<std::pair<std::string, double>>> &anchor,
                       const std::string &intent) {
    if (!anchor || anchor->empty() || intent == "low") return;
    for (const auto &item : *anchor) {
        const double own = getNum(values, item.first, asInt(0)).n;
        if (std::fabs(own - item.second) <= finishBand(item.first)) {
            const double mixed = 0.4 * own + 0.6 * item.second;
            if (item.first == "exposure") setNum(values, item.first, asFloat(round(mixed, 1)));
            else setNum(values, item.first, asInt(roundInt(mixed)));
        }
    }
}

Hsl skin(const WorkCopy &work, const PanelValues &values, const Hsl &hsl, const SceneReading &reading,
         const std::optional<std::pair<double, double>> &target) {
    if (!maskOn(work.skinMask)) return hsl;

    const auto skinLab = [&](const Hsl &rows) { return labMean(render(work, values, &rows), work.skinMask); };

    const LabMean base = skinLab(hsl);
    if (base.chroma < 4.0) return hsl;
    const bool stage = reading.light == "stage";
    const double gap = hueGap(base.hue);
    const bool coloured = stage || std::fabs(gap) > 30.0;
    const double plain = pyMod(base.hue + 180.0, 360.0) - 180.0;
    const double edge = std::min(std::max(plain, kSkinWedgeLow), kSkinWedgeHigh);
    double wantHue = coloured ? 0.0 : std::max(-10.0, std::min(10.0, edge - plain));
    double wantChroma = 0.0;
    if (target && !coloured) {
        const double sceneGap = pyMod(base.hue - target->first + 180.0, 360.0) - 180.0;
        if (std::fabs(sceneGap) <= 25.0) {
            wantHue = std::max(-10.0, std::min(10.0, -sceneGap));
            wantChroma = std::max(-8.0, std::min(8.0, target->second - base.chroma));
        }
    } else if (!coloured) {
        if (base.chroma > kSkinChromaHigh) wantChroma = (kSkinChromaHigh - base.chroma) * 0.5;
        else if (base.chroma < kSkinChromaLow) wantChroma = kSkinChromaLow - base.chroma;
    }
    if (!coloured && wantChroma == 0.0 && base.chroma < 22.0) wantChroma = std::min(4.0, 22.0 - base.chroma);
    if (std::fabs(wantHue) < 2.5) wantHue = 0.0;
    if (std::fabs(wantChroma) < 1.5) wantChroma = 0.0;

    double hueAmount = 0.0;
    if (wantHue != 0.0) {
        const double probe = wantHue > 0.0 ? 30.0 : -30.0;
        Hsl rows = hsl;
        setHsl(rows, "orange", HslRow{static_cast<int>(probe), 0, 0});
        setHsl(rows, "red", HslRow{static_cast<int>(probe * 0.5), 0, 0});
        const LabMean moved = skinLab(rows);
        const double per = (pyMod(moved.hue - base.hue + 180.0, 360.0) - 180.0) / probe;
        if (std::fabs(per) > 0.02) hueAmount = std::max(-20.0, std::min(20.0, wantHue / per));
    }
    double satAmount = 0.0;
    if (wantChroma != 0.0) {
        const double probe = wantChroma < 0.0 ? -30.0 : 30.0;
        Hsl rows = hsl;
        setHsl(rows, "orange", HslRow{0, static_cast<int>(probe), 0});
        setHsl(rows, "red", HslRow{0, static_cast<int>(probe * 0.6), 0});
        const LabMean moved = skinLab(rows);
        const double per = (moved.chroma - base.chroma) / probe;
        if (std::fabs(per) > 0.01) satAmount = std::max(-25.0, std::min(20.0, wantChroma / per));
    }
    double lumAmount = base.l > 50.0 ? 8.0 : 5.0;
    if (coloured) lumAmount = 0.0;
    const HslRow orange{pyIntRounded(hueAmount), pyIntRounded(satAmount), pyIntRounded(lumAmount)};
    const HslRow red{pyIntRounded(hueAmount * 0.5), pyIntRounded(satAmount * 0.6), 0};
    Hsl out = hsl;
    const std::pair<const char *, HslRow> bands[2] = {{"orange", orange}, {"red", red}};
    for (const auto &band : bands) {
        if (!band.second.hue && !band.second.saturation && !band.second.luminance) continue;
        const HslRow current = getHsl(out, band.first);
        setHsl(out, band.first,
               HslRow{clamp100(current.hue + band.second.hue), clamp100(current.saturation + band.second.saturation),
                      clamp100(current.luminance + band.second.luminance)});
    }
    return out;
}

std::optional<std::array<double, 3>> skinStats(const WorkCopy &work, const PanelValues &values, const Hsl &hsl,
                                               const cv::Mat *rgb) {
    if (!maskOn(work.skinMask)) return std::nullopt;
    const cv::Mat shown = rgb != nullptr ? *rgb : render(work, values, &hsl);
    const LabMean lab = labMean(shown, work.skinMask);
    return std::array<double, 3>{round(lab.l, 1), round(lab.chroma, 1), round(lab.hue, 1)};
}

}  // namespace fpk::edit
