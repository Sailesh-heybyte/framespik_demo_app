#include "lids.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

#include <opencv2/imgproc.hpp>

#include "measure.h"
#include "npy.h"

namespace fpk::cull {

namespace {

struct EyeSpec {
    int cornerA;
    std::array<int, 3> upper;
    int cornerB;
    std::array<int, 3> lower;
};

const EyeSpec LEFT_EYE = {35, {41, 40, 42}, 39, {36, 33, 37}};
const EyeSpec RIGHT_EYE = {89, {95, 94, 96}, 93, {90, 87, 91}};
constexpr int CHIN = 0;
constexpr int NOSE_TIP = 86;
constexpr int MOUTH_A = 52, MOUTH_B = 61;
constexpr int LIPS_FROM = 52, LIPS_TO = 72;

constexpr double LID_POINTS[8] = {0.05, 0.10, 0.14, 0.16, 0.19, 0.24, 0.27, 0.32};
constexpr double OPEN_POINTS[8] = {0.05, 0.15, 0.28, 0.36, 0.50, 0.80, 0.88, 0.95};
constexpr double UNREADABLE_OPEN = 0.62;
constexpr double IRIS_SEEN_OPEN = 0.62;
constexpr double EXCUSED_OPEN = 0.50;


constexpr double LAUGH_MOUTH_WIDE = 0.92;
constexpr double MIN_FACE_PX = 48.0;
constexpr double MIN_EYE_PX = 9.0;
constexpr double SCLERA_MIN = 0.05;
constexpr double IRIS_CONTRAST_MIN = 0.20;
constexpr double GAZE_SCLERA_MIN = 0.08;
constexpr int VIEW_W = 64;
constexpr int VIEW_H = 40;

struct Eye {
    double width = 0, lid = 0;
    bool irisSeen = false;
    std::optional<double> irisX;
    double sclera = 0, contrast = 0;
};

float hypotF(cv::Point2f d) { return std::hypot(d.x, d.y); }

// np.mean of a list of float32 scalars: summed in float32, divided in float32.
float meanF32(const std::vector<float> &v) {
    float s = 0.0f;
    for (float x : v) s += x;
    return s / static_cast<float>(v.size());
}

// The iris evidence inside the levelled eye view.
void irisEvidence(const cv::Mat &view, const std::vector<std::vector<bool>> &mask, double leftX, double rightX, Eye &eye) {
    cv::Mat grayU8;
    cv::cvtColor(view, grayU8, cv::COLOR_RGB2GRAY);
    std::vector<int> counts(VIEW_W, 0);
    std::vector<float> sums(VIEW_W, 0.0f);
    for (int y = 0; y < VIEW_H; ++y) {
        for (int x = 0; x < VIEW_W; ++x) {
            // np.where(mask, gray, 0.0).sum(axis=0): float32, row after row.
            sums[x] += mask[y][x] ? static_cast<float>(grayU8.at<uint8_t>(y, x)) : 0.0f;
            counts[x] += mask[y][x] ? 1 : 0;
        }
    }
    std::vector<int> columns;
    std::vector<double> luma;
    for (int x = 0; x < VIEW_W; ++x) {
        if (counts[x] > 0) {
            columns.push_back(x);
            luma.push_back(static_cast<double>(sums[x]) / static_cast<double>(counts[x]));
        }
    }
    const double span = rightX - leftX;
    const int irisW = std::max(3, static_cast<int>(npy::pyRoundInt(0.38 * span)));
    if (static_cast<int>(luma.size()) <= irisW + 2) return;
    std::vector<double> window(luma.size() - irisW + 1);
    const double w = 1.0 / irisW;
    for (size_t i = 0; i < window.size(); ++i) {
        double s = 0.0;
        for (int k = 0; k < irisW; ++k) s += luma[i + k] * w;
        window[i] = s;
    }
    const size_t start = static_cast<size_t>(std::min_element(window.begin(), window.end()) - window.begin());
    std::vector<double> flank(luma.begin(), luma.begin() + static_cast<long>(start));
    flank.insert(flank.end(), luma.begin() + static_cast<long>(start) + irisW, luma.end());
    const double contrast = flank.empty() ? 0.0 : (npy::percentile(flank, 75) - window[start]) / 255.0;
    const double irisX = (static_cast<double>(columns[start]) + (irisW - 1) * 0.5 - leftX) / span;

    cv::Mat hsv;
    cv::cvtColor(view, hsv, cv::COLOR_RGB2HSV);
    std::vector<float> outside;
    int maskCount = 0;
    for (int y = 0; y < VIEW_H; ++y) {
        for (int x = 0; x < VIEW_W; ++x) {
            if (mask[y][x]) {
                ++maskCount;
            } else {
                outside.push_back(static_cast<float>(hsv.at<cv::Vec3b>(y, x)[2]));
            }
        }
    }
    const double skin = outside.empty() ? 128.0 : static_cast<double>(npy::medianF32(outside));
    const double limit = std::max(skin * 1.02, 100.0);
    int white = 0;
    for (int y = 0; y < VIEW_H; ++y) {
        for (int x = 0; x < VIEW_W; ++x) {
            const auto &px = hsv.at<cv::Vec3b>(y, x);
            if (mask[y][x] && static_cast<double>(px[2]) > limit && px[1] < 90) ++white;
        }
    }
    const double sclera = static_cast<double>(white) / static_cast<double>(maskCount);
    eye.irisSeen = sclera >= SCLERA_MIN && contrast >= IRIS_CONTRAST_MIN && 0.25 <= irisX && irisX <= 0.75;
    eye.irisX = irisX;
    eye.sclera = sclera;
    eye.contrast = contrast;
}

Eye eyeReading(const cv::Mat &rgb, const std::vector<cv::Point2f> &pts, const EyeSpec &spec) {
    Eye eye;
    const cv::Point2f a = pts[spec.cornerA], b = pts[spec.cornerB];
    const float widthF = hypotF(b - a);
    eye.width = widthF;
    std::vector<float> gaps;
    for (int i = 0; i < 3; ++i) gaps.push_back(hypotF(pts[spec.upper[i]] - pts[spec.lower[i]]));
    const double gap = meanF32(gaps);
    eye.lid = eye.width > 1e-6 ? gap / eye.width : 0.0;
    if (eye.width < MIN_EYE_PX) return eye;

    // _eye_view: the eye turned level, corners at 10% and 90% of a 64 x 40 view.
    const float wf = widthF;
    const cv::Point2f across((b.x - a.x) / wf, (b.y - a.y) / wf);
    const cv::Point2f down(-across.y, across.x);
    const double scale = (VIEW_W * 0.8) / eye.width;
    const float s1 = static_cast<float>(VIEW_W * 0.1 / scale);
    const float s2 = static_cast<float>(VIEW_H * 0.5 / scale);
    const cv::Point2f origin(a.x - across.x * s1 - down.x * s2, a.y - across.y * s1 - down.y * s2);
    const float sc = static_cast<float>(scale);
    float m[2][3] = {{across.x * sc, across.y * sc, 0.0f}, {down.x * sc, down.y * sc, 0.0f}};
    m[0][2] = -(m[0][0] * origin.x + m[0][1] * origin.y);
    m[1][2] = -(m[1][0] * origin.x + m[1][1] * origin.y);
    cv::Mat matrix = (cv::Mat_<float>(2, 3) << m[0][0], m[0][1], m[0][2], m[1][0], m[1][1], m[1][2]);
    cv::Mat view;
    cv::warpAffine(rgb, view, matrix, cv::Size(VIEW_W, VIEW_H), cv::INTER_CUBIC, cv::BORDER_REFLECT);
    auto place = [&](int index) {
        const cv::Point2f p = pts[index];
        return cv::Point2f(m[0][0] * p.x + m[0][1] * p.y + m[0][2], m[1][0] * p.x + m[1][1] * p.y + m[1][2]);
    };
    const double leftX = place(spec.cornerA).x;
    const double rightX = place(spec.cornerB).x;
    std::vector<cv::Point2f> top = {place(spec.cornerA)}, bottom = {place(spec.cornerA)};
    for (int i : spec.upper) top.push_back(place(i));
    for (int i : spec.lower) bottom.push_back(place(i));
    top.push_back(place(spec.cornerB));
    bottom.push_back(place(spec.cornerB));
    auto byX = [](std::vector<cv::Point2f> &v) {
        std::stable_sort(v.begin(), v.end(), [](const cv::Point2f &p, const cv::Point2f &q) { return p.x < q.x; });
    };
    byX(top);
    byX(bottom);
    std::vector<double> tx, ty, bx, by;
    for (const auto &p : top) {
        tx.push_back(p.x);
        ty.push_back(p.y);
    }
    for (const auto &p : bottom) {
        bx.push_back(p.x);
        by.push_back(p.y);
    }
    std::vector<std::vector<bool>> mask(VIEW_H, std::vector<bool>(VIEW_W, false));
    int maskSum = 0;
    for (int x = 0; x < VIEW_W; ++x) {
        const double topY = npy::interp(x, tx.data(), ty.data(), tx.size());
        const double bottomY = npy::interp(x, bx.data(), by.data(), bx.size());
        const bool inside = x >= leftX && x <= rightX;
        for (int y = 0; y < VIEW_H; ++y) {
            const bool hit = y >= std::min(topY, bottomY) - 0.5 && y <= std::max(topY, bottomY) + 0.5 && inside;
            mask[y][x] = hit;
            maskSum += hit;
        }
    }
    if (rightX - leftX < 8 || maskSum < 20) return eye;
    irisEvidence(view, mask, leftX, rightX, eye);
    return eye;
}

double combinedLid(const Eye &left, const Eye &right, double yaw) {
    if (yaw >= 0.16) {
        const Eye &nearEye = left.width >= right.width ? left : right;
        const Eye &farEye = left.width >= right.width ? right : left;
        return 0.75 * nearEye.lid + 0.25 * farEye.lid;
    }
    const double low = std::min(left.lid, right.lid);
    const double high = std::max(left.lid, right.lid);
    return 0.70 * low + 0.30 * (low + high) * 0.5;
}

// _eye_frame: middle of the eyes, the face's down direction, the eye span (float32).
void eyeFrame(const std::vector<cv::Point2f> &pts, cv::Point2f &middle, cv::Point2f &down, float &span) {
    static const int L[8] = {35, 39, 41, 40, 42, 36, 33, 37};
    static const int R[8] = {89, 93, 95, 94, 96, 90, 87, 91};
    cv::Point2f left(0, 0), right(0, 0);
    for (int i = 0; i < 8; ++i) {
        left.x += pts[L[i]].x;
        left.y += pts[L[i]].y;
        right.x += pts[R[i]].x;
        right.y += pts[R[i]].y;
    }
    left.x /= 8.0f;
    left.y /= 8.0f;
    right.x /= 8.0f;
    right.y /= 8.0f;
    const cv::Point2f across = right - left;
    span = hypotF(across);
    if (span < 1e-6f) {
        middle = cv::Point2f((left.x + right.x) * 0.5f, (left.y + right.y) * 0.5f);
        down = cv::Point2f(0.0f, 1.0f);
        span = 1.0f;
        return;
    }
    middle = cv::Point2f((left.x + right.x) * 0.5f, (left.y + right.y) * 0.5f);
    down = cv::Point2f(-across.y / span, across.x / span);
}

float dotF(cv::Point2f a, cv::Point2f b) { return a.x * b.x + a.y * b.y; }

double headPitch(const std::vector<cv::Point2f> &pts) {
    cv::Point2f middle, down;
    float span;
    eyeFrame(pts, middle, down, span);
    const double faceH = dotF(pts[CHIN] - middle, down);
    if (faceH < 1e-6) return 0.0;
    return static_cast<double>(dotF(pts[NOSE_TIP] - middle, down)) / faceH;
}

void mouthShape(const std::vector<cv::Point2f> &pts, double &open, double &wide) {
    cv::Point2f middle, down;
    float span;
    eyeFrame(pts, middle, down, span);
    float lo = dotF(pts[LIPS_FROM], down), hi = lo;
    for (int i = LIPS_FROM + 1; i < LIPS_TO; ++i) {
        const float v = dotF(pts[i], down);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    const double w = hypotF(pts[MOUTH_B] - pts[MOUTH_A]);
    open = static_cast<double>(hi - lo) / span;
    wide = w / span;
}

std::optional<double> gazeOf(const Eye &left, const Eye &right, const faces::Kps &kps, double yaw) {
    IrisReading readings[2];
    const Eye *eyes[2] = {&left, &right};
    for (int i = 0; i < 2; ++i) {
        if (eyes[i]->sclera >= GAZE_SCLERA_MIN && eyes[i]->contrast >= IRIS_CONTRAST_MIN) readings[i].irisX = eyes[i]->irisX;
    }
    if (yaw < 0.16 && (!readings[0].irisX || !readings[1].irisX)) return std::nullopt;
    if (!readings[0].irisX && !readings[1].irisX) return std::nullopt;
    return irisGaze(readings[0], readings[1], &kps);
}

}  // namespace

double steadyOpen(double score) { return score >= CLEAR_OPEN ? 1.0 : score; }

double faceYaw(const faces::Kps &kps) {
    const auto &le = kps[0], &re = kps[1], &nose = kps[2];
    const double eyeDist = std::hypot(re.x - le.x, re.y - le.y);
    if (eyeDist < 1e-6) return 0.0;
    const double eyeCx = (static_cast<double>(le.x) + static_cast<double>(re.x)) * 0.5;
    return std::fabs(static_cast<double>(nose.x) - eyeCx) / eyeDist;
}

std::optional<double> irisGaze(const IrisReading &left, const IrisReading &right, const faces::Kps *kps) {
    std::vector<std::pair<char, double>> measured;
    if (left.irisX) measured.emplace_back('L', *left.irisX);
    if (right.irisX) measured.emplace_back('R', *right.irisX);
    if (measured.empty()) return std::nullopt;
    double yaw = 0.0;
    if (kps) {
        const auto &le = (*kps)[0], &re = (*kps)[1], &nose = (*kps)[2];
        const double span = std::hypot(static_cast<double>(re.x) - le.x, static_cast<double>(re.y) - le.y);
        if (span > 1e-6) yaw = (static_cast<double>(nose.x) - (static_cast<double>(le.x) + re.x) * 0.5) / span;
    }
    if (std::fabs(yaw) >= 0.16) {
        const char nearSide = yaw > 0 ? 'L' : 'R';
        std::optional<double> nearX;
        for (const auto &[side, value] : measured)
            if (side == nearSide) {
                nearX = value;
                break;
            }
        if (!nearX) nearX = measured[0].second;
        const double towardNose = yaw > 0 ? (*nearX - 0.50) : (0.50 - *nearX);
        if (towardNose >= 0.12) return npy::clip(0.74 + 0.26 * std::min(1.0, towardNose / 0.30), 0.0, 1.0);
        return npy::clip(0.35 - towardNose, 0.08, 0.40);
    }
    std::vector<double> offsets, signedOff;
    for (const auto &m : measured) {
        offsets.push_back(std::fabs(m.second - 0.50));
        signedOff.push_back(m.second - 0.50);
    }
    if (measured.size() == 1 && offsets[0] < 0.28) return std::nullopt;
    double worst;
    if (measured.size() == 2 && (signedOff[0] * signedOff[1] <= 0 || std::min(offsets[0], offsets[1]) < 0.08)) {
        worst = std::min(offsets[0], offsets[1]);
    } else {
        worst = *std::max_element(offsets.begin(), offsets.end());
        if (measured.size() == 2 && signedOff[0] * signedOff[1] > 0 && worst >= 0.16) worst *= 1.15;
    }
    if (worst < 0.12) return npy::clip(0.78 + (0.12 - worst) * 1.5, 0.0, 1.0);
    return npy::clip(1.0 - worst / 0.20, 0.0, 1.0);
}

LidReading measureLids(const cv::Mat &rgb, const std::vector<cv::Point2f> &pts, const faces::Kps &kps, double faceW,
                       double faceH, bool glasses, bool profile) {
    const Eye left = eyeReading(rgb, pts, LEFT_EYE);
    const Eye right = eyeReading(rgb, pts, RIGHT_EYE);
    const double yaw = faceYaw(kps);
    const double lid = combinedLid(left, right, yaw);
    const double lidOpen = npy::interp(lid, LID_POINTS, OPEN_POINTS);
    const double pitch = headPitch(pts);
    double mouthOpen, mouthWide;
    mouthShape(pts, mouthOpen, mouthWide);
    const bool irisSeen = left.irisSeen || right.irisSeen;
    // float(np.mean(rgb)): uint8 mean, buffered like numpy.
    const cv::Mat flat = rgb.isContinuous() ? rgb : rgb.clone();
    double total = 0.0;
    {
        const size_t n = flat.total() * flat.channels();
        const uint8_t *data = flat.ptr<uint8_t>();
        total = img::numpyMeanU8(data, n);
    }
    const bool unreadable = glasses || profile || std::max(left.width, right.width) < MIN_EYE_PX ||
                            std::min(faceW, faceH) < MIN_FACE_PX || total < 30.0;
    std::string state;
    double value;
    if (unreadable) {
        state = "unknown";
        value = lidOpen >= OPEN_ABS ? lidOpen : UNREADABLE_OPEN;
    } else if (irisSeen && lidOpen < IRIS_SEEN_OPEN) {
        state = "open";
        value = IRIS_SEEN_OPEN;
    } else if (lidOpen >= OPEN_ABS) {
        state = "open";
        value = lidOpen;
    } else if (pitch >= HEAD_BOWED) {
        state = "down";
        value = EXCUSED_OPEN;
    } else if (mouthOpen >= LAUGH_MOUTH_OPEN || mouthWide >= LAUGH_MOUTH_WIDE) {
        state = "laugh";
        value = EXCUSED_OPEN;
    } else if (lidOpen < BLINK_ABS) {
        state = "blink";
        value = lidOpen;
    } else {
        state = "half";
        value = lidOpen;
    }
    LidReading out;
    out.eyesOpen = value;
    out.closed = state == "blink";
    out.uncertain = state == "unknown";
    out.excused = state == "down" || state == "laugh";
    out.state = state;
    out.gaze = gazeOf(left, right, kps, yaw);
    out.lidOpen = lidOpen;
    out.pitch = pitch;
    out.mouthOpen = mouthOpen;
    out.signals.left = npy::pyRound(npy::interp(left.lid, LID_POINTS, OPEN_POINTS), 3);
    out.signals.right = npy::pyRound(npy::interp(right.lid, LID_POINTS, OPEN_POINTS), 3);
    out.signals.leftAperture = npy::pyRound(left.lid, 3);
    out.signals.rightAperture = npy::pyRound(right.lid, 3);
    out.signals.irisLeft = left.irisSeen;
    out.signals.irisRight = right.irisSeen;
    out.signals.leftIrisX = left.irisX;
    out.signals.rightIrisX = right.irisX;
    out.signals.pitch = npy::pyRound(pitch, 3);
    out.signals.mouthOpen = npy::pyRound(mouthOpen, 3);
    out.signals.mouthWide = npy::pyRound(mouthWide, 3);
    out.signals.state = state;
    return out;
}

}  // namespace fpk::cull
