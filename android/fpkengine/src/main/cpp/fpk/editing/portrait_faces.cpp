#include "portrait_faces.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>

#include "insight.h"
#include "pending/pyjson_api.h"

namespace fpk::edit {

namespace {

struct State {
    std::mutex mu;
    std::string detectPath;
    std::unique_ptr<fpk::faces::FaceModels> models;
    std::string haarPath;
    cv::CascadeClassifier cascade;
    bool cascadeReady = false;
};

State &state() {
    static State stored;
    return stored;
}

// Python int(value) for a finite value that fits in int: truncate toward zero.
int truncToInt(double value) { return static_cast<int>(value); }

bool loadCascade(State &stored) {
    if (stored.haarPath.empty()) return false;
    if (stored.cascadeReady) return true;
    try {
        stored.cascadeReady = stored.cascade.load(stored.haarPath) && !stored.cascade.empty();
    } catch (...) {
        stored.cascadeReady = false;
    }
    return stored.cascadeReady;
}

}  // namespace

void setFaceDetectPath(const std::string &path) {
    State &stored = state();
    std::lock_guard<std::mutex> lock(stored.mu);
    if (path == stored.detectPath) return;
    stored.detectPath = path;
    stored.models.reset();
}

void setHaarCascadePath(const std::string &path) {
    State &stored = state();
    std::lock_guard<std::mutex> lock(stored.mu);
    if (path == stored.haarPath) return;
    stored.haarPath = path;
    stored.cascade = cv::CascadeClassifier();
    stored.cascadeReady = false;
}

std::optional<std::array<int, 4>> clipBox(double x, double y, double w, double h, int height, int width) {
    // int(max(0, round(x))) and int(min(width, round(x + w))). round is Python's.
    const std::int64_t left = std::max(std::int64_t{0}, pyRound(x));
    const std::int64_t top = std::max(std::int64_t{0}, pyRound(y));
    const std::int64_t right = std::min(static_cast<std::int64_t>(width), pyRound(x + w));
    const std::int64_t bottom = std::min(static_cast<std::int64_t>(height), pyRound(y + h));
    if (right - left < minFace || bottom - top < minFace) return std::nullopt;
    return std::array<int, 4>{static_cast<int>(left), static_cast<int>(top), static_cast<int>(right - left),
                              static_cast<int>(bottom - top)};
}

Face faceFromBox(const std::array<int, 4> &box) {
    const double x = static_cast<double>(box[0]);
    const double y = static_cast<double>(box[1]);
    const double w = static_cast<double>(box[2]);
    const double h = static_cast<double>(box[3]);
    Face face;
    face.box = box;
    const double eyeAx = w * 0.31;
    const double eyeBx = w * 0.69;
    const double noseX = w * 0.50;
    const double mouthAx = w * 0.36;
    const double mouthBx = w * 0.64;
    const double eyeY = h * 0.40;
    const double noseY = h * 0.56;
    const double mouthY = h * 0.75;
    face.eyeA = {x + eyeAx, y + eyeY};
    face.eyeB = {x + eyeBx, y + eyeY};
    face.nose = {x + noseX, y + noseY};
    face.mouthA = {x + mouthAx, y + mouthY};
    face.mouthB = {x + mouthBx, y + mouthY};
    return face;
}

std::vector<Face> haarFaces(const cv::Mat &rgb, double back, std::pair<int, int> shape) {
    // The try in portrait.py wraps only CascadeClassifier(...). detectMultiScale is outside it.
    State &stored = state();
    std::lock_guard<std::mutex> lock(stored.mu);
    if (!loadCascade(stored)) return {};
    cv::Mat gray;
    cv::cvtColor(rgb, gray, cv::COLOR_RGB2GRAY);
    std::vector<cv::Rect> found;
    stored.cascade.detectMultiScale(gray, found, 1.15, 5, 0, cv::Size(40, 40));
    std::vector<Face> faces;
    for (const cv::Rect &rect : found) {
        const std::optional<std::array<int, 4>> box =
            clipBox(static_cast<double>(rect.x) * back, static_cast<double>(rect.y) * back,
                    static_cast<double>(rect.width) * back, static_cast<double>(rect.height) * back, shape.first,
                    shape.second);
        if (!box) continue;
        faces.push_back(faceFromBox(*box));
    }
    return faces;
}

std::vector<Face> detectFaces(const cv::Mat &rgb) {
    const int height = rgb.rows;
    const int width = rgb.cols;
    if (height == 0 || width == 0) return {};
    if (rgb.type() != CV_8UC3)
        throw std::runtime_error("NOT-PORTED: detect_faces expects a uint8 RGB array (CV_8UC3); the SCRFD port reads uint8");

    // DETECT_EDGE / float(max(height, width)), then min with 1.0. Python float is double.
    const double ratio =
        std::min(1.0, static_cast<double>(detectEdge) / static_cast<double>(std::max(height, width)));
    cv::Mat small;
    if (ratio < 1.0) {
        const int newW = truncToInt(static_cast<double>(width) * ratio);
        const int newH = truncToInt(static_cast<double>(height) * ratio);
        cv::resize(rgb, small, cv::Size(newW, newH), 0.0, 0.0, cv::INTER_AREA);
    } else {
        small = rgb;
    }

    cv::Mat bgr;
    cv::cvtColor(small, bgr, cv::COLOR_RGB2BGR);
    const double back = 1.0 / std::max(ratio, 1e-6);

    // detect_faces_scrfd(bgr): min_conf=0.50, keep_profile=False. None, or an empty
    // result from _detect_faces_scrfd_raw, falls through to Haar. A non-empty box
    // list does not, even if every box then fails the score or clip check.
    bool scrfdRan = false;
    std::vector<fpk::faces::Detection> found;
    try {
        State &stored = state();
        std::lock_guard<std::mutex> lock(stored.mu);
        if (!stored.detectPath.empty()) {
            if (!stored.models)
                stored.models = std::make_unique<fpk::faces::FaceModels>(stored.detectPath, "", "");
            found = stored.models->detect(bgr, 0.50, false);
            scrfdRan = true;
        }
    } catch (...) {
        scrfdRan = false;
        found.clear();
    }
    if (!scrfdRan || found.empty()) return haarFaces(small, back, std::pair<int, int>{height, width});

    std::vector<Face> faces;
    for (const fpk::faces::Detection &det : found) {
        const double score = static_cast<double>(det.score);
        if (score < scoreKeep) continue;
        const double x1 = static_cast<double>(det.x1);
        const double y1 = static_cast<double>(det.y1);
        const double x2 = static_cast<double>(det.x2);
        const double y2 = static_cast<double>(det.y2);
        const double boxW = (x2 - x1) * back;
        const double boxH = (y2 - y1) * back;
        const std::optional<std::array<int, 4>> box = clipBox(x1 * back, y1 * back, boxW, boxH, height, width);
        if (!box) continue;
        // Face(box, scaled keypoints). These are the detector points, not _face_from_box.
        Face face;
        face.box = *box;
        face.eyeA = {static_cast<double>(det.kps[0].x) * back, static_cast<double>(det.kps[0].y) * back};
        face.eyeB = {static_cast<double>(det.kps[1].x) * back, static_cast<double>(det.kps[1].y) * back};
        face.nose = {static_cast<double>(det.kps[2].x) * back, static_cast<double>(det.kps[2].y) * back};
        face.mouthA = {static_cast<double>(det.kps[3].x) * back, static_cast<double>(det.kps[3].y) * back};
        face.mouthB = {static_cast<double>(det.kps[4].x) * back, static_cast<double>(det.kps[4].y) * back};
        faces.push_back(face);
    }
    return faces;
}

}  // namespace fpk::edit
