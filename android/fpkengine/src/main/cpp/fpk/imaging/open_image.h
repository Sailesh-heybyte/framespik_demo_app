// cullGrade/imaging/open_image.py open_rgb and cullGrade/imaging/decode.py.
#pragma once

#include <optional>
#include <string>
#include <utility>

#include "pil_image.h"

namespace fpk::img {

constexpr int THUMB_EDGE = 1400;
constexpr int DETECT_EDGE = 2048;  // album upload reads faces on a long side of 2048
constexpr int PREVIEW_EDGE = 420;
constexpr int REVIEW_EDGE = 1400;
constexpr int MIN_PREVIEW_EDGE = 1000;

// open_rgb(path, max_edge): an upright RGB picture.
PilImage openRgb(const std::string &path, std::optional<int> maxEdge = std::nullopt);

// decode_thumb(path, max_edge)
PilImage decodeThumb(const std::string &path, int maxEdge = THUMB_EDGE);

// decode_for_analysis(path, max_edge): the measuring picture and, for a JPEG, the larger
// picture faces are found on (from the same decode). A RAW returns no larger picture.
std::pair<PilImage, std::optional<PilImage>> decodeForAnalysis(const std::string &path, int maxEdge = THUMB_EDGE);

}  // namespace fpk::img
