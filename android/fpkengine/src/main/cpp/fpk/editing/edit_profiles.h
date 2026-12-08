// Colour profiles the phone can name: Color, Monochrome, and a profile XMP that was imported.
// There is no Adobe install to scan.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "adobe_tables.h"
#include "json_util.h"

namespace fpk::edit {

struct ProfileEntry {
    std::string id;
    std::string name;
    std::string group;
    std::string source;
    std::string uuid;
    bool supportsAmount = false;
    bool monochrome = false;
    bool outputReferred = true;
    bool sceneReferred = true;
    std::string copyright;
    std::string sortName;
    std::string lookKey;
    std::string rgbKey;
    double rgbAmount = 1;
    std::map<std::string, std::string> settings;
    std::map<std::string, std::vector<std::pair<int, int>>> curves;
    std::string xmp;
};

struct ProfileLayer {
    bool monochrome = false;
    double scale = 1;
    bool hasLook = false;
    bool hasRgb = false;
    BakedLut lookLut;
    BakedLut rgbLut;
    fpk::editjson::Json panel;
};

std::optional<ProfileEntry> profileEntry(const std::string &id);
std::optional<ProfileLayer> profileLayer(const std::string &id, double amountPercent = 100);
std::string profileIdForLook(const fpk::editjson::Json &look, const std::string &cameraProfile = "");
// (<crs:Look> block, extra table attributes). Empty block when the profile is not one this phone can name.
std::pair<std::string, std::map<std::string, std::string>> lookXmp(const std::string &profileId, double amountPercent, bool raw);

const char *const *rawLookIds();
std::pair<std::string, std::string> rawLook(const std::string &id);

}  // namespace fpk::edit
