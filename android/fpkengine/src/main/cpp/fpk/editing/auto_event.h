// auto_event.py _run (142). One synchronous pass: note every photo, warm the
// scene maps, load event memory, sort by that memory's time then by file name,
// and auto_values each photo that is not a hand edit.
#pragma once

#include <string>
#include <vector>

#include "json_util.h"

namespace fpk::edit {

// Photos are the files _run receives, in the caller's order. eventDir null is
// not this function: _run always has a directory. style is already normalized
// by the caller, the same way start() normalizes before _run.
//
// The return is {"style", "photos":[{"name","status","edit"|"error"}]}.
// status is "edited", "kept", or "failed". Hand edits need the desktop photo
// state under sessions.CACHE; this pass has no row, so nothing is kept.
fpk::editjson::Json runAutoEvent(const std::vector<std::string> &photos, const std::string &eventDir,
                                 const std::string &style);

}  // namespace fpk::edit
