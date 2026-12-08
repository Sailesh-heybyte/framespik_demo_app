// A picture held the way Pillow holds it, so Pillow's own resize code runs on it.
//
// The desktop measures sharpness, eyes and colour on pictures Pillow decoded and
// shrank. Those numbers only match if the pixels match, so every resize, reduce,
// thumbnail and transpose here is Pillow's (Resample.c / Reduce.c, vendored) and the
// Python-side steps of Image.resize / Image.thumbnail are copied line for line.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

#include "pil_bridge.h"

namespace fpk::img {

enum class Filter : int {
    Nearest = 0,   // IMAGING_TRANSFORM_NEAREST
    Box = 4,       // IMAGING_TRANSFORM_BOX
    Bilinear = 2,  // IMAGING_TRANSFORM_BILINEAR
    Hamming = 5,   // IMAGING_TRANSFORM_HAMMING
    Bicubic = 3,   // IMAGING_TRANSFORM_BICUBIC
    Lanczos = 1,   // IMAGING_TRANSFORM_LANCZOS
};

enum class Transpose { FlipLeftRight, FlipTopBottom, Rotate90, Rotate180, Rotate270, Transpose, Transverse };

enum class Mode : int { L = PIL_MODE_L, RGB = PIL_MODE_RGB, CMYK = PIL_MODE_CMYK };

using Box = std::array<double, 4>;

class PilImage {
public:
    PilImage() = default;
    PilImage(Mode mode, int width, int height);
    explicit PilImage(PilHandle adopted);
    PilImage(const PilImage &) = delete;
    PilImage &operator=(const PilImage &) = delete;
    PilImage(PilImage &&) noexcept = default;
    PilImage &operator=(PilImage &&) noexcept = default;

    static PilImage fromRgb(const uint8_t *rgb, int width, int height, int stride);
    static PilImage fromGray(const uint8_t *gray, int width, int height, int stride);

    bool empty() const { return !im_; }
    int width() const { return im_ ? pil_width(im_.get()) : 0; }
    int height() const { return im_ ? pil_height(im_.get()) : 0; }
    Mode mode() const { return static_cast<Mode>(pil_mode(im_.get())); }
    int pixelSize() const { return pil_pixelsize(im_.get()); }
    PilHandle raw() const { return im_.get(); }
    uint8_t *row(int y) const { return pil_row(im_.get(), y); }

    PilImage copy() const;
    // Packed RGB (3 bytes a pixel) or L (1 byte), the layout numpy.asarray gives.
    std::vector<uint8_t> packed() const;

    // Image.resize(size, resample, box, reducing_gap), Pillow 12.2.
    PilImage resize(int width, int height, Filter filter, std::optional<Box> box = std::nullopt,
                    std::optional<double> reducingGap = std::nullopt) const;
    // Image.reduce(factor, box)
    PilImage reduce(int factorX, int factorY, std::optional<std::array<int, 4>> box = std::nullopt) const;
    // Image.thumbnail(size, resample, reducing_gap=2.0) on a loaded picture (no draft).
    void thumbnail(int maxWidth, int maxHeight, Filter filter, std::optional<double> reducingGap = 2.0);
    PilImage transpose(Transpose op) const;
    // Image.crop((left, top, right, bottom)) inside the picture.
    PilImage crop(int left, int top, int right, int bottom) const;
    // Image.convert('L') from RGB: ITU-R 601-2 luma, Pillow's integer rounding.
    PilImage toGray() const;
    // Image.convert('RGB') from L.
    PilImage toRgb() const;

private:
    struct Deleter {
        void operator()(PilHandle im) const { pil_delete(im); }
    };
    std::unique_ptr<std::remove_pointer_t<PilHandle>, Deleter> im_;

    std::array<int, 4> safeBox(int width, int height, Filter filter, const Box &box) const;
};

}  // namespace fpk::img
