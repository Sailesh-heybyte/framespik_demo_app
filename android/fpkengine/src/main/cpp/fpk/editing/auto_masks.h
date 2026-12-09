// auto_settings.subject_masks (auto_settings.py:1071).
// Two radial masks from the face boxes. The desktop deletes `rendered` and `person_box`.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cv {
class Mat;
}

namespace fpk::editjson {
struct Json;
}

namespace fpk::edit {

// auto_settings.py:116. Field order is the dataclass order.
// subject_masks reads only `light`. One definition of this record should be shared.
struct SceneReading {
    std::string scene;
    std::vector<std::string> tags;
    int faces = 0;
    std::optional<double> faceLight;
    double key = 0.18;
    std::optional<double> iso;
    std::string light = "daylight";
    std::string dominant;
};

// One face, in pixels: x, y, width, height. The same order as the Python tuples.
struct SubjectBox {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

// One mask dict. Key order matches the desktop insertion order.
struct SubjectMask {
    std::string name;
    std::string kind;
    double left = 0;
    double top = 0;
    double right = 0;
    double bottom = 0;
    int feather = 0;
    bool inverted = false;
    double exposure = 0;
    int saturation = 0;
    int warmth = 0;
};

// shape is (height, width), the same order as ndarray.shape[:2].
// faceLight nullopt is Python None. rendered and personBox are accepted and unused.
// An empty box list returns an empty vector. A divisor of 0 throws
// "ZeroDivisionError: float division by zero". A non-empty list whose boxes all
// fail the 0.35 area cut throws "ValueError: min() iterable argument is empty".
std::vector<SubjectMask> subjectMasks(const std::vector<SubjectBox> &boxes, std::pair<int, int> shape,
                                      const SceneReading &reading, std::optional<double> faceLight = std::nullopt,
                                      const cv::Mat *rendered = nullptr,
                                      const fpk::editjson::Json *personBox = nullptr);

}  // namespace fpk::edit
