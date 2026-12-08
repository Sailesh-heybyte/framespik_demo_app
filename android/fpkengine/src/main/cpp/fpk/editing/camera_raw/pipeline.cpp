#include "edit_source.h"

#include <stdexcept>

namespace fpk::edit {

// camera_raw.develop returns None when the Adobe look or its profile is missing.
// The phone has no Adobe install, so profile_entry is empty and this is not called
// for the camera bases. A found profile still needs the sensor decode.
void developCameraRaw() { throw std::runtime_error("raw_decode::decode"); }

}  // namespace fpk::edit
