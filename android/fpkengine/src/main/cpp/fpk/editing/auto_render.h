// Natural render and the clip/lift second render.
// Desktop: photoCulling/services/cullGrade/editing/auto_settings.py
//   evenParametric     616-625
//   meanL              1165-1166
//   detailLost         1169-1177
//   budgetedRender     1191-1199
//   renderNatural      1202-1213
//   panelRgb           1227-1235
//   naturalRenderCheck 2015-2053  (the block inside auto_values)
#pragma once

#include <optional>
#include <string>
#include <utility>

#include <opencv2/core.hpp>

#include "json_util.h"

namespace fpk::edit {

// auto_settings.py:127 WorkCopy. Masks are carried for the integrator.
// This unit reads image (RGB uint8, the PIL image), bias, and develop.
// faceMask / skinMask / greyMask: empty Mat means None. clipped is the Python float.
struct WorkCopy {
    cv::Mat image;
    cv::Mat faceMask;
    fpk::editjson::Json bias;
    std::string develop;
    cv::Mat skinMask;
    cv::Mat greyMask;
    double clipped = 0;
    bool whiteNeutral = false;
};

// _even_parametric. None and {} come back unchanged. Otherwise darks is raised
// in place when it falls further than -(lights + 4), and the same object is returned.
std::optional<fpk::editjson::Json> evenParametric(std::optional<fpk::editjson::Json> parametric);

// _mean_l. rgb is float32 RGB in 0..1, the array _lab sees. Returns the Python float
// (float32 channel mean, widened).
double meanL(const cv::Mat &rgb);

// _detail_lost. (blown, crushed) as Python floats, percents.
std::pair<double, double> detailLost(const cv::Mat &before, const cv::Mat &after);

// _budgeted_render. A null pointer is Python None. A non-null panel wins,
// including an empty object. values None or {} is the empty grade.
cv::Mat budgetedRender(WorkCopy &work, const fpk::editjson::Json *values, const fpk::editjson::Json *hsl,
                       const fpk::editjson::Json *panel);

// _panel_rgb. grade, curve, develop from panelToEngine, plus this work's bias and develop.
cv::Mat panelRgb(WorkCopy &work, const fpk::editjson::Json &panel);

// _render_natural. parametric None is skipped. work.develop is restored before return.
cv::Mat renderNatural(WorkCopy &work, const fpk::editjson::Json &values, const fpk::editjson::Json &hsl,
                      const std::optional<fpk::editjson::Json> &parametric);

// auto_values lines 2015-2053.
// One natural render. A second render runs only when the clip or lift check misses,
// and that second render covers the clip and the lift together.
// Mutates values. Rebinds parametric (the retry is kept, or the saved dict / None is put back).
// Returns the shown picture (float32 RGB, 0..1) that the rest of auto_values reads.
// intent is the string from _tone: "low", "normal", or "high".
cv::Mat naturalRenderCheck(WorkCopy &work, fpk::editjson::Json &values, const fpk::editjson::Json &hsl,
                           std::optional<fpk::editjson::Json> &parametric, const std::string &intent);

}  // namespace fpk::edit
