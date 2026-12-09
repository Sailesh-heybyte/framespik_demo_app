#include "grade_measured.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "local_ops.h"
#include "lr_response.h"
#include "npy.h"
#include "working_space.h"

namespace fpk::edit {

namespace {

thread_local bool (*gStop)() = nullptr;

// Python bool(float). 0 is false. NaN is true, and so is every other value.
bool pyTruth(double value) { return value != 0.0; }

// Python `%` for a positive divisor: the sign follows the divisor, unlike std::fmod.
float pyMod(float a, float b) {
    float m = std::fmod(a, b);
    if (m < 0.f) m += b;
    return m;
}

double pyMod(double a, double b) {
    double m = std::fmod(a, b);
    if (m < 0.0) m += b;
    return m;
}

// np.minimum / np.maximum: a NaN in either argument is the result.
float nmin(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::nanf("");
    return std::min(a, b);
}

float nmax(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::nanf("");
    return std::max(a, b);
}

// np.clip to 0..1 on one float32. NaN stays NaN.
float clip01(float v) {
    if (std::isnan(v)) return v;
    return std::min(1.f, std::max(0.f, v));
}

float f32(double value) { return static_cast<float>(value); }

// grade.py `_luma`. Python floats cast to float32, then r*m0; s=s+g*m1; s=s+b*m2.
float luma3(float r, float g, float b) {
    float s = r * f32(0.2126);
    s = s + g * f32(0.7152);
    s = s + b * f32(0.0722);
    return s;
}

cv::Mat lumaOf(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = luma3(in[x][0], in[x][1], in[x][2]);
    }
    return out;
}

// grade.py `_guard`. A stage that throws (other than RenderStopped) or returns the wrong
// shape leaves the picture as it was. The shape check is H, W, channels, not the dtype.
template <class Fn>
cv::Mat guard(const cv::Mat &rgb, Fn &&stage) {
    if (gStop && gStop()) throw RenderStopped();
    try {
        cv::Mat out = stage();
        if (out.dims != 2 || out.rows != rgb.rows || out.cols != rgb.cols || out.channels() != rgb.channels()) return rgb;
        return out;
    } catch (const RenderStopped &) {
        throw;
    } catch (...) {
        return rgb;
    }
}

// grade.py `_in_srgb`. The stage sees sRGB; the picture is put back in `space`.
template <class Fn>
cv::Mat inSrgb(const cv::Mat &work, const std::string &space, Fn &&stage) {
    return fromSrgb(stage(toSrgb(work, space)), space);
}

// grade.py `_to_linear`. No clip. The Python float literals are cast to float32 (NumPy 2).
float toLinear1(float encoded) {
    const float thresh = f32(0.04045);
    if (encoded <= thresh) return encoded / f32(12.92);
    return std::pow((encoded + f32(0.055)) / f32(1.055), f32(2.4));
}

cv::Mat gradeToLinear(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toLinear1(in[x][c]);
    }
    return out;
}

// grade.py `_to_srgb`. Clip, then the sRGB OETF. Exponent is float32(1/2.4), not a float32 divide.
float toSrgb1(float linear) {
    const float x = clip01(linear);
    const float exp = f32(1.0 / 2.4);
    if (x <= f32(0.0031308)) return x * f32(12.92);
    return f32(1.055) * std::pow(x, exp) - f32(0.055);
}

