#include "lr_response.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "edit_blob.h"
#include "json_dump.h"
#include "json_util.h"
#include "local_ops.h"
#include "npy.h"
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

std::mutex gLock;
bool gLoaded = false;
std::optional<Response> gResponse;
std::map<std::string, std::vector<float>> gPresets;
bool gPresetsLoaded = false;
std::vector<std::pair<std::string, BakedLut>> gCache;

double value2(double number) { return fpk::npy::pyRound(number, 2); }

const float *asF32(const BlobArray &array, size_t *count) {
    if (array.dtype == BlobDtype::F4) return blobF32(array, count);
    return nullptr;
}

std::vector<float> copyF32(const BlobArray *array) {
    if (!array) return {};
    size_t n = 0;
    if (array->dtype == BlobDtype::F4) {
        const float *p = blobF32(*array, &n);
        return p ? std::vector<float>(p, p + n) : std::vector<float>{};
    }
    if (array->dtype == BlobDtype::F8) {
        size_t c = 0;
        const double *p = blobF64(*array, &c);
        std::vector<float> out(c);
        for (size_t i = 0; i < c; ++i) out[i] = static_cast<float>(p[i]);
        return out;
    }
    if (array->dtype == BlobDtype::U2) {
        const size_t c = array->bytes.size() / 2;
        std::vector<float> out(c);
        for (size_t i = 0; i < c; ++i) {
            const uint16_t v = static_cast<uint16_t>(array->bytes[i * 2] | (array->bytes[i * 2 + 1] << 8));
            out[i] = static_cast<float>(v) / 65535.f;
        }
        return out;
    }
    return {};
}

double scalar(const BlobArray *array, double fallback) {
    if (!array || array->bytes.empty()) return fallback;
    if (array->dtype == BlobDtype::F8 && array->bytes.size() >= 8) {
        double v;
        std::memcpy(&v, array->bytes.data(), 8);
        return v;
    }
    if (array->dtype == BlobDtype::F4 && array->bytes.size() >= 4) {
        float v;
        std::memcpy(&v, array->bytes.data(), 4);
        return v;
    }
    if (array->dtype == BlobDtype::I4 && array->bytes.size() >= 4) {
        int32_t v;
        std::memcpy(&v, array->bytes.data(), 4);
        return v;
    }
    if (array->dtype == BlobDtype::I8 && array->bytes.size() >= 8) {
        int64_t v;
        std::memcpy(&v, array->bytes.data(), 8);
        return static_cast<double>(v);
    }
    return fallback;
}

std::string textOf(const BlobArray *array) {
    if (!array) return {};
    if (!array->strings.empty()) return array->strings[0];
    return blobUtf8(*array);
}

const Response *loadLocked() {
    if (gLoaded) return gResponse ? &*gResponse : nullptr;
    gLoaded = true;
    const BlobArray *quantA = blobFind("quant");
    const BlobArray *levelsA = blobFind("levels");
    if (!quantA || !levelsA) return nullptr;
    Response response;
    response.levels = static_cast<int>(scalar(levelsA, 0));
    const double quant = scalar(quantA, 1.0);
    if (const BlobArray *space = blobFind("space")) response.space = textOf(space);
    if (response.space.empty()) response.space = "srgb";
    std::vector<std::string> names = blobNames();
    for (const std::string &name : names) {
        if (name.rfind("slider/", 0) == 0 && name.size() > 16 && name.compare(name.size() - 8, 8, "/amounts") == 0) {
            const std::string key = name.substr(7, name.size() - 7 - 8);
            Slider slider;
            slider.amounts = copyF32(blobFind(name));
            slider.deltas = copyF32(blobFind("slider/" + key + "/deltas"));
            if (quant) {
                for (float &v : slider.deltas) v = static_cast<float>(v / quant);
            }
            slider.levels = response.levels;
            if (!slider.amounts.empty() && !slider.deltas.empty()) response.sliders.emplace(key, std::move(slider));
        } else if (name.rfind("grade/", 0) == 0 && name.size() > 12 && name.compare(name.size() - 5, 5, "/hues") == 0) {
            const std::string key = name.substr(6, name.size() - 6 - 5);
            GradeCube grade;
            grade.hues = copyF32(blobFind(name));
            grade.sats = copyF32(blobFind("grade/" + key + "/sats"));
            grade.deltas = copyF32(blobFind("grade/" + key + "/deltas"));
            if (quant) {
                for (float &v : grade.deltas) v = static_cast<float>(v / quant);
            }
            grade.levels = response.levels;
            if (!grade.hues.empty() && !grade.sats.empty() && !grade.deltas.empty())
                response.grades.emplace(key, std::move(grade));
        }
    }
    if (response.sliders.empty() && response.grades.empty()) return nullptr;
    gResponse = std::move(response);
    return &*gResponse;
}

