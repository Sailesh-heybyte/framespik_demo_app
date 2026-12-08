#include "grade.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <regex>
#include <sstream>

#include <opencv2/imgproc.hpp>

#include "curves.h"
#include "edit_profiles.h"
#include "local_ops.h"
#include "lr_response.h"
#include "npy.h"
#include "scene_map.h"
#include "subject_matte.h"
#include "working_space.h"

namespace fpk::edit {

namespace {

const char *kSigned[] = {"warmth", "tint", "exposure", "contrast", "clarity", "vibrance", "saturation", "highlightTone",
                         "shadowTone", "highlights", "shadows", "whites", "blacks", "texture", "dehaze", "vignette"};
const char *kPositive[] = {"fade", "grain"};
const char *kGray[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const char *kCalKeys[] = {"calShadowTint", "calRedHue", "calRedSat", "calGreenHue", "calGreenSat", "calBlueHue", "calBlueSat"};

struct TuneNum {
    const char *name;
    double value;
};
const TuneNum kTuning[] = {
    {"warmth_stops", 0.7}, {"tint_green_stops", 0.5}, {"tint_side_stops", 0.25}, {"exposure_knee", 0.3},
    {"contrast_power", 0.6}, {"contrast_flatten", 0.45}, {"highlights_down", 0.25}, {"highlights_up", 0.2},
    {"shadows_up", 0.9}, {"shadows_down", 0.5}, {"whites_up", 0.3}, {"whites_down", 0.22}, {"blacks_up", 0.16},
    {"blacks_down", 0.14}, {"saturation", 1.0}, {"vibrance", 0.8}, {"clarity", 1.6}, {"texture", 2.4},
    {"dehaze_spread", 0.55}, {"dehaze_colour", 0.35}, {"hsl_hue_degrees", 30.0}, {"hsl_luminance", 0.55},
    {"grade_tint", 0.45}, {"grade_luminance", 0.4}, {"vignette_dark", 0.85}, {"vignette_light", 0.7},
    {"gray_mixer_stops", 1.2},
};

double tuningOf(const char *name) {
    for (const TuneNum &row : kTuning)
        if (std::string(row.name) == name) return row.value;
    return 0;
}

double hslCenter(const std::string &band) {
    if (band == "red") return 0;
    if (band == "orange") return 30;
    if (band == "yellow") return 60;
    if (band == "green") return 120;
    if (band == "aqua") return 180;
    if (band == "blue") return 240;
    if (band == "purple") return 275;
    if (band == "magenta") return 315;
    return 0;
}

struct Wheels {
    std::vector<std::pair<std::string, std::array<double, 3>>> regions;
    double blend = 50;
    double balance = 0;
    bool on = false;
};

struct Masks {
    int amount = 0;
    std::vector<std::vector<int>> rows;
    bool on = false;
};

struct DevelopSpec {
    std::map<std::string, std::array<double, 3>> hsl;
    Wheels wheels;
    std::vector<int> detail, cal, fx, lens, crop, para, mono, orient, nr, lensfx, persp;
    bool hasDetail = false, hasCal = false, hasFx = false, hasLens = false, hasCrop = false, hasPara = false;
    bool hasMono = false, hasOrient = false, hasNr = false, hasLensfx = false, hasPersp = false;
    std::string look;
    int lookAmount = 100;
    bool hasLook = false;
    std::string base;
    bool uncut = false;
    Masks masks;
    std::vector<std::string> keys;
};

struct Extra {
    std::map<std::string, double> sliders;
    std::map<std::string, std::vector<float>> tables;
    std::map<std::string, std::vector<double>> hsl;
    std::map<std::string, double> mixer;
    Wheels wheels;
    std::vector<double> cal;
    bool hasCal = false;
    bool hasVignette = false;
    double vig = 0;
    int vigMid = 50, vigRound = 0, vigFeather = 50, vigHi = 0;
};

bool signedName(const std::string &name) {
    for (const char *item : kSigned)
        if (name == item) return true;
    return false;
}

bool knownControl(const std::string &name) { return signedName(name) || name == "fade" || name == "grain"; }

double numOr(const fpk::editjson::Json *node, double fallback = 0) {
    if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) return fallback;
    return node->n;
}

std::vector<int> intsOf(const std::string &text, int count) {
    std::vector<int> out;
    std::stringstream stream(text);
    std::string piece;
    while (std::getline(stream, piece, ',')) {
        try {
            size_t used = 0;
            const double v = std::stod(piece, &used);
            out.push_back(used ? static_cast<int>(fpk::npy::pyRoundInt(v)) : 0);
        } catch (...) {
            out.push_back(0);
        }
        if (static_cast<int>(out.size()) == count) return out;
    }
    return {};
}

bool anyOf(const std::vector<int> &v) {
    for (int x : v)
        if (x) return true;
    return false;
}

cv::Mat asFloat(const cv::Mat &rgb) {
    if (rgb.type() == CV_32FC3) return rgb;
    cv::Mat out;
    rgb.convertTo(out, CV_32FC3, 1.0 / 255.0);
    return out;
}

cv::Mat finishU8(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_8UC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3b *o = out.ptr<cv::Vec3b>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = in[x][c];
                if (!std::isfinite(v)) v = std::isinf(v) && v > 0 ? 1.f : 0.f;
                const float rounded = std::nearbyintf(v * 255.f);
                int byte = static_cast<int>(rounded);
                if (byte < 0) byte = 0;
                if (byte > 255) byte = 255;
                o[x][c] = static_cast<uint8_t>(byte);
            }
    }
    return out;
}

cv::Mat lumaOf(const cv::Mat &rgb) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = in[x][0] * 0.2126f + in[x][1] * 0.7152f + in[x][2] * 0.0722f;
    }
    return out;
}

cv::Mat clip01(cv::Mat m) {
    cv::min(m, 1.f, m);
    cv::max(m, 0.f, m);
    return m;
}

// Shape check only. A stage that throws is not caught: a numerical miss must not disappear.
cv::Mat kept(const cv::Mat &rgb, const cv::Mat &out) {
    if (out.rows != rgb.rows || out.cols != rgb.cols || out.type() != rgb.type()) return rgb;
    return out;
}

void hsvOf(const cv::Vec3f &p, float &hue, float &sat, float &val) {
    const float maxc = std::max(p[0], std::max(p[1], p[2]));
    const float minc = std::min(p[0], std::min(p[1], p[2]));
    const float delta = maxc - minc;
    const float safe = std::max(delta, 1e-6f);
    float h = 0;
    if (maxc == p[0]) h = std::fmod((p[1] - p[2]) / safe, 6.f);
    else if (maxc == p[1]) h = (p[2] - p[0]) / safe + 2.f;
    else h = (p[0] - p[1]) / safe + 4.f;
    if (h < 0) h += 6.f;
    hue = delta <= 1e-6f ? 0.f : std::fmod(h * 60.f, 360.f);
    if (hue < 0) hue += 360.f;
    sat = maxc <= 1e-6f ? 0.f : delta / std::max(maxc, 1e-6f);
    val = maxc;
}

