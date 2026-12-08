#include "open_image.h"

#include <stdexcept>

#include "color.h"
#include "develop.h"
#include "jpeg_file.h"
#include "raw_file.h"
#include "tiff_tags.h"

namespace fpk::img {

namespace {

std::optional<Transpose> transposeFor(int orientation) {
    // ImageOps.exif_transpose and open_image._TRANSPOSE use the same table.
    switch (orientation) {
        case 2: return Transpose::FlipLeftRight;
        case 3: return Transpose::Rotate180;
        case 4: return Transpose::FlipTopBottom;
        case 5: return Transpose::Transpose;
        case 6: return Transpose::Rotate270;
        case 7: return Transpose::Transverse;
        case 8: return Transpose::Rotate90;
        default: return std::nullopt;
    }
}

// Image.getexif().get(Orientation): the EXIF tag, else XMP's tiff:Orientation.
std::optional<int> pillowOrientation(const JpegInfo &info) {
    std::optional<int> value;
    if (!info.exif.empty()) value = exifOrientation(info.exif);
    if (!value && !info.xmp.empty()) value = xmpOrientation(info.xmp);
    return value;
}

PilImage exifTranspose(PilImage image, std::optional<int> orientation) {
    if (orientation) {
        if (auto op = transposeFor(*orientation)) return image.transpose(*op);
    }
    return image;
}

// Image.open(...) of a JPEG with its draft applied, then loaded.
PilImage loadJpeg(const std::vector<uint8_t> &data, const JpegInfo &info, std::optional<int> maxEdge) {
    const int scale = maxEdge ? draftScale(info, *maxEdge, *maxEdge) : 1;
    return decodeJpeg(data.data(), data.size(), info, scale);
}

// _raw_rgb
PilImage rawRgb(const std::string &path, std::optional<int> maxEdge) {
    LibrawPreview found = librawPreview(path);
    std::optional<std::vector<uint8_t>> preview = found.jpeg ? found.jpeg : extractEmbeddedJpeg(path);

    PilImage image;
    std::optional<JpegInfo> info;
    if (!preview && found.bitmap) {
        image = std::move(*found.bitmap);
    } else if (!preview) {
        // No embedded preview: develop the sensor at half size with the camera's As Shot
        // white balance (stage 4.5). user_flip stays off so the TIFF orientation below
        // is applied once. A RAW that does have a preview still uses that preview, so the
        // stage 4.1 imaging checks are unchanged.
        image = fpk::edit::halfDevelopRgb(path, maxEdge, false);
    } else {
        info = readJpegInfo(preview->data(), preview->size());
    }

    // When the preview is under MIN_PREVIEW_EDGE the desktop tries _half_develop(path, max_edge,
    // image) and keeps the preview when that does not line up. Stage 4.5 ports the development;
    // here the preview is kept, which is the desktop's own fallback.

    std::optional<int> own;
    if (info) {
        image = loadJpeg(*preview, *info, maxEdge);
        // `if image.getexif()`: an empty EXIF reads as no orientation at all.
        own = pillowOrientation(*info);
    }
    if (!own || *own == 1) {
        const TagMap container = readTiffTags(path);
        auto it = container.find(TAG_ORIENTATION);
        if (it != container.end() && it->second.isInt()) {
            const auto value = it->second.firstInt();
            if (value && transposeFor(static_cast<int>(*value))) {
                return convertToRgb(image.transpose(*transposeFor(static_cast<int>(*value))));
            }
        }
    }
    return convertToRgb(exifTranspose(std::move(image), own));
}

}  // namespace

PilImage openRgb(const std::string &path, std::optional<int> maxEdge) {
    if (isRawPath(path)) {
        // Never through the TIFF reader: a TIFF-based RAW would give its small first-IFD thumbnail.
        return rawRgb(path, maxEdge);
    }
    if (!isJpegPath(path)) {
        // The camera sends JPEG and RAW. TIFF, PNG and WebP are not read on the phone yet.
        throw std::runtime_error("unsupported image type on the phone: " + path);
    }
    const std::vector<uint8_t> data = readFile(path);
    const JpegInfo info = readJpegInfo(data.data(), data.size());
    PilImage image = loadJpeg(data, info, maxEdge);
    SrgbResult srgb = toSrgb(std::move(image), info.icc);
    const std::optional<int> orientation = srgb.keepsExif ? pillowOrientation(info) : std::nullopt;
    return convertToRgb(exifTranspose(std::move(srgb.image), orientation));
}

PilImage decodeThumb(const std::string &path, int maxEdge) {
    PilImage rgb = openRgb(path, isRawPath(path) ? std::optional<int>(maxEdge) : std::nullopt);
    rgb.thumbnail(maxEdge, maxEdge, Filter::Bilinear);
    return rgb;
}

std::pair<PilImage, std::optional<PilImage>> decodeForAnalysis(const std::string &path, int maxEdge) {
    if (isRawPath(path)) {
        return {decodeThumb(path, maxEdge), std::nullopt};
    }
    PilImage full = openRgb(path, std::nullopt);
    PilImage detect = full.copy();
    detect.thumbnail(DETECT_EDGE, DETECT_EDGE, Filter::Bilinear);
    full.thumbnail(maxEdge, maxEdge, Filter::Bilinear);
    return {std::move(full), std::move(detect)};
}

}  // namespace fpk::img
