// apply_grade (grade.py:112). The body calls the stage units in that order.
// CV_8UC3 is divided by 255 into float32. CV_32FC3 is already that array.
// The geometry-only return (grade.py:120) is the original Mat, not gradeOutput.
// sourceEdge 0 is Python None.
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
