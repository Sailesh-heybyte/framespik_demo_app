// Declarations looks.raw_look needs from edit_profiles.py that are missing from
// edit_profiles.h, or that cannot be included next to looks.h (that header
// already declares a different rawLook).
//
// Integrator: when edit_profiles.h's rawLook accessor is renamed, looks.cpp can
// include edit_profiles.h and call profileEntry directly. Replace _table with
// edit_profiles._table (edit_profiles.py:325) and delete the throw in
// edit_profiles_api.cpp.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "adobe_tables.h"

namespace fpk::edit {

// The ProfileEntry fields looks.raw_look reads: name, look_key, curves['luma'].
struct RawLookProfile {
    std::string name;
    std::string lookKey;
    std::vector<std::pair<int, int>> luma;
};

// edit_profiles.profile_entry. nullopt when Python returns None.
std::optional<RawLookProfile> profileEntryForLook(const std::string &profileId);

// edit_profiles._table. std::monostate is None. LookTable and RgbTable are the
// two classes Python returns. Throws when the table text has to be read and
// that read is not ported (see edit_profiles_api.cpp).
std::variant<std::monostate, LookTable, RgbTable> _table(const RawLookProfile &entry, const std::string &key);

}  // namespace fpk::edit
