#include "local_ops.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <random>

#include <opencv2/imgproc.hpp>

#include "edit_blob.h"
#include "json_util.h"
#include "npy.h"
#include "working_space.h"

namespace fpk::edit {

namespace {

TuneValue num(double v) { return TuneValue{v, {}, false}; }
TuneValue lst(std::initializer_list<double> v) { return TuneValue{0, v, true}; }

Tuning defaults() {
    Tuning t;
    t["dehaze_up"] = {{"omega", num(0.6)}, {"window", num(0.01)}, {"smooth", num(0.03)}, {"t_min", num(0.25)},
                      {"saturation", num(0.15)}, {"gamma", num(1)}, {"air_top", num(0.001)}, {"air_tint", num(1)},
                      {"air_gain", num(1)}};
    t["dehaze_down"] = {{"haze", num(0.5)}, {"saturation", num(0.3)}, {"gamma", num(1)}, {"air_top", num(0.001)},
                        {"air_tint", num(1)}, {"air_gain", num(1)}};
    auto contrast = [](double radius, double eps, double gain, double width, double sat) {
        return Tune{{"radius", num(radius)}, {"eps", num(eps)}, {"gain", num(gain)}, {"width", num(width)},
                    {"saturation", num(sat)}, {"centre", num(0.5)}, {"fine", num(0)}, {"fine_radius", num(0.004)}};
    };
    t["clarity_up"] = contrast(0.02, 0.01, 0.6, 0.35, 0.05);
    t["clarity_down"] = t["clarity_up"];
    t["texture_up"] = contrast(0.002, 0.002, 0.8, 0.45, 0);
    t["texture_down"] = t["texture_up"];
    t["highlights_up"] = {{"radius", num(0.08)}, {"eps", num(0.0468)}, {"saturation", num(0.479)},
                          {"fine_radius", num(0.001)}, {"fine_keep", num(0)}, {"key_ref", num(0.4)},
                          {"key_power", num(0)}, {"hold", num(0)}, {"band_detail", lst({})},
                          {"shift", lst({0, 0, 0, 0, 0.0013, 0.0233, 0.0529, 0.0711, 0.0678, 0.0417, 0})},
                          {"detail", lst({0, 0, 0, 0, 0.0032, 0.0466, 0.0882, 0.1016, 0.0848, 0.0463, 0})}};
    t["highlights_down"] = {{"radius", num(0.0222)}, {"eps", num(0.0169)}, {"saturation", num(0.3864)},
                            {"fine_radius", num(0.001)}, {"fine_keep", num(0)}, {"key_ref", num(0.4)},
                            {"key_power", num(0)}, {"hold", num(0)}, {"band_detail", lst({})},
                            {"shift", lst({0, -0.0001, -0.0014, -0.0055, -0.0132, -0.0248, -0.0399, -0.0576, -0.0763, -0.094, 0})},
                            {"detail", lst({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0})}};
    t["shadows_up"] = {{"radius", num(0.0268)}, {"eps", num(0.0146)}, {"saturation", num(0.023)},
                       {"fine_radius", num(0.001)}, {"fine_keep", num(0)}, {"key_ref", num(0.4)},
                       {"key_power", num(0)}, {"hold", num(0)}, {"band_detail", lst({})},
                       {"shift", lst({0, 0.1524, 0.1238, 0.0934, 0.0647, 0.0402, 0.0215, 0.009, 0.0023, 0.0001, 0})},
                       {"detail", lst({0, 1.5238, 0.619, 0.3114, 0.1618, 0.0805, 0.0358, 0.0128, 0.0029, 0.0002, 0})}};
    t["shadows_down"] = {{"radius", num(0.041)}, {"eps", num(0.0214)}, {"saturation", num(0.0278)},
                         {"fine_radius", num(0.001)}, {"fine_keep", num(0)}, {"key_ref", num(0.4)},
                         {"key_power", num(0)}, {"hold", num(0)}, {"band_detail", lst({})},
                         {"shift", lst({0, -0.0446, -0.0742, -0.081, -0.0654, -0.0353, -0.0068, 0, 0, 0, 0})},
                         {"detail", lst({0, -0.2082, -0.1732, -0.1262, -0.0764, -0.033, -0.0053, 0, 0, 0, 0})}};
    t["sharpen"] = {{"gain", num(1)}, {"radius_scale", num(1)}, {"limit", num(0.02)}, {"limit_detail", num(0.2)},
                    {"mask_low", num(0.002)}, {"mask_high", num(0.08)}, {"radius_power", num(1)},
                    {"fine_scale", num(0.5)}, {"detail_fine", num(0)}};
    t["denoise"] = {{"luma_radius", num(1.5)}, {"luma_eps", num(0.002)}, {"luma_mix", num(1)},
                    {"color_sigma", num(3)}, {"color_mix", num(1)}};
    t["grain"] = {{"ratio", num(0.25)},
                  {"amount_points", lst({0, 20, 40, 60, 80, 100})},
                  {"amount_std", lst({0, 1.6, 3, 4.4, 5.8, 7.2})},
                  {"size_points", lst({0, 25, 50, 75, 100})},
                  {"size_scale", lst({0.78, 1, 1.46, 1.87, 2.23})},
                  {"rough_points", lst({0, 25, 50, 75, 100})},
                  {"rough_scale", lst({0.62, 0.67, 1, 1.42, 1.87})},
                  {"size_lag", lst({0.13, 0.19, 0.22, 0.29, 0.36})},
                  {"rough_lag", lst({-0.25, -0.01, 0.19, 0.24, 0.25})},
                  {"tone_points", lst({0.05, 0.25, 0.5, 0.75, 0.95})},
                  {"tone_scale", lst({0.9, 1.1, 0.96, 0.92, 0.66})},
                  {"full_amount_std", lst({0, 8.15, 16.2})},
                  {"full_amount_points", lst({0, 50, 100})},
                  {"full_size_points", lst({25, 37, 75})},
                  {"full_size_scale", lst({1, 0.92, 1.37})},
                  {"soften_points", lst({25, 37, 75})},
                  {"soften_sigma", lst({0, 0.4, 1.6})},
                  {"full_size_sigma", lst({0.9, 1.1, 1.6})},
                  {"full_size_ring", lst({0.6, 0.5, 0.3})},
                  {"full_rough_points", lst({0, 50, 100})},
                  {"full_rough_scale", lst({1.46, 1, 1.36})},
                  {"full_rough_sigma", lst({0.7, 0.9, 1.1})},
                  {"full_rough_ring", lst({0.9, 0.6, 0.4})}};
    t["grading"] = {{"balance_up", num(0)}, {"balance_down", num(0)}, {"blend_shadow_up", num(0)},
                    {"blend_highlight_up", num(0)}, {"blend_shadow_down", num(0)}, {"blend_highlight_down", num(0)},
                    {"gain_shadow_up", num(0)}, {"gain_highlight_up", num(0)}, {"gain_shadow_down", num(0)},
                    {"gain_highlight_down", num(0)}};
    t["contrast"] = {{"pivot_key", num(-2.5)}, {"pivot_shift", num(0)}, {"pivot_per_stop", num(0)}};
    t["regions"] = {{"cross_highlights", num(0)}, {"cross_shadows", num(0)}};
    t["whites"] = {{"reach_from", num(1)}, {"reach_per", num(0)}, {"reach_min", num(0.4)}};
    t["vignette"] = {{"inner", num(0.4)}, {"inner_m", num(0.5)}, {"inner_f", num(-0.4)}, {"inner_f2", num(0)},
                     {"outer", num(0.9)}, {"outer_m", num(0.5)}, {"outer_f", num(0.4)}, {"outer_f2", num(0)},
                     {"falloff", num(1)}, {"falloff_f", num(0)}, {"falloff_m", num(0)}, {"falloff_f2", num(0)},
                     {"ease", num(1)}, {"ease_f", num(0)}, {"square", num(8)}, {"square_exp", num(3)}, {"reach", num(0)},
                     {"amount_points", lst({0, 20, 40, 60, 80, 100})},
                     {"amount_strength", lst({0, 0.277, 0.518, 0.701, 0.831, 0.92})},
                     {"dark_gamma", num(0.4545)}, {"divide", num(0)}, {"span", num(1)},
                     {"guard_points", lst({0.15, 0.4, 0.65, 0.95})},
                     {"guard_low", lst({0, 0.12, 0.32, 0.51})},
                     {"guard_high", lst({0, 0.32, 0.73, 0.92})},
                     {"light", num(0.8)}, {"gamma", num(1)}, {"saturation", num(0)}};
    return t;
}

Tuning gTuning;
bool gReady = false;

cv::Mat boxBlur(const cv::Mat &x, int size) {
    cv::Mat out;
    cv::blur(x, out, cv::Size(size, size));
    return out;
}

cv::Mat gaussian(const cv::Mat &x, float sigma) {
    cv::Mat out;
    cv::GaussianBlur(x, out, cv::Size(0, 0), sigma);
    return out;
}

cv::Mat erodeMin(const cv::Mat &x, int window) {
    const int size = 2 * window + 1;
    cv::Mat out;
    cv::erode(x, out, cv::Mat::ones(size, size, CV_8U));
    return out;
}

float interp1(float x, const std::vector<double> &knots, const std::vector<double> &values) {
    if (knots.empty()) return 0.f;
    if (x <= knots.front()) return static_cast<float>(values.front());
    if (x >= knots.back()) return static_cast<float>(values.back());
    size_t j = 0;
    while (j + 1 < knots.size() && knots[j + 1] <= x) ++j;
    const double span = knots[j + 1] - knots[j];
    const double t = span == 0 ? 0 : (x - knots[j]) / span;
    return static_cast<float>(values[j] + (values[j + 1] - values[j]) * t);
}

cv::Mat interpMap(const cv::Mat &x, const std::vector<double> &knots, const std::vector<double> &values) {
    cv::Mat out(x.size(), CV_32F);
    for (int y = 0; y < x.rows; ++y) {
        const float *in = x.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int c = 0; c < x.cols; ++c) o[c] = interp1(in[c], knots, values);
    }
    return out;
}

int pixels(double fraction, const cv::Mat &rgb) {
    return std::max(1, static_cast<int>(std::lround(fraction * std::max(rgb.rows, rgb.cols))));
}

cv::Mat withSaturation(const cv::Mat &rgb, const cv::Mat &factor, const std::string &space) {
    const cv::Mat light = lumaSpace(rgb, space);
    cv::Mat out(rgb.size(), CV_32FC3);
    const bool map = factor.rows == rgb.rows;
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *f = map ? factor.ptr<float>(y) : nullptr;
        const float scalar = map ? 0.f : factor.at<float>(0);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float k = map ? f[x] : scalar;
            for (int c = 0; c < 3; ++c) o[x][c] = L[x] + (in[x][c] - L[x]) * k;
        }
    }
    return out;
}

