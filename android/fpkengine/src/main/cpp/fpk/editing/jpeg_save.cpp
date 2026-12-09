#include "jpeg_save.h"

#include "jpeg_file.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

#include <csetjmp>
#include <zlib.h>

extern "C" {
#include <jpeglib.h>
}

namespace fpk::edit {

namespace {

constexpr int kOrientation = 0x0112;
constexpr int kExifIfd = 0x8769;
constexpr int kGpsIfd = 0x8825;
constexpr int kInteropIfd = 0xA005;
constexpr unsigned kMarkerLimit = 65533;

struct TagSpec {
    int tag;
    int type;
    int length;  // -1 is Pillow's None
};

struct Spec {
    int type = 0;
    int length = -1;
    bool known = false;
};

const TagSpec kIfd0[] = {
    {254, 4, 1},     {255, 3, 1},     {256, 4, 1},     {257, 4, 1},     {258, 3, 0},     {259, 3, 1},
    {262, 3, 1},     {263, 3, 1},     {264, 3, 1},     {265, 3, 1},     {266, 3, 1},     {269, 2, 1},
    {270, 2, 1},     {271, 2, 1},     {272, 2, 1},     {273, 4, 0},     {274, 3, 1},     {277, 3, 1},
    {278, 4, 1},     {279, 4, 0},     {280, 3, 0},     {281, 3, 0},     {282, 5, 1},     {283, 5, 1},
    {284, 3, 1},     {285, 2, 1},     {286, 5, 1},     {287, 5, 1},     {288, 4, 1},     {289, 4, 1},
    {290, 3, 1},     {291, 3, 0},     {292, 4, 1},     {293, 4, 1},     {296, 3, 1},     {297, 3, 2},
    {301, 3, 0},     {305, 2, 1},     {306, 2, 1},     {315, 2, 1},     {316, 2, 1},     {317, 3, 1},
    {318, 5, 2},     {319, 5, 6},     {320, 3, 0},     {321, 3, 2},     {322, 4, 1},     {323, 4, 1},
    {324, 4, 0},     {325, 4, 0},     {330, 4, 0},     {332, 3, 1},     {333, 2, 1},     {334, 3, 1},
    {336, 3, 0},     {337, 2, 1},     {338, 3, 0},     {339, 3, 0},     {340, 12, 0},    {341, 12, 0},
    {342, 3, 6},     {347, 7, 1},     {512, 3, 1},     {513, 4, 1},     {514, 4, 1},     {515, 3, 1},
    {517, 3, 0},     {518, 3, 0},     {519, 4, 0},     {520, 4, 0},     {521, 4, 0},     {529, 5, 3},
    {530, 3, 2},     {531, 3, 1},     {532, 5, 6},     {700, 1, 0},     {32995, 3, 1},   {32996, 3, 0},
    {32997, 4, 1},   {32998, 4, 1},   {33432, 2, 1},   {33723, 7, 1},   {34377, 1, 0},   {34665, 4, 1},
    {34675, 7, 1},   {34853, 4, 1},   {36864, 7, 1},   {37724, 7, 1},   {40960, 7, 1},   {40965, 4, 1},
    {41730, 7, 1},   {45056, 7, 1},   {45057, 4, 1},   {45058, 7, 1},   {45059, 7, 0},   {45060, 4, 1},
    {45313, 4, 1},   {45569, 4, 1},   {45570, 5, 1},   {45571, 5, 1},   {45572, 4, 1},   {45573, 10, 1},
    {45574, 5, 1},   {45575, 10, 1},  {45576, 10, 1},  {45577, 10, 1},  {45578, 10, 1},  {45579, 10, 1},
    {45580, 10, 1},  {45581, 10, 1},  {50741, 3, 1},   {50780, 5, 1},   {50838, 4, 0},   {50839, 7, 1},
};

const TagSpec kExifGroup[] = {
    {36864, 7, 1}, {40960, 7, 1}, {40965, 4, 1}, {41730, 7, 1},
};

const TagSpec kGpsGroup[] = {
    {0, 1, 4},  {1, 2, 2},  {2, 5, 3},  {3, 2, 2},  {4, 5, 3},  {5, 1, 1},  {6, 5, 1},  {7, 5, 3},
    {8, 2, 0},  {9, 2, 2},  {10, 2, 2}, {11, 5, 1}, {12, 2, 2}, {13, 5, 1}, {14, 2, 2}, {15, 5, 1},
    {16, 2, 2}, {17, 5, 1}, {18, 2, 0}, {19, 2, 2}, {20, 5, 3}, {21, 2, 2}, {22, 5, 3}, {23, 2, 2},
    {24, 5, 1}, {25, 2, 2}, {26, 5, 1}, {27, 7, 0}, {28, 7, 0}, {29, 2, 11}, {30, 3, 1},
};

const TagSpec kInteropGroup[] = {{1, 2, 1}, {2, 7, 1}};

const TagSpec *findTag(const TagSpec *table, int count, int tag) {
    int lo = 0;
    int hi = count;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (table[mid].tag < tag) lo = mid + 1;
        else hi = mid;
    }
    if (lo < count && table[lo].tag == tag) return table + lo;
    return nullptr;
}

Spec lookupTag(int tag, int group) {
    const TagSpec *row = nullptr;
    if (group >= 0) {
        if (group == kExifIfd) row = findTag(kExifGroup, 4, tag);
        else if (group == kGpsIfd) row = findTag(kGpsGroup, 31, tag);
        else if (group == kInteropIfd) row = findTag(kInteropGroup, 2, tag);
    } else {
        row = findTag(kIfd0, static_cast<int>(sizeof kIfd0 / sizeof kIfd0[0]), tag);
    }
    if (row == nullptr) return {};
    return Spec{row->type, row->length, true};
}

enum class Kind { Ints, Rats, Bytes, Text, F32, F64 };

struct Value {
    Kind kind = Kind::Ints;
    std::vector<std::int64_t> ints;
    std::vector<std::pair<std::int64_t, std::int64_t>> rats;
    std::vector<std::uint8_t> bytes;
    std::vector<float> f32;
    std::vector<double> f64;
};

using Ifd = std::map<int, Value>;

std::uint16_t read16(const std::uint8_t *p, bool le) {
    return le ? static_cast<std::uint16_t>(p[0] | (p[1] << 8))
              : static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}

std::uint32_t read32(const std::uint8_t *p, bool le) {
    return le ? (std::uint32_t)p[0] | ((std::uint32_t)p[1] << 8) | ((std::uint32_t)p[2] << 16) |
                    ((std::uint32_t)p[3] << 24)
              : ((std::uint32_t)p[0] << 24) | ((std::uint32_t)p[1] << 16) | ((std::uint32_t)p[2] << 8) | p[3];
}

std::int32_t read32s(const std::uint8_t *p, bool le) { return static_cast<std::int32_t>(read32(p, le)); }

void poke16(std::uint8_t *p, std::uint16_t v, bool le) {
    if (le) {
        p[0] = static_cast<std::uint8_t>(v);
        p[1] = static_cast<std::uint8_t>(v >> 8);
    } else {
        p[0] = static_cast<std::uint8_t>(v >> 8);
        p[1] = static_cast<std::uint8_t>(v);
    }
}

void poke32(std::uint8_t *p, std::uint32_t v, bool le) {
    if (le) {
        p[0] = static_cast<std::uint8_t>(v);
        p[1] = static_cast<std::uint8_t>(v >> 8);
        p[2] = static_cast<std::uint8_t>(v >> 16);
        p[3] = static_cast<std::uint8_t>(v >> 24);
    } else {
        p[0] = static_cast<std::uint8_t>(v >> 24);
        p[1] = static_cast<std::uint8_t>(v >> 16);
        p[2] = static_cast<std::uint8_t>(v >> 8);
        p[3] = static_cast<std::uint8_t>(v);
    }
}

void write16(std::vector<std::uint8_t> &o, std::uint16_t v, bool le) {
    if (le) {
        o.push_back(static_cast<std::uint8_t>(v));
        o.push_back(static_cast<std::uint8_t>(v >> 8));
    } else {
        o.push_back(static_cast<std::uint8_t>(v >> 8));
        o.push_back(static_cast<std::uint8_t>(v));
    }
}

void write32(std::vector<std::uint8_t> &o, std::uint32_t v, bool le) {
    if (le) {
        o.push_back(static_cast<std::uint8_t>(v));
        o.push_back(static_cast<std::uint8_t>(v >> 8));
        o.push_back(static_cast<std::uint8_t>(v >> 16));
        o.push_back(static_cast<std::uint8_t>(v >> 24));
    } else {
        o.push_back(static_cast<std::uint8_t>(v >> 24));
        o.push_back(static_cast<std::uint8_t>(v >> 16));
        o.push_back(static_cast<std::uint8_t>(v >> 8));
        o.push_back(static_cast<std::uint8_t>(v));
    }
}

int unitSize(int type) {
    switch (type) {
        case 1:
        case 2:
        case 6:
        case 7:
            return 1;
        case 3:
        case 8:
            return 2;
        case 4:
        case 9:
        case 11:
        case 13:
            return 4;
        case 5:
        case 10:
        case 12:
        case 16:
            return 8;
        default:
            return 0;
    }
}

std::int64_t gcd64(std::int64_t a, std::int64_t b) {
    a = std::llabs(a);
    b = std::llabs(b);
    while (b != 0) {
        const std::int64_t t = a % b;
        a = b;
        b = t;
    }
    return a == 0 ? 1 : a;
}

// Fraction(num, den) reduced, sign on the numerator. den 0 stays 0/0 or n/0.
std::pair<std::int64_t, std::int64_t> reduceRational(std::int64_t num, std::int64_t den) {
    if (den < 0) {
        num = -num;
        den = -den;
    }
    if (den == 0) return {num, 0};
    const std::int64_t g = gcd64(num, den);
    return {num / g, den / g};
}

int chooseType(const Spec &spec, const Value &value) {
    if (spec.known && spec.type != 0) return spec.type;
    if (value.kind == Kind::Rats) {
        for (const auto &r : value.rats) {
            if (r.first < 0) return 10;
        }
        return 5;
    }
    if (value.kind == Kind::Ints) {
        bool asShort = true;
        bool asSignedShort = true;
        bool asLong = true;
        for (const std::int64_t n : value.ints) {
            if (!(n >= 0 && n < 65536)) asShort = false;
            if (!(-32768 < n && n < 32768)) asSignedShort = false;
            if (n < 0) asLong = false;
        }
        if (asShort) return 3;
        if (asSignedShort) return 8;
        if (asLong) return 4;
        return 9;
    }
    if (value.kind == Kind::F32 || value.kind == Kind::F64) return 12;
    if (value.kind == Kind::Text) return 2;
    return 1;
}

Value intsValue(std::vector<std::int64_t> v) {
    Value out;
    out.kind = Kind::Ints;
    out.ints = std::move(v);
    return out;
}

Value ratsValue(std::vector<std::pair<std::int64_t, std::int64_t>> v) {
    Value out;
    out.kind = Kind::Rats;
    out.rats = std::move(v);
    return out;
}

Value bytesValue(std::vector<std::uint8_t> v) {
    Value out;
    out.kind = Kind::Bytes;
    out.bytes = std::move(v);
    return out;
}

void truncateLength(Value &value, const Spec &spec, int fileType) {
    if (!spec.known || spec.length != 1 || fileType == 1) return;
    if (value.kind == Kind::Ints && value.ints.size() > 1) value.ints.resize(1);
    if (value.kind == Kind::Rats && value.rats.size() > 1) value.rats.resize(1);
    if (value.kind == Kind::F32 && value.f32.size() > 1) value.f32.resize(1);
    if (value.kind == Kind::F64 && value.f64.size() > 1) value.f64.resize(1);
}

// ImageFileDirectory_v2.load. A short read ends the directory and keeps tags already stored.
// group is -1 for IFD0. Pillow's TagInfo.length truncates a length-1 tag on the way in.
Ifd loadIfd(const std::uint8_t *data, std::size_t size, std::size_t pos, bool le, int group) {
    Ifd tags;
    if (pos + 2 > size) return tags;
    const int count = read16(data + pos, le);
    pos += 2;
    for (int i = 0; i < count; ++i) {
        if (pos + 12 > size) break;
        const int tag = read16(data + pos, le);
        const int type = read16(data + pos + 2, le);
        const std::uint32_t n = read32(data + pos + 4, le);
        const std::uint8_t *inlineBytes = data + pos + 8;
        pos += 12;
        const int unit = unitSize(type);
        if (unit == 0 || n > (std::numeric_limits<std::size_t>::max() / static_cast<unsigned>(unit))) continue;
        const std::size_t nbytes = static_cast<std::size_t>(n) * static_cast<unsigned>(unit);
        if (nbytes == 0) continue;
        const std::uint8_t *raw = inlineBytes;
        if (nbytes > 4) {
            const std::size_t at = read32(inlineBytes, le);
            if (at > size || nbytes > size - at) continue;
            raw = data + at;
        }
        const Spec spec = lookupTag(tag, group);
        Value value;
        bool ok = true;
        if (type == 2) {
            std::size_t len = nbytes;
            if (len > 0 && raw[len - 1] == 0) --len;
            value.kind = Kind::Text;
            value.bytes.assign(raw, raw + len);
        } else if (type == 1 || type == 7) {
            value = bytesValue(std::vector<std::uint8_t>(raw, raw + nbytes));
        } else if (type == 5 || type == 10) {
            value.kind = Kind::Rats;
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint8_t *p = raw + static_cast<std::size_t>(k) * 8;
                if (type == 5) value.rats.emplace_back(read32(p, le), read32(p + 4, le));
                else value.rats.emplace_back(read32s(p, le), read32s(p + 4, le));
            }
        } else if (type == 11) {
            value.kind = Kind::F32;
            for (std::uint32_t k = 0; k < n; ++k) {
                float f = 0;
                std::uint32_t bits = read32(raw + static_cast<std::size_t>(k) * 4, le);
                std::memcpy(&f, &bits, 4);
                value.f32.push_back(f);
            }
        } else if (type == 12) {
            value.kind = Kind::F64;
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint8_t *p = raw + static_cast<std::size_t>(k) * 8;
                std::uint64_t bits = 0;
                for (int b = 0; b < 8; ++b) {
                    const int shift = le ? b * 8 : (7 - b) * 8;
                    bits |= static_cast<std::uint64_t>(p[b]) << shift;
                }
                double d = 0;
                std::memcpy(&d, &bits, 8);
                value.f64.push_back(d);
            }
        } else if (type == 6 || type == 8 || type == 9 || type == 3 || type == 4 || type == 13 || type == 16) {
            value.kind = Kind::Ints;
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint8_t *p = raw + static_cast<std::size_t>(k) * static_cast<unsigned>(unit);
                if (type == 6) value.ints.push_back(static_cast<std::int8_t>(p[0]));
                else if (type == 3) value.ints.push_back(read16(p, le));
                else if (type == 8) value.ints.push_back(static_cast<std::int16_t>(read16(p, le)));
                else if (type == 4 || type == 13) value.ints.push_back(read32(p, le));
                else if (type == 9) value.ints.push_back(read32s(p, le));
                else {
                    std::uint64_t bits = 0;
                    for (int b = 0; b < 8; ++b) {
                        const int shift = le ? b * 8 : (7 - b) * 8;
                        bits |= static_cast<std::uint64_t>(p[b]) << shift;
                    }
                    if (bits > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                        ok = false;
                        break;
                    }
                    value.ints.push_back(static_cast<std::int64_t>(bits));
                }
            }
        } else {
            ok = false;
        }
        if (!ok) continue;
        truncateLength(value, spec, type);
        tags[tag] = std::move(value);
    }
    return tags;
}

