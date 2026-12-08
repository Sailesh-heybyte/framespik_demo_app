#pragma once

#include <string>
#include <vector>

namespace fpk::edit {

// The desktop order is note_scene, then warm_scene_maps, then auto_values.
// These throw until the unread finishers in auto_settings.py are translated.
void noteScene(const std::string &photo, const std::string &eventDir);
void warmSceneMaps(const std::vector<std::string> &photos, const std::string &eventDir);
void autoValues(const std::string &photo, const std::string &style, const std::string &strength);

}  // namespace fpk::edit
