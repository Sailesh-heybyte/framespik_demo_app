#include "exif_read.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <regex>

#include <libraw/libraw.h>

#include "jpeg_file.h"
#include "raw_file.h"
#include "tiff_tags.h"

namespace fpk::img {

namespace {

// Tags keyed by their Pillow TAGS name, as _flatten and _from_tiff_container build them.
using Tagged = std::map<std::string, TagValue>;

const std::map<int, std::string> &tagNames() {
    static const std::map<int, std::string> names = {
        {TAG_DATETIME_ORIGINAL, "DateTimeOriginal"}, {TAG_DATETIME_DIGITIZED, "DateTimeDigitized"},
        {TAG_DATETIME, "DateTime"},                  {TAG_SUBSEC_ORIGINAL, "SubsecTimeOriginal"},
        {TAG_SUBSEC_DIGITIZED, "SubsecTimeDigitized"}, {TAG_SUBSEC, "SubsecTime"},
        {TAG_MAKE, "Make"},                          {TAG_MODEL, "Model"},
        {TAG_EXPOSURE_BIAS, "ExposureBiasValue"},    {TAG_EXPOSURE_TIME, "ExposureTime"},
        {TAG_FNUMBER, "FNumber"},                    {TAG_ISO, "ISOSpeedRatings"},
        {TAG_FOCAL_LENGTH, "FocalLength"},           {TAG_PIXEL_X, "ExifImageWidth"},
        {TAG_PIXEL_Y, "ExifImageHeight"},            {TAG_LIGHT_SOURCE, "LightSource"},
        {TAG_WHITE_BALANCE, "WhiteBalance"},
    };
    return names;
}

Tagged named(const TagMap &tags) {
    Tagged out;
    for (const auto &[id, value] : tags) {
        auto it = tagNames().find(id);
        if (it != tagNames().end()) out[it->second] = value;
    }
    return out;
}

Tagged fromExifBlock(const std::vector<uint8_t> &exif) {
    size_t skip = (exif.size() >= 6 && std::equal(exif.begin(), exif.begin() + 6, "Exif\0\0")) ? 6 : 0;
    return named(parseTiffTags(exif.data() + skip, exif.size() - skip));
}

bool present(const Tagged &tagged, const std::string &key) {
    auto it = tagged.find(key);
    if (it == tagged.end()) return false;
    // Python truthiness of the value: "" and 0 are false.
    if (auto text = it->second.text()) return !text->empty();
    if (auto number = it->second.firstNumber()) return *number != 0.0;
    return true;
}

// _as_str
std::optional<std::string> asStr(const Tagged &tagged, const std::string &key) {
    auto it = tagged.find(key);
    if (it == tagged.end()) return std::nullopt;
    std::string raw;
    if (auto text = it->second.text()) {
        raw = *text;
    } else if (auto bytes = std::get_if<std::vector<uint8_t>>(&it->second.value)) {
        raw.assign(bytes->begin(), bytes->end());
    } else if (auto ints = std::get_if<std::vector<int64_t>>(&it->second.value); ints && ints->size() == 1) {
        raw = std::to_string((*ints)[0]);
    } else {
        return std::nullopt;
    }
    std::string out;
    bool pending = false;
    for (char c : raw) {
        if (c == '\0' || std::isspace(static_cast<unsigned char>(c))) {
            pending = !out.empty();
        } else {
            if (pending) out.push_back(' ');
            pending = false;
            out.push_back(c);
        }
    }
    if (out.empty()) return std::nullopt;
    return out;
}

// _as_float: a single number, or the first of a list of ratios.
std::optional<double> asFloat(const Tagged &tagged, const std::string &key) {
    auto it = tagged.find(key);
    if (it == tagged.end()) return std::nullopt;
    if (auto ints = std::get_if<std::vector<int64_t>>(&it->second.value)) {
        if (ints->size() == 1) return static_cast<double>((*ints)[0]);
        // A 2-list is (numerator, denominator) to _as_float.
        if (ints->size() == 2) {
            if ((*ints)[1] == 0) return std::nullopt;
            return static_cast<double>((*ints)[0]) / static_cast<double>((*ints)[1]);
        }
        return std::nullopt;
    }
    if (auto reals = std::get_if<std::vector<double>>(&it->second.value)) {
        if (reals->size() == 1) {
            if (std::isnan((*reals)[0])) return std::nullopt;
            return (*reals)[0];
        }
        return std::nullopt;
    }
    if (auto text = it->second.text()) {
        try {
            size_t used = 0;
            const double v = std::stod(*text, &used);
            if (used == text->size()) return v;
        } catch (const std::exception &) {
        }
    }
    return std::nullopt;
}

bool validDate(int y, int m, int d) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y < 1 || m < 1 || m > 12 || d < 1) return false;
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return d <= days[m - 1] + (m == 2 && leap ? 1 : 0);
}

