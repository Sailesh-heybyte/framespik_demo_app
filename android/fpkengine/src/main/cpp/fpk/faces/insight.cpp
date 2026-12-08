#include "insight.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

#include "fpkm.h"

namespace fpk::faces {

namespace {

constexpr int DET_SIZE = 640;          // album_v3 _DEFAULT_DET
constexpr float DET_THRESH = 0.5f;     // SCRFD.prepare(det_thresh=0.5)
constexpr float NMS_THRESH = 0.4f;     // SCRFD default
constexpr int EMBED_DIM = 512;

const std::array<cv::Point2f, 5> ARCFACE_DST = {{
    {38.2946f, 51.6963f}, {73.5318f, 51.5014f}, {56.0252f, 71.7366f}, {41.5493f, 92.3655f}, {70.7299f, 92.2041f},
}};

// Descending order of scores, the way `scores.argsort()[::-1]` gives it for distinct
// scores (equal scores: the later index first, as numpy's small-array sort does).
std::vector<size_t> descending(const std::vector<float> &scores) {
    std::vector<size_t> order(scores.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return scores[a] < scores[b]; });
    std::reverse(order.begin(), order.end());
    return order;
}

// SCRFD.nms
std::vector<size_t> nms(const std::vector<Detection> &dets) {
    std::vector<float> scores(dets.size()), areas(dets.size());
    for (size_t i = 0; i < dets.size(); ++i) {
        scores[i] = dets[i].score;
        areas[i] = (dets[i].x2 - dets[i].x1 + 1.0f) * (dets[i].y2 - dets[i].y1 + 1.0f);
    }
    std::vector<size_t> order = descending(scores);
    std::vector<size_t> keep;
    while (!order.empty()) {
        const size_t i = order[0];
        keep.push_back(i);
        std::vector<size_t> rest;
        for (size_t k = 1; k < order.size(); ++k) {
            const size_t j = order[k];
            const float xx1 = std::max(dets[i].x1, dets[j].x1);
            const float yy1 = std::max(dets[i].y1, dets[j].y1);
            const float xx2 = std::min(dets[i].x2, dets[j].x2);
            const float yy2 = std::min(dets[i].y2, dets[j].y2);
            const float w = std::max(0.0f, xx2 - xx1 + 1.0f);
            const float h = std::max(0.0f, yy2 - yy1 + 1.0f);
            const float inter = w * h;
            const float ovr = inter / (areas[i] + areas[j] - inter);
            if (ovr <= NMS_THRESH) rest.push_back(j);
        }
        order = rest;
    }
    return keep;
}

std::unique_ptr<models::OrtSession> open(const std::string &path, int threads, std::vector<uint8_t> *bytesOut) {
    std::vector<uint8_t> bytes = models::readModelBytes(path);
    auto session = std::make_unique<models::OrtSession>(bytes, threads);
    if (bytesOut) *bytesOut = std::move(bytes);
    return session;
}

}  // namespace

models::Tensor blobFromImages(const std::vector<cv::Mat> &bgr, double scale, double mean) {
    models::Tensor blob;
    if (bgr.empty()) return blob;
    const int h = bgr[0].rows;
    const int w = bgr[0].cols;
    blob.shape = {static_cast<int64_t>(bgr.size()), 3, h, w};
    blob.data.resize(bgr.size() * 3 * static_cast<size_t>(h) * w);
    const float m = static_cast<float>(mean);
    const float s = static_cast<float>(scale);
    for (size_t n = 0; n < bgr.size(); ++n) {
        for (int c = 0; c < 3; ++c) {
            // swapRB: plane 0 is the image's red channel (index 2 in BGR).
            const int source = 2 - c;
            float *plane = blob.data.data() + (n * 3 + c) * static_cast<size_t>(h) * w;
            for (int y = 0; y < h; ++y) {
                const uint8_t *row = bgr[n].ptr<uint8_t>(y);
                for (int x = 0; x < w; ++x) {
                    plane[static_cast<size_t>(y) * w + x] = (static_cast<float>(row[x * 3 + source]) - m) * s;
                }
            }
        }
    }
    return blob;
}