const std::map<std::string, std::vector<float>> &presetTables() {
    if (!gPresetsLoaded) {
        gPresetsLoaded = true;
        const BlobArray *keys = blobFind("keys");
        if (keys) {
            for (size_t i = 0; i < keys->strings.size(); ++i) {
                std::vector<float> table = copyF32(blobFind("table/" + std::to_string(i)));
                if (!table.empty()) gPresets.emplace(keys->strings[i], std::move(table));
            }
        }
    }
    return gPresets;
}

std::string pictureTag(const Stage &stage) {
    if (stage.hasTag && (stage.tag == "pivot" || stage.tag == "reach")) return stage.tag;
    return {};
}

bool truthy(double v) { return v != 0.0; }

std::string numJson(double v) { return pyFloat(v); }

std::string stageJson(const Stage &stage, bool plain) {
    using fpk::editjson::quote;
    if (stage.kind == Stage::Kind::Grade)
        return "[" + quote("grade") + ", " + quote(stage.region) + ", " + numJson(stage.hue) + ", " + numJson(stage.sat) + ", " +
               numJson(stage.shift) + "]";
    if (stage.kind == Stage::Kind::Wheel)
        return "[" + quote("wheel") + ", " + quote(stage.region) + ", " + numJson(stage.hue) + ", " + numJson(stage.sat) + ", " +
               numJson(stage.lum) + "]";
    if (stage.kind == Stage::Kind::Balance) return "[" + quote("balance") + ", " + numJson(stage.value) + "]";
    if (stage.kind == Stage::Kind::Blend) return "[" + quote("blend") + ", " + numJson(stage.value) + "]";
    std::string out = "[" + quote(stage.key) + ", " + numJson(stage.value);
    if (!plain && stage.hasTag) out += ", [" + quote(stage.tag) + ", " + numJson(stage.tagN) + "]";
    else if (stage.hasSplits)
        out += ", [" + numJson(stage.splits[0]) + ", " + numJson(stage.splits[1]) + ", " + numJson(stage.splits[2]) + "]";
    out += "]";
    return out;
}

std::string stagesJson(const std::vector<Stage> &stages, bool plain) {
    std::string out = "[";
    for (size_t i = 0; i < stages.size(); ++i) {
        if (i) out += ", ";
        out += stageJson(stages[i], plain);
    }
    out += "]";
    return out;
}

BakedLut asLut(const std::vector<float> &table, int levels) {
    BakedLut lut;
    lut.size = levels;
    lut.tiles = cv::Mat(levels, levels * levels, CV_32FC3);
    for (int g = 0; g < levels; ++g)
        for (int b = 0; b < levels; ++b)
            for (int r = 0; r < levels; ++r) {
                const size_t src = (static_cast<size_t>((r * levels + g) * levels + b)) * 3;
                lut.tiles.at<cv::Vec3f>(g, b * levels + r) = cv::Vec3f(table[src], table[src + 1], table[src + 2]);
            }
    return lut;
}

void sampleCube(const float *table, int levels, const float *points, int count, float *out) {
    const int last = levels - 1;
    const int cap = std::max(0, levels - 2);
    for (int i = 0; i < count; ++i) {
        int base[3];
        float frac[3];
        for (int c = 0; c < 3; ++c) {
            const float scaled = std::min(1.f, std::max(0.f, points[i * 3 + c])) * static_cast<float>(last);
            int b = static_cast<int>(std::floor(scaled));
            if (b > cap) b = cap;
            if (b < 0) b = 0;
            base[c] = b;
            frac[c] = scaled - static_cast<float>(b);
        }
        auto at = [&](int r, int g, int b, int c) {
            return table[(((static_cast<size_t>(r) * levels + g) * levels + b) * 3) + c];
        };
        for (int c = 0; c < 3; ++c) {
            const float c00 = at(base[0], base[1], base[2], c) * (1.f - frac[0]) + at(base[0] + 1, base[1], base[2], c) * frac[0];
            const float c01 = at(base[0], base[1], base[2] + 1, c) * (1.f - frac[0]) + at(base[0] + 1, base[1], base[2] + 1, c) * frac[0];
            const float c10 = at(base[0], base[1] + 1, base[2], c) * (1.f - frac[0]) + at(base[0] + 1, base[1] + 1, base[2], c) * frac[0];
            const float c11 = at(base[0], base[1] + 1, base[2] + 1, c) * (1.f - frac[0]) + at(base[0] + 1, base[1] + 1, base[2] + 1, c) * frac[0];
            const float c0 = c00 * (1.f - frac[1]) + c10 * frac[1];
            const float c1 = c01 * (1.f - frac[1]) + c11 * frac[1];
            out[i * 3 + c] = c0 * (1.f - frac[2]) + c1 * frac[2];
        }
    }
}

