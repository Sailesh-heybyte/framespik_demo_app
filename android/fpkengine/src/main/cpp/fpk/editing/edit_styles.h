#pragma once

#include <string>

#include "json_util.h"

namespace fpk::edit {

std::string normalizeStyle(const std::string &value);
fpk::editjson::Json applyStyle(const fpk::editjson::Json &panel, const std::string &style);

}  // namespace fpk::edit