bool bboxAspectOk(double bw, double bh, double maxAspect) {
    if (bw <= 1e-6 || bh <= 1e-6) return false;
    return std::max(bw / bh, bh / bw) <= maxAspect;
}

bool faceTopologyOk(const Kps &k) {
    const auto &le = k[0], &re = k[1], &no = k[2], &lm = k[3], &rm = k[4];
    // float(re[0] - le[0]): the difference is taken in float32, then widened.
    const double eyeDx = static_cast<double>(re.x - le.x);
    if (eyeDx <= 1e-6) return false;
    const double eyeDist = std::hypot(eyeDx, static_cast<double>(re.y - le.y));
    if (eyeDist <= 1e-6) return false;
    const double eyeCy = (static_cast<double>(le.y) + static_cast<double>(re.y)) * 0.5;
    const double mouthCx = (static_cast<double>(lm.x) + static_cast<double>(rm.x)) * 0.5;
    const double mouthCy = (static_cast<double>(lm.y) + static_cast<double>(rm.y)) * 0.5;
    const double noseY = no.y;
    if (!(eyeCy - 0.15 * eyeDist <= noseY && noseY <= mouthCy + 0.15 * eyeDist)) return false;
    if (mouthCy <= eyeCy) return false;
    // min(le[0], re[0]) - 0.35 * eye_dist: a float32 scalar with a Python float stays float32.
    const float left = static_cast<float>(std::min(le.x, re.x) - static_cast<float>(0.35 * eyeDist));
    const float right = static_cast<float>(std::max(le.x, re.x) + static_cast<float>(0.35 * eyeDist));
    const double noseX = no.x;
    if (!(left <= noseX && noseX <= right)) return false;
    if (std::fabs(mouthCx - (static_cast<double>(le.x) + static_cast<double>(re.x)) * 0.5) > 0.6 * eyeDist) return false;
    const double ratio = std::fabs(mouthCy - eyeCy) / eyeDist;
    if (!(0.55 <= ratio && ratio <= 2.2)) return false;
    const double mouthW = std::fabs(static_cast<double>(rm.x - lm.x));
    if (!(0.25 * eyeDist <= mouthW && mouthW <= 1.8 * eyeDist)) return false;
    return true;
}

