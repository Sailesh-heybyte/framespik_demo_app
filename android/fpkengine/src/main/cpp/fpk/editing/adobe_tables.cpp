#include "adobe_tables.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include <opencv2/imgproc.hpp>
#include <zlib.h>

namespace fpk::edit {

namespace {

constexpr int kMaxTableBytes = 8 * 1024 * 1024;
constexpr int kChunk = 262144;

const char kAlphabet[] =
    "0123456789"
    "abcdefghijklmnopqrstuvwxyz"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    ".-:+=^!/*?`'|()[]{}@%$#";

int digitOf(unsigned char c) {
    const char *found = std::strchr(kAlphabet, static_cast<char>(c));
    return found ? static_cast<int>(found - kAlphabet) : -1;
}

struct D3 {
    double m[3][3];
};

D3 mul(const D3 &a, const D3 &b) {
    D3 o{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
    return o;
}

D3 inv3(const D3 &a) {
    const double c00 = a.m[1][1] * a.m[2][2] - a.m[1][2] * a.m[2][1];
    const double c01 = a.m[1][2] * a.m[2][0] - a.m[1][0] * a.m[2][2];
    const double c02 = a.m[1][0] * a.m[2][1] - a.m[1][1] * a.m[2][0];
    const double det = a.m[0][0] * c00 + a.m[0][1] * c01 + a.m[0][2] * c02;
    D3 o{};
    o.m[0][0] = c00 / det;
    o.m[1][0] = c01 / det;
    o.m[2][0] = c02 / det;
    o.m[0][1] = (a.m[0][2] * a.m[2][1] - a.m[0][1] * a.m[2][2]) / det;
    o.m[1][1] = (a.m[0][0] * a.m[2][2] - a.m[0][2] * a.m[2][0]) / det;
    o.m[2][1] = (a.m[0][1] * a.m[2][0] - a.m[0][0] * a.m[2][1]) / det;
    o.m[0][2] = (a.m[0][1] * a.m[1][2] - a.m[0][2] * a.m[1][1]) / det;
    o.m[1][2] = (a.m[0][2] * a.m[1][0] - a.m[0][0] * a.m[1][2]) / det;
    o.m[2][2] = (a.m[0][0] * a.m[1][1] - a.m[0][1] * a.m[1][0]) / det;
    return o;
}

Mat3 toF32(const D3 &a) {
    Mat3 o;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) o.m[r * 3 + c] = static_cast<float>(a.m[r][c]);
    return o;
}

D3 lit(double a00, double a01, double a02, double a10, double a11, double a12, double a20, double a21, double a22) {
    return D3{{{a00, a01, a02}, {a10, a11, a12}, {a20, a21, a22}}};
}

struct Mats {
    Mat3 fromS;
    Mat3 toS;
};

Mats pairFor(const D3 &toXyz, const D3 &source) {
    const D3 from = mul(inv3(toXyz), source);
    const D3 back = inv3(D3{{{static_cast<double>(toF32(from).m[0]), static_cast<double>(toF32(from).m[1]),
                               static_cast<double>(toF32(from).m[2])},
                              {static_cast<double>(toF32(from).m[3]), static_cast<double>(toF32(from).m[4]),
                               static_cast<double>(toF32(from).m[5])},
                              {static_cast<double>(toF32(from).m[6]), static_cast<double>(toF32(from).m[7]),
                               static_cast<double>(toF32(from).m[8])}}});
    // TO_SRGB is inv of the float64 matrix, then cast to float32 — matching
    // np.linalg.inv(matrix.astype(np.float64)).astype(np.float32) on the float32 FROM matrix
    // promoted back. Python does inv(float32_matrix.astype(float64)).
    Mats out;
    out.fromS = toF32(from);
    D3 from64{};
    for (int i = 0; i < 9; ++i) from64.m[i / 3][i % 3] = static_cast<double>(out.fromS.m[i]);
    out.toS = toF32(inv3(from64));
    (void)back;
    return out;
}

const Mats &matrices() {
    static const Mats table = [] {
        const D3 srgb = lit(0.4124564, 0.3575761, 0.1804375, 0.2126729, 0.7151522, 0.0721750, 0.0193339, 0.1191920, 0.9503041);
        const D3 adobe = lit(0.5767309, 0.1855540, 0.1881852, 0.2973769, 0.6273491, 0.0752741, 0.0270343, 0.0706872, 0.9911085);
        const D3 p3 = lit(0.4865709, 0.2656677, 0.1982173, 0.2289746, 0.6917385, 0.0792869, 0.0000000, 0.0451134, 1.0439444);
        const D3 rec = lit(0.6369580, 0.1446169, 0.1688810, 0.2627002, 0.6779981, 0.0593017, 0.0000000, 0.0280727, 1.0609851);
        const D3 pro = lit(0.7976749, 0.1351917, 0.0313534, 0.2880402, 0.7118741, 0.0000857, 0.0000000, 0.0000000, 0.8252100);
        const D3 bradford = lit(1.0478112, 0.0228866, -0.0501270, 0.0295424, 0.9904844, -0.0170491, -0.0092345, 0.0150436, 0.7521316);
        const D3 eye = lit(1, 0, 0, 0, 1, 0, 0, 0, 1);
        struct Named {
            const char *name;
            D3 xyz;
            bool prophoto;
        };
        // Stored by the lookup below, not this list.
        (void)eye;
        (void)bradford;
        Mats dummy{};
        (void)dummy;
        (void)srgb;
        (void)adobe;
        (void)p3;
        (void)rec;
        (void)pro;
        return dummy;
    }();
    (void)table;
    static Mats srgbM, adobeM, p3M, recM, proM;
    static bool ready = false;
    if (!ready) {
        const D3 srgb = lit(0.4124564, 0.3575761, 0.1804375, 0.2126729, 0.7151522, 0.0721750, 0.0193339, 0.1191920, 0.9503041);
        const D3 adobe = lit(0.5767309, 0.1855540, 0.1881852, 0.2973769, 0.6273491, 0.0752741, 0.0270343, 0.0706872, 0.9911085);
        const D3 p3 = lit(0.4865709, 0.2656677, 0.1982173, 0.2289746, 0.6917385, 0.0792869, 0.0000000, 0.0451134, 1.0439444);
        const D3 rec = lit(0.6369580, 0.1446169, 0.1688810, 0.2627002, 0.6779981, 0.0593017, 0.0000000, 0.0280727, 1.0609851);
        const D3 pro = lit(0.7976749, 0.1351917, 0.0313534, 0.2880402, 0.7118741, 0.0000857, 0.0000000, 0.0000000, 0.8252100);
        const D3 bradford = lit(1.0478112, 0.0228866, -0.0501270, 0.0295424, 0.9904844, -0.0170491, -0.0092345, 0.0150436, 0.7521316);
        const D3 eye = lit(1, 0, 0, 0, 1, 0, 0, 0, 1);
        auto build = [&](const D3 &xyz, bool prophoto) {
            D3 source = srgb;
            if (prophoto) source = mul(bradford, srgb);
            if (&xyz == &srgb && !prophoto) {
                Mats id;
                id.fromS = toF32(eye);
                id.toS = toF32(eye);
                return id;
            }
            return pairFor(xyz, source);
        };
        srgbM = build(srgb, false);
        // srgb space is eye, not inv(xyz)@xyz. _srgb_to returns eye when space == 'srgb'.
        srgbM.fromS = toF32(eye);
        srgbM.toS = toF32(eye);
        adobeM = pairFor(adobe, srgb);
        p3M = pairFor(p3, srgb);
        recM = pairFor(rec, srgb);
        proM = pairFor(pro, mul(bradford, srgb));
        ready = true;
    }
    static Mats sink = srgbM;
    (void)sink;
    return srgbM;
}

float encode1(float linear, const std::string &gamma) {
    const float x = std::min(1.f, std::max(0.f, linear));
    if (gamma == "srgb") return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.f / 2.4f) - 0.055f;
    if (gamma == "1.8") return std::pow(x, 1.f / 1.8f);
    if (gamma == "2.2") return std::pow(x, 1.f / 2.2f);
    if (gamma == "rec2020")
        return x < 0.018053968510807f ? x * 4.5f : 1.09929682680944f * std::pow(x, 0.45f) - 0.09929682680944f;
    return x;
}

float decode1(float encoded, const std::string &gamma) {
    const float x = std::min(1.f, std::max(0.f, encoded));
    if (gamma == "srgb") return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
    if (gamma == "1.8") return std::pow(x, 1.8f);
    if (gamma == "2.2") return std::pow(x, 2.2f);
    if (gamma == "rec2020")
        return x < 0.081242858298635f ? x / 4.5f
                                       : std::pow((x + 0.09929682680944f) / 1.09929682680944f, 1.f / 0.45f);
    return x;
}

void rgbToHsv6(float r, float g, float b, float &hue, float &sat, float &value) {
    value = std::max(r, std::max(g, b));
    const float gap = value - std::min(r, std::min(g, b));
    const float safe = gap > 0.f ? gap : 1.f;
    if (value == r) hue = (g - b) / safe;
    else if (value == g) hue = 2.f + (b - r) / safe;
    else hue = 4.f + (r - g) / safe;
    if (hue < 0.f) hue += 6.f;
    if (!(gap > 0.f)) hue = 0.f;
    sat = gap > 0.f ? gap / (value > 0.f ? value : 1.f) : 0.f;
}

void hsv6ToRgb(float hue, float sat, float value, float &r, float &g, float &b) {
    hue = std::fmod(hue, 6.f);
    if (hue < 0.f) hue += 6.f;
    const int sector = static_cast<int>(std::floor(hue)) % 6;
    const float fraction = hue - std::floor(hue);
    const float p = value * (1.f - sat);
    const float q = value * (1.f - sat * fraction);
    const float t = value * (1.f - sat * (1.f - fraction));
    const float reds[] = {value, q, p, p, t, value};
    const float greens[] = {t, value, value, q, p, p};
    const float blues[] = {p, p, t, value, value, q};
    r = reds[sector];
    g = greens[sector];
    b = blues[sector];
}

uint32_t readU32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
}

