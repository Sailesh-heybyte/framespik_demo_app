#include "auto_settings.h"

#include <stdexcept>

namespace fpk::edit {

void noteScene(const std::string &, const std::string &) { throw std::runtime_error("auto_settings::note_scene"); }
void warmSceneMaps(const std::vector<std::string> &, const std::string &) { throw std::runtime_error("auto_settings::warm_scene_maps"); }
void autoValues(const std::string &, const std::string &, const std::string &) { throw std::runtime_error("auto_settings::auto_values"); }

}  // namespace fpk::edit
