#include "scene.h"

#include <algorithm>
#include <map>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

#include "embed.h"
#include "fpkm.h"

namespace fpk::cull {

SceneEmbedder::SceneEmbedder(const std::string &modelPath, int intraThreads) {
    const auto onnx = models::readModelBytes(modelPath);
    models::SessionSettings settings;
    settings.intraThreads = intraThreads;
    settings.cpuMemArena = false;
    settings.memPattern = false;
    settings.graphLevel = 99;  // ORT_ENABLE_ALL
    try {
        session_ = std::make_unique<models::OrtSession>(onnx, settings);
    } catch (const std::exception &) {
        // onnxruntime's layer-norm fusion fails to initialise this export on CPU.
        settings.graphLevel = 2;  // ORT_ENABLE_EXTENDED
        session_ = std::make_unique<models::OrtSession>(onnx, settings);
    }
}

std::vector<std::vector<float>> SceneEmbedder::embedImages(const std::vector<const uint8_t *> &rgb,
                                                           const std::vector<std::pair<int, int>> &sizes,
                                                           int batchSize) const {
    const size_t count = rgb.size();
    std::vector<std::vector<float>> out(count, std::vector<float>(img::embedDim(), 0.0f));
    std::vector<std::vector<float>> tensors(count);
    std::vector<std::pair<int, int>> shapes(count);
    // by_shape keeps first-seen order (a Python dict).
    std::vector<std::pair<std::pair<int, int>, std::vector<size_t>>> byShape;
    for (size_t i = 0; i < count; ++i) {
        const img::PilImage image = img::PilImage::fromRgb(rgb[i], sizes[i].first, sizes[i].second, sizes[i].first * 3);
        int w = 0, h = 0;
        tensors[i] = img::embedPreprocess(image, w, h);
        shapes[i] = {h, w};
        auto found = std::find_if(byShape.begin(), byShape.end(), [&](const auto &e) { return e.first == shapes[i]; });
        if (found == byShape.end()) {
            byShape.push_back({shapes[i], {i}});
        } else {
            found->second.push_back(i);
        }
    }
    for (const auto &[shape, indexes] : byShape) {
        const auto [h, w] = shape;
        const size_t plane = static_cast<size_t>(3) * h * w;
        for (size_t start = 0; start < indexes.size(); start += batchSize) {
            const size_t n = std::min<size_t>(batchSize, indexes.size() - start);
            models::Tensor batch;
            batch.shape = {static_cast<int64_t>(n), 3, h, w};
            batch.data.reserve(n * plane);
            for (size_t k = 0; k < n; ++k) {
                const auto &t = tensors[indexes[start + k]];
                batch.data.insert(batch.data.end(), t.begin(), t.end());
            }
            const auto results = session_->run(batch);
            const models::Tensor *hidden = &results[0];
            for (size_t r = 0; r < results.size(); ++r)
                if (session_->outputNames()[r] == "last_hidden_state") hidden = &results[r];
            const int tokens = static_cast<int>(hidden->shape[1]);
            const auto vectors = img::embedFromHidden(hidden->data, static_cast<int>(n), tokens);
            for (size_t k = 0; k < n; ++k)
                out[indexes[start + k]].assign(vectors.begin() + k * img::embedDim(),
                                               vectors.begin() + (k + 1) * img::embedDim());
        }
    }
    return out;
}

void SceneEmbedder::embedPending(std::vector<FrameRecord *> &frames) const {
    std::vector<FrameRecord *> withThumbs;
    for (FrameRecord *f : frames)
        if (f->embedVec.empty() && !f->embedThumb.empty()) withThumbs.push_back(f);
    constexpr size_t chunk = 32;
    for (size_t start = 0; start < withThumbs.size(); start += chunk) {
        const size_t n = std::min(chunk, withThumbs.size() - start);
        std::vector<const uint8_t *> pixels;
        std::vector<std::pair<int, int>> sizes;
        for (size_t k = 0; k < n; ++k) {
            pixels.push_back(withThumbs[start + k]->embedThumb.data());
            sizes.push_back({withThumbs[start + k]->embedThumbW, withThumbs[start + k]->embedThumbH});
        }
        std::vector<std::vector<float>> vectors;
        try {
            vectors = embedImages(pixels, sizes, 8);
        } catch (const std::exception &) {
            return;  // the desktop prints and stops embedding; frames keep an empty embedVec
        }
        for (size_t k = 0; k < n; ++k) {
            FrameRecord *f = withThumbs[start + k];
            f->embedVec.assign(vectors[k].begin(), vectors[k].end());
        }
    }
    // The thumbs' only use is done.
    for (FrameRecord *f : frames) {
        f->embedThumb.clear();
        f->embedThumb.shrink_to_fit();
    }
}

}  // namespace fpk::cull
