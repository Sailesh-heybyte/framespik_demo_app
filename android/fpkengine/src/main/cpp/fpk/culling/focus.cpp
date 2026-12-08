#include "focus.h"

#include <cmath>
#include <complex>

#include <opencv2/imgproc.hpp>

#define POCKETFFT_NO_MULTITHREADING
#include "pocketfft_hdronly.h"

#include "measure.h"
#include "npy.h"

namespace fpk::cull {

namespace {

constexpr int SALIENCY_EDGE = 64;
constexpr double SHARP_REFERENCE = 180.0;
constexpr double SHARP_RANK_TOP = 900.0;
constexpr double FLAT_STD = 6.0;
constexpr double MISS_RATIO = 1.8;
constexpr double SUBJECT_TOP_PERCENTILE = 92.0;
constexpr double MISS_SUBJECT_MAX = 0.42;
constexpr double FACE_BOX_PAD = 0.12;

double stdOfU8(const cv::Mat &gray) {
    const cv::Mat c = gray.isContinuous() ? gray : gray.clone();
    return img::numpyStdU8(c.ptr<uint8_t>(), c.total());
}

// numpy var of float64 values.
double varOf(const std::vector<double> &values) { return img::numpyVar(values.data(), values.size()); }

// _normalize: (value - min) / (max - min) in float32, zeros when flat.
cv::Mat normalize01(const cv::Mat &value) {
    double low, high;
    cv::minMaxLoc(value, &low, &high);
    cv::Mat out(value.size(), CV_32F);
    if (high - low < 1e-9) {
        out.setTo(0.0f);
        return out;
    }
    const float lo = static_cast<float>(low), span = static_cast<float>(high - low);
    for (int y = 0; y < value.rows; ++y) {
        const float *in = value.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < value.cols; ++x) o[x] = (in[x] - lo) / span;
    }
    return out;
}

// np.fft.fft2 / ifft2 on a 64 x 64 complex64 array: the last axis, then the first.
void fft2(std::vector<std::complex<float>> &data, bool forward) {
    const size_t n = SALIENCY_EDGE;
    const float fct = forward ? 1.0f : 1.0f / static_cast<float>(n);
    const pocketfft::shape_t shape = {n, n};
    const pocketfft::stride_t strides = {static_cast<ptrdiff_t>(n * sizeof(std::complex<float>)),
                                         static_cast<ptrdiff_t>(sizeof(std::complex<float>))};
    std::vector<std::complex<float>> tmp(data.size());
    pocketfft::c2c(shape, strides, strides, {1}, forward, data.data(), tmp.data(), fct);
    pocketfft::c2c(shape, strides, strides, {0}, forward, tmp.data(), data.data(), fct);
}

cv::Mat saliencyMap(const cv::Mat &gray) {
    cv::Mat small;
    cv::resize(gray, small, cv::Size(SALIENCY_EDGE, SALIENCY_EDGE), 0, 0, cv::INTER_AREA);
    const size_t n = SALIENCY_EDGE * SALIENCY_EDGE;
    std::vector<std::complex<float>> spectrum(n);
    for (int y = 0; y < SALIENCY_EDGE; ++y)
        for (int x = 0; x < SALIENCY_EDGE; ++x) spectrum[y * SALIENCY_EDGE + x] = {static_cast<float>(small.at<uint8_t>(y, x)), 0.0f};
    fft2(spectrum, true);
    cv::Mat logAmplitude(SALIENCY_EDGE, SALIENCY_EDGE, CV_32F);
    std::vector<float> phase(n);
    for (size_t i = 0; i < n; ++i) {
        logAmplitude.at<float>(static_cast<int>(i / SALIENCY_EDGE), static_cast<int>(i % SALIENCY_EDGE)) =
            std::log1p(std::abs(spectrum[i]));
        phase[i] = std::atan2(spectrum[i].imag(), spectrum[i].real());
    }
    cv::Mat smoothed;
    cv::blur(logAmplitude, smoothed, cv::Size(3, 3));
    for (size_t i = 0; i < n; ++i) {
        const int y = static_cast<int>(i / SALIENCY_EDGE), x = static_cast<int>(i % SALIENCY_EDGE);
        const float residual = logAmplitude.at<float>(y, x) - smoothed.at<float>(y, x);
        spectrum[i] = std::exp(std::complex<float>(residual, phase[i]));
    }
    fft2(spectrum, false);
    cv::Mat salient(SALIENCY_EDGE, SALIENCY_EDGE, CV_32F);
    for (size_t i = 0; i < n; ++i) {
        const float a = std::abs(spectrum[i]);
        salient.at<float>(static_cast<int>(i / SALIENCY_EDGE), static_cast<int>(i % SALIENCY_EDGE)) = a * a;
    }
    cv::GaussianBlur(salient, salient, cv::Size(9, 9), 2.5);
    return normalize01(salient);
}

cv::Mat sharpnessMap(const cv::Mat &gray) {
    cv::Mat lap;
    cv::Laplacian(gray, lap, CV_32F, 3);
    lap = cv::abs(lap);
    cv::Mat local, small;
    cv::blur(lap, local, cv::Size(9, 9));
    cv::resize(local, small, cv::Size(SALIENCY_EDGE, SALIENCY_EDGE), 0, 0, cv::INTER_AREA);
    return normalize01(small);
}

const cv::Mat &centerPrior() {
    static const cv::Mat prior = [] {
        cv::Mat p(SALIENCY_EDGE, SALIENCY_EDGE, CV_32F);
        std::vector<float> axis(SALIENCY_EDGE);
        const double step = 2.0 / (SALIENCY_EDGE - 1);
        for (int i = 0; i < SALIENCY_EDGE; ++i) axis[i] = static_cast<float>(-1.0 + i * step);
        axis[SALIENCY_EDGE - 1] = 1.0f;
        for (int y = 0; y < SALIENCY_EDGE; ++y)
            for (int x = 0; x < SALIENCY_EDGE; ++x)
                p.at<float>(y, x) = std::exp(-(axis[x] * axis[x] + axis[y] * axis[y]) / 1.4f);
        return p;
    }();
    return prior;
}

double regionSharpness(const cv::Mat &grayRegion) {
    if (grayRegion.empty() || grayRegion.total() < 64) return 0.0;
    // A numpy view handed to cv2 has no parent: it is laid out on its own first.
    const cv::Mat region = grayRegion.clone();
    if (stdOfU8(region) < FLAT_STD) return 0.0;
    img::GrayU8 g{region.cols, region.rows, std::vector<uint8_t>(region.datastart, region.dataend)};
    return img::laplacianVar(g);
}

std::optional<std::array<int, 4>> faceBoxFrom(const std::vector<const Face *> &faces, int width, int height) {
    // _main_face: no face carries isMain here, so the largest.
    const Face *best = nullptr;
    for (const Face *f : faces)
        if (!best || f->area > best->area) best = f;
    if (!best) return std::nullopt;
    double x1 = best->nx1 * width, y1 = best->ny1 * height, x2 = best->nx2 * width, y2 = best->ny2 * height;
    const double boxW = x2 - x1, boxH = y2 - y1;
    if (boxW < 4 || boxH < 4) return std::nullopt;
    x1 -= boxW * FACE_BOX_PAD;
    x2 += boxW * FACE_BOX_PAD;
    y1 -= boxH * FACE_BOX_PAD;
    y2 += boxH * FACE_BOX_PAD;
    x1 = std::max(0.0, std::min(static_cast<double>(width) - 1.0, x1));
    y1 = std::max(0.0, std::min(static_cast<double>(height) - 1.0, y1));
    x2 = std::max(x1 + 1.0, std::min(static_cast<double>(width), x2));
    y2 = std::max(y1 + 1.0, std::min(static_cast<double>(height), y2));
    if (x2 - x1 < 8 || y2 - y1 < 8) return std::nullopt;
    return std::array<int, 4>{static_cast<int>(x1), static_cast<int>(y1), static_cast<int>(x2 - x1), static_cast<int>(y2 - y1)};
}

}  // namespace