cv::Vec3f hsvFrom(float hue, float sat, float val) {
    const float sectorPos = std::fmod(hue, 360.f) / 60.f;
    const float chroma = val * std::min(1.f, std::max(0.f, sat));
    const float cross = chroma * (1.f - std::fabs(std::fmod(sectorPos, 2.f) - 1.f));
    const float floor = val - chroma;
    const int sector = static_cast<int>(std::floor(sectorPos)) % 6;
    const float table[6][3] = {{chroma, cross, 0}, {cross, chroma, 0}, {0, chroma, cross},
                               {0, cross, chroma}, {cross, 0, chroma}, {chroma, 0, cross}};
    const int s = (sector + 6) % 6;
    return cv::Vec3f(table[s][0] + floor, table[s][1] + floor, table[s][2] + floor);
}

float bandWeight(float hue, float center) {
    float distance = std::fabs(hue - center);
    distance = std::min(distance, 360.f - distance);
    return std::min(1.f, std::max(0.f, 1.f - std::max(distance - 12.f, 0.f) / 38.f));
}

DevelopSpec parseDevelopText(const std::string &text) {
    DevelopSpec spec;
    if (text.empty()) return spec;
    const std::regex idRe("^[A-Za-z0-9-]{1,40}$");
    std::stringstream stream(text);
    std::string part;
    while (std::getline(stream, part, '|')) {
        const auto eq = part.find('=');
        if (eq == std::string::npos) continue;
        std::string name = part.substr(0, eq);
        while (!name.empty() && name.front() == ' ') name.erase(name.begin());
        const std::string body = part.substr(eq + 1);
        if (name.empty() || body.empty()) continue;
        if (name == "hsl") {
            std::stringstream rows(body);
            std::string piece;
            while (std::getline(rows, piece, ';')) {
                const auto colon = piece.find(':');
                if (colon == std::string::npos) continue;
                const std::string color = piece.substr(0, colon);
                if (!hslCenter(color) && color != "red") continue;
                const std::vector<int> vals = intsOf(piece.substr(colon + 1), 3);
                if (!vals.empty() && anyOf(vals)) {
                    spec.hsl[color] = {static_cast<double>(vals[0]), static_cast<double>(vals[1]), static_cast<double>(vals[2])};
                    spec.keys.push_back("hsl");
                }
            }
        } else if (name == "grade") {
            std::stringstream rows(body);
            std::string piece;
            while (std::getline(rows, piece, ';')) {
                const auto colon = piece.find(':');
                if (colon == std::string::npos) continue;
                const std::string key = piece.substr(0, colon);
                const std::vector<int> vals = intsOf(piece.substr(colon + 1), key == "blend" || key == "balance" ? 1 : 3);
                if ((key == "shadows" || key == "midtones" || key == "highlights" || key == "global") && vals.size() == 3 && anyOf(vals)) {
                    spec.wheels.regions.push_back({key, {static_cast<double>(vals[0]), static_cast<double>(vals[1]), static_cast<double>(vals[2])}});
                    spec.wheels.on = true;
                } else if (key == "blend" && !vals.empty()) spec.wheels.blend = vals[0];
                else if (key == "balance" && !vals.empty()) spec.wheels.balance = vals[0];
            }
            if (spec.wheels.on) spec.keys.push_back("wheels");
        } else if (name == "detail") {
            spec.detail = intsOf(body, 6);
            spec.hasDetail = spec.detail.size() == 6 && anyOf(spec.detail);
            if (spec.hasDetail) spec.keys.push_back("detail");
        } else if (name == "cal") {
            spec.cal = intsOf(body, 7);
            spec.hasCal = spec.cal.size() == 7 && anyOf(spec.cal);
            if (spec.hasCal) spec.keys.push_back("cal");
        } else if (name == "fx") {
            spec.fx = intsOf(body, 6);
            spec.hasFx = spec.fx.size() == 6;
            if (spec.hasFx) spec.keys.push_back("fx");
        } else if (name == "lens") {
            spec.lens = intsOf(body, 2);
            spec.hasLens = spec.lens.size() == 2 && anyOf(spec.lens);
            if (spec.hasLens) spec.keys.push_back("lens");
        } else if (name == "crop") {
            auto vals = intsOf(body, 5);
            if (vals.size() == 5) {
                int left = std::max(0, std::min(1000, vals[0]));
                int right = std::max(0, std::min(1000, vals[2]));
                int top = std::max(0, std::min(1000, vals[1]));
                int bottom = std::max(0, std::min(1000, vals[3]));
                if (left > right) std::swap(left, right);
                if (top > bottom) std::swap(top, bottom);
                const int angle = std::max(-4500, std::min(4500, vals[4]));
                const bool full = left == 0 && top == 0 && right == 1000 && bottom == 1000;
                if ((!full && right > left && bottom > top) || angle) {
                    spec.crop = {left, top, right, bottom, angle};
                    spec.hasCrop = true;
                    spec.keys.push_back("crop");
                }
            }
        } else if (name == "look") {
            const auto colon = body.find(':');
            std::string key = colon == std::string::npos ? body : body.substr(0, colon);
            while (!key.empty() && key.front() == ' ') key.erase(key.begin());
            while (!key.empty() && key.back() == ' ') key.pop_back();
            if (std::regex_match(key, idRe)) {
                const auto parsed = intsOf(colon == std::string::npos ? "100" : body.substr(colon + 1), 1);
                spec.look = key;
                spec.lookAmount = std::max(0, std::min(200, parsed.empty() ? 100 : parsed[0]));
                spec.hasLook = true;
                spec.keys.push_back("look");
            }
        } else if (name == "mono") {
            spec.mono = intsOf(body, 8);
            if (spec.mono.size() != 8) spec.mono.assign(8, 0);
            for (int &v : spec.mono) v = std::max(-100, std::min(100, v));
            spec.hasMono = true;
            spec.keys.push_back("mono");
        } else if (name == "para") {
            spec.para = intsOf(body, 7);
            spec.hasPara = spec.para.size() == 7 && (spec.para[0] || spec.para[1] || spec.para[2] || spec.para[3]);
            if (spec.hasPara) spec.keys.push_back("para");
        } else if (name == "orient") {
            auto vals = intsOf(body, 2);
            if (vals.size() == 2) {
                const int rotate = (static_cast<int>(fpk::npy::pyRoundInt(vals[0] / 90.0)) * 90) % 360;
                const int flip = vals[1] ? 1 : 0;
                if (rotate || flip) {
                    spec.orient = {rotate < 0 ? rotate + 360 : rotate, flip};
                    spec.hasOrient = true;
                    spec.keys.push_back("orient");
                }
            }
        } else if (name == "masks") {
            const auto semi = body.find(';');
            const std::string head = semi == std::string::npos ? body : body.substr(0, semi);
            const auto share = intsOf(head, 1);
            std::string tail = semi == std::string::npos ? std::string() : body.substr(semi + 1);
            std::stringstream rows(tail);
            std::string piece;
            while (std::getline(rows, piece, ';')) {
                const bool region = piece.rfind("3,", 0) == 0;
                std::vector<int> vals = intsOf(piece, region ? 22 : 21);
                if (vals.empty()) vals = intsOf(piece, region ? 15 : 14);
                if (vals.empty()) {
                    auto old = intsOf(piece, 9);
                    if (!old.empty()) {
                        vals = {0};
                        vals.insert(vals.end(), old.begin(), old.end());
                        vals.insert(vals.end(), 4, 0);
                    }
                }
                const int full = !vals.empty() && vals[0] == 3 ? 22 : 21;
                if (!vals.empty() && static_cast<int>(vals.size()) == full - 7) vals.insert(vals.end(), 7, 0);
                if (!vals.empty() && vals[0] == 3 && vals.size() == 22) {
                    bool any = false;
                    for (size_t i = 8; i < vals.size(); ++i)
                        if (vals[i]) any = true;
                    if (any) spec.masks.rows.push_back(vals);
                    continue;
                }
                if (vals.size() != 21) continue;
                bool any = false;
                for (size_t i = 7; i < vals.size(); ++i)
                    if (vals[i]) any = true;
                if (!any) continue;
                if ((vals[0] == 0 || vals[0] == 2) && !(vals[3] > vals[1] && vals[4] > vals[2])) continue;
                if (vals[0] == 1 && vals[1] == vals[3] && vals[2] == vals[4]) continue;
                spec.masks.rows.push_back(vals);
            }
            if (!spec.masks.rows.empty() && !share.empty() && share[0] > 0) {
                spec.masks.amount = std::max(0, std::min(200, share[0]));
                if (spec.masks.rows.size() > 8) spec.masks.rows.resize(8);
                spec.masks.on = true;
                spec.keys.push_back("masks");
            }
        } else if (name == "nr") {
            spec.nr = intsOf(body, 4);
            spec.hasNr = spec.nr.size() == 4 && spec.nr != std::vector<int>({50, 0, 50, 50});
            if (spec.hasNr) {
                for (int &v : spec.nr) v = std::max(0, std::min(100, v));
                spec.keys.push_back("nr");
            }
        } else if (name == "lensfx") {
            auto vals = intsOf(body, 4);
            if (vals.size() == 4 && (vals[0] || vals[2] || vals[3])) {
                spec.lensfx = {std::max(-100, std::min(100, vals[0])), std::max(0, std::min(100, vals[1])),
                               std::max(0, std::min(20, vals[2])), std::max(0, std::min(20, vals[3]))};
                spec.hasLensfx = true;
                spec.keys.push_back("lensfx");
            }
        } else if (name == "persp") {
            auto vals = intsOf(body, 7);
            if (vals.size() == 7 && (vals[0] || vals[1] || vals[2] || vals[3] || vals[4] != 100 || vals[5] || vals[6])) {
                spec.persp = {std::max(-100, std::min(100, vals[0])), std::max(-100, std::min(100, vals[1])),
                              std::max(-100, std::min(100, vals[2])), std::max(-100, std::min(100, vals[3])),
                              std::max(50, std::min(150, vals[4])), std::max(-100, std::min(100, vals[5])),
                              std::max(-100, std::min(100, vals[6]))};
                spec.hasPersp = true;
                spec.keys.push_back("persp");
            }
        } else if (name == "uncut") {
            spec.uncut = true;
            spec.keys.push_back("uncut");
        } else if (name == "base") {
            std::string id = body;
            while (!id.empty() && id.front() == ' ') id.erase(id.begin());
            while (!id.empty() && id.back() == ' ') id.pop_back();
            if (std::regex_match(id, idRe)) {
                spec.base = id;
                spec.keys.push_back("base");
            }
        }
    }
    if (!spec.hasCrop) spec.uncut = false;
    return spec;
}

