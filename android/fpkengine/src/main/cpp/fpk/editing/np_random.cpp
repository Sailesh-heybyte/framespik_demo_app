// NumPy 2.4.4 PCG64 (XSL-RR) and the Generator draws used by the desktop editor.
//
// Seeding: bit_generator.pyx SeedSequence.mix_entropy / generate_state, then
// _pcg64.pyx PCG64.__init__ -> pcg64_set_seed (pcg64.c) of 4 uint64 words.
// The step and output are pcg_setseq_128_xsl_rr_64_random_r in pcg64.h.
// random: uint64_to_double in _common.pxd, (raw >> 11) * 2^-53.
// normal: distributions.c random_standard_normal / random_standard_normal_f
// and random_normal (loc + scale * z). The rectangle tables are
// ziggurat_constants.h. The tail calls log1p and exp, one value at a time,
// the same calls as npy_log1p / exp in that file (exp, not expf, on the
// float32 rejection). integers: _generator.pyx always passes use_masked=False,
// so the Lemire paths in distributions.c random_bounded_*_fill. The 8- and
// 16-bit byte buffer lives for one integers() call, not on the generator.
// The uint32 half of a PCG64 word (has_uint32) does live on the generator.
//
// -ffp-contract=off is set for this target. The normal scale step is one
// multiply then one add, matching `return loc + scale * random_standard_normal`.

#include "np_random.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

