// auto_settings.py auto_values (1917) and the edit_api.cpp entry points.
//
// Wave-1 units each define their own WorkCopy or SceneReading. This header
// uses none of those names. auto_settings.cpp calls the pending-api units
// (balance, colour, polish). The other calls are defined in translation units
// that can include the matching header:
//   readSceneOf, naturalRenderCheckOf, evenParametricOf, styleSuggestOf
//     — auto_settings_bridge.cpp (auto_exposure.h + auto_render.h + style_memory.h)
//   toneSectionOf, measureFaceOf, subjectMasksOf
//     — auto_event.cpp (auto_tone.h, which includes auto_masks.h)
#pragma once

#include <array>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "json_util.h"

namespace fpk::edit {

// auto_settings.py:116, carried across the units that cannot share a struct.
struct SceneView {
    std::string scene;
    std::vector<std::string> tags;
    int faces = 0;
    bool hasFaceLight = false;
    double faceLight = 0;
    double key = 0.18;
    bool hasIso = false;
    double iso = 0;
    std::string light = "daylight";
    std::string dominant;
};

struct ToneOut {
    fpk::editjson::Json values;
    std::string intent;
};

struct RenderOut {
    fpk::editjson::Json values;
    // type Null when Python parametric is None. An object, including {}, is a dict.
    fpk::editjson::Json parametric;
    cv::Mat shown;
};

// auto_values(path, edit=None, style='natural', event_dir=None, style_root=None).
// A null pointer is Python None. The return is the dict auto_values returns.
fpk::editjson::Json autoValues(const std::string &path, const fpk::editjson::Json *edit, const std::string &style,
                               const std::string *eventDir, const std::string *styleRoot);

// edit_api.cpp calls these. noteScene / warmSceneMaps remember the event directory
// because that file cannot be edited to pass it into the 3-argument autoValues.
// strength is accepted and unused: auto_values has no strength argument, and
// auto_event._run stores strength 100 on the edit.
void noteScene(const std::string &photo, const std::string &eventDir);
void warmSceneMaps(const std::vector<std::string> &photos, const std::string &eventDir);
void autoValues(const std::string &photo, const std::string &style, const std::string &strength);

// auto_settings.py:254. iso is omitted when hasIso is false (Python None).
SceneView readSceneOf(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &faces, bool hasIso, double iso);

// Lines 1977-1986. values keeps insertion order. exposure stays a float; the
// other sliders this block writes are ints.
ToneOut toneSectionOf(const cv::Mat &image, const cv::Mat &faceMask, const cv::Mat &skinMask, const cv::Mat &greyMask,
                      const fpk::editjson::Json &bias, const std::string &develop, double clipped, bool whiteNeutral,
                      fpk::editjson::Json values, const SceneView &reading, const cv::Mat &rgb);

// _measure(shown, work)['face']. -1 is the Python miss.
double measureFaceOf(const cv::Mat &shown, const cv::Mat &faceMask, const cv::Mat &skinMask);

// subject_masks. The return is a JSON array in desktop key order.
// personBox null is Python None. rendered is accepted by the desktop and unused.
fpk::editjson::Json subjectMasksOf(const std::vector<std::array<int, 4>> &boxes, int height, int width,
                                   const SceneView &reading, bool hasFaceLight, double faceLight,
                                   const fpk::editjson::Json *personBox);

// Lines 2015-2053. parametric null is None.
RenderOut naturalRenderCheckOf(const cv::Mat &image, const fpk::editjson::Json &bias, const std::string &develop,
                               fpk::editjson::Json values, const fpk::editjson::Json &hsl,
                               const fpk::editjson::Json *parametric, const std::string &intent);

// _even_parametric. A null pointer is None and comes back as JSON null.
fpk::editjson::Json evenParametricOf(const fpk::editjson::Json *parametric);

// style_memory.suggest(root, features, light, skip_id). root null is None.
// The return is {"moves": {...}, "evidence": <float>}, the shape styleSuggest already uses.
fpk::editjson::Json styleSuggestOf(const std::string *root, const fpk::editjson::Json &features, const std::string &light,
                                   const std::string &skipId);

}  // namespace fpk::edit
