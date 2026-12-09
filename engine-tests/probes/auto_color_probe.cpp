// edit-write: desktop auto_color.py plan, tone, preview, and write_corrected.
//
//   edit-write <photo> <preset> <out.jpg>
//   edit-write plan <in.px> <strength> <fixes.json>
//   edit-write table <in.px> <strength> <fixes.json> <out.bin>
//   edit-write tone <in.px> <out.px> <strength> <fixes.json>
//   edit-write preview <photo> <out.png> <strength> <maxEdge> <corrected 0|1>
//                      <fixes.json> <portrait.json> <grade.json> <curve.txt> <develop.txt>
//   edit-write file <photo> <strength> <fixes.json>
//   edit-write json <in.px> <strength> <fixes.json>
//   edit-write norm <strength> <fixes.json>
//   edit-write folder <path>
//   edit-write write <photo> <out.jpg> <strength> <fixes.json> <portrait.json> <grade.json> <curve.txt> <develop.txt>
//
// "-" is Python None for strength, fixes, portrait, grade, curve, and develop.
// A fixes file is null, or a JSON array of strings. null and "-" are None
// (the first three fixes). [] is an empty set.
//
// <preset> in the first form:
//   low / medium / high, after strip and lower, and not a path: that strength.
//     Fixes, portrait, grade, curve, and develop stay None.
//   An existing .xmp, .lrtemplate, or .dng: preset_from_file, then panel_to_engine
//     on the row's values. Strength is medium.
//   An existing .json object with "autoColor": true:
//     {strength, fixes, portrait, grade, curve, develop}. Missing and null are None.
//     grade and portrait are the engine dicts, not panel values.
//   Any other .json object: if it has name, id, or source and a values object,
//     panel_to_engine(values); otherwise panel_to_engine on the object.
//     Strength is medium.
//   A token that looks like a file (slash, or those suffixes) and is missing: error.
//
// Plan lines are six little-endian float64 hex values: gains, black, white, gamma.
// json prints json.dumps(plan.to_json()). tone is a .px file. preview is a PNG.
// table is 768 raw bytes. write and the first form also print the plan line.
#include "registry.h"
#include "io.h"

#include "auto_color.h"
#include "edit_presets.h"
#include "panel.h"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace {

