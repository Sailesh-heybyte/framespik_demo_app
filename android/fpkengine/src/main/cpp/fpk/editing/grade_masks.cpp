#include "grade_masks.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "npy.h"
#include "scene_map.h"

namespace fpk::edit {

namespace {

constexpr float kSrgbEncodeExp = static_cast<float>(1.0 / 2.4);

float clamp01(float v) {
    if (v < 0.f) return 0.f;
    if (v > 1.f) return 1.f;
    return v;
}

float atLeast(float v, float floor) { return v < floor ? floor : v; }

// grade.py _luma. Python floats cast to float32 at each multiply (NumPy 2).
cv::Mat luma(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    const float wr = static_cast<float>(0.2126);
    const float wg = static_cast<float>(0.7152);
    const float wb = static_cast<float>(0.0722);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float s = in[x][0] * wr;
            s = s + in[x][1] * wg;
            s = s + in[x][2] * wb;
            o[x] = s;
        }
    }
    return out;
}

// grade.py _to_linear. No clip: values outside 0..1 stay on the same branch.
float toLinear1(float v) {
    if (v <= static_cast<float>(0.04045)) return v / static_cast<float>(12.92);
    const float base = (v + static_cast<float>(0.055)) / static_cast<float>(1.055);
    return powf(base, static_cast<float>(2.4));
}

cv::Mat toLinear(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toLinear1(in[x][c]);
    }
    return out;
}

// grade.py _to_srgb. Clip, then the encode, one powf with float32(1/2.4).
float toSrgb1(float v) {
    const float x = clamp01(v);
    if (x <= static_cast<float>(0.0031308)) return x * static_cast<float>(12.92);
    return static_cast<float>(1.055) * powf(x, kSrgbEncodeExp) - static_cast<float>(0.055);
}

cv::Mat toSrgb(const cv::Mat &linear) {
    cv::Mat out(linear.rows, linear.cols, CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toSrgb1(in[x][c]);
    }
    return out;
}

// grade.py _balance. The three gains are float64 powers, then one cast to float32.
cv::Mat balance(const cv::Mat &linear, double warmth, double tint) {
    if (!warmth && !tint) return linear;
    const double warm = 0.7, green = 0.5, side = 0.25;
    const float gains[3] = {static_cast<float>(std::pow(2.0, warmth * warm + tint * side)),
                            static_cast<float>(std::pow(2.0, -tint * green)),
                            static_cast<float>(std::pow(2.0, -warmth * warm + tint * side))};
    cv::Mat out(linear.rows, linear.cols, CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = clamp01(in[x][c] * gains[c]);
    }
    return out;
}

// grade.py _exposure. stops is the slider as -1..1; the gain is 2**(stops*5) in float64.
cv::Mat exposure(const cv::Mat &linear, double stops) {
    if (!stops) return linear;
    const double gain = std::pow(2.0, stops * 5.0);
    const float gainF = static_cast<float>(gain);
    cv::Mat out(linear.rows, linear.cols, CV_32FC3);
    if (stops < 0) {
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = clamp01(in[x][c] * gainF);
        }
        return out;
    }
    const double knee = 1.0 - 0.3 * std::min(1.0, stops * 5.0);
    const double room = std::max(1.0 - knee, 1e-3);
    const double top = (gain - knee) / room;
    const double norm = top / (1.0 + top);
    const float kneeF = static_cast<float>(knee);
    const float roomF = static_cast<float>(room);
    const float normF = static_cast<float>(norm);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = in[x][c] * gainF;
                if (v > kneeF) {
                    float excess = v - kneeF;
                    if (excess < 0.f) excess = 0.f;
                    excess = excess / roomF;
                    const float inner = excess / (1.f + excess);
                    const float mid = roomF * inner;
                    v = kneeF + mid / normF;
                }
                o[x][c] = clamp01(v);
            }
    }
    return out;
}

void scaleByLight(cv::Mat &rgb, const cv::Mat &light, const cv::Mat &lifted) {
    const float floor = static_cast<float>(1e-3);
    for (int y = 0; y < rgb.rows; ++y) {
        cv::Vec3f *p = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *t = lifted.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float ratio = t[x] / atLeast(L[x], floor);
            for (int c = 0; c < 3; ++c) p[x][c] = clamp01(p[x][c] * ratio);
        }
    }
}

