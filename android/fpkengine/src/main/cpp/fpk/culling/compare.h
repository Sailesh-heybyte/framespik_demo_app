// compare.py (best of each moment, cull buckets, keep ranks), winners.py, and bursts.py's
// apply_stack_roles / pick_winner_index.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "bursts.h"
#include "metrics.h"

namespace fpk::cull {

constexpr double CROWN_MARGIN_MIN = 0.02;

FrameRecord *pickBest(const std::vector<FrameRecord *> &frames, const CullMetrics *metrics);
bool vipEyesClosed(const FrameRecord &frame, double closedBelow, double moderate = 0.45);
void assignCullBuckets(std::vector<Stack> &stacks, const CullMetrics *metrics);
void assignKeepRanks(std::vector<Stack> &stacks);
std::vector<std::pair<std::string, std::vector<std::string>>> cullGroups(const std::vector<Stack> &stacks);

size_t pickWinnerIndex(const std::vector<FrameRecord *> &frames, const std::string &stackKind, const CullMetrics *metrics);
void applyStackRoles(std::vector<Stack> &stacks, const CullMetrics *metrics);

std::string roleFromStars(int stars);
void settleBurstWinners(std::vector<Stack> &stacks, const std::set<std::string> &vipIds);

}  // namespace fpk::cull