double rankSharp(double value) {
    const double raw = std::max(0.0, value);
    if (raw <= SHARP_REFERENCE) return raw / SHARP_REFERENCE;
    const double climb = (raw - SHARP_REFERENCE) / (SHARP_RANK_TOP - SHARP_REFERENCE);
    return 1.0 + 0.35 * std::min(1.0, climb);
}

std::optional<std::array<int, 4>> subjectBox(const cv::Mat &gray) {
    const int height = gray.rows, width = gray.cols;
    if (height < 24 || width < 24) return std::nullopt;
    if (stdOfU8(gray) < FLAT_STD) return std::nullopt;
    const cv::Mat sal = saliencyMap(gray);
    const cv::Mat sharp = sharpnessMap(gray);
    const cv::Mat &center = centerPrior();
    cv::Mat combined(SALIENCY_EDGE, SALIENCY_EDGE, CV_32F);
    for (int y = 0; y < SALIENCY_EDGE; ++y)
        for (int x = 0; x < SALIENCY_EDGE; ++x)
            combined.at<float>(y, x) =
                (0.45f * sal.at<float>(y, x) + 0.40f * sharp.at<float>(y, x)) + 0.15f * center.at<float>(y, x);
    combined = normalize01(combined);
    cv::Mat asU8(SALIENCY_EDGE, SALIENCY_EDGE, CV_8U);
    std::vector<double> values;
    for (int y = 0; y < SALIENCY_EDGE; ++y)
        for (int x = 0; x < SALIENCY_EDGE; ++x) {
            const float v = std::min(std::max(combined.at<float>(y, x) * 255.0f, 0.0f), 255.0f);
            asU8.at<uint8_t>(y, x) = static_cast<uint8_t>(v);
            values.push_back(asU8.at<uint8_t>(y, x));
        }
    const double level = npy::percentile(values, SUBJECT_TOP_PERCENTILE);
    cv::Mat mask(SALIENCY_EDGE, SALIENCY_EDGE, CV_8U);
    for (int y = 0; y < SALIENCY_EDGE; ++y)
        for (int x = 0; x < SALIENCY_EDGE; ++x) mask.at<uint8_t>(y, x) = asU8.at<uint8_t>(y, x) >= level ? 255 : 0;
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, cv::Mat::ones(5, 5, CV_8U));
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(mask, labels, stats, centroids, 8);
    if (count <= 1) return std::nullopt;
    int best = 1;
    for (int i = 2; i < count; ++i)
        if (stats.at<int>(i, cv::CC_STAT_AREA) > stats.at<int>(best, cv::CC_STAT_AREA)) best = i;
    const double area = stats.at<int>(best, cv::CC_STAT_AREA);
    if (area < (SALIENCY_EDGE * SALIENCY_EDGE) * 0.012) return std::nullopt;
    const double scaleX = width / static_cast<double>(SALIENCY_EDGE);
    const double scaleY = height / static_cast<double>(SALIENCY_EDGE);
    int x = static_cast<int>(stats.at<int>(best, cv::CC_STAT_LEFT) * scaleX);
    int y = static_cast<int>(stats.at<int>(best, cv::CC_STAT_TOP) * scaleY);
    int w = static_cast<int>(stats.at<int>(best, cv::CC_STAT_WIDTH) * scaleX);
    int h = static_cast<int>(stats.at<int>(best, cv::CC_STAT_HEIGHT) * scaleY);
    const int padX = static_cast<int>(w * 0.08);
    const int padY = static_cast<int>(h * 0.08);
    x = std::max(0, x - padX);
    y = std::max(0, y - padY);
    w = std::min(width - x, w + 2 * padX);
    h = std::min(height - y, h + 2 * padY);
    if (w < 8 || h < 8) return std::nullopt;
    return std::array<int, 4>{x, y, w, h};
}

