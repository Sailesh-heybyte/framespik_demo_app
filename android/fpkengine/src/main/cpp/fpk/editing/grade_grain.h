// grade.py `_grain` (line 794). Amount is the Python float `apply_grade` passes
// (slider / 100 * strength). `std::nullopt` is Python None.
// 25 keeps the grain edge at 900. 50 leaves the noise field unfiltered.
// `local_ops.h` also declares `grain`; that one is local_ops.py `grain`.
#pragma once

#include <optional>

#include <opencv2/core.hpp>

namespace fpk::edit {

cv::Mat grain(const cv::Mat &rgb, double amount, std::optional<int> size = std::nullopt,
              std::optional<int> rough = std::nullopt);

}  // namespace fpk::edit
