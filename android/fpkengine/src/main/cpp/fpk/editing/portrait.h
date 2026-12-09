// Portrait retouch. The desktop specification is portrait.py: normalize, apply_portrait,
// and every helper from _retouch_face through _mouth_mask. detect_faces stays in
// portrait_faces.h. Face is that header's struct.
#pragma once

#include <map>
#include <string>

#include <opencv2/core.hpp>

#include "portrait_faces.h"

namespace fpk::edit {

// One dict entry. A missing key is absent from PortraitInput::fields.
// Null is JSON null / Python None. Bad is a list, object, or anything float() rejects.
struct PyScalar {
    enum class Kind { Null, Number, Bool, String, Bad };
    Kind kind = Kind::Null;
    double number = 0;
    bool flag = false;
    std::string text;
};

// isDict is false for None and for every non-dict. normalize_portrait then returns {}.
struct PortraitInput {
    bool isDict = false;
    std::map<std::string, PyScalar> fields;
};

inline PyScalar pyNumber(double value) {
    PyScalar out;
    out.kind = PyScalar::Kind::Number;
    out.number = value;
    return out;
}

// portrait.py normalize_portrait, line 53. Values are the clamped controls that were
// non-zero, plus strength (100 when the key was missing or None).
std::map<std::string, int> normalizePortrait(const PortraitInput &values);

// portrait.py portrait_is_off, line 67. An empty map is None or {}.
bool portraitIsOff(const std::map<std::string, int> &values);

// portrait.py apply_portrait, line 80. `image` is RGB uint8, the array
// Image.convert('RGB') would have produced. Other modes throw NOT-PORTED.
// The same buffer comes back when the pass is skipped.
cv::Mat applyPortrait(const cv::Mat &image, const PortraitInput &values);

// portrait.py _retouch_face, line 174. `on` is the normalized dict. `scale` is the
// strength fraction the caller already computed (apply_portrait uses strength/100).
void retouchFace(cv::Mat &rgb, const Face &face, const std::map<std::string, int> &on, double scale);

// portrait.py _neck_mask, line 256. rows, cols are numpy shape[:2]. Box is x, y, w, h.
// This is the geometric mask only; the caller multiplies by the skin gate.
cv::Mat neckMask(int rows, int cols, int x, int y, int w, int h);

}  // namespace fpk::edit
