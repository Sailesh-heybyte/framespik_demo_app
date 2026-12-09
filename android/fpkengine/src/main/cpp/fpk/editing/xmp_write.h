// xmp_write.py: the sidecar packet Lightroom reads, and the crs: fields inside it.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "json_util.h"

namespace fpk::edit {

// Insertion-ordered crs: / framespik: / tiff: fields. Same order as the Python dict.
using CrsFields = std::vector<std::pair<std::string, std::string>>;

// xmp_write.develop_crs. source null is Python None (no photo path).
CrsFields developCrs(const fpk::editjson::Json &edit, const std::string *source = nullptr);

// _packet. Each entry is one attribute already formatted, such as xmp:Rating="5".
std::string packet(const std::vector<std::string> &fields);
// _apply_develop_fields
std::string applyDevelopFields(const std::string &content, const CrsFields &fields);

std::optional<std::string> rawTwin(const std::string &imagePath);
std::string sidecarOwner(const std::string &imagePath);
std::string sidecarPath(const std::string &imagePath);
std::string normalizeLabel(const std::string &value);

// rating / label / statusOverride nullopt is Python None. An empty statusOverride removes the attribute.
// develop null is Python None. An empty field list is a falsy dict.
std::string writeSidecar(const std::string &imagePath, std::optional<int> rating = std::nullopt,
                         std::optional<std::string> label = std::nullopt, bool overwrite = true,
                         std::optional<std::string> statusOverride = std::nullopt, const CrsFields *develop = nullptr);
std::string writeXmp(const std::string &imagePath, std::optional<int> rating = std::nullopt,
                     std::optional<std::string> label = std::nullopt, bool overwrite = true,
                     std::optional<std::string> statusOverride = std::nullopt, const CrsFields *develop = nullptr);
std::string writeRating(const std::string &imagePath, int starRating, bool overwrite = true);

bool hasXmp(const std::string &imagePath);
std::string readStatusOverride(const std::string &imagePath);

double shiftedKelvin(double warmth, double base);
int kelvinFor(double warmth, int base);
int warmthFor(double kelvin, int base);
int lightroomTint(double tint, int base);
int tintFor(double lightroom, int base);

std::vector<std::string> framespikOnlyMasks(const fpk::editjson::Json &edit);
std::vector<fpk::editjson::Json> masksFromPacket(const std::string &content);

fpk::editjson::Json readDevelop(const std::string &imagePath);
fpk::editjson::Json developFromPacket(const std::string &content, const std::string *imagePath = nullptr);
std::optional<fpk::editjson::Json> readSidecar(const std::string &imagePath);

// The packet edit_api writes for one photo. Empty photoPath is develop_crs(edit, None).
std::string xmpPacket(const std::string &photoPath, const fpk::editjson::Json &edit);

}  // namespace fpk::edit