std::string md5Hex(const uint8_t *data, size_t n);

}  // namespace

#if __has_include("adobe_matrices.inc")
#include "adobe_matrices.inc"
#define FPK_SAW_ADOBE_INC 1
#endif

namespace {

Mat3 matFromBits(const uint32_t *bits) {
    Mat3 out;
    for (int i = 0; i < 9; ++i) std::memcpy(&out.m[i], &bits[i], sizeof(float));
    return out;
}

}  // namespace

const Mat3 &fromSrgbMatrix(const std::string &space) {
#ifdef FPK_SAW_ADOBE_INC
    static Mat3 stored[16];
    static std::string names[16];
    static int count = 0;
    static bool ready = false;
    if (!ready) {
        count = std::min(FPK_COLOR_SPACE_COUNT, 16);
        for (int i = 0; i < count; ++i) {
            names[i] = FPK_COLOR_SPACES[i];
            stored[i] = matFromBits(FPK_FROM_SRGB[i]);
        }
        ready = true;
    }
    for (int i = 0; i < count; ++i)
        if (names[i] == space) return stored[i];
    return stored[0];
#else
    static Mat3 srgb, adobe, p3, rec, pro;
    static bool ready = false;
    if (!ready) {
        const D3 s = lit(0.4124564, 0.3575761, 0.1804375, 0.2126729, 0.7151522, 0.0721750, 0.0193339, 0.1191920, 0.9503041);
        const D3 a = lit(0.5767309, 0.1855540, 0.1881852, 0.2973769, 0.6273491, 0.0752741, 0.0270343, 0.0706872, 0.9911085);
        const D3 p = lit(0.4865709, 0.2656677, 0.1982173, 0.2289746, 0.6917385, 0.0792869, 0.0000000, 0.0451134, 1.0439444);
        const D3 r = lit(0.6369580, 0.1446169, 0.1688810, 0.2627002, 0.6779981, 0.0593017, 0.0000000, 0.0280727, 1.0609851);
        const D3 o = lit(0.7976749, 0.1351917, 0.0313534, 0.2880402, 0.7118741, 0.0000857, 0.0000000, 0.0000000, 0.8252100);
        const D3 b = lit(1.0478112, 0.0228866, -0.0501270, 0.0295424, 0.9904844, -0.0170491, -0.0092345, 0.0150436, 0.7521316);
        const D3 eye = lit(1, 0, 0, 0, 1, 0, 0, 0, 1);
        srgb = toF32(eye);
        adobe = pairFor(a, s).fromS;
        p3 = pairFor(p, s).fromS;
        rec = pairFor(r, s).fromS;
        pro = pairFor(o, mul(b, s)).fromS;
        ready = true;
    }
    if (space == "adobe") return adobe;
    if (space == "p3") return p3;
    if (space == "rec2020") return rec;
    if (space == "prophoto") return pro;
    return srgb;
#endif
}