// grade.py _texture. (light-soft) * amount * 2.4 is two float32 multiplies.
cv::Mat texture(const cv::Mat &rgb, double amount) {
    if (!amount) return rgb;
    cv::Mat light = luma(rgb);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(3, 3), 0, 0, cv::BORDER_DEFAULT);
    const float amountF = static_cast<float>(amount);
    const float tune = static_cast<float>(2.4);
    cv::Mat lifted(light.size(), CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        float *o = lifted.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float d = L[x] - s[x];
            d = d * amountF;
            d = d * tune;
            o[x] = clamp01(L[x] + d);
        }
    }
    cv::Mat out = rgb.clone();
    scaleByLight(out, light, lifted);
    return out;
}

// grade.py _clarity. round() is half-even via fpk::npy::pyRoundInt (pyjson.h is agent 44).
cv::Mat clarity(const cv::Mat &rgb, double amount) {
    if (!amount) return rgb;
    cv::Mat light = luma(rgb);
    const int minor = std::min(light.rows, light.cols);
    const int rounded = static_cast<int>(fpk::npy::pyRoundInt(static_cast<double>(minor) * 0.01));
    const int radius = std::max(3, rounded | 1);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(radius, radius), 0, 0, cv::BORDER_DEFAULT);
    const float amountF = static_cast<float>(amount);
    const float tune = static_cast<float>(1.6);
    cv::Mat lifted(light.size(), CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        float *o = lifted.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float d = L[x] - s[x];
            d = d * amountF;
            d = d * tune;
            o[x] = clamp01(L[x] + d);
        }
    }
    cv::Mat out = rgb.clone();
    scaleByLight(out, light, lifted);
    return out;
}

// grade.py _dehaze. spread and colour are float64, cast once at the multiply.
cv::Mat dehaze(const cv::Mat &rgb, double amount) {
    if (!amount) return rgb;
    cv::Mat light = luma(rgb);
    const float spread = static_cast<float>(1.0 + amount * 0.55);
    const float colour = static_cast<float>(1.0 + amount * 0.35);
    const float half = static_cast<float>(0.5);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float base = (L[x] - half) * spread;
            base = base + half;
            for (int c = 0; c < 3; ++c) {
                const float delta = (in[x][c] - L[x]) * colour;
                o[x][c] = clamp01(base + delta);
            }
        }
    }
    return out;
}

struct Adjust {
    int kind = 0;
    int regionId = 0;
    int a = 0, b = 0, c = 0, d = 0;
    int feather = 0;
    int inverted = 0;
    int exposure = 0, saturation = 0, warmth = 0, tint = 0;
    int contrast = 0, shadows = 0, highlights = 0;
    int whites = 0, blacks = 0, texture = 0, clarity = 0, dehaze = 0, sharpness = 0, noise = 0;
};

Adjust unpackRow(const std::vector<int> &row) {
    if (row.empty()) throw std::runtime_error("grade.py:1439 empty mask row");
    const int kind = row[0];
    const int need = kind == 3 ? 22 : 21;
    if (static_cast<int>(row.size()) != need) throw std::runtime_error("grade.py:1442 mask row length");
    Adjust a;
    a.kind = kind;
    size_t i = 1;
    if (kind == 3) a.regionId = row[i++];
    a.a = row[i++];
    a.b = row[i++];
    a.c = row[i++];
    a.d = row[i++];
    a.feather = row[i++];
    a.inverted = row[i++];
    a.exposure = row[i++];
    a.saturation = row[i++];
    a.warmth = row[i++];
    a.tint = row[i++];
    a.contrast = row[i++];
    a.shadows = row[i++];
    a.highlights = row[i++];
    a.whites = row[i++];
    a.blacks = row[i++];
    a.texture = row[i++];
    a.clarity = row[i++];
    a.dehaze = row[i++];
    a.sharpness = row[i++];
    a.noise = row[i++];
    return a;
}

const char *regionName(int code) {
    switch (code) {
    case 1:
        return "sky";
    case 2:
        return "foliage";
    case 3:
        return "clothes";
    case 4:
        return "whites";
    case 5:
        return "other";
    default:
        return nullptr;
    }
}

