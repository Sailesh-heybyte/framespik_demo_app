#include "orientation.h"

#include <cmath>

#include "jpeg_file.h"
#include "raw_file.h"
#include "tiff_tags.h"

namespace fpk::img {

namespace {

int mod360(int value) { return ((value % 360) + 360) % 360; }

std::optional<int> jpegOrientation(const std::vector<uint8_t> &data) {
    const JpegInfo info = readJpegInfo(data.data(), data.size());
    std::optional<int> value;
    if (!info.exif.empty()) value = exifOrientation(info.exif);
    if (!value && !info.xmp.empty()) value = xmpOrientation(info.xmp);
    return value;
}

}  // namespace

std::optional<Turn> exifTransform(int value) {
    switch (value) {
        case 1: return Turn{0, false};
        case 2: return Turn{0, true};
        case 3: return Turn{180, false};
        case 4: return Turn{180, true};
        case 5: return Turn{270, true};
        case 6: return Turn{90, false};
        case 7: return Turn{90, true};
        case 8: return Turn{270, false};
        default: return std::nullopt;
    }
}

int exifFromTransform(const Turn &turn) {
    for (int value = 1; value <= 8; ++value) {
        if (*exifTransform(value) == turn) return value;
    }
    return 1;
}

Turn cleanTurn(double rotate, bool flip) {
    const int quarter = static_cast<int>(std::nearbyint(rotate / 90.0));
    return {mod360(quarter * 90), flip};
}

Turn compose(const Turn &user, const Turn &base) {
    const int rotate = user.second ? user.first - base.first : user.first + base.first;
    return {mod360(rotate), user.second != base.second};
}

int composeOrientation(int exifValue, int rotate, bool flip) {
    const Turn base = exifTransform(exifValue).value_or(Turn{0, false});
    return exifFromTransform(compose(cleanTurn(rotate, flip), base));
}

Turn splitOrientation(int totalValue, int exifValue) {
    const Turn total = exifTransform(totalValue).value_or(Turn{0, false});
    const Turn base = exifTransform(exifValue).value_or(Turn{0, false});
    const bool flipUser = total.second != base.second;
    const int rotateUser = flipUser ? total.first + base.first : total.first - base.first;
    return {mod360(rotateUser), flipUser};
}

int sourceOrientation(const std::string &path) {
    try {
        std::optional<int> value;
        if (isRawPath(path)) {
            const TagMap tags = readTiffTags(path);
            auto it = tags.find(TAG_ORIENTATION);
            if (it != tags.end() && it->second.isInt()) value = static_cast<int>(*it->second.firstInt());
            if (!value || !exifTransform(*value)) {
                const auto preview = embeddedPreview(path);
                value = preview ? jpegOrientation(*preview) : std::nullopt;
            }
        } else {
            value = jpegOrientation(readFile(path));
        }
        return value && exifTransform(*value) ? *value : 1;
    } catch (const std::exception &) {
        return 1;
    }
}

}  // namespace fpk::img
