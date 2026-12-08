#pragma once

#include <string>

#include <opencv2/core.hpp>

#include "json_util.h"

namespace fpk::edit {

// JPEG or a RAW embedded preview, the way edit_source.open_for_edit chooses a picture.
// Sensor development that would need raw_decode throws std::runtime_error("raw_decode::decode").
cv::Mat openForEdit(const std::string &path, int maxEdge, const std::string &base, int *sourceEdge, std::string *source);

}  // namespace fpk::edit
