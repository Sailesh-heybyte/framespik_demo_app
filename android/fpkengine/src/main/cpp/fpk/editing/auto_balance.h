// auto_settings.py balance (435) and the helpers it calls.
// WorkCopy, SceneReading, PanelValues and render() are the shared auto_settings types.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>

#include "pending/auto_settings_api.h"

namespace fpk::edit {

// Third member is the cast dict balance returns with the rounded sliders.
struct BalanceResult {
    int warmth = 0;
    int tint = 0;
    std::map<std::string, double> cast;
};

// auto_settings.py:409. rgb is the float32 0..1 render _grade_rgb returns.
// Empty greyMask / skinMask is Python None.
std::map<std::string, double> cast(const cv::Mat &rgb, const WorkCopy &work);

// auto_settings.py:430. hue is a Python float. Positive is toward yellow.
double hueGap(double hue);

// auto_settings.py:435. anchor nullopt is None. Order is (warmth, tint).
// values keep Python insertion order. PanelNumber::isInt is a Python int.
BalanceResult balance(const WorkCopy &work, const SceneReading &reading, const PanelValues &values,
                      const std::optional<std::pair<double, double>> &anchor = std::nullopt);

// auto_settings.py:535. rgb is float32 0..1, the array neutral_balance receives.
std::pair<int, int> neutralBalance(const cv::Mat &rgb, const SceneReading &reading);

}  // namespace fpk::edit
