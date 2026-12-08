#include "edit_presets.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <regex>

#include "crs_settings.h"
#include "edit_blob.h"
#include "edit_profiles.h"
#include "json_dump.h"
#include "npy.h"

namespace fpk::edit {

namespace {

std::string slug(std::string text) {
    std::string out;
    for (char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!out.empty() && out.back() != '-') out += '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.size() > 64) out.resize(64);
    return out.empty() ? "preset" : out;
}

std::string cleanName(const std::string &name) {
    std::string text;
    bool space = false;
    for (char c : name) {
        if (c == ' ' || c == '\t' || c == '\n') {
            if (!text.empty()) space = true;
            continue;
        }
        if (space) {
            text += ' ';
            space = false;
        }
        text += c;
    }
    if (text.empty()) throw PresetError("Give the preset a name.");
    if (text.size() > 80) text.resize(80);
    return text;
}

fpk::editjson::Json presetValues(const std::map<std::string, std::string> &found,
                                 const std::map<std::string, std::vector<std::pair<int, int>>> &curves,
                                 const fpk::editjson::Json &look) {
    fpk::editjson::Json values = panelFromFields(found, curves);
    values.o.erase(std::remove_if(values.o.begin(), values.o.end(), [](const auto &item) { return item.first == "monochrome"; }),
                   values.o.end());
    const bool grayscale = found.count("ConvertToGrayscale") && [&] {
        std::string flag = found.at("ConvertToGrayscale");
        for (char &c : flag) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return flag == "true";
    }();
    std::string profile = look.type == fpk::editjson::Json::Type::Object ? profileIdForLook(look) : std::string();
    if (profile.empty() && found.count("CameraProfile")) {
        std::string camera = found.at("CameraProfile");
        for (char &c : camera) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::pair<const char *, const char *> named[] = {
            {"adobe color", "color"}, {"adobe standard", "standard"}, {"adobe neutral", "neutral"},
            {"adobe portrait", "portrait"}, {"adobe vivid", "vivid"}, {"adobe landscape", "landscape"},
            {"adobe monochrome", "monochrome"}};
        for (const auto &row : named)
            if (camera == row.first) profile = row.second;
    }
    if (!profile.empty()) {
        fpk::editjson::Json id;
        id.type = fpk::editjson::Json::Type::String;
        id.s = profile;
        values.o.emplace_back("profile", id);
    } else if (grayscale) {
        fpk::editjson::Json id;
        id.type = fpk::editjson::Json::Type::String;
        id.s = "monochrome";
        values.o.emplace_back("profile", id);
    }
    return values;
}

fpk::editjson::Json publicPreset(const std::string &id, const std::string &name, const std::string &group, const std::string &source,
                                 const fpk::editjson::Json &values) {
    fpk::editjson::Json row;
    row.type = fpk::editjson::Json::Type::Object;
    auto str = [](const std::string &text) {
        fpk::editjson::Json n;
        n.type = fpk::editjson::Json::Type::String;
        n.s = text;
        return n;
    };
    row.o = {{"id", str(id)}, {"name", str(name)}, {"group", str(group)}, {"source", str(source)}, {"values", values}};
    if (source != "builtIn") {
        fpk::editjson::Json flag;
        flag.type = fpk::editjson::Json::Type::Bool;
        flag.b = true;
        row.o.emplace_back("deletable", flag);
    }
    return row;
}

std::string unescape(std::string text) {
    text = std::regex_replace(text, std::regex("&amp;"), "&");
    text = std::regex_replace(text, std::regex("&lt;"), "<");
    text = std::regex_replace(text, std::regex("&gt;"), ">");
    text = std::regex_replace(text, std::regex("&quot;"), "\"");
    return text;
}

fpk::editjson::Json fromXmp(const std::string &content, const std::string &fallback, const std::string &source, const std::string &group) {
    const PacketParts packet = readPacket(content);
    if (packet.fields.empty()) throw PresetError("That file is not a Lightroom preset.");
    auto type = packet.fields.find("PresetType");
    if (type != packet.fields.end() && type->second == "Look") throw PresetError("That file is a profile. Import it from the Color Profile menu.");
    if (type != packet.fields.end()) {
        std::string folded = type->second;
        for (char &c : folded) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (folded == "look") throw PresetError("That file is a profile. Import it from the Color Profile menu.");
    }
    std::smatch nameMatch;
    const std::regex nameRe("<crs:Name>\\s*<rdf:Alt>\\s*<rdf:li[^>]*>([^<]+)</rdf:li>");
    std::string name = fallback;
    if (std::regex_search(content, nameMatch, nameRe)) name = unescape(nameMatch[1].str());
    const fpk::editjson::Json values = presetValues(packet.fields, packet.curves, packet.look);
    if (values.o.empty() && !packet.fields.count("Temperature")) throw PresetError("That preset carries no settings the panel can use.");
    return publicPreset("", cleanName(name), group, source, values);
}

}  // namespace

fpk::editjson::Json builtInPresets() {
    fpk::editjson::Json list;
    list.type = fpk::editjson::Json::Type::Array;
    std::vector<std::string> names = blobNames();
    std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) {
        auto lower = [](std::string t) {
            for (char &c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return t;
        };
        return lower(a) < lower(b);
    });
    for (const std::string &name : names) {
        if (name.rfind("preset/", 0) != 0) continue;
        const std::string file = name.substr(7);
        if (file.size() < 4 || file.substr(file.size() - 4) != ".xmp") continue;
        const BlobArray *blob = blobFind(name);
        if (!blob) continue;
        try {
            fpk::editjson::Json row = fromXmp(blobUtf8(*blob), file.substr(0, file.size() - 4), "builtIn", "Framespik");
            const std::string id = "builtin-" + slug(file.substr(0, file.size() - 4));
            for (auto &item : row.o)
                if (item.first == "id") item.second.s = id;
            list.a.push_back(std::move(row));
        } catch (const PresetError &) {
        }
    }
    return list;
}

