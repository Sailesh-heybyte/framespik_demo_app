// cullGrade/culling/analyze.py _analyze_one, with checks.py, layers.py, vision_match.py,
// moments.mark_kiss and identity.identity_vector: one photo read for culling.
#pragma once

#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "frame_record.h"
#include "insight.h"
#include "subjects.h"

namespace fpk::cull {

struct TechFlags {
    std::vector<std::string> flags;
    double highlightFrac = 0, shadowFrac = 0, noise = 0, yellowRitual = 0;
};

TechFlags technicalFlags(const cv::Mat &rgb, double lumaMean, double lumaStd, double laplacian,
                         std::optional<double> iso, std::optional<double> subjectSharp);
uint64_t phash64(const cv::Mat &gray);
bool markKiss(const std::vector<Face> &faces);

// _analyze_one(path): the FrameRecord the desktop builds for this photo.
FrameRecord analyzeOne(const std::string &path, const faces::FaceModels &models);

}  // namespace fpk::cull
