#include "people_parts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <utility>

#include <opencv2/imgproc.hpp>

#include "fpkm.h"
#include "measure.h"
#include "npy.h"
#include "ort_session.h"

namespace fpk::edit {

namespace {

constexpr std::uintmax_t kMinBytes = 1000000;
const char *kPackedName = "people-parts.fpkm";

struct PeopleSession {
    explicit PeopleSession(std::vector<uint8_t> onnx) : session(std::make_unique<fpk::models::OrtSession>(onnx)) {}
    std::unique_ptr<fpk::models::OrtSession> session;
};

struct Cache {
    std::mutex lock;
    std::unique_ptr<PeopleSession> session;
    bool failed = false;
};

Cache &cache() {
    static Cache state;
    return state;
}

std::string envTrim(const char *name) {
    const char *raw = std::getenv(name);
    if (raw == nullptr) return {};
    std::string text(raw);
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

std::string lowerCopy(std::string text) {
    for (char &ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

std::filesystem::path pathHome() {
#if defined(_WIN32)
    if (const std::string user = envTrim("USERPROFILE"); !user.empty()) return std::filesystem::path(user);
#endif
    if (const std::string home = envTrim("HOME"); !home.empty()) return std::filesystem::path(home);
    throw std::runtime_error("people_parts::candidatePaths home directory");
}

// pathlib.Path.expanduser for "~" and "~/...". "~user" is not the form these env vars use.
std::filesystem::path expandUser(const std::string &text) {
    if (text.empty() || text[0] != '~') return std::filesystem::path(text);
    if (text.size() > 1 && text[1] != '/' && text[1] != '\\') {
        throw std::runtime_error("NOT-PORTED: ~user in a people-parts model path");
    }
    const std::filesystem::path home = pathHome();
    if (text.size() == 1) return home;
    return home / text.substr(2);
}

bool isFile(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

bool usable(const std::filesystem::path &path, std::uintmax_t minBytes) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error) return false;
    const auto size = std::filesystem::file_size(path, error);
    if (error) return false;
    return size >= minBytes;
}

// utility/paths/app_data.py framespik_os_user_data_dir (24).
std::filesystem::path userDataDir() {
#if defined(_WIN32)
    const std::string roaming = envTrim("APPDATA");
    const std::filesystem::path root = roaming.empty() ? pathHome() / "AppData" / "Roaming" / "framespik"
                                                       : std::filesystem::path(roaming) / "framespik";
#elif defined(__APPLE__)
    const std::filesystem::path root = pathHome() / "Library" / "Application Support" / "framespik";
#else
    const std::string xdg = envTrim("XDG_CONFIG_HOME");
    const std::filesystem::path root = xdg.empty() ? pathHome() / ".config" / "framespik" : std::filesystem::path(xdg) / "framespik";
#endif
    return root / "django";
}

// utility/model_store.py fetched_dir (197).
std::filesystem::path fetchedDir() {
    const std::string raw = envTrim("FRAMESPIK_WORKSPACE_DATA_DIR");
    if (!raw.empty()) return expandUser(raw) / "models";
    return userDataDir() / "models";
}

// utility/model_store.py store_dirs (207).
// sys.frozen is false for this engine, so park_dir() is None.
// The two development folders (resources/django/ml_models and
// utility/insightface_bundle/models) are paths next to model_store.py. This engine
// has no Django source root, so those two directories are not searched.
std::vector<std::filesystem::path> storeDirs() {
    std::vector<std::filesystem::path> dirs;
    const std::string modelsDir = envTrim("FPK_MODELS_DIR");
    if (!modelsDir.empty()) dirs.push_back(expandUser(modelsDir));
    dirs.push_back(fetchedDir());
    return dirs;
}

// utility/model_store.py legacy_dirs (221), without the frozen park and without the
// development folders described on storeDirs().
std::vector<std::filesystem::path> legacyDirs() {
    std::vector<std::filesystem::path> dirs;
    const std::string insight = envTrim("INSIGHTFACE_ROOT");
    if (!insight.empty()) dirs.push_back(expandUser(insight) / "models" / "buffalo_l");
    const std::string cull = envTrim("CULL_MODELS_DIR");
    if (!cull.empty()) dirs.push_back(expandUser(cull));
    dirs.push_back(pathHome() / ".insightface" / "models" / "buffalo_l");
    return dirs;
}

// utility/model_store.py find_model (250) for PEOPLE_PARTS (63).
// Size check only. The checksum is scene_map._find_model.
std::optional<std::string> modelStoreFind() {
    const std::string legacyName(modelFile);
    for (const auto &folder : storeDirs()) {
        const auto path = folder / kPackedName;
        if (usable(path, kMinBytes)) return path.string();
    }
    for (const auto &folder : storeDirs()) {
        const auto path = folder / legacyName;
        if (usable(path, kMinBytes)) return path.string();
    }
    for (const auto &folder : legacyDirs()) {
        const auto path = folder / legacyName;
        if (usable(path, kMinBytes)) return path.string();
    }
    return std::nullopt;
}

void uniquePush(std::vector<std::string> &paths, const std::string &path) {
    if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
}

// imaging/gpu.py pick_onnx_providers (13) -> insightface_buffalo_l.pick_onnx_execution_providers (137).
// fpk::models::OrtSession has no DirectML and no CUDA execution provider, so the branches
// that ask for those names are the desktop's "provider missing, use CPU" branch.
// An explicit CULL_ORT_EP / V3_ORT_EP of dml or cuda is refused: that request is for a GPU
// session this OrtSession cannot open, and returning CPU instead would change the map.
std::vector<std::string> pickOnnxProviders() {
    std::string mode = envTrim("CULL_ORT_EP");
    if (mode.empty()) mode = envTrim("V3_ORT_EP");
    if (mode.empty()) mode = "auto";
    mode = lowerCopy(std::move(mode));
    if (mode == "dml" || mode == "cuda") {
        throw std::runtime_error("NOT-PORTED: pick_onnx_execution_providers mode " + mode +
                                 " (fpk::models::OrtSession has no DmlExecutionProvider or CUDAExecutionProvider)");
    }
    return {"CPUExecutionProvider"};
}

bool cpuProviders(const std::vector<std::string> &providers) {
    return providers.size() == 1 && providers[0] == "CPUExecutionProvider";
}

// scene_map._open (688). A provider list other than ['CPUExecutionProvider'] is not opened.
std::unique_ptr<PeopleSession> openSession(const std::vector<std::string> &providers) {
    if (providers.empty()) return nullptr;
    if (!cpuProviders(providers)) {
        throw std::runtime_error(
            "NOT-PORTED: scene_map._open providers are not ['CPUExecutionProvider'] "
            "(fpk::models::OrtSession has no execution-provider argument)");
    }
    const std::optional<std::string> path = findModel();
    if (!path) return nullptr;
    std::optional<std::vector<uint8_t>> payload = acceptedPayload(*path);
    if (!payload) return nullptr;
    // A .onnx file is InferenceSession(path) on the desktop. A packed file is
    // InferenceSession(payload). OrtSession only accepts bytes. readModelBytes of a
    // plain file is the file itself, which is the payload already checked above.
    try {
        return std::make_unique<PeopleSession>(std::move(*payload));
    } catch (const std::exception &) {
        return nullptr;
    }
}

// scene_map._load (614). providers nullopt is Python None (the cached session).
PeopleSession *loadSession(const std::vector<std::string> *providers, std::unique_ptr<PeopleSession> &owned) {
    if (providers != nullptr) {
        owned = openSession(*providers);
        return owned.get();
    }
    Cache &state = cache();
    if (state.session || state.failed) return state.session.get();
    std::lock_guard<std::mutex> guard(state.lock);
    if (state.session || state.failed) return state.session.get();
    const std::vector<std::string> chosen = pickOnnxProviders();
    std::unique_ptr<PeopleSession> opened = openSession(chosen);
    if (!opened && !cpuProviders(chosen)) opened = openSession({"CPUExecutionProvider"});
    if (!opened) {
        state.failed = true;
        return nullptr;
    }
    state.session = std::move(opened);
    return state.session.get();
}

// scene_map._on_cpu (557). Every session opened here is CPUExecutionProvider.
bool onCpu(const PeopleSession &) { return true; }

// scene_map._drop_session (564). gc.collect() is the unique_ptr release.
void dropSession(PeopleSession *session) {
    Cache &state = cache();
    if (state.session.get() == session) state.session.reset();
}

// scene_map._scores (552). First input name, first output, same as session.run(...)[0].
fpk::models::Tensor scores(const PeopleSession &session, const fpk::models::Tensor &tensor) {
    std::vector<fpk::models::Tensor> outputs = session.session->run(tensor);
    if (outputs.empty()) throw std::runtime_error("people_parts::scores");
    return std::move(outputs[0]);
}

// (astype float32 - 127.5) / 127.5, both operations in float32.
fpk::models::Tensor inputTensor(const cv::Mat &image) {
    if (image.empty()) throw std::runtime_error("people_parts::infer empty image");
    const int depth = image.depth();
    if (depth != CV_8U && depth != CV_32F && depth != CV_64F) {
        throw std::runtime_error("NOT-PORTED: scene_map._infer image depth is not uint8, float32, or float64");
    }
    cv::Mat small;
    cv::resize(image, small, cv::Size(modelEdge, modelEdge), 0, 0, cv::INTER_AREA);
    const int channels = small.channels();
    const int height = small.rows;
    const int width = small.cols;
    if (channels < 1 || height < 1 || width < 1) throw std::runtime_error("people_parts::infer empty resize");
    fpk::models::Tensor tensor;
    tensor.shape = {1, height, width, channels};
    tensor.data.resize(static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * static_cast<std::size_t>(channels));
    const float mean = static_cast<float>(inputMean);
    const float stdv = static_cast<float>(inputStd);
    std::size_t index = 0;
    for (int y = 0; y < height; ++y) {
        const int count = width * channels;
        if (small.depth() == CV_8U) {
            const auto *row = small.ptr<std::uint8_t>(y);
            for (int x = 0; x < count; ++x) tensor.data[index++] = (static_cast<float>(row[x]) - mean) / stdv;
        } else if (small.depth() == CV_32F) {
            const auto *row = small.ptr<float>(y);
            for (int x = 0; x < count; ++x) tensor.data[index++] = (row[x] - mean) / stdv;
        } else {
            const auto *row = small.ptr<double>(y);
            for (int x = 0; x < count; ++x) {
                const float value = static_cast<float>(row[x]);
                tensor.data[index++] = (value - mean) / stdv;
            }
        }
    }
    return tensor;
}

// raw[0], moveaxis when axis 0 is 6, then softmax on axis 2 in float32.
// np.exp is std::exp of a float. The sum of the class axis is numpy's pairwise sum.
cv::Mat probabilities(const fpk::models::Tensor &raw) {
    if (raw.shape.size() < 2) throw std::runtime_error("people_parts::infer output rank");
    std::size_t batch = 1;
    for (std::size_t axis = 1; axis < raw.shape.size(); ++axis) {
        if (raw.shape[axis] < 0) throw std::runtime_error("people_parts::infer dynamic output shape");
        batch *= static_cast<std::size_t>(raw.shape[axis]);
    }
    if (raw.shape[0] < 1 || raw.data.size() < batch) throw std::runtime_error("people_parts::infer output size");
    std::vector<std::int64_t> dims(raw.shape.begin() + 1, raw.shape.end());
    if (dims.size() != 3) throw std::runtime_error("people_parts::infer scores are not 3D");
    const bool channelsFirst = dims[0] == 6;
    int height = 0;
    int width = 0;
    int classes = 0;
    if (channelsFirst) {
        classes = static_cast<int>(dims[0]);
        height = static_cast<int>(dims[1]);
        width = static_cast<int>(dims[2]);
    } else {
        height = static_cast<int>(dims[0]);
        width = static_cast<int>(dims[1]);
        classes = static_cast<int>(dims[2]);
    }
    if (height < 1 || width < 1 || classes < 1) throw std::runtime_error("people_parts::infer output extent");
    const float *batchData = raw.data.data();
    cv::Mat out(height, width, CV_MAKETYPE(CV_32F, classes));
    std::vector<float> values(static_cast<std::size_t>(classes));
    std::vector<float> exponents(static_cast<std::size_t>(classes));
    for (int y = 0; y < height; ++y) {
        auto *row = out.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < classes; ++c) {
                std::size_t at = 0;
                if (channelsFirst) {
                    at = (static_cast<std::size_t>(c) * static_cast<std::size_t>(height) + static_cast<std::size_t>(y)) *
                             static_cast<std::size_t>(width) +
                         static_cast<std::size_t>(x);
                } else {
                    at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) *
                             static_cast<std::size_t>(classes) +
                         static_cast<std::size_t>(c);
                }
                if (at >= batch) throw std::runtime_error("people_parts::infer output index");
                values[static_cast<std::size_t>(c)] = batchData[at];
            }
            float maxScore = values[0];
            for (int c = 1; c < classes; ++c)
                if (values[static_cast<std::size_t>(c)] > maxScore) maxScore = values[static_cast<std::size_t>(c)];
            for (int c = 0; c < classes; ++c) {
                const float shifted = values[static_cast<std::size_t>(c)] - maxScore;
                exponents[static_cast<std::size_t>(c)] = std::exp(shifted);
            }
            const float sum = fpk::npy::pairwiseF32(exponents.data(), exponents.size());
            float *pixel = row + static_cast<std::size_t>(x) * static_cast<std::size_t>(classes);
            for (int c = 0; c < classes; ++c) pixel[c] = exponents[static_cast<std::size_t>(c)] / sum;
        }
    }
    return out;
}

}  // namespace