bool integerType(int type) {
    return type == 3 || type == 4 || type == 6 || type == 8 || type == 9 || type == 13 || type == 16;
}

std::vector<std::uint8_t> payloadFor(int type, const Value &value, bool le) {
    std::vector<std::uint8_t> data;
    if (type == 1 || type == 7) {
        if (value.kind == Kind::Bytes) return value.bytes;
        if (value.kind == Kind::Ints) {
            for (const std::int64_t n : value.ints) {
                if (n < 0 || n > 255) throw std::runtime_error("NOT-PORTED: EXIF byte tag out of range");
                data.push_back(static_cast<std::uint8_t>(n));
            }
            return data;
        }
        throw std::runtime_error("NOT-PORTED: EXIF byte tag value kind");
    }
    if (type == 2) {
        if (value.kind != Kind::Text && value.kind != Kind::Bytes) {
            throw std::runtime_error("NOT-PORTED: EXIF ASCII tag value kind");
        }
        const std::vector<std::uint8_t> &src = value.bytes;
        data.reserve(src.size() + 1);
        for (const std::uint8_t b : src) data.push_back(b > 127 ? static_cast<std::uint8_t>('?') : b);
        data.push_back(0);
        return data;
    }
    if (type == 5 || type == 10) {
        if (value.kind != Kind::Rats) throw std::runtime_error("NOT-PORTED: EXIF rational tag value kind");
        const std::uint32_t lim = type == 5 ? 0xffffffffu : 0x7fffffffu;
        for (const auto &r : value.rats) {
            const auto reduced = reduceRational(r.first, r.second);
            if (type == 5) {
                if (reduced.first < 0 || static_cast<std::uint64_t>(reduced.first) > lim ||
                    static_cast<std::uint64_t>(reduced.second) > lim) {
                    throw std::runtime_error("NOT-PORTED: EXIF rational does not fit");
                }
                write32(data, static_cast<std::uint32_t>(reduced.first), le);
                write32(data, static_cast<std::uint32_t>(reduced.second), le);
            } else {
                if (reduced.first < -static_cast<std::int64_t>(lim) - 1 || reduced.first > static_cast<std::int64_t>(lim) ||
                    reduced.second < 0 || static_cast<std::uint64_t>(reduced.second) > lim) {
                    throw std::runtime_error("NOT-PORTED: EXIF signed rational does not fit");
                }
                write32(data, static_cast<std::uint32_t>(static_cast<std::int32_t>(reduced.first)), le);
                write32(data, static_cast<std::uint32_t>(static_cast<std::int32_t>(reduced.second)), le);
            }
        }
        return data;
    }
    if (type == 11 || type == 12) {
        auto putF32 = [&](float f) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &f, 4);
            write32(data, bits, le);
        };
        auto putF64 = [&](double d) {
            std::uint64_t bits = 0;
            std::memcpy(&bits, &d, 8);
            for (int b = 0; b < 8; ++b) {
                const int shift = le ? b * 8 : (7 - b) * 8;
                data.push_back(static_cast<std::uint8_t>(bits >> shift));
            }
        };
        if (value.kind == Kind::F32) {
            for (const float f : value.f32) {
                if (type == 11) putF32(f);
                else putF64(static_cast<double>(f));
            }
            return data;
        }
        if (value.kind == Kind::F64) {
            for (const double d : value.f64) {
                if (type == 12) putF64(d);
                else putF32(static_cast<float>(d));
            }
            return data;
        }
        throw std::runtime_error("NOT-PORTED: EXIF float tag value kind");
    }
    if (!integerType(type) || value.kind != Kind::Ints) {
        throw std::runtime_error("NOT-PORTED: EXIF tag type does not match its value");
    }
    for (const std::int64_t n : value.ints) {
        if (type == 3) {
            if (n < 0 || n > 65535) throw std::runtime_error("NOT-PORTED: EXIF short out of range");
            write16(data, static_cast<std::uint16_t>(n), le);
        } else if (type == 8) {
            if (n < -32768 || n > 32767) throw std::runtime_error("NOT-PORTED: EXIF signed short out of range");
            write16(data, static_cast<std::uint16_t>(static_cast<std::int16_t>(n)), le);
        } else if (type == 4 || type == 13) {
            if (n < 0 || static_cast<std::uint64_t>(n) > 0xffffffffu) {
                throw std::runtime_error("NOT-PORTED: EXIF long out of range");
            }
            write32(data, static_cast<std::uint32_t>(n), le);
        } else if (type == 9) {
            if (n < static_cast<std::int64_t>(-2147483647 - 1) || n > 2147483647) {
                throw std::runtime_error("NOT-PORTED: EXIF signed long out of range");
            }
            write32(data, static_cast<std::uint32_t>(static_cast<std::int32_t>(n)), le);
        } else if (type == 6) {
            if (n < -128 || n > 127) throw std::runtime_error("NOT-PORTED: EXIF signed byte out of range");
            data.push_back(static_cast<std::uint8_t>(static_cast<std::int8_t>(n)));
        } else if (type == 16) {
            if (n < 0) throw std::runtime_error("NOT-PORTED: EXIF long8 out of range");
            const auto u = static_cast<std::uint64_t>(n);
            for (int b = 0; b < 8; ++b) {
                const int shift = le ? b * 8 : (7 - b) * 8;
                data.push_back(static_cast<std::uint8_t>(u >> shift));
            }
        }
    }
    return data;
}