std::vector<float> grid(int levels) {
    std::vector<float> ramp(levels);
    for (int i = 0; i < levels; ++i) ramp[i] = levels == 1 ? 0.f : static_cast<float>(static_cast<double>(i) / (levels - 1));
    std::vector<float> points(static_cast<size_t>(levels) * levels * levels * 3);
    size_t at = 0;
    for (int r = 0; r < levels; ++r)
        for (int g = 0; g < levels; ++g)
            for (int b = 0; b < levels; ++b) {
                points[at++] = ramp[r];
                points[at++] = ramp[g];
                points[at++] = ramp[b];
            }
    return points;
}

const float *deltaAt(const Slider &slider, int index) {
    const size_t cell = static_cast<size_t>(slider.levels) * slider.levels * slider.levels * 3;
    return slider.deltas.data() + static_cast<size_t>(index) * cell;
}

std::vector<float> sliderDelta(const Slider &slider, double value) {
    if (!value || slider.amounts.empty() || slider.levels < 2) return {};
    std::vector<int> side;
    for (size_t i = 0; i < slider.amounts.size(); ++i) {
        if (value > 0 && slider.amounts[i] > 0) side.push_back(static_cast<int>(i));
        if (value < 0 && slider.amounts[i] < 0) side.push_back(static_cast<int>(i));
    }
    if (side.empty()) return {};
    std::stable_sort(side.begin(), side.end(), [&](int a, int b) { return std::fabs(slider.amounts[a]) < std::fabs(slider.amounts[b]); });
    const size_t cell = static_cast<size_t>(slider.levels) * slider.levels * slider.levels * 3;
    double lowerAmount = 0;
    const float *lower = nullptr;
    for (int index : side) {
        const float *delta = deltaAt(slider, index);
        const double amount = slider.amounts[index];
        if (std::fabs(value) <= std::fabs(amount)) {
            const double t = (value - lowerAmount) / (amount - lowerAmount);
            std::vector<float> out(cell);
            if (!lower) {
                for (size_t i = 0; i < cell; ++i) out[i] = static_cast<float>(delta[i] * t);
            } else {
                for (size_t i = 0; i < cell; ++i) out[i] = static_cast<float>(lower[i] + (delta[i] - lower[i]) * t);
            }
            return out;
        }
        lowerAmount = amount;
        lower = delta;
    }
    return lower ? std::vector<float>(lower, lower + cell) : std::vector<float>{};
}

std::vector<float> gradeDelta(const GradeCube &grade, double hue, double sat) {
    if (sat <= 0 || grade.hues.empty() || grade.sats.empty() || grade.levels < 2) return {};
    hue = std::fmod(hue, 360.0);
    if (hue < 0) hue += 360.0;
    const int nHue = static_cast<int>(grade.hues.size());
    int upper = 0;
    while (upper < nHue && grade.hues[upper] <= hue) ++upper;
    upper %= nHue;
    const int lower = (upper - 1 + nHue) % nHue;
    double span = std::fmod(grade.hues[upper] - grade.hues[lower], 360.0);
    if (span < 0) span += 360.0;
    if (span == 0) span = 360.0;
    double from = std::fmod(hue - grade.hues[lower], 360.0);
    if (from < 0) from += 360.0;
    const double t = from / span;
    const int L = grade.levels;
    const size_t cell = static_cast<size_t>(L) * L * L * 3;
    const int nSat = static_cast<int>(grade.sats.size());
    auto atSat = [&](int satIndex, std::vector<float> &out) {
        const float *a = grade.deltas.data() + (static_cast<size_t>(satIndex) * nHue + lower) * cell;
        const float *b = grade.deltas.data() + (static_cast<size_t>(satIndex) * nHue + upper) * cell;
        out.resize(cell);
        for (size_t i = 0; i < cell; ++i) out[i] = static_cast<float>(a[i] * (1.0 - t) + b[i] * t);
    };
    std::vector<float> lo, hi, out;
    if (sat <= grade.sats[0]) {
        atSat(0, out);
        const double w = sat / grade.sats[0];
        for (float &v : out) v = static_cast<float>(v * w);
        return out;
    }
    for (int index = 1; index < nSat; ++index) {
        if (sat <= grade.sats[index]) {
            atSat(index - 1, lo);
            atSat(index, hi);
            const double w = (sat - grade.sats[index - 1]) / (grade.sats[index] - grade.sats[index - 1]);
            out.resize(cell);
            for (size_t i = 0; i < cell; ++i) out[i] = static_cast<float>(lo[i] * (1.0 - w) + hi[i] * w);
            return out;
        }
    }
    atSat(nSat - 1, out);
    return out;
}