cv::Mat balance(const cv::Mat &linear, double warmth, double tint) {
    if (!warmth && !tint) return linear;
    const double warm = tuningOf("warmth_stops"), green = tuningOf("tint_green_stops"), side = tuningOf("tint_side_stops");
    const float gains[3] = {static_cast<float>(std::pow(2.0, warmth * warm + tint * side)),
                            static_cast<float>(std::pow(2.0, -tint * green)),
                            static_cast<float>(std::pow(2.0, -warmth * warm + tint * side))};
    cv::Mat out = linear.clone();
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x)
            for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c] * gains[c]));
    }
    return out;
}

cv::Mat exposureOf(const cv::Mat &linear, double stops) {
    if (!stops) return linear;
    const float gain = static_cast<float>(std::pow(2.0, stops * 5.0));
    cv::Mat out = linear.clone();
    if (stops < 0) {
        for (int y = 0; y < out.rows; ++y) {
            cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < out.cols; ++x)
                for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c] * gain));
        }
        return out;
    }
    const float knee = static_cast<float>(1.0 - tuningOf("exposure_knee") * std::min(1.0, stops * 5.0));
    const float room = std::max(1.f - knee, 1e-3f);
    const float top = (gain - knee) / room;
    const float norm = top / (1.f + top);
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = p[x][c] * gain;
                if (v > knee) {
                    const float excess = (v - knee) / room;
                    p[x][c] = std::min(1.f, std::max(0.f, knee + room * (excess / (1.f + excess)) / norm));
                } else p[x][c] = std::min(1.f, std::max(0.f, v));
            }
    }
    return out;
}

float smooth(float edge0, float edge1, float value) {
    const float t = std::min(1.f, std::max(0.f, (value - edge0) / (edge1 - edge0)));
    return t * t * (3.f - 2.f * t);
}

cv::Mat gaussianWait(const cv::Mat &src, double sigma);

cv::Mat toneEngine(const cv::Mat &linear, double contrast, double highlights, double shadows, double whites, double blacks) {
    if (!(contrast || highlights || shadows || whites || blacks)) return linear;
    cv::Mat luma = lumaOf(linear);
    cv::max(luma, 0.f, luma);
    cv::Mat light;
    cv::pow(luma, 1.0 / 2.2, light);
    cv::Mat region = light;
    if (highlights || shadows) {
        const double sigma = std::max(2.0, std::min(light.rows, light.cols) * 0.02);
        cv::Mat blurred = gaussianWait(light, sigma);
        region = 0.5f * light + 0.5f * blurred;
    }
    cv::Mat target = light.clone();
    if (contrast > 0) {
        const float power = static_cast<float>(1.0 + contrast * tuningOf("contrast_power"));
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) {
                const float lifted = std::pow(t[x], power);
                t[x] = lifted / std::max(lifted + std::pow(1.f - t[x], power), 1e-6f);
            }
        }
    } else if (contrast < 0) {
        const float flatK = static_cast<float>(1.0 - tuningOf("contrast_flatten"));
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) {
                const float flat = 0.5f + (t[x] - 0.5f) * flatK;
                t[x] = t[x] + (flat - t[x]) * static_cast<float>(-contrast);
            }
        }
    }
    auto mulWeight = [&](const cv::Mat &weight, double gain) {
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            const float *w = weight.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) t[x] *= static_cast<float>(1.0 + gain * w[x]);
        }
    };
    if (highlights) {
        cv::Mat weight(light.size(), CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *r = region.ptr<float>(y);
            float *w = weight.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) w[x] = smooth(0.35f, 0.95f, r[x]);
        }
        mulWeight(weight, highlights * (highlights < 0 ? tuningOf("highlights_down") : tuningOf("highlights_up")));
    }
    if (shadows) {
        cv::Mat weight(light.size(), CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *r = region.ptr<float>(y);
            float *w = weight.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) w[x] = 1.f - smooth(0.f, 0.6f, r[x]);
        }
        mulWeight(weight, shadows * (shadows > 0 ? tuningOf("shadows_up") : tuningOf("shadows_down")));
    }
    if (whites) {
        cv::Mat weight(light.size(), CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *r = light.ptr<float>(y);
            float *w = weight.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) w[x] = smooth(0.4f, 1.f, r[x]);
        }
        mulWeight(weight, whites * (whites > 0 ? tuningOf("whites_up") : tuningOf("whites_down")));
    }
    if (blacks) {
        for (int y = 0; y < target.rows; ++y) {
            float *t = target.ptr<float>(y);
            const float *L = light.ptr<float>(y);
            for (int x = 0; x < target.cols; ++x) {
                const float weight = 1.f - smooth(0.f, 0.45f, L[x]);
                if (blacks > 0) t[x] = t[x] + static_cast<float>(blacks * tuningOf("blacks_up")) * weight * (1.f - t[x]);
                else t[x] = t[x] + static_cast<float>(blacks * tuningOf("blacks_down")) * weight;
            }
        }
    }
    cv::min(target, 1.f, target);
    cv::max(target, 0.f, target);
    cv::Mat newLuma;
    cv::pow(target, 2.2, newLuma);
    cv::Mat out(linear.size(), CV_32FC3);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        const float *L = luma.ptr<float>(y);
        const float *n = newLuma.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x) {
            const float ratio = n[x] / std::max(L[x], 1e-5f);
            const float mix = std::min(1.f, std::max(0.f, L[x] / 1e-3f));
            for (int c = 0; c < 3; ++c) {
                const float scaled = in[x][c] * ratio;
                const float added = in[x][c] + (n[x] - L[x]);
                o[x][c] = std::min(1.f, std::max(0.f, scaled * mix + added * (1.f - mix)));
            }
        }
    }
    return out;
}

