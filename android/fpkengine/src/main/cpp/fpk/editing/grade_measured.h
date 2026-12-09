// grade.py `_measured_develop` (lines 188–238).
// Lightroom's measured order, in the space the response was measured in.
#pragma once

#include <array>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

#include "adobe_tables.h"
#include "curves.h"

namespace fpk::edit {

// grade.py RenderStopped. `_guard` re-raises it; every other stage error keeps the picture.
class RenderStopped : public std::exception {
public:
    const char *what() const noexcept override { return "RenderStopped"; }
};

// The check `stop_when` stores on this thread. nullptr means no stop is active.
// `_guard` calls it before each stage and throws RenderStopped when it returns true.
void setGuardStop(bool (*check)());

// The dict `_measured_groups` returns. nullopt is Python None.
// `parametric` is true when the tone group contains a Parametric* stage.
struct MeasuredGroups {
    std::optional<BakedLut> light;
    std::optional<BakedLut> tone;
    std::optional<BakedLut> colour;
    std::optional<BakedLut> finish;
    bool parametric = false;
    std::optional<double> key;
};

// Python ProfileLayer, only the two tables this function reads.
// nullopt means the attribute is None. A null layer in Python is an empty MeasuredLayer.
struct MeasuredLayer {
    std::optional<BakedLut> lookLut;
    std::optional<BakedLut> rgbLut;
};

// extra['wheels']: present is false when the profile has no wheels.
// `regions` keeps the dict's insertion order (hue, sat, lum).
struct MeasuredWheels {
    bool present = false;
    double blend = 50;
    double balance = 0;
    std::vector<std::pair<std::string, std::array<double, 3>>> regions;
};

// extra from `_profile_settings`: the tables, the gray mixer, and the wheels.
struct MeasuredExtra {
    std::map<std::string, std::vector<float>> tables;
    std::map<std::string, double> mixer;
    MeasuredWheels wheels;
};

// The parse_develop fields `_measured_develop` reads. nullopt is a missing key.
// An engaged empty vector is Python's empty list (falsy), not a missing key.
struct MeasuredSpec {
    std::optional<std::vector<int>> fx;
    std::optional<std::vector<int>> crop;
    std::optional<std::vector<int>> para;
    std::optional<std::vector<int>> mono;
};

// `rgb` is float32 RGB in 0..1, the array `apply_grade` has already divided by 255.
// `amount` values are Python floats (fractions of each slider's range, times strength).
// `scale` is strength / 100. The returned picture is float32 RGB, still 0..1, not yet rint.
cv::Mat measuredDevelop(const cv::Mat &rgb, const std::map<std::string, double> &amount, const MeasuredGroups &measured,
                        const MeasuredLayer &layer, const MeasuredExtra &extra, const MeasuredSpec &spec,
                        const std::map<std::string, CurvePoints> &curves, bool mono, double scale);

}  // namespace fpk::edit
