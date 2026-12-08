// cullGrade/imaging/exif_read.py read_exif, plus scan.file_name_index.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace fpk::img {

// A naive EXIF date-time (no zone), to the microsecond, like the desktop's datetime.
struct ShotTime {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    int64_t micro = 0;  // 0..999999
    // Microseconds since 0001-01-01, for differences between frames.
    int64_t ordinalMicros() const;
    std::string iso() const;  // datetime.isoformat()
};

struct ExifFields {
    std::optional<ShotTime> capturedAt;
    std::optional<std::string> camera;
    std::optional<double> exposureBias;
    std::optional<double> exposureTime;
    std::optional<double> fNumber;
    std::optional<double> iso;
    std::optional<double> focalLength;
    std::optional<int64_t> exifWidth;
    std::optional<int64_t> exifHeight;
};

ExifFields readExif(const std::string &path);

// _light_source_kelvin: Kelvin for the EXIF LightSource, 5500 (Daylight) when unknown.
// A RAW's As Shot channel multipliers are read in editing/develop.cpp (stage 4.5).
int lightSourceKelvin(const std::string &path);

// scan.file_name_index: the last run of digits in the file stem, or nullopt.
std::optional<int64_t> fileNameIndex(const std::string &path);

}  // namespace fpk::img
