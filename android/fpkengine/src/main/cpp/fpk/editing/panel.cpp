#include "panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

#include "npy.h"

namespace fpk::edit {

namespace {

bool on(const fpk::editjson::Json &edit, const char *flag) {
    const auto *node = edit.find(flag);
    if (!node || node->type == fpk::editjson::Json::Type::Null) return true;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b;
    return true;
}

double number(const fpk::editjson::Json *node, double fallback = 0) {
    if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) return fallback;
    return node->n;
}

int clampInt(double value, int low = -100, int high = 100) {
    return static_cast<int>(std::max(low, std::min(high, static_cast<int>(fpk::npy::pyRoundInt(value)))));
}

const char *kHsl[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const char *kRegions[] = {"shadows", "midtones", "highlights", "global"};
const char *kCurves[] = {"luma", "red", "green", "blue"};
const char *kMask[] = {"saturation", "warmth", "tint", "contrast", "shadows", "highlights", "whites", "blacks", "texture",
                       "clarity", "dehaze", "sharpness", "noise"};

bool profileOn(const fpk::editjson::Json &edit) { return on(edit, "profileOn"); }

std::string profileId(const fpk::editjson::Json &edit) {
    if (!profileOn(edit)) return "color";
    const std::string id = edit.str("profile");
    return id.empty() ? "color" : id;
}

bool isMonochrome(const fpk::editjson::Json &edit) {
    if (!profileOn(edit)) return false;
    if (profileId(edit) == "monochrome") return true;
    const auto *flag = edit.find("monochrome");
    return flag && flag->type == fpk::editjson::Json::Type::Bool && flag->b;
}

void addSlider(std::map<std::string, double> &out, const std::string &key, double value) {
    const double total = (out.count(key) ? out[key] : 0) + value;
    if (key == "exposure") out[key] = fpk::npy::pyRound(std::max(-100.0, std::min(100.0, total)), 2);
    else out[key] = clampInt(total);
}

}  // namespace

std::string curvePayload(const fpk::editjson::Json &edit) {
    if (!on(edit, "curvesOn")) return {};
    const auto *curves = edit.find("curves");
    if (!curves || curves->type != fpk::editjson::Json::Type::Object) return {};
    std::vector<std::string> parts;
    for (const char *channel : kCurves) {
        const auto *points = curves->find(channel);
        if (!points || points->type != fpk::editjson::Json::Type::Array || points->a.size() < 2) continue;
        std::vector<std::pair<double, double>> clean;
        for (const auto &point : points->a) {
            if (point.type != fpk::editjson::Json::Type::Array || point.a.size() < 2) continue;
            clean.emplace_back(std::max(0.0, std::min(1.0, number(&point.a[0]))), std::max(0.0, std::min(1.0, number(&point.a[1]))));
        }
        if (clean.size() < 2) continue;
        bool straight = true;
        for (const auto &p : clean)
            if (std::fabs(p.second - p.first) > 0.004) straight = false;
        if (straight) continue;
        std::sort(clean.begin(), clean.end());
        std::ostringstream text;
        text << channel << ':';
        for (size_t i = 0; i < clean.size(); ++i) {
            if (i) text << ',';
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.4f,%.4f", clean[i].first, clean[i].second);
            text << buf;
        }
        parts.push_back(text.str());
    }
    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) joined += ';';
        joined += parts[i];
    }
    return joined;
}

