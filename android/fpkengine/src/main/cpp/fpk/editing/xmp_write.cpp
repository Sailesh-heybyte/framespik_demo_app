#include "xmp_write.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <regex>
#include <sstream>

#include "crs_settings.h"
#include "edit_profiles.h"
#include "exif_read.h"
#include "npy.h"
#include "raw_file.h"

namespace fpk::edit {

namespace {

std::string signedText(double value, int digits = 0) {
    const double number = fpk::npy::pyRound(value, digits);
    std::string body;
    if (digits) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.*f", digits, std::fabs(number));
        body = buf;
    } else body = std::to_string(std::abs(static_cast<long>(fpk::npy::pyRoundInt(number))));
    if (number > 0) return "+" + body;
    if (number < 0) return "-" + body;
    return digits ? body : "0";
}

double num(const fpk::editjson::Json *node, double fallback = 0) {
    if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) return fallback;
    return node->n;
}

bool groupOn(const fpk::editjson::Json &edit, const char *flag) {
    const auto *node = edit.find(flag);
    if (!node || node->type != fpk::editjson::Json::Type::Bool) return true;
    return node->b;
}

std::string curveText(const fpk::editjson::Json *points) {
    if (!points || points->type != fpk::editjson::Json::Type::Array) return "0, 0|255, 255";
    std::vector<std::pair<double, std::string>> rows;
    for (const auto &point : points->a) {
        if (point.type != fpk::editjson::Json::Type::Array || point.a.size() < 2) continue;
        const double x = std::max(0.0, std::min(1.0, num(&point.a[0])));
        const double y = std::max(0.0, std::min(1.0, num(&point.a[1])));
        const int xi = static_cast<int>(fpk::npy::pyRoundInt(x * 255));
        const int yi = static_cast<int>(fpk::npy::pyRoundInt(y * 255));
        rows.push_back({x, std::to_string(xi) + ", " + std::to_string(yi)});
    }
    std::sort(rows.begin(), rows.end());
    if (rows.size() < 2) return "0, 0|255, 255";
    std::string out;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (i) out += '|';
        out += rows[i].second;
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> developFields(const fpk::editjson::Json &edit, const std::string &photoPath) {
    std::vector<std::pair<std::string, std::string>> fields;
    if (edit.type != fpk::editjson::Json::Type::Object) return fields;
    auto put = [&](const std::string &key, const std::string &value) { fields.emplace_back(key, value); };
    put("Version", "15.4");
    put("ProcessVersion", "15.4");
    put("HasSettings", "True");
    const bool raw = img::isRawPath(photoPath);
    if (!raw) put("AlreadyApplied", "False");
    const bool light = groupOn(edit, "lightOn");
    const bool presence = groupOn(edit, "presenceOn");
    const bool wb = groupOn(edit, "wbOn");
    const bool effects = groupOn(edit, "effectsOn");
    const bool detail = groupOn(edit, "detailOn");
    const bool calibration = groupOn(edit, "calibrationOn");
    const bool lens = groupOn(edit, "lensOn");
    const bool transform = groupOn(edit, "transformOn");
    auto defOf = [](const std::string &key) {
        if (key == "sharpenDetail" || key == "grainSize") return 25;
        if (key == "vignetteMid" || key == "vignetteFeather" || key == "noiseLumaDetail" || key == "noiseColorDetail" ||
            key == "noiseColorSmooth" || key == "lensVignetteMid")
            return 50;
        if (key == "grainRough") return 50;
        if (key == "perspScale") return 100;
        return 0;
    };
    auto allowed = [&](const std::string &key) {
        if (key == "contrast" || key == "highlights" || key == "shadows" || key == "whites" || key == "blacks") return light;
        if (key == "texture" || key == "clarity" || key == "dehaze" || key == "vibrance" || key == "saturation") return presence;
        if (key == "warmth" || key == "tint") return wb;
        if (key == "vignette" || key == "vignetteRound" || key == "vignetteHighlights" || key == "grain") return effects;
        if (key == "sharpen" || key == "sharpenMask" || key == "noiseLuma" || key == "noiseColor" || key == "noiseLumaDetail" ||
            key == "noiseLumaContrast" || key == "noiseColorDetail" || key == "noiseColorSmooth")
            return detail;
        if (key == "lensVignette" || key == "lensVignetteMid" || key == "defringePurple" || key == "defringeGreen") return lens;
        if (key.rfind("persp", 0) == 0 && key != "perspRotate") return transform;
        if (key.rfind("cal", 0) == 0) return calibration;
        return true;
    };
    put("Exposure2012", signedText((light ? num(edit.find("exposure")) : 0.0) / 20.0, 2));
    for (const FieldName &field : kSliderFields) {
        const int fallback = defOf(field.panel);
        const auto *node = edit.find(field.panel);
        double amount = node ? num(node, fallback) : fallback;
        if (!allowed(field.panel)) amount = fallback;
        put(field.crs, signedText(amount));
    }
    put("PerspectiveRotate", signedText(std::max(-10.0, std::min(10.0, transform ? num(edit.find("perspRotate")) : 0.0)), 1));
    put("PerspectiveUpright", "0");
    put("DefringePurpleHueLo", "30");
    put("DefringePurpleHueHi", "70");
    put("DefringeGreenHueLo", "40");
    put("DefringeGreenHueHi", "60");
    const double radius = edit.find("sharpenRadius") ? num(edit.find("sharpenRadius"), 1) : 1;
    put("SharpenRadius", signedText(std::max(0.5, std::min(3.0, radius)), 1));
    std::string balance = wb ? edit.str("whiteBalance") : "asShot";
    if (balance.empty()) balance = "custom";
    const std::pair<const char *, const char *> wbMap[] = {{"asShot", "As Shot"}, {"auto", "Auto"}, {"daylight", "Daylight"},
                                                           {"cloudy", "Cloudy"}, {"shade", "Shade"}, {"tungsten", "Tungsten"},
                                                           {"fluorescent", "Fluorescent"}, {"flash", "Flash"}, {"custom", "Custom"}};
    std::string wbText = "Custom";
    for (const auto &row : wbMap)
        if (balance == row.first) wbText = row.second;
    put("WhiteBalance", wbText);
    if (raw) {
        const double warmth = wb ? num(edit.find("warmth")) : 0;
        const double tint = wb ? num(edit.find("tint")) : 0;
        if (warmth || tint || balance != "asShot") {
            // camera_raw.as_shot_white is the Adobe neutral. With no Adobe profile the desktop
            // uses the EXIF light source and tint 0, which is this branch.
            const int shotKelvin = img::lightSourceKelvin(photoPath);
            const double base = shotKelvin > 0 ? shotKelvin : 5500;
            const double mired = 1.0e6 / base - warmth * 2.5;
            const double kelvin = 1.0e6 / std::max(1.0e6 / 50000.0, std::min(1.0e6 / 2000.0, mired));
            put("Temperature", std::to_string(static_cast<long>(fpk::npy::pyRoundInt(kelvin))));
            const int lightroomTint = static_cast<int>(fpk::npy::pyRoundInt(std::max(-150.0, std::min(150.0, tint * 1.15))));
            put("Tint", signedText(lightroomTint));
            if (balance == "asShot") {
                for (auto &field : fields)
                    if (field.first == "WhiteBalance") field.second = "Custom";
            }
        }
    }
    const bool chose = edit.find("profile") || edit.find("monochrome");
    if (chose) {
        const bool onProfile = groupOn(edit, "profileOn");
        std::string profile = onProfile ? edit.str("profile") : "color";
        if (profile.empty()) profile = "color";
        if (raw) {
            put("CameraProfile", "Adobe Standard");
            const auto look = rawLook(profile);
            if (!look.first.empty()) {
                const double strength = std::max(0.0, std::min(200.0, onProfile ? num(edit.find("profileAmount"), 100) : 100));
                const auto block = lookXmp(profile, strength, true);
                put("Look", block.first);
            } else put("Look", "");
        } else {
            put("CameraProfile", "Embedded");
            put("Look", "");
        }
        const bool gray = onProfile && (profile == "monochrome" || (edit.find("monochrome") && edit.find("monochrome")->type == fpk::editjson::Json::Type::Bool &&
                                                                    edit.find("monochrome")->b));
        put("ConvertToGrayscale", gray ? "True" : "False");
        if (gray) {
            const auto *mixer = edit.find("grayMixer");
            for (int i = 0; i < 8; ++i) {
                double value = 0;
                if (mixer) value = num(mixer->find(kHslKeys[i]));
                put(std::string("GrayMixer") + kHslCrs[i], signedText(std::max(-100.0, std::min(100.0, value))));
            }
        }
    }
    const auto *hsl = groupOn(edit, "hslOn") ? edit.find("hsl") : nullptr;
    for (int i = 0; i < 8; ++i) {
        const auto *row = hsl && hsl->type == fpk::editjson::Json::Type::Object ? hsl->find(kHslKeys[i]) : nullptr;
        put(std::string("HueAdjustment") + kHslCrs[i], signedText(row ? num(row->find("hue")) : 0));
        const auto *sat = row ? (row->find("saturation") ? row->find("saturation") : row->find("sat")) : nullptr;
        const auto *lum = row ? (row->find("luminance") ? row->find("luminance") : row->find("lum")) : nullptr;
        put(std::string("SaturationAdjustment") + kHslCrs[i], signedText(num(sat)));
        put(std::string("LuminanceAdjustment") + kHslCrs[i], signedText(num(lum)));
    }
    const auto *grading = groupOn(edit, "gradingOn") ? edit.find("grading") : nullptr;
    const char *gradeHue[][3] = {{"SplitToningShadowHue", "SplitToningShadowSaturation", "ColorGradeShadowLum"},
                                 {"ColorGradeMidtoneHue", "ColorGradeMidtoneSat", "ColorGradeMidtoneLum"},
                                 {"SplitToningHighlightHue", "SplitToningHighlightSaturation", "ColorGradeHighlightLum"},
                                 {"ColorGradeGlobalHue", "ColorGradeGlobalSat", "ColorGradeGlobalLum"}};
    const char *gradeKeys[] = {"shadows", "midtones", "highlights", "global"};
    for (int i = 0; i < 4; ++i) {
        const auto *row = grading && grading->type == fpk::editjson::Json::Type::Object ? grading->find(gradeKeys[i]) : nullptr;
        const bool off = row && row->find("on") && row->find("on")->type == fpk::editjson::Json::Type::Bool && !row->find("on")->b;
        put(gradeHue[i][0], signedText(row && !off ? std::max(0.0, std::min(360.0, num(row->find("hue")))) : 0));
        put(gradeHue[i][1], signedText(row && !off ? std::max(0.0, std::min(100.0, num(row->find("sat")))) : 0));
        put(gradeHue[i][2], signedText(row && !off ? num(row->find("lum")) : 0));
    }
    put("ColorGradeBlending", signedText(grading && grading->find("blending") ? num(grading->find("blending"), 50) : 50));
    put("SplitToningBalance", signedText(grading ? num(grading->find("balance")) : 0));
    put("PostCropVignetteStyle", "1");
    put("AutoLateralCA", lens && num(edit.find("lensCa")) ? "1" : "0");
    put("LensProfileEnable", lens && num(edit.find("lensProfile")) ? "1" : "0");
    const auto *curves = groupOn(edit, "curvesOn") ? edit.find("curves") : nullptr;
    bool custom = false;
    for (int i = 0; i < 4; ++i) {
        const auto *points = curves && curves->type == fpk::editjson::Json::Type::Object ? curves->find(kCurveKeys[i]) : nullptr;
        const std::string text = curveText(points);
        put(kCurveCrs[i], text);
        if (text != "0, 0|255, 255") custom = true;
    }
    put("ToneCurveName2012", custom ? "Custom" : "Linear");
    const auto *parametric = groupOn(edit, "curvesOn") ? edit.find("parametric") : nullptr;
    const char *paraKeys[] = {"shadows", "darks", "lights", "highlights", "shadowSplit", "midtoneSplit", "highlightSplit"};
    const char *paraCrs[] = {"ParametricShadows", "ParametricDarks", "ParametricLights", "ParametricHighlights", "ParametricShadowSplit",
                             "ParametricMidtoneSplit", "ParametricHighlightSplit"};
    const int paraDef[] = {0, 0, 0, 0, 25, 50, 75};
    for (int i = 0; i < 7; ++i) {
        const auto *node = parametric && parametric->type == fpk::editjson::Json::Type::Object ? parametric->find(paraKeys[i]) : nullptr;
        put(paraCrs[i], signedText(node ? num(node, paraDef[i]) : paraDef[i]));
    }
    const auto *crop = groupOn(edit, "cropOn") ? edit.find("crop") : nullptr;
    double left = 0, top = 0, right = 1, bottom = 1, angle = 0;
    if (crop && crop->type == fpk::editjson::Json::Type::Object) {
        left = std::max(0.0, std::min(1.0, num(crop->find("left"))));
        top = std::max(0.0, std::min(1.0, num(crop->find("top"))));
        right = std::max(0.0, std::min(1.0, num(crop->find("right"), 1)));
        bottom = std::max(0.0, std::min(1.0, num(crop->find("bottom"), 1)));
        angle = std::max(-45.0, std::min(45.0, num(crop->find("angle"))));
    }
    if (right - left < 0.02 || bottom - top < 0.02) {
        left = 0;
        top = 0;
        right = 1;
        bottom = 1;
    }
    const bool hasCrop = angle || !(left == 0 && top == 0 && right == 1 && bottom == 1);
    put("HasCrop", hasCrop ? "True" : "False");
    auto f6 = [](double v) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.6f", v);
        return std::string(buf);
    };
    put("CropLeft", f6(left));
    put("CropTop", f6(top));
    put("CropRight", f6(right));
    put("CropBottom", f6(bottom));
    if (angle) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.2f", -angle);
        put("CropAngle", buf);
    } else put("CropAngle", "0");
    put("CropConstrainToWarp", "0");
    for (const auto &carried : {std::pair<const char *, const char *>{"fade", "EditFade"}, {"highlightTone", "EditHighlightTone"},
                                {"shadowTone", "EditShadowTone"}}) {
        const int amount = static_cast<int>(fpk::npy::pyRoundInt(num(edit.find(carried.first))));
        if (amount) put(std::string("framespik:") + carried.second, signedText(amount));
    }
    return fields;
}