namespace fpk::edit {
namespace {

#include "np_random_tables.inc"

constexpr std::uint32_t kInitA = 0x43b0d7e5u;
constexpr std::uint32_t kMultA = 0x931e8875u;
constexpr std::uint32_t kInitB = 0x8b51f9ddu;
constexpr std::uint32_t kMultB = 0x58f38dedu;
constexpr std::uint32_t kMixL = 0xca01f9ddu;
constexpr std::uint32_t kMixR = 0x4973f715u;
constexpr std::uint64_t kMultHi = 2549297995355413924ULL;
constexpr std::uint64_t kMultLo = 4865540595714422341ULL;

std::uint32_t hashMix(std::uint32_t value, std::uint32_t &hash) {
    value ^= hash;
    hash *= kMultA;
    value *= hash;
    value ^= value >> 16;
    return value;
}

std::uint32_t mixWords(std::uint32_t x, std::uint32_t y) {
    std::uint32_t result = kMixL * x - kMixR * y;
    result ^= result >> 16;
    return result;
}

void mixEntropy(std::uint32_t mixer[4], const std::uint32_t *entropy, std::size_t count) {
    std::uint32_t hash = kInitA;
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t src = static_cast<std::size_t>(i) < count ? entropy[i] : 0u;
        mixer[i] = hashMix(src, hash);
    }
    for (int src = 0; src < 4; ++src) {
        for (int dst = 0; dst < 4; ++dst) {
            if (src != dst) mixer[dst] = mixWords(mixer[dst], hashMix(mixer[src], hash));
        }
    }
    for (std::size_t src = 4; src < count; ++src) {
        for (int dst = 0; dst < 4; ++dst) mixer[dst] = mixWords(mixer[dst], hashMix(entropy[src], hash));
    }
}

double bitsToF64(std::uint64_t bits) {
    double value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

float bitsToF32(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

const double *wiDouble() {
    static double table[256];
    static const bool ready = [] {
        for (int i = 0; i < 256; ++i) table[i] = bitsToF64(kWiDoubleBits[i]);
        return true;
    }();
    (void)ready;
    return table;
}

const double *fiDouble() {
    static double table[256];
    static const bool ready = [] {
        for (int i = 0; i < 256; ++i) table[i] = bitsToF64(kFiDoubleBits[i]);
        return true;
    }();
    (void)ready;
    return table;
}

const float *wiFloat() {
    static float table[256];
    static const bool ready = [] {
        for (int i = 0; i < 256; ++i) table[i] = bitsToF32(kWiFloatBits[i]);
        return true;
    }();
    (void)ready;
    return table;
}

const float *fiFloat() {
    static float table[256];
    static const bool ready = [] {
        for (int i = 0; i < 256; ++i) table[i] = bitsToF32(kFiFloatBits[i]);
        return true;
    }();
    (void)ready;
    return table;
}

double norR() {
    static const double value = bitsToF64(kNorRBits);
    return value;
}

double norInvR() {
    static const double value = bitsToF64(kNorInvRBits);
    return value;
}

float norRf() {
    static const float value = bitsToF32(kNorRFBits);
    return value;
}

float norInvRf() {
    static const float value = bitsToF32(kNorInvRFBits);
    return value;
}

struct Wide {
    std::uint64_t hi;
    std::uint64_t lo;
};

struct Prod {
    std::uint64_t hi;
    std::uint64_t lo;
};

// Low and high 64 bits of a 64x64 product. The partials fit in uint64; this is
// the schoolbook in pcg64.h _pcg_mult64.
Prod mul64(std::uint64_t x, std::uint64_t y) {
    const std::uint64_t x0 = x & 0xFFFFFFFFULL;
    const std::uint64_t x1 = x >> 32;
    const std::uint64_t y0 = y & 0xFFFFFFFFULL;
    const std::uint64_t y1 = y >> 32;
    const std::uint64_t w0 = x0 * y0;
    const std::uint64_t t = x1 * y0 + (w0 >> 32);
    std::uint64_t w1 = t & 0xFFFFFFFFULL;
    const std::uint64_t w2 = t >> 32;
    w1 += x0 * y1;
    Prod prod;
    prod.hi = x1 * y1 + w2 + (w1 >> 32);
    prod.lo = x * y;
    return prod;
}

Wide mul128(Wide a, Wide b) {
    const std::uint64_t h1 = a.hi * b.lo + a.lo * b.hi;
    Prod prod = mul64(a.lo, b.lo);
    prod.hi += h1;
    return Wide{prod.hi, prod.lo};
}

Wide add128(Wide a, Wide b) {
    const std::uint64_t lo = a.lo + b.lo;
    const std::uint64_t carry = lo < a.lo ? 1ULL : 0ULL;
    return Wide{a.hi + b.hi + carry, lo};
}

std::uint64_t rotr64(std::uint64_t value, unsigned rot) {
    rot &= 63u;
    if (rot == 0) return value;
    return (value >> rot) | (value << (64u - rot));
}

void requireScale(double scale) {
    if (!(scale >= 0.0)) throw std::invalid_argument("scale < 0");
}

struct Span {
    std::uint64_t off;
    std::uint64_t rng;
};

Span unsignedSpan(std::uint64_t low, std::uint64_t high, bool endpoint, int bits) {
    const std::uint64_t limit = bits == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1ULL;
    if (!endpoint) {
        if (high == 0) throw std::invalid_argument("high is out of bounds");
        --high;
    }
    if (low > limit || high > limit) throw std::invalid_argument("out of bounds");
    if (low > high) throw std::invalid_argument("low > high");
    return Span{low, high - low};
}

Span signedSpan(std::int64_t low, std::int64_t high, bool endpoint, int bits) {
    const std::int64_t smin = bits == 64 ? std::numeric_limits<std::int64_t>::min() : -(std::int64_t{1} << (bits - 1));
    const std::int64_t smax = bits == 64 ? std::numeric_limits<std::int64_t>::max() : (std::int64_t{1} << (bits - 1)) - 1;
    if (!endpoint) {
        if (high == std::numeric_limits<std::int64_t>::min()) throw std::invalid_argument("high is out of bounds");
        --high;
    }
    if (low < smin || low > smax || high < smin || high > smax) throw std::invalid_argument("out of bounds");
    if (low > high) throw std::invalid_argument("low > high");
    // Unsigned subtract so INT64_MIN..INT64_MAX does not overflow a signed difference.
    const std::uint64_t rng = static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low);
    std::uint64_t off = 0;
    if (bits == 64) off = static_cast<std::uint64_t>(low);
    else if (bits == 32) off = static_cast<std::uint32_t>(static_cast<std::int32_t>(low));
    else if (bits == 16) off = static_cast<std::uint16_t>(static_cast<std::int16_t>(low));
    else off = static_cast<std::uint8_t>(static_cast<std::int8_t>(low));
    return Span{off, rng};
}

}  // namespace

Generator defaultRng(std::uint64_t seed) {
    std::uint32_t words[2];
    std::size_t count = 1;
    if (seed == 0) {
        words[0] = 0;
    } else {
        words[0] = static_cast<std::uint32_t>(seed);
        const std::uint32_t hi = static_cast<std::uint32_t>(seed >> 32);
        if (hi != 0) {
            words[1] = hi;
            count = 2;
        }
    }
    return defaultRng(words, count);
}

Generator defaultRng(const std::uint32_t *entropy, std::size_t count) {
    if (count > 0 && entropy == nullptr) throw std::invalid_argument("entropy is null");
    Generator generator;
    generator.seedFromWords(entropy, count);
    return generator;
}

void standardNormal(std::uint64_t seed, double *dst, std::size_t count) {
    Generator generator = defaultRng(seed);
    generator.standardNormal(dst, count);
}

void Generator::seedFromWords(const std::uint32_t *entropy, std::size_t count) {
    std::uint32_t pool[4];
    mixEntropy(pool, entropy, count);
    std::uint32_t words[8];
    std::uint32_t hash = kInitB;
    for (int i = 0; i < 8; ++i) {
        std::uint32_t data = pool[i % 4];
        data ^= hash;
        hash *= kMultB;
        data *= hash;
        data ^= data >> 16;
        words[i] = data;
    }
    std::uint64_t packed[4];
    for (int i = 0; i < 4; ++i)
        packed[i] = static_cast<std::uint64_t>(words[2 * i]) | (static_cast<std::uint64_t>(words[2 * i + 1]) << 32);

    const Wide initState{packed[0], packed[1]};
    const Wide initSeq{packed[2], packed[3]};
    stateHi_ = 0;
    stateLo_ = 0;
    incHi_ = (initSeq.hi << 1) | (initSeq.lo >> 63);
    incLo_ = (initSeq.lo << 1) | 1ULL;
    // pcg_setseq_128_srandom_r: step, add the state, step. The first user
    // draw is a later step. These two steps do not produce a value.
    step();
    const Wide summed = add128(Wide{stateHi_, stateLo_}, initState);
    stateHi_ = summed.hi;
    stateLo_ = summed.lo;
    step();
    hasUint32_ = 0;
    uinteger_ = 0;
}

void Generator::step() {
    const Wide next = add128(mul128(Wide{stateHi_, stateLo_}, Wide{kMultHi, kMultLo}), Wide{incHi_, incLo_});
    stateHi_ = next.hi;
    stateLo_ = next.lo;
}

std::uint64_t Generator::nextUint64() {
    step();
    return rotr64(stateHi_ ^ stateLo_, static_cast<unsigned>(stateHi_ >> 58));
}

std::uint32_t Generator::nextUint32() {
    if (hasUint32_) {
        hasUint32_ = 0;
        return uinteger_;
    }
    const std::uint64_t next = nextUint64();
    hasUint32_ = 1;
    uinteger_ = static_cast<std::uint32_t>(next >> 32);
    return static_cast<std::uint32_t>(next);
}

float Generator::nextFloat() {
    return static_cast<float>(nextUint32() >> 8) * 0x1.0p-24f;
}

double Generator::random() {
    return static_cast<double>(nextUint64() >> 11) * 0x1.0p-53;
}

void Generator::random(double *out, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) out[i] = random();
}

