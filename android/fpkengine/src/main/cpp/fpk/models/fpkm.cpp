#include "fpkm.h"

#include <cstring>
#include <fstream>
#include <stdexcept>

#include "measure.h"

namespace fpk::models {

namespace {

constexpr size_t KEY_BLOCK = 4096;

std::vector<uint8_t> keyStream() {
    std::vector<uint8_t> out;
    out.reserve(KEY_BLOCK + 32);
    const std::string seed = "framespik.model-file.v1";
    for (uint32_t counter = 0; out.size() < KEY_BLOCK; ++counter) {
        std::vector<uint8_t> input(seed.begin(), seed.end());
        for (int i = 0; i < 4; ++i) input.push_back(static_cast<uint8_t>(counter >> (8 * i)));
        const std::string hex = img::sha256Hex(input);
        for (size_t i = 0; i < 64 && out.size() < KEY_BLOCK; i += 2) {
            out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
        }
    }
    return out;
}

bool readVarint(const std::vector<uint8_t> &data, size_t &pos, uint64_t &value) {
    value = 0;
    for (int shift = 0; shift < 64 && pos < data.size(); shift += 7) {
        const uint8_t b = data[pos++];
        value |= static_cast<uint64_t>(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

bool skipField(const std::vector<uint8_t> &data, size_t &pos, int wire) {
    uint64_t value = 0;
    switch (wire) {
        case 0: return readVarint(data, pos, value);
        case 1: pos += 8; return pos <= data.size();
        case 5: pos += 4; return pos <= data.size();
        case 2:
            if (!readVarint(data, pos, value)) return false;
            pos += static_cast<size_t>(value);
            return pos <= data.size();
        default: return false;
    }
}

// The byte range of the first length-delimited field `wanted` inside [start, end).
bool findField(const std::vector<uint8_t> &data, size_t start, size_t end, int wanted, size_t &from, size_t &to) {
    size_t pos = start;
    while (pos < end) {
        uint64_t tag = 0;
        if (!readVarint(data, pos, tag)) return false;
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7);
        if (wire == 2) {
            uint64_t length = 0;
            if (!readVarint(data, pos, length)) return false;
            if (pos + length > data.size()) return false;
            if (field == wanted) {
                from = pos;
                to = pos + static_cast<size_t>(length);
                return true;
            }
            pos += static_cast<size_t>(length);
        } else if (!skipField(data, pos, wire)) {
            return false;
        }
    }
    return false;
}

}  // namespace

std::vector<uint8_t> readModelBytes(const std::string &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("model file missing: " + path);
    const size_t size = static_cast<size_t>(file.tellg());
    file.seekg(0);
    std::vector<uint8_t> raw(size);
    file.read(reinterpret_cast<char *>(raw.data()), static_cast<std::streamsize>(size));
    if (size < 16 || std::memcmp(raw.data(), "FPKM", 4) != 0) return raw;
    uint64_t length = 0;
    for (int i = 0; i < 8; ++i) length |= static_cast<uint64_t>(raw[8 + i]) << (8 * i);
    if (16 + length > size) throw std::runtime_error("model file truncated: " + path);
    static const std::vector<uint8_t> key = keyStream();
    std::vector<uint8_t> out(raw.begin() + 16, raw.begin() + 16 + static_cast<long>(length));
    for (size_t i = 0; i < out.size(); ++i) out[i] ^= key[i % KEY_BLOCK];
    return out;
}

std::vector<std::string> firstNodeNames(const std::vector<uint8_t> &model, size_t count) {
    std::vector<std::string> names;
    size_t graphFrom = 0, graphTo = 0;
    // ModelProto.graph = 7; GraphProto.node = 1; NodeProto.name = 3.
    if (!findField(model, 0, model.size(), 7, graphFrom, graphTo)) return names;
    size_t pos = graphFrom;
    while (pos < graphTo && names.size() < count) {
        uint64_t tag = 0;
        if (!readVarint(model, pos, tag)) break;
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7);
        if (wire != 2) {
            if (!skipField(model, pos, wire)) break;
            continue;
        }
        uint64_t length = 0;
        if (!readVarint(model, pos, length)) break;
        const size_t end = pos + static_cast<size_t>(length);
        if (end > model.size()) break;
        if (field == 1) {
            size_t from = 0, to = 0;
            names.push_back(findField(model, pos, end, 3, from, to)
                                ? std::string(model.begin() + static_cast<long>(from), model.begin() + static_cast<long>(to))
                                : std::string());
        }
        pos = end;
    }
    return names;
}

std::pair<double, double> insightfaceMeanStd(const std::vector<uint8_t> &model, double otherStd, bool bnData) {
    const auto names = firstNodeNames(model, 8);
    bool sub = false, mul = false;
    for (size_t i = 0; i < names.size(); ++i) {
        const std::string &name = names[i];
        if (name.rfind("Sub", 0) == 0 || name.rfind("_minus", 0) == 0) sub = true;
        if (name.rfind("Mul", 0) == 0 || name.rfind("_mul", 0) == 0) mul = true;
        if (bnData && i < 3 && name == "bn_data") {
            sub = true;
            mul = true;
        }
    }
    if (sub && mul) return {0.0, 1.0};
    return {127.5, otherStd};
}

}  // namespace fpk::models