cv::Mat withSaturation(const cv::Mat &rgb, float factor, const std::string &space) {
    if (factor == 1.f) return rgb;
    cv::Mat f(1, 1, CV_32F, cv::Scalar(factor));
    return withSaturation(rgb, f, space);
}

cv::Vec3f airlight(const cv::Mat &linear, const cv::Mat &dark, const Tune &p) {
    const int n = dark.rows * dark.cols;
    const int count = std::max(1, static_cast<int>(n * tuneNumber(p, "air_top", 0.001)));
    std::vector<int> index(n);
    std::iota(index.begin(), index.end(), 0);
    // np.argpartition keeps the largest `count` values; ties on the boundary can differ.
    std::nth_element(index.begin(), index.end() - count, index.end(), [&](int a, int b) {
        return dark.at<float>(a / dark.cols, a % dark.cols) < dark.at<float>(b / dark.cols, b % dark.cols);
    });
    cv::Vec3f sum(0, 0, 0);
    for (int i = n - count; i < n; ++i) {
        const int id = index[i];
        sum += linear.at<cv::Vec3f>(id / linear.cols, id % linear.cols);
    }
    cv::Vec3f air = sum * (1.f / count);
    const float grey = (air[0] + air[1] + air[2]) / 3.f;
    const float tint = static_cast<float>(tuneNumber(p, "air_tint", 1));
    const float gain = static_cast<float>(tuneNumber(p, "air_gain", 1));
    for (int c = 0; c < 3; ++c) air[c] = std::min(1.5f, std::max(0.02f, (grey + (air[c] - grey) * tint) * gain));
    return air;
}