const Mat3 &toSrgbMatrix(const std::string &space) {
#ifdef FPK_SAW_ADOBE_INC
    static Mat3 stored[16];
    static std::string names[16];
    static int count = 0;
    static bool ready = false;
    if (!ready) {
        count = std::min(FPK_COLOR_SPACE_COUNT, 16);
        for (int i = 0; i < count; ++i) {
            names[i] = FPK_COLOR_SPACES[i];
            stored[i] = matFromBits(FPK_TO_SRGB[i]);
        }
        ready = true;
    }
    for (int i = 0; i < count; ++i)
        if (names[i] == space) return stored[i];
    return stored[0];
#else
    static Mat3 srgb, adobe, p3, rec, pro;
    static bool ready = false;
    if (!ready) {
        auto invOf = [](const Mat3 &m) {
            D3 d{};
            for (int i = 0; i < 9; ++i) d.m[i / 3][i % 3] = static_cast<double>(m.m[i]);
            return toF32(inv3(d));
        };
        srgb = invOf(fromSrgbMatrix("srgb"));
        adobe = invOf(fromSrgbMatrix("adobe"));
        p3 = invOf(fromSrgbMatrix("p3"));
        rec = invOf(fromSrgbMatrix("rec2020"));
        pro = invOf(fromSrgbMatrix("prophoto"));
        ready = true;
    }
    if (space == "adobe") return adobe;
    if (space == "p3") return p3;
    if (space == "rec2020") return rec;
    if (space == "prophoto") return pro;
    return srgb;
#endif
}

