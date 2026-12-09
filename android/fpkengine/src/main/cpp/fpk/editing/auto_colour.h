// Colour section of auto_settings.py: _colour, then the sky HSL lines in auto_values.
#pragma once

#include <string>
#include <utility>

#include <opencv2/core.hpp>

#include "pending/auto_settings_api.h"

namespace fpk::edit {

// Body of _colour after `_render` returns. `rendered` is that float32 RGB.
// The probe compares this on the same pixels the desktop render produced.
// meanChroma, when not null, receives float(the float32 mean) from auto_settings.py:767.
std::pair<PanelValues, Hsl> colourOnRender(const cv::Mat &rendered, PanelValues values,
                                           const SceneReading &reading, const cv::Mat &skinMask,
                                           double *meanChroma = nullptr);

// auto_settings.py:759 _colour(work, values, reading) -> (values, hsl)
inline std::pair<PanelValues, Hsl> colour(const WorkCopy &work, PanelValues values,
                                          const SceneReading &reading) {
    const cv::Mat rendered = render(work, values, nullptr);
    return colourOnRender(rendered, std::move(values), reading, work.skinMask);
}

// auto_settings.py:1988-1989. Those lines are inline in auto_values, not a def.
// They overwrite hsl["blue"] for a sky that is not stage light.
void colourSky(Hsl &hsl, const std::string &intent, const SceneReading &reading);

}  // namespace fpk::edit