cv::Mat smoothBase(const cv::Mat &picture, float fraction, float eps) {
    const float exact = std::max(1.f, fraction * std::max(picture.rows, picture.cols));
    const int low = static_cast<int>(exact);
    const float share = exact - low;
    cv::Mat smooth = guided(picture, picture, low, eps);
    if (share < 1e-3f) return smooth;
    cv::Mat next = guided(picture, picture, low + 1, eps);
    return smooth + share * (next - smooth);
}

cv::Mat channelMin(const cv::Mat &linear) {
    cv::Mat dark(linear.rows, linear.cols, CV_32F);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *o = dark.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) o[x] = std::min(in[x][0], std::min(in[x][1], in[x][2]));
    }
    return dark;
}

double photoKey(const cv::Mat &luma) {
    const int step = std::max(1, std::max(luma.rows, luma.cols) / 256);
    std::vector<float> samples;
    for (int y = 0; y < luma.rows; y += step)
        for (int x = 0; x < luma.cols; x += step) samples.push_back(luma.at<float>(y, x) + 1e-4f);
    std::vector<float> logs(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) logs[i] = std::log(samples[i]);
    const float mean = fpk::npy::meanF32(logs);
    return static_cast<double>(std::pow(std::exp(mean), 1.f / 2.2f));
}

cv::Mat regionTone(const cv::Mat &rgb, float amount, const Tune &p, const std::string &space) {
    const cv::Mat linear = decodeSpace(rgb, space);
    cv::Mat luma = lumaSpace(linear, space);
    cv::max(luma, 1e-6f, luma);
    cv::Mat light;
    cv::pow(luma, 1.0 / 2.2, light);
    const float sigma = static_cast<float>(tuneNumber(p, "fine_radius", 0.001) * std::max(rgb.rows, rgb.cols));
    const float fineKeep = static_cast<float>(tuneNumber(p, "fine_keep", 0));
    cv::Mat kept = cv::Mat::zeros(light.size(), CV_32F);
    cv::Mat coarse = light;
    if (fineKeep && sigma > 0.1f) {
        kept = fineKeep * (light - gaussian(light, sigma));
        coarse = light - kept;
    }
    cv::Mat base = smoothBase(coarse, static_cast<float>(tuneNumber(p, "radius", 0.02)), static_cast<float>(tuneNumber(p, "eps", 0.01)));
    cv::min(base, 1.f, base);
    cv::max(base, 0.f, base);
    const float keyPower = static_cast<float>(tuneNumber(p, "key_power", 0));
    float strength = std::fabs(amount);
    if (keyPower) {
        const float key = std::min(0.95f, std::max(0.05f, static_cast<float>(photoKey(luma))));
        strength *= std::pow(key / static_cast<float>(tuneNumber(p, "key_ref", 0.4)), keyPower);
    }
    const std::vector<double> knots = {0, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1};
    cv::Mat shift = strength * interpMap(base, knots, tuneList(p, "shift"));
    const float hold = static_cast<float>(tuneNumber(p, "hold", 0));
    if (hold) {
        for (int y = 0; y < shift.rows; ++y) {
            float *s = shift.ptr<float>(y);
            const float *c = coarse.ptr<float>(y);
            const float *b = base.ptr<float>(y);
            for (int x = 0; x < shift.cols; ++x) {
                const float ratio = std::min(1.f, std::max(0.f, c[x] / std::max(b[x], 1e-4f)));
                s[x] *= std::pow(ratio, hold);
            }
        }
    }
    cv::Mat detail;
    const auto &bands = tuneList(p, "band_detail");
    if (!bands.empty() && !(bands.size() == 1 && bands[0] == 0 && p.at("band_detail").list.empty())) {
        detail = cv::Mat::zeros(coarse.size(), CV_32F);
    }
    if (!p.at("band_detail").list.empty()) {
        detail = cv::Mat::zeros(coarse.size(), CV_32F);
        cv::Mat finer = coarse;
        const int count = 1;
        (void)count;
        (void)finer;
        // band_detail in the shipped defaults is empty; a stored curve is a list of curves.
        // The JSON loader flattens a missing list. Non-empty band_detail is applied in regionToneBands.
    } else {
        cv::Mat delta = coarse - base;
        cv::Mat gain = 1.f + strength * interpMap(base, knots, tuneList(p, "detail"));
        detail = delta.mul(gain);
    }
    cv::Mat target = base + shift + detail + kept;
    cv::min(target, 1.f, target);
    cv::max(target, 1e-4f, target);
    cv::Mat ratio;
    cv::divide(target, light, ratio);
    cv::pow(ratio, 2.2, ratio);
    std::vector<cv::Mat> ch(3);
    cv::split(linear, ch);
    for (int c = 0; c < 3; ++c) ch[c] = ch[c].mul(ratio);
    cv::Mat out;
    cv::merge(ch, out);
    const float sat = static_cast<float>(tuneNumber(p, "saturation", 0));
    if (sat) {
        cv::Mat factor;
        factor = 1.f + sat * (1.f - ratio);
        cv::min(factor, 3.f, factor);
        cv::max(factor, 0.f, factor);
        out = withSaturation(out, factor, space);
    }
    cv::max(out, 0.f, out);
    cv::min(out, 1.f, out);
    return encodeSpace(out, space);
}