cv::Mat gradeToSrgb(const cv::Mat &linear) {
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

// grade.py `_through_table`: adobe srgb_encode, apply_baked, srgb_decode.
cv::Mat throughTable(const cv::Mat &linear, const BakedLut &lut) {
    return srgbDecode(applyBaked(srgbEncode(linear), lut));
}

// grade.py `_through_response`.
cv::Mat throughResponse(const cv::Mat &rgb, const BakedLut *lut) {
    if (!lut) return rgb;
    return applyBaked(rgb, *lut);
}

// grade.py `_curves_in`.
cv::Mat curvesIn(const cv::Mat &work, const std::map<std::string, std::vector<float>> &tables, const std::string &space) {
    if (tables.empty()) return work;
    if (space == PROPHOTO) return encodeSpace(applyCurvesProphoto(decodeSpace(work, space), tables), space);
    return applyCurves(work, tables);
}

// grade.py `_tone_table`. group_table, or compose when that is None.
std::optional<BakedLut> toneTable(const std::map<std::string, double> &amount, const std::vector<int> *para, double *key,
                                  double *highlights) {
    const std::vector<Stage> stages = toneStages(amount, para, key, highlights);
    std::optional<BakedLut> table = groupTable("tone", stages);
    if (table) return table;
    return compose(stages);
}

// grade.py `_fade`. `floor` stays float64 until each use casts it to float32.
cv::Mat fadeOf(const cv::Mat &rgb, double amount) {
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

// grade.py `_split_tone`.
cv::Mat splitTone(const cv::Mat &rgb, double highlights, double shadows) {
    if (!pyTruth(highlights) && !pyTruth(shadows)) return rgb;
    const cv::Mat light = lumaOf(rgb);
    const float warm[3] = {f32(1.0), f32(0.1), f32(-1.0)};
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            cv::Vec3f p = in[x];
            if (pyTruth(highlights)) {
                const float weight = clip01((L[x] - f32(0.5)) / f32(0.5));
                const float gain = (weight * f32(highlights)) * f32(0.10);
                for (int c = 0; c < 3; ++c) p[c] = p[c] + warm[c] * gain;
            }
            if (pyTruth(shadows)) {
                const float weight = clip01((f32(0.5) - L[x]) / f32(0.5));
                const float gain = (weight * f32(shadows)) * f32(0.10);
                for (int c = 0; c < 3; ++c) p[c] = p[c] + warm[c] * gain;
            }
            for (int c = 0; c < 3; ++c) o[x][c] = clip01(p[c]);
        }
    }
    return out;
}

// grade.py `_to_hsv`, one pixel. Hue is degrees.
void toHsv(float red, float green, float blue, float &hue, float &sat, float &val) {
    const float maxc = nmax(nmax(red, green), blue);
    const float minc = nmin(nmin(red, green), blue);
    const float delta = maxc - minc;
    const float tiny = f32(1e-6);
    const float safe = nmax(delta, tiny);
    // Ties stay with the earlier channel: green only when it is not red, blue only when it is neither.
    float h = 0.f;
    if (maxc == red) h = pyMod((green - blue) / safe, f32(6.0));
    else if (maxc == green) h = (blue - red) / safe + f32(2.0);
    else if (maxc == blue) h = (red - green) / safe + f32(4.0);
    if (delta <= tiny) h = 0.f;
    else h = pyMod(h * f32(60.0), f32(360.0));
    hue = h;
    sat = maxc <= tiny ? 0.f : delta / nmax(maxc, tiny);
    val = maxc;
}

// grade.py `_band_weight`.
float bandWeight(float hue, double center) {
    float distance = std::fabs(hue - f32(center));
    distance = nmin(distance, f32(360.0) - distance);
    return clip01((f32(1.0) - nmax(distance - f32(12.0), 0.f) / f32(38.0)));
}

