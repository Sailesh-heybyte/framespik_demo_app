#include "edit_api.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "auto_settings.h"
#include "auto_scene_notes.h"
#include "curves.h"
#include "working_space.h"
#include "edit_blob.h"
#include "edit_presets.h"
#include "edit_source.h"
#include "event_memory.h"
#include "grade.h"
#include "jpeg_file.h"
#include "json_dump.h"
#include "json_util.h"
#include "local_ops.h"
#include "lr_response.h"
#include "panel.h"
#include "pil_image.h"
#include "subject_matte.h"
#include "xmp_write.h"

namespace fpk::edit {

namespace {

fpk::editjson::Json objectOrThrow(const std::string &text) {
    if (text.empty()) {
        fpk::editjson::Json empty;
        empty.type = fpk::editjson::Json::Type::Object;
        return empty;
    }
    return fpk::editjson::parseJson(text);
}

bool hasSlider(const fpk::editjson::Json &edit) {
    for (const char *key : {"warmth", "tint", "exposure", "contrast", "highlights", "shadows", "whites", "blacks", "clarity",
                            "vibrance", "saturation", "texture", "dehaze", "fade", "grain", "strength"})
        if (edit.find(key)) return true;
    return false;
}

}  // namespace

void setEditDataPath(const std::string &path) {
    loadEditBlob(path);
    forgetResponse();
    forgetTuning();
    std::string dir = path;
    const auto slash = dir.find_last_of("/\\");
    if (slash == std::string::npos) dir.clear();
    else dir.resize(slash);
    setPeopleModelPath((dir.empty() ? std::string() : dir + "/") + "people-parts.fpkm");
}

std::string listPresets() { return dumpJson(builtInPresets()); }

std::string importPreset(const std::string &filePath) {
    try {
        return dumpJson(presetFromFile(filePath));
    } catch (const PresetError &error) {
        throw std::runtime_error(error.what());
    }
}

std::string presetJsonForFile(const std::string &filePath) { return importPreset(filePath); }

namespace {

std::string hexFloat(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08x", bits);
    return buf;
}

void appendMat(std::string &out, const cv::Mat &mat) {
    if (mat.channels() == 1) {
        for (int y = 0; y < mat.rows; ++y) {
            const float *row = mat.ptr<float>(y);
            for (int x = 0; x < mat.cols; ++x) out += hexFloat(row[x]);
        }
        return;
    }
    for (int y = 0; y < mat.rows; ++y) {
        const cv::Vec3f *row = mat.ptr<cv::Vec3f>(y);
        for (int x = 0; x < mat.cols; ++x)
            for (int c = 0; c < 3; ++c) out += hexFloat(row[x][c]);
    }
}

}  // namespace

std::string spaceProbe() {
    cv::Mat rgb(2, 2, CV_32FC3);
    rgb.at<cv::Vec3f>(0, 0) = cv::Vec3f(0.f, 0.04f, 0.5f);
    rgb.at<cv::Vec3f>(0, 1) = cv::Vec3f(1.f, 0.2f, 0.8f);
    rgb.at<cv::Vec3f>(1, 0) = cv::Vec3f(0.003f, 0.04045f, 0.04046f);
    rgb.at<cv::Vec3f>(1, 1) = cv::Vec3f(0.0031308f, 0.5f, 1.2f);
    std::string out;
    auto line = [&](const char *name, const cv::Mat &mat) {
        out += name;
        out.push_back(' ');
        appendMat(out, mat);
        out.push_back('\n');
    };
    line("decode-srgb", decodeSpace(rgb, SRGB));
    line("encode-srgb", encodeSpace(rgb, SRGB));
    line("decode-prophoto", decodeSpace(rgb, PROPHOTO));
    line("encode-prophoto", encodeSpace(rgb, PROPHOTO));
    line("luma-srgb", lumaSpace(rgb, SRGB));
    line("luma-prophoto", lumaSpace(rgb, PROPHOTO));
    const cv::Mat wide = fromSrgb(rgb, PROPHOTO);
    line("from-srgb", wide);
    line("to-srgb", toSrgb(wide, PROPHOTO));
    return out;
}

std::string curveProbe(const std::string &text) {
    std::map<std::string, CurvePoints> curves;
    const std::vector<int> *paraPtr = nullptr;
    std::vector<int> para;
    if (text.rfind("para:", 0) == 0) {
        std::stringstream stream(text.substr(5));
        std::string piece;
        while (std::getline(stream, piece, ',')) para.push_back(std::atoi(piece.c_str()));
        paraPtr = &para;
    } else {
        curves = parseCurve(text);
    }
    const auto tables = curveTables(curves, paraPtr);
    std::string out;
    for (const char *name : {"luma", "red", "green", "blue"}) {
        const auto it = tables.find(name);
        if (it == tables.end()) continue;
        out += name;
        out.push_back(' ');
        for (float value : it->second) out += hexFloat(value);
        out.push_back('\n');
    }
    if (out.empty()) out = "none\n";
    return out;
}

std::string renderEdit(const std::string &photoPath, const std::string &panelJson, const std::string &outPath, int maxEdge) {
    const fpk::editjson::Json panel = objectOrThrow(panelJson);
    std::string curve;
    std::string develop;
    fpk::editjson::Json grade = panel;
    const auto *developNode = panel.find("develop");
    const auto *curveNode = panel.find("curve");
    if (developNode && developNode->type == fpk::editjson::Json::Type::String) develop = developNode->s;
    if (curveNode && curveNode->type == fpk::editjson::Json::Type::String) curve = curveNode->s;
    if (develop.empty() && curve.empty() && (panel.find("profile") || panel.find("hsl") || panel.find("curves") || panel.find("lightOn"))) {
        const EngineInputs inputs = panelToEngine(panel);
        grade = inputs.grade;
        curve = inputs.curve;
        develop = inputs.develop;
    } else if (develop.empty() && hasSlider(panel)) {
        grade = panel;
    }
    int sourceEdge = 0;
    std::string source;
    const std::string base = panel.str("base").empty() ? panel.str("profile") : panel.str("base");
    const cv::Mat rgb = openForEdit(photoPath, maxEdge, base.empty() ? "color" : base, &sourceEdge, &source);
    const cv::Mat finished = applyGrade(rgb, grade, curve, develop, sourceEdge);
    img::PilImage image = img::PilImage::fromRgb(finished.data, finished.cols, finished.rows, static_cast<int>(finished.step));
    const auto bytes = img::encodeJpegLikePillow(image, 75);
    std::ofstream out(outPath, std::ios::binary);
    if (!out) throw std::runtime_error("renderEdit could not write the JPEG");
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return std::string("{\"width\":") + std::to_string(finished.cols) + ",\"height\":" + std::to_string(finished.rows) + ",\"source\":\"" +
           (source.empty() ? "jpeg" : source) + "\"}";
}

std::string sidecarText(const std::string &photoPath, const std::string &panelJson) {
    return xmpPacket(photoPath, objectOrThrow(panelJson));
}

std::string autoEvent(const std::vector<std::string> &photos, const std::string &eventDir, const std::string &optionsJson) {
    const fpk::editjson::Json options = objectOrThrow(optionsJson);
    std::string style = options.str("style");
    if (style.empty()) style = "natural";
    std::string strength = options.str("strength");
    if (strength.empty()) strength = "medium";
    // auto_event._run: every photo is noted, then the maps are warmed, then memory is loaded,
    // then photos are edited in memory-time then name order.
    for (const std::string &photo : photos) noteScene(photo, &eventDir);
    warmSceneMaps(photos, &eventDir);
    eventMemoryLoad(eventDir);
    std::vector<std::string> ordered = photos;
    std::sort(ordered.begin(), ordered.end());
    for (const std::string &photo : ordered) autoValues(photo, style, strength);
    return "[]";
}

bool writeSplineTable(const std::string &curveText, const std::string &outF32) {
    const auto curves = parseCurve(curveText);
    const auto tables = curveTables(curves, nullptr);
    std::vector<float> bytes;
    for (const auto &table : tables) bytes.insert(bytes.end(), table.second.begin(), table.second.end());
    std::ofstream out(outF32, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size() * sizeof(float)));
    return static_cast<bool>(out);
}