std::string developPayload(const fpk::editjson::Json &edit, bool withCrop) {
    std::vector<std::string> parts;
    const std::string profile = profileId(edit);
    const bool baseKnown = profile == "color" || profile == "adobe-color" || profile == "standard" || profile == "adobe-standard" ||
                           profile == "embedded" || profile == "neutral" || profile == "portrait" || profile == "vivid" ||
                           profile == "landscape";
    if (!profileOn(edit) || !baseKnown) parts.push_back("base=color");
    else parts.push_back("base=" + profile);
    if (profile.size() == 32) {
        bool hex = true;
        for (char c : profile)
            if (!std::isxdigit(static_cast<unsigned char>(c))) hex = false;
        if (hex) {
            const int strength = edit.find("profileAmount") ? clampInt(number(edit.find("profileAmount"), 100), 0, 200) : 100;
            parts.push_back("look=" + profile + ":" + std::to_string(strength));
        }
    }
    if (isMonochrome(edit)) {
        const auto *mixer = on(edit, "hslOn") ? edit.find("grayMixer") : nullptr;
        std::string body = "mono=";
        for (int i = 0; i < 8; ++i) {
            if (i) body += ',';
            double value = 0;
            if (mixer && mixer->type == fpk::editjson::Json::Type::Object) value = number(mixer->find(kHsl[i]));
            body += std::to_string(clampInt(value));
        }
        parts.push_back(body);
    }
    if (on(edit, "curvesOn")) {
        const auto *parametric = edit.find("parametric");
        if (parametric && parametric->type == fpk::editjson::Json::Type::Object) {
            const char *keys[] = {"shadows", "darks", "lights", "highlights", "shadowSplit", "midtoneSplit", "highlightSplit"};
            const int defaults[] = {0, 0, 0, 0, 25, 50, 75};
            std::vector<int> values;
            for (int i = 0; i < 7; ++i) {
                const auto *node = parametric->find(keys[i]);
                const int low = i >= 4 ? 0 : -100;
                values.push_back(node ? clampInt(number(node, defaults[i]), low, 100) : defaults[i]);
            }
            if (values[0] || values[1] || values[2] || values[3]) {
                std::string body = "para=";
                for (int i = 0; i < 7; ++i) {
                    if (i) body += ',';
                    body += std::to_string(values[i]);
                }
                parts.push_back(body);
            }
        }
    }
    const auto *orientation = edit.find("orientation");
    if (orientation && orientation->type == fpk::editjson::Json::Type::Object) {
        int rotate = (static_cast<int>(fpk::npy::pyRoundInt(number(orientation->find("rotate")) / 90.0)) * 90) % 360;
        if (rotate < 0) rotate += 360;
        const int flip = number(orientation->find("flip")) ? 1 : 0;
        if (rotate || flip) parts.push_back("orient=" + std::to_string(rotate) + "," + std::to_string(flip));
    }
    if (on(edit, "hslOn") && !isMonochrome(edit)) {
        const auto *hsl = edit.find("hsl");
        std::string rows;
        for (const char *name : kHsl) {
            const auto *row = hsl && hsl->type == fpk::editjson::Json::Type::Object ? hsl->find(name) : nullptr;
            if (!row || row->type != fpk::editjson::Json::Type::Object) continue;
            const int hue = clampInt(number(row->find("hue")));
            const auto *satNode = row->find("saturation") ? row->find("saturation") : row->find("sat");
            const auto *lumNode = row->find("luminance") ? row->find("luminance") : row->find("lum");
            const int sat = clampInt(number(satNode));
            const int lum = clampInt(number(lumNode));
            if (!hue && !sat && !lum) continue;
            if (!rows.empty()) rows += ';';
            rows += std::string(name) + ":" + std::to_string(hue) + "," + std::to_string(sat) + "," + std::to_string(lum);
        }
        if (!rows.empty()) parts.push_back("hsl=" + rows);
    }
    if (on(edit, "gradingOn")) {
        const auto *grading = edit.find("grading");
        std::string rows;
        if (grading && grading->type == fpk::editjson::Json::Type::Object) {
            for (const char *name : kRegions) {
                const auto *row = grading->find(name);
                if (!row || row->type != fpk::editjson::Json::Type::Object) continue;
                const auto *flag = row->find("on");
                if (flag && flag->type == fpk::editjson::Json::Type::Bool && !flag->b) continue;
                const int hue = clampInt(number(row->find("hue")), 0, 360);
                const int sat = clampInt(number(row->find("sat")), 0, 100);
                const int lum = clampInt(number(row->find("lum")));
                if (!hue && !sat && !lum) continue;
                if (!rows.empty()) rows += ';';
                rows += std::string(name) + ":" + std::to_string(hue) + "," + std::to_string(sat) + "," + std::to_string(lum);
            }
            if (!rows.empty()) {
                const int blend = grading->find("blending") ? clampInt(number(grading->find("blending"), 50), 0, 100) : 50;
                rows += ";blend:" + std::to_string(blend) + ";balance:" + std::to_string(clampInt(number(grading->find("balance"))));
                parts.push_back("grade=" + rows);
            }
        }
    }
    if (on(edit, "detailOn") && (number(edit.find("sharpen")) || number(edit.find("noiseLuma")) || number(edit.find("noiseColor")))) {
        const int radius = edit.find("sharpenRadius") ? static_cast<int>(fpk::npy::pyRoundInt(number(edit.find("sharpenRadius"), 1) * 10)) : 10;
        const int detail = edit.find("sharpenDetail") ? clampInt(number(edit.find("sharpenDetail"), 25), 0, 100) : 25;
        parts.push_back("detail=" + std::to_string(clampInt(number(edit.find("sharpen")), 0, 150)) + "," + std::to_string(radius) + "," +
                        std::to_string(detail) + "," + std::to_string(clampInt(number(edit.find("sharpenMask")), 0, 100)) + "," +
                        std::to_string(clampInt(number(edit.find("noiseLuma")), 0, 100)) + "," +
                        std::to_string(clampInt(number(edit.find("noiseColor")), 0, 100)));
    }
    if (on(edit, "calibrationOn")) {
        const char *keys[] = {"calShadowTint", "calRedHue", "calRedSat", "calGreenHue", "calGreenSat", "calBlueHue", "calBlueSat"};
        std::string body;
        bool any = false;
        for (const char *key : keys) {
            const int value = clampInt(number(edit.find(key)));
            if (value) any = true;
            if (!body.empty()) body += ',';
            body += std::to_string(value);
        }
        if (any) parts.push_back("cal=" + body);
    }
    if (on(edit, "effectsOn") && (number(edit.find("vignette")) || number(edit.find("grain")) > 0)) {
        const int mid = edit.find("vignetteMid") ? clampInt(number(edit.find("vignetteMid"), 50), 0, 100) : 50;
        const int feather = edit.find("vignetteFeather") ? clampInt(number(edit.find("vignetteFeather"), 50), 0, 100) : 50;
        const int size = edit.find("grainSize") ? clampInt(number(edit.find("grainSize"), 25), 0, 100) : 25;
        const int rough = edit.find("grainRough") ? clampInt(number(edit.find("grainRough"), 50), 0, 100) : 50;
        parts.push_back("fx=" + std::to_string(mid) + "," + std::to_string(clampInt(number(edit.find("vignetteRound")))) + "," +
                        std::to_string(feather) + "," + std::to_string(clampInt(number(edit.find("vignetteHighlights")), 0, 100)) + "," +
                        std::to_string(size) + "," + std::to_string(rough));
    }
    if (on(edit, "lensOn") && (number(edit.find("lensCa")) || number(edit.find("lensProfile"))))
        parts.push_back(std::string("lens=") + (number(edit.find("lensCa")) ? "1" : "0") + "," + (number(edit.find("lensProfile")) ? "1" : "0"));
    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) joined += '|';
        joined += parts[i];
    }
    (void)withCrop;
    return joined;
}

