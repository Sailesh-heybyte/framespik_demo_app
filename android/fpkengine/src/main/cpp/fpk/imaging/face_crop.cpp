#include "face_crop.h"

#include <algorithm>
#include <stdexcept>

#include "jpeg_file.h"
#include "open_image.h"

namespace fpk::img {

PilImage faceCrop(const std::string &path, const FaceBox &box, int edge) {
    PilImage image = openRgb(path, 4000);
    const int width = image.width();
    const int height = image.height();
    const double faceW = std::max(8.0, box.w * width);
    const double faceH = std::max(8.0, box.h * height);
    const double originX = box.x * width;
    const double originY = box.y * height;
    const double pad = 0.22;
    // int() truncates toward zero, as Python's does.
    const int x1 = std::max(0, static_cast<int>(originX - faceW * pad));
    const int y1 = std::max(0, static_cast<int>(originY - faceH * pad));
    const int x2 = std::min(width, static_cast<int>(originX + faceW * (1.0 + pad)));
    const int y2 = std::min(height, static_cast<int>(originY + faceH * (1.0 + pad)));
    if (x2 <= x1 || y2 <= y1) throw std::invalid_argument("empty face box");
    PilImage crop = image.crop(x1, y1, x2, y2);
    crop.thumbnail(edge, edge, Filter::Lanczos);
    return crop;
}

std::vector<uint8_t> faceCropJpeg(const std::string &path, const FaceBox &box, int edge) {
    return encodeJpegLikePillow(faceCrop(path, box, edge), 90);
}

}  // namespace fpk::img