// _parse_exif_datetime
std::optional<ShotTime> parseDateTime(const std::optional<std::string> &text, const std::optional<std::string> &fraction) {
    if (!text) return std::nullopt;
    const std::string head = text->substr(0, 19);
    static const std::regex colon(R"(^(\d{4}):(\d{1,2}):(\d{1,2}) (\d{1,2}):(\d{1,2}):(\d{1,2})$)");
    static const std::regex dash(R"(^(\d{4})-(\d{1,2})-(\d{1,2}) (\d{1,2}):(\d{1,2}):(\d{1,2})$)");
    std::smatch m;
    if (!std::regex_match(head, m, colon) && !std::regex_match(head, m, dash)) return std::nullopt;
    ShotTime t;
    t.year = std::stoi(m[1]);
    t.month = std::stoi(m[2]);
    t.day = std::stoi(m[3]);
    t.hour = std::stoi(m[4]);
    t.minute = std::stoi(m[5]);
    t.second = std::stoi(m[6]);
    if (!validDate(t.year, t.month, t.day) || t.hour > 23 || t.minute > 59 || t.second > 59) return std::nullopt;
    // _subsec_seconds: the first six digits are the decimals after the second.
    std::string digits;
    if (fraction) {
        for (char c : *fraction) {
            if (std::isdigit(static_cast<unsigned char>(c))) digits.push_back(c);
        }
    }
    digits = digits.substr(0, 6);
    if (!digits.empty()) {
        int64_t value = std::stoll(digits);
        for (size_t i = digits.size(); i < 6; ++i) value *= 10;
        t.micro = value;
    }
    return t;
}

struct LibrawShot {
    std::optional<ShotTime> timestamp;
    double iso = 0, shutter = 0, aperture = 0, focal = 0;
};

std::pair<Tagged, std::optional<LibrawShot>> fromLibraw(const std::string &path) {
    if (!isRawPath(path)) return {{}, std::nullopt};
    LibRaw raw;
    if (raw.open_file(path.c_str()) != LIBRAW_SUCCESS) return {{}, std::nullopt};
    // rawpy's `raw.other` unpacks the sensor data first: a cut-off file fails there,
    // and the desktop then has no LibRaw record and no preview EXIF at all.
    if (raw.unpack() != LIBRAW_SUCCESS) return {{}, std::nullopt};
    LibrawShot shot;
    const auto &other = raw.imgdata.other;
    if (other.timestamp > 0) {
        // rawpy gives datetime.fromtimestamp: the machine's local time.
        const std::time_t stamp = other.timestamp;
        std::tm local{};
        if (localtime_r(&stamp, &local)) {
            ShotTime t;
            t.year = local.tm_year + 1900;
            t.month = local.tm_mon + 1;
            t.day = local.tm_mday;
            t.hour = local.tm_hour;
            t.minute = local.tm_min;
            t.second = local.tm_sec;
            shot.timestamp = t;
        }
    }
    shot.iso = other.iso_speed;
    shot.shutter = other.shutter;
    shot.aperture = other.aperture;
    shot.focal = other.focal_len;
    Tagged tagged;
    if (raw.unpack_thumb() == LIBRAW_SUCCESS) {
        int error = 0;
        if (libraw_processed_image_t *thumb = raw.dcraw_make_mem_thumb(&error)) {
            if (thumb->type == LIBRAW_IMAGE_JPEG) {
                try {
                    const JpegInfo info = readJpegInfo(thumb->data, thumb->data_size);
                    if (!info.exif.empty()) tagged = fromExifBlock(info.exif);
                } catch (const std::exception &) {
                }
            }
            LibRaw::dcraw_clear_mem(thumb);
        }
    }
    return {tagged, shot};
}

// What Pillow's Image.open(path).getexif() gives, or nullopt when Pillow cannot open the file.
std::optional<Tagged> pillowExif(const std::string &path) {
    if (isJpegPath(path)) {
        try {
            const auto data = readFile(path);
            const JpegInfo info = readJpegInfo(data.data(), data.size());
            return info.exif.empty() ? Tagged{} : fromExifBlock(info.exif);
        } catch (const std::exception &) {
            return std::nullopt;
        }
    }
    // A TIFF-based RAW opens in Pillow as a TIFF, whose IFD0 and EXIF IFD are these.
    const TagMap tags = readTiffTags(path);
    if (tags.empty()) return std::nullopt;
    return named(tags);
}

}  // namespace