cv::Matx23d estimateNorm(const Kps &kps, int imageSize) {
    // skimage SimilarityTransform (Umeyama) on float32 points, as insightface passes them.
    double ratio, diffX;
    if (imageSize % 112 == 0) {
        ratio = imageSize / 112.0;
        diffX = 0.0;
    } else {
        ratio = imageSize / 128.0;
        diffX = 8.0 * ratio;
    }
    float src[5][2], dst[5][2];
    for (int i = 0; i < 5; ++i) {
        src[i][0] = kps[i].x;
        src[i][1] = kps[i].y;
        dst[i][0] = static_cast<float>(ARCFACE_DST[i].x * ratio);
        dst[i][1] = static_cast<float>(ARCFACE_DST[i].y * ratio);
        dst[i][0] = static_cast<float>(dst[i][0] + diffX);
    }
    float srcMean[2] = {0, 0}, dstMean[2] = {0, 0};
    for (int i = 0; i < 5; ++i) {
        for (int d = 0; d < 2; ++d) {
            srcMean[d] += src[i][d];
            dstMean[d] += dst[i][d];
        }
    }
    for (int d = 0; d < 2; ++d) {
        srcMean[d] /= 5.0f;
        dstMean[d] /= 5.0f;
    }
    double sd[5][2], dd[5][2];
    double varSum = 0;
    for (int i = 0; i < 5; ++i) {
        for (int d = 0; d < 2; ++d) {
            sd[i][d] = static_cast<float>(src[i][d] - srcMean[d]);
            dd[i][d] = static_cast<float>(dst[i][d] - dstMean[d]);
        }
    }
    for (int d = 0; d < 2; ++d) {
        double var = 0;
        for (int i = 0; i < 5; ++i) var += sd[i][d] * sd[i][d];
        varSum += var / 5.0;
    }
    // A = dst_demean.T @ src_demean / num
    double a[2][2] = {{0, 0}, {0, 0}};
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c) {
            for (int i = 0; i < 5; ++i) a[r][c] += dd[i][r] * sd[i][c];
            a[r][c] /= 5.0;
        }
    // 2x2 SVD: A = U diag(S) V. For a similarity the rotation part is U diag(d) V.
    const double det = a[0][0] * a[1][1] - a[0][1] * a[1][0];
    const double dSign = det < 0 ? -1.0 : 1.0;
    cv::Mat A = (cv::Mat_<double>(2, 2) << a[0][0], a[0][1], a[1][0], a[1][1]);
    cv::Mat S, U, Vt;
    cv::SVD::compute(A, S, U, Vt);
    cv::Mat D = cv::Mat::eye(2, 2, CV_64F);
    D.at<double>(1, 1) = dSign;
    cv::Mat R = U * D * Vt;
    const double scale = 1.0 / varSum * (S.at<double>(0) + dSign * S.at<double>(1));
    cv::Matx23d m;
    for (int r = 0; r < 2; ++r) {
        const double t = dstMean[r] - scale * (R.at<double>(r, 0) * srcMean[0] + R.at<double>(r, 1) * srcMean[1]);
        m(r, 0) = R.at<double>(r, 0) * scale;
        m(r, 1) = R.at<double>(r, 1) * scale;
        m(r, 2) = t;
    }
    return m;
}

cv::Mat normCrop(const cv::Mat &bgr, const Kps &kps, int imageSize) {
    cv::Mat out;
    cv::warpAffine(bgr, out, cv::Mat(estimateNorm(kps, imageSize)), cv::Size(imageSize, imageSize), cv::INTER_LINEAR,
                   cv::BORDER_CONSTANT, cv::Scalar(0.0));
    return out;
}

FaceModels::FaceModels(const std::string &detectPath, const std::string &identityPath,
                       const std::string &landmarkPath, int threads) {
    detect_ = open(detectPath, threads, nullptr);
    std::vector<uint8_t> bytes;
    if (!identityPath.empty()) {
        identity_ = open(identityPath, threads, &bytes);
        std::tie(identityMean_, identityStd_) = models::insightfaceMeanStd(bytes, 127.5, false);
        const auto idShape = identity_->inputShape(0);
        if (idShape.size() == 4 && idShape[3] > 0) identitySize_ = static_cast<int>(idShape[3]);
    }
    if (!landmarkPath.empty()) {
        landmark_ = open(landmarkPath, threads, &bytes);
        std::tie(landmarkMean_, landmarkStd_) = models::insightfaceMeanStd(bytes, 128.0, true);
        const auto inShape = landmark_->inputShape(0);
        if (inShape.size() == 4 && inShape[3] > 0) landmarkSize_ = static_cast<int>(inShape[3]);
        const auto outShape = landmark_->outputShape(0);
        if (outShape.size() >= 2 && outShape[1] > 0) landmarkCount_ = static_cast<int>(outShape[1] / 2);
    }
}

