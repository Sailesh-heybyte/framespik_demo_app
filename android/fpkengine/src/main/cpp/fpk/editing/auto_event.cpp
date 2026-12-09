// auto_event.py:142 _run, plus the auto_values calls that have to be compiled
// with auto_tone.h (WorkCopy, SceneReading from auto_masks.h).
#pragma STDC FP_CONTRACT OFF

#include "auto_event.h"

#include "auto_scene_notes.h"
#include "auto_settings.h"
#include "auto_tone.h"
#include "edit_styles.h"
#include "pyjson.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace fpk::edit {

// event_memory.py:54. Declared here so this file does not include event_memory.h
// (that header includes the missing pending/pyjson_api.h). style_memory.h declares
// a different load(); including it here would make the call ambiguous.
PyJson load(const std::optional<std::string> &folder);

namespace {

const char *kToneNewKeys[] = {"exposure", "highlights", "shadows", "whites", "blacks", "contrast",
                              "dehaze",   "clarity",    "texture"};

bool isObject(const fpk::editjson::Json &node) { return node.type == fpk::editjson::Json::Type::Object; }

bool numberIsInt(const fpk::editjson::Json &node) { return node.type == fpk::editjson::Json::Type::Number && !node.s.empty(); }

fpk::editjson::Json numberJson(double value, bool asInt) {
    if (!asInt) return jsonFloat(value);
    if (value > 9223372036854775807.0 || value < -9223372036854775808.0)
        throw std::runtime_error("NOT-PORTED: tone slider does not fit in int64");
    return jsonInt(static_cast<long long>(value));
}

bool hasKey(const fpk::editjson::Json &obj, const std::string &key) {
    for (const auto &item : obj.o)
        if (item.first == key) return true;
    return false;
}

SceneReading sceneOf(const SceneView &view) {
    SceneReading reading;
    reading.scene = view.scene;
    reading.tags = view.tags;
    reading.faces = view.faces;
    if (view.hasFaceLight) reading.faceLight = view.faceLight;
    reading.key = view.key;
    if (view.hasIso) reading.iso = view.iso;
    reading.light = view.light;
    reading.dominant = view.dominant;
    return reading;
}

fpk::editjson::Json maskJson(const SubjectMask &mask, bool exposureIsRaw) {
    fpk::editjson::Json row;
    row.type = fpk::editjson::Json::Type::Object;
    auto putStr = [&](const char *key, const std::string &text) {
        fpk::editjson::Json node;
        node.type = fpk::editjson::Json::Type::String;
        node.s = text;
        row.o.emplace_back(key, std::move(node));
    };
    auto putBool = [&](const char *key, bool value) {
        fpk::editjson::Json node;
        node.type = fpk::editjson::Json::Type::Bool;
        node.b = value;
        row.o.emplace_back(key, std::move(node));
    };
    putStr("name", mask.name);
    putStr("kind", mask.kind);
    // left/top/right/bottom are round(..., 4) floats. exposure on Subject is round(..., 2);
    // Background exposure is the bare -0.15 / -0.32 float. Both stay floats.
    row.o.emplace_back("left", jsonFloat(mask.left));
    row.o.emplace_back("top", jsonFloat(mask.top));
    row.o.emplace_back("right", jsonFloat(mask.right));
    row.o.emplace_back("bottom", jsonFloat(mask.bottom));
    row.o.emplace_back("feather", jsonInt(mask.feather));
    putBool("inverted", mask.inverted);
    (void)exposureIsRaw;
    row.o.emplace_back("exposure", jsonFloat(mask.exposure));
    row.o.emplace_back("saturation", jsonInt(mask.saturation));
    row.o.emplace_back("warmth", jsonInt(mask.warmth));
    return row;
}

std::string fileName(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

fpk::editjson::Json stringJson(const std::string &text) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::String;
    node.s = text;
    return node;
}

bool handEdited(const fpk::editjson::Json *row) {
    // auto_event.py:68. No row is not a hand edit. autoScene means Auto wrote it.
    if (row == nullptr || !isObject(*row)) return false;
    const fpk::editjson::Json *edit = row->find("edit");
    if (edit == nullptr || !isObject(*edit) || edit->o.empty()) return false;
    return edit->find("autoScene") == nullptr;
}

}  // namespace