PeoplePartsManifest manifest() {
    // models/manifest.json peopleParts, desktop v5.0.3. The phone has no copy of that file
    // beside scene_map.py, so the object json.loads returns is these strings.
    PeoplePartsManifest row;
    row.fileName = "people-parts-256.onnx";
    row.sourceUrl =
        "https://storage.googleapis.com/mediapipe-models/image_segmenter/selfie_multiclass_256x256/float32/latest/"
        "selfie_multiclass_256x256.tflite";
    row.sourceSha256 = "c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0";
    row.sha256 = "64ba8ecac03f4fbe06af2224c24bffe1e940405aa0a10db1ce54e37d05e0e670";
    row.licence = "Apache-2.0";
    row.inputSize = 256;
    row.inputLayout = "NHWC RGB";
    row.inputScaling = "(pixel - 127.5) / 127.5";
    row.inputScalingSource =
        "TFLITE_METADATA on the official float32 file, input tensor image, process unit NormalizationOptions mean "
        "[127.5] and std [127.5]. The metadata schema defines the formula as (x - mean) / std, which maps 0..255 "
        "onto -1..1.";
    return row;
}

std::string peopleSha() { return manifest().sha256; }

std::optional<std::vector<uint8_t>> acceptedPayload(const std::string &path) {
    std::vector<uint8_t> payload;
    try {
        payload = fpk::models::readModelBytes(path);
    } catch (const std::exception &) {
        return std::nullopt;
    }
    if (fpk::img::sha256Hex(payload) != peopleSha()) return std::nullopt;
    return payload;
}

