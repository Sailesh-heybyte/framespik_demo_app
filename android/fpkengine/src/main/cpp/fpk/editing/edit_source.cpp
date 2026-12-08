#include "edit_source.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>

#include "edit_profiles.h"
#include "jpeg_file.h"
#include "open_image.h"
#include "raw_file.h"

namespace fpk::edit {

cv::Mat openForEdit(const std::string &path, int maxEdge, const std::string &base, int *sourceEdge, std::string *source) {
    const bool raw = img::isRawPath(path);
    const bool cameraBase = base.empty() || base == "color" || base == "adobe-color" || base == "embedded";
    if (raw && !cameraBase && profileEntry(base)) throw std::runtime_error("raw_decode::decode");
    if (source) *source = raw ? "raw" : "jpeg";
    int fullEdge = 0;
    if (img::isJpegPath(path)) {
        const auto bytes = img::readFile(path);
        const img::JpegInfo info = img::readJpegInfo(bytes.data(), bytes.size());
        fullEdge = std::max(info.width, info.height);
    } else if (raw) fullEdge = img::sensorEdge(path);
    const img::PilImage image = maxEdge > 0 ? img::openRgb(path, maxEdge) : img::openRgb(path);
    if (sourceEdge) *sourceEdge = fullEdge ? fullEdge : std::max(image.width(), image.height());
    const auto packed = image.packed();
    cv::Mat rgb(image.height(), image.width(), CV_8UC3);
    if (image.width() > 0 && image.height() > 0)
        std::memcpy(rgb.data, packed.data(), std::min(packed.size(), static_cast<size_t>(rgb.total() * rgb.elemSize())));
    return rgb;
}

}  // namespace fpk::edit