float tableTone(double percent, const std::string &space) {
    cv::Mat encoded(1, 1, CV_32F, cv::Scalar(static_cast<float>(percent / 100.0)));
    cv::Mat linear = decodeSpace(encoded, SRGB);
    cv::Mat back = encodeSpace(linear, space);
    return back.at<float>(0, 0);
}

struct Read {
    enum class Kind { None, Gamma, Stretch };
    Kind kind = Kind::None;
    double gamma = 1;
    double user[5]{};
    double measured[5]{};
};

Read splitRead(const double *splits, const std::string &space) {
    Read read;
    if (splits[0] == kDefaultSplits[0] && splits[1] == kDefaultSplits[1] && splits[2] == kDefaultSplits[2]) return read;
    read.kind = Read::Kind::Stretch;
    read.user[0] = 0;
    read.measured[0] = 0;
    for (int i = 0; i < 3; ++i) {
        read.user[i + 1] = tableTone(splits[i], space);
        read.measured[i + 1] = tableTone(kDefaultSplits[i], space);
    }
    read.user[4] = 1;
    read.measured[4] = 1;
    return read;
}

void applyRead(std::vector<float> &points, const Read &read) {
    if (read.kind == Read::Kind::None) return;
    if (read.kind == Read::Kind::Gamma) {
        for (float &v : points) v = std::pow(std::min(1.f, std::max(0.f, v)), static_cast<float>(read.gamma));
        return;
    }
    for (float &v : points) {
        const double x = v;
        double y = read.measured[0];
        if (x <= read.user[0]) y = read.measured[0];
        else if (x >= read.user[4]) y = read.measured[4];
        else {
            int j = 0;
            while (j + 1 < 5 && read.user[j + 1] <= x) ++j;
            const double span = read.user[j + 1] - read.user[j];
            const double t = span == 0 ? 0 : (x - read.user[j]) / span;
            y = read.measured[j] + (read.measured[j + 1] - read.measured[j]) * t;
        }
        v = static_cast<float>(y);
    }
}

struct StepDelta {
    std::vector<float> delta;
    Read read;
};

std::string together(const std::string &key) {
    for (const char *cal : kCalKeys)
        if (key == cal) return "calibration";
    for (const char *kind : kHslKinds)
        for (const char *band : kHslBands) {
            const std::string name = std::string(kind) + "Adjustment" + band;
            if (key == name) return "hsl";
        }
    return {};
}

BakedLut *cacheGet(const std::string &key) {
    for (auto &item : gCache)
        if (item.first == key) return &item.second;
    return nullptr;
}

void cachePut(const std::string &key, BakedLut lut) {
    gCache.insert(gCache.begin(), {key, std::move(lut)});
    if (static_cast<int>(gCache.size()) > kCache) gCache.pop_back();
}

}  // namespace

ResponseView responseView() {
    std::lock_guard<std::mutex> lock(gLock);
    const Response *response = loadLocked();
    ResponseView view;
    if (!response) return view;
    view.present = true;
    view.space = response->space;
    view.levels = response->levels;
    return view;
}

const std::string &responseSpace() {
    static const std::string kSrgb = "srgb";
    std::lock_guard<std::mutex> lock(gLock);
    const Response *response = loadLocked();
    return response ? response->space : kSrgb;
}

