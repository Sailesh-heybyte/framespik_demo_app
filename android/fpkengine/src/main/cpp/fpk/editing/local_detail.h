// local_ops.py detail (536) and grain_soften (584).
// Python floats are double. local_ops.h still declares float overloads of these
// two names; those are the previous port. Callers that pass double bind here.
#pragma once

#include <vector>

#include <opencv2/core.hpp>

#include "local_ops.h"

namespace fpk::edit {

// values nullptr is Python None. An empty vector is []. ratio is preview/full.
cv::Mat detail(const cv::Mat &rgb, const std::vector<int> *values, double scale, double ratio = 1.0);

// params nullptr uses tuning()["grain"]. The Tune is only read during the call.
cv::Mat grainSoften(const cv::Mat &rgb, double amount, double size = 25.0, double ratio = 1.0,
                    const Tune *params = nullptr);

// local_ops.py:593, the sigma grainSoften blurs with. Not a desktop function.
// amount <= 0 does not call this (grain_soften returns before the interp).
double grainSoftenSigma(double size, double ratio, const Tune *params);

}  // namespace fpk::edit
