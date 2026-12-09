// subject_matte.py (desktop v5.0.3). Soft people mask.
//
// Python names, in order: _key, _faces, cut, _grabcut, forget.
// `faces == nullopt` is the Python default None (detect, then cache).
// An empty vector is an empty list: no detection, and no cache.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// Not in subject_matte.py. scene_map and edit_api already call these, and those
// files are not this port. Empty means the people model is missing: personMatte
// throws, and cut treats that the way Python treats person_matte returning None.
void setPeopleModelPath(const std::string &path);
const std::string &peopleModelPath();

// _key(rgb). "<height>x<width>:" plus the lowercase md5 of the 48×48 uint8 bytes.
std::string key(const cv::Mat &rgb);

// _faces(rgb8). Boxes are fractions of the frame: x, y, width, height (float64).
std::vector<std::array<double, 4>> faces(const cv::Mat &rgb8);

// cut(rgb, faces=None). Soft 0..1 float32 mask the size of rgb.
// A failure inside the try (person_matte / detect / grabCut) is a zero mask.
cv::Mat cut(const cv::Mat &rgb, const std::optional<std::vector<std::array<double, 4>>> &faces = std::nullopt);

// _grabcut(rgb8, boxes). rgb8 is uint8 RGB. boxes are fractions of the frame.
cv::Mat grabcut(const cv::Mat &rgb8, const std::vector<std::array<double, 4>> &boxes);

// subject_matte.py forget(). Drops the cut cache.
void subjectMatteForget();

}  // namespace fpk::edit