std::vector<Detection> FaceModels::scrfdRaw(const cv::Mat &bgr) const {
    // SCRFD.detect(img, max_num=0, metric='default') at input (640, 640).
    const double imRatio = static_cast<double>(bgr.rows) / bgr.cols;
    const double modelRatio = 1.0;
    int newW, newH;
    if (imRatio > modelRatio) {
        newH = DET_SIZE;
        newW = static_cast<int>(newH / imRatio);
    } else {
        newW = DET_SIZE;
        newH = static_cast<int>(newW * imRatio);
    }
    const double detScale = static_cast<double>(newH) / bgr.rows;
    cv::Mat resized;
    cv::resize(bgr, resized, cv::Size(newW, newH));
    cv::Mat detImg = cv::Mat::zeros(DET_SIZE, DET_SIZE, CV_8UC3);
    resized.copyTo(detImg(cv::Rect(0, 0, newW, newH)));

    const auto blob = blobFromImages({detImg}, 1.0 / 128.0, 127.5);
    const auto outs = detect_->run(blob);
    const int fmc = 3;
    const int strides[3] = {8, 16, 32};
    const int numAnchors = 2;
    if (outs.size() != 9) throw std::runtime_error("unexpected SCRFD outputs");

    std::vector<float> scores;
    std::vector<Detection> found;
    for (int idx = 0; idx < fmc; ++idx) {
        const int stride = strides[idx];
        const auto &sc = outs[idx].data;
        const auto &bb = outs[idx + fmc].data;
        const auto &kp = outs[idx + fmc * 2].data;
        const int height = DET_SIZE / stride;
        const int width = DET_SIZE / stride;
        const size_t count = static_cast<size_t>(height) * width * numAnchors;
        for (size_t k = 0; k < count; ++k) {
            if (!(sc[k] >= DET_THRESH)) continue;
            const size_t cell = k / numAnchors;
            const float cx = static_cast<float>((cell % width) * stride);
            const float cy = static_cast<float>((cell / width) * stride);
            Detection det;
            det.x1 = cx - bb[k * 4 + 0] * static_cast<float>(stride);
            det.y1 = cy - bb[k * 4 + 1] * static_cast<float>(stride);
            det.x2 = cx + bb[k * 4 + 2] * static_cast<float>(stride);
            det.y2 = cy + bb[k * 4 + 3] * static_cast<float>(stride);
            for (int p = 0; p < 5; ++p) {
                det.kps[p].x = cx + kp[k * 10 + p * 2] * static_cast<float>(stride);
                det.kps[p].y = cy + kp[k * 10 + p * 2 + 1] * static_cast<float>(stride);
            }
            det.score = sc[k];
            found.push_back(det);
            scores.push_back(sc[k]);
        }
    }
    // bboxes / det_scale and kpss / det_scale: float32 arrays over a Python float.
    const float s = static_cast<float>(detScale);
    for (auto &det : found) {
        det.x1 /= s;
        det.y1 /= s;
        det.x2 /= s;
        det.y2 /= s;
        for (auto &p : det.kps) {
            p.x /= s;
            p.y /= s;
        }
    }
    std::vector<Detection> ordered;
    for (size_t i : descending(scores)) ordered.push_back(found[i]);
    std::vector<Detection> out;
    for (size_t i : nms(ordered)) out.push_back(ordered[i]);
    return out;
}

std::vector<Detection> FaceModels::detect(const cv::Mat &bgr, double minConf, bool keepProfile) const {
    std::vector<Detection> out;
    if (bgr.empty()) return out;
    for (const auto &bb : scrfdRaw(bgr)) {
        if (static_cast<double>(bb.score) < minConf) continue;
        const double bw = static_cast<double>(bb.x2 - bb.x1);
        const double bh = static_cast<double>(bb.y2 - bb.y1);
        if (bw < 14 || bh < 14) continue;
        if (!bboxAspectOk(bw, bh, keepProfile ? 2.2 : 1.7)) continue;
        if (!faceTopologyOk(bb.kps) && !keepProfile) continue;
        out.push_back(bb);
    }
    return out;
}