std::vector<std::string> candidatePaths() {
    std::vector<std::string> paths;
    const std::string peopleModel = envTrim("FPK_PEOPLE_MODEL");
    if (!peopleModel.empty()) {
        const std::filesystem::path asPath(peopleModel);
        // str(Path) on Windows uses the native separator. path.string() does the same.
        if (isFile(asPath)) uniquePush(paths, asPath.string());
    }
    if (const std::optional<std::string> found = modelStoreFind()) uniquePush(paths, *found);
    for (const auto &folder : storeDirs()) {
        const auto legacy = folder / modelFile;
        if (isFile(legacy)) uniquePush(paths, legacy.string());
    }
    return paths;
}

std::optional<std::string> findModel() {
    for (const auto &path : candidatePaths()) {
        if (acceptedPayload(path)) return path;
    }
    return std::nullopt;
}

std::optional<cv::Mat> infer(const cv::Mat &image, const std::vector<std::string> *providers) {
    std::unique_ptr<PeopleSession> owned;
    PeopleSession *session = loadSession(providers, owned);
    if (session == nullptr) return std::nullopt;
    const fpk::models::Tensor tensor = inputTensor(image);
    fpk::models::Tensor raw;
    try {
        raw = scores(*session, tensor);
    } catch (const std::exception &) {
        // scene_map.py:585. On CPU a failed run is None. A GPU session is dropped and retried
        // on CPU. Sessions opened here are CPU, so onCpu is true and the retry is not taken.
        if (onCpu(*session)) return std::nullopt;
        PeopleSession *failed = session;
        session = nullptr;
        if (cache().session.get() == failed) dropSession(failed);
        owned.reset();
        owned = openSession({"CPUExecutionProvider"});
        if (!owned) return std::nullopt;
        if (providers == nullptr) {
            cache().session = std::move(owned);
            cache().failed = false;
            session = cache().session.get();
        } else {
            session = owned.get();
        }
        try {
            raw = scores(*session, tensor);
        } catch (const std::exception &) {
            return std::nullopt;
        }
    }
    return probabilities(raw);
}

}  // namespace fpk::edit