EngineInputs panelToEngine(const fpk::editjson::Json &edit) {
    EngineInputs out;
    out.grade.type = fpk::editjson::Json::Type::Object;
    std::map<std::string, double> grade;
    grade["strength"] = std::max(0, clampInt(number(edit.find("strength"), 100), 0, 100));
    if (profileOn(edit) && profileId(edit) == "monochrome") {
        addSlider(grade, "saturation", -100);
        addSlider(grade, "contrast", 16);
    }
    const char *groups[][8] = {
        {"warmth", "tint", nullptr},
        {"exposure", "contrast", "highlights", "shadows", "whites", "blacks", nullptr},
        {"texture", "clarity", "dehaze", "vibrance", "saturation", nullptr},
    };
    const char *flags[] = {"wbOn", "lightOn", "presenceOn"};
    for (int g = 0; g < 3; ++g) {
        if (!on(edit, flags[g])) continue;
        for (int i = 0; groups[g][i]; ++i)
            if (number(edit.find(groups[g][i]))) addSlider(grade, groups[g][i], number(edit.find(groups[g][i])));
    }
    for (const char *key : {"fade", "highlightTone", "shadowTone"})
        if (number(edit.find(key))) addSlider(grade, key, number(edit.find(key)));
    if (on(edit, "effectsOn")) {
        if (number(edit.find("vignette"))) addSlider(grade, "vignette", number(edit.find("vignette")));
        if (number(edit.find("grain")) > 0) addSlider(grade, "grain", number(edit.find("grain")));
    }
    for (const auto &item : grade) {
        fpk::editjson::Json n;
        n.type = fpk::editjson::Json::Type::Number;
        n.n = item.second;
        out.grade.o.emplace_back(item.first, n);
    }
    out.curve = curvePayload(edit);
    out.develop = developPayload(edit, true);
    return out;
}

}  // namespace fpk::edit