namespace {

// MD5 (RFC 1321), little-endian words, hex uppercase to match hashlib.md5().hexdigest().upper().
std::string md5Hex(const uint8_t *data, size_t n) {
    uint32_t s0 = 0x67452301u, s1 = 0xefcdab89u, s2 = 0x98badcfeu, s3 = 0x10325476u;
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int SH[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                               14, 20, 5,  9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                               4,  11, 16, 23, 6,  10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6,  10, 15, 21};
    std::vector<uint8_t> msg(data, data + n);
    const uint64_t bits = static_cast<uint64_t>(n) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 0; i < 8; ++i) msg.push_back(static_cast<uint8_t>((bits >> (8 * i)) & 0xff));
    auto rotl = [](uint32_t x, int c) { return (x << c) | (x >> (32 - c)); };
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            const uint8_t *p = msg.data() + off + i * 4;
            m[i] = static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
        }
        uint32_t a = s0, b = s1, c = s2, d = s3;
        for (int i = 0; i < 64; ++i) {
            uint32_t f, g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            const uint32_t t = d;
            d = c;
            c = b;
            b = b + rotl(a + f + K[i] + m[g], SH[i]);
            a = t;
        }
        s0 += a;
        s1 += b;
        s2 += c;
        s3 += d;
    }
    uint8_t out[16];
    uint32_t st[4] = {s0, s1, s2, s3};
    for (int i = 0; i < 4; ++i) {
        out[i * 4] = static_cast<uint8_t>(st[i] & 0xff);
        out[i * 4 + 1] = static_cast<uint8_t>((st[i] >> 8) & 0xff);
        out[i * 4 + 2] = static_cast<uint8_t>((st[i] >> 16) & 0xff);
        out[i * 4 + 3] = static_cast<uint8_t>((st[i] >> 24) & 0xff);
    }
    static const char *hexd = "0123456789ABCDEF";
    std::string hex(32, '0');
    for (int i = 0; i < 16; ++i) {
        hex[i * 2] = hexd[out[i] >> 4];
        hex[i * 2 + 1] = hexd[out[i] & 0xf];
    }
    return hex;
}

}  // namespace

std::vector<uint8_t> decodeBlob(const std::string &text, const std::string &key) {
    if (text.size() > static_cast<size_t>(kMaxTableBytes) * 2) throw TableError("table too large");
    std::vector<int> digits;
    digits.reserve(text.size());
    for (unsigned char c : text) {
        const int d = digitOf(c);
        if (d >= 0) digits.push_back(d);
    }
    const size_t whole = digits.size() / 5 * 5;
    std::vector<uint8_t> out;
    out.reserve(whole / 5 * 4 + 4);
    for (size_t i = 0; i < whole; i += 5) {
        uint64_t value = 0;
        uint64_t place = 1;
        for (int k = 0; k < 5; ++k) {
            value += static_cast<uint64_t>(digits[i + k]) * place;
            place *= 85;
        }
        const uint32_t word = static_cast<uint32_t>(value & 0xffffffffu);
        out.push_back(static_cast<uint8_t>(word & 0xff));
        out.push_back(static_cast<uint8_t>((word >> 8) & 0xff));
        out.push_back(static_cast<uint8_t>((word >> 16) & 0xff));
        out.push_back(static_cast<uint8_t>((word >> 24) & 0xff));
    }
    if (digits.size() > whole) {
        uint64_t value = 0;
        uint64_t place = 1;
        const size_t rest = digits.size() - whole;
        for (size_t k = 0; k < rest; ++k) {
            value += static_cast<uint64_t>(digits[whole + k]) * place;
            place *= 85;
        }
        const uint32_t word = static_cast<uint32_t>(value & 0xffffffffu);
        const size_t keep = rest - 1;
        for (size_t k = 0; k < keep; ++k) out.push_back(static_cast<uint8_t>((word >> (8 * k)) & 0xff));
    }
    if (out.size() < 5) throw TableError("table too short");
    const uint32_t declared = readU32(out.data());
    if (declared > static_cast<uint32_t>(kMaxTableBytes)) throw TableError("table too large");
    std::vector<uint8_t> data(declared);
    uLongf dest = declared;
    if (uncompress(data.data(), &dest, out.data() + 4, static_cast<uLong>(out.size() - 4)) != Z_OK)
        throw TableError("table does not decompress");
    data.resize(dest);
    if (data.size() != declared) throw TableError("table size does not match");
    if (!key.empty()) {
        std::string want = key;
        for (char &c : want) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (md5Hex(data.data(), data.size()) != want) throw TableError("table does not match its key");
    }
    return data;
}

std::string tableKey(const std::vector<uint8_t> &data) { return md5Hex(data.data(), data.size()); }

