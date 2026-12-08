#include "diagnostics.h"

#include <cinttypes>
#include <cstdio>
#include <sstream>

#include "exif_read.h"
#include "measure.h"
#include "open_image.h"
#include "orientation.h"

namespace fpk::img {

namespace {

std::string hex(double value) {
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "\"%a\"", value);
    return buffer;
}

std::string quoted(const std::string &text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (static_cast<unsigned char>(c) < 0x20) continue;
        out.push_back(c);
    }
    return out + "\"";
}

template <typename T>
std::string orNull(const std::optional<T> &value, std::string (*show)(T)) {
    return value ? show(*value) : "null";
}

}  // namespace

std::string imagingReport(const std::string &path) {
    std::ostringstream json;
    auto [thumb, detect] = decodeForAnalysis(path);
    const GrayU8 gray = grayU8(thumb);
    const auto [mean, sd] = lumaStats(gray);
    const ExifFields exif = readExif(path);
    json << "{\"path\":" << quoted(path);
    json << ",\"thumb\":[" << thumb.width() << "," << thumb.height() << "]";
    json << ",\"detect\":" << (detect ? "[" + std::to_string(detect->width()) + "," + std::to_string(detect->height()) + "]" : "null");
    json << ",\"contentKey\":" << quoted(contentKey(path));
    json << ",\"laplacian\":" << hex(laplacianVar(gray));
    json << ",\"lumaMean\":" << hex(mean) << ",\"lumaStd\":" << hex(sd);
    json << ",\"ahash\":\"" << ahash64(gray) << "\",\"dhash\":\"" << dhash64(gray) << "\"";
    json << ",\"signature\":[";
    const auto sig = colorSignature(thumb);
    for (size_t i = 0; i < sig.size(); ++i) json << (i ? "," : "") << hex(sig[i]);
    json << "]";
    json << ",\"sourceOrientation\":" << sourceOrientation(path);
    json << ",\"exif\":{\"capturedAt\":" << (exif.capturedAt ? quoted(exif.capturedAt->iso()) : "null");
    json << ",\"camera\":" << (exif.camera ? quoted(*exif.camera) : "null");
    json << ",\"exposureBias\":" << orNull<double>(exif.exposureBias, hex);
    json << ",\"exposureTime\":" << orNull<double>(exif.exposureTime, hex);
    json << ",\"fNumber\":" << orNull<double>(exif.fNumber, hex);
    json << ",\"iso\":" << orNull<double>(exif.iso, hex);
    json << ",\"focalLength\":" << orNull<double>(exif.focalLength, hex);
    json << ",\"exifWidth\":" << (exif.exifWidth ? std::to_string(*exif.exifWidth) : "null");
    json << ",\"exifHeight\":" << (exif.exifHeight ? std::to_string(*exif.exifHeight) : "null");
    json << "}}";
    return json.str();
}

}  // namespace fpk::img
