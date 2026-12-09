// auto_settings.py: camera_exposure and read_scene, and the helpers they call.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

#include "json_util.h"

namespace fpk::edit {

// auto_settings.py:116 SceneReading. face_light and iso are None when disengaged.
// key, face_light and iso are Python floats (float64). key's default is 0.18 until read_scene sets it.
struct SceneReading {
    std::string scene;
    std::vector<std::string> tags;
    int faces = 0;
    std::optional<double> faceLight;
    double key = 0.18;
    std::optional<double> iso;
    std::string light = "daylight";
    std::string dominant;
};

// auto_settings.py:145. rgb is float32. The result stays float32 (NumPy 2, NEP 50).
cv::Mat autoExposureToLinear(const cv::Mat &rgb);

// auto_settings.py:141. linear is float32 RGB. Result is float32, ((r*0.2126)+(g*0.7152))+(b*0.0722).
cv::Mat luminance(const cv::Mat &linear);

// auto_settings.py:149. float(exp(mean(log(clip(light, 1e-4, 1))))). light is float32.
double key(const cv::Mat &light);

// auto_settings.py:189. hue is a Python float.
std::string bandOf(double hue);

// auto_settings.py:326. rgb is float32 RGB. exclude is a bool mask (CV_8UC1, nonzero = True), or null.
// The result is CV_8UC1, 0 or 1, the same shape as a bool array.
cv::Mat greyPixels(const cv::Mat &rgb, const cv::Mat *exclude = nullptr);

// auto_settings.py:199. Returns (kind, dominant). grey_mask null is Python None.
std::pair<std::string, std::string> readLight(const cv::Mat &rgb, const cv::Mat *greyMask = nullptr);

// auto_settings.py:254. rgb is the float32 0..1 image auto_values passes.
// faces are (x, y, w, h), the same order as the Python tuples. iso null is None.
SceneReading readScene(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &faces,
                       std::optional<double> iso = std::nullopt);

// auto_settings.py:918. profile_edit null is None. The return is a Python float.
double cameraExposure(const std::string &path, const fpk::editjson::Json *profileEdit = nullptr);

}  // namespace fpk::edit