struct Placed {
    int tag = 0;
    int type = 0;
    std::uint32_t count = 0;
    bool inl = false;
    std::vector<std::uint8_t> bytes;
};

// ImageFileDirectory_v2.tobytes, placed at absolute TIFF offset `at`.
// Exif and GPS pointers in IFD0, and Interop inside the Exif IFD, are rewritten as nested IFDs.
std::vector<std::uint8_t> renderIfd(const Ifd &tags, std::uint32_t at, bool le, int group, const std::uint8_t *base,
                                    std::size_t baseSize, int depth) {
    if (depth > 4) throw std::runtime_error("NOT-PORTED: EXIF IFD nested more than 4 deep");
    std::vector<Placed> placed;
    placed.reserve(tags.size());
    const auto dirSize = static_cast<std::uint32_t>(2 + tags.size() * 12 + 4);
    std::uint32_t cursor = at + dirSize;
    for (const auto &item : tags) {
        const int tag = item.first;
        const Value &value = item.second;
        const bool nest = (group < 0 && (tag == kExifIfd || tag == kGpsIfd) && value.kind == Kind::Ints &&
                           value.ints.size() == 1) ||
                          (group == kExifIfd && tag == kInteropIfd && value.kind == Kind::Ints && value.ints.size() == 1);
        Placed row;
        row.tag = tag;
        if (nest) {
            const auto offset = value.ints[0];
            Ifd child;
            if (offset >= 0) child = loadIfd(base, baseSize, static_cast<std::size_t>(offset), le, tag == kInteropIfd ? kInteropIfd : tag);
            auto blob = renderIfd(child, cursor, le, tag == kInteropIfd ? kInteropIfd : tag, base, baseSize, depth + 1);
            if (blob.size() & 1) blob.push_back(0);
            row.type = 4;
            row.count = 1;
            row.inl = false;
            row.bytes = std::move(blob);
            cursor += static_cast<std::uint32_t>(row.bytes.size());
        } else {
            const int type = chooseType(lookupTag(tag, group), value);
            auto blob = payloadFor(type, value, le);
            row.type = type;
            if (type == 1 || type == 2 || type == 7) row.count = static_cast<std::uint32_t>(blob.size());
            else if (value.kind == Kind::Rats) row.count = static_cast<std::uint32_t>(value.rats.size());
            else if (value.kind == Kind::F32) row.count = static_cast<std::uint32_t>(value.f32.size());
            else if (value.kind == Kind::F64) row.count = static_cast<std::uint32_t>(value.f64.size());
            else row.count = static_cast<std::uint32_t>(value.ints.size());
            if (blob.size() <= 4) {
                blob.resize(4, 0);
                row.inl = true;
            } else {
                if (blob.size() & 1) blob.push_back(0);
                row.inl = false;
                cursor += static_cast<std::uint32_t>(blob.size());
            }
            row.bytes = std::move(blob);
        }
        placed.push_back(std::move(row));
    }
    // TiffImagePlugin.ImageFileDirectory_v2.tobytes adds the end-of-IFD offset
    // to tag 273 (StripOffsets) after the auxiliary block is placed.
    for (Placed &row : placed) {
        if (row.tag != 273) continue;
        if (row.type != 3 && row.type != 4) {
            throw std::runtime_error("NOT-PORTED: StripOffsets type");
        }
        const int unit = row.type == 4 ? 4 : 2;
        const std::size_t nbytes = static_cast<std::size_t>(row.count) * static_cast<unsigned>(unit);
        if (row.bytes.size() < nbytes) throw std::runtime_error("NOT-PORTED: StripOffsets size");
        for (std::uint32_t i = 0; i < row.count; ++i) {
            std::uint8_t *p = row.bytes.data() + static_cast<std::size_t>(i) * static_cast<unsigned>(unit);
            const std::uint64_t v = (unit == 4 ? read32(p, le) : read16(p, le)) + static_cast<std::uint64_t>(cursor);
            if (row.type == 3 && v > 65535) throw std::runtime_error("NOT-PORTED: StripOffsets short overflow");
            if (v > 0xffffffffu) throw std::runtime_error("NOT-PORTED: StripOffsets overflow");
            if (unit == 4) poke32(p, static_cast<std::uint32_t>(v), le);
            else poke16(p, static_cast<std::uint16_t>(v), le);
        }
    }
    std::vector<std::uint8_t> out;
    write16(out, static_cast<std::uint16_t>(placed.size()), le);
    std::uint32_t aux = at + dirSize;
    for (const Placed &row : placed) {
        write16(out, static_cast<std::uint16_t>(row.tag), le);
        write16(out, static_cast<std::uint16_t>(row.type), le);
        write32(out, row.count, le);
        if (row.inl) out.insert(out.end(), row.bytes.begin(), row.bytes.end());
        else {
            write32(out, aux, le);
            aux += static_cast<std::uint32_t>(row.bytes.size());
        }
    }
    write32(out, 0, le);
    for (const Placed &row : placed) {
        if (!row.inl) out.insert(out.end(), row.bytes.begin(), row.bytes.end());
    }
    return out;
}

