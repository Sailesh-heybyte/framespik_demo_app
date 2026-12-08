// cullGrade/culling/eyes.py — eyelid aperture, iris and sclera.
// The phone build has no Haar cascade files, so _haar_open stays false, which is
// what the desktop does when the cascade file is missing.
#pragma once

#include <opencv2/core.hpp>

#include <vector>

namespace fpk::cull {

constexpr double BLINK_ABS = 0.28;
constexpr double OPEN_ABS = 0.48;
constexpr double HALF_LID = 0.36;
constexpr double CLEAR_OPEN = 0.84;

struct EyeScore {
    double eyesOpen = 0.7;
    double gaze = 0.5;
    bool hasGaze = false;
    bool closed = false;
    bool uncertain = false;
};

double steadyOpen(double score);

// `kps` are pixel coordinates: left eye, right eye, nose, left mouth, right mouth.
EyeScore measureEyes(const cv::Mat &rgb, const std::vector<cv::Point2d> &kps, double faceW, double faceH);

}  // namespace fpk::cull