void Generator::random(float *out, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) out[i] = nextFloat();
}

double Generator::standardNormal() {
    const double *wi = wiDouble();
    const double *fi = fiDouble();
    const double radius = norR();
    const double invRadius = norInvR();
    for (;;) {
        std::uint64_t r = nextUint64();
        const int idx = static_cast<int>(r & 0xffu);
        r >>= 8;
        const unsigned sign = static_cast<unsigned>(r & 0x1u);
        const std::uint64_t rabs = (r >> 1) & 0x000fffffffffffffULL;
        double x = static_cast<double>(rabs) * wi[idx];
        if (sign) x = -x;
        if (rabs < kKiDouble[idx]) return x;
        if (idx == 0) {
            for (;;) {
                const double xx = -invRadius * std::log1p(-random());
                const double yy = -std::log1p(-random());
                if (yy + yy > xx * xx) return ((rabs >> 8) & 0x1u) ? -(radius + xx) : radius + xx;
            }
        }
        const double left = (fi[idx - 1] - fi[idx]) * random() + fi[idx];
        if (left < std::exp(-0.5 * x * x)) return x;
    }
}

void Generator::standardNormal(double *out, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) out[i] = standardNormal();
}

void Generator::standardNormal(float *out, std::size_t size) {
    const float *wi = wiFloat();
    const float *fi = fiFloat();
    const float radius = norRf();
    const float invRadius = norInvRf();
    for (std::size_t i = 0; i < size; ++i) {
        for (;;) {
            std::uint32_t r = nextUint32();
            const int idx = static_cast<int>(r & 0xffu);
            const unsigned sign = (r >> 8) & 0x1u;
            const std::uint32_t rabs = (r >> 9) & 0x0007ffffu;
            float x = static_cast<float>(rabs) * wi[idx];
            if (sign) x = -x;
            if (rabs < kKiFloat[idx]) {
                out[i] = x;
                break;
            }
            if (idx == 0) {
                bool accepted = false;
                while (!accepted) {
                    const float xx = -invRadius * std::log1pf(-nextFloat());
                    const float yy = -std::log1pf(-nextFloat());
                    if (yy + yy > xx * xx) {
                        const float shifted = radius + xx;
                        out[i] = ((rabs >> 8) & 0x1u) ? -shifted : shifted;
                        accepted = true;
                    }
                }
                break;
            }
            const float left = (fi[idx - 1] - fi[idx]) * nextFloat() + fi[idx];
            const double xd = static_cast<double>(x);
            if (static_cast<double>(left) < std::exp(-0.5 * xd * xd)) {
                out[i] = x;
                break;
            }
        }
    }
}