ParsedTable parseTable(const std::vector<uint8_t> &data) {
    if (data.size() < 20) throw TableError("table too short");
    const uint32_t kind = readU32(data.data());
    const uint32_t version = readU32(data.data() + 4);
    ParsedTable parsed;
    if (kind == 0) {
        if (version != 1 && version != 2) throw TableError("unknown look table version");
        const uint32_t hue = readU32(data.data() + 8);
        const uint32_t sat = readU32(data.data() + 12);
        const uint32_t val = readU32(data.data() + 16);
        if (!(hue >= 1 && hue <= 360 && sat >= 2 && sat <= 256 && val >= 1 && val <= 256))
            throw TableError("look table divisions out of range");
        const size_t count = static_cast<size_t>(hue) * sat * val;
        const size_t end = 20 + count * 12;
        if (data.size() < end + 4) throw TableError("look table truncated");
        LookTable table;
        table.hueDivisions = static_cast<int>(hue);
        table.satDivisions = static_cast<int>(sat);
        table.valDivisions = static_cast<int>(val);
        table.deltas.resize(count * 3);
        std::memcpy(table.deltas.data(), data.data() + 20, count * 12);
        for (float v : table.deltas)
            if (!std::isfinite(v)) throw TableError("look table has bad numbers");
        const uint32_t encoding = readU32(data.data() + end);
        table.srgbEncoded = encoding == 1;
        double low = 0, high = 2;
        if (version >= 2 && data.size() >= end + 20) {
            std::memcpy(&low, data.data() + end + 4, 8);
            std::memcpy(&high, data.data() + end + 12, 8);
            if (!(std::isfinite(low) && std::isfinite(high)) || !(high > low)) {
                low = 0;
                high = 2;
            }
        }
        table.minAmount = low;
        table.maxAmount = high;
        parsed.look = true;
        parsed.lookTable = std::move(table);
        return parsed;
    }
    if (kind != 1) throw TableError("unknown table kind");
    if (version != 1) throw TableError("unknown rgb table version");
    const uint32_t dimensions = readU32(data.data() + 8);
    const uint32_t divisions = readU32(data.data() + 12);
    size_t count = 0;
    if (dimensions == 3) {
        if (divisions < 2 || divisions > 128) throw TableError("rgb table divisions out of range");
        count = static_cast<size_t>(divisions) * divisions * divisions;
    } else if (dimensions == 1) {
        if (divisions < 2 || divisions > 4096) throw TableError("rgb table divisions out of range");
        count = divisions;
    } else {
        throw TableError("rgb table must be 1D or 3D");
    }
    const size_t end = 16 + count * 6;
    if (data.size() < end + 12) throw TableError("rgb table truncated");
    std::vector<int64_t> nop(divisions);
    for (uint32_t i = 0; i < divisions; ++i)
        nop[i] = (static_cast<int64_t>(i) * 0xFFFF + (divisions >> 1)) / (divisions - 1);
    std::vector<float> samples(count * 3);
    const uint8_t *raw = data.data() + 16;
    auto u16 = [](const uint8_t *p) { return static_cast<int>(p[0] | (p[1] << 8)); };
    if (dimensions == 3) {
        const int n = static_cast<int>(divisions);
        for (int r = 0; r < n; ++r)
            for (int g = 0; g < n; ++g)
                for (int b = 0; b < n; ++b) {
                    const size_t i = (static_cast<size_t>(r) * n + g) * n + b;
                    int ch[3] = {u16(raw + (i * 3) * 2), u16(raw + (i * 3 + 1) * 2), u16(raw + (i * 3 + 2) * 2)};
                    ch[0] = (ch[0] + static_cast<int>(nop[r])) & 0xFFFF;
                    ch[1] = (ch[1] + static_cast<int>(nop[g])) & 0xFFFF;
                    ch[2] = (ch[2] + static_cast<int>(nop[b])) & 0xFFFF;
                    samples[i * 3] = static_cast<float>(ch[0] / 65535.0);
                    samples[i * 3 + 1] = static_cast<float>(ch[1] / 65535.0);
                    samples[i * 3 + 2] = static_cast<float>(ch[2] / 65535.0);
                }
    } else {
        for (uint32_t i = 0; i < divisions; ++i) {
            for (int c = 0; c < 3; ++c) {
                int v = (u16(raw + (i * 3 + c) * 2) + static_cast<int>(nop[i])) & 0xFFFF;
                samples[i * 3 + c] = static_cast<float>(v / 65535.0);
            }
        }
    }
    const uint32_t primaries = readU32(data.data() + end);
    const uint32_t gamma = readU32(data.data() + end + 4);
    const uint32_t gamut = readU32(data.data() + end + 8);
    static const char *kPrim[] = {"srgb", "adobe", "prophoto", "p3", "rec2020"};
    static const char *kGam[] = {"linear", "srgb", "1.8", "2.2", "rec2020"};
    RgbTable table;
    table.dimensions = static_cast<int>(dimensions);
    table.divisions = static_cast<int>(divisions);
    table.samples = std::move(samples);
    table.primaries = primaries < 5 ? kPrim[primaries] : "prophoto";
    table.gamma = gamma < 5 ? kGam[gamma] : "linear";
    table.gamutExtend = gamut == 1;
    double low = 0, high = 1;
    if (data.size() >= end + 28) {
        std::memcpy(&low, data.data() + end + 12, 8);
        std::memcpy(&high, data.data() + end + 20, 8);
        if (!(std::isfinite(low) && std::isfinite(high)) || !(high > low) || high > 16) {
            low = 0;
            high = 1;
        }
    }
    table.minAmount = low;
    table.maxAmount = high;
    parsed.rgbTable = std::move(table);
    return parsed;
}

