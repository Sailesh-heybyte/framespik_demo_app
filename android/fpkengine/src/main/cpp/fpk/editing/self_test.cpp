#include "self_test.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "edit_api.h"
#include "edit_blob.h"
#include "edit_presets.h"
#include "json_dump.h"
#include "raw_file.h"

namespace fpk::edit {

namespace {

// sessions.py COLOR_PREVIEW_EDGE. The fit-size preview, not the full file.
constexpr int kPreviewEdge = 1400;

// The case list the skeleton already published, in that order. The last five are the
// built-ins in photoCulling/data/presets (edit_presets.built_in_presets).
constexpr const char *kPresets[] = {
    "A3", "B11", "B17", "B25", "B40", "B45", "Sy 4", "Sy 10", "Wedding 4", "Wedding 16",
    "filmic-daylight-hdr", "autumn-portrait", "Interstellar", "T&O", "night-blue",
};
constexpr int kPresetCount = 15;
constexpr int kBuiltInFrom = 10;

const char *kPhotoExts[] = {".jpg", ".jpeg", ".png", ".cr3", ".arw", ".dng", ".nef", ".raf", ".rw2"};

struct CaseRow {
    std::string id;
    std::string photo;
    std::string kind;
    bool event = false;
    std::string preset;
    bool hasStrength = false;
    int strength = 0;
    std::string status;
    std::string error;
    std::string panel;
    std::string xmp;
    std::string png;
};

struct AutoHit {
    bool ok = false;
    fpk::editjson::Json panel;
    std::string error;
};

std::string pathUtf8(const std::filesystem::path &path) {
    const auto raw = path.u8string();
    std::string out(raw.size(), '\0');
    for (size_t i = 0; i < raw.size(); ++i) out[i] = static_cast<char>(raw[i]);
    return out;
}

std::string slashKey(std::string text) {
    for (char &c : text)
        if (c == '\\') c = '/';
    return text;
}

std::string lowerExt(const std::filesystem::path &path) {
    std::string ext = path.extension().string();
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

bool isPhoto(const std::filesystem::path &path) {
    const std::string ext = lowerExt(path);
    for (const char *name : kPhotoExts)
        if (ext == name) return true;
    return false;
}

void collectPhotos(const std::filesystem::path &dir, std::vector<std::filesystem::path> &photos) {
    if (!std::filesystem::is_directory(dir)) return;
    for (const auto &entry : std::filesystem::directory_iterator(dir)) {
        if (entry.is_regular_file() && isPhoto(entry.path())) photos.push_back(entry.path());
    }
}

// edit_presets._slug: re.sub(r'[^A-Za-z0-9]+', '-', text).strip('-').lower()[:64].
// Built-in ids are builtin-<slug(stem)> (edit_presets.py:263).
std::string presetSlug(const std::string &text) {
    std::string out;
    auto alnum = [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    for (unsigned char c : text) {
        if (alnum(c)) out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
        else if (!out.empty() && out.back() != '-') out.push_back('-');
    }
    while (!out.empty() && out.front() == '-') out.erase(out.begin());
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.size() > 64) out.resize(64);
    return out.empty() ? "preset" : out;
}

std::string fileStem(const std::string &id) {
    std::string out = id;
    for (char &c : out) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            c = '_';
    }
    return out;
}

void setKey(fpk::editjson::Json &obj, const std::string &key, fpk::editjson::Json value) {
    for (auto &item : obj.o) {
        if (item.first == key) {
            item.second = std::move(value);
            return;
        }
    }
    obj.o.emplace_back(key, std::move(value));
}

void eraseKey(fpk::editjson::Json &obj, const std::string &key) {
    obj.o.erase(std::remove_if(obj.o.begin(), obj.o.end(), [&](const auto &item) { return item.first == key; }), obj.o.end());
}

void writeBytes(const std::filesystem::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("editSelfTest could not write " + pathUtf8(path));
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) throw std::runtime_error("editSelfTest could not write " + pathUtf8(path));
}

// editCopy.js presetBase. A preset starts from a clean grade.
fpk::editjson::Json presetBase() {
    fpk::editjson::Json base = jsonObj();
    const char *sliders[] = {"warmth", "tint", "exposure", "contrast", "highlights", "shadows", "whites", "blacks",
                             "texture", "clarity", "dehaze", "vibrance", "saturation", "fade", "vignette", "grain",
                             "highlightTone", "shadowTone"};
    for (const char *key : sliders) setKey(base, key, jsonNum(0));
    setKey(base, "hsl", jsonObj());
    fpk::editjson::Json curves = jsonObj();
    setKey(curves, "channel", jsonStr("luma"));
    setKey(base, "curves", std::move(curves));
    fpk::editjson::Json grading = jsonObj();
    setKey(grading, "blending", jsonNum(50));
    setKey(grading, "balance", jsonNum(0));
    setKey(base, "grading", std::move(grading));
    setKey(base, "parametric", jsonObj());
    setKey(base, "grayMixer", jsonObj());
    setKey(base, "masks", jsonArr());
    setKey(base, "maskAmount", jsonNum(100));
    setKey(base, "whiteBalance", jsonStr("asShot"));
    setKey(base, "profile", jsonStr("color"));
    setKey(base, "autoStyle", jsonStr(""));
    setKey(base, "autoScene", jsonStr(""));
    return base;
}

// editCopy.js presetEdit, then the case strength. Strength is not inside the preset, so it is set last.
fpk::editjson::Json presetPanel(const fpk::editjson::Json &values, int strength, const std::string &presetId) {
    fpk::editjson::Json panel = jsonObj();
    setKey(panel, "strength", jsonNum(100));
    setKey(panel, "whiteBalance", jsonStr("custom"));
    setKey(panel, "profile", jsonStr("color"));
    for (const auto &item : presetBase().o) setKey(panel, item.first, item.second);
    for (const auto &item : values.o) setKey(panel, item.first, item.second);
    setKey(panel, "preset", jsonStr(presetId));
    setKey(panel, "strength", jsonNum(strength));
    return panel;
}

std::string presetFile(const std::string &name, const std::filesystem::path &root, const std::filesystem::path &scratch) {
    const std::filesystem::path direct = root / (name + ".xmp");
    if (std::filesystem::is_regular_file(direct)) return pathUtf8(direct);
    const std::filesystem::path nested = root / "presets" / (name + ".xmp");
    if (std::filesystem::is_regular_file(nested)) return pathUtf8(nested);
    const BlobArray *blob = blobFind(std::string("preset/") + name + ".xmp");
    if (!blob) return {};
    std::filesystem::create_directories(scratch);
    const std::filesystem::path dest = scratch / (name + ".xmp");
    writeBytes(dest, blobUtf8(*blob));
    return pathUtf8(dest);
}

// resolve_preset (edit_presets.py:376) for a file that is not in the preset store.
// JPEG: a preset Kelvin does not move white balance. RAW: Kelvin becomes warmth, and that
// needs the camera as-shot neutral, which is not declared on a header here.
fpk::editjson::Json resolvedValues(const std::string &filePath, const std::string &photo, const std::string &presetId) {
    const fpk::editjson::Json parsed = fpk::editjson::parseJson(presetPanelJson(filePath));
    const fpk::editjson::Json *valuesNode = parsed.find("values");
    fpk::editjson::Json values = jsonObj();
    if (valuesNode && valuesNode->type == fpk::editjson::Json::Type::Object) values = *valuesNode;
    setKey(values, "preset", jsonStr(presetId));
    const fpk::editjson::Json *temperature = parsed.find("temperature");
    const bool hasKelvin = temperature && temperature->type == fpk::editjson::Json::Type::Number;
    if (!hasKelvin) return values;
    if (fpk::img::isRawPath(photo)) {
        throw std::runtime_error(
            "NOT-PORTED: resolve_preset (edit_presets.py:383) on a raw file needs "
            "camera_raw.as_shot_white (pipeline.py:90) then warmth_for and tint_for "
            "(xmp_write.py:416 and xmp_write.py:427); those functions are not declared");
    }
    eraseKey(values, "whiteBalance");
    return values;
}

void readAuto(const std::string &returned, std::map<std::string, AutoHit> &hits) {
    const fpk::editjson::Json body = fpk::editjson::parseJson(returned);
    if (body.type != fpk::editjson::Json::Type::Array)
        throw std::runtime_error("autoEvent did not return a JSON array of {path, values}");
    for (const fpk::editjson::Json &row : body.a) {
        if (row.type != fpk::editjson::Json::Type::Object) continue;
        const fpk::editjson::Json *path = row.find("path");
        if (!path || path->type != fpk::editjson::Json::Type::String) path = row.find("photo");
        if (!path || path->type != fpk::editjson::Json::Type::String) continue;
        AutoHit hit;
        const fpk::editjson::Json *values = row.find("values");
        if (!values || values->type != fpk::editjson::Json::Type::Object) {
            hit.error = "autoEvent row has no values object";
        } else {
            hit.ok = true;
            hit.panel = *values;
        }
        hits[slashKey(path->s)] = std::move(hit);
    }
}

void runOutputs(const std::string &photo, const std::string &panelText, const std::filesystem::path &xmpPath,
                const std::filesystem::path &pngPath) {
    writeBytes(xmpPath, sidecarText(photo, panelText));
    renderEdit(photo, panelText, pathUtf8(pngPath), kPreviewEdge);
}

CaseRow makeCase(const std::string &id, const std::string &photo, const std::string &kind, bool event, const std::string &preset,
                 bool hasStrength, int strength) {
    CaseRow row;
    row.id = id;
    row.photo = photo;
    row.kind = kind;
    row.event = event;
    row.preset = preset;
    row.hasStrength = hasStrength;
    row.strength = strength;
    row.status = "failed";
    return row;
}

void finishCase(CaseRow &row, const std::string &panelText, const std::filesystem::path &panelDir, const std::filesystem::path &xmpDir,
                const std::filesystem::path &pngDir) {
    const std::string stem = fileStem(row.id);
    const std::filesystem::path panelPath = panelDir / (stem + ".json");
    const std::filesystem::path xmpPath = xmpDir / (stem + ".xmp");
    const std::filesystem::path pngPath = pngDir / (stem + ".png");
    writeBytes(panelPath, panelText);
    runOutputs(row.photo, panelText, xmpPath, pngPath);
    row.status = "ran";
    row.panel = std::string("panels/") + stem + ".json";
    row.xmp = std::string("xmp/") + stem + ".xmp";
    row.png = std::string("png/") + stem + ".png";
}

fpk::editjson::Json caseJson(const CaseRow &row) {
    fpk::editjson::Json item = jsonObj();
    setKey(item, "id", jsonStr(row.id));
    setKey(item, "photo", jsonStr(row.photo));
    setKey(item, "kind", jsonStr(row.kind));
    setKey(item, "event", jsonBool(row.event));
    setKey(item, "preset", jsonStr(row.preset));
    if (row.hasStrength) setKey(item, "strength", jsonNum(row.strength));
    else setKey(item, "strength", fpk::editjson::Json{});
    setKey(item, "status", jsonStr(row.status));
    if (!row.error.empty()) setKey(item, "error", jsonStr(row.error));
    if (!row.panel.empty()) setKey(item, "panel", jsonStr(row.panel));
    if (!row.xmp.empty()) setKey(item, "xmp", jsonStr(row.xmp));
    if (!row.png.empty()) setKey(item, "png", jsonStr(row.png));
    return item;
}

}  // namespace

