#pragma once

#include <stdexcept>
#include <string>

#include "json_util.h"

namespace fpk::edit {

class PresetError : public std::runtime_error {
public:
    explicit PresetError(const std::string &text) : std::runtime_error(text) {}
};

fpk::editjson::Json builtInPresets();
fpk::editjson::Json presetFromFile(const std::string &filePath);
// name, values, and Kelvin (temperature/tint null when the preset has none). Panel JSON for step 1.
std::string presetPanelJson(const std::string &filePath);

}  // namespace fpk::edit