void srgbEncodeInto(const float *linear, float *encoded, size_t n) {
    for (size_t i = 0; i < n; ++i) encoded[i] = encode1(linear[i], "srgb");
}

void srgbDecodeInto(const float *encoded, float *linear, size_t n) {
    for (size_t i = 0; i < n; ++i) linear[i] = decode1(encoded[i], "srgb");
}

cv::Mat srgbEncode(const cv::Mat &linear) {
    cv::Mat out(linear.size(), linear.type());
    if (linear.channels() == 1) {
        srgbEncodeInto(linear.ptr<float>(), out.ptr<float>(), linear.total());
        return out;
    }
    const int h = linear.rows, w = linear.cols;
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = encode1(in[x][c], "srgb");
    }
    return out;
}

cv::Mat srgbDecode(const cv::Mat &encoded) {
    cv::Mat out(encoded.size(), encoded.type());
    const int h = encoded.rows, w = encoded.cols;
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = encoded.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = decode1(in[x][c], "srgb");
    }
    return out;
}

cv::Mat convertRgb(const cv::Mat &rgb, const Mat3 &matrix) {
    cv::Mat out(rgb.size(), CV_32FC3);
    const int h = rgb.rows, w = rgb.cols;
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x) {
            for (int r = 0; r < 3; ++r)
                o[x][r] = matrix.m[r * 3] * in[x][0] + matrix.m[r * 3 + 1] * in[x][1] + matrix.m[r * 3 + 2] * in[x][2];
        }
    }
    return out;
}

namespace {

const float *deltaAt(const LookTable &table, const std::vector<float> &scaled, int val, int hue, int sat) {
    const int H = table.hueDivisions, S = table.satDivisions;
    const size_t i = ((static_cast<size_t>(val) * H + hue) * S + sat) * 3;
    return scaled.data() + i;
}

void lookPixels(const float *rgb, float *out, int count, const LookTable &table, const std::vector<float> &deltas) {
    const int H = table.hueDivisions, S = table.satDivisions, V = table.valDivisions;
    for (int i = 0; i < count; ++i) {
        float hue, sat, value;
        rgbToHsv6(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2], hue, sat, value);
        const float hueScaled = H > 1 ? hue * (static_cast<float>(H) / 6.f) : 0.f;
        const float satScaled = sat * (S - 1);
        int hue0 = std::min(static_cast<int>(std::floor(hueScaled)), H - 1);
        if (hue0 < 0) hue0 = 0;
        const int hue1 = hue0 >= H - 1 ? 0 : hue0 + 1;
        const float hueF = hueScaled - static_cast<float>(hue0);
        int sat0 = std::min(static_cast<int>(std::floor(satScaled)), S - 2);
        if (sat0 < 0) sat0 = 0;
        const float satF = satScaled - static_cast<float>(sat0);
        float encoded = table.srgbEncoded ? encode1(value, "srgb") : std::min(1.f, std::max(0.f, value));
        float mod[3] = {0, 0, 0};
        auto accum = [&](int valIndex, float valWeight) {
            const float *d00 = deltaAt(table, deltas, valIndex, hue0, sat0);
            const float *d10 = deltaAt(table, deltas, valIndex, hue1, sat0);
            const float *d01 = deltaAt(table, deltas, valIndex, hue0, sat0 + 1);
            const float *d11 = deltaAt(table, deltas, valIndex, hue1, sat0 + 1);
            for (int c = 0; c < 3; ++c) {
                const float plane = d00[c] * (1.f - hueF) * (1.f - satF) + d10[c] * hueF * (1.f - satF) +
                                    d01[c] * (1.f - hueF) * satF + d11[c] * hueF * satF;
                mod[c] += plane * valWeight;
            }
        };
        if (V > 1) {
            const float valScaled = encoded * (V - 1);
            int val0 = static_cast<int>(std::floor(valScaled));
            val0 = std::min(std::max(val0, 0), V - 2);
            const float valF = valScaled - static_cast<float>(val0);
            accum(val0, 1.f - valF);
            accum(val0 + 1, valF);
        } else {
            accum(0, 1.f);
        }
        hue = hue + mod[0] * (6.f / 360.f);
        sat = std::min(sat * mod[1], 1.f);
        encoded = std::min(1.f, std::max(0.f, encoded * mod[2]));
        value = table.srgbEncoded ? decode1(encoded, "srgb") : encoded;
        sat = std::min(1.f, std::max(0.f, sat));
        hsv6ToRgb(hue, sat, value, out[i * 3], out[i * 3 + 1], out[i * 3 + 2]);
    }
}

std::vector<float> scaledLook(const LookTable &table, float amount) {
    amount = std::min(static_cast<float>(table.maxAmount), std::max(static_cast<float>(table.minAmount), amount));
    std::vector<float> deltas = table.deltas;
    for (size_t i = 0; i < deltas.size(); i += 3) {
        deltas[i] *= amount;
        deltas[i + 1] = 1.f + (deltas[i + 1] - 1.f) * amount;
        deltas[i + 2] = 1.f + (deltas[i + 2] - 1.f) * amount;
    }
    return deltas;
}

}  // namespace