cv::Mat gaussianWait(const cv::Mat &src, double sigma);

cv::Mat fadeOf(const cv::Mat &rgb, double amount) {
    if (amount <= 0) return rgb;
    const float floor = static_cast<float>(amount * 0.16);
    return floor + rgb * (1.f - floor);
}

cv::Mat clarityEngine(const cv::Mat &rgb, double amount) {
    if (!amount) return rgb;
    cv::Mat light = lumaOf(rgb);
    int radius = std::max(3, static_cast<int>(fpk::npy::pyRoundInt(std::min(light.rows, light.cols) * 0.01)) | 1);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(radius, radius), 0);
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float lifted = std::min(1.f, std::max(0.f, L[x] + (L[x] - s[x]) * static_cast<float>(amount * tuningOf("clarity"))));
            const float ratio = lifted / std::max(L[x], 1e-3f);
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] * ratio));
        }
    }
    return out;
}

cv::Mat colourOf(const cv::Mat &rgb, double vibrance, double saturation) {
    if (!vibrance && !saturation) return rgb;
    cv::Mat light = lumaOf(rgb);
    const float global = static_cast<float>(1.0 + saturation * (saturation < 0 ? 1.0 : tuningOf("saturation")));
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float factor = global;
            if (vibrance) {
                const float peak = std::max(in[x][0], std::max(in[x][1], std::max(in[x][2], 1e-3f)));
                const float already = (peak - std::min(in[x][0], std::min(in[x][1], in[x][2]))) / peak;
                factor *= static_cast<float>(1.0 + vibrance * tuningOf("vibrance") * (1.0 - already));
            }
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, L[x] + (in[x][c] - L[x]) * factor));
        }
    }
    return out;
}

cv::Mat textureEngine(const cv::Mat &rgb, double amount) {
    if (!amount) return rgb;
    cv::Mat light = lumaOf(rgb);
    cv::Mat soft;
    cv::GaussianBlur(light, soft, cv::Size(3, 3), 0);
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *s = soft.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float lifted = std::min(1.f, std::max(0.f, L[x] + (L[x] - s[x]) * static_cast<float>(amount * tuningOf("texture"))));
            const float ratio = lifted / std::max(L[x], 1e-3f);
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] * ratio));
        }
    }
    return out;
}

cv::Mat dehazeEngine(const cv::Mat &rgb, double amount) {
    if (!amount) return rgb;
    cv::Mat light = lumaOf(rgb);
    const float spread = static_cast<float>(1.0 + amount * tuningOf("dehaze_spread"));
    const float colour = static_cast<float>(1.0 + amount * tuningOf("dehaze_colour"));
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float base = (L[x] - 0.5f) * spread + 0.5f;
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, base + (in[x][c] - L[x]) * colour));
        }
    }
    return out;
}

cv::Mat splitTone(const cv::Mat &rgb, double highlights, double shadows) {
    if (!highlights && !shadows) return rgb;
    cv::Mat light = lumaOf(rgb);
    const cv::Vec3f warm(1.f, 0.1f, -1.f);
    cv::Mat out = rgb.clone();
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < out.cols; ++x) {
            if (highlights) {
                const float weight = std::min(1.f, std::max(0.f, (L[x] - 0.5f) / 0.5f));
                p[x] += warm * (weight * static_cast<float>(highlights * 0.10));
            }
            if (shadows) {
                const float weight = std::min(1.f, std::max(0.f, (0.5f - L[x]) / 0.5f));
                p[x] += warm * (weight * static_cast<float>(shadows * 0.10));
            }
            for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c]));
        }
    }
    return out;
}

cv::Mat vignetteEngine(const cv::Mat &rgb, double amount, int mid, int roundness, int feather, int highlights, const cv::Rect *frame) {
    if (!amount) return rgb;
    const int h = rgb.rows, w = rgb.cols;
    const int left = frame ? frame->x : 0;
    const int top = frame ? frame->y : 0;
    const int right = frame ? frame->x + frame->width : w;
    const int bottom = frame ? frame->y + frame->height : h;
    const float halfX = std::max((right - left - 1) / 2.f, 1.f);
    const float halfY = std::max((bottom - top - 1) / 2.f, 1.f);
    const float stretch = 1.f + (roundness / 100.f) * 0.65f;
    const float centreY = (top + bottom - 1) / 2.f;
    const float centreX = (left + right - 1) / 2.f;
    cv::Mat out(rgb.size(), CV_32FC3);
    cv::Mat light = highlights ? lumaOf(rgb) : cv::Mat();
    for (int y = 0; y < h; ++y) {
        const float yy = (y - centreY) / halfY;
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        const float *L = highlights ? light.ptr<float>(y) : nullptr;
        for (int x = 0; x < w; ++x) {
            const float xx = (x - centreX) / halfX;
            const float radius = std::sqrt((xx * stretch) * (xx * stretch) + (yy / stretch) * (yy / stretch)) / std::sqrt(2.f);
            float falloff;
            if (mid == 50 && roundness == 0 && feather == 50) falloff = std::min(1.f, std::max(0.f, (radius - 0.45f) / 0.55f));
            else {
                const float start = 0.12f + (mid / 100.f) * 0.7f;
                const float width = 0.08f + (feather / 100.f) * 0.85f;
                const float t = std::min(1.f, std::max(0.f, (radius - start) / width));
                falloff = t * t * (3.f - 2.f * t);
            }
            if (highlights) {
                const float keep = std::min(1.f, std::max(0.f, (L[x] - 0.55f) / 0.4f)) * (highlights / 100.f);
                falloff *= 1.f - keep;
            }
            if (amount < 0) {
                const float k = 1.f - falloff * static_cast<float>(-amount * tuningOf("vignette_dark"));
                for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] * k));
            } else {
                const float k = falloff * static_cast<float>(amount * tuningOf("vignette_light"));
                for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] + (1.f - in[x][c]) * k));
            }
        }
    }
    return out;
}

