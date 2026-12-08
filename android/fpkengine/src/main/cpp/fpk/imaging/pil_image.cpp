#include "pil_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace fpk::img {

namespace {

// Image._filters_support
double filterSupport(Filter filter) {
    switch (filter) {
        case Filter::Box: return 0.5;
        case Filter::Bilinear: return 1.0;
        case Filter::Hamming: return 1.0;
        case Filter::Bicubic: return 2.0;
        case Filter::Lanczos: return 3.0;
        default: return 0.0;
    }
}

PilHandle cropRaw(PilHandle in, int left, int top, int right, int bottom) {
    return pil_crop(in, left, top, right, bottom);
}

}  // namespace

PilImage::PilImage(Mode mode, int width, int height) : im_(pil_new(static_cast<int>(mode), width, height)) {
    if (!im_) {
        throw std::runtime_error("image allocation failed");
    }
}

PilImage::PilImage(PilHandle adopted) : im_(adopted) {
    if (!im_) {
        throw std::runtime_error("image operation failed");
    }
}

PilImage PilImage::fromRgb(const uint8_t *rgb, int width, int height, int stride) {
    PilImage out(Mode::RGB, width, height);
    for (int y = 0; y < height; ++y) {
        const uint8_t *src = rgb + static_cast<size_t>(y) * stride;
        uint8_t *dst = out.row(y);
        for (int x = 0; x < width; ++x) {
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            dst[3] = 255;  // Pillow's RGB unpackers pad with 255
            src += 3;
            dst += 4;
        }
    }
    return out;
}

PilImage PilImage::fromGray(const uint8_t *gray, int width, int height, int stride) {
    PilImage out(Mode::L, width, height);
    for (int y = 0; y < height; ++y) {
        std::memcpy(out.row(y), gray + static_cast<size_t>(y) * stride, static_cast<size_t>(width));
    }
    return out;
}

PilImage PilImage::copy() const {
    return PilImage(pil_copy(im_.get()));
}

std::vector<uint8_t> PilImage::packed() const {
    const int w = width();
    const int h = height();
    if (mode() == Mode::L) {
        std::vector<uint8_t> out(static_cast<size_t>(w) * h);
        for (int y = 0; y < h; ++y) {
            std::memcpy(out.data() + static_cast<size_t>(y) * w, row(y), static_cast<size_t>(w));
        }
        return out;
    }
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 3);
    uint8_t *dst = out.data();
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = row(y);
        for (int x = 0; x < w; ++x) {
            *dst++ = src[0];
            *dst++ = src[1];
            *dst++ = src[2];
            src += 4;
        }
    }
    return out;
}

std::array<int, 4> PilImage::safeBox(int width, int height, Filter filter, const Box &box) const {
    // Image._get_safe_box
    const double support = filterSupport(filter) - 0.5;
    const double scaleX = (box[2] - box[0]) / width;
    const double scaleY = (box[3] - box[1]) / height;
    const double supportX = support * scaleX;
    const double supportY = support * scaleY;
    return {
        std::max(0, static_cast<int>(box[0] - supportX)),
        std::max(0, static_cast<int>(box[1] - supportY)),
        std::min(this->width(), static_cast<int>(std::ceil(box[2] + supportX))),
        std::min(this->height(), static_cast<int>(std::ceil(box[3] + supportY))),
    };
}

namespace {

// _imaging.c _resize: the box goes to C as float32.
PilHandle resizeRaw(PilHandle in, int width, int height, Filter filter, const Box &boxd) {
    float box[4] = {static_cast<float>(boxd[0]), static_cast<float>(boxd[1]), static_cast<float>(boxd[2]),
                    static_cast<float>(boxd[3])};
    if (width < 1 || height < 1 || box[0] < 0 || box[1] < 0 || box[2] > pil_width(in) || box[3] > pil_height(in) ||
        box[2] - box[0] < 0 || box[3] - box[1] < 0) {
        throw std::invalid_argument("bad resize box");
    }
    if (box[0] - static_cast<int>(box[0]) == 0 && box[2] - box[0] == width && box[1] - static_cast<int>(box[1]) == 0 &&
        box[3] - box[1] == height) {
        return cropRaw(in, static_cast<int>(box[0]), static_cast<int>(box[1]), static_cast<int>(box[2]),
                       static_cast<int>(box[3]));
    }
    if (filter == Filter::Nearest) {
        throw std::invalid_argument("nearest resize is not used by the engine");
    }
    return pil_resample(in, width, height, static_cast<int>(filter), box);
}

}  // namespace

PilImage PilImage::reduce(int factorX, int factorY, std::optional<std::array<int, 4>> boxIn) const {
    std::array<int, 4> box = boxIn.value_or(std::array<int, 4>{0, 0, width(), height()});
    if (factorX == 1 && factorY == 1 && box == std::array<int, 4>{0, 0, width(), height()}) {
        return copy();
    }
    if (factorX < 1 || factorY < 1 || box[0] < 0 || box[1] < 0 || box[2] > width() || box[3] > height() ||
        box[2] <= box[0] || box[3] <= box[1]) {
        throw std::invalid_argument("bad reduce box");
    }
    if (factorX == 1 && factorY == 1) {
        return PilImage(cropRaw(im_.get(), box[0], box[1], box[2], box[3]));
    }
    int cbox[4] = {box[0], box[1], box[2] - box[0], box[3] - box[1]};
    return PilImage(pil_reduce(im_.get(), factorX, factorY, cbox));
}

