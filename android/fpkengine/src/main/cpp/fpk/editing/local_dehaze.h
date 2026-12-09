// local_ops.py dehaze (line 279) and the helpers it calls.
// CuPy is not on the phone. Only the NumPy / OpenCV branch is ported.
#pragma once

#include <map>
#include <string>

#include <opencv2/core.hpp>

namespace fpk::edit {

// Python dict of floats. Empty, or a null pointer, is falsy (`params or tuning()`).
// Keys are the Python names (omega, window, t_min, air_top, ...). Values are Python floats.
using DehazeParams = std::map<std::string, double>;

// local_ops.dehaze(rgb, amount, params=None, space='srgb').
// amount is a Python float (float64). 0.0 and -0.0 return rgb unchanged.
cv::Mat dehaze(const cv::Mat &rgb, double amount, const DehazeParams *params, const std::string &space);

inline cv::Mat dehaze(const cv::Mat &rgb, double amount, const std::string &space = "srgb") {
    return dehaze(rgb, amount, static_cast<const DehazeParams *>(nullptr), space);
}

// tuning()['dehaze_up' | 'dehaze_down'] after the same JSON merge as local_ops.tuning.
DehazeParams tunedDehaze(const std::string &name);

// Python reads photoCulling/data/local_tuning.json inside tuning().
// The phone copy of that file is the edit blob entry "local_tuning.json" (used when this is never called).
// Empty text is the missing-file path: built-in defaults, and the blob is not read.
// Non-empty text is that file's bytes.
void setDehazeTuningJson(const std::string &json);

}  // namespace fpk::edit
