// People cut-out. The ONNX model is required: a missing people-parts file throws.
#pragma once

#include <string>

#include <opencv2/core.hpp>

namespace fpk::edit {

void setPeopleModelPath(const std::string &path);
const std::string &peopleModelPath();

// Soft 0..1 mask. Throws std::runtime_error("subject_matte::cut") when the model file is missing.
cv::Mat subjectCut(const cv::Mat &rgb);

}  // namespace fpk::edit
