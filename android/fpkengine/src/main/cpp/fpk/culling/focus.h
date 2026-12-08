// cullGrade/culling/subject.py: where the subject is and whether focus landed on it.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "subjects.h"

namespace fpk::cull {

struct FocusReport {
    bool subjectFound = false;
    std::optional<std::array<int, 4>> subjectBox;  // x, y, w, h
    double subjectSharpRaw = 0, subjectSharp = 0, backgroundSharp = 0;
    double focusRatio = 1.0, subjectCoverage = 0.0;
    bool missedSubjectFocus = false, wholeFrameSoft = false;
    std::string focusRegion;
    bool salientAgrees = false;
};

double rankSharp(double value);

// subject_box(gray): the salient subject, in pixels (spectral residual + detail + centre).
std::optional<std::array<int, 4>> subjectBox(const cv::Mat &gray);
// focus_report(gray, box, frame_laplacian)
FocusReport focusReport(const cv::Mat &gray, std::optional<std::array<int, 4>> box, std::optional<double> frameLaplacian);
// analyze_focus(gray, faces, focus_region, frame_laplacian). `faces` are the faces it may use.
FocusReport analyzeFocus(const cv::Mat &gray, const std::vector<const Face *> &faces, const std::string &focusRegion,
                         std::optional<double> frameLaplacian);
// partner_holds_focus(gray, partners, frame_laplacian)
bool partnerHoldsFocus(const cv::Mat &gray, const std::vector<const Face *> &partners, std::optional<double> frameLaplacian);

}  // namespace fpk::cull
