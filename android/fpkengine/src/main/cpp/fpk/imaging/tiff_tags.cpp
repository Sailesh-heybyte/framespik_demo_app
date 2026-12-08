#include "tiff_tags.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <regex>
#include <set>

namespace fpk::img {

namespace {

constexpr size_t HEADER_BYTES = 1u << 20;

const std::set<int> &wanted() {
    static const std::set<int> tags = {
        TAG_LIGHT_SOURCE,  TAG_WHITE_BALANCE, TAG_MAKE,           TAG_MODEL,           TAG_ORIENTATION,
        TAG_DATETIME,      TAG_EXPOSURE_TIME, TAG_FNUMBER,        TAG_ISO,             TAG_DATETIME_ORIGINAL,
        TAG_DATETIME_DIGITIZED, TAG_SUBSEC,  TAG_SUBSEC_ORIGINAL, TAG_SUBSEC_DIGITIZED, TAG_EXPOSURE_BIAS,
        TAG_FOCAL_LENGTH,  TAG_PIXEL_X,       TAG_PIXEL_Y,
    };
    return tags;
}

int typeSize(int kind) {
    switch (kind) {
        case 1: case 2: case 6: case 7: return 1;
        case 3: case 8: return 2;
        case 4: case 9: case 11: return 4;
        case 5: case 10: case 12: return 8;
        default: return 0;
    }
}

struct Reader {
    const uint8_t *data;
    size_t size;
    bool little;

