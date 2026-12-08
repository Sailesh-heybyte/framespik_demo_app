// cullGrade/imaging/tiff_tags.py: the tags culling needs from a TIFF/EXIF block.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace fpk::img {

constexpr int TAG_MAKE = 0x010F;
constexpr int TAG_MODEL = 0x0110;
constexpr int TAG_ORIENTATION = 0x0112;
constexpr int TAG_DATETIME = 0x0132;
constexpr int TAG_EXIF_IFD = 0x8769;
constexpr int TAG_EXPOSURE_TIME = 0x829A;
constexpr int TAG_FNUMBER = 0x829D;
constexpr int TAG_ISO = 0x8827;
constexpr int TAG_DATETIME_ORIGINAL = 0x9003;
constexpr int TAG_DATETIME_DIGITIZED = 0x9004;
constexpr int TAG_SUBSEC = 0x9290;
constexpr int TAG_SUBSEC_ORIGINAL = 0x9291;
constexpr int TAG_SUBSEC_DIGITIZED = 0x9292;
constexpr int TAG_EXPOSURE_BIAS = 0x9204;
constexpr int TAG_LIGHT_SOURCE = 0x9208;
constexpr int TAG_FOCAL_LENGTH = 0x920A;
constexpr int TAG_PIXEL_X = 0xA002;
constexpr int TAG_PIXEL_Y = 0xA003;
constexpr int TAG_WHITE_BALANCE = 0xA403;

// A tag value as tiff_tags._decode returns it: text, whole numbers, real numbers
// (a ratio with a zero denominator is "none", kept as NaN), or raw bytes.
struct TagValue {
    std::variant<std::string, std::vector<int64_t>, std::vector<double>, std::vector<uint8_t>> value;
    // A single whole number: Python's isinstance(value, int). A list of several is not.
    bool isInt() const {
        auto v = std::get_if<std::vector<int64_t>>(&value);
        return v && v->size() == 1;
    }
    std::optional<int64_t> firstInt() const;
    std::optional<double> firstNumber() const;
    std::optional<std::string> text() const;
};

using TagMap = std::map<int, TagValue>;

// read_tiff_tags(path): IFD0 plus the EXIF IFD from the first megabyte of a file.
TagMap readTiffTags(const std::string &path);
// parse_tiff_tags(data)
TagMap parseTiffTags(const uint8_t *data, size_t size);

// The Orientation of an EXIF block the way Pillow's Image.getexif() reads it
// (an "Exif\0\0" prefix is allowed), or nullopt when the block has none.
std::optional<int> exifOrientation(const std::vector<uint8_t> &exif);
// Image.getexif()'s fallback: tiff:Orientation inside XMP.
std::optional<int> xmpOrientation(const std::vector<uint8_t> &xmp);

}  // namespace fpk::img
