#include "pending/edit_profiles_api.h"

#include <algorithm>
#include <stdexcept>

#include "edit_profiles.h"

namespace fpk::edit {

std::optional<RawLookProfile> profileEntryForLook(const std::string &profileId) {
    const std::optional<ProfileEntry> entry = profileEntry(profileId);
    if (!entry) return std::nullopt;
    RawLookProfile out;
    out.name = entry->name;
    out.lookKey = entry->lookKey;
    const auto luma = std::find_if(entry->curves.begin(), entry->curves.end(),
                                    [](const auto &item) { return item.first == "luma"; });
    if (luma != entry->curves.end()) out.luma = luma->second;
    return out;
}

std::variant<std::monostate, LookTable, RgbTable> _table(const RawLookProfile &entry, const std::string &key) {
    (void)entry;
    if (key.empty()) return std::monostate{};
    throw std::runtime_error(
        "NOT-PORTED: edit_profiles._table (edit_profiles.py:325) reads crs:Table_<key> from the profile "
        "XMP. edit_profiles.h does not declare _table, and ProfileEntry has no file path.");
}

}  // namespace fpk::edit
