// One analysed photo on disk, bit for bit: every double is stored as its 8 bytes, so a cull
// run from saved records gives exactly the result of a cull run in memory.
#pragma once

#include <string>

#include "frame_record.h"

namespace fpk::cull {

void saveFrame(const FrameRecord &frame, const std::string &path);
FrameRecord loadFrame(const std::string &path);  // throws on a missing, short or foreign file

}  // namespace fpk::cull