double Generator::normal(double loc, double scale) {
    requireScale(scale);
    const double z = standardNormal();
    return loc + scale * z;
}

void Generator::normal(double *out, std::size_t size, double loc, double scale) {
    requireScale(scale);
    for (std::size_t i = 0; i < size; ++i) {
        const double z = standardNormal();
        out[i] = loc + scale * z;
    }
}

std::uint64_t Generator::lemire64(std::uint64_t rng) {
    const std::uint64_t rngExcl = rng + 1ULL;
    std::uint64_t x = nextUint64();
    Prod prod = mul64(x, rngExcl);
    std::uint64_t leftover = prod.lo;
    if (leftover < rngExcl) {
        const std::uint64_t threshold = (~std::uint64_t{0} - rng) % rngExcl;
        while (leftover < threshold) {
            x = nextUint64();
            prod = mul64(x, rngExcl);
            leftover = prod.lo;
        }
    }
    return prod.hi;
}

std::uint32_t Generator::lemire32(std::uint32_t rng) {
    const std::uint32_t rngExcl = rng + 1u;
    std::uint64_t m = static_cast<std::uint64_t>(nextUint32()) * rngExcl;
    std::uint32_t leftover = static_cast<std::uint32_t>(m);
    if (leftover < rngExcl) {
        const std::uint32_t threshold = (0xFFFFFFFFu - rng) % rngExcl;
        while (leftover < threshold) {
            m = static_cast<std::uint64_t>(nextUint32()) * rngExcl;
            leftover = static_cast<std::uint32_t>(m);
        }
    }
    return static_cast<std::uint32_t>(m >> 32);
}

