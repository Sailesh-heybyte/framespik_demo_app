// Auto color correct. The desktop specification is auto_color.py.
//
// corrected_preview (192), _finish (221), and write_corrected (230) are the
// preview and the file. _finish runs apply_portrait, then apply_grade.
// write_corrected saves with jpeg_save.h: Pillow JPEG quality 95, optimize,
// and jpeg_save_options(exif).
#pragma once

#include <optional>
#include <set>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "json_util.h"
#include "pyjson.h"

namespace fpk::edit {

// auto_color.py:26
inline constexpr double kStrengthLow = 0.45;
inline constexpr double kStrengthMedium = 0.75;
inline constexpr double kStrengthHigh = 1.0;
// auto_color.py:27
inline constexpr int kStatEdge = 640;
// auto_color.py:28
inline constexpr const char *kOutputSuffix = " (Auto Retouch)";
// auto_color.py:29-33
inline constexpr double kGainMin = 0.82;
inline constexpr double kGainMax = 1.22;
inline constexpr int kNeutralShare = 12;
inline constexpr double kMidtoneLow = 0.38;
inline constexpr double kMidtoneHigh = 0.58;

// auto_color.py:36. Order is the tuple order.
inline constexpr const char *kAllFixes[] = {
    "whiteBalance", "exposure", "contrast", "highlights", "shadows", "crop", "subject", "skin",
};

// auto_color.py:60. Gains, black, white, and gamma are Python floats.
struct ColorPlan {
    double gains[3] = {1.0, 1.0, 1.0};
    double black = 0;
    double white = 1;
    double gamma = 1;
    // auto_color.py:67. round(value, 4) on each field.
    PyJson toJson() const;
};

// auto_color.py:48. None and "" are 'medium'. Anything outside low/medium/high is 'medium'.
std::string normalizeStrength(const std::optional<std::string> &value);

// auto_color.py:53. nullopt is None, which is the first three fixes.
// A present vector is that iterable: names not in kAllFixes are dropped.
std::set<std::string> normalizeFixes(const std::optional<std::vector<std::string>> &value);

// auto_color.py:102. rgbU8 is uint8 RGB, the array plan_for_pixels reshapes to (-1, 3).
ColorPlan planForPixels(const cv::Mat &rgbU8, const std::optional<std::string> &strength = std::string("medium"),
                        const std::optional<std::vector<std::string>> &fixes = std::nullopt);

// auto_color.py:138. 768 ints, 256 per channel, the table Image.point applies.
std::vector<int> curveTable(const ColorPlan &plan);

// auto_color.py:148. `fixes` is the set the caller already built (not None).
// RGB uint8 in, RGB uint8 out. Skin uses cvtColor COLOR_RGB2HSV, SMOOTH_MORE, and composite.
cv::Mat _applyTone(const cv::Mat &rgb, const std::optional<std::string> &strength, const std::set<std::string> &fixes);

// auto_color.py:186.
ColorPlan planForFile(const std::string &path, const std::optional<std::string> &strength = std::string("medium"),
                      const std::optional<std::vector<std::string>> &fixes = std::nullopt);

// auto_color.py:192. maxEdge is the Python int (0 is falsy inside open_for_edit, same as None).
// curve and develop are the panel strings. None and "" both parse as empty.
// portrait and grade nullopt are None. The picture is RGB uint8.
cv::Mat correctedPreview(const std::string &path, const std::optional<std::string> &strength, int maxEdge, bool corrected = true,
                         const std::optional<std::vector<std::string>> &fixes = std::nullopt,
                         const std::optional<fpk::editjson::Json> &portrait = std::nullopt,
                         const std::optional<fpk::editjson::Json> &grade = std::nullopt,
                         const std::optional<std::string> &curve = std::nullopt,
                         const std::optional<std::string> &develop = std::nullopt);

// auto_color.py:221. Portrait first, grade second. sourceEdge nullopt is None (detail scale 1).
cv::Mat _finish(const cv::Mat &toned, const std::optional<fpk::editjson::Json> &portrait,
                const std::optional<fpk::editjson::Json> &grade, const std::optional<std::string> &curve = std::nullopt,
                const std::optional<std::string> &develop = std::nullopt, std::optional<int> sourceEdge = std::nullopt);

// auto_color.py:226. The sibling folder path, OS separators.
std::string outputFolderFor(const std::string &folder);

// auto_color.py:230. Writes dest with a .jpg suffix. Returns the plan.
// The JPEG is save(image, 95, true, jpegSaveOptions(exif)).
ColorPlan writeCorrected(const std::string &source, const std::string &dest, const std::optional<std::string> &strength,
                         const std::optional<std::vector<std::string>> &fixes = std::nullopt,
                         const std::optional<fpk::editjson::Json> &portrait = std::nullopt,
                         const std::optional<fpk::editjson::Json> &grade = std::nullopt,
                         const std::optional<std::string> &curve = std::nullopt,
                         const std::optional<std::string> &develop = std::nullopt);

}  // namespace fpk::edit