FocusReport focusReport(const cv::Mat &gray, std::optional<std::array<int, 4>> box, std::optional<double> frameLaplacian) {
    const int height = gray.rows, width = gray.cols;
    const double whole = frameLaplacian ? *frameLaplacian : regionSharpness(gray);
    if (!box) box = subjectBox(gray);
    FocusReport r;
    if (!box) {
        r.subjectSharpRaw = whole;
        r.subjectSharp = unitSharp(whole);
        r.backgroundSharp = unitSharp(whole);
        r.wholeFrameSoft = unitSharp(whole) < 0.12;
        return r;
    }
    int x = std::max(0, std::min(width - 1, (*box)[0]));
    int y = std::max(0, std::min(height - 1, (*box)[1]));
    int w = std::max(1, std::min(width - x, (*box)[2]));
    int h = std::max(1, std::min(height - y, (*box)[3]));
    const double subjectRaw = regionSharpness(gray(cv::Rect(x, y, w, h)));

    std::vector<uint8_t> outside;
    outside.reserve(gray.total());
    for (int yy = 0; yy < height; ++yy)
        for (int xx = 0; xx < width; ++xx)
            if (!(yy >= y && yy < y + h && xx >= x && xx < x + w)) outside.push_back(gray.at<uint8_t>(yy, xx));
    double backgroundRaw = 0.0;
    if (outside.size() >= 64 && img::numpyStdU8(outside.data(), outside.size()) >= FLAT_STD) {
        cv::Mat lapFull;
        cv::Laplacian(gray, lapFull, CV_64F);
        std::vector<double> values;
        values.reserve(outside.size());
        for (int yy = 0; yy < height; ++yy)
            for (int xx = 0; xx < width; ++xx)
                if (!(yy >= y && yy < y + h && xx >= x && xx < x + w)) values.push_back(lapFull.at<double>(yy, xx));
        backgroundRaw = varOf(values);
    }
    const double subjectUnit = unitSharp(subjectRaw);
    const double backgroundUnit = unitSharp(backgroundRaw);
    const double ratio = backgroundRaw / std::max(subjectRaw, 1e-6);
    bool missed = subjectUnit < MISS_SUBJECT_MAX && ratio >= MISS_RATIO && backgroundRaw > 12.0;
    const double coverage = (static_cast<double>(w) * h) / static_cast<double>(std::max(1, width * height));
    if (coverage > 0.82) missed = false;
    r.subjectFound = true;
    r.subjectBox = std::array<int, 4>{x, y, w, h};
    r.subjectSharpRaw = subjectRaw;
    r.subjectSharp = subjectUnit;
    r.backgroundSharp = backgroundUnit;
    r.focusRatio = ratio;
    r.subjectCoverage = coverage;
    r.missedSubjectFocus = missed;
    r.wholeFrameSoft = subjectUnit < 0.12 && backgroundUnit < 0.12;
    return r;
}

