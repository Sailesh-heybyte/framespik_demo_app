// Desktop v5.0.3 lr_response.py. Operation order and dtypes follow that file under NumPy 2.
#include "lr_response.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

#include "edit_blob.h"
#include "local_ops.h"
#include "npy.h"
#include "pyjson.h"
#include "working_space.h"

namespace fpk::edit {

namespace {

constexpr int kCache = 16;
const char *kHslBands[] = {"Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple", "Magenta"};
const char *kHslKinds[] = {"Hue", "Saturation", "Luminance"};
const char *kCalKeys[] = {"ShadowTint", "RedHue", "RedSaturation", "GreenHue", "GreenSaturation", "BlueHue", "BlueSaturation"};
const char *kParaKeys[] = {"ParametricShadows", "ParametricDarks", "ParametricLights", "ParametricHighlights"};
const double kDefaultSplits[3] = {25.0, 50.0, 75.0};

struct Slider {
    std::vector<float> amounts;
    int levels = 0;
    std::vector<float> deltas;
};

struct GradeCube {
    std::vector<float> hues;
    std::vector<float> sats;
    int levels = 0;
    std::vector<float> deltas;
};

struct Response {
    int levels = 0;
    std::string space = "srgb";
    std::map<std::string, Slider> sliders;
    std::map<std::string, GradeCube> grades;
};

struct PresetTable {
    int levels = 0;
    std::vector<float> values;
};

struct Read {
    enum class Kind { None, Gamma, Stretch };
    Kind kind = Kind::None;
    double gamma = 1;
    std::vector<double> user;
    std::vector<double> measured;
};

struct StepDelta {
    std::vector<float> delta;
    int levels = 0;
    Read read;
};

std::mutex gLock;
bool gLoaded = false;
std::shared_ptr<const Response> gResponse;
bool gPresetsLoaded = false;
std::shared_ptr<const std::map<std::string, PresetTable>> gPresets;
std::list<std::pair<std::string, BakedLut>> gCache;

int64_t readI64(const uint8_t *p) {
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(p[i]) << (8 * i);
    return static_cast<int64_t>(u);
}

double readF64(const uint8_t *p) {
    double v = 0;
    std::memcpy(&v, p, 8);
    return v;
}

float readF32(const uint8_t *p) {
    float v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

int32_t readI32(const uint8_t *p) {
    uint32_t u = static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
    return static_cast<int32_t>(u);
}

size_t shapeCount(const BlobArray &array) {
    if (array.shape.empty()) return 1;
    size_t n = 1;
    for (uint64_t d : array.shape) n *= static_cast<size_t>(d);
    return n;
}

// float(data[name]) for a 0-d numeric array.
bool scalarDouble(const BlobArray &array, double &out) {
    if (array.dtype == BlobDtype::I8 && array.bytes.size() >= 8) {
        out = static_cast<double>(readI64(array.bytes.data()));
        return true;
    }
    if (array.dtype == BlobDtype::I4 && array.bytes.size() >= 4) {
        out = static_cast<double>(readI32(array.bytes.data()));
        return true;
    }
    if (array.dtype == BlobDtype::F8 && array.bytes.size() >= 8) {
        out = readF64(array.bytes.data());
        return true;
    }
    if (array.dtype == BlobDtype::F4 && array.bytes.size() >= 4) {
        out = static_cast<double>(readF32(array.bytes.data()));
        return true;
    }
    return false;
}

// ndarray.astype(float32), then optionally divide by a Python float (NumPy 2 keeps float32).
bool convertF32(const BlobArray &src, bool divide, double divisor, std::vector<float> &out) {
    const size_t n = shapeCount(src);
    const float q = static_cast<float>(divisor);
    out.assign(n, 0.f);
    if (src.dtype == BlobDtype::F4) {
        if (src.bytes.size() < n * 4) return false;
        for (size_t i = 0; i < n; ++i) out[i] = readF32(src.bytes.data() + i * 4);
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    if (src.dtype == BlobDtype::F8) {
        if (src.bytes.size() < n * 8) return false;
        for (size_t i = 0; i < n; ++i) out[i] = static_cast<float>(readF64(src.bytes.data() + i * 8));
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    if (src.dtype == BlobDtype::I2) {
        if (src.bytes.size() < n * 2) return false;
        for (size_t i = 0; i < n; ++i) {
            const uint16_t u = static_cast<uint16_t>(src.bytes[i * 2] | (src.bytes[i * 2 + 1] << 8));
            out[i] = static_cast<float>(static_cast<int16_t>(u));
        }
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    if (src.dtype == BlobDtype::U2) {
        if (src.bytes.size() < n * 2) return false;
        for (size_t i = 0; i < n; ++i) {
            const uint16_t u = static_cast<uint16_t>(src.bytes[i * 2] | (src.bytes[i * 2 + 1] << 8));
            out[i] = static_cast<float>(u);
        }
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    if (src.dtype == BlobDtype::I4) {
        if (src.bytes.size() < n * 4) return false;
        for (size_t i = 0; i < n; ++i) out[i] = static_cast<float>(readI32(src.bytes.data() + i * 4));
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    if (src.dtype == BlobDtype::I8) {
        if (src.bytes.size() < n * 8) return false;
        for (size_t i = 0; i < n; ++i) out[i] = static_cast<float>(static_cast<double>(readI64(src.bytes.data() + i * 8)));
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    if (src.dtype == BlobDtype::U1) {
        if (src.bytes.size() < n) return false;
        for (size_t i = 0; i < n; ++i) out[i] = static_cast<float>(src.bytes[i]);
        if (divide)
            for (size_t i = 0; i < n; ++i) out[i] = out[i] / q;
        return true;
    }
    return false;
}

std::string textOf(const BlobArray *array) {
    if (!array) return {};
    if (!array->strings.empty()) return array->strings[0];
    return std::string(reinterpret_cast<const char *>(array->bytes.data()), array->bytes.size());
}

bool cubeOk(const std::vector<uint64_t> &shape, int &n, int &levels) {
    if (shape.size() != 5 || shape[4] != 3 || shape[1] != shape[2] || shape[1] != shape[3] || shape[1] < 2) return false;
    n = static_cast<int>(shape[0]);
    levels = static_cast<int>(shape[1]);
    return true;
}

const std::shared_ptr<const Response> &loadLocked() {
    if (gLoaded) return gResponse;
    gLoaded = true;
    gResponse.reset();
    const BlobArray *quantA = blobFind("quant");
    const BlobArray *levelsA = blobFind("levels");
    if (!quantA || !levelsA) return gResponse;
    double quantD = 0;
    double levelsD = 0;
    if (!scalarDouble(*quantA, quantD) || !scalarDouble(*levelsA, levelsD)) return gResponse;
    auto response = std::make_shared<Response>();
    response->levels = static_cast<int>(levelsD);
    if (const BlobArray *space = blobFind("space")) {
        response->space = textOf(space);
        if (response->space.empty()) response->space = "srgb";
    }
    std::vector<std::string> names = blobNames();
    for (const std::string &name : names) {
        std::vector<std::string> parts;
        for (size_t start = 0; start <= name.size();) {
            const size_t slash = name.find('/', start);
            if (slash == std::string::npos) {
                parts.push_back(name.substr(start));
                break;
            }
            parts.push_back(name.substr(start, slash - start));
            start = slash + 1;
        }
        if (parts.size() < 3) continue;
        if (parts[0] == "slider" && parts[2] == "amounts") {
            const std::string &key = parts[1];
            const BlobArray *amounts = blobFind(name);
            const BlobArray *deltas = blobFind("slider/" + key + "/deltas");
            if (!amounts || !deltas) return gResponse;
            int n = 0, levels = 0;
            if (!cubeOk(deltas->shape, n, levels)) return gResponse;
            Slider slider;
            slider.levels = levels;
            if (!convertF32(*amounts, false, 1.0, slider.amounts)) return gResponse;
            if (!convertF32(*deltas, true, quantD, slider.deltas)) return gResponse;
            if (static_cast<int>(slider.amounts.size()) != n) return gResponse;
            if (slider.deltas.size() != static_cast<size_t>(n) * levels * levels * levels * 3) return gResponse;
            response->sliders.emplace(key, std::move(slider));
        } else if (parts[0] == "grade" && parts[2] == "hues") {
            const std::string &key = parts[1];
            const BlobArray *hues = blobFind(name);
            const BlobArray *sats = blobFind("grade/" + key + "/sats");
            const BlobArray *deltas = blobFind("grade/" + key + "/deltas");
            if (!hues || !sats || !deltas) return gResponse;
            int n = 0, levels = 0;
            if (!cubeOk(deltas->shape, n, levels)) return gResponse;
            GradeCube grade;
            grade.levels = levels;
            if (!convertF32(*hues, false, 1.0, grade.hues)) return gResponse;
            if (!convertF32(*sats, false, 1.0, grade.sats)) return gResponse;
            if (!convertF32(*deltas, true, quantD, grade.deltas)) return gResponse;
            if (grade.hues.empty() || grade.sats.empty()) return gResponse;
            if (static_cast<int>(grade.hues.size()) * static_cast<int>(grade.sats.size()) != n) return gResponse;
            response->grades.emplace(key, std::move(grade));
        }
    }
    gResponse = std::move(response);
    return gResponse;
}

const std::shared_ptr<const std::map<std::string, PresetTable>> &presetTablesLocked() {
    if (gPresetsLoaded) return gPresets;
    gPresetsLoaded = true;
    auto tables = std::make_shared<std::map<std::string, PresetTable>>();
    const BlobArray *keys = blobFind("keys");
    if (keys && !keys->strings.empty()) {
        bool ok = true;
        for (size_t i = 0; i < keys->strings.size(); ++i) {
            const BlobArray *table = blobFind("table/" + std::to_string(i));
            if (!table || table->shape.size() != 4 || table->shape[0] != table->shape[1] || table->shape[0] != table->shape[2] ||
                table->shape[3] != 3) {
                ok = false;
                break;
            }
            PresetTable preset;
            preset.levels = static_cast<int>(table->shape[0]);
            if (!convertF32(*table, true, 65535.0, preset.values)) {
                ok = false;
                break;
            }
            tables->emplace(keys->strings[i], std::move(preset));
        }
        if (!ok) tables->clear();
    }
    gPresets = std::move(tables);
    return gPresets;
}

std::string pictureTag(const Stage &stage) {
    if (stage.hasTag && (stage.tag == "pivot" || stage.tag == "reach")) return stage.tag;
    return {};
}

bool startsWith(const std::string &text, const char *prefix) {
    const size_t n = std::strlen(prefix);
    return text.size() >= n && text.compare(0, n, prefix) == 0;
}

bool endsWith(const std::string &text, const char *suffix) {
    const size_t n = std::strlen(suffix);
    return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
}

std::string together(const std::string &key) {
    for (const char *cal : kCalKeys)
        if (key == cal) return "calibration";
    bool band = false;
    for (const char *name : kHslBands)
        if (endsWith(key, name)) band = true;
    if (band) {
        for (const char *kind : kHslKinds)
            if (startsWith(key, (std::string(kind) + "Adjustment").c_str())) return "hsl";
    }
    return {};
}

PyJson pyArray() {
    PyJson j;
    j.kind = Kind::Array;
    return j;
}

bool identityCurve(const CurvePoints &points) {
    return points.size() == 2 && points[0].first == 0.0 && points[0].second == 0.0 && points[1].first == 1.0 &&
           points[1].second == 1.0;
}

PyJson stagePy(const Stage &stage, bool plain) {
    PyJson row = pyArray();
    if (stage.kind == Stage::Kind::Grade) {
        row.a.push_back(pyStr("grade"));
        row.a.push_back(pyStr(stage.region));
        row.a.push_back(pyFloat(stage.hue));
        row.a.push_back(pyFloat(stage.sat));
        row.a.push_back(pyFloat(stage.shift));
        return row;
    }
    if (stage.kind == Stage::Kind::Wheel) {
        row.a.push_back(pyStr("wheel"));
        row.a.push_back(pyStr(stage.region));
        row.a.push_back(pyFloat(stage.hue));
        row.a.push_back(pyFloat(stage.sat));
        row.a.push_back(pyFloat(stage.lum));
        return row;
    }
    if (stage.kind == Stage::Kind::Balance) {
        row.a.push_back(pyStr("balance"));
        row.a.push_back(pyFloat(stage.value));
        return row;
    }
    if (stage.kind == Stage::Kind::Blend) {
        row.a.push_back(pyStr("blend"));
        row.a.push_back(pyFloat(stage.value));
        return row;
    }
    row.a.push_back(pyStr(stage.key));
    row.a.push_back(pyFloat(stage.value));
    if (!plain && stage.hasTag) {
        PyJson tag = pyArray();
        tag.a.push_back(pyStr(stage.tag));
        tag.a.push_back(pyFloat(stage.tagN));
        row.a.push_back(std::move(tag));
    } else if (stage.hasSplits) {
        PyJson splits = pyArray();
        splits.a.push_back(pyFloat(stage.splits[0]));
        splits.a.push_back(pyFloat(stage.splits[1]));
        splits.a.push_back(pyFloat(stage.splits[2]));
        row.a.push_back(std::move(splits));
    }
    return row;
}

void appendHex(std::string &out, double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    static const char *kHex = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) out.push_back(kHex[(bits >> (i * 4)) & 0xf]);
}

std::string cacheKeyOf(const std::string &prefix, const std::vector<Stage> &stages) {
    std::string out = prefix;
    for (const Stage &stage : stages) {
        out.push_back('|');
        out += std::to_string(static_cast<int>(stage.kind));
        out.push_back(':');
        out += stage.key;
        out.push_back(':');
        out += stage.region;
        appendHex(out, stage.value);
        appendHex(out, stage.hue);
        appendHex(out, stage.sat);
        appendHex(out, stage.lum);
        appendHex(out, stage.shift);
        if (stage.hasTag) {
            out.push_back(':');
            out += stage.tag;
            appendHex(out, stage.tagN);
        }
        if (stage.hasSplits) {
            appendHex(out, stage.splits[0]);
            appendHex(out, stage.splits[1]);
            appendHex(out, stage.splits[2]);
        }
    }
    return out;
}

std::optional<BakedLut> cacheCopy(const std::string &key, bool moveToEnd) {
    for (auto it = gCache.begin(); it != gCache.end(); ++it) {
        if (it->first != key) continue;
        if (moveToEnd) gCache.splice(gCache.end(), gCache, it);
        return it->second;
    }
    return std::nullopt;
}

void cachePut(const std::string &key, BakedLut lut) {
    gCache.emplace_back(key, std::move(lut));
    while (static_cast<int>(gCache.size()) > kCache) gCache.pop_front();
}

// np.linspace(0, 1, levels, dtype=float32): the ramp is computed in float64, then cast once.
std::vector<float> grid(int levels) {
    std::vector<float> ramp(static_cast<size_t>(levels));
    if (levels == 1) {
        ramp[0] = 0.f;
    } else if (levels > 1) {
        const double step = 1.0 / static_cast<double>(levels - 1);
        for (int i = 0; i < levels; ++i) {
            double y = static_cast<double>(i) * step;
            if (i == levels - 1) y = 1.0;
            ramp[static_cast<size_t>(i)] = static_cast<float>(y);
        }
    }
    std::vector<float> points(static_cast<size_t>(levels) * levels * levels * 3);
    size_t at = 0;
    for (int r = 0; r < levels; ++r)
        for (int g = 0; g < levels; ++g)
            for (int b = 0; b < levels; ++b) {
                points[at++] = ramp[static_cast<size_t>(r)];
                points[at++] = ramp[static_cast<size_t>(g)];
                points[at++] = ramp[static_cast<size_t>(b)];
            }
    return points;
}

float clip01(float v) {
    if (v < 0.f) return 0.f;
    if (v > 1.f) return 1.f;
    return v;
}

// _sample. float32 - int32 is float64, then one astype(float32). The blends stay float32.
void sampleCube(const float *table, int levels, const float *points, int count, float *out) {
    if (levels < 2) throw std::runtime_error("NOT-PORTED: lr_response cube has fewer than 2 levels");
    const int last = levels - 1;
    const int cap = levels - 2;
    for (int i = 0; i < count; ++i) {
        int base[3];
        float frac[3];
        for (int c = 0; c < 3; ++c) {
            const float scaled = clip01(points[i * 3 + c]) * static_cast<float>(last);
            const float floored = std::floor(scaled);
            int b = static_cast<int>(floored);
            if (b > cap) b = cap;
            if (b < 0) b = 0;
            base[c] = b;
            frac[c] = static_cast<float>(static_cast<double>(scaled) - static_cast<double>(b));
        }
        const float fr = frac[0];
        const float fg = frac[1];
        const float fb = frac[2];
        const float omr = 1.f - fr;
        const float omg = 1.f - fg;
        const float omb = 1.f - fb;
        auto at = [&](int r, int g, int b, int c) {
            return table[(((static_cast<size_t>(r) * static_cast<size_t>(levels) + static_cast<size_t>(g)) * levels + b) * 3) + c];
        };
        for (int c = 0; c < 3; ++c) {
            const float c00 = at(base[0], base[1], base[2], c) * omr + at(base[0] + 1, base[1], base[2], c) * fr;
            const float c01 = at(base[0], base[1], base[2] + 1, c) * omr + at(base[0] + 1, base[1], base[2] + 1, c) * fr;
            const float c10 = at(base[0], base[1] + 1, base[2], c) * omr + at(base[0] + 1, base[1] + 1, base[2], c) * fr;
            const float c11 = at(base[0], base[1] + 1, base[2] + 1, c) * omr + at(base[0] + 1, base[1] + 1, base[2] + 1, c) * fr;
            const float c0 = c00 * omg + c10 * fg;
            const float c1 = c01 * omg + c11 * fg;
            out[i * 3 + c] = c0 * omb + c1 * fb;
        }
    }
}

BakedLut asLut(const std::vector<float> &table, int levels) {
    BakedLut lut;
    lut.size = levels;
    lut.tiles = cv::Mat(levels, levels * levels, CV_32FC3);
    for (int g = 0; g < levels; ++g)
        for (int b = 0; b < levels; ++b)
            for (int r = 0; r < levels; ++r) {
                const size_t src = (static_cast<size_t>(r * levels + g) * levels + b) * 3;
                lut.tiles.at<cv::Vec3f>(g, b * levels + r) = cv::Vec3f(table[src], table[src + 1], table[src + 2]);
            }
    return lut;
}

size_t cellOf(int levels) { return static_cast<size_t>(levels) * levels * levels * 3; }

const float *deltaAt(const Slider &slider, int index) {
    return slider.deltas.data() + static_cast<size_t>(index) * cellOf(slider.levels);
}

int firstAmount(const std::vector<float> &amounts, float amount) {
    for (size_t i = 0; i < amounts.size(); ++i)
        if (amounts[i] == amount) return static_cast<int>(i);
    return -1;
}

std::optional<std::vector<float>> sliderDelta(const Slider &slider, double value) {
    if (value == 0.0 || slider.amounts.empty() || slider.levels < 2) return std::nullopt;
    std::vector<float> nearest;
    for (float amount : slider.amounts) {
        if (value > 0.0 && amount > 0.f) nearest.push_back(amount);
        if (value < 0.0 && amount < 0.f) nearest.push_back(amount);
    }
    if (nearest.empty()) return std::nullopt;
    std::stable_sort(nearest.begin(), nearest.end(), [](float a, float b) { return std::fabs(a) < std::fabs(b); });
    const size_t cell = cellOf(slider.levels);
    double lowerAmount = 0.0;
    const float *lower = nullptr;
    for (float amount : nearest) {
        const int index = firstAmount(slider.amounts, amount);
        if (index < 0) return std::nullopt;
        const float *delta = deltaAt(slider, index);
        if (std::fabs(static_cast<float>(value)) <= std::fabs(amount)) {
            const float denom = amount - static_cast<float>(lowerAmount);
            const float t = static_cast<float>(value - lowerAmount) / denom;
            std::vector<float> out(cell);
            if (!lower) {
                for (size_t i = 0; i < cell; ++i) out[i] = delta[i] * t;
            } else {
                for (size_t i = 0; i < cell; ++i) {
                    const float diff = delta[i] - lower[i];
                    out[i] = lower[i] + diff * t;
                }
            }
            return out;
        }
        lowerAmount = static_cast<double>(amount);
        lower = delta;
    }
    if (!lower) return std::nullopt;
    return std::vector<float>(lower, lower + cell);
}

std::optional<std::vector<float>> gradeDelta(const GradeCube &grade, double hueIn, double sat) {
    if (sat <= 0.0 || grade.hues.empty() || grade.sats.empty() || grade.levels < 2) return std::nullopt;
    double hue = std::fmod(hueIn, 360.0);
    if (hue < 0.0) hue += 360.0;
    const int nHue = static_cast<int>(grade.hues.size());
    const int nSat = static_cast<int>(grade.sats.size());
    const float key = static_cast<float>(hue);
    int upper = 0;
    while (upper < nHue && !(grade.hues[static_cast<size_t>(upper)] > key)) ++upper;
    upper %= nHue;
    const int lower = (upper - 1 + nHue) % nHue;
    float span = std::fmod(grade.hues[static_cast<size_t>(upper)] - grade.hues[static_cast<size_t>(lower)], 360.f);
    if (span < 0.f) span += 360.f;
    if (span == 0.f) span = 360.f;
    float from = std::fmod(static_cast<float>(hue) - grade.hues[static_cast<size_t>(lower)], 360.f);
    if (from < 0.f) from += 360.f;
    const float t = from / span;
    const size_t cell = cellOf(grade.levels);
    auto atSat = [&](int satIndex, std::vector<float> &out) {
        const float *a = grade.deltas.data() + (static_cast<size_t>(satIndex) * nHue + lower) * cell;
        const float *b = grade.deltas.data() + (static_cast<size_t>(satIndex) * nHue + upper) * cell;
        out.resize(cell);
        const float om = 1.f - t;
        for (size_t i = 0; i < cell; ++i) out[i] = a[i] * om + b[i] * t;
    };
    std::vector<float> out;
    if (static_cast<float>(sat) <= grade.sats[0]) {
        atSat(0, out);
        const float w = static_cast<float>(sat) / grade.sats[0];
        for (float &v : out) v = v * w;
        return out;
    }
    for (int index = 1; index < nSat; ++index) {
        if (static_cast<float>(sat) <= grade.sats[static_cast<size_t>(index)]) {
            std::vector<float> lo;
            std::vector<float> hi;
            atSat(index - 1, lo);
            atSat(index, hi);
            const float numer = static_cast<float>(sat) - grade.sats[static_cast<size_t>(index - 1)];
            const float denom = grade.sats[static_cast<size_t>(index)] - grade.sats[static_cast<size_t>(index - 1)];
            const float w = numer / denom;
            const float om = 1.f - w;
            out.resize(cell);
            for (size_t i = 0; i < cell; ++i) out[i] = lo[i] * om + hi[i] * w;
            return out;
        }
    }
    atSat(nSat - 1, out);
    return out;
}

double tableTone(double percent, const std::string &space) {
    const float encoded = static_cast<float>(percent / 100.0);
    cv::Mat in(1, 1, CV_32F);
    in.at<float>(0, 0) = encoded;
    const cv::Mat linear = decodeSpace(in, SRGB);
    cv::Mat back(1, 1, CV_32F);
    back.at<float>(0, 0) = linear.at<float>(0, 0);
    const cv::Mat encodedOut = encodeSpace(back, space);
    return static_cast<double>(encodedOut.at<float>(0, 0));
}

Read splitRead(const double *splits, const std::string &space) {
    Read read;
    if (splits[0] == kDefaultSplits[0] && splits[1] == kDefaultSplits[1] && splits[2] == kDefaultSplits[2]) return read;
    read.kind = Read::Kind::Stretch;
    read.user.push_back(0.0);
    read.measured.push_back(0.0);
    for (int i = 0; i < 3; ++i) {
        read.user.push_back(tableTone(splits[i], space));
        read.measured.push_back(tableTone(kDefaultSplits[i], space));
    }
    read.user.push_back(1.0);
    read.measured.push_back(1.0);
    return read;
}

void applyRead(const std::vector<float> &points, const Read &read, std::vector<float> &out) {
    if (read.kind == Read::Kind::None) {
        out = points;
        return;
    }
    out.resize(points.size());
    if (read.kind == Read::Kind::Gamma) {
        const float exponent = static_cast<float>(read.gamma);
        for (size_t i = 0; i < points.size(); ++i) out[i] = std::pow(points[i], exponent);
        return;
    }
    const size_t n = read.user.size();
    for (size_t i = 0; i < points.size(); ++i) {
        const double y = fpk::npy::interp(static_cast<double>(points[i]), read.user.data(), read.measured.data(), n);
        out[i] = static_cast<float>(y);
    }
}

std::optional<StepDelta> stageDelta(const Response &response, const Stage &stage) {
    if (stage.kind == Stage::Kind::Grade) {
        auto found = response.grades.find(stage.region);
        if (found == response.grades.end()) return std::nullopt;
        auto delta = gradeDelta(found->second, stage.hue, stage.sat);
        if (!delta) return std::nullopt;
        StepDelta step;
        step.delta = std::move(*delta);
        step.levels = found->second.levels;
        if (stage.shift != 0.0) {
            step.read.kind = Read::Kind::Gamma;
            step.read.gamma = std::pow(2.0, -stage.shift);
        }
        return step;
    }
    if (stage.kind != Stage::Kind::Slider) return std::nullopt;
    double value = stage.value;
    if (pictureTag(stage) == "reach") value *= stage.tagN;
    auto found = response.sliders.find(stage.key);
    if (found == response.sliders.end()) return std::nullopt;
    auto delta = sliderDelta(found->second, value);
    if (!delta) return std::nullopt;
    StepDelta step;
    step.delta = std::move(*delta);
    step.levels = found->second.levels;
    if (pictureTag(stage) == "pivot") {
        step.read.kind = Read::Kind::Gamma;
        step.read.gamma = std::pow(2.0, -stage.tagN);
    } else if (stage.hasSplits && pictureTag(stage).empty()) {
        step.read = splitRead(stage.splits, response.space);
    }
    return step;
}

std::vector<std::vector<StepDelta>> deltasOf(const Response &response, const std::vector<Stage> &stages) {
    std::vector<std::vector<StepDelta>> steps;
    std::map<std::string, size_t> groups;
    for (const Stage &stage : stages) {
        auto delta = stageDelta(response, stage);
        if (!delta) continue;
        const std::string group = stage.kind == Stage::Kind::Slider ? together(stage.key) : std::string();
        if (group.empty()) {
            steps.push_back({std::move(*delta)});
        } else {
            auto slot = groups.find(group);
            if (slot == groups.end()) {
                groups.emplace(group, steps.size());
                steps.push_back({std::move(*delta)});
            } else {
                steps[slot->second].push_back(std::move(*delta));
            }
        }
    }
    return steps;
}

double tuneRequired(const Tune &fitted, const char *key) {
    auto it = fitted.find(key);
    if (it == fitted.end() || it->second.isList)
        throw std::runtime_error(std::string("NOT-PORTED: local tuning has no number ") + key);
    return it->second.number;
}

double whitesReach(const double *highlights) {
    if (!highlights) return 1.0;
    const Tune &fitted = tuning().at("whites");
    const double reach = 1.0 - (*highlights - tuneRequired(fitted, "reach_from")) * tuneRequired(fitted, "reach_per");
    return round(std::min(1.0, std::max(tuneRequired(fitted, "reach_min"), reach)), 3);
}

double contrastPivot(const double *key) {
    if (!key) return 0.0;
    const Tune &fitted = tuning().at("contrast");
    return round(tuneRequired(fitted, "pivot_shift") + (*key - tuneRequired(fitted, "pivot_key")) * tuneRequired(fitted, "pivot_per_stop"), 2);
}

double regionShift(const std::string &region, double balance, double blend) {
    if (region != "shadows" && region != "highlights") return 0.0;
    const Tune &fitted = tuning().at("grading");
    double shift = 0.0;
    if (balance != 0.0) {
        const char *which = balance > 0.0 ? "balance_up" : "balance_down";
        shift = balance / 100.0 * tuneRequired(fitted, which);
    }
    if (blend != 50.0) {
        const std::string side = region == "shadows" ? "shadow" : "highlight";
        const std::string direction = blend > 50.0 ? "up" : "down";
        shift += (blend - 50.0) / 50.0 * tuneRequired(fitted, ("blend_" + side + "_" + direction).c_str());
    }
    return shift;
}

double regionGain(const std::string &region, double blend) {
    if ((region != "shadows" && region != "highlights") || blend == 50.0) return 1.0;
    const Tune &fitted = tuning().at("grading");
    const std::string side = region == "shadows" ? "shadow" : "highlight";
    const std::string direction = blend > 50.0 ? "up" : "down";
    return std::max(0.0, 1.0 + std::fabs(blend - 50.0) / 50.0 * tuneRequired(fitted, ("gain_" + side + "_" + direction).c_str()));
}

const char *gradeRegion(const std::string &region) {
    if (region == "shadows") return "shadow";
    if (region == "midtones") return "midtone";
    if (region == "highlights") return "highlight";
    if (region == "global") return "global";
    return nullptr;
}

const char *gradeLum(const std::string &region) {
    if (region == "shadows") return "ColorGradeShadowLum";
    if (region == "midtones") return "ColorGradeMidtoneLum";
    if (region == "highlights") return "ColorGradeHighlightLum";
    if (region == "global") return "ColorGradeGlobalLum";
    return nullptr;
}

double amountOf(const std::map<std::string, double> &amount, const char *name) {
    auto it = amount.find(name);
    return it == amount.end() ? 0.0 : it->second;
}

void pushSlider(std::vector<Stage> &stages, const std::string &key, double value) {
    const double rounded = round(value, 2);
    if (rounded == 0.0) return;
    Stage stage;
    stage.kind = Stage::Kind::Slider;
    stage.key = key;
    stage.value = rounded;
    stages.push_back(stage);
}

std::string lowerCopy(const char *text) {
    std::string out = text;
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

float percentile98(std::vector<float> values) {
    if (values.empty()) throw std::runtime_error("picture_highlights: empty sample");
    std::sort(values.begin(), values.end());
    const double n = static_cast<double>(values.size());
    const double quantiles = 98.0 / 100.0;
    const double alpha = 1.0;
    const double beta = 1.0;
    const double idx = n * quantiles + (alpha + quantiles * (1.0 - alpha - beta)) - 1.0;
    size_t lo = static_cast<size_t>(std::floor(idx));
    if (lo >= values.size()) lo = values.size() - 1;
    const size_t hi = std::min(lo + 1, values.size() - 1);
    const double t = idx - static_cast<double>(lo);
    const float a = values[lo];
    const float b = values[hi];
    const float diff = b - a;
    if (t >= 0.5) return b - diff * static_cast<float>(1.0 - t);
    return a + diff * static_cast<float>(t);
}

std::vector<float> linearLuma(const cv::Mat &srgb) {
    if (srgb.type() != CV_32FC3) throw std::runtime_error("picture sample expects CV_32FC3 in 0..1");
    const float threshold = static_cast<float>(0.04045);
    const float div = static_cast<float>(12.92);
    const float add = static_cast<float>(0.055);
    const float scale = static_cast<float>(1.055);
    const float exponent = static_cast<float>(2.4);
    const float w0 = static_cast<float>(0.2126);
    const float w1 = static_cast<float>(0.7152);
    const float w2 = static_cast<float>(0.0722);
    std::vector<float> luma;
    for (int y = 0; y < srgb.rows; y += 8) {
        const cv::Vec3f *row = srgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < srgb.cols; x += 8) {
            float linear[3];
            for (int c = 0; c < 3; ++c) {
                const float v = clip01(row[x][c]);
                linear[c] = v <= threshold ? v / div : std::pow((v + add) / scale, exponent);
            }
            const float p0 = linear[0] * w0;
            const float p1 = linear[1] * w1;
            const float p2 = linear[2] * w2;
            float value = p0;
            value = value + p1;
            value = value + p2;
            luma.push_back(value);
        }
    }
    return luma;
}

void adjustPreset(std::vector<float> &table, int levels, const Response &response, const Stage *pivot, const Stage *reach) {
    const size_t n = table.size() / 3;
    std::vector<float> points = grid(levels);
    if (pivot) {
        auto found = response.sliders.find(pivot->key);
        if (found != response.sliders.end()) {
            auto delta = sliderDelta(found->second, pivot->value);
            if (delta) {
                Read read;
                read.kind = Read::Kind::Gamma;
                read.gamma = std::pow(2.0, -pivot->tagN);
                std::vector<float> shifted;
                applyRead(points, read, shifted);
                std::vector<float> a(points.size());
                std::vector<float> b(points.size());
                sampleCube(delta->data(), found->second.levels, shifted.data(), static_cast<int>(n), a.data());
                sampleCube(delta->data(), found->second.levels, points.data(), static_cast<int>(n), b.data());
                for (size_t i = 0; i < table.size(); ++i) table[i] = clip01(table[i] + (a[i] - b[i]));
            }
        }
    }
    if (reach) {
        auto found = response.sliders.find(reach->key);
        if (found != response.sliders.end()) {
            auto full = sliderDelta(found->second, reach->value);
            auto share = sliderDelta(found->second, reach->value * reach->tagN);
            if (full && share) {
                std::vector<float> a(points.size());
                std::vector<float> b(points.size());
                sampleCube(share->data(), found->second.levels, points.data(), static_cast<int>(n), a.data());
                sampleCube(full->data(), found->second.levels, points.data(), static_cast<int>(n), b.data());
                for (size_t i = 0; i < table.size(); ++i) table[i] = clip01((table[i] + a[i]) - b[i]);
            }
        }
    }
}

}  // namespace

ResponseView load() {
    std::lock_guard<std::mutex> lock(gLock);
    const auto &response = loadLocked();
    ResponseView view;
    if (!response) return view;
    view.present = true;
    view.space = response->space;
    view.levels = response->levels;
    return view;
}

std::string space() {
    const ResponseView view = load();
    return view.present ? view.space : "srgb";
}

void lrResponseForget() {
    std::lock_guard<std::mutex> lock(gLock);
    gLoaded = false;
    gResponse.reset();
    gPresetsLoaded = false;
    gPresets.reset();
    gCache.clear();
}

void forgetResponse() {
    lrResponseForget();
    forgetTuning();
}

std::string groupKey(const std::string &group, const std::vector<Stage> &stages, const std::map<std::string, CurvePoints> *curves) {
    PyJson root = pyArray();
    root.a.push_back(pyStr(group));
    PyJson rows = pyArray();
    for (const Stage &stage : stages) rows.a.push_back(stagePy(stage, true));
    root.a.push_back(std::move(rows));
    std::vector<std::pair<std::string, PyJson>> shaped;
    if (curves) {
        for (const auto &item : *curves) {
            if (identityCurve(item.second)) continue;
            PyJson points = pyArray();
            for (const auto &point : item.second) {
                PyJson pair = pyArray();
                pair.a.push_back(pyFloat(round(point.first, 4)));
                pair.a.push_back(pyFloat(round(point.second, 4)));
                points.a.push_back(std::move(pair));
            }
            shaped.emplace_back(item.first, std::move(points));
        }
    }
    root.a.push_back(pyObj(std::move(shaped)));
    Dumps options;
    options.sortKeys = true;
    return dumps(root, options);
}

std::vector<Stage> finishIdentity(const std::map<std::string, std::vector<double>> *regions, double blend, double balance, bool hasWheels,
                                  double scale) {
    std::vector<Stage> rows;
    if (!hasWheels || !regions) return rows;
    for (const auto &item : *regions) {
        const auto &row = item.second;
        if (row.empty()) continue;
        bool any = false;
        for (size_t i = 1; i < row.size(); ++i)
            if (row[i] != 0.0) any = true;
        if (!any) continue;
        if (row.size() != 3) throw std::runtime_error("NOT-PORTED: finish wheel row is not hue, sat, lum");
        Stage stage;
        stage.kind = Stage::Kind::Wheel;
        stage.region = item.first;
        stage.hue = round(row[0] * 1.0, 2);
        stage.sat = round(row[1] * scale, 2);
        stage.lum = round(row[2] * scale, 2);
        rows.push_back(stage);
    }
    if (rows.empty()) return {};
    Stage bal;
    bal.kind = Stage::Kind::Balance;
    bal.value = round(balance * scale, 2);
    Stage blendStage;
    blendStage.kind = Stage::Kind::Blend;
    blendStage.value = round(blend, 2);
    rows.push_back(bal);
    rows.push_back(blendStage);
    return rows;
}

std::optional<BakedLut> groupTable(const std::string &group, const std::vector<Stage> &stages,
                                   const std::map<std::string, CurvePoints> *curves) {
    if (stages.empty() && (curves == nullptr || curves->empty())) return std::nullopt;
    const std::string key = groupKey(group, stages, curves);
    const Stage *pivot = nullptr;
    const Stage *reach = nullptr;
    for (const Stage &stage : stages) {
        if (!pivot && pictureTag(stage) == "pivot") pivot = &stage;
        if (!reach && pictureTag(stage) == "reach") reach = &stage;
    }
    std::string cacheKey = std::string("preset\n") + key;
    if (pivot) cacheKey += cacheKeyOf("\npivot", std::vector<Stage>{*pivot});
    if (reach) cacheKey += cacheKeyOf("\nreach", std::vector<Stage>{*reach});
    std::shared_ptr<const Response> response;
    PresetTable table;
    {
        std::lock_guard<std::mutex> lock(gLock);
        const auto &tables = presetTablesLocked();
        auto found = tables->find(key);
        if (found == tables->end()) return std::nullopt;
        if (auto cached = cacheCopy(cacheKey, false)) return cached;
        response = loadLocked();
        table = found->second;
    }
    if (response && (pivot || reach)) adjustPreset(table.values, table.levels, *response, pivot, reach);
    BakedLut lut = asLut(table.values, table.levels);
    std::lock_guard<std::mutex> lock(gLock);
    cachePut(cacheKey, lut);
    return lut;
}

std::optional<BakedLut> compose(const std::vector<Stage> &stages) {
    std::shared_ptr<const Response> response;
    const std::string cacheKey = cacheKeyOf("compose", stages);
    {
        std::lock_guard<std::mutex> lock(gLock);
        response = loadLocked();
        if (!response || stages.empty()) return std::nullopt;
        if (auto cached = cacheCopy(cacheKey, true)) return cached;
    }
    const auto steps = deltasOf(*response, stages);
    if (steps.empty()) return std::nullopt;
    const int levels = response->levels;
    if (levels < 2) throw std::runtime_error("NOT-PORTED: lr_response levels < 2");
    std::vector<float> points = grid(levels);
    const int count = static_cast<int>(points.size() / 3);
    for (const auto &step : steps) {
        std::vector<float> sum;
        for (const StepDelta &item : step) {
            std::vector<float> read;
            const float *src = points.data();
            if (item.read.kind != Read::Kind::None) {
                applyRead(points, item.read, read);
                src = read.data();
            }
            std::vector<float> sampled(points.size());
            sampleCube(item.delta.data(), item.levels, src, count, sampled.data());
            if (sum.empty()) {
                sum.resize(sampled.size());
                for (size_t i = 0; i < sampled.size(); ++i) sum[i] = sampled[i] + 0.f;
            } else {
                for (size_t i = 0; i < sum.size(); ++i) sum[i] = sum[i] + sampled[i];
            }
        }
        for (size_t i = 0; i < points.size(); ++i) points[i] = clip01(points[i] + sum[i]);
    }
    BakedLut lut = asLut(points, levels);
    std::lock_guard<std::mutex> lock(gLock);
    cachePut(cacheKey, lut);
    return lut;
}

std::vector<Stage> hslStages(const std::map<std::string, std::vector<double>> *hsl, double scale) {
    std::vector<Stage> stages;
    if (!hsl) return stages;
    for (const char *band : kHslBands) {
        auto row = hsl->find(lowerCopy(band));
        if (row == hsl->end() || row->second.empty()) continue;
        const int n = std::min(3, static_cast<int>(row->second.size()));
        for (int i = 0; i < n; ++i) {
            const double raw = row->second[static_cast<size_t>(i)];
            if (raw == 0.0) continue;
            Stage stage;
            stage.key = std::string(kHslKinds[i]) + "Adjustment" + band;
            stage.value = round(raw * scale, 2);
            stages.push_back(stage);
        }
    }
    return stages;
}

std::vector<Stage> lightStages(const std::map<std::string, double> &amount, const std::vector<double> *cal,
                               const std::map<std::string, std::vector<double>> *hsl, double scale) {
    std::vector<Stage> stages;
    pushSlider(stages, "IncrementalTemperature", amountOf(amount, "warmth") * 100.0);
    pushSlider(stages, "IncrementalTint", amountOf(amount, "tint") * 100.0);
    pushSlider(stages, "Vibrance", amountOf(amount, "vibrance") * 100.0);
    pushSlider(stages, "Saturation", amountOf(amount, "saturation") * 100.0);
    if (cal && !cal->empty()) {
        const size_t n = std::min(cal->size(), static_cast<size_t>(7));
        for (size_t i = 0; i < n; ++i) pushSlider(stages, kCalKeys[i], (*cal)[i]);
    }
    for (Stage &stage : hslStages(hsl, scale))
        if (stage.value != 0.0) stages.push_back(std::move(stage));
    pushSlider(stages, "Exposure2012", amountOf(amount, "exposure") * 5.0);
    return stages;
}

std::vector<Stage> toneStages(const std::map<std::string, double> &amount, const std::vector<int> *para, double *key, double *highlights) {
    std::vector<Stage> stages;
    const double pivot = contrastPivot(key);
    const double contrast = round(amountOf(amount, "contrast") * 100.0, 2);
    if (contrast != 0.0) {
        Stage stage;
        stage.key = "Contrast2012";
        stage.value = contrast;
        if (pivot != 0.0) {
            stage.hasTag = true;
            stage.tag = "pivot";
            stage.tagN = pivot;
        }
        stages.push_back(stage);
    }
    const double whites = round(amountOf(amount, "whites") * 100.0, 2);
    if (whites != 0.0) {
        Stage stage;
        stage.key = "Whites2012";
        stage.value = whites;
        const double reach = whites > 0.0 ? whitesReach(highlights) : 1.0;
        if (reach != 1.0) {
            stage.hasTag = true;
            stage.tag = "reach";
            stage.tagN = reach;
        }
        stages.push_back(stage);
    }
    const double blacks = round(amountOf(amount, "blacks") * 100.0, 2);
    if (blacks != 0.0) {
        Stage stage;
        stage.key = "Blacks2012";
        stage.value = blacks;
        stages.push_back(stage);
    }
    if (para && !para->empty()) {
        if (para->size() < 7) throw std::runtime_error("NOT-PORTED: parametric row is not 4 sliders and 3 splits");
        const double splits[3] = {static_cast<double>((*para)[4]), static_cast<double>((*para)[5]), static_cast<double>((*para)[6])};
        for (int i = 0; i < 4; ++i) {
            const double value = round(static_cast<double>((*para)[i]), 2);
            if (value == 0.0) continue;
            Stage stage;
            stage.key = kParaKeys[i];
            stage.value = value;
            stage.hasSplits = true;
            stage.splits[0] = splits[0];
            stage.splits[1] = splits[1];
            stage.splits[2] = splits[2];
            stages.push_back(stage);
        }
    }
    return stages;
}

std::vector<Stage> colourStages(const std::map<std::string, double> &,
                                const std::vector<std::pair<std::string, std::vector<double>>> *regions, double blend,
                                double balance, bool hasWheels, double scale) {
    std::vector<Stage> stages;
    if (!hasWheels || !regions) return stages;
    for (const auto &item : *regions) {
        const char *name = gradeRegion(item.first);
        if (!name || item.second.empty()) continue;
        if (item.second.size() != 3) throw std::runtime_error("NOT-PORTED: colour wheel row is not hue, sat, lum");
        const auto &row = item.second;
        if (row[1] != 0.0) {
            const double shift = regionShift(item.first, balance * scale, blend);
            Stage stage;
            stage.kind = Stage::Kind::Grade;
            stage.key = "grade";
            stage.region = name;
            stage.hue = round(row[0], 2);
            stage.sat = round(row[1] * scale * regionGain(item.first, blend), 2);
            stage.shift = round(shift, 4);
            stages.push_back(stage);
        }
        if (row[2] != 0.0) {
            const char *lum = gradeLum(item.first);
            if (!lum) continue;
            Stage stage;
            stage.key = lum;
            stage.value = round(row[2] * scale, 2);
            if (stage.value != 0.0) stages.push_back(stage);
        }
    }
    return stages;
}

double pictureKey(const cv::Mat &srgb, double exposure) {
    const std::vector<float> luma = linearLuma(srgb);
    if (luma.empty()) return std::numeric_limits<double>::quiet_NaN() + exposure;
    const float bias = static_cast<float>(1.0 / 256.0);
    std::vector<float> logs(luma.size());
    for (size_t i = 0; i < luma.size(); ++i) logs[i] = std::log2(luma[i] + bias);
    return static_cast<double>(fpk::npy::meanF32(logs)) + exposure;
}

double pictureHighlights(const cv::Mat &srgb, double exposure) {
    const float pct = percentile98(linearLuma(srgb));
    const float prod = pct * static_cast<float>(std::pow(2.0, exposure));
    if (!(prod < 1.f)) return 1.0;
    return static_cast<double>(prod);
}

bool handles(const std::vector<Stage> &stages) {
    std::lock_guard<std::mutex> lock(gLock);
    const auto &response = loadLocked();
    if (!response) return false;
    for (const Stage &stage : stages) {
        if (stage.kind == Stage::Kind::Grade) {
            if (!response->grades.count(stage.region)) return false;
        } else if (stage.kind == Stage::Kind::Slider) {
            if (!response->sliders.count(stage.key)) return false;
        } else {
            return false;
        }
    }
    return true;
}

}  // namespace fpk::edit
