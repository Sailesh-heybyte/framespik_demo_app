// Scene regions used by local masks and Auto. personMatte throws when the people model is missing.
#pragma once

#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

struct SceneNote {
    std::string kind;
    double share = 0;
    double lightness = 0;
};

// Remembered region for this picture, or an empty Mat when this render has no map.
cv::Mat sceneRecall(const cv::Mat &rgb, const std::string &name);

// Soft people mask the size of rgb8, or an empty Mat when the model ran and accepted no one.
// Face boxes are fractions of the frame (x, y, width, height), as scene_map.person_matte takes them.
// Throws std::runtime_error("scene_map::person_matte") when people-parts is missing.
cv::Mat personMatte(const cv::Mat &rgb8, const std::vector<cv::Rect2d> *faces);

}  // namespace fpk::edit
