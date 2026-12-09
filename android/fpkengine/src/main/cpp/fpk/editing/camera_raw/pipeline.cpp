#include "pipeline.h"

#pragma STDC FP_CONTRACT OFF

#include "baseline.h"
#include "exif_read.h"
#include "pending/color_spec_api.h"
#include "pending/pipeline_camera_api.h"
#include "pyjson.h"
#include "tone.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <list>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fpk::edit {

// pipeline._camera (pipeline.py:83). Strong definition. pending/pipeline_camera_api.cpp
// is weak on clang/gcc and is the one the linker drops.
std::string camera(const std::string &path) {
    const fpk::img::ExifFields fields = fpk::img::readExif(path);
    if (fields.camera && !fields.camera->empty()) return *fields.camera;
    return std::string();
}

}  // namespace fpk::edit

namespace fpk::edit::camera_raw {

namespace {

constexpr std::size_t kCaptureCache = 3;
constexpr std::size_t kLutCache = 8;
constexpr std::size_t kWhiteCache = 512;

bool notPorted(const std::exception &err) {
    const char *text = err.what();
    const char prefix[] = "NOT-PORTED:";
    return text != nullptr && std::strncmp(text, prefix, sizeof prefix - 1) == 0;
}

// np.rint, half to even. float32 values are widened exactly before the decision.
double rintHalfEven(double x) {
    if (!std::isfinite(x)) return x;
    if (std::fabs(x) >= 9007199254740992.0) return x;
    const double whole = std::floor(x);
    const double frac = x - whole;
    if (frac > 0.5) return whole + 1.0;
    if (frac < 0.5) return whole;
    const auto w = static_cast<long long>(whole);
    if ((w & 1LL) == 0) return whole;
    return whole + 1.0;
}

float clip01(float value) {
    if (value < 0.f) return 0.f;
    if (value > 1.f) return 1.f;
    return value;
}

cv::Mat clip01Mat(const cv::Mat &src) {
    if (src.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: pipeline clip is not float32 RGB");
    cv::Mat out(src.rows, src.cols, CV_32FC3);
    for (int y = 0; y < src.rows; ++y) {
        const cv::Vec3f *in = src.ptr<cv::Vec3f>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < src.cols; ++x) {
            dst[x][0] = clip01(in[x][0]);
            dst[x][1] = clip01(in[x][1]);
            dst[x][2] = clip01(in[x][2]);
        }
    }
    return out;
}

// flat @ matrix.T in float32: s = r*m[row]; s = s+g*m[row+1]; s = s+b*m[row+2].
// convertRgb is that product. np.clip follows it.
cv::Mat matrixClip(const cv::Mat &rgb, const Mat3 &matrix) {
    return clip01Mat(convertRgb(rgb, matrix));
}

std::optional<Matrix9> matrix9(const std::optional<cv::Mat> &matrix) {
    if (!matrix) return std::nullopt;
    const cv::Mat &m = *matrix;
    if (m.rows != 3 || m.cols != 3 || m.type() != CV_64F)
        throw std::runtime_error("NOT-PORTED: capture color matrix is not 3x3 float64");
    Matrix9 out{};
    for (int row = 0; row < 3; ++row) {
        const double *src = m.ptr<double>(row);
        for (int col = 0; col < 3; ++col) out[static_cast<std::size_t>(row * 3 + col)] = src[col];
    }
    return out;
}

Vec3d neutralOf(const std::array<double, 3> &neutral) {
    Vec3d out;
    out.v[0] = neutral[0];
    out.v[1] = neutral[1];
    out.v[2] = neutral[2];
    return out;
}

// _stamp (pipeline.py:64). str(path.resolve()), st_mtime_ns, st_size.
// The numbers are a process-local cache key. They are not returned.
struct Stamp {
    std::string resolved;
    std::int64_t mtimeNs = 0;
    std::uintmax_t bytes = 0;
    bool operator==(const Stamp &other) const {
        return resolved == other.resolved && mtimeNs == other.mtimeNs && bytes == other.bytes;
    }
};

Stamp stampOf(const std::string &path) {
    const std::filesystem::path file(path);
    const auto mtime = std::filesystem::last_write_time(file);
    const auto bytes = std::filesystem::file_size(file);
    Stamp out;
    out.resolved = pythonPathString(std::filesystem::canonical(file));
    out.mtimeNs = static_cast<std::int64_t>(mtime.time_since_epoch().count());
    out.bytes = bytes;
    return out;
}

// max_edge or 0. None and 0 share a key. A negative edge stays negative.
int edgeKey(const std::optional<int> &maxEdge) {
    if (!maxEdge || *maxEdge == 0) return 0;
    return *maxEdge;
}

struct CaptureKey {
    Stamp stamp;
    int maxEdge = 0;
    bool operator==(const CaptureKey &other) const { return stamp == other.stamp && maxEdge == other.maxEdge; }
};

struct LutKey {
    std::string path;
    std::string name;
    std::string lookId;
    double weight = 0;
    double baseline = 0;
    std::uintptr_t curve = 0;
    bool operator==(const LutKey &other) const {
        return path == other.path && name == other.name && lookId == other.lookId && weight == other.weight &&
               baseline == other.baseline && curve == other.curve;
    }
};

template <typename Key, typename Value>
struct OrderedCache {
    std::list<std::pair<Key, Value>> items;