const char *kGrayBands[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const double kHslCenter[] = {0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 275.0, 315.0};

// grade.py `_merged_mixer`. An empty or missing own list is eight zeros (an empty list is falsy).
// A shorter list raises, the same as the Python index, and that raise is outside `_guard`.
std::vector<double> mergedMixer(const std::optional<std::vector<int>> &own, const std::map<std::string, double> &profile) {
    std::vector<double> mixer;
    if (!own || own->empty()) mixer.assign(8, 0.0);
    else {
        mixer.resize(own->size());
        for (size_t i = 0; i < own->size(); ++i) mixer[i] = static_cast<double>((*own)[i]);
    }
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

// grade.py `_monochrome`.
cv::Mat monochrome(const cv::Mat &rgb, const std::vector<double> &mixer, double scale) {
    const cv::Mat linear = gradeToLinear(rgb);
    bool any = false;
    for (double value : mixer)
        if (pyTruth(value)) any = true;
    const bool mix = pyTruth(scale) && any;
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const cv::Vec3f *lin = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float grey = luma3(lin[x][0], lin[x][1], lin[x][2]);
            if (mix) {
                float hue, sat, val;
                toHsv(in[x][0], in[x][1], in[x][2], hue, sat, val);
                float stops = 0.f;
                const int n = std::min(8, static_cast<int>(mixer.size()));
                for (int i = 0; i < n; ++i) {
                    if (!pyTruth(mixer[static_cast<size_t>(i)])) continue;
                    const float weight = bandWeight(hue, kHslCenter[i]);
                    stops = stops + weight * f32(mixer[static_cast<size_t>(i)] / 100.0);
                }
                const float exponent = (stops * sat) * f32(1.2) * f32(scale);
                grey = grey * std::pow(f32(2.0), exponent);
            }
            const float encoded = toSrgb1(clip01(grey));
            o[x] = cv::Vec3f(encoded, encoded, encoded);
        }
    }
    return out;
}

// grade.py `_pure`. The hue maths is float64; the returned colour is float32.
void pureHue(double hue, float paint[3]) {
    const double position = pyMod(hue, 360.0) / 60.0;
    if (!std::isfinite(position)) throw std::runtime_error("pure hue");
    const double cross = 1.0 - std::fabs(pyMod(position, 2.0) - 1.0);
    int sector = static_cast<int>(position) % 6;
    if (sector < 0) sector += 6;
    const float c = f32(cross);
    const float table[6][3] = {{1.f, c, 0.f}, {c, 1.f, 0.f}, {0.f, 1.f, c}, {0.f, c, 1.f}, {c, 0.f, 1.f}, {1.f, 0.f, c}};
    paint[0] = table[sector][0];
    paint[1] = table[sector][1];
    paint[2] = table[sector][2];
}

float smoothMask(float t) {
    const float t2 = t * t;
    return t2 * (f32(3.0) - f32(2.0) * t);
}

// grade.py `_wheels`.
cv::Mat wheelsOf(const cv::Mat &rgb, const MeasuredWheels &wheels, double scale) {
    if (!wheels.present || !pyTruth(scale) || wheels.regions.empty()) return rgb;
    const cv::Mat light = lumaOf(rgb);
    const double blend = std::max(0.0, std::min(100.0, wheels.blend)) / 100.0;
    const double balance = std::max(-100.0, std::min(100.0, wheels.balance)) / 100.0;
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
            for (const auto &region : wheels.regions) {
                int which = -1;
                if (region.first == "shadows") which = 0;
                else if (region.first == "highlights") which = 1;
                else if (region.first == "midtones") which = 2;
                else if (region.first == "global") which = 3;
                if (which < 0) continue;
                const float mask = masks[which];
                const double hue = region.second[0];
                const double sat = region.second[1];
                const double lum = region.second[2];
                if (pyTruth(sat)) {
                    float paint[3];
                    pureHue(hue, paint);
                    const float paintLuma = luma3(paint[0], paint[1], paint[2]);
                    float factor = mask * body;
                    factor = factor * f32(sat / 100.0);
                    factor = factor * f32(0.45);
                    factor = factor * f32(scale);
                    for (int c = 0; c < 3; ++c) p[x][c] = p[x][c] + (paint[c] - paintLuma) * factor;
                }
                if (pyTruth(lum)) {
                    float factor = mask * f32(lum / 100.0);
                    factor = factor * f32(0.4);
                    factor = factor * f32(scale);
                    for (int c = 0; c < 3; ++c) p[x][c] = p[x][c] + factor;
                }
            }
            for (int c = 0; c < 3; ++c) p[x][c] = clip01(p[x][c]);
        }
    }
    return out;
}

