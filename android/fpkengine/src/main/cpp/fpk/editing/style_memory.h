// style_memory.py. residual/suggest take a JSON store. load/learn/summary use edit-style.json.
#pragma once

#include "json_util.h"

#include <optional>
#include <string>

namespace fpk::edit {

fpk::editjson::Json styleResidual(const fpk::editjson::Json &edit, const fpk::editjson::Json &base, bool skipBalance);
// {"moves": {...}, "evidence": <float64>}
fpk::editjson::Json styleSuggest(const fpk::editjson::Json &store, const fpk::editjson::Json &features, const std::string &light,
                                 const std::string &skipId);

// json.loads. Throws std::runtime_error on invalid JSON.
// An integer token (no '.' and no exponent) keeps its canonical decimal in Json::s
// and its value in Json::n. A float token leaves s empty. styleLoad() and the probe use this
// so json.dumps can tell Python ints from floats. Duplicate object keys keep the first
// position and the last value.
fpk::editjson::Json styleLoads(const std::string &text);

// style_memory.py load (72). root is nullopt when Python passes None.
fpk::editjson::Json styleLoad(const std::optional<std::string> &root);
// style_memory.py learn (120). Same argument order as the Python function.
void learn(const std::optional<std::string> &root, const std::string &photoId, const fpk::editjson::Json &features,
           const std::string &light, const fpk::editjson::Json &gaps, const std::string &source);
// style_memory.py summary (175).
fpk::editjson::Json summary(const std::optional<std::string> &root);

}  // namespace fpk::edit
