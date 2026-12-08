// basic.py, reject.py, cues.py, judge.py, moments.assign_ai_tags and walk_in.py: the
// per-frame gates and tags the scorer runs before ranking.
#pragma once

#include <vector>

#include "bursts.h"
#include "metrics.h"

namespace fpk::cull {

void applyBasicCull(std::vector<Stack> &stacks, const CullMetrics *metrics);
std::vector<FrameRecord *> basicSurvivors(const std::vector<FrameRecord *> &frames);
bool hardReject(const FrameRecord &frame, const CullMetrics *metrics);
std::vector<std::string> applySceneCues(FrameRecord &frame);
void judgeStacks(std::vector<Stack> &stacks);
std::vector<std::string> assignAiTags(FrameRecord &frame);
void markWalkIns(std::vector<FrameRecord *> &frames);

}  // namespace fpk::cull