bool xmpHasOrientation(const std::uint8_t *data, std::size_t size) {
    const char key[] = "tiff:Orientation";
    constexpr std::size_t n = sizeof key - 1;
    if (size < n + 2) return false;
    for (std::size_t i = 0; i + n + 2 <= size; ++i) {
        if (std::memcmp(data + i, key, n) != 0) continue;
        const std::uint8_t a = data[i + n];
        const std::uint8_t b = data[i + n + 1];
        if (a == '=' && b == '"' && i + n + 2 < size && data[i + n + 2] >= '0' && data[i + n + 2] <= '9') return true;
        if (a == '>' && b >= '0' && b <= '9') return true;
    }
    return false;
}

std::vector<std::uint8_t> inflateBytes(const std::uint8_t *data, std::size_t size) {
    if (size == 0) return {};
    z_stream stream{};
    stream.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(data));
    stream.avail_in = static_cast<uInt>(size);
    if (inflateInit(&stream) != Z_OK) throw std::runtime_error("NOT-PORTED: EXIF XMP zlib header");
    std::vector<std::uint8_t> out;
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
        const std::size_t at = out.size();
        out.resize(at + 65536);
        stream.next_out = out.data() + at;
        stream.avail_out = 65536;
        rc = inflate(&stream, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            inflateEnd(&stream);
            throw std::runtime_error("NOT-PORTED: EXIF XMP zlib data");
        }
        out.resize(at + (65536 - stream.avail_out));
        if (out.size() > 32u * 1024u * 1024u) {
            inflateEnd(&stream);
            throw std::runtime_error("NOT-PORTED: EXIF XMP zlib too large");
        }
    }
    inflateEnd(&stream);
    return out;
}