cv::Mat asFloat3(const cv::Mat &rgb) {
    if (rgb.dims != 2 || rgb.channels() != 3) throw std::runtime_error("grade_masks expects HxWx3");
    if (rgb.type() == CV_32FC3) return rgb.clone();
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    if (rgb.type() == CV_64FC3) {
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3d *in = rgb.ptr<cv::Vec3d>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < rgb.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = static_cast<float>(in[x][c]);
        }
        return out;
    }
    if (rgb.type() == CV_8UC3) {
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3b *in = rgb.ptr<cv::Vec3b>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < rgb.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = static_cast<float>(in[x][c]);
        }
        return out;
    }
    throw std::runtime_error("grade_masks dtype is not u8, f32, or f64");
}

void toneMask(cv::Mat &changed, const Adjust &a, double share) {
    if (!(a.contrast || a.shadows || a.highlights || a.whites || a.blacks)) return;
    cv::Mat light = luma(changed);
    cv::Mat target = light.clone();
    if (a.contrast) {
        const float k = static_cast<float>(1.0 + (static_cast<double>(a.contrast) / 100.0 * share) * 0.6);
        const float half = static_cast<float>(0.5);
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] = half + (t[x] - half) * k;
        }
    }
    auto scaled = [&](int slider, double gain) {
        return static_cast<float>((static_cast<double>(slider) / 100.0 * share) * gain);
    };
    // 1.0 - target * 1.8, then clip. The subtract is after the multiply.
    if (a.shadows) {
        const float k = scaled(a.shadows, 0.35);
        const float slope = static_cast<float>(1.8);
        const float one = static_cast<float>(1.0);
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] = t[x] + k * clamp01(one - t[x] * slope);
        }
    }
    if (a.highlights) {
        const float k = scaled(a.highlights, 0.35);
        const float slope = static_cast<float>(1.8);
        const float bias = static_cast<float>(0.8);
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] = t[x] + k * clamp01(t[x] * slope - bias);
        }
    }
    if (a.whites) {
        const float k = scaled(a.whites, 0.25);
        const float lo = static_cast<float>(0.6);
        const float span = static_cast<float>(0.4);
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] = t[x] + k * clamp01((t[x] - lo) / span);
        }
    }
    if (a.blacks) {
        const float k = scaled(a.blacks, 0.25);
        const float hi = static_cast<float>(0.4);
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] = t[x] + k * clamp01((hi - t[x]) / hi);
        }
    }
    for (int y = 0; y < target.rows; ++y) {
        float *t = target.ptr<float>(y);
        for (int x = 0; x < target.cols; ++x) t[x] = clamp01(t[x]);
    }
    scaleByLight(changed, light, target);
}

void saturate(cv::Mat &changed, double factor) {
    const float k = static_cast<float>(factor);
    for (int y = 0; y < changed.rows; ++y) {
        cv::Vec3f *p = changed.ptr<cv::Vec3f>(y);
        for (int x = 0; x < changed.cols; ++x) {
            float s = p[x][0] * static_cast<float>(0.2126);
            s = s + p[x][1] * static_cast<float>(0.7152);
            s = s + p[x][2] * static_cast<float>(0.0722);
            for (int c = 0; c < 3; ++c) p[x][c] = clamp01(s + (p[x][c] - s) * k);
        }
    }
}

void sharpen(cv::Mat &changed, double sharpShare) {
    cv::Mat light = luma(changed);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(0, 0), 1.0, 0, cv::BORDER_DEFAULT);
    const float shareF = static_cast<float>(sharpShare);
    const float extra = static_cast<float>(1.2);
    cv::Mat lifted(light.size(), CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        float *o = lifted.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float edge = L[x] - s[x];
            edge = edge * shareF;
            edge = edge * extra;
            o[x] = clamp01(L[x] + edge);
        }
    }
    scaleByLight(changed, light, lifted);
}

void smoothNoise(cv::Mat &changed, double amount) {
    cv::Mat light = luma(changed);
    cv::Mat smooth;
    cv::bilateralFilter(light, smooth, 5, 0.08, 3, cv::BORDER_DEFAULT);
    const float amountF = static_cast<float>(amount);
    cv::Mat calmer(light.size(), CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *s = smooth.ptr<float>(y);
        float *o = calmer.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) o[x] = L[x] + (s[x] - L[x]) * amountF;
    }
    scaleByLight(changed, light, calmer);
}

