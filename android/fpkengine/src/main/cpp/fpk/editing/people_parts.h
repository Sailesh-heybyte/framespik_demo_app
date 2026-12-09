// People-parts model used by editing. Desktop scene_map.py (v5.0.3):
// MODEL_FILE line 33, manifest() 161, _people_sha 642, _accepted_payload 646,
// _candidate_paths 662, _find_model 711, _open 688, _load 614, _infer 576.
// The session is fpk::models::OrtSession. This file does not modify fpk/models.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// scene_map.py:29-34. inputMean / inputStd are Python floats. Applied to a float32
// tensor they stay float32 (NumPy 2): (pixel - 127.5) / 127.5, subtract then divide.
inline constexpr int modelEdge = 256;
inline constexpr double inputMean = 127.5;
inline constexpr double inputStd = 127.5;
inline constexpr const char *modelFile = "people-parts-256.onnx";
inline constexpr std::array<const char *, 6> parts = {"background", "hair", "body", "face", "clothes", "other"};

// models/manifest.json "peopleParts", the object manifest() returns under that key.
struct PeoplePartsManifest {
    std::string fileName;
    std::string sourceUrl;
    std::string sourceSha256;
    std::string sha256;
    std::string licence;
    int inputSize = 0;
    std::string inputLayout;
    std::string inputScaling;
    std::string inputScalingSource;
};

// scene_map.manifest (161). The v5.0.3 peopleParts object.
PeoplePartsManifest manifest();

// scene_map._people_sha (642).
std::string peopleSha();

// scene_map._accepted_payload (646). nullopt when the file cannot be read or the
// SHA-256 of the ONNX bytes is not peopleSha().
std::optional<std::vector<uint8_t>> acceptedPayload(const std::string &path);

// scene_map._candidate_paths (662), in that order, duplicates removed.
std::vector<std::string> candidatePaths();

// scene_map._find_model (711). The first candidate whose bytes match the manifest.
std::optional<std::string> findModel();

// scene_map._infer (576).
// `image` is the array _infer receives (RGB, as the caller stored it). uint8, float32,
// and float64 are resized with cv::INTER_AREA in that depth, then cast once to float32.
// `providers` nullptr is Python None. A pointer is the provider list, same order.
// nullopt is Python None: the model is missing, the checksum failed, or the run failed
// on CPU. The Mat is float32 H x W x classes, class axis last, after the same softmax.
std::optional<cv::Mat> infer(const cv::Mat &image, const std::vector<std::string> *providers = nullptr);

}  // namespace fpk::edit