std::string packet(const std::vector<std::string> &lines) {
    std::string body;
    for (const std::string &line : lines) body += "\n   " + line;
    return std::string("<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n") +
           "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"Framespik\">\n"
           " <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
           "  <rdf:Description rdf:about=\"\"\n"
           "    xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"\n"
           "    xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\"" +
           body +
           ">\n"
           "  </rdf:Description>\n"
           " </rdf:RDF>\n"
           "</x:xmpmeta>\n" +
           std::string(2048, ' ') + "\n<?xpacket end=\"w\"?>\n";
}

}  // namespace

std::string xmpPacket(const std::string &photoPath, const fpk::editjson::Json &edit) {
    const auto fields = developFields(edit, photoPath);
    std::string content = packet({});
    content = std::regex_replace(content, std::regex("(<rdf:Description\\b)"),
                                 "$1\n    xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\"", std::regex_constants::format_first_only);
    bool framespik = false;
    for (const auto &field : fields)
        if (field.first.rfind("framespik:", 0) == 0) framespik = true;
    if (framespik)
        content = std::regex_replace(content, std::regex("(<rdf:Description\\b)"),
                                     "$1\n    xmlns:framespik=\"https://framespik.com/ns/1.0/\"", std::regex_constants::format_first_only);
    std::smatch tag;
    if (!std::regex_search(content, tag, std::regex("<rdf:Description\\b[^>]*>", std::regex::icase))) return content;
    std::string open = tag.str();
    std::string rest = content.substr(tag.position() + tag.length());
    std::string elements;
    for (const auto &field : fields) {
        std::string prefix = "crs";
        std::string bare = field.first;
        const auto colon = field.first.rfind(':');
        if (colon != std::string::npos) {
            prefix = field.first.substr(0, colon);
            bare = field.first.substr(colon + 1);
        }
        if (bare == "Look" || bare == "MaskGroupBasedCorrections") {
            if (bare == "Look") elements += field.second;
            continue;
        }
        bool curve = false;
        for (const char *name : kCurveCrs)
            if (bare == name) curve = true;
        if (curve) {
            elements += "\n   <crs:" + bare + ">\n    <rdf:Seq>";
            std::stringstream stream(field.second);
            std::string pair;
            while (std::getline(stream, pair, '|')) elements += "\n     <rdf:li>" + pair + "</rdf:li>";
            elements += "\n    </rdf:Seq>\n   </crs:" + bare + ">";
            continue;
        }
        std::string safe = field.second;
        for (char &c : safe)
            if (c == '"' || c == '<' || c == '&') c = ' ';
        open.insert(open.size() - 1, "\n   " + prefix + ":" + bare + "=\"" + safe + "\"");
    }
    return content.substr(0, static_cast<size_t>(tag.position())) + open + elements + rest;
}

}  // namespace fpk::edit
