// NumPy 2.4.4 np.random.default_rng: PCG64, SeedSequence, and the Generator
// methods the desktop editor draws from.
//
//   grade.py:804          default_rng(GRAIN_SEED).standard_normal   GRAIN_SEED = 7
//   local_ops.py:614      default_rng(GRAIN_SEED).standard_normal   GRAIN_SEED = 20251
//   scene_map.py:430      default_rng(0).choice                     not this unit
//
// Names are the Python names in camelCase. A Generator is one stream. Copying
// it copies the stream position. One Generator is for one thread; NumPy locks
// a shared Generator, and taking that lock does not change the values.
//
// Scalar bounds only. Array low/high/loc/scale (NumPy broadcasting) is not
// implemented. default_rng() with no seed reads the OS and is not implemented:
// every desktop call passes an integer. dtype=bool is not implemented.
// Generator.choice is not implemented (scene_map's weighted sample).
#pragma once

#include <cstddef>
#include <cstdint>

namespace fpk::edit {

class Generator;

// default_rng(seed) for a non-negative integer that fits in uint64.
// The integer is split into uint32 words, lowest bits first, the way
// SeedSequence coerces a Python int. 0 is the one word [0].
Generator defaultRng(std::uint64_t seed);

// default_rng(entropy) when entropy is already the uint32 words
// _coerce_to_uint32_array would produce, lowest bits first. count may be 0.
Generator defaultRng(const std::uint32_t *entropy, std::size_t count);

// A fresh default_rng(seed).standard_normal(count), float64, C order.
// Same call as the declaration in pending/np_random_api.h. A second draw
// needs the Generator above; this function always reseeds.
void standardNormal(std::uint64_t seed, double *dst, std::size_t count);

class Generator {
public:
    Generator(const Generator &) = default;
    Generator &operator=(const Generator &) = default;

    // random(size, dtype=float64). One draw is a scalar; a pointer fills size
    // values in C order, the same order as Generator.random.
    double random();
    void random(double *out, std::size_t size);
    void random(float *out, std::size_t size);

    // standard_normal(size, dtype). Float64 is the ziggurat in
    // random_standard_normal. Float32 is random_standard_normal_f.
    // The desktop grain call is the float64 one, then .astype(float32).
    double standardNormal();
    void standardNormal(double *out, std::size_t size);
    void standardNormal(float *out, std::size_t size);

    // normal(loc, scale, size) = loc + scale * standard_normal, one draw each.
    // scale < 0 or NaN throws, and no draw is consumed. scale 0 still draws.
    double normal(double loc = 0.0, double scale = 1.0);
    void normal(double *out, std::size_t size, double loc = 0.0, double scale = 1.0);

    // integers(low, high, endpoint=False) -> int64. [low, high) or, when
    // endpoint is true, [low, high]. integers(low) is [0, low).
    std::int64_t integers(std::int64_t low);
    std::int64_t integers(std::int64_t low, std::int64_t high, bool endpoint = false);

    void integers(std::int64_t *out, std::size_t size, std::int64_t low);
    void integers(std::int64_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint = false);
    void integers(std::int32_t *out, std::size_t size, std::int64_t low);
    void integers(std::int32_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint = false);
    void integers(std::int16_t *out, std::size_t size, std::int64_t low);
    void integers(std::int16_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint = false);
    void integers(std::int8_t *out, std::size_t size, std::int64_t low);
    void integers(std::int8_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint = false);

    // Unsigned dtypes. `high` is a uint64 so an exclusive end of 2^32 (uint32)
    // or 2^16 (uint16) can be written. An exclusive end of 2^64 does not fit;
    // the closed full range is endpoint true and high == 2^64-1.
    void integers(std::uint64_t *out, std::size_t size, std::uint64_t low);
    void integers(std::uint64_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint = false);
    void integers(std::uint32_t *out, std::size_t size, std::uint64_t low);
    void integers(std::uint32_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint = false);
    void integers(std::uint16_t *out, std::size_t size, std::uint64_t low);
    void integers(std::uint16_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint = false);
    void integers(std::uint8_t *out, std::size_t size, std::uint64_t low);
    void integers(std::uint8_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint = false);

private:
    friend Generator defaultRng(std::uint64_t);
    friend Generator defaultRng(const std::uint32_t *, std::size_t);

    Generator() = default;
    void seedFromWords(const std::uint32_t *entropy, std::size_t count);
    void step();

    std::uint64_t nextUint64();
    std::uint32_t nextUint32();
    float nextFloat();

    std::uint64_t lemire64(std::uint64_t rng);
    std::uint32_t lemire32(std::uint32_t rng);
    std::uint16_t bufferedUint16(int &remaining, std::uint32_t &buf);
    std::uint16_t lemire16(std::uint16_t rng, int &remaining, std::uint32_t &buf);
    std::uint8_t bufferedUint8(int &remaining, std::uint32_t &buf);
    std::uint8_t lemire8(std::uint8_t rng, int &remaining, std::uint32_t &buf);

    void fill64(std::uint64_t *out, std::size_t size, std::uint64_t off, std::uint64_t rng);
    void fill32(std::uint32_t *out, std::size_t size, std::uint32_t off, std::uint32_t rng);
    void fill16(std::uint16_t *out, std::size_t size, std::uint16_t off, std::uint16_t rng);
    void fill8(std::uint8_t *out, std::size_t size, std::uint8_t off, std::uint8_t rng);

    std::uint64_t stateHi_ = 0;
    std::uint64_t stateLo_ = 0;
    std::uint64_t incHi_ = 0;
    std::uint64_t incLo_ = 0;
    int hasUint32_ = 0;
    std::uint32_t uinteger_ = 0;
};

}  // namespace fpk::edit
