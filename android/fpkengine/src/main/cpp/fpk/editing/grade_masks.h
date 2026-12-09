// Local masks from grade.py: radial and linear weights, the people-source copy,
// and _local_masks. RGB is float 0..1 in the develop path. A null Masks* is
// Python None or {}.
#pragma once

#include <optional>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// One parsed masks= group. amount is the percent in front of the rows.
// Each row is the integer list parse_develop stores:
//   kind 0/1/2: kind, left, top, right, bottom (or linear zero/full x/y), feather,
//     inverted, exposure, saturation, warmth, tint, contrast, shadows, highlights,
//     whites, blacks, texture, clarity, dehaze, sharpness, noise (21 ints).
//   kind 3: the same with the scene-map region id inserted after kind (22 ints).
struct Masks {
    int amount = 0;
    std::vector<std::vector<int>> rows;
};

// shape is (height, width), the same order as the Python tuple.
cv::Mat radialWeight(std::pair<int, int> shape, double left, double top, double right, double bottom, double feather,
                     bool inverted);
cv::Mat linearWeight(std::pair<int, int> shape, double zeroX, double zeroY, double fullX, double fullY, bool inverted);

// A copy of rgb when any row kind is 2 or 3, otherwise no value (Python None).
std::optional<cv::Mat> peopleSource(const cv::Mat &rgb, const Masks *masks);

// source is the ungraded frame for subject and scene masks. Kind 2 throws
// NOT-PORTED: subject_matte.cut is not this unit.
cv::Mat localMasks(const cv::Mat &rgb, const Masks *masks, double scale, const cv::Mat *source = nullptr);

}  // namespace fpk::edit
