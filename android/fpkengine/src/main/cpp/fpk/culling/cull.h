// Per-photo analysis (stage 4.2) and whole-shoot judging (stage 4.3).
#pragma once

#include <string>

namespace fpk::cull {

// One photo. `facesJson` is the face-scan document ({ WH, faces[] }) or "{}".
// Landmarks are the scan's 5 points; eyelid scores follow eyes.py.
std::string analyzePhoto(const std::string &path, const std::string &facesJson);

// `photosJson` is an array of analyzePhoto objects plus id, camera and an optional userRole.
// Bursts use time and hash — the desktop's rule when a frame has no scene embedding.
std::string judgeSession(const std::string &photosJson);

}  // namespace fpk::cull