bool partnerHoldsFocus(const cv::Mat &gray, const std::vector<const Face *> &partners, std::optional<double> frameLaplacian) {
    for (const Face *face : partners) {
        const auto box = faceBoxFrom({face}, gray.cols, gray.rows);
        if (!box) continue;
        const FocusReport report = focusReport(gray, box, frameLaplacian);
        if (!report.missedSubjectFocus && report.subjectSharp >= MISS_SUBJECT_MAX) return true;
    }
    return false;
}

FocusReport analyzeFocus(const cv::Mat &gray, const std::vector<const Face *> &faces, const std::string &focusRegion,
                         std::optional<double> frameLaplacian) {
    if (focusRegion == "frame") {
        const double whole = frameLaplacian ? *frameLaplacian : regionSharpness(gray);
        FocusReport r;
        r.subjectSharpRaw = whole;
        r.subjectSharp = unitSharp(whole);
        r.backgroundSharp = r.subjectSharp;
        r.subjectCoverage = 1.0;
        r.wholeFrameSoft = r.subjectSharp < 0.12;
        r.focusRegion = "frame";
        return r;
    }
    std::optional<std::array<int, 4>> box;
    if (focusRegion == "face" && !faces.empty()) box = faceBoxFrom(faces, gray.cols, gray.rows);
    FocusReport report = focusReport(gray, box, frameLaplacian);
    report.focusRegion = box ? "face" : "salient";
    if (box && report.missedSubjectFocus) {
        const FocusReport salient = focusReport(gray, std::nullopt, frameLaplacian);
        if (salient.subjectSharp >= 0.55 && salient.backgroundSharp <= 0.18 && salient.subjectCoverage <= 0.50) {
            report.missedSubjectFocus = false;
            report.salientAgrees = true;
        }
    }
    return report;
}

}  // namespace fpk::cull
