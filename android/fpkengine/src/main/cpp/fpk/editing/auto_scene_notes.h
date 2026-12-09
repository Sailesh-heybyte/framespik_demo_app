// auto_settings.py note_scene (2177) and warm_scene_maps (2156).
// A null event-dir pointer is Python None. auto_settings.h's throwing overloads
// take const std::string &; these are the None-aware ones the integrator should call.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "json_util.h"
#include "pil_image.h"

namespace fpk::edit {

// note_scene(path, event_dir) -> bool. auto_settings.py:2177.
bool noteScene(const std::string &path, const std::string *eventDir);

// warm_scene_maps(sources, event_dir). auto_settings.py:2156.
void warmSceneMaps(const std::vector<std::string> &sources, const std::string *eventDir);

// _faces_for(path, image). auto_settings.py:160. Pops the cache warmSceneMaps filled.
std::vector<std::array<int, 4>> facesFor(const std::string &path, const fpk::img::PilImage &image);

// _start_image(path, profile_edit=None). auto_settings.py:890.
// Both note_scene and warm_scene_maps call it with profile_edit None.
fpk::img::PilImage startImage(const std::string &path, const fpk::editjson::Json *profileEdit = nullptr);

}  // namespace fpk::edit
