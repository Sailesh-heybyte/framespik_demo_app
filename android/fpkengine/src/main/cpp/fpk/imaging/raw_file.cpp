#include "raw_file.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

#include <libraw/libraw.h>

#include "jpeg_file.h"

namespace fpk::img {

namespace {

const std::set<std::string> &rawExts() {
    static const std::set<std::string> exts = {
        ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2", ".dng", ".raf", ".rw2", ".rwl",
        ".orf", ".pef", ".raw", ".srw", ".3fr", ".fff", ".iiq", ".erf", ".mos", ".mrw", ".x3f", ".kdc",
    };
    return exts;
}

// _jpeg_end: walk marker segments from an SOI to just past its EOI.
std::optional<size_t> jpegEnd(const std::vector<uint8_t> &data, size_t start) {
    const size_t n = data.size();
    size_t pos = start + 2;
    while (pos + 4 <= n) {
        if (data[pos] != 0xFF) return std::nullopt;
        const uint8_t marker = data[pos + 1];
        if (marker == 0xFF) {
            pos += 1;
            continue;
        }
        if (marker == 0xD9) return pos + 2;
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
            pos += 2;
            continue;
        }
        const size_t segment = (static_cast<size_t>(data[pos + 2]) << 8) | data[pos + 3];
        if (segment < 2) return std::nullopt;
        pos += 2 + segment;
        if (marker != 0xDA) continue;
        while (true) {
            const auto it = std::find(data.begin() + static_cast<long>(std::min(pos, n)), data.end(), 0xFF);
            if (it == data.end()) return std::nullopt;
            const size_t at = static_cast<size_t>(it - data.begin());
            if (at + 1 >= n) return std::nullopt;
            const uint8_t following = data[at + 1];
            if (following == 0x00 || (following >= 0xD0 && following <= 0xD7)) {
                pos = at + 2;
                continue;
            }
            if (following == 0xFF) {
                pos = at + 1;
                continue;
            }
            if (following == 0xD9) return at + 2;
            pos = at;
            break;
        }
    }
    return std::nullopt;
}

}  // namespace

std::string lowerSuffix(const std::string &path) {
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    // Path.suffix is empty for a name that is only a dot-prefix (".hidden").
    if (dot == (slash == std::string::npos ? 0 : slash + 1)) return "";
    std::string suffix = path.substr(dot);
    std::transform(suffix.begin(), suffix.end(), suffix.begin(), [](unsigned char c) { return std::tolower(c); });
    return suffix;
}

bool isRawPath(const std::string &path) { return rawExts().count(lowerSuffix(path)) > 0; }

bool isJpegPath(const std::string &path) {
    const auto s = lowerSuffix(path);
    return s == ".jpg" || s == ".jpeg";
}

bool isImagePath(const std::string &path) {
    const auto s = lowerSuffix(path);
    return isRawPath(path) || s == ".jpg" || s == ".jpeg" || s == ".tif" || s == ".tiff" || s == ".png" ||
           s == ".webp";
}

LibrawPreview librawPreview(const std::string &path) {
    LibrawPreview out;
    LibRaw raw;
    if (raw.open_file(path.c_str()) != LIBRAW_SUCCESS) return out;
    if (raw.unpack_thumb() != LIBRAW_SUCCESS) return out;
    int error = 0;
    libraw_processed_image_t *thumb = raw.dcraw_make_mem_thumb(&error);
    if (!thumb) return out;
    if (thumb->type == LIBRAW_IMAGE_JPEG) {
        out.jpeg = std::vector<uint8_t>(thumb->data, thumb->data + thumb->data_size);
    } else if (thumb->type == LIBRAW_IMAGE_BITMAP && thumb->bits == 8 && thumb->colors == 3) {
        out.bitmap = PilImage::fromRgb(thumb->data, thumb->width, thumb->height, thumb->width * 3);
    }
    LibRaw::dcraw_clear_mem(thumb);
    return out;
}

std::optional<std::vector<uint8_t>> extractEmbeddedJpeg(const std::string &path) {
    std::vector<uint8_t> data;
    try {
        data = readFile(path);
    } catch (const std::exception &) {
        return std::nullopt;
    }
    std::vector<std::pair<size_t, size_t>> spans;
    size_t start = 0;
    static const uint8_t soi[3] = {0xFF, 0xD8, 0xFF};
    while (true) {
        const auto it = std::search(data.begin() + static_cast<long>(std::min(start, data.size())), data.end(), soi, soi + 3);
        if (it == data.end()) break;
        const size_t at = static_cast<size_t>(it - data.begin());
        const auto end = jpegEnd(data, at);
        if (end && *end - at > 8000) {
            spans.emplace_back(at, *end);
            start = *end;
        } else {
            start = at + 3;
        }
    }
    // spans.sort(key=length, reverse=True): Python's sort is stable.
    std::stable_sort(spans.begin(), spans.end(), [](const auto &a, const auto &b) {
        return (a.second - a.first) > (b.second - b.first);
    });
    for (const auto &[at, end] : spans) {
        if (jpegLooksValid(data.data() + at, end - at)) {
            return std::vector<uint8_t>(data.begin() + static_cast<long>(at), data.begin() + static_cast<long>(end));
        }
    }
    return std::nullopt;
}

std::optional<std::vector<uint8_t>> embeddedPreview(const std::string &path) {
    auto preview = librawPreview(path);
    if (preview.jpeg) return preview.jpeg;
    return extractEmbeddedJpeg(path);
}

int sensorEdge(const std::string &path) {
    LibRaw raw;
    if (raw.open_file(path.c_str()) != LIBRAW_SUCCESS) return 0;
    return std::max<int>(raw.imgdata.sizes.width, raw.imgdata.sizes.height);
}

}  // namespace fpk::img
