// scene_map.py (desktop v5.0.3). People, sky, foliage, palette.
//
// sceneRecall is recall(). An empty Mat is Python None.
// personMatte throws std::runtime_error("scene_map::person_matte") when the
// people model cannot run. subject_matte.cut catches that and treats it as
// person_matte returning None. A zeros Mat of rgb8's size means the model ran
// and accepted no one.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

#include "pyjson.h"

namespace fpk::edit {

struct Region {
    double share = 0;
    double lightness = 0;
    double spread = 0;
    double a = 0;
    double b = 0;
    double hue = 0;
    double clippedWhite = 0;
    double crushedBlack = 0;
    std::string source = "none";
    double confidence = 0;
};

struct Swatch {
    double lightness = 0;
    double a = 0;
    double b = 0;
    double share = 0;
    std::string region;
    std::string relation;
};

// Pixel box on the fitted image, as _accept receives it. x, y, width, height.
struct FaceBox {
    double x = 0;
    double y = 0;
    double w = 0;
    double h = 0;
};

struct Decision {
    bool kept = false;
    std::string reason;
    double share = 0;
    double sure = 0;
    double clothes = 0;
    double other = 0;
    bool face = false;
};

struct MainBox {
    double left = 0;
    double top = 0;
    double right = 0;
    double bottom = 0;
    int feather = 70;
};

struct SceneMap {
    std::vector<std::pair<std::string, Region>> regions;
    std::vector<Swatch> palette;
    // Unrounded skin hue used to build harmony. 50 when skin.share is 0.
    double skinHue = 50;
    bool harmonyFromCache = false;
    PyJson harmonyCache;
    std::optional<MainBox> mainBox;
    std::map<std::string, cv::Mat> masks;
    std::optional<double> ev;
    std::vector<Decision> decisions;

    // json.dumps(as_dict()), indent None, default separators.
    std::string asDict() const;
};

// read(rgb, faces=None, path=None, event_dir=None, providers=None).
// faces are integer pixel boxes (x, y, width, height) on rgb. nullptr is None.
// path and eventDir nullptr are None. providers nullptr is None.
SceneMap read(const cv::Mat &rgb, const std::vector<cv::Rect> *faces = nullptr, const std::string *path = nullptr,
              const std::string *eventDir = nullptr, const std::vector<std::string> *providers = nullptr);

// person_matte(rgb8, faces). faces are fractions of the frame. nullptr or empty is no boxes.
// Throws std::runtime_error("scene_map::person_matte") when the model cannot run.
cv::Mat personMatte(const cv::Mat &rgb8, const std::vector<cv::Rect2d> *faces);

// _accept. probabilities is float32 H×W×6 (CV_32FC(6)). The mask is uint8 0/1.
std::pair<cv::Mat, std::vector<Decision>> accept(const cv::Mat &probabilities, const std::vector<FaceBox> &faces, int width,
                                                 int height);

// json.dumps of the decision list _accept returns.
std::string decisionsJson(const std::vector<Decision> &rows);

void remember(const cv::Mat &rgb, const std::map<std::string, cv::Mat> &masks);

// recall. Empty Mat is None.
cv::Mat recall(const cv::Mat &rgb, const std::string &name);
cv::Mat sceneRecall(const cv::Mat &rgb, const std::string &name);

// _exposure_value. nullopt is None.
std::optional<double> exposureValue(const std::string &path);

}  // namespace fpk::edit
