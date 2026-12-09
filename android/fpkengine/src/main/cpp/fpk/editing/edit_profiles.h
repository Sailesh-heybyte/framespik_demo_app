// Colour profiles for the edit panel. Desktop edit_profiles.py is the specification.
// Adobe's creative profiles are read from a Camera Raw install when one is present.
// Nothing of Adobe's is shipped here, so a machine without that install (the phone)
// lists the same Basic profiles the desktop lists when Camera Raw profiles are absent.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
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
    std::string path;
    bool supportsAmount = false;
    bool monochrome = false;
    bool outputReferred = true;
    bool sceneReferred = true;
    std::string copyright;
    std::string sortName;
    std::string lookKey;
    std::string rgbKey;
    double rgbAmount = 1;
    // Attribute order, which is the order look_xmp writes them. Not alphabetical.
    std::vector<std::pair<std::string, std::string>> settings;
    // Curve order is luma, red, green, blue. Only channels the file carried.
    std::vector<std::pair<std::string, std::vector<std::pair<int, int>>>> curves;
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

// edit_profiles.py names, in camelCase. Argument order matches the desktop.
std::vector<std::string> adobeRoots();
std::string importedRoot();
std::optional<ProfileEntry> parseProfile(const std::string &content, const std::string &source, const std::string &path = "");
std::vector<ProfileEntry> catalog(bool refresh = false);
void forgetCatalog();
std::optional<ProfileEntry> profileEntry(const std::string &profileId);
fpk::editjson::Json listProfiles(bool raw);
std::optional<ProfileLayer> profileLayer(const std::string &profileId, double amountPercent = 100.0);
// Throws std::runtime_error with the desktop ValueError text.
ProfileEntry importProfile(const std::string &fileName, const std::string &content);
bool deleteImported(const std::string &profileId);
// (<crs:Look> block, extra table attributes in desktop insertion order).
std::pair<std::string, std::vector<std::pair<std::string, std::string>>> lookXmp(const std::string &profileId, double amountPercent, bool raw);
// cameraProfile is unused on the desktop; it is accepted so the signature matches.
std::string profileIdForLook(const fpk::editjson::Json &look, const std::string &cameraProfile = "");

// json.dumps defaults: insertion order, ", " / ": " separators, ensure_ascii.
std::string pythonDumps(const fpk::editjson::Json &value);

// Kept for xmp_write, which names a raw look without going through look_xmp's raw branch.
const char *const *rawLookIds();
std::pair<std::string, std::string> rawLook(const std::string &id);

}  // namespace fpk::edit
