// panel.h now declares parametricPart with this signature, and panel.cpp defines it.
// This header stays because other editing units include it.
// The two declarations must stay identical.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "json_util.h"

namespace fpk::edit {

// panel.py:176 parametric_part(edit) -> str. panel.h declares the same function.
std::string parametricPart(const fpk::editjson::Json &edit);

// panel.py PROFILE_BIAS. panel.cpp does not define this. edit_source.cpp calls it.
const std::vector<std::pair<std::string, int>> &profileBias(const std::string &base);

}  // namespace fpk::edit
