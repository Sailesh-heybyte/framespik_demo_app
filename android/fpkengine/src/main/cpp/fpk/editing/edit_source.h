// edit_source.py: the picture an edit starts from.
#pragma once

#include <optional>
#include <string>
#include <utility>

#include <opencv2/core.hpp>

#include "json_util.h"
#include "pil_image.h"

namespace fpk::edit {

// edit_source.py:27
inline constexpr const char *EMBEDDED = "embedded";
// edit_source.py:28
inline constexpr const char *DEFAULT_BASE = "color";

// edit_source.py:29. color, adobe-color, embedded.
bool isCameraBase(const std::string &base);

// edit_source.py:32. image, grade, developed, source_edge.
struct EditSource {
    fpk::img::PilImage image;
    fpk::editjson::Json grade;
    bool developed = false;
    int sourceEdge = 0;
};

// edit_source.py:43 _fit. max_edge None or 0 leaves the picture alone.
// A positive max_edge thumbnails with Pillow Lanczos (reducing_gap 2.0) when the long edge is larger.
fpk::img::PilImage fit(fpk::img::PilImage image, std::optional<int> maxEdge);

// edit_source.py:50 _with_bias. None and {} both start from {strength: 100}.
fpk::editjson::Json withBias(const std::optional<fpk::editjson::Json> &grade, const std::string &base);

// edit_source.py:60 raw_white(grade, as_shot) -> (temperature, tint), Python floats.
std::pair<double, double> rawWhite(const std::optional<fpk::editjson::Json> &grade, std::pair<double, double> asShot);

// edit_source.py:72 _raw_edge. EXIF long edge, or the fallback picture's long edge when that is 0.
int rawEdge(const std::string &path, const fpk::img::PilImage &fallback);

// edit_source.py:79 open_for_edit(path, max_edge, grade, develop).
// A JSON null grade or develop is Python None. max_edge None is nullopt; 0 is falsy, same as None, for the fit.
EditSource openForEdit(const std::string &path, std::optional<int> maxEdge, const std::optional<fpk::editjson::Json> &grade,
                       const std::optional<fpk::editjson::Json> &develop);

// Signature already used by edit_api.cpp and probe.cpp's edit-open. It calls open_for_edit with
// grade=None and develop={"base": base}. maxEdge <= 0 is Python None. *source is "raw" or "jpeg"
// from the suffix (that argument is not EditSource.developed). *sourceEdge is EditSource.source_edge.
cv::Mat openForEdit(const std::string &path, int maxEdge, const std::string &base, int *sourceEdge, std::string *source);

}  // namespace fpk::edit