cv::Mat gaussianWait(const cv::Mat &src, double sigma) {
    cv::Mat out;
    cv::GaussianBlur(src, out, cv::Size(0, 0), sigma);
    return out;
}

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
        double amount = std::string(name) == "exposure" ? fpk::npy::pyRound(node->n, 2) : static_cast<double>(fpk::npy::pyRoundInt(node->n));
        amount = std::max(-100.0, std::min(100.0, amount));
        if (amount) clean[name] = amount;
    }
    for (const char *name : kPositive) {
        const fpk::editjson::Json *node = values.find(name);
        if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) continue;
        double amount = static_cast<double>(fpk::npy::pyRoundInt(node->n));
        amount = std::max(0.0, std::min(100.0, amount));
        if (amount) clean[name] = amount;
    }
    const fpk::editjson::Json *strength = values.find("strength");
    double s = 100;
    if (strength && strength->type == fpk::editjson::Json::Type::Number && std::isfinite(strength->n))
        s = static_cast<double>(fpk::npy::pyRoundInt(strength->n));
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

namespace {

cv::Mat grainEngine(const cv::Mat &rgb, double amount, const int *size, const int *rough) {
    if (amount <= 0) return rgb;
    // np.random.default_rng(7).standard_normal. NumPy 2.4's SeedSequence + PCG64 ziggurat is not
    // bit-matched here (the venv only has compiled extensions). Same call order: one standard_normal
    // of the small shape, resize, then a second standard_normal of the full shape when roughness > 50.
    const int h = rgb.rows, w = rgb.cols;
    double edge = 900;
    if (size && *size != 25) edge = std::max(80.0, 900.0 * (1.35 - *size / 100.0));
    const double step = std::max(1.0, std::min(h, w) / edge);
    const int sh = std::max(2, static_cast<int>(h / step));
    const int sw = std::max(2, static_cast<int>(w / step));
    struct Rng {
        uint64_t state;
        explicit Rng(uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
        uint64_t next() {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            const uint64_t x = state;
            const int rot = static_cast<int>(x >> 59);
            const uint64_t mixed = x ^ (x >> 18);
            return (mixed >> rot) | (mixed << ((-rot) & 63));
        }
        double uniform() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
        void fill(cv::Mat &plane) {
            float *p = plane.ptr<float>();
            const int n = plane.rows * plane.cols;
            for (int i = 0; i < n; i += 2) {
                double u1 = std::max(uniform(), 1e-12);
                const double u2 = uniform();
                const double r = std::sqrt(-2.0 * std::log(u1));
                const double t = 2.0 * 3.14159265358979323846 * u2;
                p[i] = static_cast<float>(r * std::cos(t));
                if (i + 1 < n) p[i + 1] = static_cast<float>(r * std::sin(t));
            }
        }
    } rng(7);
    cv::Mat noise(sh, sw, CV_32F);
    rng.fill(noise);
    if (sh != h || sw != w) cv::resize(noise, noise, cv::Size(w, h), 0, 0, cv::INTER_LINEAR);
    if (rough && *rough != 50) {
        if (*rough < 50) noise = gaussianWait(noise, (50 - *rough) / 50.0 * 1.4);
        else {
            cv::Mat fine(h, w, CV_32F);
            rng.fill(fine);
            const float mix = (*rough - 50) / 50.f;
            noise = noise * (1.f - mix) + fine * mix * 0.65f;
        }
    }
    cv::Mat light = lumaOf(rgb);
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *n = noise.ptr<float>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x) {
            const float add = n[x] * (1.f - std::fabs(L[x] * 2.f - 1.f)) * static_cast<float>(amount * 0.09);
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] + add));
        }
    }
    return out;
}

cv::Mat hslOf(const cv::Mat &rgb, const std::map<std::string, std::vector<double>> &rows, double scale) {
    if (rows.empty() || !scale) return rgb;
    cv::Mat out = rgb.clone();
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x) {
            float hue, sat, val;
            hsvOf(p[x], hue, sat, val);
            for (const auto &row : rows) {
                if (row.second.size() < 3) continue;
                const float weight = bandWeight(hue, static_cast<float>(hslCenter(row.first)));
                if (row.second[0]) hue = std::fmod(hue + weight * static_cast<float>(row.second[0] / 100.0 * tuningOf("hsl_hue_degrees") * scale), 360.f);
                if (hue < 0) hue += 360.f;
                if (row.second[1]) sat = std::min(1.f, std::max(0.f, sat * (1.f + weight * static_cast<float>(row.second[1] / 100.0 * scale))));
                if (row.second[2])
                    val = std::min(1.f, std::max(0.f, val * (1.f + weight * static_cast<float>(row.second[2] / 100.0 * tuningOf("hsl_luminance") * scale))));
            }
            p[x] = hsvFrom(hue, sat, val);
            for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c]));
        }
    }
    return out;
}

cv::Mat monoOf(const cv::Mat &rgb, const std::vector<double> &mixer, double scale) {
    cv::Mat linear = srgbDecode(rgb);
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const cv::Vec3f *lin = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float grey = lin[x][0] * 0.2126f + lin[x][1] * 0.7152f + lin[x][2] * 0.0722f;
            if (scale) {
                float stops = 0;
                bool any = false;
                for (double v : mixer)
                    if (v) any = true;
                if (any) {
                    float hue, sat, val;
                    hsvOf(in[x], hue, sat, val);
                    for (size_t i = 0; i < mixer.size() && i < 8; ++i)
                        if (mixer[i]) stops += bandWeight(hue, static_cast<float>(hslCenter(kGray[i]))) * static_cast<float>(mixer[i] / 100.0);
                    grey *= static_cast<float>(std::pow(2.0, stops * sat * tuningOf("gray_mixer_stops") * scale));
                }
            }
            grey = std::min(1.f, std::max(0.f, grey));
            const float encoded = grey <= 0.0031308f ? grey * 12.92f : 1.055f * std::pow(grey, 1.f / 2.4f) - 0.055f;
            o[x] = cv::Vec3f(encoded, encoded, encoded);
        }
    }
    return out;
}

cv::Vec3f pureHue(float hue) {
    const float position = std::fmod(hue, 360.f) / 60.f;
    const float cross = 1.f - std::fabs(std::fmod(position, 2.f) - 1.f);
    const int sector = static_cast<int>(position) % 6;
    const float table[6][3] = {{1, cross, 0}, {cross, 1, 0}, {0, 1, cross}, {0, cross, 1}, {cross, 0, 1}, {1, 0, cross}};
    const int s = (sector + 6) % 6;
    return cv::Vec3f(table[s][0], table[s][1], table[s][2]);
}