std::optional<std::vector<std::vector<cv::Point2f>>> FaceModels::landmarks106(
    const cv::Mat &bgr, const std::vector<Detection> &boxes) const {
    if (!landmark_) return std::nullopt;
    if (bgr.empty() || boxes.empty()) return std::nullopt;
    const int size = landmarkSize_;
    std::vector<std::vector<cv::Point2f>> out;
    for (const auto &box : boxes) {
        const double width = static_cast<double>(box.x2 - box.x1);
        const double height = static_cast<double>(box.y2 - box.y1);
        const double centerX = static_cast<double>(box.x1 + box.x2) * 0.5;
        const double centerY = static_cast<double>(box.y1 + box.y2) * 0.5;
        const double scale = size / (std::max({width, height, 1.0}) * 1.5);
        const double shiftX = size * 0.5 - centerX * scale;
        const double shiftY = size * 0.5 - centerY * scale;
        // np.array(..., dtype=float32) for the matrix.
        cv::Matx23f matrix(static_cast<float>(scale), 0.0f, static_cast<float>(shiftX), 0.0f, static_cast<float>(scale),
                           static_cast<float>(shiftY));
        cv::Mat crop;
        cv::warpAffine(bgr, crop, cv::Mat(matrix), cv::Size(size, size), cv::INTER_LINEAR, cv::BORDER_CONSTANT,
                       cv::Scalar(0.0));
        const auto blob = blobFromImages({crop}, 1.0 / landmarkStd_, landmarkMean_);
        const auto raw = landmark_->run(blob)[0].data;
        const size_t total = raw.size() / 2;
        const size_t first = total - static_cast<size_t>(landmarkCount_);
        const float half = static_cast<float>(size / 2);
        const float sx = static_cast<float>(shiftX);
        const float sy = static_cast<float>(shiftY);
        const float sc = static_cast<float>(scale);
        std::vector<cv::Point2f> points;
        for (size_t i = first; i < total; ++i) {
            const float px = (raw[i * 2] + 1.0f) * half;
            const float py = (raw[i * 2 + 1] + 1.0f) * half;
            points.emplace_back((px - sx) / sc, (py - sy) / sc);
        }
        out.push_back(std::move(points));
    }
    return out;
}

std::vector<std::vector<float>> FaceModels::embed(const cv::Mat &bgr, const std::vector<Kps> &kps) const {
    std::vector<std::vector<float>> out(kps.size());
    if (!identity_) return out;
    std::vector<cv::Mat> crops;
    std::vector<size_t> slots;
    for (size_t i = 0; i < kps.size(); ++i) {
        crops.push_back(normCrop(bgr, kps[i], identitySize_));
        slots.push_back(i);
    }
    if (crops.empty()) return out;
    // CPU batches every crop together (_arcface_embed_batch_size caps only DirectML).
    const auto feats = identity_->run(blobFromImages(crops, 1.0 / identityStd_, identityMean_))[0].data;
    const size_t dim = feats.size() / crops.size();
    for (size_t n = 0; n < crops.size(); ++n) {
        std::vector<float> vec(feats.begin() + static_cast<long>(n * dim), feats.begin() + static_cast<long>((n + 1) * dim));
        float sumSq = 0.0f;
        for (float v : vec) sumSq += v * v;
        const float norm = std::sqrt(sumSq);
        if (norm < 1e-9f || static_cast<int>(vec.size()) != EMBED_DIM) continue;
        for (float &v : vec) v = v / norm;
        out[slots[n]] = std::move(vec);
    }
    return out;
}

std::vector<std::pair<Detection, std::vector<float>>> FaceModels::scrfdArcface(const cv::Mat &bgr, double minConf) const {
    std::vector<std::pair<Detection, std::vector<float>>> rows;
    if (bgr.empty()) return rows;
    const auto boxes = detect(bgr, minConf, false);
    std::vector<Kps> kps;
    for (const auto &b : boxes) kps.push_back(b.kps);
    const auto vecs = embed(bgr, kps);
    for (size_t i = 0; i < boxes.size(); ++i) {
        if (!vecs[i].empty()) rows.emplace_back(boxes[i], vecs[i]);
    }
    return rows;
}

}  // namespace fpk::faces
