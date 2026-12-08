#include "edit_styles.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "npy.h"

namespace fpk::edit {

namespace {

std::string lower(std::string text) {
    for (char &c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

int clampStyle(const std::string &name, double value) {
    int low = -100, high = 100;
    if (name == "vignette") {
        low = -50;
        high = 0;
    } else if (name == "grain") {
        low = 0;
        high = 50;
    }
    return static_cast<int>(std::max(low, std::min(high, static_cast<int>(fpk::npy::pyRoundInt(std::max(static_cast<double>(low), std::min(static_cast<double>(high), value)))))));
}

}  // namespace

std::string normalizeStyle(const std::string &value) {
    const std::string text = lower(value);
    if (text == "b&w" || text == "blackwhite" || text == "black-and-white" || text == "mono" || text == "monochrome" || text == "bw")
        return "bw";
    return "natural";
}

fpk::editjson::Json applyStyle(const fpk::editjson::Json &panel, const std::string &style) {
    fpk::editjson::Json out = panel;
    if (out.type != fpk::editjson::Json::Type::Object) out.type = fpk::editjson::Json::Type::Object;
    if (normalizeStyle(style) != "bw") return out;
    auto setNum = [&](const std::string &key, double value) {
        for (auto &item : out.o)
            if (item.first == key) {
                item.second.type = fpk::editjson::Json::Type::Number;
                item.second.n = value;
                return;
            }
        fpk::editjson::Json n;
        n.type = fpk::editjson::Json::Type::Number;
        n.n = value;
        out.o.emplace_back(key, n);
    };
    auto get = [&](const char *key) {
        const auto *node = out.find(key);
        return node && node->type == fpk::editjson::Json::Type::Number ? node->n : 0.0;
    };
    setNum("contrast", clampStyle("contrast", get("contrast") + 12));
    setNum("clarity", clampStyle("clarity", get("clarity") + 8));
    setNum("grain", clampStyle("grain", get("grain") + 14));
    setNum("vignette", clampStyle("vignette", get("vignette") - 12));
    fpk::editjson::Json profile;
    profile.type = fpk::editjson::Json::Type::String;
    profile.s = "monochrome";
    bool saw = false;
    for (auto &item : out.o)
        if (item.first == "profile") {
            item.second = profile;
            saw = true;
        }
    if (!saw) out.o.emplace_back("profile", profile);
    fpk::editjson::Json flag;
    flag.type = fpk::editjson::Json::Type::Bool;
    flag.b = true;
    saw = false;
    for (auto &item : out.o)
        if (item.first == "profileOn") {
            item.second = flag;
            saw = true;
        }
    if (!saw) out.o.emplace_back("profileOn", flag);
    fpk::editjson::Json mixer;
    mixer.type = fpk::editjson::Json::Type::Object;
    const std::pair<const char *, int> bands[] = {{"red", 10}, {"orange", 18}, {"yellow", 8}, {"green", -10},
                                                  {"aqua", -12}, {"blue", -22}, {"purple", -6}, {"magenta", 4}};
    for (const auto &band : bands) {
        fpk::editjson::Json n;
        n.type = fpk::editjson::Json::Type::Number;
        n.n = band.second;
        mixer.o.emplace_back(band.first, n);
    }
    saw = false;
    for (auto &item : out.o)
        if (item.first == "grayMixer") {
            item.second = mixer;
            saw = true;
        }
    if (!saw) out.o.emplace_back("grayMixer", std::move(mixer));
    out.o.erase(std::remove_if(out.o.begin(), out.o.end(), [](const auto &item) { return item.first == "hsl"; }), out.o.end());
    setNum("vibrance", 0);
    setNum("saturation", 0);
    return out;
}

}  // namespace fpk::edit
