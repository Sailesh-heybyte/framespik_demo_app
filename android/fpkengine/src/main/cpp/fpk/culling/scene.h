// cullGrade/imaging/embed.py load_session + embed_images, and analyze._embed_pending's use of
// them: every analysed frame's embed thumb becomes its embedVec (DINOv2, 1536 floats).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "frame_record.h"
#include "ort_session.h"

namespace fpk::cull {

class SceneEmbedder {
public:
    // scene-embed.fpkm. CPU: ORT_ENABLE_ALL first, ORT_ENABLE_EXTENDED when that fails to load
    // (it does for this DINOv2 export), arena and memory pattern off, as the desktop does.
    explicit SceneEmbedder(const std::string &modelPath, int intraThreads = 0);

    // embed_images(images, batch_size=8): one 1536-float vector per packed RGB image.
    std::vector<std::vector<float>> embedImages(const std::vector<const uint8_t *> &rgb,
                                                const std::vector<std::pair<int, int>> &sizes,
                                                int batchSize = 8) const;

    // _embed_pending: frames with a thumb and no embedVec, in chunks of 32. Thumbs are freed.
    void embedPending(std::vector<FrameRecord *> &frames) const;

private:
    std::unique_ptr<models::OrtSession> session_;
};

}  // namespace fpk::cull