cv::Mat applyLookTable(const cv::Mat &linearSrgb, const LookTable &table, float amount) {
    if (amount <= 0.f) return linearSrgb.clone();
    const Mat3 &toPro = fromSrgbMatrix("prophoto");
    const Mat3 &toS = toSrgbMatrix("prophoto");
    cv::Mat flat = linearSrgb.reshape(1, linearSrgb.rows * linearSrgb.cols);
    cv::Mat out(flat.size(), CV_32FC1);
    const auto deltas = scaledLook(table, amount);
    const int n = flat.rows;
    for (int start = 0; start < n; start += kChunk) {
        const int count = std::min(kChunk, n - start);
        std::vector<float> pro(static_cast<size_t>(count) * 3), looked(static_cast<size_t>(count) * 3);
        const float *in = flat.ptr<float>(start);
        for (int i = 0; i < count; ++i) {
            for (int r = 0; r < 3; ++r) {
                float v = toPro.m[r * 3] * in[i * 3] + toPro.m[r * 3 + 1] * in[i * 3 + 1] + toPro.m[r * 3 + 2] * in[i * 3 + 2];
                pro[i * 3 + r] = std::max(0.f, v);
            }
        }
        lookPixels(pro.data(), looked.data(), count, table, deltas);
        float *dst = out.ptr<float>(start);
        for (int i = 0; i < count; ++i) {
            for (int r = 0; r < 3; ++r) {
                float v = toS.m[r * 3] * looked[i * 3] + toS.m[r * 3 + 1] * looked[i * 3 + 1] + toS.m[r * 3 + 2] * looked[i * 3 + 2];
                dst[i * 3 + r] = std::min(1.f, std::max(0.f, v));
            }
        }
    }
    return out.reshape(3, linearSrgb.rows);
}

cv::Mat applyRgbTable(const cv::Mat &linearSrgb, const RgbTable &table, float amountIn) {
    const float amount = std::min(static_cast<float>(table.maxAmount), std::max(static_cast<float>(table.minAmount), amountIn));
    if (amount <= 0.f) return linearSrgb.clone();
    const Mat3 &toNative = fromSrgbMatrix(table.primaries);
    const Mat3 &back = toSrgbMatrix(table.primaries);
    cv::Mat out(linearSrgb.size(), CV_32FC3);
    const int h = linearSrgb.rows, w = linearSrgb.cols;
    const int n = table.divisions;
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = linearSrgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x) {
            float native[3], encoded[3], mapped[3];
            for (int r = 0; r < 3; ++r)
                native[r] = toNative.m[r * 3] * in[x][0] + toNative.m[r * 3 + 1] * in[x][1] + toNative.m[r * 3 + 2] * in[x][2];
            for (int c = 0; c < 3; ++c) encoded[c] = encode1(native[c], table.gamma);
            if (table.dimensions == 1) {
                for (int c = 0; c < 3; ++c) {
                    const float t = std::min(1.f, std::max(0.f, encoded[c])) * (n - 1);
                    const int i0 = std::min(static_cast<int>(t), n - 2);
                    const float f = t - i0;
                    mapped[c] = table.samples[i0 * 3 + c] * (1.f - f) + table.samples[(i0 + 1) * 3 + c] * f;
                }
            } else {
                float scaled[3];
                int base[3];
                float frac[3];
                for (int c = 0; c < 3; ++c) {
                    scaled[c] = std::min(1.f, std::max(0.f, encoded[c])) * (n - 1);
                    base[c] = std::min(static_cast<int>(std::floor(scaled[c])), n - 2);
                    frac[c] = scaled[c] - base[c];
                }
                auto at = [&](int r, int g, int b, float *dst) {
                    const size_t i = ((static_cast<size_t>(r) * n + g) * n + b) * 3;
                    dst[0] = table.samples[i];
                    dst[1] = table.samples[i + 1];
                    dst[2] = table.samples[i + 2];
                };
                float c000[3], c111[3], c100[3], c010[3], c001[3], c110[3], c101[3], c011[3];
                at(base[0], base[1], base[2], c000);
                at(base[0] + 1, base[1] + 1, base[2] + 1, c111);
                at(base[0] + 1, base[1], base[2], c100);
                at(base[0], base[1] + 1, base[2], c010);
                at(base[0], base[1], base[2] + 1, c001);
                at(base[0] + 1, base[1] + 1, base[2], c110);
                at(base[0] + 1, base[1], base[2] + 1, c101);
                at(base[0], base[1] + 1, base[2] + 1, c011);
                const float fr = frac[0], fg = frac[1], fb = frac[2];
                const bool rg = fr >= fg, gb = fg >= fb, rb = fr >= fb;
                for (int c = 0; c < 3; ++c) {
                    float v;
                    if (rg && gb) v = c000[c] + fr * (c100[c] - c000[c]) + fg * (c110[c] - c100[c]) + fb * (c111[c] - c110[c]);
                    else if (rg && rb) v = c000[c] + fr * (c100[c] - c000[c]) + fb * (c101[c] - c100[c]) + fg * (c111[c] - c101[c]);
                    else if (rg) v = c000[c] + fb * (c001[c] - c000[c]) + fr * (c101[c] - c001[c]) + fg * (c111[c] - c101[c]);
                    else if (!gb && !rb) v = c000[c] + fb * (c001[c] - c000[c]) + fg * (c011[c] - c001[c]) + fr * (c111[c] - c011[c]);
                    else if (!rb) v = c000[c] + fg * (c010[c] - c000[c]) + fb * (c011[c] - c010[c]) + fr * (c111[c] - c011[c]);
                    else v = c000[c] + fg * (c010[c] - c000[c]) + fr * (c110[c] - c010[c]) + fb * (c111[c] - c110[c]);
                    mapped[c] = v;
                }
            }
            float blended[3];
            for (int c = 0; c < 3; ++c) blended[c] = encoded[c] + (mapped[c] - encoded[c]) * amount;
            float linear[3];
            for (int c = 0; c < 3; ++c) linear[c] = decode1(blended[c], table.gamma);
            for (int r = 0; r < 3; ++r) {
                float v = back.m[r * 3] * linear[0] + back.m[r * 3 + 1] * linear[1] + back.m[r * 3 + 2] * linear[2];
                o[x][r] = std::min(1.f, std::max(0.f, v));
            }
        }
    }
    return out;
}

