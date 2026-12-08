// cullGrade/imaging/embed.py: the DINOv2 scene embedding, without the model run itself.
//
// The model runs through ONNX Runtime on the phone (ModelRunner, Android side). Everything
// before it (the input tensor) and after it (CLS + mean patch, each L2-normalised) is here,
// so both halves can be checked against the desktop bit for bit.
#pragma once

#include <utility>
#include <vector>

#include "pil_image.h"

namespace fpk::img {

constexpr int EMBED_PATCH = 14;
constexpr int EMBED_SHORT_EDGE = 224;
constexpr int EMBED_LONG_EDGE = 336;
constexpr int EMBED_DIM = 768;

// embed_dim(): CLS token plus mean-pooled patch tokens.
constexpr int embedDim() { return EMBED_DIM * 2; }

// target_size(width, height) → (width, height)
std::pair<int, int> embedTargetSize(int width, int height);

// preprocess(rgb): a 3 x H x W float32 tensor (channel first), ImageNet-normalised.
std::vector<float> embedPreprocess(const PilImage &rgb, int &outWidth, int &outHeight);

// embed_batch's tail: last_hidden_state [batch, tokens, 768] → [batch, 1536].
std::vector<float> embedFromHidden(const std::vector<float> &hidden, int batch, int tokens);

// cosine(left, right) of two embeddings.
float embedCosine(const std::vector<float> &left, const std::vector<float> &right);

}  // namespace fpk::img
