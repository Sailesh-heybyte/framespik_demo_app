#include "edit_blob.h"

#include <cstring>
#include <fstream>
#include <mutex>
#include <stdexcept>

#include "measure.h"

namespace fpk::edit {

namespace {

std::mutex gLock;
bool gLoaded = false;
std::string gDesktop;
std::unordered_map<std::string, BlobArray> gArrays;

uint16_t readU16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t readU32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
}

uint64_t readU64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

std::string hexOf(const uint8_t *data, size_t n) {
    static const char *kHex = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; ++i) {
        out[i * 2] = kHex[data[i] >> 4];
        out[i * 2 + 1] = kHex[data[i] & 0xf];
    }
    return out;
}

}  // namespace

void loadEditBlob(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("edit data blob could not be opened");
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < 8 + 4 + 2 + 32 + 4) throw std::runtime_error("edit data blob is truncated");
    if (std::memcmp(file.data(), "FPKEDIT\0", 8) != 0) throw std::runtime_error("edit data blob has the wrong magic");
    size_t at = 8;
    const uint32_t version = readU32(file.data() + at);
    at += 4;
    if (version != 1) throw std::runtime_error("edit data blob version is not 1");
    const uint16_t desktopLen = readU16(file.data() + at);
    at += 2;
    if (at + desktopLen + 32 + 4 > file.size()) throw std::runtime_error("edit data blob is truncated");
    std::string desktop(reinterpret_cast<const char *>(file.data() + at), desktopLen);
    at += desktopLen;
    const uint8_t *hash = file.data() + at;
    at += 32;
    const size_t section = at;
    const std::string got = img::sha256Hex(std::vector<uint8_t>(file.begin() + static_cast<std::ptrdiff_t>(section), file.end()));
    const std::string want = hexOf(hash, 32);
    if (got != want) throw std::runtime_error("edit data blob hash does not match");

    const uint32_t count = readU32(file.data() + at);
    at += 4;
    std::unordered_map<std::string, BlobArray> arrays;
    for (uint32_t i = 0; i < count; ++i) {
        if (at + 2 > file.size()) throw std::runtime_error("edit data blob is truncated");
        const uint16_t nameLen = readU16(file.data() + at);
        at += 2;
        if (at + nameLen + 2 > file.size()) throw std::runtime_error("edit data blob is truncated");
        std::string name(reinterpret_cast<const char *>(file.data() + at), nameLen);
        at += nameLen;
        BlobArray array;
        array.dtype = static_cast<BlobDtype>(file[at++]);
        const uint8_t ndim = file[at++];
        if (at + static_cast<size_t>(ndim) * 8 + 8 > file.size()) throw std::runtime_error("edit data blob is truncated");
        array.shape.resize(ndim);
        for (uint8_t d = 0; d < ndim; ++d) {
            array.shape[d] = readU64(file.data() + at);
            at += 8;
        }
        const uint64_t nbytes = readU64(file.data() + at);
        at += 8;
        if (nbytes > file.size() - at) throw std::runtime_error("edit data blob is truncated");
        if (array.dtype == BlobDtype::StrList) {
            size_t cursor = at;
            const size_t end = at + static_cast<size_t>(nbytes);
            while (cursor + 4 <= end) {
                const uint32_t len = readU32(file.data() + cursor);
                cursor += 4;
                if (cursor + len > end) throw std::runtime_error("edit data blob string list is truncated");
                array.strings.emplace_back(reinterpret_cast<const char *>(file.data() + cursor), len);
                cursor += len;
            }
        } else {
            array.bytes.assign(file.begin() + static_cast<std::ptrdiff_t>(at),
                               file.begin() + static_cast<std::ptrdiff_t>(at + nbytes));
        }
        at += static_cast<size_t>(nbytes);
        arrays.emplace(std::move(name), std::move(array));
    }
    std::lock_guard<std::mutex> lock(gLock);
    gDesktop = std::move(desktop);
    gArrays = std::move(arrays);
    gLoaded = true;
}

bool editBlobLoaded() {
    std::lock_guard<std::mutex> lock(gLock);
    return gLoaded;
}

std::string editBlobDesktop() {
    std::lock_guard<std::mutex> lock(gLock);
    return gDesktop;
}

const BlobArray *blobFind(const std::string &name) {
    std::lock_guard<std::mutex> lock(gLock);
    auto it = gArrays.find(name);
    return it == gArrays.end() ? nullptr : &it->second;
}

std::vector<std::string> blobNames() {
    std::lock_guard<std::mutex> lock(gLock);
    std::vector<std::string> names;
    names.reserve(gArrays.size());
    for (const auto &item : gArrays) names.push_back(item.first);
    return names;
}

const float *blobF32(const BlobArray &array, size_t *count) {
    *count = array.bytes.size() / sizeof(float);
    return reinterpret_cast<const float *>(array.bytes.data());
}

const double *blobF64(const BlobArray &array, size_t *count) {
    *count = array.bytes.size() / sizeof(double);
    return reinterpret_cast<const double *>(array.bytes.data());
}

std::string blobUtf8(const BlobArray &array) {
    return std::string(reinterpret_cast<const char *>(array.bytes.data()), array.bytes.size());
}

}  // namespace fpk::edit
