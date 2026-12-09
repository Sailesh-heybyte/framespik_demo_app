// auto_settings.py: polish, the finish-anchor mix, and skin.
//
//   polish            _polish            1005–1042
//   applyFinishAnchor the block          1991–1997  (_FINISH_BAND is line 109)
//   skin              _skin              803–884
//   skinStats         _skin_stats        793–800
//
// Argument order is the Python order. polish writes the same panel it is
// given and returns it. skin returns a new HSL map.
//
// WorkCopy, SceneReading, PanelValues, PanelNumber, Hsl and HslRow are the
// shared records in pending/auto_settings_api.h. render() and lab() are the
// functions that header declares. hueGap() is auto_settings.py:430.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "pending/auto_settings_api.h"

namespace fpk::edit {

PanelValues &polish(const WorkCopy &work, PanelValues &values, const SceneReading &reading);

// anchor nullopt is finish_anchor returning None. An empty vector is an empty
// dict (falsy). intent "low" leaves the panel alone. A key that is not in
// _FINISH_BAND is a Python KeyError.
void applyFinishAnchor(PanelValues &values, const std::optional<std::vector<std::pair<std::string, double>>> &anchor,
                       const std::string &intent);

// target nullopt is the default None. The faces check at auto_settings.py:1998
// is the caller's; _skin does not look at reading.faces.
Hsl skin(const WorkCopy &work, const PanelValues &values, const Hsl &hsl, const SceneReading &reading,
         const std::optional<std::pair<double, double>> &target = std::nullopt);

// nullopt is None (no skin mask). rgb null uses _render; otherwise it is the
// float image _skin_stats was given (CV_32FC3, 0..1).
std::optional<std::array<double, 3>> skinStats(const WorkCopy &work, const PanelValues &values, const Hsl &hsl,
                                               const cv::Mat *rgb = nullptr);

}  // namespace fpk::edit