std::string editSelfTest(const std::string &inputDir, const std::string &outDir) {
    const std::filesystem::path root(inputDir);
    if (!std::filesystem::is_directory(root)) throw std::runtime_error("editSelfTest input directory is missing");
    std::vector<std::filesystem::path> photos;
    collectPhotos(root, photos);
    collectPhotos(root / "ARAW", photos);
    std::sort(photos.begin(), photos.end(), [](const std::filesystem::path &a, const std::filesystem::path &b) {
        return pathUtf8(a.filename()) < pathUtf8(b.filename());
    });

    const std::filesystem::path dest(outDir);
    const std::filesystem::path panelDir = dest / "panels";
    const std::filesystem::path xmpDir = dest / "xmp";
    const std::filesystem::path pngDir = dest / "png";
    const std::filesystem::path eventDir = dest / "event";
    const std::filesystem::path scratch = eventDir / "preset-src";
    std::filesystem::create_directories(panelDir);
    std::filesystem::create_directories(xmpDir);
    std::filesystem::create_directories(pngDir);
    std::filesystem::create_directories(eventDir);

    std::vector<std::string> paths;
    paths.reserve(photos.size());
    for (const auto &photo : photos) paths.push_back(pathUtf8(photo));

    // auto_event._run is one pass over the folder, not one isolated photo.
    // No photos: do not call autoEvent. An empty folder has an empty case list.
    std::map<std::string, AutoHit> hits;
    std::string autoError;
    if (!paths.empty()) {
        try {
            const std::string returned = autoEvent(paths, pathUtf8(eventDir), "{\"style\":\"natural\",\"strength\":\"medium\"}");
            readAuto(returned, hits);
        } catch (const std::exception &error) {
            autoError = error.what();
        }
    }

    std::vector<CaseRow> cases;
    std::string firstError;
    auto note = [&](CaseRow &row) {
        if (row.status != "ran" && firstError.empty()) firstError = row.error.empty() ? row.id : row.error;
    };

    for (size_t index = 0; index < photos.size(); ++index) {
        const std::string photo = paths[index];
        const std::string name = pathUtf8(photos[index].filename());
        CaseRow autoCase = makeCase("auto__" + name, photo, "auto", true, "", false, 0);
        if (!autoError.empty()) {
            autoCase.error = autoError;
        } else {
            const auto found = hits.find(slashKey(photo));
            if (found == hits.end()) {
                autoCase.error = "autoEvent returned no panel for this photo";
            } else if (!found->second.ok) {
                autoCase.error = found->second.error;
            } else {
                try {
                    finishCase(autoCase, dumpJson(found->second.panel), panelDir, xmpDir, pngDir);
                } catch (const std::exception &error) {
                    autoCase.error = error.what();
                }
            }
        }
        note(autoCase);
        cases.push_back(std::move(autoCase));

        for (int presetIndex = 0; presetIndex < kPresetCount; ++presetIndex) {
            const std::string preset = kPresets[presetIndex];
            const bool builtIn = presetIndex >= kBuiltInFrom;
            const std::string presetId = builtIn ? std::string("builtin-") + presetSlug(preset) : std::string();
            for (int strength : {100, 50}) {
                CaseRow row = makeCase("preset__" + name + "__" + preset + "__" + std::to_string(strength), photo, "preset", false, preset,
                                       true, strength);
                try {
                    const std::string file = presetFile(preset, root, scratch);
                    if (file.empty()) throw std::runtime_error("preset file missing: " + preset);
                    const fpk::editjson::Json panel = presetPanel(resolvedValues(file, photo, presetId), strength, presetId);
                    finishCase(row, dumpJson(panel), panelDir, xmpDir, pngDir);
                } catch (const std::exception &error) {
                    row.error = error.what();
                }
                note(row);
                cases.push_back(std::move(row));
            }
        }
    }

    bool ran = true;
    for (const CaseRow &row : cases)
        if (row.status != "ran") ran = false;
    fpk::editjson::Json manifest = jsonObj();
    setKey(manifest, "kind", jsonStr("edit-self-test"));
    setKey(manifest, "status", jsonStr(ran ? "done" : "partial"));
    setKey(manifest, "ran", jsonBool(ran));
    setKey(manifest, "maxEdge", jsonNum(kPreviewEdge));
    if (!ran) setKey(manifest, "reason", jsonStr(firstError.empty() ? "a case did not finish" : firstError));
    setKey(manifest, "photos", jsonNum(static_cast<double>(photos.size())));
    fpk::editjson::Json list = jsonArr();
    for (const CaseRow &row : cases) list.a.push_back(caseJson(row));
    setKey(manifest, "cases", std::move(list));
    const std::string json = dumpJson(manifest);
    writeBytes(dest / "manifest.json", json);
    return json;
}

}  // namespace fpk::edit
