// Adobe Raw looks (Adobe Color, Vivid, …) read from their own XMP files.
// camera_raw/looks.py.
//
// edit_profiles.h declares another rawLook(const std::string &): that one is
// RAW_LOOKS.get and returns (name, uuid). looks.raw_look is in the inline
// namespace below so a translation unit that includes only this header calls
// fpk::edit::rawLook and links. A translation unit that includes both headers
// sees two rawLook overloads that differ only by return type, which is
// ill-formed. The integrator renames the edit_profiles accessor
// (engine-tests/logs/looks_temperature.md) and then this inline namespace
// can be removed.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "adobe_tables.h"

namespace fpk::edit {

struct RawLook {
    std::string cameraProfile;
    std::optional<LookTable> lookTable;
    // Point curve in sRGB tone, float32 samples, or empty when Python's curve is None.
    std::optional<std::vector<float>> curve;
};

inline const RawLook PLAIN{"Adobe Standard", std::nullopt, std::nullopt};

// edit_profiles.RAW_LOOKS.get. Both strings empty when the key is absent.
// Copied in looks.cpp: the accessor already shipped as edit_profiles.h rawLook.
std::pair<std::string, std::string> rawLooksGet(const std::string &profileId);

// looks.raw_look. nullopt when Python returns None.
inline namespace looks_py {
std::optional<RawLook> rawLook(const std::string &profileId);
}

}  // namespace fpk::edit
