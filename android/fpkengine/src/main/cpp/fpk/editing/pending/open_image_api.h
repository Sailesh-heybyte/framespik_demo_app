// imaging.open_image.camera_look (open_image.py:287). open_image.h does not export it,
// and fpk/imaging is not edited by this port. The definition is in edit_source.cpp.
#pragma once

#include <optional>
#include <string>

#include "pil_image.h"

namespace fpk::img {

// camera_look(path, max_edge=None, *, detail=False). detail is keyword-only in Python.
fpk::img::PilImage cameraLook(const std::string &path, std::optional<int> maxEdge = std::nullopt, bool detail = false);

}  // namespace fpk::img
