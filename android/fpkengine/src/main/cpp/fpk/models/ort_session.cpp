#include "ort_session.h"

#include <dlfcn.h>

#include <cstdlib>
#include <mutex>
#include <stdexcept>

#include "onnxruntime_c_api.h"

namespace fpk::models {

namespace {

std::string g_library = "libonnxruntime.so";
std::mutex g_mutex;

const OrtApi *api() {
    static const OrtApi *loaded = [] {
        std::lock_guard<std::mutex> lock(g_mutex);
        const char *env = std::getenv("FPK_ORT_LIB");
        const std::string path = env && *env ? env : g_library;
        void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (!handle) throw std::runtime_error(std::string("cannot load ONNX Runtime: ") + dlerror());
        using GetBase = const OrtApiBase *(*)();
        auto getBase = reinterpret_cast<GetBase>(dlsym(handle, "OrtGetApiBase"));
        if (!getBase) throw std::runtime_error("ONNX Runtime has no OrtGetApiBase");
        const OrtApi *found = getBase()->GetApi(ORT_API_VERSION);
        if (!found) throw std::runtime_error("ONNX Runtime does not offer C API version 22");
        return found;
    }();
    return loaded;
}

void check(OrtStatus *status) {
    if (!status) return;
    const std::string message = api()->GetErrorMessage(status);
    api()->ReleaseStatus(status);
    throw std::runtime_error("ONNX Runtime: " + message);
}

OrtEnv *environment() {
    static OrtEnv *env = [] {
        OrtEnv *created = nullptr;
        check(api()->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "fpkengine", &created));
        return created;
    }();
    return env;
}

std::vector<int64_t> shapeOf(const OrtTypeInfo *info) {
    const OrtTensorTypeAndShapeInfo *tensor = nullptr;
    check(api()->CastTypeInfoToTensorInfo(info, &tensor));
    size_t count = 0;
    check(api()->GetDimensionsCount(tensor, &count));
    std::vector<int64_t> dims(count);
    check(api()->GetDimensions(tensor, dims.data(), count));
    return dims;
}

}  // namespace

void setOrtLibrary(const std::string &path) { g_library = path; }

struct OrtSession::Impl {
    ::OrtSession *session = nullptr;
};

OrtSession::OrtSession(const std::vector<uint8_t> &onnx, int intraThreads)
    : OrtSession(onnx, SessionSettings{intraThreads}) {}

OrtSession::OrtSession(const std::vector<uint8_t> &onnx, const SessionSettings &settings) : impl_(new Impl) {
    OrtSessionOptions *options = nullptr;
    check(api()->CreateSessionOptions(&options));
    if (settings.intraThreads > 0) check(api()->SetIntraOpNumThreads(options, settings.intraThreads));
    if (settings.graphLevel >= 0)
        check(api()->SetSessionGraphOptimizationLevel(options, static_cast<GraphOptimizationLevel>(settings.graphLevel)));
    if (!settings.cpuMemArena) check(api()->DisableCpuMemArena(options));
    if (!settings.memPattern) check(api()->DisableMemPattern(options));
    OrtStatus *status = api()->CreateSessionFromArray(environment(), onnx.data(), onnx.size(), options, &impl_->session);
    api()->ReleaseSessionOptions(options);
    check(status);
    OrtAllocator *allocator = nullptr;
    check(api()->GetAllocatorWithDefaultOptions(&allocator));
    size_t count = 0;
    check(api()->SessionGetInputCount(impl_->session, &count));
    for (size_t i = 0; i < count; ++i) {
        char *name = nullptr;
        check(api()->SessionGetInputName(impl_->session, i, allocator, &name));
        inputs_.emplace_back(name);
        check(api()->AllocatorFree(allocator, name));
    }
    check(api()->SessionGetOutputCount(impl_->session, &count));
    for (size_t i = 0; i < count; ++i) {
        char *name = nullptr;
        check(api()->SessionGetOutputName(impl_->session, i, allocator, &name));
        outputs_.emplace_back(name);
        check(api()->AllocatorFree(allocator, name));
    }
}

OrtSession::~OrtSession() {
    if (impl_ && impl_->session) api()->ReleaseSession(impl_->session);
}

std::vector<int64_t> OrtSession::inputShape(size_t index) const {
    OrtTypeInfo *info = nullptr;
    check(api()->SessionGetInputTypeInfo(impl_->session, index, &info));
    auto dims = shapeOf(info);
    api()->ReleaseTypeInfo(info);
    return dims;
}

std::vector<int64_t> OrtSession::outputShape(size_t index) const {
    OrtTypeInfo *info = nullptr;
    check(api()->SessionGetOutputTypeInfo(impl_->session, index, &info));
    auto dims = shapeOf(info);
    api()->ReleaseTypeInfo(info);
    return dims;
}

std::vector<Tensor> OrtSession::run(const Tensor &input) const {
    OrtMemoryInfo *memory = nullptr;
    check(api()->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
    OrtValue *value = nullptr;
    OrtStatus *status = api()->CreateTensorWithDataAsOrtValue(
        memory, const_cast<float *>(input.data.data()), input.data.size() * sizeof(float), input.shape.data(),
        input.shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &value);
    api()->ReleaseMemoryInfo(memory);
    check(status);
    std::vector<const char *> inNames = {inputs_[0].c_str()};
    std::vector<const char *> outNames;
    for (const auto &name : outputs_) outNames.push_back(name.c_str());
    std::vector<OrtValue *> results(outputs_.size(), nullptr);
    status = api()->Run(impl_->session, nullptr, inNames.data(), &value, 1, outNames.data(), outNames.size(), results.data());
    api()->ReleaseValue(value);
    check(status);
    std::vector<Tensor> out;
    for (OrtValue *result : results) {
        OrtTensorTypeAndShapeInfo *info = nullptr;
        check(api()->GetTensorTypeAndShape(result, &info));
        size_t count = 0;
        check(api()->GetDimensionsCount(info, &count));
        Tensor tensor;
        tensor.shape.resize(count);
        check(api()->GetDimensions(info, tensor.shape.data(), count));
        size_t elements = 0;
        check(api()->GetTensorShapeElementCount(info, &elements));
        api()->ReleaseTensorTypeAndShapeInfo(info);
        float *data = nullptr;
        check(api()->GetTensorMutableData(result, reinterpret_cast<void **>(&data)));
        tensor.data.assign(data, data + elements);
        api()->ReleaseValue(result);
        out.push_back(std::move(tensor));
    }
    return out;
}

}  // namespace fpk::models
