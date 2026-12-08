// The face models as the desktop runs them: InsightFace 0.7.3 (SCRFD, Landmark, ArcFaceONNX,
// face_align.norm_crop) driven by utility/embeddings/album_v3.py and utility/face_quality.py.
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "ort_session.h"

namespace fpk::faces {

using Kps = std::array<cv::Point2f, 5>;  // left eye, right eye, nose, left mouth, right mouth

struct Detection {
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0, score = 0;
    Kps kps{};
};

// cv2.dnn.blobFromImages(images, scale, size, (mean,)*3, swapRB=True) for same-size BGR images.
models::Tensor blobFromImages(const std::vector<cv::Mat> &bgr, double scale, double mean);

// utility/face_quality.py
bool bboxAspectOk(double bw, double bh, double maxAspect = 1.7);
bool faceTopologyOk(const Kps &kps);

// face_align.estimate_norm / norm_crop (arcface template, 112 or 128 based sizes).
cv::Matx23d estimateNorm(const Kps &kps, int imageSize);
cv::Mat normCrop(const cv::Mat &bgr, const Kps &kps, int imageSize);

class FaceModels {
public:
    // Paths to face-detect, face-identity and face-landmarks (.fpkm or .onnx). An empty
    // landmark path means no 106-point model, as on a desktop without it.
    FaceModels(const std::string &detectPath, const std::string &identityPath, const std::string &landmarkPath,
               int threads = 0);

    // album_v3._detect_faces_scrfd_raw: SCRFD at 640, then the album box filters.
    std::vector<Detection> detect(const cv::Mat &bgr, double minConf, bool keepProfile) const;
    // album_v3.face_landmarks_106 (nullopt when there is no landmark model).
    std::optional<std::vector<std::vector<cv::Point2f>>> landmarks106(const cv::Mat &bgr,
                                                                       const std::vector<Detection> &boxes) const;
    // ArcFace vectors (512, L2-normalised) for aligned crops; an empty vector where it failed.
    std::vector<std::vector<float>> embed(const cv::Mat &bgr, const std::vector<Kps> &kps) const;
    // album_v3.scrfd_arcface_faces: detections that also got an embedding.
    std::vector<std::pair<Detection, std::vector<float>>> scrfdArcface(const cv::Mat &bgr, double minConf) const;

    bool hasLandmarks() const { return landmark_ != nullptr; }

    // SCRFD.detect alone (no album filters), for checking against insightface.
    std::vector<Detection> scrfdRaw(const cv::Mat &bgr) const;

private:
    std::unique_ptr<models::OrtSession> detect_;
    std::unique_ptr<models::OrtSession> identity_;
    std::unique_ptr<models::OrtSession> landmark_;
    double identityMean_ = 127.5, identityStd_ = 127.5;
    double landmarkMean_ = 127.5, landmarkStd_ = 128.0;
    int identitySize_ = 112;
    int landmarkSize_ = 192;
    int landmarkCount_ = 106;
};

}  // namespace fpk::faces