    uint16_t u16(size_t at) const {
        return little ? static_cast<uint16_t>(data[at] | (data[at + 1] << 8))
                      : static_cast<uint16_t>((data[at] << 8) | data[at + 1]);
    }
    uint32_t u32(size_t at) const {
        return little ? static_cast<uint32_t>(data[at]) | (static_cast<uint32_t>(data[at + 1]) << 8) |
                            (static_cast<uint32_t>(data[at + 2]) << 16) | (static_cast<uint32_t>(data[at + 3]) << 24)
                      : (static_cast<uint32_t>(data[at]) << 24) | (static_cast<uint32_t>(data[at + 1]) << 16) |
                            (static_cast<uint32_t>(data[at + 2]) << 8) | static_cast<uint32_t>(data[at + 3]);
    }
    uint64_t u64(size_t at) const {
        const uint64_t a = u32(at);
        const uint64_t b = u32(at + 4);
        return little ? (b << 32) | a : (a << 32) | b;
    }
};

std::optional<TagValue> decode(const Reader &r, int kind, uint32_t number, size_t start) {
    TagValue out;
    if (kind == 2) {
        // raw.split(b'\x00', 1)[0].decode('ascii', errors='ignore').strip() or None
        std::string text;
        for (size_t i = 0; i < number; ++i) {
            const uint8_t c = r.data[start + i];
            if (c == 0) break;
            if (c < 0x80) text.push_back(static_cast<char>(c));
        }
        const auto first = text.find_first_not_of(" \t\n\r\f\v");
        if (first == std::string::npos) return std::nullopt;
        const auto last = text.find_last_not_of(" \t\n\r\f\v");
        out.value = text.substr(first, last - first + 1);
        return out;
    }
    if (kind == 1 || kind == 7) {
        if (number == 1) {
            out.value = std::vector<int64_t>{r.data[start]};
        } else {
            out.value = std::vector<uint8_t>(r.data + start, r.data + start + number);
        }
        return out;
    }
    if (kind == 3 || kind == 4 || kind == 8 || kind == 9) {
        std::vector<int64_t> values;
        values.reserve(number);
        for (uint32_t i = 0; i < number; ++i) {
            if (kind == 3) values.push_back(r.u16(start + i * 2));
            if (kind == 8) values.push_back(static_cast<int16_t>(r.u16(start + i * 2)));
            if (kind == 4) values.push_back(r.u32(start + i * 4));
            if (kind == 9) values.push_back(static_cast<int32_t>(r.u32(start + i * 4)));
        }
        out.value = values;
        return out;
    }
    if (kind == 11 || kind == 12) {
        std::vector<double> values;
        for (uint32_t i = 0; i < number; ++i) {
            if (kind == 11) {
                const uint32_t bits = r.u32(start + i * 4);
                float f;
                std::memcpy(&f, &bits, 4);
                values.push_back(f);
            } else {
                const uint64_t bits = r.u64(start + i * 8);
                double d;
                std::memcpy(&d, &bits, 8);
                values.push_back(d);
            }
        }
        out.value = values;
        return out;
    }
    if (kind == 5 || kind == 10) {
        std::vector<double> values;
        for (uint32_t i = 0; i < number; ++i) {
            const uint32_t a = r.u32(start + i * 8);
            const uint32_t b = r.u32(start + i * 8 + 4);
            // Separate casts: `kind == 10 ? int32_t : uint32_t` would make both unsigned.
            double num, den;
            if (kind == 10) {
                num = static_cast<double>(static_cast<int32_t>(a));
                den = static_cast<double>(static_cast<int32_t>(b));
            } else {
                num = static_cast<double>(a);
                den = static_cast<double>(b);
            }
            values.push_back(den != 0 ? num / den : std::nan(""));
        }
        out.value = values;
        return out;
    }
    return std::nullopt;
}

void readIfd(const Reader &r, size_t offset, TagMap &out, bool allTags) {
    if (offset + 2 > r.size) return;
    const uint16_t count = r.u16(offset);
    if (count > 512) return;
    for (uint16_t index = 0; index < count; ++index) {
        const size_t entry = offset + 2 + static_cast<size_t>(index) * 12;
        if (entry + 12 > r.size) return;
        const int tag = r.u16(entry);
        const int kind = r.u16(entry + 2);
        const uint32_t number = r.u32(entry + 4);
        if (!allTags && !wanted().count(tag) && tag != TAG_EXIF_IFD) continue;
        const int size = typeSize(kind);
        if (size == 0 || number > 4096) continue;
        const size_t total = static_cast<size_t>(size) * number;
        const size_t start = total <= 4 ? entry + 8 : r.u32(entry + 8);
        if (start + total > r.size) continue;
        if (auto value = decode(r, kind, number, start)) {
            out[tag] = *value;
        }
    }
}

std::optional<Reader> header(const uint8_t *data, size_t size) {
    if (size < 8) return std::nullopt;
    if (data[0] == 'I' && data[1] == 'I') return Reader{data, size, true};
    if (data[0] == 'M' && data[1] == 'M') return Reader{data, size, false};
    return std::nullopt;
}

}  // namespace

std::optional<int64_t> TagValue::firstInt() const {
    if (auto v = std::get_if<std::vector<int64_t>>(&value); v && !v->empty()) return (*v)[0];
    return std::nullopt;
}

std::optional<double> TagValue::firstNumber() const {
    if (auto v = std::get_if<std::vector<int64_t>>(&value); v && !v->empty()) return static_cast<double>((*v)[0]);
    if (auto v = std::get_if<std::vector<double>>(&value); v && !v->empty() && !std::isnan((*v)[0])) return (*v)[0];
    return std::nullopt;
}

std::optional<std::string> TagValue::text() const {
    if (auto v = std::get_if<std::string>(&value)) return *v;
    return std::nullopt;
}

TagMap parseTiffTags(const uint8_t *data, size_t size) {
    auto r = header(data, size);
    if (!r) return {};
    const uint32_t first = r->u32(4);
    if (first < 8 || first + 2 > size) return {};
    TagMap tags;
    readIfd(*r, first, tags, false);
    auto exif = tags.find(TAG_EXIF_IFD);
    if (exif != tags.end()) {
        const auto offset = exif->second.firstInt();
        tags.erase(exif);
        if (offset && *offset >= 8 && static_cast<size_t>(*offset) < size) {
            readIfd(*r, static_cast<size_t>(*offset), tags, false);
        }
    }
    return tags;
}

TagMap readTiffTags(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::vector<uint8_t> data(HEADER_BYTES);
    file.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<size_t>(file.gcount()));
    return parseTiffTags(data.data(), data.size());
}

std::optional<int> exifOrientation(const std::vector<uint8_t> &exif) {
    const uint8_t *data = exif.data();
    size_t size = exif.size();
    if (size >= 6 && std::memcmp(data, "Exif\0\0", 6) == 0) {
        data += 6;
        size -= 6;
    }
    auto r = header(data, size);
    if (!r) return std::nullopt;
    const uint32_t first = r->u32(4);
    if (first + 2 > size) return std::nullopt;
    TagMap tags;
    readIfd(*r, first, tags, true);
    auto it = tags.find(TAG_ORIENTATION);
    if (it == tags.end() || !it->second.isInt()) return std::nullopt;
    return static_cast<int>(*it->second.firstInt());
}

std::optional<int> xmpOrientation(const std::vector<uint8_t> &xmp) {
    static const std::regex pattern(R"(tiff:Orientation(="|>)([0-9]))");
    const std::string text(xmp.begin(), xmp.end());
    std::smatch match;
    if (std::regex_search(text, match, pattern)) {
        return match[2].str()[0] - '0';
    }
    return std::nullopt;
}

}  // namespace fpk::img
