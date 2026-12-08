// cullGrade/culling/lids.py and the parts of eyes.py it uses: eye state from the
// 106-point eyelid outline.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "insight.h"

namespace fpk::cull {

constexpr double BLINK_ABS = 0.28;
constexpr double OPEN_ABS = 0.48;
constexpr double HALF_LID = 0.36;
constexpr double CLEAR_OPEN = 0.84;
constexpr double HEAD_BOWED = 0.32;
constexpr double LAUGH_MOUTH_OPEN = 0.38;

struct EyeSignals {
    double left = 0, right = 0, leftAperture = 0, rightAperture = 0;
    bool irisLeft = false, irisRight = false;
    std::optional<double> leftIrisX, rightIrisX;
    double pitch = 0, mouthOpen = 0, mouthWide = 0;
    std::string state;
};

struct LidReading {
    double eyesOpen = 0;
    bool closed = false, uncertain = false, excused = false;
    std::string state;
    std::optional<double> gaze;
    double lidOpen = 0, pitch = 0, mouthOpen = 0;
    EyeSignals signals;
};

// measure_lids(rgb, points, kps, face_w, face_h, glasses, profile)
LidReading measureLids(const cv::Mat &rgb, const std::vector<cv::Point2f> &points, const faces::Kps &kps,
                       double faceW, double faceH, bool glasses, bool profile);

// eyes._face_yaw: 0 facing the lens, higher as the nose leaves the eye line.
double faceYaw(const faces::Kps &kps);

struct IrisReading {
    std::optional<double> irisX;
};
// eyes._iris_gaze: 1 = the visible eye is on the lens; nullopt when it cannot tell.
std::optional<double> irisGaze(const IrisReading &left, const IrisReading &right, const faces::Kps *kps);

double steadyOpen(double score);

}  // namespace fpk::cull