// grade.py `_vignette_shape`. A present fx that is shorter than four numbers raises inside the stage.
struct VignetteShape {
    double midpoint;
    double roundness;
    double feather;
    double highlights;
};

VignetteShape vignetteShape(const MeasuredSpec &spec) {
    int mid = 50, roundness = 0, feather = 50, highlights = 0;
    if (spec.fx && !spec.fx->empty()) {
        if (spec.fx->size() < 4) throw std::runtime_error("fx");
        mid = (*spec.fx)[0];
        roundness = (*spec.fx)[1];
        feather = (*spec.fx)[2];
        highlights = (*spec.fx)[3];
    }
    return {mid / 100.0, roundness / 100.0, feather / 100.0, highlights / 100.0};
}

// grade.py `_crop_box` + `_vignette_frame`. nullopt is None (no crop, or a box the vignette ignores).
std::optional<cv::Rect> vignetteFrame(const MeasuredSpec &spec, const cv::Mat &picture) {
    if (!spec.crop || spec.crop->empty()) return std::nullopt;
    if (spec.crop->size() < 5) throw std::runtime_error("crop");
    const std::vector<int> &crop = *spec.crop;
    const int width = picture.cols;
    const int height = picture.rows;
    const int left = static_cast<int>(fpk::npy::pyRoundInt(crop[0] / 1000.0 * width));
    const int top = static_cast<int>(fpk::npy::pyRoundInt(crop[1] / 1000.0 * height));
    const int right = static_cast<int>(fpk::npy::pyRoundInt(crop[2] / 1000.0 * width));
    const int bottom = static_cast<int>(fpk::npy::pyRoundInt(crop[3] / 1000.0 * height));
    if (right - left < 2 || bottom - top < 2 || (left == 0 && top == 0 && right == width && bottom == height))
        return std::nullopt;
    return cv::Rect(left, top, right - left, bottom - top);
}

const std::vector<int> *paraOrNull(const std::optional<std::vector<int>> &para) {
    if (!para) return nullptr;
    return &(*para);
}

double amountAt(const std::map<std::string, double> &amount, const char *name) {
    const auto found = amount.find(name);
    if (found == amount.end()) throw std::out_of_range(std::string("amount ") + name);
    return found->second;
}

}  // namespace

void setGuardStop(bool (*check)()) { gStop = check; }