std::string settingsBlock(const std::string &content) {
    const std::regex startRe(R"lua(\bsettings\s*=\s*\{)lua");
    std::smatch start;
    if (!std::regex_search(content, start, startRe)) return {};
    int depth = 1;
    size_t index = static_cast<size_t>(start.position() + start.length());
    while (index < content.size() && depth) {
        const char c = content[index];
        if (c == '{') ++depth;
        else if (c == '}') --depth;
        else if (c == '"') {
            const auto closing = content.find('"', index + 1);
            index = closing == std::string::npos ? content.size() : closing;
        }
        ++index;
    }
    const size_t begin = static_cast<size_t>(start.position() + start.length());
    return content.substr(begin, index > begin ? index - begin - 1 : 0);
}

fpk::editjson::Json fromLua(const std::string &content, const std::string &fallback) {
    const std::string body = settingsBlock(content);
    std::map<std::string, std::string> found;
    std::map<std::string, std::vector<std::pair<int, int>>> curves;
    const std::regex tableRe(R"lua((\w+)\s*=\s*\{([^{}]*)\})lua");
    for (auto it = std::sregex_iterator(body.begin(), body.end(), tableRe); it != std::sregex_iterator(); ++it) {
        const std::string key = (*it)[1].str();
        std::string channel;
        for (int i = 0; i < 4; ++i)
            if (key == kCurveCrs[i]) channel = kCurveKeys[i];
        if (channel.empty()) continue;
        const std::regex numRe(R"(-?\d+(?:\.\d+)?)");
        const std::string table = (*it)[2].str();
        std::vector<int> numbers;
        for (auto n = std::sregex_iterator(table.begin(), table.end(), numRe); n != std::sregex_iterator(); ++n)
            numbers.push_back(static_cast<int>(fpk::npy::pyRoundInt(std::strtod((*n)[0].str().c_str(), nullptr))));
        std::vector<std::pair<int, int>> pairs;
        for (size_t i = 0; i + 1 < numbers.size(); i += 2) pairs.emplace_back(numbers[i], numbers[i + 1]);
        curves[channel] = pairs;
    }
    const std::regex valueRe(R"lua((\w+)\s*=\s*(?:"([^"]*)"|(-?\d+(?:\.\d+)?)|(true|false))\s*(?=,|\}|\n|$))lua");
    const char *skip[] = {"PresetType", "UUID", "Cluster", "Version", "ProcessVersion", "HasSettings"};
    for (auto it = std::sregex_iterator(body.begin(), body.end(), valueRe); it != std::sregex_iterator(); ++it) {
        const std::string key = (*it)[1].str();
        bool ignored = false;
        for (const char *name : skip)
            if (key == name) ignored = true;
        for (int i = 0; i < 4; ++i)
            if (key == kCurveCrs[i]) ignored = true;
        if (ignored) continue;
        if ((*it)[4].matched) found[key] = (*it)[4].str() == "true" ? "True" : "False";
        else if ((*it)[3].matched) found[key] = (*it)[3].str();
        else found[key] = (*it)[2].str();
    }
    if (found.empty() && curves.empty()) throw PresetError("That file is not a Lightroom preset.");
    std::smatch title;
    std::string name = fallback;
    if (std::regex_search(content, title, std::regex(R"lua(\btitle\s*=\s*"([^"]+)")lua"))) name = title[1].str();
    fpk::editjson::Json look;
    look.type = fpk::editjson::Json::Type::Object;
    const fpk::editjson::Json values = presetValues(found, curves, look);
    if (values.o.empty() && !found.count("Temperature")) throw PresetError("That preset carries no settings the panel can use.");
    return publicPreset("", cleanName(name), "Your presets", "imported", values);
}

std::string dngToXmp(const std::string &content) {
    const std::regex presetRe(
        "<crs:Preset>\\s*<rdf:Description([^>]*)>\\s*<crs:Parameters>\\s*<rdf:Description(.*?)</rdf:Description>\\s*</crs:Parameters>",
        std::regex::icase);
    std::smatch found;
    if (!std::regex_search(content, found, presetRe)) throw PresetError("That DNG carries no preset.");
    std::string header = found[1].str();
    std::string body = found[2].str();
    std::smatch nameMatch;
    std::string name;
    if (std::regex_search(header, nameMatch, std::regex("crs:Name=\"([^\"]*)\""))) name = unescape(nameMatch[1].str());
    std::string attributes;
    std::string children;
    const auto split = body.find('>');
    if (split == std::string::npos) attributes = body;
    else {
        attributes = body.substr(0, split);
        children = body.substr(split + 1);
    }
    if (!attributes.empty() && attributes.back() == '/') {
        attributes.pop_back();
        children.clear();
    }
    attributes = std::regex_replace(attributes, std::regex("\\s*crs:CameraProfile=\"[^\"]*\""), "");
    attributes = std::regex_replace(attributes, std::regex("\\s*crs:CameraProfileDigest=\"[^\"]*\""), "");
    attributes = std::regex_replace(attributes, std::regex("\\s*xmlns:\\w+=\"[^\"]*\""), "");
    std::string label;
    if (!name.empty())
        label = "<crs:Name><rdf:Alt><rdf:li xml:lang=\"x-default\">" +
                std::regex_replace(std::regex_replace(std::regex_replace(name, std::regex("&"), "&amp;"), std::regex("<"), "&lt;"),
                                   std::regex(">"), "&gt;") +
                "</rdf:li></rdf:Alt></crs:Name>";
    return "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
           "<rdf:Description rdf:about=\"\" xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\" crs:PresetType=\"Normal\"" +
           attributes + ">" + label + children + "</rdf:Description></rdf:RDF></x:xmpmeta>";
}

fpk::editjson::Json presetFromFile(const std::string &filePath) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in) throw PresetError("That file is not a Lightroom preset.");
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (content.size() > 2 * 1024 * 1024) throw PresetError("That preset is too large.");
    const auto slash = filePath.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? filePath : filePath.substr(slash + 1);
    std::string stem = file;
    const auto dot = stem.find_last_of('.');
    if (dot != std::string::npos) stem = stem.substr(0, dot);
    std::string lower = file;
    for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.size() >= 11 && lower.substr(lower.size() - 11) == ".lrtemplate") return fromLua(content, stem);
    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".dng") return fromXmp(dngToXmp(content), stem, "imported", "Your presets");
    return fromXmp(content, stem, "imported", "Your presets");
}

}  // namespace fpk::edit