bool writeComposedLut(const std::string &stagesJson, const std::string &outF32) {
    const fpk::editjson::Json stages = fpk::editjson::parseJson(stagesJson);
    std::vector<Stage> parsed;
    if (stages.type == fpk::editjson::Json::Type::Array) {
        for (const auto &item : stages.a) {
            if (item.type != fpk::editjson::Json::Type::Array || item.a.size() < 2) continue;
            Stage stage;
            stage.key = item.a[0].s;
            stage.value = item.a[1].n;
            parsed.push_back(stage);
        }
    }
    const auto lut = compose(parsed);
    if (!lut) return false;
    std::ofstream out(outF32, std::ios::binary);
    if (!out || lut->tiles.empty()) return false;
    out.write(reinterpret_cast<const char *>(lut->tiles.data), static_cast<std::streamsize>(lut->tiles.total() * lut->tiles.elemSize()));
    return static_cast<bool>(out);
}

namespace {

std::string pathUtf8(const std::filesystem::path &path) {
    const auto raw = path.u8string();
    std::string out(raw.size(), '\0');
    for (size_t i = 0; i < raw.size(); ++i) out[i] = static_cast<char>(raw[i]);
    return out;
}

std::string jsonEscape(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

bool isPhoto(const std::filesystem::path &path) {
    std::string ext = path.extension().string();
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".cr3" || ext == ".arw" || ext == ".dng" ||
           ext == ".nef" || ext == ".raf" || ext == ".rw2";
}

void collectPhotos(const std::filesystem::path &dir, std::vector<std::filesystem::path> &photos) {
    if (!std::filesystem::is_directory(dir)) return;
    for (const auto &entry : std::filesystem::directory_iterator(dir)) {
        if (entry.is_regular_file() && isPhoto(entry.path())) photos.push_back(entry.path());
    }
}

}  // namespace

std::string editSelfTest(const std::string &inputDir, const std::string &outDir) {
    // Skeleton only. renderEdit, autoEvent, and sidecarText stay uncalled until their compares are 0.
    const std::filesystem::path root(inputDir);
    if (!std::filesystem::is_directory(root)) throw std::runtime_error("editSelfTest input directory is missing");
    std::vector<std::filesystem::path> photos;
    collectPhotos(root, photos);
    collectPhotos(root / "ARAW", photos);
    std::sort(photos.begin(), photos.end(), [](const std::filesystem::path &a, const std::filesystem::path &b) {
        return pathUtf8(a.filename()) < pathUtf8(b.filename());
    });
    static const char *kPresets[] = {
        "A3", "B11", "B17", "B25", "B40", "B45", "Sy 4", "Sy 10", "Wedding 4", "Wedding 16",
        "filmic-daylight-hdr", "autumn-portrait", "Interstellar", "T&O", "night-blue",
    };
    std::string json = "{\"kind\":\"edit-self-test\",\"status\":\"skeleton\",\"ran\":false,\"reason\":"
                       "\"cases are listed only; no panel, XMP, or pixels are written\","
                       "\"photos\":" +
                       std::to_string(photos.size()) + ",\"cases\":[";
    bool first = true;
    auto add = [&](const std::string &piece) {
        if (!first) json.push_back(',');
        first = false;
        json += piece;
    };
    for (const auto &photo : photos) {
        const std::string name = jsonEscape(pathUtf8(photo.filename()));
        const std::string full = jsonEscape(pathUtf8(photo));
        add("{\"id\":\"auto__" + name + "\",\"photo\":\"" + full +
            "\",\"kind\":\"auto\",\"event\":true,\"preset\":\"\",\"strength\":null,\"status\":\"not-run\"}");
        for (const char *preset : kPresets) {
            const std::string presetJson = jsonEscape(preset);
            for (int strength : {100, 50}) {
                add("{\"id\":\"preset__" + name + "__" + presetJson + "__" + std::to_string(strength) + "\",\"photo\":\"" + full +
                    "\",\"kind\":\"preset\",\"event\":false,\"preset\":\"" + presetJson + "\",\"strength\":" + std::to_string(strength) +
                    ",\"status\":\"not-run\"}");
            }
        }
    }
    json += "]}";
    const std::filesystem::path dest(outDir);
    std::filesystem::create_directories(dest);
    std::ofstream out(dest / "manifest.json", std::ios::binary);
    if (!out) throw std::runtime_error("editSelfTest could not write manifest.json");
    out << json;
    return json;
}

}  // namespace fpk::edit