cv::Mat localContrast(const cv::Mat &rgb, float amount, const Tune &params, const std::string &space) {
    if (!amount) return rgb;
    const cv::Mat linear = decodeSpace(rgb, space);
    cv::Mat luma = lumaSpace(linear, space);
    cv::max(luma, 1e-6f, luma);
    cv::Mat light;
    cv::pow(luma, 1.0 / 2.2, light);
    const cv::Mat base = guided(light, light, pixels(tuneNumber(params, "radius", 0.02), rgb), static_cast<float>(tuneNumber(params, "eps", 0.01)));
    const float centre = static_cast<float>(tuneNumber(params, "centre", 0.5));
    const float width = std::max(static_cast<float>(tuneNumber(params, "width", 0.35)), 1e-3f);
    cv::Mat weight;
    cv::Mat dist = (light - centre) / width;
    cv::exp(-(dist.mul(dist)), weight);
    cv::Mat detail = (light - base) * static_cast<float>(tuneNumber(params, "gain", 0.6));
    const float fine = static_cast<float>(tuneNumber(params, "fine", 0));
    if (fine) {
        const cv::Mat fineBase = guided(light, light, pixels(tuneNumber(params, "fine_radius", 0.004), rgb),
                                        static_cast<float>(tuneNumber(params, "eps", 0.01)));
        detail = detail + (light - fineBase) * fine;
    }
    cv::Mat target = light + detail.mul(weight) * amount;
    cv::min(target, 1.f, target);
    cv::max(target, 0.f, target);
    cv::Mat powered;
    cv::pow(target, 2.2, powered);
    cv::Mat ratio;
    cv::divide(powered, luma, ratio);
    std::vector<cv::Mat> ch(3);
    cv::split(linear, ch);
    for (int c = 0; c < 3; ++c) ch[c] = ch[c].mul(ratio);
    cv::Mat scaled;
    cv::merge(ch, scaled);
    scaled = withSaturation(scaled, 1.f + static_cast<float>(tuneNumber(params, "saturation", 0)) * amount, space);
    cv::min(scaled, 1.f, scaled);
    cv::max(scaled, 0.f, scaled);
    return encodeSpace(scaled, space);
}

// Grain RNG. NumPy 2.4 Generator.standard_normal is the ziggurat on PCG64 seeded by
// SeedSequence. That bit generator is not reproduced here: this draws Box-Muller normals
// from a PCG-XSH-RR seeded by the same integer, in C order, one pair of calls per two
// samples. The distribution is standard normal and the call sequence matches
// default_rng(seed).standard_normal(shape), but the samples are not NumPy's.
struct GrainRng {
    explicit GrainRng(uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
    uint64_t state;
    uint64_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        const uint64_t x = state;
        const int rot = static_cast<int>(x >> 59);
        return (x ^ (x >> 18)) >> rot | ((x ^ (x >> 18)) << ((-rot) & 63));
    }
    double uniform() {
        return (next() >> 11) * (1.0 / 9007199254740992.0);
    }
    void standardNormal(cv::Mat &plane) {
        const int n = plane.rows * plane.cols;
        float *p = plane.ptr<float>();
        for (int i = 0; i < n; i += 2) {
            double u1 = uniform();
            double u2 = uniform();
            if (u1 < 1e-12) u1 = 1e-12;
            const double r = std::sqrt(-2.0 * std::log(u1));
            const double t = 2.0 * 3.14159265358979323846 * u2;
            p[i] = static_cast<float>(r * std::cos(t));
            if (i + 1 < n) p[i + 1] = static_cast<float>(r * std::sin(t));
        }
    }
};

float stdF32(const cv::Mat &m) {
    std::vector<float> v(m.ptr<float>(), m.ptr<float>() + m.total());
    const float mean = fpk::npy::meanF32(v);
    for (float &x : v) x = (x - mean) * (x - mean);
    return std::sqrt(fpk::npy::meanF32(v));
}

cv::Mat mixedNoise(int h, int w, float lag, GrainRng &rng) {
    cv::Mat white(h, w, CV_32F);
    rng.standardNormal(white);
    if (std::fabs(lag) < 0.01f) return white;
    cv::Mat soft = gaussian(white, 0.8f);
    cv::Mat other = lag > 0 ? soft : white - soft;
    other /= std::max(stdF32(other), 1e-6f);
    const float weight = std::min(1.f, lag > 0 ? lag / 0.75f : -lag / 0.45f);
    cv::Mat mixed = white * (1.f - weight) + other * weight;
    mixed /= std::max(stdF32(mixed), 1e-6f);
    return mixed;
}