bool parsePng(const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &exif, std::vector<std::uint8_t> &xmp) {
    if (size < 8 || std::memcmp(data, "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    std::size_t pos = 8;
    while (pos + 12 <= size) {
        const std::uint32_t len = read32(data + pos, false);
        if (static_cast<std::size_t>(len) > size - (pos + 12)) break;
        const char *type = reinterpret_cast<const char *>(data + pos + 4);
        const std::uint8_t *body = data + pos + 8;
        if (std::memcmp(type, "eXIf", 4) == 0) {
            exif = {static_cast<std::uint8_t>('E'), static_cast<std::uint8_t>('x'), static_cast<std::uint8_t>('i'),
                    static_cast<std::uint8_t>('f'), 0, 0};
            exif.insert(exif.end(), body, body + len);
        } else if (std::memcmp(type, "tEXt", 4) == 0 || std::memcmp(type, "zTXt", 4) == 0 || std::memcmp(type, "iTXt", 4) == 0) {
            const auto *end = body + len;
            const auto *nul = std::find(body, end, 0);
            if (nul != end) {
                const std::string key(reinterpret_cast<const char *>(body), reinterpret_cast<const char *>(nul));
                std::vector<std::uint8_t> text;
                if (std::memcmp(type, "tEXt", 4) == 0) {
                    text.assign(nul + 1, end);
                } else if (std::memcmp(type, "zTXt", 4) == 0 && nul + 2 <= end) {
                    text = inflateBytes(nul + 2, static_cast<std::size_t>(end - (nul + 2)));
                } else if (std::memcmp(type, "iTXt", 4) == 0 && nul + 3 <= end) {
                    const int flag = nul[1];
                    const std::uint8_t *p = nul + 3;
                    for (int k = 0; k < 2 && p < end; ++k) p = std::find(p, end, 0), p += (p < end);
                    if (p > end) p = end;
                    if (flag) text = inflateBytes(p, static_cast<std::size_t>(end - p));
                    else text.assign(p, end);
                }
                if (key == "XML:com.adobe.xmp" || (xmp.empty() && key == "xmp")) xmp = std::move(text);
            }
        }
        pos += 12u + len;
    }
    return true;
}

bool parseWebp(const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &exif, std::vector<std::uint8_t> &xmp) {
    if (size < 12 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WEBP", 4) != 0) return false;
    std::size_t pos = 12;
    while (pos + 8 <= size) {
        char id[5] = {};
        std::memcpy(id, data + pos, 4);
        const std::uint32_t len = read32(data + pos + 4, true);
        if (static_cast<std::size_t>(len) > size - (pos + 8)) break;
        const std::uint8_t *body = data + pos + 8;
        if (std::memcmp(id, "EXIF", 4) == 0) exif.assign(body, body + len);
        else if (std::memcmp(id, "XMP ", 4) == 0) xmp.assign(body, body + len);
        pos += 8u + len + (len & 1u);
    }
    return true;
}

std::vector<std::uint8_t> rewriteExif(const std::uint8_t *tiff, std::size_t size, bool have, bool le, bool endianKnown,
                                      bool xmpOrient) {
    Ifd tags;
    if (have) {
        if (size < 8) throw std::runtime_error("not a TIFF file");
        const bool ii = tiff[0] == 'I' && tiff[1] == 'I';
        const bool mm = tiff[0] == 'M' && tiff[1] == 'M';
        if (!ii && !mm) throw std::runtime_error("not a TIFF file");
        if (tiff[2] == 43) throw std::runtime_error("NOT-PORTED: BigTIFF EXIF");
        le = ii;
        endianKnown = true;
        const std::size_t offset = read32(tiff + 4, le);
        tags = loadIfd(tiff, size, offset, le, -1);
    }
    if (tags.empty() && !xmpOrient) return {};
    Value orient;
    orient.kind = Kind::Ints;
    orient.ints = {1};
    tags[kOrientation] = std::move(orient);
    if (!endianKnown) le = false;
    std::vector<std::uint8_t> out = {'E', 'x', 'i', 'f', 0, 0};
    if (le) {
        out.insert(out.end(), {'I', 'I', 0x2a, 0});
        write32(out, 8, true);
    } else {
        out.insert(out.end(), {'M', 'M', 0, 0x2a});
        write32(out, 8, false);
    }
    const auto ifd = renderIfd(tags, 8, le, -1, have ? tiff : nullptr, have ? size : 0, 0);
    out.insert(out.end(), ifd.begin(), ifd.end());
    return out;
}

// ---- JPEG encoder: JpegEncode.c + JpegImagePlugin._save ----

struct ErrorMgr {
    jpeg_error_mgr pub;
    jmp_buf jump;
};

void onJpegError(j_common_ptr cinfo) {
    auto *err = reinterpret_cast<ErrorMgr *>(cinfo->err);
    std::longjmp(err->jump, 1);
}

struct MemOut {
    jpeg_destination_mgr pub;
    std::vector<std::uint8_t> bytes;
};

void initDest(j_compress_ptr cinfo) {
    auto *dest = reinterpret_cast<MemOut *>(cinfo->dest);
    if (dest->bytes.size() < 4096) dest->bytes.resize(4096);
    dest->pub.next_output_byte = dest->bytes.data();
    dest->pub.free_in_buffer = dest->bytes.size();
}

boolean emptyDest(j_compress_ptr cinfo) {
    auto *dest = reinterpret_cast<MemOut *>(cinfo->dest);
    const std::size_t used = dest->bytes.size() - dest->pub.free_in_buffer;
    dest->bytes.resize(dest->bytes.size() * 2 + 4096);
    dest->pub.next_output_byte = dest->bytes.data() + used;
    dest->pub.free_in_buffer = dest->bytes.size() - used;
    return TRUE;
}

void termDest(j_compress_ptr cinfo) {
    auto *dest = reinterpret_cast<MemOut *>(cinfo->dest);
    const std::size_t used = dest->bytes.size() - dest->pub.free_in_buffer;
    dest->bytes.resize(used);
}

void inject(MemOut &dest, const std::uint8_t *data, std::size_t n) {
    if (n == 0) return;
    if (n > dest.pub.free_in_buffer) {
        const std::size_t used = dest.bytes.size() - dest.pub.free_in_buffer;
        dest.bytes.resize(used + n + 4096);
        dest.pub.next_output_byte = dest.bytes.data() + used;
        dest.pub.free_in_buffer = dest.bytes.size() - used;
    }
    std::memcpy(dest.pub.next_output_byte, data, n);
    dest.pub.next_output_byte += n;
    dest.pub.free_in_buffer -= n;
}

void appendBe16(std::vector<std::uint8_t> &o, unsigned v) {
    o.push_back(static_cast<std::uint8_t>(v >> 8));
    o.push_back(static_cast<std::uint8_t>(v));
}

std::int64_t pythonRound(double value) {
    if (!std::isfinite(value)) throw std::runtime_error("round");
    if (value < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
        value > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        throw std::runtime_error("round");
    }
    const double flo = std::floor(value);
    const double diff = value - flo;
    if (diff > 0.5) return static_cast<std::int64_t>(flo) + 1;
    if (diff < 0.5) return static_cast<std::int64_t>(flo);
    const auto base = static_cast<std::int64_t>(flo);
    if ((base & 1) == 0) return base;
    return base + 1;
}

std::vector<std::uint8_t> buildExtra(const JpegSaveParams &params) {
    std::vector<std::uint8_t> extra = params.extra;
    if (!params.xmp.empty()) {
        constexpr unsigned overhead = 29;
        if (params.xmp.size() > kMarkerLimit - overhead) throw std::runtime_error("XMP data is too long");
        extra.push_back(0xff);
        extra.push_back(0xe1);
        appendBe16(extra, 2 + overhead + static_cast<unsigned>(params.xmp.size()));
        const char hdr[] = "http://ns.adobe.com/xap/1.0/";
        extra.insert(extra.end(), hdr, hdr + 28);
        extra.push_back(0);
        extra.insert(extra.end(), params.xmp.begin(), params.xmp.end());
    }
    if (!params.iccProfile.empty()) {
        constexpr unsigned overhead = 14;
        const unsigned chunk = kMarkerLimit - overhead;
        const auto &icc = params.iccProfile;
        const unsigned parts = static_cast<unsigned>((icc.size() + chunk - 1) / chunk);
        for (unsigned i = 0; i < parts; ++i) {
            const std::size_t at = static_cast<std::size_t>(i) * chunk;
            const std::size_t n = std::min(static_cast<std::size_t>(chunk), icc.size() - at);
            extra.push_back(0xff);
            extra.push_back(0xe2);
            appendBe16(extra, 2 + overhead + static_cast<unsigned>(n));
            const char hdr[] = "ICC_PROFILE";
            extra.insert(extra.end(), hdr, hdr + 11);
            extra.push_back(0);
            extra.push_back(static_cast<std::uint8_t>(i + 1));
            extra.push_back(static_cast<std::uint8_t>(parts));
            extra.insert(extra.end(), icc.begin() + static_cast<std::ptrdiff_t>(at),
                         icc.begin() + static_cast<std::ptrdiff_t>(at + n));
        }
    }
    return extra;
}

using std::uint8_t;
#include "jpeg_save.inc"

}  // namespace

const std::vector<std::uint8_t> &srgbIcc() {
    static const std::vector<std::uint8_t> bytes(kSrgbIcc, kSrgbIcc + sizeof kSrgbIcc);
    return bytes;
}

JpegSaveOptions jpegSaveOptions(const std::uint8_t *exif, std::size_t exifSize) {
    JpegSaveOptions options;
    options.iccProfile = srgbIcc();
    if (exif != nullptr && exifSize > 0) {
        options.exif.assign(exif, exif + exifSize);
        options.hasExif = true;
    }
    return options;
}

std::vector<std::uint8_t> uprightExif(const std::string &path) {
    std::vector<std::uint8_t> file;
    try {
        file = fpk::img::readFile(path);
    } catch (const std::exception &) {
        return {};
    }
    std::vector<std::uint8_t> exif;
    std::vector<std::uint8_t> xmp;
    const std::uint8_t *data = file.data();
    const std::size_t size = file.size();
    try {
        if (size >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) {
            const fpk::img::JpegInfo info = fpk::img::readJpegInfo(data, size);
            exif = info.exif;
            xmp = info.xmp;
        } else if (size >= 8 && std::memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) {
            if (!parsePng(data, size, exif, xmp)) return {};
        } else if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0) {
            if (!parseWebp(data, size, exif, xmp)) return {};
        } else if (size >= 4 && (std::memcmp(data, "II\x2b\x00", 4) == 0 || std::memcmp(data, "MM\x00\x2b", 4) == 0)) {
            throw std::runtime_error("NOT-PORTED: BigTIFF EXIF");
        } else if (size >= 4 && (std::memcmp(data, "II*\x00", 4) == 0 || std::memcmp(data, "MM\x00*", 4) == 0 ||
                                 std::memcmp(data, "II\x00*", 4) == 0 || std::memcmp(data, "MM*\x00", 4) == 0)) {
            exif = file;
        } else {
            return {};
        }
    } catch (const std::runtime_error &err) {
        if (std::strncmp(err.what(), "NOT-PORTED:", 11) == 0) throw;
        return {};
    } catch (const std::exception &) {
        return {};
    }

    std::vector<std::uint8_t> tiff = exif;
    while (tiff.size() >= 6 && std::memcmp(tiff.data(), "Exif\0\0", 6) == 0) tiff.erase(tiff.begin(), tiff.begin() + 6);
    const bool xmpOrient = xmpHasOrientation(xmp.data(), xmp.size());
    if (tiff.empty()) return rewriteExif(nullptr, 0, false, false, false, xmpOrient);
    return rewriteExif(tiff.data(), tiff.size(), true, true, true, xmpOrient);
}

std::vector<std::uint8_t> save(const cv::Mat &image, const JpegSaveParams &params) {
    if (image.dims != 2 || image.depth() != CV_8U) throw std::runtime_error("cannot write mode as JPEG");
    if (image.channels() != 1 && image.channels() != 3) {
        throw std::runtime_error(image.channels() == 4 ? "cannot write mode RGBA as JPEG"
                                                       : "cannot write mode as JPEG");
    }
    if (image.cols <= 0 || image.rows <= 0) throw std::runtime_error("cannot write mode as JPEG");
    if (params.streamtype != 0) {
        throw std::runtime_error("NOT-PORTED: JPEG streamtype other than interchange");
    }
    if (params.subsampling < -1 || params.subsampling > 2) throw std::runtime_error("Invalid subsampling setting");
    if (!params.qtables.empty() && (params.qtables.size() > 4)) {
        throw std::runtime_error("None or too many quantization tables");
    }
    for (const auto &table : params.qtables) {
        if (table.size() != 64) throw std::runtime_error("Invalid quantization table");
    }
    if (params.exif.size() > kMarkerLimit) throw std::runtime_error("EXIF data is too long");
    const std::vector<std::uint8_t> extra = buildExtra(params);
    const bool gray = image.channels() == 1;
    const int dpiX = static_cast<int>(pythonRound(params.xDpi));
    const int dpiY = static_cast<int>(pythonRound(params.yDpi));
#ifdef JCS_EXT_RGBX
    const int sample = gray ? 1 : 4;
#else
    const int sample = gray ? 1 : 3;
#endif
    std::vector<std::uint8_t> line(static_cast<std::size_t>(image.cols) * static_cast<unsigned>(sample));

    jpeg_compress_struct cinfo{};
    ErrorMgr err{};
    MemOut dest;
    cinfo.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = onJpegError;
    if (setjmp(err.jump)) {
        jpeg_destroy_compress(&cinfo);
        throw std::runtime_error("JPEG encode failed");
    }
    jpeg_create_compress(&cinfo);
    dest.pub.init_destination = initDest;
    dest.pub.empty_output_buffer = emptyDest;
    dest.pub.term_destination = termDest;
    cinfo.dest = &dest.pub;

    cinfo.image_width = static_cast<JDIMENSION>(image.cols);
    cinfo.image_height = static_cast<JDIMENSION>(image.rows);
#ifdef JCS_EXT_RGBX
    cinfo.input_components = gray ? 1 : 4;
    cinfo.in_color_space = gray ? JCS_GRAYSCALE : JCS_EXT_RGBX;
#else
    cinfo.input_components = gray ? 1 : 3;
    cinfo.in_color_space = gray ? JCS_GRAYSCALE : JCS_RGB;
#endif
    jpeg_set_defaults(&cinfo);

    if (params.keepRgb) {
        const bool rgb = cinfo.in_color_space == JCS_RGB
#ifdef JCS_EXT_RGBX
                         || cinfo.in_color_space == JCS_EXT_RGBX
#endif
            ;
        if (rgb) {
            if (params.subsampling != -1 && params.subsampling != 0) {
                jpeg_destroy_compress(&cinfo);
                throw std::runtime_error("Invalid subsampling setting");
            }
            jpeg_set_colorspace(&cinfo, JCS_RGB);
        }
    }

    if (!params.qtables.empty()) {
        int quality = 50;
        boolean force = FALSE;
        if (params.quality != -1) {
            quality = params.quality;
            force = TRUE;
        }
        const int scale = jpeg_quality_scaling(quality);
        int last = 0;
        for (int i = 0; i < static_cast<int>(params.qtables.size()); ++i) {
            jpeg_add_quant_table(&cinfo, i, params.qtables[static_cast<std::size_t>(i)].data(), scale, force);
            cinfo.comp_info[i].quant_tbl_no = i;
            last = i;
        }
        if (params.qtables.size() == 1) jpeg_add_quant_table(&cinfo, 1, params.qtables[0].data(), scale, force);
        for (int i = last; i < cinfo.num_components; ++i) cinfo.comp_info[i].quant_tbl_no = last;
    } else if (params.quality != -1) {
        jpeg_set_quality(&cinfo, params.quality, TRUE);
    }

    if (params.subsampling == 0) {
        cinfo.comp_info[0].h_samp_factor = 1;
        cinfo.comp_info[0].v_samp_factor = 1;
        cinfo.comp_info[1].h_samp_factor = 1;
        cinfo.comp_info[1].v_samp_factor = 1;
        cinfo.comp_info[2].h_samp_factor = 1;
        cinfo.comp_info[2].v_samp_factor = 1;
    } else if (params.subsampling == 1) {
        cinfo.comp_info[0].h_samp_factor = 2;
        cinfo.comp_info[0].v_samp_factor = 1;
        cinfo.comp_info[1].h_samp_factor = 1;
        cinfo.comp_info[1].v_samp_factor = 1;
        cinfo.comp_info[2].h_samp_factor = 1;
        cinfo.comp_info[2].v_samp_factor = 1;
    } else if (params.subsampling == 2) {
        cinfo.comp_info[0].h_samp_factor = 2;
        cinfo.comp_info[0].v_samp_factor = 2;
        cinfo.comp_info[1].h_samp_factor = 1;
        cinfo.comp_info[1].v_samp_factor = 1;
        cinfo.comp_info[2].h_samp_factor = 1;
        cinfo.comp_info[2].v_samp_factor = 1;
    }
    if (params.progressive) jpeg_simple_progression(&cinfo);
    cinfo.smoothing_factor = params.smooth;
    cinfo.optimize_coding = params.optimize ? TRUE : FALSE;
    cinfo.restart_interval = static_cast<unsigned>(params.restartMarkerBlocks);
    cinfo.restart_in_rows = params.restartMarkerRows;
    if (dpiX > 0 && dpiY > 0) {
        cinfo.write_JFIF_header = TRUE;
        cinfo.density_unit = 1;
        cinfo.X_density = static_cast<UINT16>(dpiX);
        cinfo.Y_density = static_cast<UINT16>(dpiY);
    }
    jpeg_start_compress(&cinfo, TRUE);
    if (!params.exif.empty()) {
        jpeg_write_marker(&cinfo, JPEG_APP0 + 1, params.exif.data(), static_cast<unsigned>(params.exif.size()));
    }
    inject(dest, extra.data(), extra.size());
    if (params.hasComment && !params.comment.empty()) {
        jpeg_write_marker(&cinfo, JPEG_COM, params.comment.data(), static_cast<unsigned>(params.comment.size()));
    }

    const int width = image.cols;
    while (cinfo.next_scanline < cinfo.image_height) {
        const int y = static_cast<int>(cinfo.next_scanline);
        const std::uint8_t *src = image.ptr<std::uint8_t>(y);
        if (gray) {
            std::memcpy(line.data(), src, static_cast<std::size_t>(width));
        } else {
            for (int x = 0; x < width; ++x) {
#ifdef JCS_EXT_RGBX
                line[static_cast<std::size_t>(x) * 4] = src[x * 3];
                line[static_cast<std::size_t>(x) * 4 + 1] = src[x * 3 + 1];
                line[static_cast<std::size_t>(x) * 4 + 2] = src[x * 3 + 2];
                line[static_cast<std::size_t>(x) * 4 + 3] = 0;
#else
                line[static_cast<std::size_t>(x) * 3] = src[x * 3];
                line[static_cast<std::size_t>(x) * 3 + 1] = src[x * 3 + 1];
                line[static_cast<std::size_t>(x) * 3 + 2] = src[x * 3 + 2];
#endif
            }
        }
        JSAMPROW row = line.data();
        if (jpeg_write_scanlines(&cinfo, &row, 1) != 1) {
            jpeg_destroy_compress(&cinfo);
            throw std::runtime_error("JPEG encode failed");
        }
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    return dest.bytes;
}

std::vector<std::uint8_t> save(const cv::Mat &image, int quality, bool optimize, const JpegSaveOptions &options) {
    JpegSaveParams params;
    params.quality = quality;
    params.optimize = optimize;
    params.iccProfile = options.iccProfile;
    if (options.hasExif) params.exif = options.exif;
    return save(image, params);
}

}  // namespace fpk::edit
