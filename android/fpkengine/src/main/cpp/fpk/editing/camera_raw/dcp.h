// DNG camera profiles (.dcp), from camera_raw/dcp.py.
// A profile is a small TIFF. This unit parses it and finds the file Adobe named
// for the camera. Applying a hue map or look table is adobe_tables, not this file.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "adobe_tables.h"

namespace fpk::edit {

inline constexpr int TAG_UNIQUE_CAMERA_MODEL = 50708;
inline constexpr int TAG_COLOR_MATRIX_1 = 50721;
inline constexpr int TAG_COLOR_MATRIX_2 = 50722;
inline constexpr int TAG_CALIBRATION_ILLUMINANT_1 = 50778;
inline constexpr int TAG_CALIBRATION_ILLUMINANT_2 = 50779;
inline constexpr int TAG_PROFILE_NAME = 50936;
inline constexpr int TAG_HUE_SAT_MAP_DIMS = 50937;
inline constexpr int TAG_HUE_SAT_MAP_DATA_1 = 50938;
inline constexpr int TAG_HUE_SAT_MAP_DATA_2 = 50939;
inline constexpr int TAG_PROFILE_TONE_CURVE = 50940;
inline constexpr int TAG_FORWARD_MATRIX_1 = 50964;
inline constexpr int TAG_FORWARD_MATRIX_2 = 50965;
inline constexpr int TAG_LOOK_TABLE_DIMS = 50981;
inline constexpr int TAG_LOOK_TABLE_DATA = 50982;
inline constexpr int TAG_HUE_SAT_MAP_ENCODING = 51107;
inline constexpr int TAG_LOOK_TABLE_ENCODING = 51108;
inline constexpr int TAG_BASELINE_EXPOSURE_OFFSET = 51109;
inline constexpr int TAG_DEFAULT_BLACK_RENDER = 51110;

inline constexpr char STANDARD_NAME[] = "Adobe Standard";
inline constexpr double MATRIX_MATCH_TOLERANCE = 0.002;

// 3x3 row-major, the C order of a NumPy (3, 3) array. Values are float64.
using Matrix9 = std::array<double, 9>;

class ProfileError : public std::runtime_error {
public:
    explicit ProfileError(const std::string &what) : std::runtime_error(what) {}
};

// OSError from a profile read. find_profile swallows this and ProfileError.
class IoError : public std::runtime_error {
public:
    explicit IoError(const std::string &what) : std::runtime_error(what) {}
};

// One IFD entry. payload is the tag's bytes, inline when they fit in four.
struct IfdEntry {
    int kind = 0;
    std::uint32_t items = 0;
    std::vector<std::uint8_t> payload;
};

// read_ifd0: endian is "<" or ">", entries keyed by tag. A repeated tag keeps the later one.
struct Ifd0 {
    std::string endian;
    std::map<int, IfdEntry> entries;
};

struct CameraProfile {
    std::optional<std::filesystem::path> path;
    std::string cameraModel;
    std::string name;
    int illuminant1 = 0;
    int illuminant2 = 0;
    std::optional<Matrix9> colorMatrix1;
    std::optional<Matrix9> colorMatrix2;
    std::optional<Matrix9> forwardMatrix1;
    std::optional<Matrix9> forwardMatrix2;
    std::optional<LookTable> hueSatMap1;
    std::optional<LookTable> hueSatMap2;
    std::optional<LookTable> lookTable;
    // Flat (N, 2) float64, row-major, or empty when the profile keeps the default curve.
    std::optional<std::vector<double>> toneCurve;
    double baselineExposureOffset = 0;
    int defaultBlackRender = 0;

    bool dualIlluminant() const { return colorMatrix2.has_value() && illuminant2 > 0; }
};

Ifd0 readIfd0(const std::uint8_t *data, std::size_t size);
inline Ifd0 readIfd0(const std::vector<std::uint8_t> &data) { return readIfd0(data.data(), data.size()); }

// tag_numbers. entry nullptr is None. An empty vector is an empty array, not None.
std::optional<std::vector<double>> tagNumbers(const std::string &end, const IfdEntry *entry);

CameraProfile parseDcp(const std::uint8_t *data, std::size_t size,
                       const std::optional<std::filesystem::path> &path = std::nullopt);
inline CameraProfile parseDcp(const std::vector<std::uint8_t> &data,
                              const std::optional<std::filesystem::path> &path = std::nullopt) {
    return parseDcp(data.data(), data.size(), path);
}

std::vector<std::filesystem::path> profileRoots();
std::vector<std::string> cameraNames(const std::string &camera);
CameraProfile loadProfile(const std::filesystem::path &path);

// colorMatrix nullopt is None. A set matrix is nine float64 values, row-major.
std::optional<CameraProfile> findProfile(const std::string &camera,
                                         const std::string &profileName = STANDARD_NAME,
                                         const std::optional<Matrix9> &colorMatrix = std::nullopt);

// str(pathlib.Path) for this path: separators, dropped "." parts, original case.
std::string pythonPathString(const std::filesystem::path &path);

}  // namespace fpk::edit