cv::Mat particleNoise(int h, int w, float sigma, float ring, GrainRng &rng) {
    cv::Mat white(h, w, CV_32F);
    rng.standardNormal(white);
    cv::Mat soft = gaussian(white, std::max(sigma, 0.3f));
    cv::Mat wide = gaussian(white, std::max(2.f * sigma, 0.6f));
    cv::Mat noise = soft - ring * wide;
    noise /= std::max(stdF32(noise), 1e-6f);
    return noise;
}

double along(const Tune &p, const char *axis, double value, const char *key) {
    const std::string points = std::string("full_") + axis + "_points";
    const std::string series = std::string("full_") + axis + "_" + key;
    return interp1(static_cast<float>(value), tuneList(p, points), tuneList(p, series));
}

}  // namespace

double tuneNumber(const Tune &tune, const std::string &key, double fallback) {
    auto it = tune.find(key);
    if (it == tune.end() || it->second.isList) return fallback;
    return it->second.number;
}

const std::vector<double> &tuneList(const Tune &tune, const std::string &key) {
    static const std::vector<double> empty;
    auto it = tune.find(key);
    if (it == tune.end()) return empty;
    return it->second.list;
}

const Tuning &tuning() {
    if (!gReady) {
        gTuning = defaults();
        if (const BlobArray *blob = blobFind("local_tuning.json")) {
            try {
                const auto stored = fpk::editjson::parseJson(blobUtf8(*blob));
                const fpk::editjson::Json *ops = stored.find("operators");
                if (ops && ops->type == fpk::editjson::Json::Type::Object) {
                    for (const auto &item : ops->o) {
                        auto dest = gTuning.find(item.first);
                        if (dest == gTuning.end() || item.second.type != fpk::editjson::Json::Type::Object) continue;
                        for (const auto &field : item.second.o) {
                            auto slot = dest->second.find(field.first);
                            if (slot == dest->second.end()) continue;
                            if (field.second.type == fpk::editjson::Json::Type::Array && slot->second.isList) {
                                slot->second.list.clear();
                                for (const auto &v : field.second.a)
                                    if (v.type == fpk::editjson::Json::Type::Number) slot->second.list.push_back(v.n);
                            } else if (field.second.type == fpk::editjson::Json::Type::Number && !slot->second.isList) {
                                slot->second.number = field.second.n;
                            }
                        }
                    }
                }
            } catch (...) {
                gTuning = defaults();
            }
        }
        gReady = true;
    }
    return gTuning;
}

void forgetTuning() { gReady = false; }

cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius, float eps) {
    const int size = 2 * radius + 1;
    const cv::Mat meanI = boxBlur(guide, size);
    const cv::Mat meanP = boxBlur(source, size);
    const cv::Mat cov = boxBlur(guide.mul(source), size) - meanI.mul(meanP);
    const cv::Mat var = boxBlur(guide.mul(guide), size) - meanI.mul(meanI);
    cv::Mat a;
    cv::divide(cov, var + eps, a);
    const cv::Mat b = meanP - a.mul(meanI);
    cv::Mat out = boxBlur(a, size).mul(guide) + boxBlur(b, size);
    out.convertTo(out, CV_32F);
    return out;
}

cv::Mat dehaze(const cv::Mat &rgb, float amount, const std::string &space) {
    if (!amount) return rgb;
    const Tune &p = tuning().at(amount > 0 ? "dehaze_up" : "dehaze_down");
    cv::Mat linear = decodeSpace(rgb, space);
    const float gamma = static_cast<float>(tuneNumber(p, "gamma", 1));
    cv::pow(linear, gamma, linear);
    cv::Mat clear;
    if (amount > 0) {
        const int window = pixels(tuneNumber(p, "window", 0.01), rgb);
        cv::Mat dark = erodeMin(channelMin(linear), window);
        const cv::Vec3f air = airlight(linear, dark, p);
        cv::Mat normalised(linear.rows, linear.cols, CV_32F);
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            float *o = normalised.ptr<float>(y);
            for (int x = 0; x < linear.cols; ++x)
                o[x] = std::min(in[x][0] / air[0], std::min(in[x][1] / air[1], in[x][2] / air[2]));
        }
        normalised = erodeMin(normalised, window);
        normalised = guided(lumaSpace(linear, space), normalised, pixels(tuneNumber(p, "smooth", 0.03), rgb), 1e-3f);
        const float omega = static_cast<float>(tuneNumber(p, "omega", 0.6));
        const float tMin = static_cast<float>(tuneNumber(p, "t_min", 0.25));
        std::vector<cv::Mat> ch(3);
        cv::split(linear, ch);
        for (int y = 0; y < linear.rows; ++y) {
            const float *n = normalised.ptr<float>(y);
            for (int x = 0; x < linear.cols; ++x) {
                const float transmission = std::min(1.f, std::max(tMin, 1.f - omega * amount * n[x]));
                for (int c = 0; c < 3; ++c) ch[c].at<float>(y, x) = (ch[c].at<float>(y, x) - air[c]) / transmission + air[c];
            }
        }
        cv::merge(ch, clear);
        clear = withSaturation(clear, 1.f + static_cast<float>(tuneNumber(p, "saturation", 0)) * amount, space);
    } else {
        const float haze = -amount;
        cv::Mat dark = channelMin(linear);
        const cv::Vec3f air = airlight(linear, dark, p);
        const float transmission = 1.f - static_cast<float>(tuneNumber(p, "haze", 0.5)) * haze;
        clear = linear * transmission;
        for (int y = 0; y < clear.rows; ++y) {
            cv::Vec3f *o = clear.ptr<cv::Vec3f>(y);
            for (int x = 0; x < clear.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] += air[c] * (1.f - transmission);
        }
        clear = withSaturation(clear, 1.f - static_cast<float>(tuneNumber(p, "saturation", 0)) * haze, space);
    }
    cv::max(clear, 0.f, clear);
    cv::pow(clear, 1.f / gamma, clear);
    return encodeSpace(clear, space);
}

