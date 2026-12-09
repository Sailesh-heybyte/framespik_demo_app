// local_ops.py texture and clarity: local_contrast, clarity, texture.
// CuPy is not on the phone. Only the NumPy / OpenCV branch is ported.
#pragma once

#include <string>

#include <opencv2/core.hpp>

namespace fpk::edit {

// The dict local_contrast reads. Python key fine_radius is fineRadius.
// Doubles are Python floats. They are cast to float32 only at the NumPy op that uses them
// (NumPy 2 / NEP 50), except saturation * amount, which stays float64 until that product is used.
struct LocalContrastParams {
    double radius = 0;
    double eps = 0;
    double gain = 0;
    double width = 0;
    double saturation = 0;
    double centre = 0.5;
    double fine = 0;
    double fineRadius = 0.004;
};

// local_ops.local_contrast(rgb, amount, params, space='srgb')
cv::Mat localContrast(const cv::Mat &rgb, double amount, const LocalContrastParams &params,
                      const std::string &space = "srgb");

// local_ops.clarity / texture. params == nullptr is Python None (tuning() up/down by the sign of amount).
cv::Mat clarity(const cv::Mat &rgb, double amount, const LocalContrastParams *params = nullptr,
                const std::string &space = "srgb");
cv::Mat texture(const cv::Mat &rgb, double amount, const LocalContrastParams *params = nullptr,
                const std::string &space = "srgb");

// tuning()[name] for clarity_up, clarity_down, texture_up, texture_down.
// Name is the Python operator key. Unknown names throw.
LocalContrastParams tunedLocalContrast(const std::string &name);

// Python reads photoCulling/data/local_tuning.json inside tuning().
// The phone copy of that file is the edit blob entry "local_tuning.json" (used when this is never called).
// Empty text is the missing-file path: built-in defaults, no blob.
// Non-empty text is parsed with the same merge as tuning().
void setLocalTextureTuningJson(const std::string &json);

}  // namespace fpk::edit