ToneOut toneSectionOf(const cv::Mat &image, const cv::Mat &faceMask, const cv::Mat &skinMask, const cv::Mat &greyMask,
                      const fpk::editjson::Json &bias, const std::string &develop, double clipped, bool whiteNeutral,
                      fpk::editjson::Json values, const SceneView &reading, const cv::Mat &rgb) {
    WorkCopy work;
    work.image = image;
    work.faceMask = faceMask;
    work.skinMask = skinMask;
    work.greyMask = greyMask;
    work.develop = develop;
    work.clipped = clipped;
    work.whiteNeutral = whiteNeutral;
    if (isObject(bias)) {
        for (const auto &item : bias.o) {
            if (item.second.type == fpk::editjson::Json::Type::Number) work.bias[item.first] = item.second.n;
        }
    }
    std::map<std::string, double> sliders;
    if (!isObject(values)) throw std::runtime_error("NOT-PORTED: tone values are not a dict");
    for (const auto &item : values.o) {
        if (item.second.type != fpk::editjson::Json::Type::Number)
            throw std::runtime_error("NOT-PORTED: tone slider is not a number");
        sliders[item.first] = item.second.n;
    }
    const std::string intent = toneSection(work, sliders, sceneOf(reading), rgb);
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    for (const auto &item : values.o) {
        const auto found = sliders.find(item.first);
        const double number = found == sliders.end() ? item.second.n : found->second;
        const bool asInt = item.first != "exposure";
        out.o.emplace_back(item.first, numberJson(number, asInt));
    }
    for (const char *key : kToneNewKeys) {
        if (hasKey(out, key) || sliders.find(key) == sliders.end()) continue;
        out.o.emplace_back(key, numberJson(sliders[key], std::string(key) != "exposure"));
    }
    ToneOut result;
    result.values = std::move(out);
    result.intent = intent;
    return result;
}

double measureFaceOf(const cv::Mat &shown, const cv::Mat &faceMask, const cv::Mat &skinMask) {
    WorkCopy work;
    work.faceMask = faceMask;
    work.skinMask = skinMask;
    return measure(shown, work).face;
}

fpk::editjson::Json subjectMasksOf(const std::vector<std::array<int, 4>> &boxes, int height, int width,
                                   const SceneView &reading, bool hasFaceLight, double faceLight,
                                   const fpk::editjson::Json *personBox) {
    std::vector<SubjectBox> converted;
    converted.reserve(boxes.size());
    for (const std::array<int, 4> &box : boxes) converted.push_back(SubjectBox{box[0], box[1], box[2], box[3]});
    std::optional<double> light;
    if (hasFaceLight) light = faceLight;
    const std::vector<SubjectMask> masks =
        subjectMasks(converted, std::pair<int, int>{height, width}, sceneOf(reading), light, nullptr, personBox);
    fpk::editjson::Json array;
    array.type = fpk::editjson::Json::Type::Array;
    for (const SubjectMask &mask : masks) array.a.push_back(maskJson(mask, mask.inverted));
    return array;
}