cv::Mat wheelsOf(const cv::Mat &rgb, const Wheels &wheels, double scale) {
    if (!wheels.on || !scale || wheels.regions.empty()) return rgb;
    cv::Mat light = lumaOf(rgb);
    const float blend = static_cast<float>(std::max(0.0, std::min(100.0, wheels.blend)) / 100.0);
    const float balance = static_cast<float>(std::max(-100.0, std::min(100.0, wheels.balance)) / 100.0);
    const float pivot = 0.5f + balance * 0.28f;
    const float width = 0.16f + blend * 0.5f;
    cv::Mat out = rgb.clone();
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < out.cols; ++x) {
            const float shadow = std::min(1.f, std::max(0.f, (pivot - L[x]) / width));
            const float highlight = std::min(1.f, std::max(0.f, (L[x] - pivot) / width));
            const float mid = std::min(1.f, std::max(0.f, 1.f - std::fabs(L[x] - pivot) / width));
            const float body = 0.25f + 0.75f * std::min(1.f, std::max(0.f, L[x] * 4.f));
            auto maskOf = [&](const std::string &name) {
                if (name == "shadows") return shadow * shadow * (3.f - 2.f * shadow);
                if (name == "highlights") return highlight * highlight * (3.f - 2.f * highlight);
                if (name == "midtones") return mid * mid * (3.f - 2.f * mid);
                if (name == "global") return 1.f;
                return -1.f;
            };
            for (const auto &region : wheels.regions) {
                const float mask = maskOf(region.first);
                if (mask < 0) continue;
                if (region.second[1]) {
                    const cv::Vec3f paint = pureHue(static_cast<float>(region.second[0]));
                    const float luma = paint[0] * 0.2126f + paint[1] * 0.7152f + paint[2] * 0.0722f;
                    const cv::Vec3f tint = paint - cv::Vec3f(luma, luma, luma);
                    p[x] += tint * (mask * body * static_cast<float>(region.second[1] / 100.0 * tuningOf("grade_tint") * scale));
                }
                if (region.second[2]) p[x] += cv::Vec3f::all(mask * static_cast<float>(region.second[2] / 100.0 * tuningOf("grade_luminance") * scale));
            }
            for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c]));
        }
    }
    return out;
}

cv::Mat calibrationOf(const cv::Mat &rgb, const std::vector<double> &values, double scale) {
    if (values.size() < 7 || !scale) return rgb;
    cv::Mat out = rgb.clone();
    cv::Mat light = lumaOf(out);
    const int primaries[3][5] = {{0, 1, 2, 2, 1}, {1, 3, 4, 0, 2}, {2, 5, 6, 1, 0}};
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < out.cols; ++x) {
            for (const auto &primary : primaries) {
                const double sat = values[primary[2]];
                const double hue = values[primary[1]];
                if (sat) p[x][primary[0]] = L[x] + (p[x][primary[0]] - L[x]) * static_cast<float>(1.0 + sat / 100.0 * scale);
                if (hue) {
                    const float mix = static_cast<float>(hue / 100.0 * 0.22 * scale);
                    const int donor = hue > 0 ? primary[3] : primary[4];
                    p[x][primary[0]] += p[x][donor] * std::fabs(mix) * 0.35f;
                    p[x][donor] *= 1.f - std::fabs(mix) * 0.15f;
                }
            }
            if (values[0]) {
                const float weight = std::min(1.f, std::max(0.f, (0.45f - L[x]) / 0.45f));
                const float tint = static_cast<float>(values[0] / 100.0 * scale);
                p[x] += cv::Vec3f(tint * 0.08f, -tint * 0.16f, tint * 0.08f) * weight;
            }
            for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c]));
        }
    }
    return out;
}

cv::Rect cropBox(const std::vector<int> &crop, int width, int height) {
    const int left = static_cast<int>(fpk::npy::pyRoundInt(crop[0] / 1000.0 * width));
    const int top = static_cast<int>(fpk::npy::pyRoundInt(crop[1] / 1000.0 * height));
    const int right = static_cast<int>(fpk::npy::pyRoundInt(crop[2] / 1000.0 * width));
    const int bottom = static_cast<int>(fpk::npy::pyRoundInt(crop[3] / 1000.0 * height));
    if (right - left < 2 || bottom - top < 2 || (left == 0 && top == 0 && right == width && bottom == height)) return {};
    return cv::Rect(left, top, right - left, bottom - top);
}

cv::Mat rotateClockwise(const cv::Mat &rgb, int rotate) {
    cv::Mat out;
    if (rotate == 90) cv::rotate(rgb, out, cv::ROTATE_90_CLOCKWISE);
    else if (rotate == 180) cv::rotate(rgb, out, cv::ROTATE_180);
    else if (rotate == 270) cv::rotate(rgb, out, cv::ROTATE_90_COUNTERCLOCKWISE);
    else out = rgb;
    return out;
}

std::pair<cv::Mat, cv::Rect> geometryOf(cv::Mat rgb, const DevelopSpec &spec) {
    if (spec.hasOrient) {
        if (spec.orient[1]) cv::flip(rgb, rgb, 1);
        rgb = rotateClockwise(rgb, spec.orient[0]);
    }
    if (spec.hasPersp) {
        const double vertical = spec.persp[0], horizontal = spec.persp[1], rotate = spec.persp[2], aspect = spec.persp[3];
        const double scale = spec.persp[4], shiftX = spec.persp[5], shiftY = spec.persp[6];
        const double height = rgb.rows, width = rgb.cols;
        const double cx = (width - 1) / 2.0, cy = (height - 1) / 2.0;
        const double halfW = std::max(cx, 1.0), halfH = std::max(cy, 1.0);
        cv::Matx33d toCentre(1, 0, -cx, 0, 1, -cy, 0, 0, 1);
        cv::Matx33d tilt(1, 0, 0, 0, 1, 0, horizontal / 100.0 * 0.4 / halfW, vertical / 100.0 * 0.4 / halfH, 1);
        const double theta = rotate / 10.0 * 3.14159265358979323846 / 180.0;
        cv::Matx33d turn(std::cos(theta), -std::sin(theta), 0, std::sin(theta), std::cos(theta), 0, 0, 0, 1);
        const double size = scale / 100.0;
        cv::Matx33d stretch(size * (1.0 + std::max(0.0, -aspect) / 200.0), 0, 0, 0, size * (1.0 + std::max(0.0, aspect) / 200.0), 0, 0, 0, 1);
        cv::Matx33d back(1, 0, cx + shiftX / 100.0 * 0.5 * width, 0, 1, cy + shiftY / 100.0 * 0.5 * height, 0, 0, 1);
        cv::Matx33d matrix = back * stretch * turn * tilt * toCentre;
        cv::Mat warped;
        cv::warpPerspective(rgb, warped, cv::Mat(matrix), rgb.size(), cv::INTER_CUBIC, cv::BORDER_CONSTANT, cv::Scalar(0, 0, 0));
        rgb = clip01(warped);
    }
    if (!spec.hasCrop) return {rgb, {}};
    if (spec.crop[4] && !spec.uncut) {
        cv::Mat matrix = cv::getRotationMatrix2D(cv::Point2f((rgb.cols - 1) / 2.f, (rgb.rows - 1) / 2.f), spec.crop[4] / 100.0, 1.0);
        cv::Mat spun;
        cv::warpAffine(rgb, spun, matrix, rgb.size(), cv::INTER_CUBIC, cv::BORDER_CONSTANT, cv::Scalar(0, 0, 0));
        rgb = clip01(spun);
    }
    const cv::Rect box = cropBox(spec.crop, rgb.cols, rgb.rows);
    if (box.empty()) return {rgb, {}};
    if (spec.uncut) return {rgb, box};
    return {rgb(box).clone(), {}};
}

