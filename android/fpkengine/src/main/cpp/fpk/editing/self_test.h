// Device edit self-test. Same case list as the desktop check in EDITING_PLAN.md §3.2:
// each photo in the folder (and in ARAW/) × Auto, then the 10 test presets and 5 built-ins
// at strength 100 and 50. Auto is one event (autoEvent). Each case then goes through
// sidecarText and renderEdit.
#pragma once

#include <string>

namespace fpk::edit {

std::string editSelfTest(const std::string &inputDir, const std::string &outDir);

}  // namespace fpk::edit
