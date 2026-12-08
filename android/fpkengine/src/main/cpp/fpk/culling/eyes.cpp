#include "eyes.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace fpk::cull {

namespace {

double clip01(double value) { return std::max(0.0, std::min(1.0, value)); }

double percentile8(const cv::Mat &src, double pct) {
    std::vector<uint8_t> values;
    values.reserve(static_cast<size_t>(src.total()));
    for (int y = 0; y < src.rows; ++y) {
        const uint8_t *row = src.ptr<uint8_t>(y);
        values.insert(values.end(), row, row + src.cols);
    }
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const double pos = (pct / 100.0) * static_cast<double>(values.size() - 1);
    const size_t i = static_cast<size_t>(pos);
    const size_t j = std::min(i + 1, values.size() - 1);
    const double fraction = pos - static_cast<double>(i);
    return static_cast<double>(values[i]) * (1.0 - fraction) + static_cast<double>(values[j]) * fraction;
}

cv::Mat cropRgb(const cv::Mat &rgb, double cx, double cy, double halfW, double halfH) {
    const int x1 = std::max(0, static_cast<int>(cx - halfW));
    const int y1 = std::max(0, static_cast<int>(cy - halfH));
    const int x2 = std::min(rgb.cols, static_cast<int>(cx + halfW));
    const int y2 = std::min(rgb.rows, static_cast<int>(cy + halfH));
    if (x2 - x1 < 6 || y2 - y1 < 5) return {};
    return rgb(cv::Rect(x1, y1, x2 - x1, y2 - y1)).clone();
}

double faceYaw(const std::vector<cv::Point2d> &kps) {
    if (kps.size() < 3) return 0.0;
    const double eyeDist = cv::norm(kps[1] - kps[0]);
    if (eyeDist < 1e-6) return 0.0;
    const double eyeCx = (kps[0].x + kps[1].x) * 0.5;
    return std::abs(kps[2].x - eyeCx) / eyeDist;
}

std::optional<double> irisColumn(const cv::Mat &gray) {
    const int h = gray.rows;
    const int w = gray.cols;
    const int x1 = static_cast<int>(w * 0.08);
    const int x2 = static_cast<int>(w * 0.92);
    const int y1 = static_cast<int>(h * 0.34);
    const int y2 = static_cast<int>(h * 0.74);
    if (x2 - x1 < 6 || y2 - y1 < 6) return std::nullopt;
    cv::Mat band;
    cv::GaussianBlur(gray(cv::Rect(x1, y1, x2 - x1, y2 - y1)), band, cv::Size(3, 3), 0);
    cv::Mat dark;
    cv::compare(band, cv::Scalar(percentile8(band, 38)), dark, cv::CMP_LE);
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(dark, labels, stats, centroids, 8, CV_32S);
    double bestScore = -1.0;
    double bestCx = 0.0;
    const double areaCap = static_cast<double>(band.rows * band.cols);
    for (int index = 1; index < count; ++index) {
        const int bw = stats.at<int>(index, cv::CC_STAT_WIDTH);
        const int bh = stats.at<int>(index, cv::CC_STAT_HEIGHT);
        const int area = stats.at<int>(index, cv::CC_STAT_AREA);
        if (bw > 0.62 * band.cols || bh < 0.22 * band.rows) continue;
        if (area < 0.035 * areaCap || area > 0.55 * areaCap) continue;
        const double cy = centroids.at<double>(index, 1) / static_cast<double>(band.rows);
        if (cy < 0.15 || cy > 0.90) continue;
        const double score = static_cast<double>(area) * (1.0 - std::abs(cy - 0.50));
        const double cx = centroids.at<double>(index, 0) / std::max(1.0, static_cast<double>(band.cols - 1));
        if (score > bestScore) {
            bestScore = score;
            bestCx = cx;
        }
    }
    if (bestScore < 0.0 || bestCx < 0.22 || bestCx > 0.78) return std::nullopt;
    return bestCx;
}

double regionMean(const cv::Mat &mask, int x1, int y1, int x2, int y2) {
    if (x2 <= x1 || y2 <= y1) return 0.0;
    return cv::mean(mask(cv::Rect(x1, y1, x2 - x1, y2 - y1)))[0] / 255.0;
}

bool scleraPresent(const cv::Mat &hsv) {
    const int h = hsv.rows;
    const int w = hsv.cols;
    if (h < 4 || w < 3) return false;
    std::vector<cv::Mat> channels;
    cv::split(hsv, channels);
    const cv::Mat &saturation = channels[1];
    const cv::Mat &value = channels[2];
    const int y1 = static_cast<int>(h * 0.28);
    const int y2 = std::max(y1 + 1, static_cast<int>(h * 0.78));
    const int third = std::max(1, w / 3);
    cv::Mat white = (value > 145) & (saturation < 70);
    const double left = regionMean(white, 0, y1, third, y2);
    const double right = regionMean(white, (2 * w) / 3, y1, w, y2);
    if (left > 0.08 || right > 0.08) return true;
    cv::Mat warm = (value > 122) & (saturation < 105);
    const double warmLeft = regionMean(warm, 0, y1, third, y2);
    const double warmRight = regionMean(warm, (2 * w) / 3, y1, w, y2);
    const double center = regionMean(warm, third, y1, (2 * w) / 3, y2);
    if (std::max(warmLeft, warmRight) <= 0.145) return false;
    if (center >= std::max(warmLeft, warmRight) - 0.05 || center > 0.65) return false;
    if (warmLeft > 0.12 && warmRight > 0.12 && center > 0.12 && std::abs(warmLeft - warmRight) < 0.15) return false;
    return true;
}

std::pair<double, double> apertureOf(const cv::Mat &gray, bool sclera) {
    const int h = gray.rows;
    const int w = gray.cols;
    const int x1 = static_cast<int>(w * 0.10);
    const int x2 = static_cast<int>(w * 0.90);
    const int y1 = static_cast<int>(h * 0.12);
    const int y2 = static_cast<int>(h * 0.88);
    if (x2 <= x1 || y2 - y1 < 8) return {0.45, 0.35};
    cv::Mat mid;
    cv::GaussianBlur(gray(cv::Rect(x1, y1, x2 - x1, y2 - y1)), mid, cv::Size(5, 5), 0);
    cv::Mat gy, gx;
    cv::Sobel(mid, gy, CV_32F, 0, 1, 3);
    cv::Sobel(mid, gx, CV_32F, 1, 0, 3);
    std::vector<double> rowEdge(static_cast<size_t>(mid.rows), 0.0);
    for (int y = 0; y < mid.rows; ++y) {
        const float *row = gy.ptr<float>(y);
        double sum = 0.0;
        for (int x = 0; x < mid.cols; ++x) sum += std::abs(row[x]);
        rowEdge[static_cast<size_t>(y)] = sum / static_cast<double>(mid.cols);
    }
    const int split = std::max(3, mid.rows / 2);
    const int upper = static_cast<int>(std::max_element(rowEdge.begin(), rowEdge.begin() + split) - rowEdge.begin());
    const int lower = split + static_cast<int>(std::max_element(rowEdge.begin() + split, rowEdge.end()) - (rowEdge.begin() + split));
    const int gap = std::max(0, lower - upper);
    const double lid = clip01(static_cast<double>(gap) / (0.42 * mid.rows));

    const int bx1 = mid.cols / 4;
    const int bx2 = (3 * mid.cols) / 4;
    cv::Mat band = mid(cv::Rect(bx1, 0, std::max(1, bx2 - bx1), mid.rows));
    cv::Mat dark;
    cv::compare(band, cv::Scalar(percentile8(band, 28)), dark, cv::CMP_LE);
    std::vector<int> spans;
    for (int x = 0; x < dark.cols; ++x) {
        int top = -1;
        int bottom = -1;
        for (int y = 0; y < dark.rows; ++y) {
            if (dark.at<uint8_t>(y, x)) {
                if (top < 0) top = y;
                bottom = y;
            }
        }
        if (top >= 0 && bottom > top) spans.push_back(bottom - top + 1);
    }
    double thick = 0.35;
    if (!spans.empty()) {
        std::sort(spans.begin(), spans.end());
        const double median = spans[spans.size() / 2];
        thick = clip01((median / band.rows) / 0.48);
    }
    const cv::Mat absGy = cv::abs(gy);
    const cv::Mat absGx = cv::abs(gx);
    const double horiz = cv::mean(absGy)[0];
    const double vert = cv::mean(absGx)[0] + 1e-6;
    const bool slit = horiz > vert * 1.7 && lid < 0.40;
    double value = 0.62 * lid + 0.38 * thick;
    if (!sclera && (slit || (thick < 0.22 && lid < 0.40))) value = std::min(value, 0.22);
    return {clip01(value), thick};
}

bool irisRound(const cv::Mat &gray) {
    cv::Mat blur, inv;
    cv::GaussianBlur(gray, blur, cv::Size(5, 5), 0);
    cv::threshold(blur, inv, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);
    cv::morphologyEx(inv, inv, cv::MORPH_OPEN, cv::Mat::ones(3, 3, CV_8U));
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(inv, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    const double areaImg = static_cast<double>(gray.rows * gray.cols);
    for (const auto &contour : contours) {
        const double area = cv::contourArea(contour);
        if (area < 0.04 * areaImg || area > 0.42 * areaImg) continue;
        const double peri = cv::arcLength(contour, true);
        if (peri < 1e-3) continue;
        const double circular = 4.0 * 3.141592653589793 * area / (peri * peri);
        const cv::Rect box = cv::boundingRect(contour);
        if (box.width < 1) continue;
        if (circular >= 0.62 && (static_cast<double>(box.height) / box.width) >= 0.55) return true;
    }
    return false;
}

struct OneEye {
    bool hasScore = false;
    double score = 0.0;
    double aperture = 0.0;
    bool hasAperture = false;
    bool iris = false;
    std::optional<double> irisX;
};

OneEye oneEye(const cv::Mat &rgb, double cx, double cy, double eyeDist) {
    OneEye empty;
    const double halfW = std::max(8.0, eyeDist * 0.40);
    const double halfH = std::max(7.0, eyeDist * 0.34);
    cv::Mat patch = cropRgb(rgb, cx, cy, halfW, halfH);
    if (patch.empty()) return empty;
    const int longest = std::max(patch.rows, patch.cols);
    if (longest < 64) {
        const double scale = 64.0 / static_cast<double>(longest);
        cv::resize(patch, patch, cv::Size(std::max(8, static_cast<int>(patch.cols * scale)), std::max(8, static_cast<int>(patch.rows * scale))),
                   0, 0, cv::INTER_CUBIC);
    }
    cv::Mat gray, hsv;
    cv::cvtColor(patch, gray, cv::COLOR_RGB2GRAY);
    cv::cvtColor(patch, hsv, cv::COLOR_RGB2HSV);
    const bool iris = irisRound(gray);
    const bool sclera = scleraPresent(hsv);
    const auto gap = apertureOf(gray, sclera);
    const double aperture = gap.first;
    const double thick = gap.second;
    const bool hasEye = iris || sclera;
    const bool lashOnly = thick < 0.30 && !iris;
    OneEye out;
    out.aperture = aperture;
    out.hasAperture = true;
    out.iris = iris;
    out.irisX = irisColumn(gray);
    if (lashOnly && !sclera) out.score = 0.12 + 0.50 * thick;
    else if (aperture < HALF_LID && !sclera) out.score = 0.15 + 0.45 * aperture;
    else if (!hasEye) return out;
    else if (iris && sclera && aperture >= OPEN_ABS) out.score = 0.55 + 0.40 * aperture;
    else if (sclera && !lashOnly) out.score = 0.58 + 0.36 * std::max(aperture, 0.40);
    else if (iris && aperture >= 0.50) out.score = 0.42 + 0.45 * aperture;
    else out.score = 0.28 + 0.50 * aperture;
    out.hasScore = true;
    out.score = clip01(out.score);
    return out;
}

std::optional<double> irisGaze(const OneEye &left, const OneEye &right, const std::vector<cv::Point2d> &kps) {
    struct Side {
        char which;
        double x;
    };
    std::vector<Side> measured;
    if (left.irisX) measured.push_back({'L', *left.irisX});
    if (right.irisX) measured.push_back({'R', *right.irisX});
    if (measured.empty()) return std::nullopt;
    double yaw = 0.0;
    if (kps.size() >= 3) {
        const double span = cv::norm(kps[1] - kps[0]);
        if (span > 1e-6) yaw = (kps[2].x - (kps[0].x + kps[1].x) * 0.5) / span;
    }
    if (std::abs(yaw) >= 0.16) {
        const char near = yaw > 0 ? 'L' : 'R';
        double nearX = measured[0].x;
        for (const Side &side : measured) {
            if (side.which == near) nearX = side.x;
        }
        const double towardNose = yaw > 0 ? (nearX - 0.50) : (0.50 - nearX);
        if (towardNose >= 0.12) return clip01(0.74 + 0.26 * std::min(1.0, towardNose / 0.30));
        return clip01(0.35 - towardNose);
    }
    std::vector<double> offsets;
    std::vector<double> signedShift;
    for (const Side &side : measured) {
        offsets.push_back(std::abs(side.x - 0.50));
        signedShift.push_back(side.x - 0.50);
    }
    if (offsets.size() == 1 && offsets[0] < 0.28) return std::nullopt;
    double worst = 0.0;
    if (offsets.size() == 2 && (signedShift[0] * signedShift[1] <= 0 || std::min(offsets[0], offsets[1]) < 0.08)) {
        worst = std::min(offsets[0], offsets[1]);
    } else {
        worst = *std::max_element(offsets.begin(), offsets.end());
        if (offsets.size() == 2 && signedShift[0] * signedShift[1] > 0 && worst >= 0.16) worst *= 1.15;
    }
    if (worst < 0.12) return clip01(0.78 + (0.12 - worst) * 1.5);
    return clip01(1.0 - worst / 0.20);
}

}  // namespace

double steadyOpen(double score) {
    if (score >= CLEAR_OPEN) return 1.0;
    return score;
}

EyeScore measureEyes(const cv::Mat &rgb, const std::vector<cv::Point2d> &kps, double faceW, double faceH) {
    EyeScore fallback;
    if (rgb.empty() || kps.size() < 2) return fallback;
    const double eyeDist = cv::norm(kps[1] - kps[0]);
    const double mean = cv::mean(rgb)[0];
    if (eyeDist < 10 || std::min(faceW, faceH) < 48 || mean < 30.0) {
        fallback.eyesOpen = 0.62;
        fallback.uncertain = true;
        return fallback;
    }
    const OneEye left = oneEye(rgb, kps[0].x, kps[0].y, eyeDist);
    const OneEye right = oneEye(rgb, kps[1].x, kps[1].y, eyeDist);
    const bool turned = faceYaw(kps) >= 0.16;
    std::vector<double> scores;
    if (left.hasScore) scores.push_back(left.score);
    if (right.hasScore) scores.push_back(right.score);
    if (scores.empty()) {
        double pitch = 0.40;
        if (kps.size() >= 3) pitch = (kps[2].y - (kps[0].y + kps[1].y) * 0.5) / std::max(eyeDist, 1e-6);
        const bool lookingDown = std::abs(pitch - 0.40) > 0.22;
        EyeScore hidden;
        if (turned || lookingDown || eyeDist < 14 || std::min(faceW, faceH) < 56) {
            hidden.eyesOpen = 0.62;
            hidden.gaze = 0.62;
            hidden.hasGaze = true;
            hidden.uncertain = true;
            return hidden;
        }
        hidden.eyesOpen = 0.15;
        hidden.closed = true;
        return hidden;
    }
    double score = scores[0];
    if (scores.size() == 2) {
        const double low = std::min(scores[0], scores[1]);
        const double high = std::max(scores[0], scores[1]);
        if (turned || (low <= 0.26 && high >= 0.58)) score = 0.72 * high + 0.28 * low;
        else score = 0.70 * low + 0.30 * ((scores[0] + scores[1]) * 0.5);
    }
    EyeScore out;
    out.eyesOpen = clip01(score);
    if (const auto gaze = irisGaze(left, right, kps)) {
        out.gaze = *gaze;
        out.hasGaze = true;
    }
    out.closed = out.eyesOpen < BLINK_ABS;
    return out;
}

}  // namespace fpk::cull