cv::Mat detailEngine(const cv::Mat &rgb, const std::vector<int> *values, double scale) {
    if (!values || values->size() < 6 || !scale) return rgb;
    const int amount = (*values)[0], radius10 = (*values)[1], detail = (*values)[2], mask = (*values)[3];
    const int noiseLuma = (*values)[4], noiseColor = (*values)[5];
    cv::Mat out = rgb.clone();
    if (noiseColor) {
        const double sigma = 0.4 + (noiseColor / 100.0) * 2.2 * scale;
        cv::Mat soft = gaussianWait(out, sigma);
        cv::Mat light = lumaOf(out);
        cv::Mat softLight = lumaOf(soft);
        for (int y = 0; y < out.rows; ++y) {
            cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            const cv::Vec3f *s = soft.ptr<cv::Vec3f>(y);
            const float *L = light.ptr<float>(y);
            const float *S = softLight.ptr<float>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float k = L[x] / std::max(S[x], 1e-3f);
                for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, s[x][c] * k));
            }
        }
    }
    if (noiseLuma) {
        cv::Mat light = lumaOf(out);
        const double sigma = 0.4 + (noiseLuma / 100.0) * 1.8 * scale;
        cv::Mat soft = gaussianWait(light, sigma);
        for (int y = 0; y < out.rows; ++y) {
            cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            const float *L = light.ptr<float>(y);
            const float *s = soft.ptr<float>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float k = s[x] / std::max(L[x], 1e-3f);
                for (int c = 0; c < 3; ++c) p[x][c] = std::min(1.f, std::max(0.f, p[x][c] * k));
            }
        }
    }
    if (amount) {
        const double radius = std::max(0.5, std::min(3.0, radius10 / 10.0));
        cv::Mat fine = gaussianWait(out, radius);
        cv::Mat coarse = gaussianWait(out, radius * 2.4);
        const float detailMix = static_cast<float>(std::max(0.0, std::min(1.0, detail / 100.0)));
        cv::Mat light = lumaOf(out);
        cv::Mat edge;
        cv::Laplacian(light, edge, CV_32F);
        cv::Mat absEdge;
        cv::absdiff(edge, cv::Scalar(0), absEdge);
        float gateLimit = 1.f;
        bool useGate = mask != 0;
        if (useGate) {
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(absEdge.total()));
            for (int y = 0; y < absEdge.rows; ++y) {
                const float *e = absEdge.ptr<float>(y);
                for (int x = 0; x < absEdge.cols; ++x) samples.push_back(e[x]);
            }
            gateLimit = static_cast<float>(std::max(fpk::npy::percentile(samples, std::min(98.0, 40.0 + mask * 0.5)), 1e-4));
        }
        for (int y = 0; y < out.rows; ++y) {
            cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            const cv::Vec3f *f = fine.ptr<cv::Vec3f>(y);
            const cv::Vec3f *c = coarse.ptr<cv::Vec3f>(y);
            const float *e = absEdge.ptr<float>(y);
            for (int x = 0; x < out.cols; ++x) {
                cv::Vec3f residual = (p[x] - f[x]) * (0.35f + 0.65f * detailMix) + (p[x] - c[x]) * (1.f - detailMix) * 0.45f;
                float gate = 1.f;
                if (useGate) gate = std::min(1.f, std::max(0.f, e[x] / gateLimit));
                p[x] += residual * static_cast<float>(amount / 100.0 * 1.6 * scale) * gate;
                for (int ch = 0; ch < 3; ++ch) p[x][ch] = std::min(1.f, std::max(0.f, p[x][ch]));
            }
        }
    }
    return out;
}

}  // namespace