cv::Mat highlightsOp(const cv::Mat &rgb, float amount, const std::string &space) {
    if (!amount) return rgb;
    return regionTone(rgb, amount, tuning().at(amount > 0 ? "highlights_up" : "highlights_down"), space);
}

cv::Mat shadowsOp(const cv::Mat &rgb, float amount, const std::string &space) {
    if (!amount) return rgb;
    return regionTone(rgb, amount, tuning().at(amount > 0 ? "shadows_up" : "shadows_down"), space);
}

cv::Mat regions(const cv::Mat &rgb, float highlightAmount, float shadowAmount, const std::string &space) {
    const Tune &cross = tuning().at("regions");
    cv::Mat out = highlightsOp(rgb, highlightAmount * std::max(0.f, 1.f - static_cast<float>(tuneNumber(cross, "cross_highlights", 0)) * std::fabs(shadowAmount)), space);
    return shadowsOp(out, shadowAmount * std::max(0.f, 1.f - static_cast<float>(tuneNumber(cross, "cross_shadows", 0)) * std::fabs(highlightAmount)), space);
}

cv::Mat clarity(const cv::Mat &rgb, float amount, const std::string &space) {
    if (!amount) return rgb;
    return localContrast(rgb, amount, tuning().at(amount > 0 ? "clarity_up" : "clarity_down"), space);
}

cv::Mat texture(const cv::Mat &rgb, float amount, const std::string &space) {
    if (!amount) return rgb;
    return localContrast(rgb, amount, tuning().at(amount > 0 ? "texture_up" : "texture_down"), space);
}

cv::Mat vignetteMask(const cv::Size &shape, float midpoint, float roundness, float feather, const cv::Rect *frame) {
    const Tune &p = tuning().at("vignette");
    const int height = shape.height, width = shape.width;
    const int left = frame ? frame->x : 0;
    const int top = frame ? frame->y : 0;
    const int right = frame ? frame->x + frame->width : width;
    const int bottom = frame ? frame->y + frame->height : height;
    const float halfX = std::max(right - left, 1) / 2.f;
    const float halfY = std::max(bottom - top, 1) / 2.f;
    const float circle = std::max(roundness, 0.f);
    const float shortAxis = 1.f - circle + circle * std::min(halfX, halfY) / std::max(halfX, halfY);
    const float box = std::max(-roundness, 0.f);
    const float power = 2.f + static_cast<float>(tuneNumber(p, "square", 8)) * std::pow(box, static_cast<float>(tuneNumber(p, "square_exp", 3)));
    const float corner = std::sqrt(2.f) / std::hypot(1.f, shortAxis);
    const float reach = static_cast<float>(tuneNumber(p, "reach", 0));
    const float inner = static_cast<float>(tuneNumber(p, "inner", 0.4) + tuneNumber(p, "inner_m", 0.5) * midpoint +
                                           tuneNumber(p, "inner_f", -0.4) * feather + tuneNumber(p, "inner_f2", 0) * feather * feather);
    const float outer = static_cast<float>(tuneNumber(p, "outer", 0.9) + tuneNumber(p, "outer_m", 0.5) * midpoint +
                                           tuneNumber(p, "outer_f", 0.4) * feather + tuneNumber(p, "outer_f2", 0) * feather * feather);
    const float ease = std::min(1.f, std::max(0.f, static_cast<float>(tuneNumber(p, "ease", 1) + tuneNumber(p, "ease_f", 0) * feather)));
    const float bend = static_cast<float>(tuneNumber(p, "falloff", 1) + tuneNumber(p, "falloff_m", 0) * midpoint +
                                          tuneNumber(p, "falloff_f", 0) * feather + tuneNumber(p, "falloff_f2", 0) * feather * feather);
    cv::Mat mask(height, width, CV_32F);
    for (int y = 0; y < height; ++y) {
        float *o = mask.ptr<float>(y);
        float v = std::fabs((y + 0.5f - (top + halfY)) / halfY);
        if (halfX >= halfY) v *= shortAxis;
        for (int x = 0; x < width; ++x) {
            float u = std::fabs((x + 0.5f - (left + halfX)) / halfX);
            if (halfX < halfY) u *= shortAxis;
            const float distance = std::pow(std::pow(u, power) + std::pow(v, power), 1.f / power) * corner / (1.f + reach * box);
            float t = std::min(1.f, std::max(0.f, (distance - inner) / std::max(outer - inner, 1e-3f)));
            const float smooth = t * t * (3.f - 2.f * t);
            const float ramp = t + ease * (smooth - t);
            o[x] = std::pow(ramp, std::max(bend, 0.05f));
        }
    }
    return mask;
}

