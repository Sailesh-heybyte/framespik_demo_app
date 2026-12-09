// Tone section of auto_settings.auto_values (desktop v5.0.3).
//
// auto_settings.py:1977-1986, and the functions that call reaches:
//   _tone 681, _picture_intent 578, _shown 571, _face_target 596,
//   _preview_work 628, _exposure_step 646, _take_exposure_step 676,
//   _measure 543, _search 561.
//
// _tone's third return is always None. parametric is not set here.
// toneAfter is the slider block immediately after the _tone call
// (contrast, dehaze, PRESENCE). It reads the float rgb from
// auto_values.py:1942, the picture before _tone runs.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "auto_masks.h"

namespace fpk::edit {

// auto_settings.py:128. An empty mask Mat is Python None.
// image is RGB uint8, the layout numpy.asarray(Image) gives.
// Masks are CV_8UC1 with values 0 and 1, the same shape as the image they index.
struct WorkCopy {
    cv::Mat image;
    cv::Mat faceMask;
    std::map<std::string, double> bias;
    std::string develop;
    cv::Mat skinMask;
    cv::Mat greyMask;
    double clipped = 0;
    bool whiteNeutral = false;
};

// _measure's dict. Every value is a Python float.
struct Measure {
    double key = 0;
    double face = -1;
    double top = 0;
    double bright = 0;
    double clip = 0;
    double floor = 0;
    double low = 0;
};

// First return of _shown is the gamma-encoded RGB (float32). Second is linear luminance (float32).
struct Shown {
    cv::Mat rgb;
    cv::Mat light;
};

// _picture_intent. grey is shown.mean(axis=2), float32. The scalars are Python floats.
struct PictureIntent {
    std::string intent;
    double key = 0;
    double face = -1;
    double clip = 0;
    double mean = 0;
    cv::Mat grey;
};

Shown shown(const WorkCopy &work, double stops);
PictureIntent pictureIntent(const WorkCopy &work, const SceneReading &reading, double stops);
double faceTarget(const WorkCopy &work, const SceneReading &reading);
Measure measure(const cv::Mat &rgb, const WorkCopy &work);
double search(const WorkCopy &work, const std::map<std::string, double> &values, const std::string &name,
              const std::vector<double> &candidates, const std::function<double(const Measure &, double)> &score);
WorkCopy previewWork(const WorkCopy &work);
double exposureStep(const Measure &measured, const SceneReading &reading, double faceTargetValue, double allowedClip,
                    double target);
void takeExposureStep(std::map<std::string, double> &values, double step);

// Mutates values. Returns intent. The parametric return is always null.
std::string tone(const WorkCopy &work, std::map<std::string, double> &values, const SceneReading &reading);

// auto_settings.py:1978-1986. rgb is CV_32FC3 in 0..1, the array at line 1942.
void toneAfter(std::map<std::string, double> &values, const SceneReading &reading, const cv::Mat &rgb,
               const std::string &intent);

// Lines 1977-1986 together.
std::string toneSection(const WorkCopy &work, std::map<std::string, double> &values, const SceneReading &reading,
                        const cv::Mat &rgb);

}  // namespace fpk::edit