cv::Mat applyGrade(const cv::Mat &rgbIn, const fpk::editjson::Json &values, const std::string &curveText, const std::string &developText,
                   int sourceEdge) {
    const DevelopSpec spec = parseDevelopText(developText);
    const auto curves = parseCurve(curveText);
    const std::vector<int> *para = spec.hasPara ? &spec.para : nullptr;
    const auto tables = curveTables(curves, para);
    std::optional<ProfileLayer> layer;
    if (spec.hasLook) layer = profileLayer(spec.look, spec.lookAmount);
    const bool layerOn = layer.has_value();
    bool onlyGeometry = true;
    for (const std::string &key : spec.keys)
        if (key != "crop" && key != "orient" && key != "uncut" && key != "base") onlyGeometry = false;
    if (gradeIsOff(values) && onlyGeometry && !layerOn && tables.empty()) {
        cv::Mat picture = asFloat(rgbIn);
        auto shaped = geometryOf(picture, spec);
        return finishU8(shaped.first);
    }
    const auto on = normalizeGrade(values);
    const double scale = on.at("strength") / 100.0;
    std::map<std::string, double> amount;
    for (const char *name : kSigned) {
        const double value = std::max(-100.0, std::min(100.0, on.count(name) ? on.at(name) : 0.0));
        amount[name] = value / 100.0 * scale;
    }
    for (const char *name : kPositive) {
        const double value = std::max(0.0, std::min(100.0, on.count(name) ? on.at(name) : 0.0));
        amount[name] = value / 100.0 * scale;
    }
    cv::Mat rgb = asFloat(rgbIn);
    const bool mono = spec.hasMono || (layerOn && layer->monochrome);
    if (mono) {
        amount["saturation"] = 0;
        amount["vibrance"] = 0;
    }
    std::map<std::string, std::vector<double>> hsl;
    if (!mono) {
        for (const auto &row : spec.hsl) hsl[row.first] = {row.second[0], row.second[1], row.second[2]};
    }
    std::vector<double> cal;
    if (spec.hasCal)
        for (int v : spec.cal) cal.push_back(v);
    const double stops = amount["exposure"] * 5.0;
    const ResponseView response = responseView();
    std::vector<double> scaledCal;
    if (!cal.empty())
        for (double v : cal) scaledCal.push_back(v * scale);
    const double key = pictureKey(rgb, stops);
    const double highlights = pictureHighlights(rgb, stops);
    double keyCopy = key, highCopy = highlights;
    auto light = lightStages(amount, scaledCal.empty() ? nullptr : &scaledCal, hsl.empty() ? nullptr : &hsl, scale);
    auto tone = toneStages(amount, spec.hasPara ? &spec.para : nullptr, &keyCopy, &highCopy);
    std::vector<std::pair<std::string, std::vector<double>>> regions;
    for (const auto &region : spec.wheels.regions)
        regions.push_back({region.first, {region.second[0], region.second[1], region.second[2]}});
    auto colour = colourStages(amount, spec.wheels.on ? &regions : nullptr, spec.wheels.blend, spec.wheels.balance, spec.wheels.on, scale);
    const bool measuredOk = response.present && handles(light) && handles(tone) && handles(colour);
    const std::string space = response.present ? responseSpace() : std::string(SRGB);
    auto through = [](cv::Mat picture, const std::optional<BakedLut> &lut) {
        return lut ? kept(picture, applyBaked(picture, *lut)) : picture;
    };
    if (measuredOk) {
        cv::Mat work = fromSrgb(rgb, space);
        work = kept(work, dehaze(work, static_cast<float>(amount["dehaze"]), space));
        work = kept(work, fpk::edit::regions(work, static_cast<float>(amount["highlights"]), static_cast<float>(amount["shadows"]), space));
        if (amount["vignette"]) {
            cv::Mat srgb = toSrgb(work, space);
            int mid = spec.hasFx ? spec.fx[0] : 50;
            int roundness = spec.hasFx ? spec.fx[1] : 0;
            int feather = spec.hasFx ? spec.fx[2] : 50;
            int hi = spec.hasFx ? spec.fx[3] : 0;
            cv::Rect frame = spec.hasCrop ? cropBox(spec.crop, srgb.cols, srgb.rows) : cv::Rect();
            const cv::Rect *box = frame.empty() ? nullptr : &frame;
            srgb = vignette(srgb, static_cast<float>(amount["vignette"]), mid / 100.f, roundness / 100.f, feather / 100.f, hi / 100.f, box);
            work = fromSrgb(srgb, space);
        }
        std::optional<BakedLut> toneLut = groupTable("tone", tone);
        if (!toneLut) toneLut = compose(tone);
        if (amount["whites"] > 0 && (amount["dehaze"] || amount["highlights"] || amount["shadows"] || amount["vignette"])) {
            const double again = pictureHighlights(toSrgb(work, space), amount["exposure"] * 5.0);
            double high2 = again;
            auto againTone = toneStages(amount, spec.hasPara ? &spec.para : nullptr, &keyCopy, &high2);
            toneLut = groupTable("tone", againTone);
            if (!toneLut) toneLut = compose(againTone);
        }
        std::optional<BakedLut> lightLut = groupTable("light", light);
        if (!lightLut) lightLut = compose(light);
        work = through(work, lightLut);
        work = through(work, toneLut);
        if (amount["fade"]) work = fromSrgb(fadeOf(toSrgb(work, space), amount["fade"]), space);
        work = kept(work, texture(work, static_cast<float>(amount["texture"]), space));
        work = kept(work, clarity(work, static_cast<float>(amount["clarity"]), space));
        if (amount["highlightTone"] || amount["shadowTone"]) {
            cv::Mat srgb = splitTone(toSrgb(work, space), amount["highlightTone"], amount["shadowTone"]);
            work = fromSrgb(srgb, space);
        }
        std::map<std::string, std::vector<double>> wheelRows;
        for (const auto &region : regions) wheelRows[region.first] = region.second;
        auto finish = groupTable("finish", finishIdentity(spec.wheels.on ? &wheelRows : nullptr, spec.wheels.blend, spec.wheels.balance, spec.wheels.on, scale), &curves);
        if (finish) work = through(work, finish);
        else {
            const bool parametric = [&] {
                for (const Stage &stage : tone)
                    if (stage.key.rfind("Parametric", 0) == 0) return true;
                return false;
            }();
            auto point = curveTables(curves, parametric ? nullptr : para);
            if (space == PROPHOTO) work = encodeSpace(applyCurvesProphoto(decodeSpace(work, space), point), space);
            else work = kept(work, applyCurves(work, point));
            std::optional<BakedLut> colourLut = compose(colour);
            work = through(work, colourLut);
        }
        rgb = toSrgb(work, space);
        if (mono) {
            std::vector<double> mixer(8, 0);
            if (spec.hasMono)
                for (size_t i = 0; i < spec.mono.size() && i < 8; ++i) mixer[i] = spec.mono[i];
            rgb = kept(rgb, monoOf(rgb, mixer, scale));
        }
    } else {
        cv::Mat linear = srgbDecode(rgb);
        linear = kept(linear, balance(linear, amount["warmth"], amount["tint"]));
        linear = kept(linear, exposureOf(linear, amount["exposure"]));
        linear = kept(linear, toneEngine(linear, amount["contrast"], amount["highlights"], amount["shadows"], amount["whites"], amount["blacks"]));
        rgb = srgbEncode(linear);
        rgb = kept(rgb, fadeOf(rgb, amount["fade"]));
        rgb = kept(rgb, textureEngine(rgb, amount["texture"]));
        rgb = kept(rgb, clarityEngine(rgb, amount["clarity"]));
        rgb = kept(rgb, dehazeEngine(rgb, amount["dehaze"]));
        rgb = kept(rgb, splitTone(rgb, amount["highlightTone"], amount["shadowTone"]));
        rgb = kept(rgb, applyCurves(rgb, tables));
        rgb = kept(rgb, colourOf(rgb, amount["vibrance"], amount["saturation"]));
        if (mono) {
            std::vector<double> mixer(8, 0);
            if (spec.hasMono)
                for (size_t i = 0; i < spec.mono.size() && i < 8; ++i) mixer[i] = spec.mono[i];
            rgb = kept(rgb, monoOf(rgb, mixer, scale));
        } else if (!hsl.empty()) rgb = kept(rgb, hslOf(rgb, hsl, scale));
        if (spec.wheels.on) rgb = kept(rgb, wheelsOf(rgb, spec.wheels, scale));
        if (!cal.empty()) rgb = kept(rgb, calibrationOf(rgb, cal, scale));
    }
    const double detailScale = sourceEdge ? std::min(1.0, std::max(rgb.rows, rgb.cols) / static_cast<double>(sourceEdge)) : 1.0;
    if (measuredOk) {
        const float size = spec.hasFx ? static_cast<float>(spec.fx[4]) : 25.f;
        rgb = kept(rgb, grainSoften(rgb, static_cast<float>(amount["grain"] * 100.0), size, static_cast<float>(detailScale)));
        rgb = kept(rgb, detail(rgb, spec.hasDetail ? &spec.detail : nullptr, static_cast<float>(scale), static_cast<float>(detailScale)));
    } else if (spec.hasDetail) {
        rgb = kept(rgb, detailEngine(rgb, &spec.detail, scale));
    }
    int grainSize = spec.hasFx ? spec.fx[4] : 25;
    int grainRough = spec.hasFx ? spec.fx[5] : 50;
    if (measuredOk)
        rgb = kept(rgb, grain(rgb, static_cast<float>(amount["grain"] * 100.0), static_cast<float>(grainSize), static_cast<float>(grainRough),
                              static_cast<float>(detailScale), false));
    else if (amount["grain"] > 0)
        rgb = kept(rgb, grainEngine(rgb, amount["grain"], spec.hasFx ? &grainSize : nullptr, spec.hasFx ? &grainRough : nullptr));
    auto shaped = geometryOf(rgb, spec);
    rgb = shaped.first;
    if (!measuredOk && amount["vignette"]) {
        const int mid = spec.hasFx ? spec.fx[0] : 50;
        const int roundness = spec.hasFx ? spec.fx[1] : 0;
        const int feather = spec.hasFx ? spec.fx[2] : 50;
        const int hi = spec.hasFx ? spec.fx[3] : 0;
        const cv::Rect *box = shaped.second.empty() ? nullptr : &shaped.second;
        rgb = kept(rgb, vignetteEngine(rgb, amount["vignette"], mid, roundness, feather, hi, box));
    }
    return finishU8(rgb);
}

}  // namespace fpk::edit
