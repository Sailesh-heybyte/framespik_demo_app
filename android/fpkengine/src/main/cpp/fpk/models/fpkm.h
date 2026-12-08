// Model files: the desktop's .fpkm (utility/model_store.py) or a plain .onnx.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fpk::models {

// The model's ONNX bytes. A .fpkm is a 16-byte header ("FPKM", version, kind, length)
// then the ONNX bytes XOR a SHA-256 key stream (seed "framespik.model-file.v1", 4096 bytes).
// Anything else is read as plain ONNX. Throws when the file is missing or truncated.
std::vector<uint8_t> readModelBytes(const std::string &path);

// The names of the graph's first `count` nodes, read straight from the ONNX protobuf.
std::vector<std::string> firstNodeNames(const std::vector<uint8_t> &model, size_t count);

// Input mean and std the way InsightFace's ArcFaceONNX (otherStd 127.5) and Landmark
// (otherStd 128, bnData true) choose them from the first 8 graph nodes: a model that
// subtracts and multiplies itself gets (0, 1), else (127.5, otherStd).
std::pair<double, double> insightfaceMeanStd(const std::vector<uint8_t> &model, double otherStd, bool bnData);

}  // namespace fpk::models
