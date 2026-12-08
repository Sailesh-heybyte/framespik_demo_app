// The preview grade: sliders, curves, profile, geometry. RGB float32 0..1 in, uint8 RGB out.
#pragma once

#include <map>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "json_util.h"

namespace fpk::edit {

std::map<std::string, double> normalizeGrade(const fpk::editjson::Json &values);
bool gradeIsOff(const fpk::editjson::Json &values);

// rgb is CV_8UC3 or CV_32FC3, RGB. sourceEdge 0 means the picture is already full size.
cv::Mat applyGrade(const cv::Mat &rgb, const fpk::editjson::Json &values, const std::string &curveText,
                   const std::string &developText, int sourceEdge);

}  // namespace fpk::edit
