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

}  // namespace fpk::edit
