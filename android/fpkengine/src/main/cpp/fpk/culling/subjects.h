// cullGrade/culling/faces_center.py: faces measured for culling, and the photo's people reading.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "insight.h"
#include "lids.h"

namespace fpk::cull {

struct Face {
    double cx = 0, cy = 0, nx1 = 0, ny1 = 0, nx2 = 0, ny2 = 0;
    std::vector<cv::Point2f> kpsN;  // five points over (w, h), float32
    double area = 0, minDim = 0;
    std::vector<float> embedding;   // 512, empty when ArcFace failed
    double eyesOpen = 0;
    bool eyeClosed = false, glasses = false, eyeUncertain = false, eyesExcused = false;
    EyeSignals eyeSignals;
    std::optional<double> lidOpen, pitch, mouthOpen;
    double looking = 0, yaw = 0;
    bool profile = false;
    double mouthClosed = 0, sharpRaw = 0, sharp = 0, eyeBandMean = 0, colorSat = 0;
    // Set by analyze_subjects for the faces it keeps.
    double weight = 0, subjectness = 0;
    bool clipped = false;
};

struct Subjects {
    int faceCount = 0;
    int primaryFaceCount = 0;
    double eyesOpenWeighted = 0.7, lookingStraight = 0.7, mouthClosed = 0.7;
    std::optional<double> smileScore;
    double subjectSharp = 0.7;
    std::optional<double> subjectSharpRaw;
    double groupEyesOpenRate = 1.0;
    int closedPrimaryCount = 0;
    double colorRich = 0;
    double eyeBandMean = 0.0;
    int mainIndex = -1;                 // index into faces, -1 when none
    std::vector<int> standing;          // indexes into faces
    std::vector<std::string> flags;
    std::vector<Face> faces;            // the sized faces, in subjectness order
    std::vector<Face> markFaces;        // every album face, for the loupe marks
    bool hasMarkFaces = false;
    double composeScore = 0.55;
};

constexpr int DETECT_EDGE = 2048;

double unitSharp(double value);

// analyze_subjects(rgb, source_path, detect_image): rgb is the cull thumb; detect the larger
// picture faces are read on (the album image), or empty to build it from the file.
Subjects analyzeSubjects(const cv::Mat &rgb, const std::string &sourcePath, const cv::Mat &detect,
                         const faces::FaceModels &models);

// checks.red_eye_score
double redEyeScore(const cv::Mat &rgb, double cx, double cy, int radius);

}  // namespace fpk::cull