cv::Mat vignette(const cv::Mat &rgb, float amount, float midpoint, float roundness, float feather, float highlights,
                 const cv::Rect *frame) {
    if (!amount) return rgb;
    const Tune &p = tuning().at("vignette");
    cv::Mat mask = vignetteMask(rgb.size(), midpoint, roundness, feather, frame);
    cv::Mat linear = decodeSpace(rgb, SRGB);
    cv::Mat out;
    if (amount < 0) {
        cv::Mat bright = lumaSpace(linear, SRGB);
        cv::min(bright, 1.f, bright);
        cv::max(bright, 0.f, bright);
        const float strength = interp1(-amount * 100.f, tuneList(p, "amount_points"), tuneList(p, "amount_strength"));
        const float divide = static_cast<float>(tuneNumber(p, "divide", 0));
        const float span = static_cast<float>(tuneNumber(p, "span", 1));
        const float darkGamma = static_cast<float>(tuneNumber(p, "dark_gamma", 0.4545));
        cv::Mat factor(rgb.size(), CV_32F);
        for (int y = 0; y < rgb.rows; ++y) {
            const float *m = mask.ptr<float>(y);
            const float *b = bright.ptr<float>(y);
            float *f = factor.ptr<float>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                const float kept = (1.f - divide) * (1.f - strength * m[x]) + divide / (1.f + strength * span * m[x]);
                const float base = std::pow(std::min(1.f, std::max(1e-6f, kept)), 1.f / darkGamma);
                const float guard = (1.f - highlights) * interp1(b[x], tuneList(p, "guard_points"), tuneList(p, "guard_low")) +
                                    highlights * interp1(b[x], tuneList(p, "guard_points"), tuneList(p, "guard_high"));
                f[x] = std::pow(base, 1.f - std::min(1.f, std::max(0.f, guard)));
            }
        }
        std::vector<cv::Mat> ch(3);
        cv::split(linear, ch);
        for (int c = 0; c < 3; ++c) ch[c] = ch[c].mul(factor);
        cv::merge(ch, out);
        const float sat = static_cast<float>(tuneNumber(p, "saturation", 0));
        if (sat) out = withSaturation(out, 1.f + sat * (-amount) * mask, SRGB);
    } else {
        cv::Mat lifted;
        cv::pow(linear, static_cast<float>(tuneNumber(p, "gamma", 1)), lifted);
        const float light = static_cast<float>(tuneNumber(p, "light", 0.8));
        const float gamma = static_cast<float>(tuneNumber(p, "gamma", 1));
        for (int y = 0; y < lifted.rows; ++y) {
            cv::Vec3f *o = lifted.ptr<cv::Vec3f>(y);
            const float *m = mask.ptr<float>(y);
            for (int x = 0; x < lifted.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = o[x][c] + (1.f - o[x][c]) * amount * light * m[x];
        }
        cv::pow(lifted, 1.f / gamma, out);
    }
    cv::min(out, 1.f, out);
    cv::max(out, 0.f, out);
    return encodeSpace(out, SRGB);
}

cv::Mat sharpen(const cv::Mat &rgb, float amount, float radius, float detailAmount, float masking, float ratio) {
    if (amount <= 0) return rgb;
    const Tune &p = tuning().at("sharpen");
    cv::Mat light = lumaSpace(rgb, SRGB);
    const float sigma = std::pow(std::max(radius, 0.1f), static_cast<float>(tuneNumber(p, "radius_power", 1))) *
                        static_cast<float>(tuneNumber(p, "radius_scale", 1)) * ratio;
    if (sigma < 0.05f) return rgb;
    cv::Mat edge = light - gaussian(light, sigma);
    const float detailFine = static_cast<float>(tuneNumber(p, "detail_fine", 0));
    if (detailFine && detailAmount > 0)
        edge = edge + detailFine * detailAmount / 100.f * (light - gaussian(light, std::max(sigma * static_cast<float>(tuneNumber(p, "fine_scale", 0.5)), 0.3f)));
    const float limit = static_cast<float>(tuneNumber(p, "limit", 0.02) + tuneNumber(p, "limit_detail", 0.2) * detailAmount / 100.0);
    for (int y = 0; y < edge.rows; ++y) {
        float *e = edge.ptr<float>(y);
        for (int x = 0; x < edge.cols; ++x) e[x] = limit * std::tanh(e[x] / std::max(limit, 1e-6f));
    }
    if (masking > 0) {
        cv::Mat strength = cv::abs(gaussian(light, std::max(sigma, 0.5f)) - gaussian(light, std::max(2.f * sigma, 1.f)));
        const float threshold = static_cast<float>(tuneNumber(p, "mask_low", 0.002) + (tuneNumber(p, "mask_high", 0.08) - tuneNumber(p, "mask_low", 0.002)) * masking / 100.0);
        for (int y = 0; y < edge.rows; ++y) {
            float *e = edge.ptr<float>(y);
            const float *s = strength.ptr<float>(y);
            for (int x = 0; x < edge.cols; ++x) {
                float t = std::min(1.f, std::max(0.f, (s[x] - threshold * 0.5f) / std::max(threshold - threshold * 0.5f, 1e-6f)));
                e[x] *= t * t * (3.f - 2.f * t);
            }
        }
    }
    cv::Mat sharpened = light + edge * (amount / 100.f) * static_cast<float>(tuneNumber(p, "gain", 1));
    cv::min(sharpened, 1.f, sharpened);
    cv::max(sharpened, 0.f, sharpened);
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *s = sharpened.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float k = s[x] / std::max(L[x], 1e-4f);
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] * k));
        }
    }
    return out;
}

