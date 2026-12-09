// Tone curves the way Camera Raw draws and applies them.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

constexpr int TABLE_SIZE = 2048;

// Python floats. spline_table keeps these in double and casts the table to float32 once.
using CurvePoints = std::vector<std::pair<double, double>>;

std::map<std::string, CurvePoints> parseCurve(const std::string &text);
bool curveIsIdentity(const CurvePoints &points);
std::vector<double> splineSlopes(const std::vector<double> &xs, const std::vector<double> &ys);
std::vector<float> splineTable(const CurvePoints &points, int size = TABLE_SIZE);
CurvePoints parametricPoints(const std::vector<int> &values);
std::vector<float> composeTables(const std::vector<float> &first, const std::vector<float> &second);
std::map<std::string, std::vector<float>> curveTables(const std::map<std::string, CurvePoints> &curves,
                                                      const std::vector<int> *parametric);
cv::Mat applyCurves(const cv::Mat &rgb, const std::map<std::string, std::vector<float>> &tables);
cv::Mat applyCurvesProphoto(const cv::Mat &linear, const std::map<std::string, std::vector<float>> &tables);

}  // namespace fpk::edit
