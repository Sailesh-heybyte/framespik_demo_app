// The uint8 tail of apply_grade and _render_lightcraft.
//
// grade.py does not name this. Both sites run the same two statements:
//   apply_grade         grade.py:184-185
//   _render_lightcraft  grade.py:1030-1031
//
//   finished = np.nan_to_num(rgb, nan=0.0, posinf=1.0, neginf=0.0)
//   Image.fromarray(np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8), 'RGB')
//
// `rgb` is the float image those statements receive (called `rendered` at the second site).
// Pillow's fromarray does not change those bytes. The Mat is RGB, interleaved, H x W.
#pragma once

#include <opencv2/core.hpp>

namespace fpk::edit {

// CV_32FC3 or CV_64FC3 in, CV_8UC3 out. One argument, the float image.
cv::Mat gradeOutput(const cv::Mat &rgb);

}  // namespace fpk::edit
