// lc_render.py from _apply_lut (line 203) through render_display (line 379).
// Lines 1–200, including _display_tone_lut, are lc_render_a.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "curves.h"

namespace fpk::edit {

// (left, top, right, bottom). nullptr is Python frame=None.
struct CropBox {
    int left;
    int top;
    int right;
    int bottom;
};

// HSL mixer rows. An empty vector is a falsy row (skipped). A missing name is skipped.
// A non-empty map is a truthy hsl dict, even when every row is skipped.
using HslMap = std::map<std::string, std::vector<double>>;

// Colour grading wheels. nullopt members are missing keys (_color's .get defaults).
// An empty regions map is a falsy regions dict.
struct Wheels {
    std::map<std::string, std::vector<double>> regions;
    std::optional<double> blend;
    std::optional<double> balance;
};

// The spec dict render_display reads. nullopt means the key is missing.
// An engaged empty vector/map is an empty container, which Python treats as falsy
// for detail, cal, fx, hsl, and wheels.
struct LcSpec {
    std::optional<std::vector<double>> detail;
    std::optional<std::vector<double>> cal;
    std::optional<HslMap> hsl;
    std::optional<Wheels> wheels;
    std::optional<std::vector<double>> fx;
    std::optional<std::vector<int>> para;
};

// _apply_lut(lut, luminance). lut is the 1-d float32 table in row-major order
// (any CV_32FC1 shape). luminance is CV_32FC1. Result is CV_32FC1, same HxW.
cv::Mat applyLut(const cv::Mat &lut, const cv::Mat &luminance);

// _calibration_matrix(values). nullptr, a list shorter than 7, or all-zero hue/sat
// pairs returns nullopt (Python None). Otherwise a float32 3x3, row-major.
std::optional<cv::Matx33f> calibrationMatrix(const std::vector<int> *values);

// _luma2020(rgb). CV_32FC3 in, CV_32FC1 out.
cv::Mat luma2020(const cv::Mat &rgb);

// _gamut(rgb, luma). luma is the 3-vector Python passes (LUMA_SRGB at the call site).
cv::Mat gamut(const cv::Mat &rgb, const cv::Vec3f &luma);

// _slider(values, name, scale) → Python float. Missing key and 0 are both 0.
double slider(const std::map<std::string, double> &values, const std::string &name, double scale);

// _color(rgb, vibrance, saturation, hsl, wheels). nullptr hsl/wheels is None.
// rgb is linear Rec.2020, CV_32FC3. Result is CV_32FC3.
cv::Mat color(const cv::Mat &rgb, double vibrance, double saturation, const HslMap *hsl, const Wheels *wheels);

// _vignette(rgb, amount, mid, roundness, feather, highlights, frame).
cv::Mat vignette(const cv::Mat &rgb, double amount, double mid, double roundness, double feather, double highlights,
                 const CropBox *frame);

// _grain(encoded, amount, size, rough). amount <= 0 returns encoded unchanged.
cv::Mat grain(const cv::Mat &encoded, double amount, double size, double rough);

// render_display(rgb, values, curves, spec, frame). sRGB 0..1 in, sRGB 0..1 out.
// values is the slider dict. 'strength' defaults to 100 when the key is missing.
// curves is the point-curve dict (name → points). An empty map is {}.
cv::Mat renderDisplay(const cv::Mat &rgb, const std::map<std::string, double> &values,
                      const std::map<std::string, CurvePoints> &curves, const LcSpec &spec, const CropBox *frame = nullptr);

}  // namespace fpk::edit
