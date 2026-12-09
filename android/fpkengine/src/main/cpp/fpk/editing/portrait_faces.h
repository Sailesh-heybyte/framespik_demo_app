// portrait.py face detection and boxes (desktop v5.0.3).
// detect_faces, _haar_faces, _face_from_box, _clip_box. Retouch stays in portrait.*.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// DETECT_EDGE, MIN_FACE, SCORE_KEEP.
constexpr int detectEdge = 1280;
constexpr int minFace = 32;
constexpr double scoreKeep = 0.5;

// Face(box, eye_a, eye_b, nose, mouth_a, mouth_b). box is x, y, w, h.
// Points are Python floats (float64).
struct Face {
    std::array<int, 4> box{};
    std::pair<double, double> eyeA{};
    std::pair<double, double> eyeB{};
    std::pair<double, double> nose{};
    std::pair<double, double> mouthA{};
    std::pair<double, double> mouthB{};
};

// init_face_app()'s SCRFD file (.fpkm or .onnx). Empty means the model is missing:
// detect_faces_scrfd fails and detect_faces uses Haar. Not a Python argument.
void setFaceDetectPath(const std::string &path);

// cv2.data.haarcascades + 'haarcascade_frontalface_default.xml'. Empty, or a file
// that does not load, is an empty CascadeClassifier: _haar_faces returns [].
void setHaarCascadePath(const std::string &path);

// detect_faces(rgb). rgb is uint8 RGB, the array apply_portrait passes.
// A non-uint8 image throws NOT-PORTED (the SCRFD port reads uint8).
std::vector<Face> detectFaces(const cv::Mat &rgb);

// _haar_faces(rgb, back, shape). shape is (height, width).
std::vector<Face> haarFaces(const cv::Mat &rgb, double back, std::pair<int, int> shape);

// _face_from_box(box).
Face faceFromBox(const std::array<int, 4> &box);

// _clip_box(x, y, w, h, height, width). nullopt is Python None.
std::optional<std::array<int, 4>> clipBox(double x, double y, double w, double h, int height, int width);

}  // namespace fpk::edit
