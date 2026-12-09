#pragma once

#include <string>

#include "json_util.h"

namespace fpk::edit {

// edit_styles.py STYLES and DEFAULT_STYLE. Order is the desktop tuple order.
inline const char *const styles[] = {"natural", "bw"};
inline constexpr int styleCount = 2;
inline constexpr const char *defaultStyle = "natural";

// normalize_style(value). `value` is the string the desktop passes (`style: str`).
// Empty is falsy, so it takes the same path as `str('' or '')`.
std::string normalizeStyle(const std::string &value);

// apply_style(panel, style, light='daylight'). `light` is accepted and unused,
// the same as the desktop body. The input object is not modified.
fpk::editjson::Json applyStyle(const fpk::editjson::Json &panel, const std::string &style,
                               const std::string &light = "daylight");

}  // namespace fpk::edit