fpk::editjson::Json runAutoEvent(const std::vector<std::string> &photos, const std::string &eventDir,
                                 const std::string &styleIn) {
    // start() normalizes before _run. _run then passes that string into auto_values, which normalizes again.
    const std::string style = normalizeStyle(styleIn);
    // auto_event.py:158-174. stop is clear on a synchronous pass, so those breaks do not run.
    const std::string *dir = &eventDir;
    for (const std::string &source : photos) {
        try {
            noteScene(source, dir);
        } catch (const std::exception &) {
            // except Exception: logged on the desktop, and the next photo is still noted.
        }
    }
    try {
        warmSceneMaps(photos, dir);
    } catch (const std::exception &) {
    }

    // Sort key: (memory t or +inf, file name). 0 and None are falsy, so they sort as +inf.
    // load() is event_memory.py:54. It is declared here because event_memory.h includes
    // pending/pyjson_api.h, which is not in the tree, and because style_memory.h declares
    // a different load() that cannot be included in this file.
    struct Rank {
        std::string path;
        std::string name;
        bool infinite = true;
        double t = 0;
    };
    PyJson store = load(std::optional<std::string>(eventDir));
    std::vector<Rank> ranks;
    ranks.reserve(photos.size());
    for (const std::string &source : photos) {
        Rank rank;
        rank.path = source;
        rank.name = fileName(source);
        if (store.kind == PyJson::Kind::Object) {
            for (const auto &item : store.o) {
                if (!(item.first == rank.name) || item.second.kind != PyJson::Kind::Object) continue;
                for (const auto &field : item.second.o) {
                    if (!(field.first == "t")) continue;
                    if (field.second.kind == PyJson::Kind::Float && field.second.f != 0.0) {
                        rank.infinite = false;
                        rank.t = field.second.f;
                    } else if (field.second.kind == PyJson::Kind::Int && field.second.i != "0" && !field.second.i.empty()) {
                        rank.infinite = false;
                        rank.t = std::strtod(field.second.i.c_str(), nullptr);
                    }
                }
            }
        }
        ranks.push_back(std::move(rank));
    }
    std::stable_sort(ranks.begin(), ranks.end(), [](const Rank &a, const Rank &b) {
        if (a.infinite != b.infinite) return !a.infinite;
        if (!a.infinite && a.t != b.t) return a.t < b.t;
        return a.name < b.name;
    });

    fpk::editjson::Json profile;
    profile.type = fpk::editjson::Json::Type::Object;
    profile.o.emplace_back("profile", stringJson("color"));

    fpk::editjson::Json photosOut;
    photosOut.type = fpk::editjson::Json::Type::Array;
    for (const Rank &rank : ranks) {
        fpk::editjson::Json row;
        row.type = fpk::editjson::Json::Type::Object;
        row.o.emplace_back("name", stringJson(rank.name));
        // No photo-state row: sessions.CACHE is not this folder. _hand_edited(None) is false.
        if (handEdited(nullptr)) {
            row.o.emplace_back("status", stringJson("kept"));
            photosOut.a.push_back(std::move(row));
            continue;
        }
        try {
            const fpk::editjson::Json result = autoValues(rank.path, &profile, style, dir, nullptr);
            const fpk::editjson::Json *values = result.find("values");
            const fpk::editjson::Json *scene = result.find("scene");
            std::string autoScene = "general";
            if (scene != nullptr && scene->type == fpk::editjson::Json::Type::String && !scene->s.empty()) autoScene = scene->s;
            fpk::editjson::Json edit;
            edit.type = fpk::editjson::Json::Type::Object;
            // {strength, whiteBalance, profile, **values, preset, autoScene}. Existing keys update in place.
            edit.o.emplace_back("strength", jsonInt(100));
            edit.o.emplace_back("whiteBalance", stringJson("asShot"));
            edit.o.emplace_back("profile", stringJson("color"));
            if (values != nullptr && isObject(*values)) {
                for (const auto &item : values->o) {
                    bool replaced = false;
                    for (auto &have : edit.o) {
                        if (have.first == item.first) {
                            have.second = item.second;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) edit.o.emplace_back(item.first, item.second);
                }
            }
            edit.o.emplace_back("preset", stringJson(""));
            edit.o.emplace_back("autoScene", stringJson(autoScene));
            row.o.emplace_back("status", stringJson("edited"));
            row.o.emplace_back("edit", std::move(edit));
        } catch (const std::exception &ex) {
            row.o.emplace_back("status", stringJson("failed"));
            row.o.emplace_back("error", stringJson(ex.what() == nullptr ? "" : ex.what()));
        }
        photosOut.a.push_back(std::move(row));
    }

    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    out.o.emplace_back("style", stringJson(style));
    out.o.emplace_back("photos", std::move(photosOut));
    return out;
}

}  // namespace fpk::edit
