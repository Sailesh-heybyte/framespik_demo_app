#include "local_texture.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

#include <opencv2/imgproc.hpp>

#include "edit_blob.h"
#include "json_util.h"
#include "working_space.h"

namespace fpk::edit {

namespace {

float fpow(float x, float e) { return powf(x, e); }
float fexp(float x) { return expf(x); }

// Python 3 round(value) with ndigits omitted: half to even, then used as an int.
// pyjson.h (agent 44) is not in this tree; this is that round for _pixels only.
int pythonRoundInt(double value) {
    if (!std::isfinite(value)) throw std::runtime_error("NOT-PORTED: Python round() of a non-finite number");
    const double down = std::floor(value);
    const double diff = value - down;
    long whole;
    if (diff > 0.5) {
        whole = static_cast<long>(std::ceil(value));
    } else if (diff < 0.5) {
        whole = static_cast<long>(down);
    } else {
        // Halfway. (-5) % 2 is -1 in C++, which is still not even.
        const long floorInt = static_cast<long>(down);
        whole = (floorInt % 2 == 0) ? floorInt : floorInt + 1;
    }
    if (whole > std::numeric_limits<int>::max() || whole < std::numeric_limits<int>::min())
        throw std::runtime_error("NOT-PORTED: Python round() does not fit in int");
    return static_cast<int>(whole);
}

// _pixels: max(1, int(round(fraction * max(rgb.shape[:2])))).
int pixels(double fraction, const cv::Mat &rgb) {
    const double product = fraction * static_cast<double>(std::max(rgb.rows, rgb.cols));
    return std::max(1, pythonRoundInt(product));
}

// _box: cv2.blur(x, (size, size)). Default anchor and BORDER_DEFAULT (BORDER_REFLECT_101).
cv::Mat box(const cv::Mat &x, int size) {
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

// var + eps. eps is a Python float, cast to float32 at this add (NEP 50).
cv::Mat addScalar(const cv::Mat &a, float s) {
    cv::Mat out(a.rows, a.cols, CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *pa = a.ptr<float>(y);
        float *po = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) po[x] = pa[x] + s;
    }
    return out;
}

// guided(). The trailing astype(float32) is a no-op on values already computed in float32.
cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius, double eps) {
    const int size = 2 * radius + 1;
    const cv::Mat meanI = box(guide, size);
    const cv::Mat meanP = box(source, size);
    const cv::Mat cov = sub(box(mul(guide, source), size), mul(meanI, meanP));
    const cv::Mat var = sub(box(mul(guide, guide), size), mul(meanI, meanI));
    const cv::Mat a = divf(cov, addScalar(var, static_cast<float>(eps)));
    const cv::Mat b = sub(meanP, mul(a, meanI));
    return add(mul(box(a, size), guide), box(b, size));
}

// _with_saturation, scalar factor. factor == 1.0 is the Python float compare, before the float32 cast.
cv::Mat withSaturation(const cv::Mat &rgb, double factor, const std::string &space) {
    if (factor == 1.0) return rgb;
    const cv::Mat light = lumaSpace(rgb, space);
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

cv::Mat clip01(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                float v = in[x][c];
                if (v < 0.f) v = 0.f;
                if (v > 1.f) v = 1.f;
                o[x][c] = v;
            }
        }
    }
    return out;
}

// DEFAULTS for the four operators. JSON values that share a key replace these (tuning()).
LocalContrastParams clarityDefaults() { return {0.02, 0.01, 0.6, 0.35, 0.05, 0.5, 0.0, 0.004}; }
LocalContrastParams textureDefaults() { return {0.002, 0.002, 0.8, 0.45, 0.0, 0.5, 0.0, 0.004}; }

std::map<std::string, LocalContrastParams> builtinDefaults() {
    return {{"clarity_up", clarityDefaults()},
            {"clarity_down", clarityDefaults()},
            {"texture_up", textureDefaults()},
            {"texture_down", textureDefaults()}};
}

void takeNumber(const fpk::editjson::Json &op, const char *key, double &slot) {
    const fpk::editjson::Json *value = op.find(key);
    if (!value || value->type != fpk::editjson::Json::Type::Number) return;
    slot = value->n;
}

void applyFields(LocalContrastParams &p, const fpk::editjson::Json &op) {
    takeNumber(op, "radius", p.radius);
    takeNumber(op, "eps", p.eps);
    takeNumber(op, "gain", p.gain);
    takeNumber(op, "width", p.width);
    takeNumber(op, "saturation", p.saturation);
    takeNumber(op, "centre", p.centre);
    takeNumber(op, "fine", p.fine);
    takeNumber(op, "fine_radius", p.fineRadius);
}

std::map<std::string, LocalContrastParams> loadTune(const std::string &text) {
    std::map<std::string, LocalContrastParams> ops = builtinDefaults();
    if (text.empty()) return ops;
    try {
        const fpk::editjson::Json root = fpk::editjson::parseJson(text);
        const fpk::editjson::Json *operators = root.find("operators");
        if (!operators) return ops;
        for (auto &item : ops) {
            const fpk::editjson::Json *op = operators->find(item.first);
            if (!op || op->type != fpk::editjson::Json::Type::Object) continue;
            applyFields(item.second, *op);
        }
    } catch (const std::exception &) {
        // json.loads failure: tuning() keeps the defaults (ValueError is caught).
        return builtinDefaults();
    }
    return ops;
}

enum class TuneSource { Blob, Json, Defaults };

struct TuneState {
    bool ready = false;
    TuneSource source = TuneSource::Blob;
    std::string json;
    std::map<std::string, LocalContrastParams> ops;
};