    typename std::list<std::pair<Key, Value>>::iterator locate(const Key &key) {
        for (auto it = items.begin(); it != items.end(); ++it)
            if (it->first == key) return it;
        return items.end();
    }

    // Copy the value, then move that entry to the newest end (move_to_end).
    bool take(const Key &key, Value &out) {
        const auto it = locate(key);
        if (it == items.end()) return false;
        out = it->second;
        items.splice(items.end(), items, it);
        return true;
    }

    // Assign in place when the key exists. A new key is appended (newest).
    void put(const Key &key, Value value) {
        const auto it = locate(key);
        if (it != items.end()) {
            it->second = std::move(value);
            return;
        }
        items.emplace_back(key, std::move(value));
    }

    void trim(std::size_t limit) {
        while (items.size() > limit) items.pop_front();
    }

    void clear() { items.clear(); }
};

struct Caches {
    std::mutex lock;
    OrderedCache<CaptureKey, RawCapture> captures;
    OrderedCache<LutKey, BakedLut> luts;
    OrderedCache<Stamp, std::optional<std::pair<double, double>>> whites;
};

Caches &caches() {
    static Caches store;
    return store;
}

std::string profilePathKey(const CameraProfile &profile) {
    if (!profile.path) return "None";
    return pythonPathString(*profile.path);
}

// id(profile.tone_curve) or id(base_curve()). The data pointer stands in for
// the Python object id: one profile copy has one vector, and base_curve's
// cached mat keeps its pointer until forget_base_curve replaces it.
std::uintptr_t curveIdentity(const CameraProfile &profile) {
    if (profile.toneCurve) return reinterpret_cast<std::uintptr_t>(profile.toneCurve->data());
    const cv::Mat shared = baseCurve();
    return reinterpret_cast<std::uintptr_t>(shared.data);
}

cv::Mat toneKnots(const std::vector<double> &points) {
    if (points.size() % 2 != 0) throw std::runtime_error("NOT-PORTED: tone curve length is odd");
    const int rows = static_cast<int>(points.size() / 2);
    cv::Mat knots(rows, 2, CV_64F);
    if (rows == 0) return knots;
    std::memcpy(knots.ptr<double>(), points.data(), points.size() * sizeof(double));
    return knots;
}

cv::Mat curveColumn(const std::vector<float> &samples) {
    cv::Mat table(static_cast<int>(samples.size()), 1, CV_32F);
    if (!samples.empty()) std::memcpy(table.ptr<float>(), samples.data(), samples.size() * sizeof(float));
    return table;
}

RawCapture captureCached(const std::string &path, const std::optional<int> &maxEdge) {
    const CaptureKey key{stampOf(path), edgeKey(maxEdge)};
    Caches &store = caches();
    {
        std::lock_guard<std::mutex> guard(store.lock);
        RawCapture cached;
        if (store.captures.take(key, cached)) return cached;
    }
    RawCapture decoded = decode(path, maxEdge);
    {
        std::lock_guard<std::mutex> guard(store.lock);
        store.captures.put(key, decoded);
        store.captures.trim(kCaptureCache);
    }
    return decoded;
}

BakedLut colorLut(const CameraProfile &profile, const std::string &lookId, const RawLook &look,
                  const ColorTransform &transform, double baseline) {
    // round(weight, 4) and round(baseline, 4). pyRound is Python's round
    // (ties to even), not np.round.
    const LutKey key{profilePathKey(profile), profile.name, lookId, pyRound(transform.weight, 4), pyRound(baseline, 4),
                     curveIdentity(profile)};
    Caches &store = caches();
    {
        std::lock_guard<std::mutex> guard(store.lock);
        BakedLut cached;
        if (store.luts.take(key, cached)) return cached;
    }
    const std::optional<LookTable> &hueSatMap = transform.hueSatMap;
    BakedLut lut = bake([&](const cv::Mat &grid) { return colorStages(grid, profile, look, hueSatMap, baseline); },
                        LUT_SIZE);
    {
        std::lock_guard<std::mutex> guard(store.lock);
        store.luts.put(key, lut);
        store.luts.trim(kLutCache);
    }
    return lut;
}

// Image.fromarray(clip(rint(encoded * 255), 0, 255).astype(uint8), 'RGB').
// encoded is float32, so the multiply by the Python float 255.0 stays float32.
fpk::img::PilImage quantize(const cv::Mat &encoded) {
    if (encoded.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: develop encode is not float32 RGB");
    const int height = encoded.rows;
    const int width = encoded.cols;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * 3u);
    std::size_t at = 0;
    for (int y = 0; y < height; ++y) {
        const cv::Vec3f *row = encoded.ptr<cv::Vec3f>(y);
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float scaled = row[x][c] * 255.f;
                float rounded = static_cast<float>(rintHalfEven(static_cast<double>(scaled)));
                if (rounded < 0.f) rounded = 0.f;
                else if (rounded > 255.f) rounded = 255.f;
                if (!std::isfinite(rounded)) bytes[at++] = 0;
                else bytes[at++] = static_cast<std::uint8_t>(rounded);
            }
        }
    }
    return fpk::img::PilImage::fromRgb(bytes.data(), width, height, width * 3);
}

}  // namespace