int64_t ShotTime::ordinalMicros() const {
    // datetime.toordinal() style day count, then the time of day.
    auto daysBefore = [](int y) { return 365LL * (y - 1) + (y - 1) / 4 - (y - 1) / 100 + (y - 1) / 400; };
    static const int cumulative[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    const int64_t days = daysBefore(year) + cumulative[month - 1] + (month > 2 && leap ? 1 : 0) + day;
    return ((days * 24 + hour) * 60 + minute) * 60 * 1000000LL + second * 1000000LL + micro;
}

std::string ShotTime::iso() const {
    char buffer[40];
    if (micro) {
        std::snprintf(buffer, sizeof buffer, "%04d-%02d-%02dT%02d:%02d:%02d.%06lld", year, month, day, hour, minute,
                      second, static_cast<long long>(micro));
    } else {
        std::snprintf(buffer, sizeof buffer, "%04d-%02d-%02dT%02d:%02d:%02d", year, month, day, hour, minute, second);
    }
    return buffer;
}

ExifFields readExif(const std::string &path) {
    ExifFields out;
    std::optional<Tagged> opened = pillowExif(path);
    Tagged tagged = opened ? *opened : named(readTiffTags(path));

    std::optional<LibrawShot> shot;
    const bool hasIso = present(tagged, "ISOSpeedRatings");
    if (!present(tagged, "DateTimeOriginal") || !(present(tagged, "Make") || present(tagged, "Model")) || !hasIso) {
        auto [found, libraw] = fromLibraw(path);
        shot = libraw;
        for (const auto &[key, value] : tagged) {
            // {**found, **{k: v for k, v in tagged.items() if v not in (None, '')}}
            if (auto text = value.text(); text && text->empty()) continue;
            found[key] = value;
        }
        tagged = found;
    }
    if (tagged.empty() && !shot) return out;

    const std::pair<const char *, const char *> stamps[] = {
        {"DateTimeOriginal", "SubsecTimeOriginal"},
        {"DateTimeDigitized", "SubsecTimeDigitized"},
        {"DateTime", "SubsecTime"},
    };
    for (const auto &[stamp, fraction] : stamps) {
        if (present(tagged, stamp)) {
            out.capturedAt = parseDateTime(asStr(tagged, stamp), asStr(tagged, fraction));
            break;
        }
    }
    const auto make = asStr(tagged, "Make");
    const auto model = asStr(tagged, "Model");
    if (make || model) {
        out.camera = make && model ? *make + " " + *model : (make ? *make : *model);
    }
    out.exposureBias = asFloat(tagged, "ExposureBiasValue");
    out.exposureTime = asFloat(tagged, "ExposureTime");
    out.fNumber = asFloat(tagged, "FNumber");
    if (auto it = tagged.find("ISOSpeedRatings"); it != tagged.end()) {
        // A list of ISO values: the first one.
        if (auto ints = std::get_if<std::vector<int64_t>>(&it->second.value); ints && !ints->empty()) {
            out.iso = static_cast<double>((*ints)[0]);
        } else {
            out.iso = asFloat(tagged, "ISOSpeedRatings");
        }
    }
    out.focalLength = asFloat(tagged, "FocalLength");
    if (auto w = asFloat(tagged, "ExifImageWidth")) out.exifWidth = static_cast<int64_t>(*w);
    if (auto h = asFloat(tagged, "ExifImageHeight")) out.exifHeight = static_cast<int64_t>(*h);
    if (shot) {
        if (!out.capturedAt && shot->timestamp && shot->timestamp->year > 1990) out.capturedAt = shot->timestamp;
        if (!out.iso && shot->iso) out.iso = shot->iso;
        if (!out.exposureTime && shot->shutter) out.exposureTime = shot->shutter;
        if (!out.fNumber && shot->aperture) out.fNumber = shot->aperture;
        if (!out.focalLength && shot->focal) out.focalLength = shot->focal;
    }
    return out;
}

int lightSourceKelvin(const std::string &path) {
    static const std::map<int, int> kelvin = {
        {1, 5500}, {2, 3800}, {3, 2850}, {4, 5500}, {9, 5500},  {10, 6500}, {11, 7500}, {12, 6500}, {13, 5000},
        {14, 4200}, {15, 3800}, {17, 2850}, {18, 4870}, {19, 6770}, {20, 5500}, {21, 6500}, {22, 7500}, {23, 5000},
        {24, 3200},
    };
    std::optional<Tagged> opened = pillowExif(path);
    const Tagged tagged = opened ? *opened : named(readTiffTags(path));
    const auto code = asFloat(tagged, "LightSource");
    if (!code) return 5500;
    auto it = kelvin.find(static_cast<int>(*code));
    return it == kelvin.end() ? 5500 : it->second;
}

std::optional<int64_t> fileNameIndex(const std::string &path) {
    const auto slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos && dot != 0) name = name.substr(0, dot);
    std::string digits;
    for (auto it = name.rbegin(); it != name.rend(); ++it) {
        if (std::isdigit(static_cast<unsigned char>(*it))) {
            digits.insert(digits.begin(), *it);
        } else if (!digits.empty()) {
            break;
        }
    }
    if (digits.empty()) return std::nullopt;
    // int() of a long run would not fit; camera numbers are short.
    if (digits.size() > 18) digits = digits.substr(digits.size() - 18);
    return std::stoll(digits);
}

}  // namespace fpk::img