std::uint16_t Generator::bufferedUint16(int &remaining, std::uint32_t &buf) {
    if (remaining == 0) {
        buf = nextUint32();
        remaining = 1;
    } else {
        buf >>= 16;
        remaining -= 1;
    }
    return static_cast<std::uint16_t>(buf);
}

std::uint16_t Generator::lemire16(std::uint16_t rng, int &remaining, std::uint32_t &buf) {
    const std::uint16_t rngExcl = static_cast<std::uint16_t>(rng + 1u);
    std::uint32_t m = static_cast<std::uint32_t>(bufferedUint16(remaining, buf)) * rngExcl;
    std::uint16_t leftover = static_cast<std::uint16_t>(m);
    if (leftover < rngExcl) {
        const std::uint16_t threshold = static_cast<std::uint16_t>((0xFFFFu - rng) % rngExcl);
        while (leftover < threshold) {
            m = static_cast<std::uint32_t>(bufferedUint16(remaining, buf)) * rngExcl;
            leftover = static_cast<std::uint16_t>(m);
        }
    }
    return static_cast<std::uint16_t>(m >> 16);
}

std::uint8_t Generator::bufferedUint8(int &remaining, std::uint32_t &buf) {
    if (remaining == 0) {
        buf = nextUint32();
        remaining = 3;
    } else {
        buf >>= 8;
        remaining -= 1;
    }
    return static_cast<std::uint8_t>(buf);
}

std::uint8_t Generator::lemire8(std::uint8_t rng, int &remaining, std::uint32_t &buf) {
    const std::uint8_t rngExcl = static_cast<std::uint8_t>(rng + 1u);
    std::uint16_t m = static_cast<std::uint16_t>(static_cast<std::uint16_t>(bufferedUint8(remaining, buf)) * rngExcl);
    std::uint8_t leftover = static_cast<std::uint8_t>(m);
    if (leftover < rngExcl) {
        const std::uint8_t threshold = static_cast<std::uint8_t>((0xFFu - rng) % rngExcl);
        while (leftover < threshold) {
            m = static_cast<std::uint16_t>(static_cast<std::uint16_t>(bufferedUint8(remaining, buf)) * rngExcl);
            leftover = static_cast<std::uint8_t>(m);
        }
    }
    return static_cast<std::uint8_t>(m >> 8);
}

void Generator::fill64(std::uint64_t *out, std::size_t size, std::uint64_t off, std::uint64_t rng) {
    if (rng == 0) {
        for (std::size_t i = 0; i < size; ++i) out[i] = off;
        return;
    }
    if (rng <= 0xFFFFFFFFULL) {
        if (rng == 0xFFFFFFFFULL) {
            for (std::size_t i = 0; i < size; ++i) out[i] = off + nextUint32();
            return;
        }
        const auto narrow = static_cast<std::uint32_t>(rng);
        for (std::size_t i = 0; i < size; ++i) out[i] = off + lemire32(narrow);
        return;
    }
    if (rng == ~std::uint64_t{0}) {
        for (std::size_t i = 0; i < size; ++i) out[i] = off + nextUint64();
        return;
    }
    for (std::size_t i = 0; i < size; ++i) out[i] = off + lemire64(rng);
}

void Generator::fill32(std::uint32_t *out, std::size_t size, std::uint32_t off, std::uint32_t rng) {
    if (rng == 0) {
        for (std::size_t i = 0; i < size; ++i) out[i] = off;
        return;
    }
    if (rng == 0xFFFFFFFFu) {
        for (std::size_t i = 0; i < size; ++i) out[i] = off + nextUint32();
        return;
    }
    for (std::size_t i = 0; i < size; ++i) out[i] = off + lemire32(rng);
}

void Generator::fill16(std::uint16_t *out, std::size_t size, std::uint16_t off, std::uint16_t rng) {
    if (rng == 0) {
        for (std::size_t i = 0; i < size; ++i) out[i] = off;
        return;
    }
    int remaining = 0;
    std::uint32_t buf = 0;
    if (rng == 0xFFFFu) {
        for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint16_t>(off + bufferedUint16(remaining, buf));
        return;
    }
    for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint16_t>(off + lemire16(rng, remaining, buf));
}

