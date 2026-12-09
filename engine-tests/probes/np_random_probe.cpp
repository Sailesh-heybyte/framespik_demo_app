// fpk_probe edit-np-random <outdir>
//
// 100000 draws from a fresh default_rng for each of five seeds, written as
// little-endian hex (the bytes of struct.pack('<d'), '<f', '<q', '<i', '<h', '<b', '<B', '<H').
// Seeds are 0 (scene_map), 1, 3, 7 (grade.py GRAIN_SEED), 20251 (local_ops.py GRAIN_SEED).

#include "np_random.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "io.h"
#include "registry.h"

namespace {

constexpr int kDraws = 100000;
constexpr std::uint64_t kSeeds[] = {0, 1, 3, 7, 20251};

std::string joinPath(const std::string &dir, const std::string &name) {
    if (dir.empty()) return name;
    const char last = dir.back();
    if (last == '/' || last == '\\') return dir + name;
    return dir + "/" + name;
}

void putByte(std::ostream &out, unsigned byte) {
    static const char *hex = "0123456789abcdef";
    out << hex[(byte >> 4) & 0xfu] << hex[byte & 0xfu];
}

void writeLeHex(std::ostream &out, std::uint64_t bits, int width) {
    for (int i = 0; i < width; ++i) putByte(out, static_cast<unsigned>((bits >> (8 * i)) & 0xffu));
}

template <typename T>
void writeIntHex(const std::string &path, const T *values, std::size_t count) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    using Unsigned = std::make_unsigned_t<T>;
    for (std::size_t i = 0; i < count; ++i) {
        Unsigned bits;
        std::memcpy(&bits, &values[i], sizeof(T));
        writeLeHex(out, bits, static_cast<int>(sizeof(T)));
    }
}

void writeF64(const std::string &path, const double *values, std::size_t count) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    fpk::probe::writeFloat64Hex(out, values, count);
}

void writeF32(const std::string &path, const float *values, std::size_t count) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    fpk::probe::writeFloat32Hex(out, values, count);
}

void writeSeed(const std::string &dir, std::uint64_t seed) {
    const std::string prefix = joinPath(dir, std::to_string(seed) + "_");
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<double> values(kDraws);
        rng.random(values.data(), values.size());
        writeF64(prefix + "random_f64.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<float> values(kDraws);
        rng.random(values.data(), values.size());
        writeF32(prefix + "random_f32.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<double> values(kDraws);
        rng.normal(values.data(), values.size(), 0.0, 1.0);
        writeF64(prefix + "normal_f64.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<double> values(kDraws);
        rng.normal(values.data(), values.size(), 3.0, 2.5);
        writeF64(prefix + "normal_3_2p5_f64.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<float> values(kDraws);
        rng.standardNormal(values.data(), values.size());
        writeF32(prefix + "standard_normal_f32.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::int64_t> values(kDraws);
        rng.integers(values.data(), values.size(), 0, std::int64_t{1} << 48, false);
        writeIntHex(prefix + "integers_i64_0_2p48.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::int64_t> values(kDraws);
        rng.integers(values.data(), values.size(), 0, 1000003, false);
        writeIntHex(prefix + "integers_i64_0_1000003.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::uint8_t> values(kDraws);
        rng.integers(values.data(), values.size(), 0, 255, false);
        writeIntHex(prefix + "integers_u8_0_255.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::uint8_t> values(kDraws);
        rng.integers(values.data(), values.size(), 0, 256, false);
        writeIntHex(prefix + "integers_u8_0_256.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::int64_t> values(kDraws);
        rng.integers(values.data(), values.size(), -20, 30, false);
        writeIntHex(prefix + "integers_i64_m20_30.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::int64_t> values(kDraws);
        rng.integers(values.data(), values.size(), 0, 10, true);
        writeIntHex(prefix + "integers_i64_0_10_closed.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::uint16_t> values(kDraws);
        rng.integers(values.data(), values.size(), 0, 1000, false);
        writeIntHex(prefix + "integers_u16_0_1000.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::int32_t> values(kDraws);
        rng.integers(values.data(), values.size(), -1000, 5000, false);
        writeIntHex(prefix + "integers_i32_m1000_5000.hex", values.data(), values.size());
    }
    {
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<std::int8_t> values(kDraws);
        rng.integers(values.data(), values.size(), -3, 5, false);
        writeIntHex(prefix + "integers_i8_m3_5.hex", values.data(), values.size());
    }
    {
        // One generator, several calls, so a leftover uint32 or a zero-width
        // integers() that must not consume a draw is visible in the next call.
        fpk::edit::Generator rng = fpk::edit::defaultRng(seed);
        std::vector<double> first(1000);
        rng.random(first.data(), first.size());
        std::vector<std::int64_t> fixed(100);
        rng.integers(fixed.data(), fixed.size(), 4, 5, false);
        std::vector<double> middle(1000);
        rng.normal(middle.data(), middle.size(), 0.0, 1.0);
        std::vector<std::uint8_t> bytes(100);
        rng.integers(bytes.data(), bytes.size(), 0, 255, false);
        std::vector<double> last(1000);
        rng.random(last.data(), last.size());

        std::ofstream out(prefix + "coupled.txt", std::ios::binary);
        if (!out) throw std::runtime_error("could not write coupled stream");
        out << "f64 1000\n";
        fpk::probe::writeFloat64Hex(out, first.data(), first.size());
        out << "\ni64 100\n";
        for (std::int64_t value : fixed) {
            std::uint64_t bits = 0;
            std::memcpy(&bits, &value, 8);
            writeLeHex(out, bits, 8);
        }
        out << "\nf64 1000\n";
        fpk::probe::writeFloat64Hex(out, middle.data(), middle.size());
        out << "\nu8 100\n";
        for (std::uint8_t value : bytes) writeLeHex(out, value, 1);
        out << "\nf64 1000\n";
        fpk::probe::writeFloat64Hex(out, last.data(), last.size());
        out << '\n';
    }
}

int editNpRandom(int argc, char **argv) {
    if (argc < 3 || argv[2] == nullptr) {
        std::cerr << "usage: fpk_probe edit-np-random <outdir>\n";
        return 2;
    }
    try {
        const std::string dir = argv[2];
        for (std::uint64_t seed : kSeeds) writeSeed(dir, seed);
        std::cout << "edit-np-random draws=" << kDraws << " seeds=0,1,3,7,20251\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}

FPK_PROBE("edit-np-random", editNpRandom);

}  // namespace