TuneState gTune;

std::string sourceText() {
    if (gTune.source == TuneSource::Defaults) return {};
    if (gTune.source == TuneSource::Json) return gTune.json;
    if (const BlobArray *blob = blobFind("local_tuning.json")) return blobUtf8(*blob);
    return {};
}

}  // namespace

void setLocalTextureTuningJson(const std::string &json) {
    gTune.ready = false;
    gTune.ops.clear();
    if (json.empty()) {
        gTune.source = TuneSource::Defaults;
        gTune.json.clear();
    } else {
        gTune.source = TuneSource::Json;
        gTune.json = json;
    }
}

LocalContrastParams tunedLocalContrast(const std::string &name) {
    if (!gTune.ready) {
        gTune.ops = loadTune(sourceText());
        gTune.ready = true;
    }
    const auto it = gTune.ops.find(name);
    if (it == gTune.ops.end()) throw std::runtime_error("NOT-PORTED: no local contrast tuning for " + name);
    return it->second;
}

cv::Mat localContrast(const cv::Mat &rgb, double amount, const LocalContrastParams &params, const std::string &space) {
    // `if not amount` is false for NaN and true for 0.0 and -0.0.
    if (amount == 0.0) return rgb;
    if (rgb.dims != 2 || rgb.type() != CV_32FC3)
        throw std::runtime_error("NOT-PORTED: local_contrast expects a float32 RGB picture (CV_32FC3)");
    if (rgb.rows < 1 || rgb.cols < 1) throw std::runtime_error("NOT-PORTED: empty picture");
    if (space != SRGB && space != PROPHOTO)
        throw std::invalid_argument("local_contrast space is not srgb or prophoto");

    const cv::Mat linear = decodeSpace(rgb, space);
    cv::Mat luma = lumaSpace(linear, space);
    cv::Mat light(luma.rows, luma.cols, CV_32F);
    const float lumaFloor = static_cast<float>(1e-6);
    const float invGamma = static_cast<float>(1.0 / 2.2);
    for (int y = 0; y < luma.rows; ++y) {
        float *row = luma.ptr<float>(y);
        float *out = light.ptr<float>(y);
        for (int x = 0; x < luma.cols; ++x) {
            float v = row[x];
            if (v < lumaFloor) v = lumaFloor;
            row[x] = v;
            out[x] = fpow(v, invGamma);
        }
    }

    const cv::Mat base = guided(light, light, pixels(params.radius, rgb), params.eps);
    const float widthF = static_cast<float>(std::max(params.width, 1e-3));
    const float centreF = static_cast<float>(params.centre);
    const float gainF = static_cast<float>(params.gain);
    cv::Mat weight(light.rows, light.cols, CV_32F);
    cv::Mat detail(light.rows, light.cols, CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *B = base.ptr<float>(y);
        float *w = weight.ptr<float>(y);
        float *d = detail.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float t = L[x] - centreF;
            t = t / widthF;
            t = t * t;
            t = -t;
            w[x] = fexp(t);
            float delta = L[x] - B[x];
            delta = delta * gainF;
            d[x] = delta;
        }
    }
    // `if params['fine']`: 0.0 and -0.0 are false; any other value, including NaN, is true.
    if (params.fine != 0.0) {
        const cv::Mat fineBase = guided(light, light, pixels(params.fineRadius, rgb), params.eps);
        const float fineF = static_cast<float>(params.fine);
        for (int y = 0; y < detail.rows; ++y) {
            const float *L = light.ptr<float>(y);
            const float *F = fineBase.ptr<float>(y);
            float *d = detail.ptr<float>(y);
            for (int x = 0; x < detail.cols; ++x) {
                float extra = L[x] - F[x];
                extra = extra * fineF;
                d[x] = d[x] + extra;
            }
        }
    }

    const float amountF = static_cast<float>(amount);
    const float gamma = static_cast<float>(2.2);
    cv::Mat ratio(light.rows, light.cols, CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *D = detail.ptr<float>(y);
        const float *W = weight.ptr<float>(y);
        const float *Y = luma.ptr<float>(y);
        float *r = ratio.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float acc = D[x] * amountF;
            acc = acc * W[x];
            acc = L[x] + acc;
            if (acc < 0.f) acc = 0.f;
            if (acc > 1.f) acc = 1.f;
            float powered = fpow(acc, gamma);
            r[x] = powered / Y[x];
        }
    }

    cv::Mat scaled(linear.rows, linear.cols, CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        const float *r = ratio.ptr<float>(y);
        cv::Vec3f *o = scaled.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = in[x][c] * r[x];
    }
    // 1.0 + saturation * amount stays float64. The float32 cast is inside withSaturation's multiply.
    const double factor = 1.0 + params.saturation * amount;
    const cv::Mat saturated = withSaturation(scaled, factor, space);
    return encodeSpace(clip01(saturated), space);
}

cv::Mat clarity(const cv::Mat &rgb, double amount, const LocalContrastParams *params, const std::string &space) {
    if (amount == 0.0) return rgb;
    const LocalContrastParams used =
        params ? *params : tunedLocalContrast(amount > 0.0 ? "clarity_up" : "clarity_down");
    return localContrast(rgb, amount, used, space);
}

cv::Mat texture(const cv::Mat &rgb, double amount, const LocalContrastParams *params, const std::string &space) {
    if (amount == 0.0) return rgb;
    const LocalContrastParams used =
        params ? *params : tunedLocalContrast(amount > 0.0 ? "texture_up" : "texture_down");
    return localContrast(rgb, amount, used, space);
}

}  // namespace fpk::edit
