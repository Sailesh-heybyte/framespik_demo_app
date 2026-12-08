// ONNX Runtime through its C API, loaded at run time.
//
// On the phone the app already ships ONNX Runtime 1.22 (onnxruntime-android) for the face
// scan; this uses that same libonnxruntime.so instead of bundling a second copy. Sessions
// use ORT's default options, as the desktop's model_store.session_from_bytes does on CPU.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fpk::models {

struct Tensor {
    std::vector<int64_t> shape;
    std::vector<float> data;
};

// SessionOptions the desktop sets on some models (the scene embedding turns the arena off).
struct SessionSettings {
    int intraThreads = 0;   // 0 = ORT's default
    int graphLevel = -1;    // GraphOptimizationLevel: 0 off, 1 basic, 2 extended, 99 all; -1 = ORT's default
    bool cpuMemArena = true;
    bool memPattern = true;
};

class OrtSession {
public:
    // Opens a session from ONNX bytes. intraThreads 0 = ORT's default.
    OrtSession(const std::vector<uint8_t> &onnx, int intraThreads = 0);
    OrtSession(const std::vector<uint8_t> &onnx, const SessionSettings &settings);
    ~OrtSession();
    OrtSession(const OrtSession &) = delete;
    OrtSession &operator=(const OrtSession &) = delete;

    const std::vector<std::string> &inputNames() const { return inputs_; }
    const std::vector<std::string> &outputNames() const { return outputs_; }
    // Declared shape of an input or output; -1 for a dynamic dimension.
    std::vector<int64_t> inputShape(size_t index) const;
    std::vector<int64_t> outputShape(size_t index) const;

    // One float32 input in, every output back (float32).
    std::vector<Tensor> run(const Tensor &input) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<std::string> inputs_;
    std::vector<std::string> outputs_;
};

// Where libonnxruntime is: "libonnxruntime.so" on the phone; FPK_ORT_LIB overrides it.
void setOrtLibrary(const std::string &path);

}  // namespace fpk::models
