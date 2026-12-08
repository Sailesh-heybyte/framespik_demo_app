// cullGrade/culling/score.py: base axes, quality mix, 1-5 stars and roles.
#pragma once

#include <vector>

#include "bursts.h"
#include "metrics.h"

namespace fpk::cull {

void scoreSession(std::vector<Stack> &stacks, const CullMetrics *metrics);
void assignStars(std::vector<Stack> &stacks, const CullMetrics *metrics);

}  // namespace fpk::cull
