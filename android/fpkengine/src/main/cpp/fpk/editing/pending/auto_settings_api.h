// Declarations the colour section calls from auto_settings.py.
// Definitions of render() belong to the auto_settings integrator.
// lab() is defined in auto_colour.cpp (the four lines _colour runs).
// Declarations and the shared argument types only. The integrator reconciles
// this header if another port describes the same types.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// One panel number. isInt is Python int (vibrance, saturation); otherwise a float.
struct PanelNumber {
    double n = 0;
    bool isInt = false;
};

// Insertion order, like the dict _colour receives and returns.
using PanelValues = std::vector<std::pair<std::string, PanelNumber>>;

struct HslRow {
    int hue = 0;
    int saturation = 0;
    int luminance = 0;
};

using Hsl = std::vector<std::pair<std::string, HslRow>>;

// auto_settings.py:116 SceneReading. Missing face_light / iso are has* == false.
struct SceneReading {
    std::string scene;
    std::vector<std::string> tags;
    int faces = 0;
    bool hasFaceLight = false;
    double faceLight = 0;
    double key = 0.18;
    bool hasIso = false;
    double iso = 0;
    std::string light = "daylight";
    std::string dominant;
};

// auto_settings.py:128 WorkCopy.
// image is RGB, CV_8UC3 or CV_32FC3, channels in PIL order.
// An empty mask is Python None. CV_8UC1, nonzero is True.
struct WorkCopy {
    cv::Mat image;
    cv::Mat faceMask;
    PanelValues bias;
    std::string develop;
    cv::Mat skinMask;
    cv::Mat greyMask;
    double clipped = 0;
    bool whiteNeutral = false;
};

// auto_settings.py:153 _lab
cv::Mat lab(const cv::Mat &rgb);

// auto_settings.py:397 _render. hsl == nullptr is Python None.
cv::Mat render(const WorkCopy &work, const PanelValues &values, const Hsl *hsl);

}  // namespace fpk::edit
