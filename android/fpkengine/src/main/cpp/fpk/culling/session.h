// analyze.finish_session: the whole shoot's culling, from analysed frames to the JSON the
// desktop returns (images, stacks, people, counts).
#pragma once

#include <string>
#include <vector>

#include "frame_record.h"
#include "metrics.h"

namespace fpk::cull {

std::string finishSession(std::vector<FrameRecord *> &frames, const CullMetrics *metrics);

}  // namespace fpk::cull
