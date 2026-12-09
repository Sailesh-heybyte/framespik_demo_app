// grade.py apply_grade (line 112) and the helpers only that function owns.
// Stages live in the unit that ported them. This file calls them in the desktop order.
#pragma STDC FP_CONTRACT OFF

#include "grade.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "curves.h"
#include "edit_profiles.h"
#include "grade_engine.h"
#include "grade_geometry.h"
#include "grade_grain.h"
#include "grade_masks.h"
#include "grade_noise_lens.h"
#include "grade_output.h"
#include "grade_parse.h"
#include "local_detail.h"
#include "lr_response.h"
#include "pyjson.h"

namespace fpk::edit {

// local_ops.grain (local_misc.h). That header's CropBox and tuning() cannot sit
// in this file next to grade_geometry.h and local_ops.h. The pointer type is
// OpParams; nullptr is Python params=None. soften is the keyword at grade.py:174.
struct OpParams;
cv::Mat grain(const cv::Mat &rgb, double amount, double size, double roughness, double ratio, const OpParams *params,
              bool soften);

namespace {

const char *kSigned[] = {"warmth",        "tint",      "exposure", "contrast", "clarity",  "vibrance",
                         "saturation",    "highlightTone", "shadowTone", "highlights", "shadows", "whites",
                         "blacks",        "texture",   "dehaze",   "vignette"};
const char *kPositive[] = {"fade", "grain"};
const char *kControls[] = {"warmth",     "tint",         "exposure", "contrast", "clarity",  "vibrance",
                           "saturation", "highlightTone", "shadowTone", "highlights", "shadows", "whites",
                           "blacks",     "texture",      "dehaze",   "vignette", "fade",     "grain"};
const char *kCalKeys[] = {"calShadowTint", "calRedHue", "calRedSat", "calGreenHue", "calGreenSat", "calBlueHue", "calBlueSat"};
const char *kHsl[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};

bool signedControl(const std::string &name) {
    for (const char *item : kSigned)
        if (name == item) return true;
    return false;
}

bool hslName(const std::string &name) {
    for (const char *item : kHsl)
        if (name == item) return true;
    return false;
}

bool geometryOrSource(const std::string &key) {
    return key == "crop" || key == "orient" || key == "uncut" || key == "base";
}

int asInt(const PyInt &value) {
    const long long number = value.big ? static_cast<long long>(value.asFloat) : value.small;
    if (number > static_cast<long long>(std::numeric_limits<int>::max()) ||
        number < static_cast<long long>(std::numeric_limits<int>::min()))
        throw std::runtime_error("NOT-PORTED: a develop int does not fit in int");
    return static_cast<int>(number);
}

const DevelopValue *field(const DevelopValue &spec, const char *key) { return spec.find(key); }

std::vector<int> intList(const DevelopValue &node) {
    if (node.kind != DevelopValue::Kind::List) throw std::runtime_error("NOT-PORTED: develop list is not a list");
    std::vector<int> out;
    out.reserve(node.list.size());
    for (const DevelopValue &item : node.list) {
        if (item.kind != DevelopValue::Kind::Int) throw std::runtime_error("NOT-PORTED: develop list holds a non-int");
        out.push_back(asInt(item.integer));
    }
    return out;
}

template <size_t N>
std::optional<std::array<int, N>> intArray(const DevelopValue *node) {
    if (!node) return std::nullopt;
    const std::vector<int> values = intList(*node);
    if (values.size() != N) return std::nullopt;
    std::array<int, N> out{};
    for (size_t i = 0; i < N; ++i) out[i] = values[i];
    return out;
}

struct LookRef {
    std::string id;
    double amount = 100;
};

std::optional<LookRef> lookOf(const DevelopValue &spec) {
    const DevelopValue *look = field(spec, "look");
    // look[1] raises IndexError when the list is short, and _profile_layer turns that into None.
    if (!look || look->kind != DevelopValue::Kind::List || look->list.size() < 2) return std::nullopt;
    if (look->list[0].kind != DevelopValue::Kind::String || look->list[1].kind != DevelopValue::Kind::Int)
        return std::nullopt;
    LookRef out;
    out.id = look->list[0].text;
    out.amount = asInt(look->list[1].integer);
    return out;
}

struct WheelSpec {
    bool present = false;
    double blend = 50;
    double balance = 0;
    std::vector<std::pair<std::string, std::array<double, 3>>> regions;
};

WheelSpec wheelsOf(const DevelopValue *node) {
    WheelSpec out;
    if (!node || node->kind != DevelopValue::Kind::Object) return out;
    out.present = true;
    if (const DevelopValue *blend = node->find("blend")) {
        if (blend->kind == DevelopValue::Kind::Int) out.blend = asInt(blend->integer);
        else throw std::runtime_error("NOT-PORTED: wheel blend is not an int");
    }
    if (const DevelopValue *balance = node->find("balance")) {
        if (balance->kind == DevelopValue::Kind::Int) out.balance = asInt(balance->integer);
        else throw std::runtime_error("NOT-PORTED: wheel balance is not an int");
    }
    const DevelopValue *regions = node->find("regions");
    if (!regions) return out;
    if (regions->kind != DevelopValue::Kind::Object) throw std::runtime_error("NOT-PORTED: wheel regions are not a dict");
    for (const auto &item : regions->object) {
        if (item.second.kind != DevelopValue::Kind::List) continue;
        const std::vector<int> row = intList(item.second);
        if (row.size() != 3) throw std::runtime_error("NOT-PORTED: a wheel row is not hue, sat, lum");
        out.regions.push_back({item.first, {static_cast<double>(row[0]), static_cast<double>(row[1]), static_cast<double>(row[2])}});
    }
    return out;
}

std::vector<HslRow> hslOf(const DevelopValue *node) {
    std::vector<HslRow> rows;
    if (!node) return rows;
    if (node->kind != DevelopValue::Kind::Object) throw std::runtime_error("NOT-PORTED: hsl is not a dict");
    for (const auto &item : node->object) {
        const std::vector<int> row = intList(item.second);
        if (row.size() != 3) throw std::runtime_error("NOT-PORTED: an hsl row is not shift, sat, lum");
        rows.push_back({item.first, {static_cast<double>(row[0]), static_cast<double>(row[1]), static_cast<double>(row[2])}});
    }
    return rows;
}

std::optional<Masks> masksOf(const DevelopValue &spec) {
    const DevelopValue *node = field(spec, "masks");
    if (!node) return std::nullopt;
    if (node->kind != DevelopValue::Kind::Object) throw std::runtime_error("NOT-PORTED: masks is not a dict");
    Masks masks;
    const DevelopValue *amount = node->find("amount");
    if (!amount || amount->kind != DevelopValue::Kind::Int) throw std::runtime_error("NOT-PORTED: mask amount is not an int");
    masks.amount = asInt(amount->integer);
    const DevelopValue *rows = node->find("rows");
    if (!rows || rows->kind != DevelopValue::Kind::List) throw std::runtime_error("NOT-PORTED: mask rows are not a list");
    for (const DevelopValue &row : rows->list) masks.rows.push_back(intList(row));
    return masks;
}

GeometrySpec geometryOf(const DevelopValue &spec) {
    GeometrySpec out;
    out.orient = intArray<2>(field(spec, "orient"));
    out.crop = intArray<5>(field(spec, "crop"));
    out.persp = intArray<7>(field(spec, "persp"));
    out.fx = intArray<6>(field(spec, "fx"));
    const DevelopValue *uncut = field(spec, "uncut");
    out.uncut = uncut && uncut->kind == DevelopValue::Kind::Bool && uncut->boolean;
    return out;
}

bool onlyGeometry(const DevelopValue &spec) {
    if (spec.kind != DevelopValue::Kind::Object) return false;
    for (const auto &item : spec.object)
        if (!geometryOrSource(item.first)) return false;
    return true;
}

// np.asarray(image.convert('RGB'), dtype=np.float32) / 255.0. A float32 Mat is already that array.
cv::Mat rgbFloat(const cv::Mat &image) {
    if (image.dims != 2 || image.channels() != 3)
        throw std::runtime_error("NOT-PORTED: apply_grade image is not HxWx3");
    if (image.type() == CV_32FC3) return image;
    if (image.type() != CV_8UC3) throw std::runtime_error("NOT-PORTED: apply_grade image is not uint8 RGB");
    cv::Mat out(image.rows, image.cols, CV_32FC3);
    for (int y = 0; y < image.rows; ++y) {
        const cv::Vec3b *in = image.ptr<cv::Vec3b>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < image.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = static_cast<float>(in[x][c]) / 255.0f;
    }
    return out;
}

const fpk::editjson::Json *jsonField(const fpk::editjson::Json &object, const char *key) {
    if (object.type != fpk::editjson::Json::Type::Object) return nullptr;
    return object.find(key);
}

bool jsonNumber(const fpk::editjson::Json *node) {
    return node && node->type == fpk::editjson::Json::Type::Number && std::isfinite(node->n);
}

double jsonOr(const fpk::editjson::Json &object, const char *key, double fallback) {
    const fpk::editjson::Json *node = jsonField(object, key);
    if (!node) return fallback;
    if (!jsonNumber(node)) throw std::runtime_error(std::string("NOT-PORTED: profile field ") + key + " is not a number");
    return node->n;
}

struct ProfileExtra {
    std::map<std::string, double> sliders;
    std::map<std::string, std::vector<float>> tables;
    std::vector<HslRow> hsl;
    std::map<std::string, double> mixer;
    WheelSpec wheels;
    std::optional<std::vector<double>> cal;
    bool vignette = false;
    double vigAmount = 0;
    int vigMid = 50;
    int vigRound = 0;
    int vigFeather = 50;
    int vigHi = 0;
};

ProfileExtra noProfile() { return ProfileExtra(); }

// grade.py:438 _profile_settings. An empty panel is the _NO_PROFILE dict.
ProfileExtra profileSettings(const ProfileLayer *layer) {
    if (!layer || layer->panel.type != fpk::editjson::Json::Type::Object || layer->panel.o.empty()) return noProfile();
    const fpk::editjson::Json &panel = layer->panel;
    const double scale = layer->scale;
    ProfileExtra extra;
    for (const char *name : kControls) {
        if (std::string(name) == "vignette") continue;
        const fpk::editjson::Json *node = jsonField(panel, name);
        if (!jsonNumber(node)) continue;
        extra.sliders[name] = node->n * scale;
    }
    if (const fpk::editjson::Json *hsl = jsonField(panel, "hsl")) {
        if (hsl->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("NOT-PORTED: profile hsl is not a dict");
        for (const auto &item : hsl->o) {
            if (!hslName(item.first)) continue;
            if (item.second.type != fpk::editjson::Json::Type::Object)
                throw std::runtime_error("NOT-PORTED: a profile hsl row is not a dict");
            extra.hsl.push_back({item.first,
                                 {jsonOr(item.second, "hue", 0) * scale, jsonOr(item.second, "saturation", 0) * scale,
                                  jsonOr(item.second, "luminance", 0) * scale}});
        }
    }
    if (const fpk::editjson::Json *grading = jsonField(panel, "grading")) {
        if (grading->type != fpk::editjson::Json::Type::Object)
            throw std::runtime_error("NOT-PORTED: profile grading is not a dict");
        for (const auto &item : grading->o) {
            if (item.second.type != fpk::editjson::Json::Type::Object) continue;
            extra.wheels.regions.push_back({item.first,
                                            {jsonOr(item.second, "hue", 0), jsonOr(item.second, "sat", 0) * scale,
                                             jsonOr(item.second, "lum", 0) * scale}});
        }
        if (!extra.wheels.regions.empty()) {
            extra.wheels.present = true;
            extra.wheels.blend = jsonOr(*grading, "blending", 50);
            extra.wheels.balance = jsonOr(*grading, "balance", 0);
        }
    }
    std::map<std::string, CurvePoints> curves;
    if (const fpk::editjson::Json *curveNode = jsonField(panel, "curves")) {
        if (curveNode->type != fpk::editjson::Json::Type::Object)
            throw std::runtime_error("NOT-PORTED: profile curves are not a dict");
        for (const auto &channel : curveNode->o) {
            if (channel.second.type != fpk::editjson::Json::Type::Array)
                throw std::runtime_error("NOT-PORTED: a profile curve is not a list of points");
            CurvePoints points;
            for (const fpk::editjson::Json &point : channel.second.a) {
                if (point.type != fpk::editjson::Json::Type::Array || point.a.size() != 2 || !jsonNumber(&point.a[0]) ||
                    !jsonNumber(&point.a[1]))
                    throw std::runtime_error("NOT-PORTED: a profile curve point is not an x, y pair");
                const double x = point.a[0].n;
                const double y = point.a[1].n;
                points.emplace_back(x, x + (y - x) * scale);
            }
            curves.emplace(channel.first, std::move(points));
        }
    }
    const std::vector<int> *paraPtr = nullptr;
    std::vector<int> para;
    if (const fpk::editjson::Json *parametric = jsonField(panel, "parametric")) {
        if (parametric->type == fpk::editjson::Json::Type::Object && !parametric->o.empty()) {
            para.resize(7);
            para[0] = static_cast<int>(pyRound(jsonOr(*parametric, "shadows", 0) * scale));
            para[1] = static_cast<int>(pyRound(jsonOr(*parametric, "darks", 0) * scale));
            para[2] = static_cast<int>(pyRound(jsonOr(*parametric, "lights", 0) * scale));
            para[3] = static_cast<int>(pyRound(jsonOr(*parametric, "highlights", 0) * scale));
            para[4] = static_cast<int>(jsonOr(*parametric, "shadowSplit", 25));
            para[5] = static_cast<int>(jsonOr(*parametric, "midtoneSplit", 50));
            para[6] = static_cast<int>(jsonOr(*parametric, "highlightSplit", 75));
            paraPtr = &para;
        }
    }
    extra.tables = curveTables(curves, paraPtr);
    if (const fpk::editjson::Json *mixer = jsonField(panel, "grayMixer")) {
        if (mixer->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("NOT-PORTED: gray mixer is not a dict");
        for (const auto &item : mixer->o) {
            if (!jsonNumber(&item.second)) throw std::runtime_error("NOT-PORTED: a gray mixer value is not a number");
            extra.mixer[item.first] = item.second.n * scale;
        }
    }
    bool anyCal = false;
    for (const char *key : kCalKeys) {
        const fpk::editjson::Json *node = jsonField(panel, key);
        if (jsonNumber(node) && node->n != 0.0) anyCal = true;
    }
    if (anyCal) {
        extra.cal = std::vector<double>(7);
        for (int i = 0; i < 7; ++i) (*extra.cal)[static_cast<size_t>(i)] = jsonOr(panel, kCalKeys[i], 0) * scale;
    }
    const fpk::editjson::Json *vignette = jsonField(panel, "vignette");
    if (jsonNumber(vignette) && vignette->n != 0.0) {
        extra.vignette = true;
        extra.vigAmount = vignette->n * scale / 100.0;
        extra.vigMid = static_cast<int>(jsonOr(panel, "vignetteMid", 50));
        extra.vigRound = static_cast<int>(jsonOr(panel, "vignetteRound", 0));
        extra.vigFeather = static_cast<int>(jsonOr(panel, "vignetteFeather", 50));
        extra.vigHi = static_cast<int>(jsonOr(panel, "vignetteHighlights", 0));
    }
    return extra;
}

// grade.py:422. A failed profile load is None, the same as a missing look.
std::optional<ProfileLayer> profileFrom(const DevelopValue &spec) {
    const std::optional<LookRef> look = lookOf(spec);
    if (!look) return std::nullopt;
    try {
        return profileLayer(look->id, look->amount);
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

// grade.py:312. Every control is present. The fraction is value / 100 * strength.
std::map<std::string, double> amountsOf(const fpk::editjson::Json &values, const ProfileExtra &extra, double &scale) {
    const std::map<std::string, double> on = normalizeGrade(values);
    scale = on.at("strength") / 100.0;
    std::map<std::string, double> amount;
    for (const char *name : kControls) {
        const double floor = signedControl(name) ? -100.0 : 0.0;
        const double own = on.count(name) ? on.at(name) : 0.0;
        const auto profile = extra.sliders.find(name);
        const double added = profile == extra.sliders.end() ? 0.0 : profile->second;
        const double value = std::max(floor, std::min(100.0, own + added));
        amount[name] = value / 100.0 * scale;
    }
    return amount;
}

// grade.py:502. Empty profile returns own, which may be null. A row of zeros is dropped.
std::optional<std::vector<HslRow>> mergedRows(const std::vector<HslRow> &own, bool hasOwn, const std::vector<HslRow> &profile) {
    if (profile.empty()) {
        if (!hasOwn || own.empty()) return std::nullopt;
        return own;
    }
    std::vector<HslRow> rows = hasOwn ? own : std::vector<HslRow>{};
    for (const HslRow &item : profile) {
        std::array<double, 3> base{0, 0, 0};
        auto found = std::find_if(rows.begin(), rows.end(), [&](const HslRow &row) { return row.first == item.first; });
        if (found == rows.end()) {
            for (int i = 0; i < 3; ++i) base[static_cast<size_t>(i)] = std::max(-100.0, std::min(100.0, item.second[static_cast<size_t>(i)]));
            rows.push_back({item.first, base});
        } else {
            for (int i = 0; i < 3; ++i)
                found->second[static_cast<size_t>(i)] =
                    std::max(-100.0, std::min(100.0, found->second[static_cast<size_t>(i)] + item.second[static_cast<size_t>(i)]));
        }
    }
    std::vector<HslRow> kept;
    for (const HslRow &row : rows) {
        if (row.second[0] != 0.0 || row.second[1] != 0.0 || row.second[2] != 0.0) kept.push_back(row);
    }
    if (kept.empty()) return std::nullopt;
    return kept;
}

// grade.py:519. No profile list returns own, including None.
std::optional<std::vector<double>> mergedCalibration(const std::vector<int> *own, const std::vector<double> *profile) {
    if (!profile || profile->empty()) {
        if (!own) return std::nullopt;
        std::vector<double> out;
        out.reserve(own->size());
        for (int value : *own) out.push_back(value);
        return out;
    }
    if (profile->size() != 7) throw std::runtime_error("NOT-PORTED: profile calibration is not 7 numbers");
    if (own && own->size() != 7) throw std::runtime_error("NOT-PORTED: develop calibration is not 7 numbers");
    std::vector<double> out(7);
    for (int i = 0; i < 7; ++i) {
        const double base = own ? static_cast<double>((*own)[static_cast<size_t>(i)]) : 0.0;
        out[static_cast<size_t>(i)] = std::max(-100.0, std::min(100.0, base + (*profile)[static_cast<size_t>(i)]));
    }
    return out;
}

EngineWheels engineWheels(const WheelSpec &spec) {
    EngineWheels out;
    out.present = spec.present;
    out.blend = spec.blend;
    out.balance = spec.balance;
    for (const auto &region : spec.regions) {
        EngineWheel wheel;
        wheel.name = region.first;
        wheel.hue = region.second[0];
        wheel.sat = region.second[1];
        wheel.lum = region.second[2];
        out.regions.push_back(wheel);
    }
    return out;
}

MeasuredWheels measuredWheels(const WheelSpec &spec) {
    MeasuredWheels out;
    out.present = spec.present;
    out.blend = spec.blend;
    out.balance = spec.balance;
    out.regions = spec.regions;
    return out;
}

std::map<std::string, std::vector<double>> hslMap(const std::vector<HslRow> &rows) {
    std::map<std::string, std::vector<double>> out;
    for (const HslRow &row : rows) out[row.first] = {row.second[0], row.second[1], row.second[2]};
    return out;
}

std::vector<std::pair<std::string, std::vector<double>>> colourRegions(const WheelSpec &spec) {
    std::vector<std::pair<std::string, std::vector<double>>> out;
    for (const auto &region : spec.regions)
        out.push_back({region.first, {region.second[0], region.second[1], region.second[2]}});
    return out;
}

int fxOr(const std::optional<std::array<int, 6>> &fx, int index, int fallback) {
    if (!fx) return fallback;
    return (*fx)[static_cast<size_t>(index)];
}

using LocalDetailFn = cv::Mat (*)(const cv::Mat &, const std::vector<int> *, double, double);
using EngineDetailFn = cv::Mat (*)(const cv::Mat &, const std::vector<int> *, double);
using MeasuredGrainFn = cv::Mat (*)(const cv::Mat &, double, double, double, double, const OpParams *, bool);
using EngineGrainFn = cv::Mat (*)(const cv::Mat &, double, std::optional<int>, std::optional<int>);

}  // namespace

std::map<std::string, double> normalizeGrade(const fpk::editjson::Json &values) {
    std::map<std::string, double> clean;
    if (values.type != fpk::editjson::Json::Type::Object) {
        clean["strength"] = 100;
        return clean;
    }
    for (const char *name : kSigned) {
        const fpk::editjson::Json *node = values.find(name);
        if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) continue;
        double amount = std::string(name) == "exposure" ? pyRound(node->n, 2) : static_cast<double>(pyRoundInt(node->n));
        amount = std::max(-100.0, std::min(100.0, amount));
        if (amount) clean[name] = amount;
    }
    for (const char *name : kPositive) {
        const fpk::editjson::Json *node = values.find(name);
        if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) continue;
        double amount = static_cast<double>(pyRoundInt(node->n));
        amount = std::max(0.0, std::min(100.0, amount));
        if (amount) clean[name] = amount;
    }
    const fpk::editjson::Json *strength = values.find("strength");
    double s = 100;
    if (strength && strength->type == fpk::editjson::Json::Type::Number && std::isfinite(strength->n))
        s = static_cast<double>(pyRoundInt(strength->n));
    clean["strength"] = std::max(0.0, std::min(100.0, s));
    return clean;
}

bool gradeIsOff(const fpk::editjson::Json &values) {
    const auto on = normalizeGrade(values);
    if (!on.at("strength")) return true;
    for (const auto &item : on)
        if (item.first != "strength" && item.second) return false;
    return true;
}

cv::Mat applyGrade(const cv::Mat &rgbIn, const fpk::editjson::Json &values, const std::string &curveText,
                   const std::string &developText, int sourceEdge) {
    // grade.py:115-120. Parse, profile, tables, then the geometry-only return.
    const DevelopValue spec = parseDevelop(developText);
    const std::map<std::string, CurvePoints> curves = parseCurve(curveText);
    const std::optional<ProfileLayer> layer = profileFrom(spec);
    const std::vector<int> *para = nullptr;
    std::vector<int> paraValues;
    if (const DevelopValue *paraNode = field(spec, "para")) {
        paraValues = intList(*paraNode);
        para = &paraValues;
    }
    const std::map<std::string, std::vector<float>> tables = curveTables(curves, para);
    const GeometrySpec geometry = geometryOf(spec);
    if (gradeIsOff(values) && onlyGeometry(spec) && !layer && tables.empty()) return _geometryImage(rgbIn, geometry);

    const ProfileExtra extra = profileSettings(layer ? &*layer : nullptr);
    double scale = 1;
    std::map<std::string, double> amount = amountsOf(values, extra, scale);
    cv::Mat rgb = rgbFloat(rgbIn);

    const std::optional<Masks> masks = masksOf(spec);
    const std::optional<cv::Mat> arrived = peopleSource(rgb, masks ? &*masks : nullptr);
    const std::vector<int> *ownCal = nullptr;
    std::vector<int> calValues;
    if (const DevelopValue *calNode = field(spec, "cal")) {
        calValues = intList(*calNode);
        ownCal = &calValues;
    }
    const std::optional<std::vector<double>> cal = mergedCalibration(ownCal, extra.cal ? &*extra.cal : nullptr);
    const bool mono = field(spec, "mono") != nullptr || (layer && layer->monochrome);
    if (mono) {
        amount["saturation"] = 0.0;
        amount["vibrance"] = 0.0;
    }
    // grade.py:135. Black and white does not merge HSL; the mixer reads the colour first.
    std::optional<std::vector<HslRow>> hsl;
    if (!mono) hsl = mergedRows(hslOf(field(spec, "hsl")), field(spec, "hsl") != nullptr, extra.hsl);
    const std::map<std::string, std::vector<double>> hslForLight = hsl ? hslMap(*hsl) : std::map<std::string, std::vector<double>>{};

    const double stops = amount.at("exposure") * 5.0;
    const double key = pictureKey(rgb, stops);
    const double highlights = pictureHighlights(rgb, stops);
    const WheelSpec specWheels = wheelsOf(field(spec, "wheels"));
    const std::vector<std::pair<std::string, std::vector<double>>> wheelRows = colourRegions(specWheels);
    std::map<std::string, std::vector<double>> wheelMap;
    for (const auto &region : wheelRows) wheelMap[region.first] = region.second;

    bool measured = false;
    MeasuredGroups groups;
    // grade.py:361. No response means the engine path. Stages are built only then.
    if (load().present) {
        std::vector<double> scaledCal;
        const std::vector<double> *scaledPtr = nullptr;
        if (cal && !cal->empty()) {
            scaledCal.reserve(cal->size());
            for (double value : *cal) scaledCal.push_back(value * scale);
            scaledPtr = &scaledCal;
        }
        double keyCopy = key;
        double highCopy = highlights;
        const std::vector<Stage> light = lightStages(amount, scaledPtr, hsl ? &hslForLight : nullptr, scale);
        const std::vector<Stage> tone = toneStages(amount, para, &keyCopy, &highCopy);
        const std::vector<Stage> colour = colourStages(amount, specWheels.present ? &wheelRows : nullptr, specWheels.blend,
                                                       specWheels.balance, specWheels.present, scale);
        if (handles(light) && handles(tone) && handles(colour)) {
            measured = true;
            groups.light = groupTable("light", light);
            if (!groups.light) groups.light = compose(light);
            groups.tone = groupTable("tone", tone);
            if (!groups.tone) groups.tone = compose(tone);
            groups.colour = compose(colour);
            const std::vector<Stage> finish = finishIdentity(specWheels.present ? &wheelMap : nullptr, specWheels.blend,
                                                             specWheels.balance, specWheels.present, scale);
            groups.finish = groupTable("finish", finish, &curves);
            for (const Stage &stage : tone)
                if (stage.key.rfind("Parametric", 0) == 0) groups.parametric = true;
            groups.key = key;
        }
    }

    if (measured) {
        MeasuredLayer measuredLayer;
        if (layer) {
            if (layer->hasLook) measuredLayer.lookLut = layer->lookLut;
            if (layer->hasRgb) measuredLayer.rgbLut = layer->rgbLut;
        }
        MeasuredExtra measuredExtra;
        measuredExtra.tables = extra.tables;
        measuredExtra.mixer = extra.mixer;
        measuredExtra.wheels = measuredWheels(extra.wheels);
        MeasuredSpec measuredSpec;
        if (geometry.fx) measuredSpec.fx = std::vector<int>(geometry.fx->begin(), geometry.fx->end());
        if (geometry.crop) measuredSpec.crop = std::vector<int>(geometry.crop->begin(), geometry.crop->end());
        if (para) measuredSpec.para = paraValues;
        if (const DevelopValue *monoNode = field(spec, "mono")) measuredSpec.mono = intList(*monoNode);
        rgb = measuredDevelop(rgb, amount, groups, measuredLayer, measuredExtra, measuredSpec, curves, mono, scale);
    } else {
        const EngineLayer *engineLayer = nullptr;
        EngineLayer layerValue;
        if (layer) {
            if (layer->hasLook) layerValue.lookLut = layer->lookLut;
            if (layer->hasRgb) layerValue.rgbLut = layer->rgbLut;
            engineLayer = &layerValue;
        }
        EngineExtra engineExtra;
        engineExtra.tables = extra.tables;
        engineExtra.mixer = extra.mixer;
        engineExtra.wheels = engineWheels(extra.wheels);
        EngineSpec engineSpec;
        engineSpec.wheels = engineWheels(specWheels);
        if (const DevelopValue *monoNode = field(spec, "mono")) {
            engineSpec.mono = std::vector<double>();
            for (int value : intList(*monoNode)) engineSpec.mono->push_back(value);
        }
        const std::vector<double> *calPtr = cal ? &*cal : nullptr;
        const std::vector<HslRow> *hslPtr = hsl ? &*hsl : nullptr;
        rgb = engineDevelop(rgb, amount, engineLayer, engineExtra, engineSpec, tables, calPtr, hslPtr, mono, scale);
    }

    const double longEdge = static_cast<double>(std::max(rgbIn.cols, rgbIn.rows));
    const double detailScale = sourceEdge ? std::min(1.0, longEdge / static_cast<double>(sourceEdge)) : 1.0;
    const std::vector<int> *detailValues = nullptr;
    std::vector<int> detailList;
    if (const DevelopValue *detailNode = field(spec, "detail")) {
        detailList = intList(*detailNode);
        detailValues = &detailList;
    }
    const std::vector<int> *nrValues = nullptr;
    std::vector<int> nrList;
    if (const DevelopValue *nrNode = field(spec, "nr")) {
        nrList = intList(*nrNode);
        nrValues = &nrList;
    }
    const std::vector<int> *lensValues = nullptr;
    std::vector<int> lensList;
    if (const DevelopValue *lensNode = field(spec, "lens")) {
        lensList = intList(*lensNode);
        lensValues = &lensList;
    }
    const std::vector<int> *lensFx = nullptr;
    std::vector<int> lensFxList;
    if (const DevelopValue *lensFxNode = field(spec, "lensfx")) {
        lensFxList = intList(*lensFxNode);
        lensFx = &lensFxList;
    }

    cv::Mat beforeDetail;
    if (measured) {
        const double grainSize = fxOr(geometry.fx, 4, 25);
        const double grainAmount = amount.at("grain") * 100.0;
        rgb = guard(rgb, [&] { return grainSoften(rgb, grainAmount, grainSize, detailScale); });
        beforeDetail = rgb;
        const LocalDetailFn localDetail = static_cast<LocalDetailFn>(detail);
        rgb = guard(rgb, [&] { return localDetail(rgb, detailValues, scale, detailScale); });
    } else {
        beforeDetail = rgb;
        const EngineDetailFn engineDetail = static_cast<EngineDetailFn>(detail);
        rgb = guard(rgb, [&] { return engineDetail(rgb, detailValues, scale); });
    }
    rgb = guard(rgb, [&] { return noiseRefine(rgb, beforeDetail, nrValues, detailValues, scale); });
    rgb = guard(rgb, [&] { return lens(rgb, lensValues); });
    rgb = guard(rgb, [&] { return lensManual(rgb, lensFx); });
    const cv::Mat *source = arrived ? &*arrived : nullptr;
    rgb = guard(rgb, [&] { return localMasks(rgb, masks ? &*masks : nullptr, scale, source); });

    const GeometryOut shaped = _geometry(rgb, geometry);
    rgb = shaped.image;
    const CropBox *frame = shaped.frame ? &*shaped.frame : nullptr;
    if (extra.vignette)
        rgb = guard(rgb, [&] {
            return _vignette(rgb, extra.vigAmount, extra.vigMid, extra.vigRound, extra.vigFeather, extra.vigHi, frame);
        });
    if (!measured) {
        rgb = guard(rgb, [&] {
            return _vignette(rgb, amount.at("vignette"), fxOr(geometry.fx, 0, 50), fxOr(geometry.fx, 1, 0), fxOr(geometry.fx, 2, 50),
                             fxOr(geometry.fx, 3, 0), frame);
        });
    }
    if (measured) {
        const MeasuredGrainFn measuredGrain = static_cast<MeasuredGrainFn>(grain);
        const double grainSize = fxOr(geometry.fx, 4, 25);
        const double grainRough = fxOr(geometry.fx, 5, 50);
        rgb = guard(rgb, [&] { return measuredGrain(rgb, amount.at("grain") * 100.0, grainSize, grainRough, detailScale, nullptr, false); });
    } else {
        const EngineGrainFn engineGrain = static_cast<EngineGrainFn>(grain);
        const std::optional<int> grainSize = geometry.fx ? std::optional<int>((*geometry.fx)[4]) : std::nullopt;
        const std::optional<int> grainRough = geometry.fx ? std::optional<int>((*geometry.fx)[5]) : std::nullopt;
        rgb = guard(rgb, [&] { return engineGrain(rgb, amount.at("grain"), grainSize, grainRough); });
    }
    return gradeOutput(rgb);
}

}  // namespace fpk::edit