void forgetResponse() {
    std::lock_guard<std::mutex> lock(gLock);
    gLoaded = false;
    gResponse.reset();
    gPresets.clear();
    gPresetsLoaded = false;
    gCache.clear();
    forgetTuning();
}

std::string groupKey(const std::string &group, const std::vector<Stage> &stages, const std::map<std::string, CurvePoints> *curves) {
    std::string shaped = "{}";
    if (curves && !curves->empty()) {
        std::vector<std::string> keys;
        for (const auto &item : *curves) {
            const bool identity = item.second.size() == 2 && item.second[0].first == 0.f && item.second[0].second == 0.f &&
                                  item.second[1].first == 1.f && item.second[1].second == 1.f;
            if (!identity) keys.push_back(item.first);
        }
        std::sort(keys.begin(), keys.end());
        shaped = "{";
        for (size_t i = 0; i < keys.size(); ++i) {
            if (i) shaped += ", ";
            shaped += fpk::editjson::quote(keys[i]) + ": [";
            const auto &points = curves->at(keys[i]);
            for (size_t p = 0; p < points.size(); ++p) {
                if (p) shaped += ", ";
                shaped += "[" + numJson(fpk::npy::pyRound(points[p].first, 4)) + ", " + numJson(fpk::npy::pyRound(points[p].second, 4)) + "]";
            }
            shaped += "]";
        }
        shaped += "}";
    }
    return "[" + fpk::editjson::quote(group) + ", " + stagesJson(stages, true) + ", " + shaped + "]";
}

std::vector<Stage> finishIdentity(const std::map<std::string, std::vector<double>> *regions, double blend, double balance, bool hasWheels,
                                  double scale) {
    std::vector<Stage> rows;
    if (!hasWheels || !regions) return rows;
    std::vector<std::string> names;
    for (const auto &item : *regions) names.push_back(item.first);
    std::sort(names.begin(), names.end());
    for (const std::string &region : names) {
        const auto &row = regions->at(region);
        if (row.size() < 3) continue;
        bool any = false;
        for (size_t i = 1; i < row.size(); ++i)
            if (row[i]) any = true;
        if (!any) continue;
        Stage stage;
        stage.kind = Stage::Kind::Wheel;
        stage.region = region;
        stage.hue = value2(row[0] * 1.0);
        stage.sat = value2(row[1] * scale);
        stage.lum = value2(row[2] * scale);
        rows.push_back(stage);
    }
    if (rows.empty()) return {};
    Stage bal;
    bal.kind = Stage::Kind::Balance;
    bal.value = value2(balance * scale);
    Stage blendStage;
    blendStage.kind = Stage::Kind::Blend;
    blendStage.value = value2(blend);
    rows.push_back(bal);
    rows.push_back(blendStage);
    return rows;
}

std::optional<BakedLut> groupTable(const std::string &group, const std::vector<Stage> &stages,
                                   const std::map<std::string, CurvePoints> *curves) {
    if (stages.empty() && (!curves || curves->empty())) return std::nullopt;
    const std::string key = groupKey(group, stages, curves);
    std::lock_guard<std::mutex> lock(gLock);
    const auto &tables = presetTables();
    auto found = tables.find(key);
    if (found == tables.end()) return std::nullopt;
    const Response *response = loadLocked();
    if (!response) return std::nullopt;
    std::vector<float> table = found->second;
    const int levels = response->levels;
    const Stage *pivot = nullptr;
    const Stage *reach = nullptr;
    for (const Stage &stage : stages) {
        if (!pivot && pictureTag(stage) == "pivot") pivot = &stage;
        if (!reach && pictureTag(stage) == "reach") reach = &stage;
    }
    std::string cacheKey = std::string("preset\x1e") + key;
    if (pivot) cacheKey += "\x1e" + stageJson(*pivot, false);
    if (reach) cacheKey += "\x1e" + stageJson(*reach, false);
    if (BakedLut *cached = cacheGet(cacheKey)) return *cached;
    auto pointsOf = [&](const std::vector<float> &cube) {
        return std::vector<float>(cube.begin(), cube.end());
    };
    if (pivot) {
        auto slider = response->sliders.find(pivot->key);
        if (slider != response->sliders.end()) {
            std::vector<float> delta = sliderDelta(slider->second, pivot->value);
            if (!delta.empty()) {
                std::vector<float> gridPoints = grid(levels);
                std::vector<float> shifted = gridPoints;
                Read read;
                read.kind = Read::Kind::Gamma;
                read.gamma = std::pow(2.0, -pivot->tagN);
                applyRead(shifted, read);
                std::vector<float> a(gridPoints.size()), b(gridPoints.size());
                sampleCube(delta.data(), levels, shifted.data(), static_cast<int>(shifted.size() / 3), a.data());
                sampleCube(delta.data(), levels, gridPoints.data(), static_cast<int>(gridPoints.size() / 3), b.data());
                for (size_t i = 0; i < table.size() && i < a.size(); ++i)
                    table[i] = std::min(1.f, std::max(0.f, table[i] + a[i] - b[i]));
            }
        }
    }
    if (reach) {
        auto slider = response->sliders.find(reach->key);
        if (slider != response->sliders.end()) {
            std::vector<float> full = sliderDelta(slider->second, reach->value);
            std::vector<float> share = sliderDelta(slider->second, reach->value * reach->tagN);
            if (!full.empty() && !share.empty()) {
                std::vector<float> gridPoints = grid(levels);
                std::vector<float> a(gridPoints.size()), b(gridPoints.size());
                sampleCube(share.data(), levels, gridPoints.data(), static_cast<int>(gridPoints.size() / 3), a.data());
                sampleCube(full.data(), levels, gridPoints.data(), static_cast<int>(gridPoints.size() / 3), b.data());
                for (size_t i = 0; i < table.size() && i < a.size(); ++i)
                    table[i] = std::min(1.f, std::max(0.f, table[i] + a[i] - b[i]));
            }
        }
    }
    (void)pointsOf;
    BakedLut lut = asLut(table, levels);
    cachePut(cacheKey, lut);
    return lut;
}

