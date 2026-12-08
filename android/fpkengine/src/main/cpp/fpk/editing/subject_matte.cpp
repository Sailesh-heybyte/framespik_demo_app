#include "subject_matte.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

#include "scene_map.h"

namespace fpk::edit {

namespace {

std::string gPeoplePath;

cv::Mat grabCutPeople(const cv::Mat &rgb8, const std::vector<cv::Rect2d> &boxes) {
    const int height = rgb8.rows;
    const int width = rgb8.cols;
    if (boxes.empty()) return cv::Mat::zeros(height, width, CV_32F);
    const double scale = std::min(1.0, 480.0 / static_cast<double>(std::max(height, width)));
    cv::Mat small;
    cv::resize(rgb8, small, cv::Size(std::max(8, static_cast<int>(width * scale)), std::max(8, static_cast<int>(height * scale))), 0, 0,
               cv::INTER_AREA);
    const int sh = small.rows;
    const int sw = small.cols;
    cv::Mat mask(sh, sw, CV_8U, cv::Scalar(cv::GC_BGD));
    double largest = 0;
    for (const auto &box : boxes) largest = std::max(largest, box.width * box.height);
    std::vector<cv::Rect2d> main;
    for (const auto &box : boxes)
        if (box.width * box.height >= largest * 0.2) main.push_back(box);
    auto fill = [&](double x0, double y0, double x1, double y1, uint8_t value) {
        const int left = std::max(0, static_cast<int>(x0 * sw));
        const int top = std::max(0, static_cast<int>(y0 * sh));
        const int right = std::min(sw, static_cast<int>(x1 * sw));
        const int bottom = std::min(sh, static_cast<int>(y1 * sh));
        if (right > left && bottom > top) mask(cv::Rect(left, top, right - left, bottom - top)).setTo(value);
    };
    for (const auto &box : main) fill(box.x - 1.4 * box.width, box.y - 0.5 * box.height, box.x + 2.4 * box.width, box.y + 8.0 * box.height, cv::GC_PR_FGD);
    for (const auto &box : main) {
        fill(box.x + 0.15 * box.width, box.y + 0.1 * box.height, box.x + 0.85 * box.width, box.y + 0.9 * box.height, cv::GC_FGD);
        fill(box.x - 0.1 * box.width, box.y + 1.3 * box.height, box.x + 1.1 * box.width, box.y + 3.2 * box.height, cv::GC_FGD);
    }
    if (cv::countNonZero(mask == cv::GC_BGD) == 0) {
        const int border = std::max(2, static_cast<int>(std::min(sh, sw) * 0.02));
        mask.rowRange(0, border).setTo(cv::GC_BGD);
        mask.rowRange(sh - border, sh).setTo(cv::GC_BGD);
        mask.colRange(0, border).setTo(cv::GC_BGD);
        mask.colRange(sw - border, sw).setTo(cv::GC_BGD);
    }
    cv::Mat bgr, background(1, 65, CV_64F, cv::Scalar(0)), foreground(1, 65, CV_64F, cv::Scalar(0));
    cv::cvtColor(small, bgr, cv::COLOR_RGB2BGR);
    cv::grabCut(bgr, mask, cv::Rect(), background, foreground, 4, cv::GC_INIT_WITH_MASK);
    cv::Mat person = (mask == cv::GC_FGD) | (mask == cv::GC_PR_FGD);
    person.convertTo(person, CV_8U, 1.0 / 255.0);
    cv::Mat labels;
    const int count = cv::connectedComponents(person, labels, 8, CV_32S);
    cv::Mat keep = cv::Mat::zeros(person.size(), CV_8U);
    for (const auto &box : main) {
        const int cx = std::min(sw - 1, static_cast<int>((box.x + box.width / 2) * sw));
        const int cy = std::min(sh - 1, static_cast<int>((box.y + box.height / 2) * sh));
        const int id = labels.at<int>(cy, cx);
        if (id) keep.setTo(1, labels == id);
    }
    cv::morphologyEx(keep, keep, cv::MORPH_CLOSE, cv::Mat::ones(5, 5, CV_8U));
    cv::Mat matte;
    keep.convertTo(matte, CV_32F);
    cv::resize(matte, matte, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
    const double soft = std::max(1.0, std::max(height, width) * 0.006);
    cv::GaussianBlur(matte, matte, cv::Size(0, 0), soft);
    cv::min(matte, 1.0, matte);
    cv::max(matte, 0.0, matte);
    (void)count;
    return matte;
}

}  // namespace

void setPeopleModelPath(const std::string &path) { gPeoplePath = path; }

const std::string &peopleModelPath() { return gPeoplePath; }

cv::Mat subjectCut(const cv::Mat &rgb) {
    std::ifstream model(gPeoplePath, std::ios::binary);
    if (gPeoplePath.empty() || !model) throw std::runtime_error("subject_matte::cut");
    cv::Mat rgb8;
    if (rgb.type() == CV_8UC3) rgb8 = rgb;
    else if (rgb.type() == CV_32FC3) {
        cv::Mat clipped;
        cv::min(rgb, 1.0, clipped);
        cv::max(clipped, 0.0, clipped);
        clipped.convertTo(rgb8, CV_8UC3, 255.0);
    } else throw std::runtime_error("subject_matte::cut");
    // portrait::detect_faces is not ported, so the face list is empty. GrabCut runs only when a
    // face was seen and the model accepted nobody; an empty list leaves the model mask.
    std::vector<cv::Rect2d> boxes;
    cv::Mat matte = personMatte(rgb8, boxes.empty() ? nullptr : &boxes);
    double peak = 0;
    cv::minMaxLoc(matte, nullptr, &peak);
    if (peak < 0.05 && !boxes.empty()) return grabCutPeople(rgb8, boxes);
    if (matte.size() != rgb8.size()) cv::resize(matte, matte, rgb8.size(), 0, 0, cv::INTER_LINEAR);
    return matte;
}

}  // namespace fpk::edit
