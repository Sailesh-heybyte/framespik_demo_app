// auto_settings.py:1058 calls read(rgb, faces, path, event_dir) and discards the map.
// scene_map.h declares read(rgb, faces=None, path=None, event_dir=None, providers=None)
// with cv::Rect boxes. This overload is the call auto_scene_notes.cpp makes.
#pragma once

#include <array>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "../scene_map.h"

namespace fpk::edit {

inline void read(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &faces, const std::string &path,
                 const std::string &eventDir) {
    std::vector<cv::Rect> boxes;
    boxes.reserve(faces.size());
    for (const std::array<int, 4> &box : faces) boxes.emplace_back(box[0], box[1], box[2], box[3]);
    using RealRead = SceneMap (*)(const cv::Mat &, const std::vector<cv::Rect> *, const std::string *, const std::string *,
                                  const std::vector<std::string> *);
    const RealRead real = static_cast<RealRead>(read);
    // An empty list is still a list. nullptr would be Python None.
    (void)real(rgb, &boxes, &path, &eventDir, nullptr);
}

}  // namespace fpk::edit