void forgetCache() {
    Caches &store = caches();
    std::lock_guard<std::mutex> guard(store.lock);
    store.captures.clear();
    store.luts.clear();
    store.whites.clear();
}

std::optional<std::pair<double, double>> asShotWhite(const std::string &path) {
    Stamp key;
    try {
        key = stampOf(path);
    } catch (const std::filesystem::filesystem_error &) {
        return std::nullopt;
    }
    Caches &store = caches();
    {
        std::lock_guard<std::mutex> guard(store.lock);
        std::optional<std::pair<double, double>> cached;
        if (store.whites.take(key, cached)) return cached;
    }
    std::optional<std::pair<double, double>> found;
    try {
        const RawWhite white = readWhite(path);
        const std::optional<CameraProfile> profile = findProfile(camera(path), STANDARD_NAME, matrix9(white.colorMatrix));
        if (profile) found = temperatureForNeutral(*profile, neutralOf(white.asShotNeutral));
    } catch (const std::exception &err) {
        if (notPorted(err)) throw;
        found = std::nullopt;
    }
    {
        std::lock_guard<std::mutex> guard(store.lock);
        store.whites.put(key, found);
        store.whites.trim(kWhiteCache);
    }
    return found;
}

cv::Mat colorStages(const cv::Mat &prophotoIn, const CameraProfile &profile, const RawLook &look,
                    const std::optional<LookTable> &hueSatMap, double baseline) {
    cv::Mat prophoto = prophotoIn;
    if (hueSatMap) prophoto = applyLookTableProphoto(prophoto, *hueSatMap);
    prophoto = exposureGain(prophoto, baseline + profile.baselineExposureOffset);
    if (profile.lookTable) prophoto = applyLookTableProphoto(prophoto, *profile.lookTable);
    if (profile.toneCurve) {
        const cv::Mat knots = toneKnots(*profile.toneCurve);
        prophoto = baseTone(prophoto, &knots);
    } else {
        prophoto = baseTone(prophoto, nullptr);
    }
    if (look.lookTable) prophoto = applyLookTableProphoto(prophoto, *look.lookTable);
    if (look.curve) prophoto = pointCurve(prophoto, curveColumn(*look.curve));
    return clip01Mat(prophoto);
}

cv::Mat render(const RawCapture &capture, const CameraProfile &profile, const std::string &lookId, const RawLook &look,
               double temperature, double tint, double baseline) {
    // color_spec.cpp is compiled against pending/dcp_api.h's CameraProfile.
    // This call passes dcp.h's CameraProfile. The two structs list the same
    // fields; the matrices are 9 doubles either way. See pending/dcp_api.h.
    const ColorTransform transform = colorTransform(profile, temperature, tint);
    const cv::Mat prophoto = matrixClip(capture.cameraRgb, transform.cameraToProphoto);
    // apply_baked(srgb_encode(prophoto), _color_lut(...)): arguments left to right.
    const cv::Mat encoded = srgbEncode(prophoto);
    const BakedLut lut = colorLut(profile, lookId, look, transform, baseline);
    const cv::Mat toned = srgbDecode(applyBaked(encoded, lut));
    // PROPHOTO_TO_SRGB is inv(FROM_SRGB['prophoto'] as float64) as float32,
    // which is TO_SRGB['prophoto'] (pipeline.py:34). toSrgbMatrix is that table.
    return srgbEncode(matrixClip(toned, toSrgbMatrix("prophoto")));
}

std::optional<Development> develop(const std::string &path, const std::string &look, std::optional<int> maxEdge,
                                   std::optional<double> temperature, std::optional<double> tint) {
    const std::optional<RawLook> chosen = rawLook(look);
    if (!chosen) return std::nullopt;
    RawCapture capture;
    try {
        capture = captureCached(path, maxEdge);
    } catch (const std::exception &err) {
        if (notPorted(err)) throw;
        return std::nullopt;
    }
    const std::string cam = camera(path);
    const std::optional<CameraProfile> profile = findProfile(cam, chosen->cameraProfile, matrix9(capture.colorMatrix));
    if (!profile) return std::nullopt;
    const std::pair<double, double> shot = temperatureForNeutral(*profile, neutralOf(capture.asShotNeutral));
    const double usedTemperature = temperature ? *temperature : shot.first;
    const double usedTint = tint ? *tint : shot.second;
    const cv::Mat encoded =
        render(capture, *profile, look, *chosen, usedTemperature, usedTint, baselineExposure(path, cam));
    Development out;
    out.image = quantize(encoded);
    out.cameraProfile = profile->name;
    out.asShotTemperature = shot.first;
    out.asShotTint = shot.second;
    out.temperature = usedTemperature;
    out.tint = usedTint;
    return std::optional<Development>(std::move(out));
}

}  // namespace fpk::edit::camera_raw