void Generator::fill8(std::uint8_t *out, std::size_t size, std::uint8_t off, std::uint8_t rng) {
    if (rng == 0) {
        for (std::size_t i = 0; i < size; ++i) out[i] = off;
        return;
    }
    int remaining = 0;
    std::uint32_t buf = 0;
    if (rng == 0xFFu) {
        for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint8_t>(off + bufferedUint8(remaining, buf));
        return;
    }
    for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint8_t>(off + lemire8(rng, remaining, buf));
}

std::int64_t Generator::integers(std::int64_t low) {
    return integers(0, low, false);
}

std::int64_t Generator::integers(std::int64_t low, std::int64_t high, bool endpoint) {
    std::int64_t value = 0;
    integers(&value, 1, low, high, endpoint);
    return value;
}

void Generator::integers(std::int64_t *out, std::size_t size, std::int64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::int64_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint) {
    const Span span = signedSpan(low, high, endpoint, 64);
    std::vector<std::uint64_t> raw(size);
    fill64(raw.data(), size, span.off, span.rng);
    if (size > 0) std::memcpy(out, raw.data(), size * sizeof(std::uint64_t));
}

void Generator::integers(std::int32_t *out, std::size_t size, std::int64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::int32_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint) {
    const Span span = signedSpan(low, high, endpoint, 32);
    std::vector<std::uint32_t> raw(size);
    fill32(raw.data(), size, static_cast<std::uint32_t>(span.off), static_cast<std::uint32_t>(span.rng));
    if (size > 0) std::memcpy(out, raw.data(), size * sizeof(std::uint32_t));
}

void Generator::integers(std::int16_t *out, std::size_t size, std::int64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::int16_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint) {
    const Span span = signedSpan(low, high, endpoint, 16);
    std::vector<std::uint16_t> raw(size);
    fill16(raw.data(), size, static_cast<std::uint16_t>(span.off), static_cast<std::uint16_t>(span.rng));
    if (size > 0) std::memcpy(out, raw.data(), size * sizeof(std::uint16_t));
}

void Generator::integers(std::int8_t *out, std::size_t size, std::int64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::int8_t *out, std::size_t size, std::int64_t low, std::int64_t high, bool endpoint) {
    const Span span = signedSpan(low, high, endpoint, 8);
    std::vector<std::uint8_t> raw(size);
    fill8(raw.data(), size, static_cast<std::uint8_t>(span.off), static_cast<std::uint8_t>(span.rng));
    if (size > 0) std::memcpy(out, raw.data(), size);
}

void Generator::integers(std::uint64_t *out, std::size_t size, std::uint64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::uint64_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint) {
    const Span span = unsignedSpan(low, high, endpoint, 64);
    fill64(out, size, span.off, span.rng);
}

void Generator::integers(std::uint32_t *out, std::size_t size, std::uint64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::uint32_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint) {
    const Span span = unsignedSpan(low, high, endpoint, 32);
    fill32(out, size, static_cast<std::uint32_t>(span.off), static_cast<std::uint32_t>(span.rng));
}

void Generator::integers(std::uint16_t *out, std::size_t size, std::uint64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::uint16_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint) {
    const Span span = unsignedSpan(low, high, endpoint, 16);
    fill16(out, size, static_cast<std::uint16_t>(span.off), static_cast<std::uint16_t>(span.rng));
}

void Generator::integers(std::uint8_t *out, std::size_t size, std::uint64_t low) {
    integers(out, size, 0, low, false);
}

void Generator::integers(std::uint8_t *out, std::size_t size, std::uint64_t low, std::uint64_t high, bool endpoint) {
    const Span span = unsignedSpan(low, high, endpoint, 8);
    fill8(out, size, static_cast<std::uint8_t>(span.off), static_cast<std::uint8_t>(span.rng));
}

}  // namespace fpk::edit
