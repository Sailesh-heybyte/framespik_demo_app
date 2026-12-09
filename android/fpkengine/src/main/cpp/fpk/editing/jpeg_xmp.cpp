#include "jpeg_xmp.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif

namespace fpk::edit {

namespace {

// jpeg_xmp.py: XMP_HEADER, EXIF_HEADER, MPF_HEADER. Lengths include the NULs.
constexpr std::uint8_t kXmpHeader[] = {'h', 't', 't', 'p', ':', '/', '/', 'n', 's', '.', 'a', 'd', 'o', 'b',
                                       'e', '.', 'c', 'o', 'm', '/', 'x', 'a', 'p', '/', '1', '.', '0', '/', 0x00};
constexpr int kXmpHeaderLen = 29;
static_assert(sizeof(kXmpHeader) == 29, "XMP header");

constexpr std::uint8_t kExifHeader[] = {'E', 'x', 'i', 'f', 0x00, 0x00};
constexpr int kExifHeaderLen = 6;
static_assert(sizeof(kExifHeader) == 6, "EXIF header");

constexpr std::uint8_t kMpfHeader[] = {'M', 'P', 'F', 0x00};
constexpr int kMpfHeaderLen = 4;
static_assert(sizeof(kMpfHeader) == 4, "MPF header");

// MAX_PACKET = 65535 - 2 - len(XMP_HEADER)
constexpr std::size_t kMaxPacket = 65535 - 2 - 29;
constexpr int kApp1 = 0xE1;
constexpr int kApp2 = 0xE2;
constexpr int kSos = 0xDA;
constexpr int kEoi = 0xD9;

// Python 3.12 re \s / str.isspace(). Read from C:\fpk\edit-venv (3.12.10): 29 code points.
bool isPySpaceByte(const std::string &text, std::size_t at, std::size_t &width) {
    if (at >= text.size()) return false;
    const auto c = static_cast<unsigned char>(text[at]);
    if (c == 0x09 || c == 0x0A || c == 0x0B || c == 0x0C || c == 0x0D || c == 0x1C || c == 0x1D || c == 0x1E ||
        c == 0x1F || c == 0x20) {
        width = 1;
        return true;
    }
    if (at + 1 >= text.size()) return false;
    const auto d = static_cast<unsigned char>(text[at + 1]);
    if (c == 0xC2 && (d == 0x85 || d == 0xA0)) {
        width = 2;
        return true;
    }
    if (at + 2 >= text.size()) return false;
    const auto e = static_cast<unsigned char>(text[at + 2]);
    // U+1680 OGHAM SPACE MARK
    if (c == 0xE1 && d == 0x9A && e == 0x80) {
        width = 3;
        return true;
    }
    // U+2000..U+200A, U+2028, U+2029, U+202F
    if (c == 0xE2 && d == 0x80 && ((e >= 0x80 && e <= 0x8A) || e == 0xA8 || e == 0xA9 || e == 0xAF)) {
        width = 3;
        return true;
    }
    // U+205F
    if (c == 0xE2 && d == 0x81 && e == 0x9F) {
        width = 3;
        return true;
    }
    // U+3000
    if (c == 0xE3 && d == 0x80 && e == 0x80) {
        width = 3;
        return true;
    }
    return false;
}

// _TRAILER.sub(..., count=1). `replacement` is the text between the two groups, groups included.
std::string subTrailer(const std::string &packet, const std::string &replacement) {
    const std::string key = "</x:xmpmeta>";
    const std::string end = "<?xpacket end";
    std::size_t pos = 0;
    while (true) {
        const std::size_t found = packet.find(key, pos);
        if (found == std::string::npos) return packet;
        std::size_t cursor = found + key.size();
        std::size_t width = 0;
        while (cursor < packet.size() && isPySpaceByte(packet, cursor, width)) cursor += width;
        if (packet.compare(cursor, end.size(), end) == 0)
            return packet.substr(0, found) + replacement + packet.substr(cursor + end.size());
        pos = found + 1;
    }
}

// bytes.decode('utf-8', errors='ignore').encode('utf-8'), Python 3.12 maximal subparts.
// Checked against C:\fpk\edit-venv for every 1-, 2-, and 3-byte sequence.
std::string utf8Ignore(const std::uint8_t *data, std::size_t size) {
    std::string out;
    out.reserve(size);
    auto cont = [](std::uint8_t byte) { return byte >= 0x80 && byte <= 0xBF; };
    std::size_t index = 0;
    while (index < size) {
        const std::uint8_t lead = data[index];
        if (lead <= 0x7F) {
            out.push_back(static_cast<char>(lead));
            ++index;
            continue;
        }
        std::size_t take = 1;
        bool keep = false;
        if (lead >= 0xC2 && lead <= 0xDF) {
            if (index + 1 < size && cont(data[index + 1])) {
                take = 2;
                keep = true;
            }
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            if (index + 1 < size) {
                const std::uint8_t second = data[index + 1];
                const bool secondOk = lead == 0xE0 ? (second >= 0xA0 && second <= 0xBF)
                                      : lead == 0xED ? (second >= 0x80 && second <= 0x9F)
                                                     : cont(second);
                if (!secondOk) {
                    take = 1;
                } else if (index + 2 < size && cont(data[index + 2])) {
                    take = 3;
                    keep = true;
                } else {
                    take = 2;
                }
            }
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            if (index + 1 < size) {
                const std::uint8_t second = data[index + 1];
                const bool secondOk = lead == 0xF0 ? (second >= 0x90 && second <= 0xBF)
                                      : lead == 0xF4 ? (second >= 0x80 && second <= 0x8F)
                                                     : cont(second);
                if (!secondOk) {
                    take = 1;
                } else if (index + 2 >= size || !cont(data[index + 2])) {
                    take = 2;
                } else if (index + 3 >= size || !cont(data[index + 3])) {
                    take = 3;
                } else {
                    take = 4;
                    keep = true;
                }
            }
        }
        if (keep) out.append(reinterpret_cast<const char *>(data + index), take);
        index += take;
    }
    return out;
}

struct Segment {
    int marker = 0;
    std::int64_t start = 0;
    std::int64_t end = 0;
};

// _segments. nullopt is Python None (not a JPEG, or the marker walk ran out).
std::optional<std::vector<Segment>> segmentsOf(const std::vector<std::uint8_t> &data) {
    if (data.size() < 2 || data[0] != 0xFF || data[1] != 0xD8) return std::nullopt;
    std::vector<Segment> found;
    std::int64_t offset = 2;
    const std::int64_t size = static_cast<std::int64_t>(data.size());
    while (true) {
        const std::int64_t available = offset >= size ? 0 : size - offset;
        const int headLen = available >= 4 ? 4 : static_cast<int>(available);
        if (headLen < 2 || data[static_cast<std::size_t>(offset)] != 0xFF) return std::nullopt;
        const int marker = data[static_cast<std::size_t>(offset) + 1];
        if (marker == 0xFF) {
            offset += 1;
            continue;
        }
        if (marker == kSos || marker == kEoi) return found;
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            offset += 2;
            continue;
        }
        if (headLen < 4) return std::nullopt;
        const int segSize = (data[static_cast<std::size_t>(offset) + 2] << 8) | data[static_cast<std::size_t>(offset) + 3];
        if (segSize < 2) return std::nullopt;
        const std::int64_t end = offset + 2 + segSize;
        found.push_back(Segment{marker, offset, end});
        offset = end;
    }
}

bool sliceEq(const std::vector<std::uint8_t> &data, std::int64_t at, const std::uint8_t *pattern, int length) {
    if (at < 0 || length < 0 || at > static_cast<std::int64_t>(data.size())) return false;
    if (static_cast<std::int64_t>(data.size()) - at < length) return false;
    return std::memcmp(data.data() + at, pattern, static_cast<std::size_t>(length)) == 0;
}

// _app1_kind: only the bytes inside the segment, and only a full header matches.
bool inSegment(const std::vector<std::uint8_t> &data, std::int64_t start, std::int64_t end, const std::uint8_t *pattern,
               int length) {
    if (end - start - 4 < length) return false;
    return sliceEq(data, start + 4, pattern, length);
}

// int.from_bytes on a slice that may run past the buffer. A short slice is that many bytes, not zero-padded.
std::uint32_t fromBytes(const std::vector<std::uint8_t> &data, std::int64_t at, int size, bool little) {
    std::uint32_t value = 0;
    if (at < 0 || size <= 0) return 0;
    if (little) {
        for (int i = 0; i < size; ++i) {
            if (at + i >= static_cast<std::int64_t>(data.size())) break;
            value |= static_cast<std::uint32_t>(data[static_cast<std::size_t>(at + i)]) << (8 * i);
        }
    } else {
        for (int i = 0; i < size; ++i) {
            if (at + i >= static_cast<std::int64_t>(data.size())) break;
            value = (value << 8) | data[static_cast<std::size_t>(at + i)];
        }
    }
    return value;
}

// int.to_bytes. Messages are str(OverflowError), which write_packet lets escape.
void putBytes(std::vector<std::uint8_t> &data, std::int64_t at, int size, std::int64_t value, bool little) {
    if (size < 1 || size > 4) throw std::runtime_error("NOT-PORTED: TIFF field width");
    if (value < 0) throw std::runtime_error("can't convert negative int to unsigned");
    const std::uint64_t limit = (std::uint64_t{1} << (8u * static_cast<unsigned>(size))) - 1u;
    if (static_cast<std::uint64_t>(value) > limit) throw std::runtime_error("int too big to convert");
    if (at < 0 || at + size > static_cast<std::int64_t>(data.size()))
        throw std::runtime_error("NOT-PORTED: TIFF field is outside the JPEG");
    for (int i = 0; i < size; ++i) {
        const int shift = little ? 8 * i : 8 * (size - 1 - i);
        data[static_cast<std::size_t>(at + i)] = static_cast<std::uint8_t>((static_cast<std::uint64_t>(value) >> shift) & 0xFF);
    }
}

bool tiffOrder(const std::vector<std::uint8_t> &data, std::int64_t tiff, bool &little) {
    if (tiff < 0 || tiff + 2 > static_cast<std::int64_t>(data.size())) return false;
    if (data[static_cast<std::size_t>(tiff)] == 'I' && data[static_cast<std::size_t>(tiff) + 1] == 'I') {
        little = true;
        return true;
    }
    if (data[static_cast<std::size_t>(tiff)] == 'M' && data[static_cast<std::size_t>(tiff) + 1] == 'M') {
        little = false;
        return true;
    }
    return false;
}

// _fit.
std::vector<std::uint8_t> fit(const std::string &packet) {
    const std::string pad(2048, ' ');
    const std::string padded =
        subTrailer(packet, std::string("</x:xmpmeta>\n") + pad + "\n<?xpacket end");
    if (padded.size() <= kMaxPacket)
        return std::vector<std::uint8_t>(padded.begin(), padded.end());
    std::string trimmed = padded;
    const std::string gap(64, ' ');
    for (std::size_t at = 0; (at = trimmed.find(gap, at)) != std::string::npos;) trimmed.erase(at, gap.size());
    if (trimmed.size() <= kMaxPacket) return std::vector<std::uint8_t>(trimmed.begin(), trimmed.end());
    throw std::runtime_error("this edit is too large for a JPEG packet");
}

// _set_orientation.
void setOrientation(std::vector<std::uint8_t> &data, std::int64_t start, std::int64_t end, int orientation) {
    const std::int64_t tiff = start + 4 + kExifHeaderLen;
    bool little = false;
    if (!tiffOrder(data, tiff, little)) return;
    const std::int64_t ifd = tiff + fromBytes(data, tiff + 4, 4, little);
    if (ifd + 2 > end) return;
    const std::uint32_t count = fromBytes(data, ifd, 2, little);
    for (std::uint32_t index = 0; index < count; ++index) {
        const std::int64_t entry = ifd + 2 + static_cast<std::int64_t>(index) * 12;
        if (entry + 12 > end) return;
        if (fromBytes(data, entry, 2, little) == 0x0112) {
            putBytes(data, entry + 8, 2, orientation, little);
            return;
        }
    }
}

// _shift_pictures.
void shiftPictures(std::vector<std::uint8_t> &data, std::int64_t start, std::int64_t end, std::int64_t delta) {
    const std::int64_t tiff = start + 4 + kMpfHeaderLen;
    bool little = false;
    if (!tiffOrder(data, tiff, little)) return;
    const std::int64_t ifd = tiff + fromBytes(data, tiff + 4, 4, little);
    if (ifd + 2 > end) return;
    const std::uint32_t count = fromBytes(data, ifd, 2, little);
    for (std::uint32_t index = 0; index < count; ++index) {
        const std::int64_t entry = ifd + 2 + static_cast<std::int64_t>(index) * 12;
        if (entry + 12 > end) return;
        if (fromBytes(data, entry, 2, little) != 0xB002) continue;
        const std::int64_t table = tiff + fromBytes(data, entry + 8, 4, little);
        const std::uint32_t items = fromBytes(data, entry + 4, 4, little) / 16;
        for (std::uint32_t item = 0; item < items; ++item) {
            const std::int64_t pointer = table + static_cast<std::int64_t>(item) * 16 + 8;
            if (pointer + 4 > end) return;
            const std::uint32_t offset = fromBytes(data, pointer, 4, little);
            if (offset) putBytes(data, pointer, 4, static_cast<std::int64_t>(offset) + delta, little);
        }
        return;
    }
}

std::string baseName(const std::string &path) {
#ifdef _WIN32
    const auto slash = path.find_last_of("/\\");
#else
    const auto slash = path.find_last_of('/');
#endif
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string suffixLower(const std::string &path) {
    const std::string name = baseName(path);
    const auto dot = name.rfind('.');
    // Path.suffix: a dot at 0 (".jpg") or at the last character ("foo.") is not a suffix.
    if (dot == std::string::npos || dot == 0 || dot + 1 >= name.size()) return {};
    std::string ext = name.substr(dot);
    for (char &c : ext) {
        const auto u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
    }
    return ext;
}

bool loadBytes(const std::string &path, std::vector<std::uint8_t> &out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

std::string siblingTemp(const std::string &path) {
    const std::string name = baseName(path);
#ifdef _WIN32
    const auto slash = path.find_last_of("/\\");
#else
    const auto slash = path.find_last_of('/');
#endif
    const std::string parent = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    return parent + name + ".framespik-tmp";
}

void removeMissingOk(const std::string &path) {
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(path), ec);
}

FILE *openBinary(const std::string &path) {
#ifdef _WIN32
    return _wfopen(std::filesystem::path(path).wstring().c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

bool syncFile(FILE *handle) {
#ifdef _WIN32
    return _commit(_fileno(handle)) == 0;
#else
    return ::fsync(fileno(handle)) == 0;
#endif
}

bool permissionError(int err) {
#ifdef _WIN32
    // Win32 codes CPython maps to errno EACCES, which os.replace raises as PermissionError.
    return err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION ||
           err == ERROR_NETWORK_ACCESS_DENIED || err == ERROR_CANNOT_MAKE || err == ERROR_FAIL_I24 ||
           err == ERROR_DRIVE_LOCKED || err == ERROR_SEEK_ON_DEVICE || err == ERROR_NOT_LOCKED ||
           err == ERROR_LOCK_FAILED;
#else
    return err == EACCES || err == EPERM;
#endif
}

void replacePath(const std::string &from, const std::string &to) {
    for (int attempt = 0; attempt < 3; ++attempt) {
#ifdef _WIN32
        const std::filesystem::path src(from);
        const std::filesystem::path dst(to);
        if (MoveFileExW(src.wstring().c_str(), dst.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) return;
        const int err = static_cast<int>(GetLastError());
#else
        if (std::rename(from.c_str(), to.c_str()) == 0) return;
        const int err = errno;
#endif
        if (!permissionError(err) || attempt == 2)
            throw std::runtime_error("OSError: replace failed (" + std::to_string(err) + ")");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

// _replace. Writes `data` via `<name>.framespik-tmp`, fsync, then os.replace, then unlinks the temp.
void replaceFile(const std::string &path, const std::vector<std::uint8_t> &data) {
    const std::string temp = siblingTemp(path);
    FILE *handle = openBinary(temp);
    if (!handle) throw std::runtime_error("OSError: could not open " + temp);
    bool closed = false;
    try {
        std::size_t off = 0;
        while (off < data.size()) {
            const std::size_t wrote = std::fwrite(data.data() + off, 1, data.size() - off, handle);
            if (wrote == 0) throw std::runtime_error("OSError: could not write " + temp);
            off += wrote;
        }
        if (std::fflush(handle) != 0) throw std::runtime_error("OSError: could not flush " + temp);
        if (!syncFile(handle)) throw std::runtime_error("OSError: could not fsync " + temp);
        std::fclose(handle);
        closed = true;
        handle = nullptr;
        replacePath(temp, path);
    } catch (...) {
        if (!closed && handle) std::fclose(handle);
        removeMissingOk(temp);
        throw;
    }
    removeMissingOk(temp);
}

void splice(std::vector<std::uint8_t> &data, std::int64_t from, std::int64_t to, const std::vector<std::uint8_t> &segment) {
    if (from < 0 || to < from || to > static_cast<std::int64_t>(data.size()))
        throw std::runtime_error("NOT-PORTED: XMP segment range is outside the file");
    data.erase(data.begin() + static_cast<std::ptrdiff_t>(from), data.begin() + static_cast<std::ptrdiff_t>(to));
    data.insert(data.begin() + static_cast<std::ptrdiff_t>(from), segment.begin(), segment.end());
}

}  // namespace

bool embedsXmp(const std::string &imagePath) {
    const std::string ext = suffixLower(imagePath);
    return ext == ".jpg" || ext == ".jpeg";
}

std::optional<std::pair<std::int64_t, std::int64_t>> xmpSpan(const std::string &imagePath) {
    std::vector<std::uint8_t> data;
    if (!loadBytes(imagePath, data)) return std::nullopt;
    const auto segments = segmentsOf(data);
    if (!segments) return std::nullopt;
    for (const Segment &seg : *segments) {
        if (seg.marker == kApp1 && inSegment(data, seg.start, seg.end, kXmpHeader, kXmpHeaderLen))
            return std::make_pair(seg.start, seg.end);
    }
    return std::nullopt;
}

std::string readJpegPacket(const std::string &imagePath) {
    std::vector<std::uint8_t> data;
    if (!loadBytes(imagePath, data)) return {};
    const auto segments = segmentsOf(data);
    if (!segments) return {};
    for (const Segment &seg : *segments) {
        if (seg.marker != kApp1 || !inSegment(data, seg.start, seg.end, kXmpHeader, kXmpHeaderLen)) continue;
        const std::int64_t bodyAt = seg.start + 4 + kXmpHeaderLen;
        std::int64_t bodyEnd = seg.end;
        if (bodyEnd > static_cast<std::int64_t>(data.size())) bodyEnd = static_cast<std::int64_t>(data.size());
        if (bodyAt < 0 || bodyAt >= bodyEnd) return {};
        return utf8Ignore(data.data() + bodyAt, static_cast<std::size_t>(bodyEnd - bodyAt));
    }
    return {};
}

std::string withoutPadding(const std::string &packet) {
    return subTrailer(packet, "</x:xmpmeta>\n<?xpacket end");
}

std::vector<std::uint8_t> jpegFitPacket(const std::string &packet) { return fit(packet); }

std::string writePacket(const std::string &imagePath, const std::string &packet, std::optional<int> orientation) {
    const std::vector<std::uint8_t> body = fit(packet);
    std::vector<std::uint8_t> data;
    if (!loadBytes(imagePath, data)) throw std::runtime_error("OSError: could not open " + imagePath);
    const auto segments = segmentsOf(data);
    if (!segments) throw std::runtime_error(baseName(imagePath) + " is not a JPEG that can hold XMP");

    std::vector<std::uint8_t> segment;
    segment.reserve(4 + kXmpHeaderLen + body.size());
    segment.push_back(0xFF);
    segment.push_back(static_cast<std::uint8_t>(kApp1));
    const std::uint32_t length = static_cast<std::uint32_t>(kXmpHeaderLen + body.size() + 2);
    segment.push_back(static_cast<std::uint8_t>((length >> 8) & 0xFF));
    segment.push_back(static_cast<std::uint8_t>(length & 0xFF));
    segment.insert(segment.end(), kXmpHeader, kXmpHeader + kXmpHeaderLen);
    segment.insert(segment.end(), body.begin(), body.end());

    if (orientation.has_value() && *orientation >= 1 && *orientation <= 8) {
        for (const Segment &seg : *segments) {
            if (seg.marker == kApp1 && sliceEq(data, seg.start + 4, kExifHeader, kExifHeaderLen)) {
                setOrientation(data, seg.start, seg.end, *orientation);
                break;
            }
        }
    }

    std::optional<std::pair<std::int64_t, std::int64_t>> xmp;
    for (const Segment &seg : *segments) {
        if (seg.marker == kApp1 && sliceEq(data, seg.start + 4, kXmpHeader, kXmpHeaderLen)) {
            xmp = std::make_pair(seg.start, seg.end);
            break;
        }
    }

    std::int64_t at = 2;
    std::int64_t delta = 0;
    if (xmp.has_value()) {
        at = xmp->first;
        delta = static_cast<std::int64_t>(segment.size()) - (xmp->second - xmp->first);
    } else {
        for (const Segment &seg : *segments) {
            if (seg.marker == 0xE0 || (seg.marker == kApp1 && sliceEq(data, seg.start + 4, kExifHeader, kExifHeaderLen))) {
                at = seg.end;
                continue;
            }
            break;
        }
        delta = static_cast<std::int64_t>(segment.size());
    }
    if (delta != 0) {
        for (const Segment &seg : *segments) {
            if (seg.marker == kApp2 && seg.start < at && sliceEq(data, seg.start + 4, kMpfHeader, kMpfHeaderLen))
                shiftPictures(data, seg.start, seg.end, delta);
        }
    }
    if (xmp.has_value()) splice(data, xmp->first, xmp->second, segment);
    else splice(data, at, at, segment);
    replaceFile(imagePath, data);
    return imagePath;
}

}  // namespace fpk::edit