BakedLut bakeLut(const cv::Mat &mappedCube, int size) {
    // mappedCube is unused as a Mat of the cube; callers pass the (size,size,size,3) via a flat CV_32FC3
    // of size*size rows and size cols? See bake().
    (void)mappedCube;
    (void)size;
    return {};
}

BakedLut bake(const std::function<cv::Mat(const cv::Mat &)> &transform, int size) {
    const int n = size;
    cv::Mat grid(n * n * n, 1, CV_32FC3);
    int i = 0;
    for (int r = 0; r < n; ++r)
        for (int g = 0; g < n; ++g)
            for (int b = 0; b < n; ++b) {
                const float rf = r / static_cast<float>(n - 1);
                const float gf = g / static_cast<float>(n - 1);
                const float bf = b / static_cast<float>(n - 1);
                grid.at<cv::Vec3f>(i++) = cv::Vec3f(rf, gf, bf);
            }
    const cv::Mat linear = srgbDecode(grid);
    const cv::Mat mapped = srgbEncode(transform(linear));
    // tiles[g, b * size + r] = lut[r, g, b]
    cv::Mat tiles(n, n * n, CV_32FC3);
    const cv::Vec3f *src = mapped.ptr<cv::Vec3f>();
    for (int r = 0; r < n; ++r)
        for (int g = 0; g < n; ++g)
            for (int b = 0; b < n; ++b) {
                const int index = (r * n + g) * n + b;
                tiles.at<cv::Vec3f>(g, b * n + r) = src[index];
            }
    BakedLut lut;
    lut.size = n;
    lut.tiles = tiles;
    return lut;
}

cv::Mat applyBaked(const cv::Mat &encoded, const BakedLut &lut) {
    const int size = lut.size;
    const int h = encoded.rows, w = encoded.cols;
    cv::Mat mapLowX(h, w, CV_32F), mapHighX(h, w, CV_32F), mapY(h, w, CV_32F), weight(h, w, CV_32F);
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = encoded.ptr<cv::Vec3f>(y);
        float *lx = mapLowX.ptr<float>(y);
        float *hx = mapHighX.ptr<float>(y);
        float *yy = mapY.ptr<float>(y);
        float *wt = weight.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            const float red = std::min(1.f, std::max(0.f, in[x][0])) * (size - 1);
            const float green = std::min(1.f, std::max(0.f, in[x][1])) * (size - 1);
            const float blue = std::min(1.f, std::max(0.f, in[x][2])) * (size - 1);
            const float blue0 = std::min(std::floor(blue), static_cast<float>(size - 2));
            lx[x] = red + blue0 * size;
            hx[x] = red + (blue0 + 1.f) * size;
            yy[x] = green;
            wt[x] = blue - blue0;
        }
    }
    cv::Mat low, high;
    cv::remap(lut.tiles, low, mapLowX, mapY, cv::INTER_LINEAR, cv::BORDER_REPLICATE);
    cv::remap(lut.tiles, high, mapHighX, mapY, cv::INTER_LINEAR, cv::BORDER_REPLICATE);
    cv::Mat out(h, w, CV_32FC3);
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *a = low.ptr<cv::Vec3f>(y);
        const cv::Vec3f *b = high.ptr<cv::Vec3f>(y);
        const float *wt = weight.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, a[x][c] + (b[x][c] - a[x][c]) * wt[x]));
    }
    return out;
}

}  // namespace fpk::edit
