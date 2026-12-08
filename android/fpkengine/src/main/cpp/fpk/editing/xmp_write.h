#pragma once

#include <string>
#include <utility>
#include <vector>

#include "json_util.h"

namespace fpk::edit {

// The XMP packet write_xmp would write for this edit, as text.
std::string xmpPacket(const std::string &photoPath, const fpk::editjson::Json &edit);

}  // namespace fpk::edit
