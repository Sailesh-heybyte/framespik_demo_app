#include "edit_profiles.h"

#include <algorithm>
#include <cctype>

namespace fpk::edit {

namespace {

struct RawLook {
    const char *id;
    const char *name;
    const char *uuid;
};

const RawLook kLooks[] = {
    {"color", "Adobe Color", "B952C231111CD8E0ECCF14B86BAA7077"},
    {"adobe-color", "Adobe Color", "B952C231111CD8E0ECCF14B86BAA7077"},
    {"landscape", "Adobe Landscape", "6F9C877E84273F4E8271E6B91BEB36A1"},
    {"monochrome", "Adobe Monochrome", "0CFE8F8AB5F63B2A73CE0B0077D20817"},
    {"neutral", "Adobe Neutral", "1E8E067A11CD44394A3C36A327BB34D1"},
    {"portrait", "Adobe Portrait", "D6496412E06A83789C499DF9540AA616"},
    {"vivid", "Adobe Vivid", "EA1DE074F188405965EF399C72C221D9"},
};

bool uuidOk(const std::string &text) {
    if (text.size() != 32) return false;
    for (char c : text)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

std::string upper(std::string text) {
    for (char &c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}

std::string htmlEscape(const std::string &text) {
    std::string out;
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

}  // namespace

std::pair<std::string, std::string> rawLook(const std::string &id) {
    for (const RawLook &look : kLooks)
        if (id == look.id) return {look.name, look.uuid};
    return {};
}

std::optional<ProfileEntry> profileEntry(const std::string &id) {
    const std::string key = upper(id);
    if (!uuidOk(key)) return std::nullopt;
    // No Adobe catalog and no imported-profile store on the phone. A UUID that is not one of the
    // named raw looks has no XMP to bake.
    return std::nullopt;
}

std::optional<ProfileLayer> profileLayer(const std::string &id, double) {
    if (id == "monochrome") {
        ProfileLayer layer;
        layer.monochrome = true;
        return layer;
    }
    return std::nullopt;
}

std::string profileIdForLook(const fpk::editjson::Json &look, const std::string &) {
    const std::string uuid = upper(look.str("uuid"));
    std::string name = look.str("name");
    for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const RawLook &row : kLooks) {
        if (std::string(row.id) == "adobe-color") continue;
        if (!uuid.empty() && uuid == row.uuid) return row.id;
        std::string folded = row.name;
        for (char &c : folded) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (uuid.empty() && name == folded) return row.id;
    }
    if (name == "monochrome") return "monochrome";
    if (name == "color") return "color";
    return {};
}

std::pair<std::string, std::map<std::string, std::string>> lookXmp(const std::string &profileId, double, bool raw) {
    if (!(raw && rawLook(profileId).first.size())) return {};
    const auto named = rawLook(profileId);
    const std::string attrs = std::string("crs:Name=\"") + htmlEscape(named.first) +
                              "\"\n     crs:Amount=\"1\"\n     crs:UUID=\"" + named.second +
                              "\"\n     crs:SupportsAmount=\"false\"\n     crs:SupportsMonochrome=\"false\"\n     "
                              "crs:SupportsOutputReferred=\"false\"\n     crs:Stubbed=\"true\"";
    const std::string block =
        "\n   <crs:Look>\n    <rdf:Description\n     " + attrs +
        ">\n    <crs:Group>\n     <rdf:Alt>\n      <rdf:li xml:lang=\"x-default\">Profiles</rdf:li>\n     "
        "</rdf:Alt>\n    </crs:Group>\n    </rdf:Description>\n   </crs:Look>";
    return {block, {}};
}

}  // namespace fpk::edit
