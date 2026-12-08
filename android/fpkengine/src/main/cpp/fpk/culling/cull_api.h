// What the app calls. Two steps, as on the desktop:
//   analyzePhoto  - as each photo arrives: _analyze_one plus its scene embedding, saved to disk.
//   cullSession   - when the photographer culls: finish_session over the saved records.
#pragma once

#include <string>
#include <vector>

namespace fpk::cull {

// modelsDir holds face-detect.fpkm, face-landmarks.fpkm, face-identity.fpkm and scene-embed.fpkm.
// Returns the desktop's live_image JSON for that photo. Throws when the models are missing.
std::string analyzePhoto(const std::string &photoPath, const std::string &modelsDir, const std::string &recordPath);

// options: {"duplicates","blinks","focus": "lenient|moderate|strict"} or {"strictness": "H|M|L"},
// plus "shootType", "detectDuplicates", "detectEyes", "detectBlur", "detectHighlights".
// Records that cannot be read are left out. Returns finish_session's JSON.
std::string cullSession(const std::vector<std::string> &recordPaths, const std::string &optionsJson);

}  // namespace fpk::cull