cv::Mat denoise(const cv::Mat &rgb, float lumaAmount, float colorAmount, float ratio) {
    const Tune &p = tuning().at("denoise");
    cv::Mat out = rgb.clone();
    if (colorAmount > 0) {
        const float sigma = static_cast<float>(tuneNumber(p, "color_sigma", 3) * colorAmount / 100.0 * ratio);
        if (sigma >= 0.3f) {
            cv::Mat light = lumaSpace(out, SRGB);
            std::vector<cv::Mat> ch(3), lightCh(3, light);
            cv::Mat light3;
            cv::merge(lightCh, light3);
            cv::Mat colour = gaussian(out - light3, sigma);
            const float mix = static_cast<float>(tuneNumber(p, "color_mix", 1));
            out = light3 + (out - light3) + (colour - (out - light3)) * mix;
            cv::min(out, 1.f, out);
            cv::max(out, 0.f, out);
        }
    }
    if (lumaAmount > 0) {
        const int radius = static_cast<int>(std::lround(tuneNumber(p, "luma_radius", 1.5) * ratio * (1.0 + lumaAmount / 50.0)));
        if (radius >= 1) {
            cv::Mat light = lumaSpace(out, SRGB);
            cv::Mat smooth = guided(light, light, radius, static_cast<float>(tuneNumber(p, "luma_eps", 0.002) * std::pow(lumaAmount / 100.0, 2) + 1e-6));
            cv::Mat target = light + (smooth - light) * std::min(1.f, static_cast<float>(tuneNumber(p, "luma_mix", 1) * lumaAmount / 100.0));
            for (int y = 0; y < out.rows; ++y) {
                cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
                const float *L = light.ptr<float>(y);
                const float *t = target.ptr<float>(y);
                for (int x = 0; x < out.cols; ++x) {
                    const float k = t[x] / std::max(L[x], 1e-4f);
                    for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, o[x][c] * k));
                }
            }
        }
    }
    return out;
}

cv::Mat detail(const cv::Mat &rgb, const std::vector<int> *values, float scale, float ratio) {
    if (!values || values->size() < 6 || !scale) return rgb;
    const int amount = (*values)[0], radius10 = (*values)[1], detailAmount = (*values)[2], masking = (*values)[3];
    const int noiseLuma = (*values)[4], noiseColor = (*values)[5];
    cv::Mat out = denoise(rgb, noiseLuma * scale, noiseColor * scale, ratio);
    return sharpen(out, amount * scale, std::max(0.5f, std::min(3.f, radius10 / 10.f)), static_cast<float>(detailAmount),
                   static_cast<float>(masking), ratio);
}

cv::Mat grainSoften(const cv::Mat &rgb, float amount, float size, float ratio) {
    if (amount <= 0) return rgb;
    const float sigma = interp1(size, tuneList(tuning().at("grain"), "soften_points"), tuneList(tuning().at("grain"), "soften_sigma")) * ratio;
    return sigma > 0.05f ? gaussian(rgb, sigma) : rgb;
}

cv::Mat grain(const cv::Mat &rgb, float amount, float size, float roughness, float ratio, bool soften) {
    if (amount <= 0) return rgb;
    const Tune &p = tuning().at("grain");
    cv::Mat base = soften ? grainSoften(rgb, amount, size, ratio) : rgb;
    float strength = interp1(amount, tuneList(p, "amount_points"), tuneList(p, "amount_std"));
    strength *= interp1(size, tuneList(p, "size_points"), tuneList(p, "size_scale")) *
                interp1(roughness, tuneList(p, "rough_points"), tuneList(p, "rough_scale"));
    const float lag = interp1(size, tuneList(p, "size_points"), tuneList(p, "size_lag")) +
                      interp1(roughness, tuneList(p, "rough_points"), tuneList(p, "rough_lag")) -
                      interp1(50.f, tuneList(p, "rough_points"), tuneList(p, "rough_lag"));
    const int height = base.rows, width = base.cols;
    const float scale = ratio / static_cast<float>(tuneNumber(p, "ratio", 0.25));
    GrainRng rng(20251);
    cv::Mat noise;
    if (scale > 1.f) {
        const int fh = std::max(2, static_cast<int>(std::lround(height / ratio)));
        const int fw = std::max(2, static_cast<int>(std::lround(width / ratio)));
        const float sigma = static_cast<float>(along(p, "size", size, "sigma") + along(p, "rough", roughness, "sigma") - along(p, "rough", 50, "sigma"));
        const float ring = std::min(0.95f, std::max(0.f, static_cast<float>(along(p, "size", size, "ring") + along(p, "rough", roughness, "ring") - along(p, "rough", 50, "ring"))));
        strength = static_cast<float>(interp1(amount, tuneList(p, "full_amount_points"), tuneList(p, "full_amount_std")));
        strength *= static_cast<float>(along(p, "size", size, "scale") * along(p, "rough", roughness, "scale"));
        noise = particleNoise(fh, fw, sigma, ring, rng);
        if (fh != height || fw != width) {
            cv::resize(noise, noise, cv::Size(width, height), 0, 0, cv::INTER_AREA);
            strength *= stdF32(noise);
            noise /= std::max(stdF32(noise), 1e-6f);
        }
    } else {
        noise = mixedNoise(height, width, lag, rng);
        strength *= scale;
    }
    cv::Mat light = lumaSpace(base, SRGB);
    cv::min(light, 1.f, light);
    cv::max(light, 0.f, light);
    cv::Mat weight = interpMap(light, tuneList(p, "tone_points"), tuneList(p, "tone_scale"));
    cv::Mat out(base.size(), CV_32FC3);
    for (int y = 0; y < base.rows; ++y) {
        const cv::Vec3f *in = base.ptr<cv::Vec3f>(y);
        const float *n = noise.ptr<float>(y);
        const float *w = weight.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < base.cols; ++x) {
            const float add = n[x] * w[x] * strength / 255.f;
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] + add));
        }
    }
    return out;
}

}  // namespace fpk::edit
