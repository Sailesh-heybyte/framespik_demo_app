#pragma once

#include <string>
#include <utility>
#include <vector>

#include "json_util.h"

namespace fpk::edit {

struct EngineInputs {
    fpk::editjson::Json grade;
    std::string curve;
    std::string develop;
};

EngineInputs panelToEngine(const fpk::editjson::Json &edit);
std::string developPayload(const fpk::editjson::Json &edit, bool withCrop = true);
std::string curvePayload(const fpk::editjson::Json &edit);

}  // namespace fpk::edit
