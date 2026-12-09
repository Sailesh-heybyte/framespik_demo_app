// event_memory.py. record/load write auto-event.json. The event* helpers below
// are the earlier in-memory peers/anchors API; probe.cpp still calls those names.
#pragma once

#include "json_util.h"
#include "pending/pyjson_api.h"

#include <optional>
#include <string>

namespace fpk::edit {

// Rows kept by load(): names starting with '_' and rows that still describe the current start.
fpk::editjson::Json eventLoad(const fpk::editjson::Json &store);
fpk::editjson::Json eventPeers(const fpk::editjson::Json &store, const std::string &name, const std::string &light,
                               const fpk::editjson::Json *stamp, const fpk::editjson::Json *cast);
std::string eventSceneLight(const fpk::editjson::Json &store, const std::string &name, const std::string &light,
                            const fpk::editjson::Json *stamp, const fpk::editjson::Json *cast);
fpk::editjson::Json eventBalanceAnchor(const fpk::editjson::Json &rows);
fpk::editjson::Json eventSkinAnchor(const fpk::editjson::Json &rows);
fpk::editjson::Json eventFinishAnchor(const fpk::editjson::Json &rows);

// Reads auto-event.json. An empty or unreadable file is an empty store. Does not throw.
void eventMemoryLoad(const std::string &eventDir);

// json.loads. Throws std::runtime_error on invalid JSON (json.JSONDecodeError).
PyJson loads(const std::string &text);

// load(folder). nullopt is None: an empty object. A missing, unreadable,
// or non-dict file is an empty object. Does not throw.
PyJson load(const std::optional<std::string> &folder);

// record(folder, name, row). None or an empty name returns without writing.
// A row that is not an object throws. OSError while saving is swallowed.
void record(const std::optional<std::string> &folder, const std::string &name, const PyJson &row);

}  // namespace fpk::edit