cv::Mat blendMask(const cv::Mat &out, const cv::Mat &changed, const cv::Mat &weight) {
    if (weight.rows != out.rows || weight.cols != out.cols || weight.type() != CV_32F)
        throw std::runtime_error("grade.py:1519 mask weight size");
    cv::Mat result(out.rows, out.cols, CV_32FC3);
    for (int y = 0; y < out.rows; ++y) {
        const cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        const cv::Vec3f *c = changed.ptr<cv::Vec3f>(y);
        const float *w = weight.ptr<float>(y);
        cv::Vec3f *r = result.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x) {
            const float wv = w[x];
            for (int ch = 0; ch < 3; ++ch) {
                float d = c[x][ch] - o[x][ch];
                d = d * wv;
                r[x][ch] = o[x][ch] + d;
            }
        }
    }
    return result;
}

double slider(int value, double share) { return static_cast<double>(value) / 100.0 * share; }

}  // namespace

cv::Mat radialWeight(std::pair<int, int> shape, double left, double top, double right, double bottom, double feather,
                     bool inverted) {
    const int height = shape.first;
    const int width = shape.second;
    if (height < 0 || width < 0) throw std::runtime_error("radial_weight shape");
    cv::Mat out(height, width, CV_32F);
    if (height == 0 || width == 0) return out;
    const double halfX = std::max((right - left) / 2.0, 1e-4);
    const double halfY = std::max((bottom - top) / 2.0, 1e-4);
    const float centerXf = static_cast<float>((left + right) / 2.0);
    const float centerYf = static_cast<float>((top + bottom) / 2.0);
    const float halfXf = static_cast<float>(halfX);
    const float halfYf = static_cast<float>(halfY);
    const float widthF = static_cast<float>(width);
    const float heightF = static_cast<float>(height);
    const float softF = static_cast<float>(std::max(0.02, std::min(1.0, feather / 100.0)));
    std::vector<float> dx2(static_cast<size_t>(width));
    std::vector<float> dy2(static_cast<size_t>(height));
    for (int x = 0; x < width; ++x) {
        const float coord = (static_cast<float>(x) + 0.5f) / widthF;
        const float d = (coord - centerXf) / halfXf;
        dx2[static_cast<size_t>(x)] = d * d;
    }
    for (int y = 0; y < height; ++y) {
        const float coord = (static_cast<float>(y) + 0.5f) / heightF;
        const float d = (coord - centerYf) / halfYf;
        dy2[static_cast<size_t>(y)] = d * d;
    }
    for (int y = 0; y < height; ++y) {
        float *row = out.ptr<float>(y);
        const float y2 = dy2[static_cast<size_t>(y)];
        for (int x = 0; x < width; ++x) {
            const float dist = sqrtf(dx2[static_cast<size_t>(x)] + y2);
            float fade = (1.f - dist) / softF;
            fade = clamp01(fade);
            float weight = fade * fade * (3.f - 2.f * fade);
            if (inverted) weight = 1.f - weight;
            row[x] = weight;
        }
    }
    return out;
}

cv::Mat linearWeight(std::pair<int, int> shape, double zeroX, double zeroY, double fullX, double fullY, bool inverted) {
    const int height = shape.first;
    const int width = shape.second;
    if (height < 0 || width < 0) throw std::runtime_error("linear_weight shape");
    cv::Mat out(height, width, CV_32F);
    if (height == 0 || width == 0) return out;
    const double stepX = (fullX - zeroX) * static_cast<double>(width);
    const double stepY = (fullY - zeroY) * static_cast<double>(height);
    const double length = std::max(stepX * stepX + stepY * stepY, 1e-6);
    const float stepXf = static_cast<float>(stepX);
    const float stepYf = static_cast<float>(stepY);
    const float lengthF = static_cast<float>(length);
    const float zeroXf = static_cast<float>(zeroX);
    const float zeroYf = static_cast<float>(zeroY);
    const float widthF = static_cast<float>(width);
    const float heightF = static_cast<float>(height);
    for (int y = 0; y < height; ++y) {
        const float coordY = (static_cast<float>(y) + 0.5f) / heightF;
        float yTerm = (coordY - zeroYf) * heightF;
        yTerm = yTerm * stepYf;
        float *row = out.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            const float coordX = (static_cast<float>(x) + 0.5f) / widthF;
            float xTerm = (coordX - zeroXf) * widthF;
            xTerm = xTerm * stepXf;
            float along = (xTerm + yTerm) / lengthF;
            along = clamp01(along);
            float weight = along * along * (3.f - 2.f * along);
            if (inverted) weight = 1.f - weight;
            row[x] = weight;
        }
    }
    return out;
}

