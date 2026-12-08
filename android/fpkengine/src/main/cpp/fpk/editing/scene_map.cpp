#include "scene_map.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

#include "fpkm.h"
#include "measure.h"
#include "ort_session.h"
#include "subject_matte.h"

namespace fpk::edit {

namespace {

constexpr int kModelEdge = 256;
constexpr float kSure = 0.85f;
constexpr float kMinShare = 0.004f;
constexpr float kMinClothes = 0.40f;
constexpr float kMaxOther = 0.25f;
constexpr float kCloseShare = 0.05f;
constexpr float kCloseFace = 0.30f;
const char *kPeopleSha = "64ba8ecac03f4fbe06af2224c24bffe1e940405aa0a10db1ce54e37d05e0e670";

std::unique_ptr<fpk::models::OrtSession> gSession;
bool gFailed = false;

void loadPeople() {
    if (gFailed) throw std::runtime_error("scene_map::person_matte");
    if (gSession) return;
    const std::string &path = peopleModelPath();
    if (path.empty()) throw std::runtime_error("scene_map::person_matte");
    std::vector<uint8_t> onnx;
    try {
        onnx = fpk::models::readModelBytes(path);
    } catch (const std::exception &) {
        gFailed = true;
        throw std::runtime_error("scene_map::person_matte");
    }
    if (fpk::img::sha256Hex(onnx) != kPeopleSha) {
        gFailed = true;
        throw std::runtime_error("scene_map::person_matte");
    }
    fpk::models::SessionSettings settings;
    settings.cpuMemArena = false;
    settings.memPattern = false;
    settings.graphLevel = 99;
    try {
        gSession = std::make_unique<fpk::models::OrtSession>(onnx, settings);
    } catch (const std::exception &) {
        settings.graphLevel = 2;
        gSession = std::make_unique<fpk::models::OrtSession>(onnx, settings);
    }
}

cv::Mat infer(const cv::Mat &rgb8) {
    loadPeople();
    cv::Mat small;
    cv::resize(rgb8, small, cv::Size(kModelEdge, kModelEdge), 0, 0, cv::INTER_AREA);
    fpk::models::Tensor input;
    input.shape = {1, kModelEdge, kModelEdge, 3};
    input.data.resize(static_cast<size_t>(kModelEdge) * kModelEdge * 3);
    for (int y = 0; y < kModelEdge; ++y) {
        const auto *row = small.ptr<cv::Vec3b>(y);
        for (int x = 0; x < kModelEdge; ++x)
            for (int c = 0; c < 3; ++c)
                input.data[(static_cast<size_t>(y) * kModelEdge + x) * 3 + c] = (row[x][c] - 127.5f) / 127.5f;
    }
    const auto outputs = gSession->run(input);
    if (outputs.empty()) throw std::runtime_error("scene_map::person_matte");
    const auto &raw = outputs[0];
    cv::Mat scores(kModelEdge, kModelEdge, CV_32FC(6));
    const bool channelsFirst = raw.shape.size() >= 2 && raw.shape[1] == 6;
    for (int y = 0; y < kModelEdge; ++y) {
        auto *row = scores.ptr<float>(y);
        for (int x = 0; x < kModelEdge; ++x) {
            float maxScore = -1e30f;
            float values[6];
            for (int c = 0; c < 6; ++c) {
                size_t index;
                if (channelsFirst) index = (static_cast<size_t>(c) * kModelEdge + y) * kModelEdge + x;
                else index = (static_cast<size_t>(y) * kModelEdge + x) * 6 + c;
                values[c] = index < raw.data.size() ? raw.data[index] : 0.f;
                maxScore = std::max(maxScore, values[c]);
            }
            float sum = 0;
            for (int c = 0; c < 6; ++c) {
                values[c] = std::exp(values[c] - maxScore);
                sum += values[c];
            }
            for (int c = 0; c < 6; ++c) row[x * 6 + c] = sum > 0 ? values[c] / sum : 0.f;
        }
    }
    return scores;
}

bool holdsFace(const cv::Mat &mask, const std::vector<std::array<float, 4>> &boxes) {
    for (const auto &box : boxes) {
        const int left = std::max(0, static_cast<int>(box[0]));
        const int top = std::max(0, static_cast<int>(box[1]));
        const int right = std::min(kModelEdge, static_cast<int>(std::ceil(box[0] + box[2])));
        const int bottom = std::min(kModelEdge, static_cast<int>(std::ceil(box[1] + box[3])));
        if (right <= left || bottom <= top) continue;
        for (int y = top; y < bottom; ++y) {
            const auto *row = mask.ptr<uint8_t>(y);
            for (int x = left; x < right; ++x)
                if (row[x]) return true;
        }
    }
    return false;
}

struct Piece {
    int index = 0;
    cv::Mat mask;
    float share = 0;
    float sure = 0;
    float clothes = 0;
    float other = 0;
    float faceSkin = 0;
    float hair = 0;
    bool face = false;
    bool kept = false;
};

cv::Mat acceptPeople(const cv::Mat &probabilities, const std::vector<cv::Rect> &faces, int width, int height) {
    cv::Mat label(kModelEdge, kModelEdge, CV_8U);
    cv::Mat person(kModelEdge, kModelEdge, CV_8U);
    cv::Mat sureMap(kModelEdge, kModelEdge, CV_32F);
    for (int y = 0; y < kModelEdge; ++y) {
        const auto *src = probabilities.ptr<float>(y);
        auto *lab = label.ptr<uint8_t>(y);
        auto *who = person.ptr<uint8_t>(y);
        auto *sure = sureMap.ptr<float>(y);
        for (int x = 0; x < kModelEdge; ++x) {
            int best = 0;
            float bestP = src[x * 6];
            for (int c = 1; c < 6; ++c)
                if (src[x * 6 + c] > bestP) {
                    bestP = src[x * 6 + c];
                    best = c;
                }
            lab[x] = static_cast<uint8_t>(best);
            who[x] = best != 0 ? 1 : 0;
            sure[x] = 1.f - src[x * 6];
        }
    }
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(person, labels, stats, centroids, 8, CV_32S);
    const float scaleX = kModelEdge / static_cast<float>(std::max(width, 1));
    const float scaleY = kModelEdge / static_cast<float>(std::max(height, 1));
    std::vector<std::array<float, 4>> faceBoxes;
    for (const cv::Rect &box : faces)
        faceBoxes.push_back({box.x * scaleX, box.y * scaleY, box.width * scaleX, box.height * scaleY});
    std::vector<Piece> pieces;
    for (int index = 1; index < count; ++index) {
        const int area = stats.at<int>(index, cv::CC_STAT_AREA);
        if (area < 12) continue;
        Piece piece;
        piece.index = index;
        piece.mask = labels == index;
        piece.share = area / static_cast<float>(kModelEdge * kModelEdge);
        double sureSum = 0;
        int clothes = 0, other = 0, faceSkin = 0, hair = 0, partCount = 0;
        for (int y = 0; y < kModelEdge; ++y) {
            const auto *on = piece.mask.ptr<uint8_t>(y);
            const auto *lab = label.ptr<uint8_t>(y);
            const auto *sure = sureMap.ptr<float>(y);
            for (int x = 0; x < kModelEdge; ++x) {
                if (!on[x]) continue;
                ++partCount;
                sureSum += sure[x];
                if (lab[x] == 4) ++clothes;
                if (lab[x] == 5) ++other;
                if (lab[x] == 3) ++faceSkin;
                if (lab[x] == 1) ++hair;
            }
        }
        partCount = std::max(1, partCount);
        piece.sure = static_cast<float>(sureSum / partCount);
        piece.clothes = clothes / static_cast<float>(partCount);
        piece.other = other / static_cast<float>(partCount);
        piece.faceSkin = faceSkin / static_cast<float>(partCount);
        piece.hair = hair / static_cast<float>(partCount);
        piece.face = holdsFace(piece.mask, faceBoxes);
        pieces.push_back(std::move(piece));
    }
    bool anyFace = false;
    for (const Piece &piece : pieces)
        if (piece.face) anyFace = true;
    if (anyFace) {
        cv::Mat near = cv::Mat::zeros(kModelEdge, kModelEdge, CV_8U);
        for (const Piece &piece : pieces)
            if (piece.face) near.setTo(1, piece.mask);
        const int radius = std::max(3, static_cast<int>(kModelEdge * 0.08));
        cv::dilate(near, near, cv::Mat::ones(radius, radius, CV_8U));
        for (Piece &piece : pieces) {
            bool beside = false;
            for (int y = 0; y < kModelEdge && !beside; ++y) {
                const auto *on = piece.mask.ptr<uint8_t>(y);
                const auto *n = near.ptr<uint8_t>(y);
                for (int x = 0; x < kModelEdge; ++x)
                    if (on[x] && n[x]) beside = true;
            }
            piece.kept = piece.face || beside;
        }
    } else {
        for (Piece &piece : pieces) {
            const bool clothesOk = piece.sure >= kSure && piece.share >= kMinShare && piece.clothes >= kMinClothes && piece.other < kMaxOther;
            const bool closeOk = piece.sure >= kSure && piece.other < kMaxOther && piece.share >= kCloseShare &&
                                 (piece.faceSkin + piece.hair) >= kCloseFace;
            piece.kept = clothesOk || closeOk;
        }
    }
    cv::Mat accepted = cv::Mat::zeros(kModelEdge, kModelEdge, CV_8U);
    for (const Piece &piece : pieces)
        if (piece.kept) accepted.setTo(1, piece.mask);
    return accepted;
}

cv::Mat guidedReflect(const cv::Mat &guide, const cv::Mat &source, int radius, float eps) {
    const int window = radius * 2 + 1;
    auto box = [&](const cv::Mat &image) {
        cv::Mat out;
        cv::boxFilter(image, out, -1, cv::Size(window, window), cv::Point(-1, -1), true, cv::BORDER_REFLECT);
        return out;
    };
    const cv::Mat meanI = box(guide);
    const cv::Mat meanP = box(source);
    cv::Mat variance, covariance, slope, intercept;
    cv::subtract(box(guide.mul(guide)), meanI.mul(meanI), variance);
    cv::subtract(box(guide.mul(source)), meanI.mul(meanP), covariance);
    cv::divide(covariance, variance + eps, slope);
    cv::subtract(meanP, slope.mul(meanI), intercept);
    cv::Mat out;
    cv::add(box(slope).mul(guide), box(intercept), out);
    return out;
}

cv::Mat refine(const cv::Mat &rgb8, const cv::Mat &person) {
    const int height = rgb8.rows;
    const int width = rgb8.cols;
    const float scale = std::min(1.f, 1024.f / static_cast<float>(std::max(height, width)));
    cv::Mat guide;
    rgb8.convertTo(guide, CV_32FC3, 1.0 / 255.0);
    int smallW = width, smallH = height;
    if (scale < 1.f) {
        smallW = std::max(1, static_cast<int>(width * scale));
        smallH = std::max(1, static_cast<int>(height * scale));
        cv::resize(guide, guide, cv::Size(smallW, smallH), 0, 0, cv::INTER_AREA);
    }
    cv::Mat source;
    cv::resize(person, source, cv::Size(smallW, smallH), 0, 0, cv::INTER_LINEAR);
    std::vector<cv::Mat> planes;
    cv::split(guide, planes);
    cv::Mat light = (planes[0] + planes[1] + planes[2]) / 3.f;
    const int radius = std::max(2, static_cast<int>(std::max(smallH, smallW) / 64));
    cv::Mat refined = guidedReflect(light, source, radius, 1e-3f);
    if (smallW != width || smallH != height) cv::resize(refined, refined, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
    cv::Mat clipped;
    refined.convertTo(clipped, CV_32F);
    cv::min(clipped, 1.f, clipped);
    cv::max(clipped, 0.f, clipped);
    return clipped;
}

}  // namespace

cv::Mat sceneRecall(const cv::Mat &, const std::string &) { return {}; }

cv::Mat personMatte(const cv::Mat &rgb8, const std::vector<cv::Rect2d> *faces) {
    if (rgb8.empty() || rgb8.type() != CV_8UC3) throw std::runtime_error("scene_map::person_matte");
    const cv::Mat probabilities = infer(rgb8);
    std::vector<cv::Rect> boxes;
    if (faces) {
        for (const cv::Rect2d &face : *faces)
            boxes.emplace_back(static_cast<int>(face.x * rgb8.cols), static_cast<int>(face.y * rgb8.rows),
                               std::max(1, static_cast<int>(face.width * rgb8.cols)),
                               std::max(1, static_cast<int>(face.height * rgb8.rows)));
    }
    const cv::Mat accepted = acceptPeople(probabilities, boxes, rgb8.cols, rgb8.rows);
    if (cv::countNonZero(accepted) == 0) return cv::Mat::zeros(rgb8.rows, rgb8.cols, CV_32F);
    cv::Mat person(kModelEdge, kModelEdge, CV_32F);
    for (int y = 0; y < kModelEdge; ++y) {
        const auto *src = probabilities.ptr<float>(y);
        const auto *on = accepted.ptr<uint8_t>(y);
        auto *dst = person.ptr<float>(y);
        for (int x = 0; x < kModelEdge; ++x) dst[x] = on[x] ? (1.f - src[x * 6]) : 0.f;
    }
    return refine(rgb8, person);
}

}  // namespace fpk::edit