int fail(const std::string &message) {
    std::cerr << message << '\n';
    return 1;
}

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool endsWithIgnoreCase(const std::string &text, const char *suffix) {
    const std::size_t n = std::strlen(suffix);
    if (text.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char a = static_cast<unsigned char>(text[text.size() - n + i]);
        const unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

bool looksLikeFile(const std::string &text) {
    if (text.find('/') != std::string::npos || text.find('\\') != std::string::npos) return true;
    return endsWithIgnoreCase(text, ".xmp") || endsWithIgnoreCase(text, ".json") ||
           endsWithIgnoreCase(text, ".lrtemplate") || endsWithIgnoreCase(text, ".dng");
}

std::string trimmedLower(const std::string &text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    while (begin < end && space(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && space(static_cast<unsigned char>(text[end - 1]))) --end;
    std::string out = text.substr(begin, end - begin);
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool isStrengthWord(const std::string &text) {
    const std::string name = trimmedLower(text);
    return name == "low" || name == "medium" || name == "high";
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream hs(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    if (!(hs >> height >> width >> channels >> dtype)) throw std::runtime_error("bad px header");
    if (dtype != "u8" || channels != 3) throw std::runtime_error("auto_color px is uint8 RGB");
    if (height < 0 || width < 0) throw std::runtime_error("px size");
    const std::size_t bytes = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * 3;
    std::string body(bytes, '\0');
    in.read(&body[0], static_cast<std::streamsize>(bytes));
    if (static_cast<std::size_t>(in.gcount()) != bytes) throw std::runtime_error("truncated px");
    cv::Mat image(height, width, CV_8UC3);
    if (!body.empty()) std::memcpy(image.data, body.data(), bytes);
    return image;
}

void printPlan(const fpk::edit::ColorPlan &plan) {
    const double values[6] = {plan.gains[0], plan.gains[1], plan.gains[2], plan.black, plan.white, plan.gamma};
    fpk::probe::writeFloat64Hex(std::cout, values, 6);
    std::cout << '\n';
}

std::optional<std::string> readStrength(const std::string &text) {
    if (text == "-") return std::nullopt;
    return text;
}

std::optional<std::vector<std::string>> readFixes(const std::string &path) {
    if (path == "-") return std::nullopt;
    const fpk::editjson::Json json = fpk::editjson::parseJson(readFile(path));
    if (json.type == fpk::editjson::Json::Type::Null) return std::nullopt;
    if (json.type != fpk::editjson::Json::Type::Array) throw std::runtime_error("fixes are not a JSON array");
    std::vector<std::string> out;
    for (const fpk::editjson::Json &item : json.a) {
        if (item.type != fpk::editjson::Json::Type::String) throw std::runtime_error("a fix name is not a string");
        out.push_back(item.s);
    }
    return out;
}

std::optional<fpk::editjson::Json> readObject(const std::string &path, const char *what) {
    if (path == "-") return std::nullopt;
    const fpk::editjson::Json json = fpk::editjson::parseJson(readFile(path));
    if (json.type == fpk::editjson::Json::Type::Null) return std::nullopt;
    if (json.type != fpk::editjson::Json::Type::Object)
        throw std::runtime_error(std::string(what) + " is not a JSON object");
    return json;
}

std::optional<std::string> readText(const std::string &path) {
    if (path == "-") return std::nullopt;
    return readFile(path);
}

struct Request {
    std::optional<std::string> strength;
    std::optional<std::vector<std::string>> fixes;
    std::optional<fpk::editjson::Json> portrait;
    std::optional<fpk::editjson::Json> grade;
    std::optional<std::string> curve;
    std::optional<std::string> develop;
};

Request fromPanel(const fpk::editjson::Json &edit) {
    if (edit.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("panel values are not an object");
    const fpk::edit::EngineInputs inputs = fpk::edit::panelToEngine(edit);
    Request req;
    req.strength = std::string("medium");
    req.grade = inputs.grade;
    req.curve = inputs.curve;
    req.develop = inputs.develop;
    return req;
}

std::optional<std::string> stringField(const fpk::editjson::Json &obj, const char *key) {
    const fpk::editjson::Json *value = obj.find(key);
    if (!value || value->type == fpk::editjson::Json::Type::Null) return std::nullopt;
    if (value->type != fpk::editjson::Json::Type::String) throw std::runtime_error(std::string(key) + " is not a string");
    return value->s;
}

std::optional<fpk::editjson::Json> objectField(const fpk::editjson::Json &obj, const char *key) {
    const fpk::editjson::Json *value = obj.find(key);
    if (!value || value->type == fpk::editjson::Json::Type::Null) return std::nullopt;
    if (value->type != fpk::editjson::Json::Type::Object) throw std::runtime_error(std::string(key) + " is not an object");
    return *value;
}

std::optional<std::vector<std::string>> fixesField(const fpk::editjson::Json &obj) {
    const fpk::editjson::Json *value = obj.find("fixes");
    if (!value || value->type == fpk::editjson::Json::Type::Null) return std::nullopt;
    if (value->type != fpk::editjson::Json::Type::Array) throw std::runtime_error("fixes are not a JSON array");
    std::vector<std::string> out;
    for (const fpk::editjson::Json &item : value->a) {
        if (item.type != fpk::editjson::Json::Type::String) throw std::runtime_error("a fix name is not a string");
        out.push_back(item.s);
    }
    return out;
}

Request fromAutoColor(const fpk::editjson::Json &obj) {
    Request req;
    req.strength = stringField(obj, "strength");
    req.fixes = fixesField(obj);
    req.portrait = objectField(obj, "portrait");
    req.grade = objectField(obj, "grade");
    req.curve = stringField(obj, "curve");
    req.develop = stringField(obj, "develop");
    return req;
}

Request fromPreset(const std::string &token) {
    if (!looksLikeFile(token) && isStrengthWord(token)) {
        Request req;
        req.strength = token;
        return req;
    }
    const std::filesystem::path path(token);
    std::error_code error;
    const bool file = std::filesystem::is_regular_file(path, error);
    if (looksLikeFile(token) && (error || !file)) throw std::runtime_error("preset file is missing: " + token);
    if (!file) throw std::runtime_error("preset is not a strength or a preset file: " + token);
    if (endsWithIgnoreCase(token, ".json")) {
        const fpk::editjson::Json json = fpk::editjson::parseJson(readFile(token));
        if (json.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("preset JSON is not an object");
        const fpk::editjson::Json *flag = json.find("autoColor");
        if (flag && flag->type == fpk::editjson::Json::Type::Bool && flag->b) return fromAutoColor(json);
        const bool row = json.find("name") || json.find("id") || json.find("source");
        const fpk::editjson::Json *values = json.find("values");
        if (row && values && values->type == fpk::editjson::Json::Type::Object) return fromPanel(*values);
        return fromPanel(json);
    }
    if (!(endsWithIgnoreCase(token, ".xmp") || endsWithIgnoreCase(token, ".lrtemplate") ||
          endsWithIgnoreCase(token, ".dng"))) {
        throw std::runtime_error("preset file is not .xmp, .json, .lrtemplate, or .dng");
    }
    const fpk::editjson::Json row = fpk::edit::presetFromFile(token);
    const fpk::editjson::Json *values = row.find("values");
    if (!values || values->type != fpk::editjson::Json::Type::Object) {
        fpk::editjson::Json empty;
        empty.type = fpk::editjson::Json::Type::Object;
        return fromPanel(empty);
    }
    return fromPanel(*values);
}

int writeRequest(const std::string &photo, const std::string &dest, const Request &req) {
    const fpk::edit::ColorPlan plan = fpk::edit::writeCorrected(photo, dest, req.strength, req.fixes, req.portrait,
                                                                req.grade, req.curve, req.develop);
    printPlan(plan);
    return 0;
}

}  // namespace

int editWrite(int argc, char **argv) {
    try {
        if (argc < 3) return fail("usage: edit-write <photo> <preset> <out.jpg>");
        const std::string cmd = argv[2];
        if (cmd == "plan") {
            if (argc != 6) return fail("usage: edit-write plan <in.px> <strength> <fixes.json>");
            const fpk::edit::ColorPlan plan =
                fpk::edit::planForPixels(readPx(argv[3]), readStrength(argv[4]), readFixes(argv[5]));
            printPlan(plan);
            return 0;
        }
        if (cmd == "table") {
            if (argc != 7) return fail("usage: edit-write table <in.px> <strength> <fixes.json> <out.bin>");
            const std::vector<int> table = fpk::edit::curveTable(
                fpk::edit::planForPixels(readPx(argv[3]), readStrength(argv[4]), readFixes(argv[5])));
            if (table.size() != 768) throw std::runtime_error("curve table is not 768 entries");
            std::uint8_t bytes[768];
            for (int i = 0; i < 768; ++i) bytes[i] = static_cast<std::uint8_t>(table[static_cast<std::size_t>(i)]);
            std::ofstream out(argv[6], std::ios::binary);
            if (!out) throw std::runtime_error(std::string("could not write ") + argv[6]);
            out.write(reinterpret_cast<const char *>(bytes), 768);
            if (!out) throw std::runtime_error(std::string("could not write ") + argv[6]);
            return 0;
        }
        if (cmd == "tone") {
            if (argc != 7) return fail("usage: edit-write tone <in.px> <out.px> <strength> <fixes.json>");
            const cv::Mat out = fpk::edit::_applyTone(readPx(argv[3]), readStrength(argv[5]),
                                                      fpk::edit::normalizeFixes(readFixes(argv[6])));
            fpk::probe::writePx(argv[4], out);
            return 0;
        }
        if (cmd == "preview") {
            if (argc != 13)
                return fail("usage: edit-write preview <photo> <out.png> <strength> <maxEdge> <corrected> <fixes.json> "
                            "<portrait.json> <grade.json> <curve.txt> <develop.txt>");
            const int corrected = std::stoi(argv[7]);
            if (corrected != 0 && corrected != 1) throw std::runtime_error("corrected is 0 or 1");
            const cv::Mat out = fpk::edit::correctedPreview(argv[3], readStrength(argv[5]), std::stoi(argv[6]),
                                                            corrected == 1, readFixes(argv[8]), readObject(argv[9], "portrait"),
                                                            readObject(argv[10], "grade"), readText(argv[11]), readText(argv[12]));
            fpk::probe::writePng(argv[4], out);
            return 0;
        }
        if (cmd == "file") {
            if (argc != 6) return fail("usage: edit-write file <photo> <strength> <fixes.json>");
            printPlan(fpk::edit::planForFile(argv[3], readStrength(argv[4]), readFixes(argv[5])));
            return 0;
        }
        if (cmd == "json") {
            if (argc != 6) return fail("usage: edit-write json <in.px> <strength> <fixes.json>");
            const fpk::edit::ColorPlan plan =
                fpk::edit::planForPixels(readPx(argv[3]), readStrength(argv[4]), readFixes(argv[5]));
            std::cout << fpk::edit::dumps(plan.toJson()) << '\n';
            return 0;
        }
        if (cmd == "norm") {
            if (argc != 5) return fail("usage: edit-write norm <strength> <fixes.json>");
            const std::string strength = fpk::edit::normalizeStrength(readStrength(argv[3]));
            const std::set<std::string> fixes = fpk::edit::normalizeFixes(readFixes(argv[4]));
            std::cout << "strength " << strength << '\n' << "fixes";
            for (const std::string &name : fixes) std::cout << ' ' << name;
            std::cout << '\n';
            return 0;
        }
        if (cmd == "folder") {
            if (argc != 4) return fail("usage: edit-write folder <path>");
            std::cout << fpk::edit::outputFolderFor(argv[3]) << '\n';
            return 0;
        }
        if (cmd == "write") {
            if (argc != 11)
                return fail("usage: edit-write write <photo> <out.jpg> <strength> <fixes.json> <portrait.json> "
                            "<grade.json> <curve.txt> <develop.txt>");
            Request req;
            req.strength = readStrength(argv[5]);
            req.fixes = readFixes(argv[6]);
            req.portrait = readObject(argv[7], "portrait");
            req.grade = readObject(argv[8], "grade");
            req.curve = readText(argv[9]);
            req.develop = readText(argv[10]);
            return writeRequest(argv[3], argv[4], req);
        }
        if (argc != 5) return fail("usage: edit-write <photo> <preset> <out.jpg>");
        return writeRequest(argv[2], argv[4], fromPreset(argv[3]));
    } catch (const std::exception &err) {
        return fail(err.what());
    }
}

FPK_PROBE("edit-write", editWrite);