PilImage PilImage::resize(int newWidth, int newHeight, Filter filter, std::optional<Box> boxIn,
                          std::optional<double> reducingGap) const {
    Box box = boxIn.value_or(Box{0.0, 0.0, static_cast<double>(width()), static_cast<double>(height())});
    if (newWidth == width() && newHeight == height() &&
        box == Box{0.0, 0.0, static_cast<double>(width()), static_cast<double>(height())}) {
        return copy();
    }
    if (reducingGap && *reducingGap < 1.0) {
        throw std::invalid_argument("reducing_gap must be 1.0 or greater");
    }

    const PilImage *source = this;
    PilImage reduced;
    if (reducingGap && filter != Filter::Nearest) {
        int factorX = static_cast<int>((box[2] - box[0]) / newWidth / *reducingGap);
        int factorY = static_cast<int>((box[3] - box[1]) / newHeight / *reducingGap);
        if (factorX == 0) factorX = 1;
        if (factorY == 0) factorY = 1;
        if (factorX > 1 || factorY > 1) {
            const auto reduceBox = safeBox(newWidth, newHeight, filter, box);
            reduced = reduce(factorX, factorY, reduceBox);
            source = &reduced;
            box = Box{
                (box[0] - reduceBox[0]) / factorX,
                (box[1] - reduceBox[1]) / factorY,
                (box[2] - reduceBox[0]) / factorX,
                (box[3] - reduceBox[1]) / factorY,
            };
        }
    }

    PilHandle in = source->raw();
    const int inW = pil_width(in);
    const int inH = pil_height(in);
    if (inH > inW * 100 && newHeight < inH) {
        PilImage tall(resizeRaw(in, inW, newHeight, filter, Box{0.0, box[1], static_cast<double>(inW), box[3]}));
        return PilImage(resizeRaw(tall.raw(), newWidth, newHeight, filter,
                                  Box{box[0], 0.0, box[2], static_cast<double>(newHeight)}));
    }
    return PilImage(resizeRaw(in, newWidth, newHeight, filter, box));
}

void PilImage::thumbnail(int maxWidth, int maxHeight, Filter filter, std::optional<double> reducingGap) {
    // Image.thumbnail: preserve_aspect_ratio, then resize. A loaded picture has no draft.
    int x = maxWidth;
    int y = maxHeight;
    if (x >= width() && y >= height()) {
        return;
    }
    const double aspect = static_cast<double>(width()) / height();
    auto pick = [](double number, auto key) {
        const int lo = static_cast<int>(std::floor(number));
        const int hi = static_cast<int>(std::ceil(number));
        // min(floor, ceil, key=key): the first wins a tie
        const int best = key(hi) < key(lo) ? hi : lo;
        return std::max(best, 1);
    };
    if (static_cast<double>(x) / y >= aspect) {
        const int yy = y;
        x = pick(yy * aspect, [&](int n) { return std::fabs(aspect - static_cast<double>(n) / yy); });
    } else {
        const int xx = x;
        y = pick(xx / aspect, [&](int n) { return n == 0 ? 0.0 : std::fabs(aspect - static_cast<double>(xx) / n); });
    }
    if (x != width() || y != height()) {
        *this = resize(x, y, filter, std::nullopt, reducingGap);
    }
}

PilImage PilImage::transpose(Transpose op) const {
    const int w = width();
    const int h = height();
    const int px = pixelSize();
    const bool swap = op == Transpose::Rotate90 || op == Transpose::Rotate270 || op == Transpose::Transpose ||
                      op == Transpose::Transverse;
    PilImage out(mode(), swap ? h : w, swap ? w : h);
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = row(y);
        for (int x = 0; x < w; ++x) {
            int ox = x;
            int oy = y;
            switch (op) {
                case Transpose::FlipLeftRight: ox = w - 1 - x; oy = y; break;
                case Transpose::FlipTopBottom: ox = x; oy = h - 1 - y; break;
                case Transpose::Rotate180: ox = w - 1 - x; oy = h - 1 - y; break;
                // Pillow's ROTATE_90 is counter-clockwise.
                case Transpose::Rotate90: ox = y; oy = w - 1 - x; break;
                case Transpose::Rotate270: ox = h - 1 - y; oy = x; break;
                case Transpose::Transpose: ox = y; oy = x; break;
                case Transpose::Transverse: ox = h - 1 - y; oy = w - 1 - x; break;
            }
            std::memcpy(out.row(oy) + static_cast<size_t>(ox) * px, src + static_cast<size_t>(x) * px, px);
        }
    }
    return out;
}

PilImage PilImage::crop(int left, int top, int right, int bottom) const {
    if (left < 0 || top < 0 || right > width() || bottom > height() || right <= left || bottom <= top) {
        throw std::invalid_argument("crop outside the picture");
    }
    return PilImage(cropRaw(im_.get(), left, top, right, bottom));
}

PilImage PilImage::toGray() const {
    if (mode() == Mode::L) {
        return copy();
    }
    PilImage out(Mode::L, width(), height());
    for (int y = 0; y < height(); ++y) {
        const uint8_t *in = row(y);
        uint8_t *dst = out.row(y);
        for (int x = 0; x < width(); ++x, in += 4) {
            dst[x] = static_cast<uint8_t>((in[0] * 19595 + in[1] * 38470 + in[2] * 7471 + 0x8000) >> 16);
        }
    }
    return out;
}

PilImage PilImage::toRgb() const {
    if (mode() == Mode::RGB) {
        return copy();
    }
    PilImage out(Mode::RGB, width(), height());
    for (int y = 0; y < height(); ++y) {
        const uint8_t *in = row(y);
        uint8_t *dst = out.row(y);
        for (int x = 0; x < width(); ++x) {
            const uint8_t v = in[x];
            dst[0] = v;
            dst[1] = v;
            dst[2] = v;
            dst[3] = 255;
            dst += 4;
        }
    }
    return out;
}

}  // namespace fpk::img