std::optional<BakedLut> compose(const std::vector<Stage> &stages) {
    std::lock_guard<std::mutex> lock(gLock);
    const Response *response = loadLocked();
    if (!response || stages.empty()) return std::nullopt;
    const std::string cacheKey = stagesJson(stages, false);
    if (BakedLut *cached = cacheGet(cacheKey)) return *cached;
    std::vector<std::vector<StepDelta>> steps;
    std::map<std::string, size_t> groups;
    for (const Stage &stage : stages) {
        StepDelta step;
        if (stage.kind == Stage::Kind::Grade) {
            auto grade = response->grades.find(stage.region);
            if (grade == response->grades.end()) continue;
            step.delta = gradeDelta(grade->second, stage.hue, stage.sat);
            if (step.delta.empty()) continue;
            if (stage.shift) {
                step.read.kind = Read::Kind::Gamma;
                step.read.gamma = std::pow(2.0, -stage.shift);
            }
        } else if (stage.kind == Stage::Kind::Slider) {
            double value = stage.value;
            if (pictureTag(stage) == "reach") value *= stage.tagN;
            auto slider = response->sliders.find(stage.key);
            if (slider == response->sliders.end()) continue;
            step.delta = sliderDelta(slider->second, value);
            if (step.delta.empty()) continue;
            if (pictureTag(stage) == "pivot") {
                step.read.kind = Read::Kind::Gamma;
                step.read.gamma = std::pow(2.0, -stage.tagN);
            } else if (stage.hasSplits && pictureTag(stage).empty()) {
                step.read = splitRead(stage.splits, response->space);
            }
        } else {
            continue;
        }
        const std::string group = stage.kind == Stage::Kind::Slider ? together(stage.key) : std::string();
        if (group.empty()) {
            steps.push_back({std::move(step)});
        } else {
            auto slot = groups.find(group);
            if (slot == groups.end()) {
                groups[group] = steps.size();
                steps.push_back({std::move(step)});
            } else {
                steps[slot->second].push_back(std::move(step));
            }
        }
    }
    if (steps.empty()) return std::nullopt;
    const int levels = response->levels;
    std::vector<float> points = grid(levels);
    const int count = static_cast<int>(points.size() / 3);
    for (const auto &step : steps) {
        std::vector<float> sum(points.size(), 0.f);
        for (const StepDelta &item : step) {
            std::vector<float> read = points;
            applyRead(read, item.read);
            std::vector<float> sampled(points.size());
            sampleCube(item.delta.data(), levels, read.data(), count, sampled.data());
            for (size_t i = 0; i < sum.size(); ++i) sum[i] += sampled[i];
        }
        for (size_t i = 0; i < points.size(); ++i) points[i] = std::min(1.f, std::max(0.f, points[i] + sum[i]));
    }
    BakedLut lut = asLut(points, levels);
    cachePut(cacheKey, lut);
    return lut;
}

