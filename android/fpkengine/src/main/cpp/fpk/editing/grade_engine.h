// grade.py `_engine_develop` (line 239 to the end of that function) and the grade stages it calls.
// Those stages are not assigned to another agent. Vignette, grain, parse, masks, noise, lens and
// geometry stay with their agents.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

#include "grade_measured.h"

namespace fpk::edit {

// grade.py `_stop` / `stop_when`. Nesting saves the previous check, as the context manager does.
// The top check is also published with `setGuardStop` so `_measured_develop`'s `_guard` sees it.
class StopWhen {
public:
    explicit StopWhen(std::function<bool()> check);
    ~StopWhen();
    StopWhen(StopWhen &&other) noexcept;
    StopWhen(const StopWhen &) = delete;
    StopWhen &operator=(const StopWhen &) = delete;
    StopWhen &operator=(StopWhen &&) = delete;

private:
    bool armed_ = false;
};

StopWhen stopWhen(std::function<bool()> check);

// grade.py `_guard`. RenderStopped propagates. Any other std::exception, or a wrong shape, keeps `rgb`.
cv::Mat guard(const cv::Mat &rgb, const std::function<cv::Mat()> &stage);

// One wheel region, in the dict's insertion order. hue, sat, lum are Python floats.
struct EngineWheel {
    std::string name;
    double hue = 0;
    double sat = 0;
    double lum = 0;
};

// Python wheels dict. `present` is false for None. An empty `regions` is a dict with no regions.
struct EngineWheels {
    bool present = false;
    double blend = 50;
    double balance = 0;
    std::vector<EngineWheel> regions;
};

// extra from `_profile_settings`: curve tables, gray mixer, wheels.
struct EngineExtra {
    std::map<std::string, std::vector<float>> tables;
    std::map<std::string, double> mixer;
    EngineWheels wheels;
};

// spec fields `_engine_develop` reads. nullopt mono is a missing key. An empty vector is an empty list.
struct EngineSpec {
    std::optional<std::vector<double>> mono;
    EngineWheels wheels;
};

// Profile layer. A null EngineLayer* is Python None. nullopt lut is a None attribute.
struct EngineLayer {
    std::optional<BakedLut> lookLut;
    std::optional<BakedLut> rgbLut;
};

// HSL rows in dict insertion order: shift, saturation, luminance. Python floats.
using HslRow = std::pair<std::string, std::array<double, 3>>;

// `rgb` is float32 RGB, 0..1, the array apply_grade divided by 255.
// `amount` values are Python floats (slider fraction times strength). Missing keys raise, as KeyError does.
// `scale` is strength / 100. The result is float32 RGB, still 0..1, not yet rint.
cv::Mat engineDevelop(const cv::Mat &rgb, const std::map<std::string, double> &amount, const EngineLayer *layer,
                      const EngineExtra &extra, const EngineSpec &spec,
                      const std::map<std::string, std::vector<float>> &tables, const std::vector<double> *cal,
                      const std::vector<HslRow> *hsl, bool mono, double scale);

cv::Mat luma(const cv::Mat &rgb);
cv::Mat gradeEngineToLinear(const cv::Mat &rgb);
cv::Mat toSrgb(const cv::Mat &linear);
cv::Mat balance(const cv::Mat &linear, double warmth, double tint);
cv::Mat exposure(const cv::Mat &linear, double stops);
cv::Mat gradeEngineSmoothstep(double edge0, double edge1, const cv::Mat &value);
cv::Mat tone(const cv::Mat &linear, double contrast, double highlights, double shadows, double whites, double blacks);
cv::Mat fade(const cv::Mat &rgb, double amount);
cv::Mat clarity(const cv::Mat &rgb, double amount);
cv::Mat colour(const cv::Mat &rgb, double vibrance, double saturation);
cv::Mat texture(const cv::Mat &rgb, double amount);
cv::Mat dehaze(const cv::Mat &rgb, double amount);
cv::Mat splitTone(const cv::Mat &rgb, double highlights, double shadows);
cv::Mat throughTable(const cv::Mat &linear, const BakedLut &lut);
void toHsv(const cv::Mat &rgb, cv::Mat &hue, cv::Mat &sat, cv::Mat &val);
cv::Mat fromHsv(const cv::Mat &hue, const cv::Mat &sat, const cv::Mat &val);
cv::Mat bandWeight(const cv::Mat &hue, double center);
std::array<float, 3> pure(double hue);
std::vector<double> mergedMixer(const std::vector<double> *own, const std::map<std::string, double> &profile);
cv::Mat monochrome(const cv::Mat &rgb, const std::vector<double> &mixer, double scale);
cv::Mat hsl(const cv::Mat &rgb, const std::vector<HslRow> *rows, double scale);
cv::Mat wheels(const cv::Mat &rgb, const EngineWheels *spec, double scale);
cv::Mat calibration(const cv::Mat &rgb, const std::vector<double> *values, double scale);

}  // namespace fpk::edit
