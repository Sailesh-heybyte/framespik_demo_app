#include "looks.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "curves.h"
#include "pending/edit_profiles_api.h"

namespace fpk::edit {

namespace {

struct NamedLook {
    const char *id;
    const char *name;
    const char *uuid;
};

// edit_profiles.RAW_LOOKS (edit_profiles.py:45-53). Same keys, names, and UUIDs.
const NamedLook kRawLooks[] = {
    {"color", "Adobe Color", "B952C231111CD8E0ECCF14B86BAA7077"},
    {"adobe-color", "Adobe Color", "B952C231111CD8E0ECCF14B86BAA7077"},
    {"landscape", "Adobe Landscape", "6F9C877E84273F4E8271E6B91BEB36A1"},
    {"monochrome", "Adobe Monochrome", "0CFE8F8AB5F63B2A73CE0B0077D20817"},
    {"neutral", "Adobe Neutral", "1E8E067A11CD44394A3C36A327BB34D1"},
    {"portrait", "Adobe Portrait", "D6496412E06A83789C499DF9540AA616"},
    {"vivid", "Adobe Vivid", "EA1DE074F188405965EF399C72C221D9"},
};

bool notPorted(const std::exception &err) {
    const char *text = err.what();
    const char prefix[] = "NOT-PORTED:";
    return text != nullptr && std::strncmp(text, prefix, sizeof prefix - 1) == 0;
}

void warnLook(const std::string &name) {
    std::fprintf(stderr, "Look table of %s could not be read\n", name.c_str());
}

}  // namespace

std::pair<std::string, std::string> rawLooksGet(const std::string &profileId) {
    for (const NamedLook &row : kRawLooks)
        if (profileId == row.id) return {row.name, row.uuid};
    return {};
}

inline namespace looks_py {
std::optional<RawLook> rawLook(const std::string &profileId) {
    if (profileId == "standard" || profileId == "adobe-standard") return PLAIN;
    const std::pair<std::string, std::string> named = rawLooksGet(profileId);
    if (named.first.empty()) return std::nullopt;
    const std::optional<RawLookProfile> entry = profileEntryForLook(named.second);
    if (!entry) return std::nullopt;
    std::variant<std::monostate, LookTable, RgbTable> table;
    try {
        table = _table(*entry, entry->lookKey);
    } catch (const std::runtime_error &err) {
        if (notPorted(err)) throw;
        warnLook(entry->name);
        return std::nullopt;
    } catch (const std::exception &) {
        warnLook(entry->name);
        return std::nullopt;
    } catch (...) {
        warnLook(entry->name);
        return std::nullopt;
    }
    CurvePoints points;
    points.reserve(entry->luma.size());
    for (const std::pair<int, int> &knot : entry->luma)
        points.emplace_back(static_cast<double>(knot.first) / 255.0, static_cast<double>(knot.second) / 255.0);
    RawLook out;
    out.cameraProfile = "Adobe Standard";
    if (const LookTable *look = std::get_if<LookTable>(&table)) out.lookTable = *look;
    // curves.is_identity is curveIsIdentity in curves.h. curves.spline_table is splineTable.
    if (points.size() >= 2 && !curveIsIdentity(points)) out.curve = splineTable(points);
    return out;
}
}  // inline namespace looks_py

}  // namespace fpk::edit
