#include "edit_source.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "exif_read.h"
#include "jpeg_file.h"
#include "json_dump.h"
#include "open_image.h"
#include "pending/open_image_api.h"
#include "pending/panel_api.h"
#include "pending/pipeline_api.h"
#include "pending/xmp_write_api.h"
#include "raw_file.h"

namespace {

bool isFalsy(const fpk::editjson::Json &value) {
    using Type = fpk::editjson::Json::Type;
    switch (value.type) {
        case Type::Null:
            return true;
        case Type::Bool:
            return !value.b;
        case Type::Number:
            return value.n == 0.0;
        case Type::String:
            return value.s.empty();
        case Type::Array:
            return value.a.empty();
        case Type::Object:
            return value.o.empty();
    }
    return true;
}

std::optional<fpk::editjson::Json> noneIfNull(const std::optional<fpk::editjson::Json> &value) {
    if (value && value->type == fpk::editjson::Json::Type::Null) return std::nullopt;
    return value;
}

// Python float() on a truthy JSON value. Falsy values are handled by the caller (`x or 0`).
double pythonFloat(const fpk::editjson::Json &value) {
    using Type = fpk::editjson::Json::Type;
    if (value.type == Type::Bool) return value.b ? 1.0 : 0.0;
    if (value.type == Type::Number) return value.n;
    if (value.type == Type::String) {
        std::size_t begin = 0;
        std::size_t end = value.s.size();
        while (begin < end && std::isspace(static_cast<unsigned char>(value.s[begin]))) ++begin;
        while (end > begin && std::isspace(static_cast<unsigned char>(value.s[end - 1]))) --end;
        if (begin == end) throw std::runtime_error("could not convert string to float");
        const std::string token = value.s.substr(begin, end - begin);
        std::size_t used = 0;
        double number = 0;
        try {
            number = std::stod(token, &used);
        } catch (const std::exception &) {
            throw std::runtime_error("could not convert string to float");
        }
        if (used != token.size()) throw std::runtime_error("could not convert string to float");
        return number;
    }
    throw std::runtime_error("could not convert grade value to float");
}

// float(value_or_default or 0). A missing key uses `ifMissing` (already the `or 0` result when that default is 0).
double floatOrZero(const fpk::editjson::Json *value, double ifMissing) {
    if (!value) return ifMissing;
    if (isFalsy(*value)) return 0.0;
    return pythonFloat(*value);
}

// str() for the develop base. Whole numbers print as Python str(int) from JSON.
std::string pythonStr(const fpk::editjson::Json &value) {
    using Type = fpk::editjson::Json::Type;
    if (value.type == Type::String) return value.s;
    if (value.type == Type::Bool) return value.b ? "True" : "False";
    if (value.type == Type::Number) {
        if (!std::isfinite(value.n)) {
            if (std::isnan(value.n)) return "nan";
            return std::signbit(value.n) ? "-inf" : "inf";
        }
        const double rounded = std::nearbyint(value.n);
        if (rounded == value.n && std::abs(value.n) < 9007199254740992.0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.0f", value.n);
            return buf;
        }
        char buf[64];
        for (int prec = 1; prec <= 17; ++prec) {
            std::snprintf(buf, sizeof buf, "%.*g", prec, value.n);
            if (std::strtod(buf, nullptr) == value.n) break;
        }
        return buf;
    }
    throw std::runtime_error("develop base cannot be str()");
}

// edit_source.py:81. str((develop or {}).get('base') or 'color')
std::string developBase(const std::optional<fpk::editjson::Json> &developIn) {
    const std::optional<fpk::editjson::Json> develop = noneIfNull(developIn);
    if (!develop) return fpk::edit::DEFAULT_BASE;
    if (develop->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("develop is not a dict");
    const fpk::editjson::Json *base = develop->find("base");
    if (!base || isFalsy(*base)) return fpk::edit::DEFAULT_BASE;
    return pythonStr(*base);
}

// _with_bias adds an int. Bool is an int in Python (True is 1). Anything else is a TypeError.
double biasNumber(const fpk::editjson::Json &value) {
    using Type = fpk::editjson::Json::Type;
    if (value.type == Type::Number) return value.n;
    if (value.type == Type::Bool) return value.b ? 1.0 : 0.0;
    throw std::runtime_error("grade bias value is not a number");
}

void putNumber(fpk::editjson::Json &object, const std::string &key, double value) {
    for (auto &item : object.o) {
        if (item.first == key) {
            item.second = fpk::edit::jsonNum(value);
            return;
        }
    }
    fpk::edit::jsonPut(object, key, fpk::edit::jsonNum(value));
}

// True when Python's `if max_edge` is true. None and 0 are false. Negatives are true.
bool edgeIsTruthy(const std::optional<int> &maxEdge) { return maxEdge && *maxEdge != 0; }

// Long edge of the embedded preview before JPEG draft. Sets missing when _raw_rgb would
// call _half_develop because there is no preview at all (open_image.py:246).
int undraftedPreviewEdge(const std::string &path, bool &missing) {
    missing = false;
    fpk::img::LibrawPreview found = fpk::img::librawPreview(path);
    std::optional<std::vector<uint8_t>> jpeg = found.jpeg ? found.jpeg : fpk::img::extractEmbeddedJpeg(path);
    if (jpeg) {
        const fpk::img::JpegInfo info = fpk::img::readJpegInfo(jpeg->data(), jpeg->size());
        return std::max(info.width, info.height);
    }
    if (found.bitmap) return std::max(found.bitmap->width(), found.bitmap->height());
    missing = true;
    return 0;
}

}  // namespace

namespace fpk::img {

PilImage cameraLook(const std::string &path, std::optional<int> maxEdge, bool detail) {
    // open_image.py:287. The look cache is not kept: a cold call returns the same pixels.
    // _half_develop (open_image.py:198) is not ported. Where camera_look would call it, this throws.
    bool missing = false;
    const int fullEdge = undraftedPreviewEdge(path, missing);
    if (missing) {
        throw std::runtime_error(
            "NOT-PORTED: open_image._half_develop (open_image.py:198); camera_look's _raw_rgb "
            "(open_image.py:246) develops the sensor when the RAW has no embedded preview");
    }
    // open_image.py:254. The check is the header size, before draft.
    if (fullEdge < MIN_PREVIEW_EDGE) {
        throw std::runtime_error(
            "NOT-PORTED: open_image._half_develop (open_image.py:198); camera_look's _raw_rgb "
            "(open_image.py:254) develops the sensor when the embedded preview long edge is under 1000");
    }
    // _raw_rgb drafts a JPEG preview only when max_edge is truthy (open_image.py:258).
    const std::optional<int> draftEdge = edgeIsTruthy(maxEdge) ? maxEdge : std::nullopt;
    PilImage preview = openRgb(path, draftEdge);
    const int previewEdge = std::max(preview.width(), preview.height());
    PilImage look = fpk::edit::fit(preview.copy(), maxEdge);
    // open_image.py:303-305. wanted = min(max_edge or sensor, sensor) if sensor else 0.
    const int sensor = sensorEdge(path);
    int wanted = 0;
    if (sensor != 0) {
        const int edgeOrSensor = edgeIsTruthy(maxEdge) ? *maxEdge : sensor;
        wanted = std::min(edgeOrSensor, sensor);
    }
    if (detail || static_cast<double>(previewEdge) < 0.9 * static_cast<double>(wanted)) {
        if (detail) {
            throw std::runtime_error(
                "NOT-PORTED: open_image._half_develop (open_image.py:198); camera_look was called with detail=True");
        }
        throw std::runtime_error(
            "NOT-PORTED: open_image._half_develop (open_image.py:198); camera_look (open_image.py:305) "
            "develops the sensor when the preview long edge is under 0.9 of the wanted edge");
    }
    return look;
}

}  // namespace fpk::img

namespace fpk::edit {

bool isCameraBase(const std::string &base) { return base == "color" || base == "adobe-color" || base == EMBEDDED; }

img::PilImage fit(img::PilImage image, std::optional<int> maxEdge) {
    // edit_source.py:44. `if max_edge and max(image.size) > max_edge`.
    if (edgeIsTruthy(maxEdge) && std::max(image.width(), image.height()) > *maxEdge) {
        // Image.thumbnail((max_edge, max_edge), LANCZOS). reducing_gap stays the Pillow default, 2.0.
        // This function owns `image`, so the in-place thumbnail is the copy Python makes first.
        image.thumbnail(*maxEdge, *maxEdge, img::Filter::Lanczos, 2.0);
    }
    return image;
}

fpk::editjson::Json withBias(const std::optional<fpk::editjson::Json> &gradeIn, const std::string &base) {
    // edit_source.py:54. `dict(grade or {'strength': 100})`. {} is falsy.
    const std::optional<fpk::editjson::Json> grade = noneIfNull(gradeIn);
    fpk::editjson::Json out = jsonObj();
    if (!grade || (grade->type == fpk::editjson::Json::Type::Object && grade->o.empty())) {
        jsonPut(out, "strength", jsonNum(100));
    } else if (grade->type != fpk::editjson::Json::Type::Object) {
        throw std::runtime_error("grade is not a dict");
    } else {
        out = *grade;
    }
    // edit_source.py:55. Existing keys stay where they are; new keys append, in PROFILE_BIAS order.
    for (const auto &item : profileBias(base)) {
        const fpk::editjson::Json *existing = out.find(item.first);
        const double current = existing ? biasNumber(*existing) : 0.0;
        const double sum = current + static_cast<double>(item.second);
        putNumber(out, item.first, std::max(-100.0, std::min(100.0, sum)));
    }
    return out;
}

std::pair<double, double> rawWhite(const std::optional<fpk::editjson::Json> &gradeIn, std::pair<double, double> asShot) {
    // edit_source.py:64. `grade = grade or {}`.
    const std::optional<fpk::editjson::Json> grade = noneIfNull(gradeIn);
    if (grade && grade->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("grade is not a dict");
    const fpk::editjson::Json *object = grade ? &*grade : nullptr;
    const double scale = floatOrZero(object ? object->find("strength") : nullptr, 100.0) / 100.0;
    const double warmth = floatOrZero(object ? object->find("warmth") : nullptr, 0.0) * scale;
    const double tint = floatOrZero(object ? object->find("tint") : nullptr, 0.0) * scale;
    // A zero warmth (including the scaled zero) skips shifted_kelvin. Python `if warmth`.
    const double temperature = warmth != 0.0 ? shiftedKelvin(warmth, asShot.first) : asShot.first;
    const double shiftedTint = asShot.second + tint * TINT_STEP;
    return {temperature, std::max(-150.0, std::min(150.0, shiftedTint))};
}

int rawEdge(const std::string &path, const img::PilImage &fallback) {
    // edit_source.py:75. int(max(exifWidth or 0, exifHeight or 0)) or max(fallback.size).
    const img::ExifFields exif = img::readExif(path);
    const int64_t width = exif.exifWidth.value_or(0);
    const int64_t height = exif.exifHeight.value_or(0);
    const int64_t edge = std::max(width, height);
    if (edge != 0) {
        if (edge > std::numeric_limits<int>::max() || edge < std::numeric_limits<int>::min())
            throw std::runtime_error("exif edge does not fit in int");
        return static_cast<int>(edge);
    }
    return std::max(fallback.width(), fallback.height());
}

fpk::editjson::Json copyGrade(const std::optional<fpk::editjson::Json> &gradeIn) {
    // edit_source.py:84. `dict(grade or {})`. None and {} are both {}.
    const std::optional<fpk::editjson::Json> grade = noneIfNull(gradeIn);
    if (!grade) return jsonObj();
    if (grade->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("grade is not a dict");
    if (grade->o.empty()) return jsonObj();
    return *grade;
}

EditSource openForEdit(const std::string &path, std::optional<int> maxEdge, const std::optional<fpk::editjson::Json> &gradeIn,
                       const std::optional<fpk::editjson::Json> &developIn) {
    const std::optional<fpk::editjson::Json> grade = noneIfNull(gradeIn);
    const std::string base = developBase(developIn);
    // edit_source.py:82. JPEG and anything else that is not a RAW extension.
    if (!img::isRawPath(path)) {
        img::PilImage full = img::openRgb(path);
        img::PilImage fitted = fit(full.copy(), maxEdge);
        const int edge = std::max(full.width(), full.height());
        return EditSource{std::move(fitted), copyGrade(grade), false, edge};
    }
    // edit_source.py:85. Looks other than color / adobe-color / embedded go through Camera Raw.
    if (!isCameraBase(base)) {
        const std::optional<std::pair<double, double>> asShot = camera_raw::asShotWhite(path);
        if (asShot) {
            const std::pair<double, double> white = rawWhite(grade, *asShot);
            std::optional<camera_raw::Development> developed =
                camera_raw::develop(path, base, maxEdge, white.first, white.second);
            if (developed) {
                // edit_source.py:93. Drop warmth and tint; keep every other key, in order.
                fpk::editjson::Json rest = jsonObj();
                if (grade && grade->type == fpk::editjson::Json::Type::Object) {
                    for (const auto &item : grade->o) {
                        if (item.first == "warmth" || item.first == "tint") continue;
                        rest.o.push_back(item);
                    }
                } else if (grade) {
                    throw std::runtime_error("grade is not a dict");
                }
                img::PilImage fitted = fit(developed->image.copy(), maxEdge);
                const int edge = rawEdge(path, developed->image);
                return EditSource{std::move(fitted), std::move(rest), true, edge};
            }
        }
    }
    // edit_source.py:96. Embedded preview, with the look's slider bias when a grade was passed.
    img::PilImage camera = img::cameraLook(path, maxEdge);
    img::PilImage fitted = fit(camera.copy(), maxEdge);
    fpk::editjson::Json biased = grade ? withBias(grade, base) : jsonObj();
    const int edge = rawEdge(path, camera);
    return EditSource{std::move(fitted), std::move(biased), false, edge};
}

cv::Mat openForEdit(const std::string &path, int maxEdge, const std::string &base, int *sourceEdge, std::string *source) {
    fpk::editjson::Json develop = jsonObj();
    jsonPut(develop, "base", jsonStr(base));
    std::optional<int> edge;
    if (maxEdge > 0) edge = maxEdge;
    EditSource opened = openForEdit(path, edge, std::nullopt, std::optional<fpk::editjson::Json>(std::move(develop)));
    if (source) *source = img::isRawPath(path) ? "raw" : "jpeg";
    if (sourceEdge) *sourceEdge = opened.sourceEdge;
    if (opened.image.empty()) return cv::Mat();
    if (opened.image.mode() != img::Mode::RGB) throw std::runtime_error("open_for_edit picture is not RGB");
    const std::vector<uint8_t> packed = opened.image.packed();
    cv::Mat rgb(opened.image.height(), opened.image.width(), CV_8UC3);
    if (!packed.empty()) {
        if (packed.size() != static_cast<std::size_t>(rgb.rows) * static_cast<std::size_t>(rgb.cols) * 3)
            throw std::runtime_error("open_for_edit RGB packing");
        std::memcpy(rgb.data, packed.data(), packed.size());
    }
    return rgb;
}

}  // namespace fpk::edit