std::vector<Stage> hslStages(const std::map<std::string, std::vector<double>> *hsl, double scale) {
    std::vector<Stage> stages;
    if (!hsl) return stages;
    for (const char *band : kHslBands) {
        std::string key = band;
        for (char &c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        auto row = hsl->find(key);
        if (row == hsl->end() || row->second.size() < 3) continue;
        for (int i = 0; i < 3; ++i) {
            if (!row->second[i]) continue;
            Stage stage;
            stage.kind = Stage::Kind::Slider;
            stage.key = std::string(kHslKinds[i]) + "Adjustment" + band;
            stage.value = value2(row->second[i] * scale);
            if (stage.value) stages.push_back(stage);
        }
    }
    return stages;
}

std::vector<Stage> lightStages(const std::map<std::string, double> &amount, const std::vector<double> *cal,
                               const std::map<std::string, std::vector<double>> *hsl, double scale) {
    auto get = [&](const char *name) {
        auto it = amount.find(name);
        return it == amount.end() ? 0.0 : it->second;
    };
    std::vector<Stage> stages;
    const std::pair<const char *, double> rows[] = {
        {"IncrementalTemperature", value2(get("warmth") * 100)},
        {"IncrementalTint", value2(get("tint") * 100)},
        {"Vibrance", value2(get("vibrance") * 100)},
        {"Saturation", value2(get("saturation") * 100)},
    };
    for (const auto &row : rows) {
        if (!row.second) continue;
        Stage stage;
        stage.key = row.first;
        stage.value = row.second;
        stages.push_back(stage);
    }
    if (cal) {
        for (size_t i = 0; i < cal->size() && i < 7; ++i) {
            const double v = value2((*cal)[i]);
            if (!v) continue;
            Stage stage;
            stage.key = kCalKeys[i];
            stage.value = v;
            stages.push_back(stage);
        }
    }
    for (Stage &stage : hslStages(hsl, scale)) stages.push_back(std::move(stage));
    const double exposure = value2(get("exposure") * 5.0);
    if (exposure) {
        Stage stage;
        stage.key = "Exposure2012";
        stage.value = exposure;
        stages.push_back(stage);
    }
    return stages;
}

namespace {

double whitesReach(double *highlights) {
    if (!highlights) return 1.0;
    const Tune &fitted = tuning().at("whites");
    const double reach = 1.0 - (*highlights - tuneNumber(fitted, "reach_from", 1)) * tuneNumber(fitted, "reach_per", 0);
    return fpk::npy::pyRound(std::min(1.0, std::max(tuneNumber(fitted, "reach_min", 0.4), reach)), 3);
}

double contrastPivot(double *key) {
    if (!key) return 0.0;
    const Tune &fitted = tuning().at("contrast");
    return fpk::npy::pyRound(tuneNumber(fitted, "pivot_shift", 0) + (*key - tuneNumber(fitted, "pivot_key", -2.5)) * tuneNumber(fitted, "pivot_per_stop", 0), 2);
}

}  // namespace

std::vector<Stage> toneStages(const std::map<std::string, double> &amount, const std::vector<int> *para, double *key, double *highlights) {
    auto get = [&](const char *name) {
        auto it = amount.find(name);
        return it == amount.end() ? 0.0 : it->second;
    };
    std::vector<Stage> stages;
    const double pivot = contrastPivot(key);
    const double contrast = value2(get("contrast") * 100);
    if (contrast) {
        Stage stage;
        stage.key = "Contrast2012";
        stage.value = contrast;
        if (pivot) {
            stage.hasTag = true;
            stage.tag = "pivot";
            stage.tagN = pivot;
        }
        stages.push_back(stage);
    }
    const double whites = value2(get("whites") * 100);
    if (whites) {
        Stage stage;
        stage.key = "Whites2012";
        stage.value = whites;
        const double reach = whites > 0 ? whitesReach(highlights) : 1.0;
        if (reach != 1.0) {
            stage.hasTag = true;
            stage.tag = "reach";
            stage.tagN = reach;
        }
        stages.push_back(stage);
    }
    const double blacks = value2(get("blacks") * 100);
    if (blacks) {
        Stage stage;
        stage.key = "Blacks2012";
        stage.value = blacks;
        stages.push_back(stage);
    }
    if (para && para->size() >= 7) {
        for (int i = 0; i < 4; ++i) {
            const double v = value2((*para)[i]);
            if (!v) continue;
            Stage stage;
            stage.key = kParaKeys[i];
            stage.value = v;
            stage.hasSplits = true;
            for (int s = 0; s < 3; ++s) stage.splits[s] = static_cast<double>((*para)[4 + s]);
            stages.push_back(stage);
        }
    }
    return stages;
}

namespace {

double regionShift(const std::string &region, double balance, double blend) {
    if (region != "shadows" && region != "highlights") return 0;
    const Tune &fitted = tuning().at("grading");
    double shift = 0;
    if (balance) shift = balance / 100.0 * tuneNumber(fitted, balance > 0 ? "balance_up" : "balance_down", 0);
    if (blend != 50.0) {
        const std::string side = region == "shadows" ? "shadow" : "highlight";
        const std::string direction = blend > 50.0 ? "up" : "down";
        shift += (blend - 50.0) / 50.0 * tuneNumber(fitted, "blend_" + side + "_" + direction, 0);
    }
    return shift;
}

double regionGain(const std::string &region, double blend) {
    if ((region != "shadows" && region != "highlights") || blend == 50.0) return 1;
    const Tune &fitted = tuning().at("grading");
    const std::string side = region == "shadows" ? "shadow" : "highlight";
    const std::string direction = blend > 50.0 ? "up" : "down";
    return std::max(0.0, 1.0 + std::fabs(blend - 50.0) / 50.0 * tuneNumber(fitted, "gain_" + side + "_" + direction, 0));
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

}  // namespace

std::vector<Stage> colourStages(const std::map<std::string, double> &,
                                const std::vector<std::pair<std::string, std::vector<double>>> *regions, double blend,
                                double balance, bool hasWheels, double scale) {
    std::vector<Stage> stages;
    if (!hasWheels || !regions) return stages;
    for (const auto &item : *regions) {
        const char *name = gradeRegion(item.first);
        if (!name || item.second.size() < 3) continue;
        const auto &row = item.second;
        if (row[1]) {
            const double shift = regionShift(item.first, balance * scale, blend);
            Stage stage;
            stage.kind = Stage::Kind::Grade;
            stage.key = "grade";
            stage.region = name;
            stage.hue = value2(row[0]);
            stage.sat = value2(row[1] * scale * regionGain(item.first, blend));
            stage.shift = fpk::npy::pyRound(shift, 4);
            stages.push_back(stage);
        }
        if (row[2]) {
            Stage stage;
            stage.key = gradeLum(item.first);
            stage.value = value2(row[2] * scale);
            if (stage.value) stages.push_back(stage);
        }
    }
    return stages;
}

namespace {

void luminanceSample(const cv::Mat &srgb, std::vector<float> &out) {
    for (int y = 0; y < srgb.rows; y += 8) {
        const cv::Vec3f *row = srgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < srgb.cols; x += 8) {
            float sample[3];
            for (int c = 0; c < 3; ++c) sample[c] = std::min(1.f, std::max(0.f, row[x][c]));
            float linear[3];
            for (int c = 0; c < 3; ++c)
                linear[c] = sample[c] <= 0.04045f ? sample[c] / 12.92f : std::pow((sample[c] + 0.055f) / 1.055f, 2.4f);
            out.push_back(linear[0] * 0.2126f + linear[1] * 0.7152f + linear[2] * 0.0722f);
        }
    }
}

}  // namespace

double pictureKey(const cv::Mat &srgb, double exposure) {
    std::vector<float> luma;
    luminanceSample(srgb, luma);
    if (luma.empty()) return exposure;
    std::vector<float> logs(luma.size());
    for (size_t i = 0; i < luma.size(); ++i) logs[i] = std::log2(luma[i] + 1.f / 256.f);
    return static_cast<double>(fpk::npy::meanF32(logs)) + exposure;
}

double pictureHighlights(const cv::Mat &srgb, double exposure) {
    std::vector<float> luma;
    luminanceSample(srgb, luma);
    if (luma.empty()) return 0.f;
    std::vector<double> wide(luma.begin(), luma.end());
    const double pct = fpk::npy::percentile(wide, 98.0);
    return static_cast<float>(std::min(1.0, pct * std::pow(2.0, static_cast<double>(exposure))));
}

bool handles(const std::vector<Stage> &stages) {
    std::lock_guard<std::mutex> lock(gLock);
    const Response *response = loadLocked();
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