std::optional<cv::Mat> peopleSource(const cv::Mat &rgb, const Masks *masks) {
    if (masks) {
        for (const std::vector<int> &row : masks->rows) {
            if (!row.empty() && (row[0] == 2 || row[0] == 3)) return rgb.clone();
        }
    }
    return std::nullopt;
}

cv::Mat localMasks(const cv::Mat &rgb, const Masks *masks, double scale, const cv::Mat *source) {
    if (masks == nullptr || scale == 0.0) return rgb;
    const double share = static_cast<double>(masks->amount) / 100.0 * scale;
    cv::Mat out = asFloat3(rgb);
    cv::Mat matteFrom = source != nullptr ? asFloat3(*source) : out;
    for (const std::vector<int> &row : masks->rows) {
        const Adjust adj = unpackRow(row);
        cv::Mat weight;
        const double left = static_cast<double>(adj.a) / 1000.0;
        const double top = static_cast<double>(adj.b) / 1000.0;
        const double right = static_cast<double>(adj.c) / 1000.0;
        const double bottom = static_cast<double>(adj.d) / 1000.0;
        const bool inverted = adj.inverted != 0;
        if (adj.kind == 3) {
            const char *name = regionName(adj.regionId);
            bool recalled = false;
            if (name != nullptr) {
                // scene_map.recall. The header names it sceneRecall; an empty Mat is None.
                cv::Mat found = sceneRecall(matteFrom, name);
                if (!found.empty()) {
                    if (found.type() != CV_32F || found.channels() != 1 || found.rows != out.rows || found.cols != out.cols)
                        throw std::runtime_error("scene_map.recall size or dtype");
                    weight = found;
                    recalled = true;
                }
            }
            if (!recalled) {
                const bool sky = name != nullptr && std::string(name) == "sky";
                if (sky) weight = linearWeight({out.rows, out.cols}, left, top, right, bottom, inverted);
                else
                    weight = radialWeight({out.rows, out.cols}, left, top, right, bottom, static_cast<double>(adj.feather),
                                          inverted);
            }
        } else if (adj.kind == 2) {
            throw std::runtime_error(
                "NOT-PORTED: _local_masks kind 2 calls subject_matte.cut (grade.py:1458-1468). "
                "subject_matte.h exports subjectCut, which throws when the people model is missing; "
                "Python cut returns a zero mask, then this function uses radial_weight when that mask is empty "
                "and applies inverted after. Agent 32 owns subject_matte.cut.");
        } else if (adj.kind == 1) {
            weight = linearWeight({out.rows, out.cols}, left, top, right, bottom, inverted);
        } else {
            weight = radialWeight({out.rows, out.cols}, left, top, right, bottom, static_cast<double>(adj.feather),
                                  inverted);
        }
        cv::Mat linear = toLinear(out);
        if (adj.warmth || adj.tint) linear = balance(linear, slider(adj.warmth, share), slider(adj.tint, share));
        if (adj.exposure) linear = exposure(linear, slider(adj.exposure, share) / 5.0);
        cv::Mat changed = toSrgb(linear);
        toneMask(changed, adj, share);
        if (adj.texture) changed = texture(changed, slider(adj.texture, share));
        if (adj.clarity) changed = clarity(changed, slider(adj.clarity, share));
        if (adj.dehaze) changed = dehaze(changed, slider(adj.dehaze, share));
        if (adj.saturation) saturate(changed, 1.0 + slider(adj.saturation, share));
        if (adj.sharpness) sharpen(changed, slider(adj.sharpness, share));
        if (adj.noise > 0) smoothNoise(changed, std::min(1.0, slider(adj.noise, share)));
        out = blendMask(out, changed, weight);
    }
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x)
            for (int c = 0; c < 3; ++c) p[x][c] = clamp01(p[x][c]);
    }
    return out;
}

}  // namespace fpk::edit