cv::Mat measuredDevelop(const cv::Mat &rgb, const std::map<std::string, double> &amount, const MeasuredGroups &measured,
                        const MeasuredLayer &layer, const MeasuredExtra &extra, const MeasuredSpec &spec,
                        const std::map<std::string, CurvePoints> &curves, bool mono, double scale) {
    if (rgb.type() != CV_32FC3) throw std::runtime_error("measuredDevelop rgb is not float32 RGB");

    // Copy: responseSpace() hands back a reference into the loader's lock.
    const std::string space = responseSpace();
    cv::Mat work = fromSrgb(rgb, space);

    const double dehazeAmount = amountAt(amount, "dehaze");
    work = guard(work, [&] { return dehaze(work, f32(dehazeAmount), space); });

    const double highlightAmount = amountAt(amount, "highlights");
    const double shadowAmount = amountAt(amount, "shadows");
    work = guard(work, [&] { return regions(work, f32(highlightAmount), f32(shadowAmount), space); });

    const double vignetteAmount = amountAt(amount, "vignette");
    if (pyTruth(vignetteAmount)) {
        // The shape and the crop box are read inside the stage, on the sRGB picture.
        work = guard(work, [&] {
            return inSrgb(work, space, [&](const cv::Mat &picture) {
                const VignetteShape shape = vignetteShape(spec);
                const std::optional<cv::Rect> frame = vignetteFrame(spec, picture);
                const cv::Rect box = frame ? *frame : cv::Rect();
                const cv::Rect *framePtr = frame ? &box : nullptr;
                return vignette(picture, f32(vignetteAmount), f32(shape.midpoint), f32(shape.roundness), f32(shape.feather),
                                f32(shape.highlights), framePtr);
            });
        });
    }

    std::optional<BakedLut> tone = measured.tone;
    const double whites = amountAt(amount, "whites");
    if (whites > 0.0 && (pyTruth(dehazeAmount) || pyTruth(highlightAmount) || pyTruth(shadowAmount) || pyTruth(vignetteAmount))) {
        // Whites follows the highlights of the picture the tone group is given. Contrast's key stays
        // the one measured on the photo as it came in.
        const double exposure = amountAt(amount, "exposure");
        double highlightsNow = pictureHighlights(toSrgb(work, space), exposure * 5.0);
        double keyCopy = 0.0;
        double *keyPtr = nullptr;
        if (measured.key) {
            keyCopy = *measured.key;
            keyPtr = &keyCopy;
        }
        tone = toneTable(amount, paraOrNull(spec.para), keyPtr, &highlightsNow);
    }

    const BakedLut *light = measured.light ? &*measured.light : nullptr;
    work = guard(work, [&] { return throughResponse(work, light); });

    if (layer.lookLut) {
        const BakedLut &look = *layer.lookLut;
        work = guard(work, [&] {
            return inSrgb(work, space, [&](const cv::Mat &picture) {
                return gradeToSrgb(throughTable(gradeToLinear(picture), look));
            });
        });
    }

    const BakedLut *tonePtr = tone ? &*tone : nullptr;
    work = guard(work, [&] { return throughResponse(work, tonePtr); });

    if (layer.rgbLut) {
        const BakedLut &rgbLut = *layer.rgbLut;
        work = guard(work, [&] {
            return inSrgb(work, space, [&](const cv::Mat &picture) { return applyBaked(picture, rgbLut); });
        });
    }

    const double fadeAmount = amountAt(amount, "fade");
    if (pyTruth(fadeAmount)) {
        work = guard(work, [&] {
            return inSrgb(work, space, [&](const cv::Mat &picture) { return fadeOf(picture, fadeAmount); });
        });
    }

    const double textureAmount = amountAt(amount, "texture");
    work = guard(work, [&] { return texture(work, f32(textureAmount), space); });

    const double clarityAmount = amountAt(amount, "clarity");
    work = guard(work, [&] { return clarity(work, f32(clarityAmount), space); });

    const double highlightTone = amountAt(amount, "highlightTone");
    const double shadowTone = amountAt(amount, "shadowTone");
    if (pyTruth(highlightTone) || pyTruth(shadowTone)) {
        work = guard(work, [&] {
            return inSrgb(work, space, [&](const cv::Mat &picture) { return splitTone(picture, highlightTone, shadowTone); });
        });
    }

    work = guard(work, [&] { return curvesIn(work, extra.tables, space); });

    if (measured.finish) {
        const BakedLut &finish = *measured.finish;
        work = guard(work, [&] { return throughResponse(work, &finish); });
    } else {
        // Point curves, then the colour group. A measured finish table already contains both.
        const std::vector<int> *para = measured.parametric ? nullptr : paraOrNull(spec.para);
        const std::map<std::string, std::vector<float>> pointTables = curveTables(curves, para);
        work = guard(work, [&] { return curvesIn(work, pointTables, space); });
        const BakedLut *colour = measured.colour ? &*measured.colour : nullptr;
        work = guard(work, [&] { return throughResponse(work, colour); });
    }

    cv::Mat out = toSrgb(work, space);
    if (mono) {
        // Built before `_guard`, so a short mixer list escapes the way the Python index does.
        const std::vector<double> mixer = mergedMixer(spec.mono, extra.mixer);
        out = guard(out, [&] { return monochrome(out, mixer, scale); });
    }
    return guard(out, [&] { return wheelsOf(out, extra.wheels, scale); });
}

}  // namespace fpk::edit
