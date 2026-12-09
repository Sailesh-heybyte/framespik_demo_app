#include "adobe_tables.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include <opencv2/imgproc.hpp>
#include <zlib.h>

#include "adobe_matrices.inc"

namespace fpk::edit {

namespace {

constexpr char kAlphabet[] =
    "0123456789"
    "abcdefghijklmnopqrstuvwxyz"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    ".-:+=^!/*?`'|()[]{}@%$#";
static_assert(sizeof(kAlphabet) - 1 == 85, "base85 alphabet");

const char *kPrimaries[] = {"srgb", "adobe", "prophoto", "p3", "rec2020"};
const char *kGammas[] = {"linear", "srgb", "1.8", "2.2", "rec2020"};

struct Digits {
    int value[256];
    Digits() {
        for (int i = 0; i < 256; ++i) value[i] = -1;
        for (int i = 0; kAlphabet[i] != '\0'; ++i) value[static_cast<unsigned char>(kAlphabet[i])] = i;
    }
};

const Digits &digits() {
    static const Digits table;
    return table;
}

float f32(double value) { return static_cast<float>(value); }

// Python floats used as numpy scalars against float32 arrays. One cast from the float64 literal.
const float kSrgbEncodeCut = f32(0.0031308);
const float kSrgbDecodeCut = f32(0.04045);
const float kSrgbA = f32(12.92);
const float kSrgbB = f32(1.055);
const float kSrgbC = f32(0.055);
const float kSrgbEncodeExp = f32(1.0 / 2.4);
const float kSrgbDecodeExp = f32(2.4);
const float kGamma18 = f32(1.8);
const float kGamma18Inv = f32(1.0 / 1.8);
const float kGamma22 = f32(2.2);
const float kGamma22Inv = f32(1.0 / 2.2);
const float kRecCut = f32(0.018053968510807);
const float kRecDecodeCut = f32(0.081242858298635);
const float kRecA = f32(1.09929682680944);
const float kRecB = f32(0.09929682680944);
const float kRecExp = f32(0.45);
const float kRecInv = f32(1.0 / 0.45);
const float kRecSlope = f32(4.5);
const float kHueToTurns = f32(6.0 / 360.0);

float clip01(float x) {
    if (x < 0.f) return 0.f;
    if (x > 1.f) return 1.f;
    return x;
}

float clipMin0(float x) {
    if (x < 0.f) return 0.f;
    return x;
}

double clipDouble(double x, double lo, double hi) {
    if (std::isnan(x)) return x;
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

float maximum(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
    return a > b ? a : b;
}

float minimum(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
    return a < b ? a : b;
}

std::uint32_t readU32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

double readF64(const std::uint8_t *p) {
    double value = 0;
    std::memcpy(&value, p, sizeof value);
    return value;
}

void writeU32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffu));
}

std::string upperAscii(std::string text) {
    for (char &c : text) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'a' && u <= 'z') c = static_cast<char>(u - 'a' + 'A');
    }
    return text;
}

std::string md5Hex(const std::uint8_t *data, std::size_t n) {
    std::uint32_t s0 = 0x67452301u, s1 = 0xefcdab89u, s2 = 0x98badcfeu, s3 = 0x10325476u;
    static const std::uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int sh[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                               14, 20, 5,  9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                               4,  11, 16, 23, 6,  10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6,  10, 15, 21};
    std::vector<std::uint8_t> msg(data, data + n);
    const std::uint64_t bits = static_cast<std::uint64_t>(n) * 8u;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 0; i < 8; ++i) msg.push_back(static_cast<std::uint8_t>((bits >> (8 * i)) & 0xffu));
    auto rotl = [](std::uint32_t x, int c) { return (x << c) | (x >> (32 - c)); };
    for (std::size_t off = 0; off < msg.size(); off += 64) {
        std::uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            const std::uint8_t *p = msg.data() + off + static_cast<std::size_t>(i) * 4u;
            m[i] = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                   (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
        }
        std::uint32_t a = s0, b = s1, c = s2, d = s3;
        for (int i = 0; i < 64; ++i) {
            std::uint32_t f, g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = static_cast<std::uint32_t>(i);
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = static_cast<std::uint32_t>((5 * i + 1) % 16);
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = static_cast<std::uint32_t>((3 * i + 5) % 16);
            } else {
                f = c ^ (b | ~d);
                g = static_cast<std::uint32_t>((7 * i) % 16);
            }
            const std::uint32_t t = d;
            d = c;
            c = b;
            b = b + rotl(a + f + k[i] + m[g], sh[i]);
            a = t;
        }
        s0 += a;
        s1 += b;
        s2 += c;
        s3 += d;
    }
    std::uint8_t raw[16];
    const std::uint32_t state[4] = {s0, s1, s2, s3};
    for (int i = 0; i < 4; ++i) {
        raw[i * 4] = static_cast<std::uint8_t>(state[i] & 0xffu);
        raw[i * 4 + 1] = static_cast<std::uint8_t>((state[i] >> 8) & 0xffu);
        raw[i * 4 + 2] = static_cast<std::uint8_t>((state[i] >> 16) & 0xffu);
        raw[i * 4 + 3] = static_cast<std::uint8_t>((state[i] >> 24) & 0xffu);
    }
    static const char *hexd = "0123456789ABCDEF";
    std::string hex(32, '0');
    for (int i = 0; i < 16; ++i) {
        hex[static_cast<std::size_t>(i) * 2] = hexd[raw[i] >> 4];
        hex[static_cast<std::size_t>(i) * 2 + 1] = hexd[raw[i] & 0xf];
    }
    return hex;
}

std::vector<std::uint8_t> zlibDecompress(const std::uint8_t *src, std::size_t n, std::uint32_t declared) {
    z_stream strm;
    std::memset(&strm, 0, sizeof strm);
    if (inflateInit(&strm) != Z_OK) throw TableError("table does not decompress");
    strm.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(src));
    strm.avail_in = static_cast<uInt>(n);
    // One spare byte when declared is 0, so a non-empty inflate is visible as a size mismatch.
    std::vector<std::uint8_t> out(declared == 0 ? 1u : static_cast<std::size_t>(declared));
    strm.next_out = out.data();
    strm.avail_out = static_cast<uInt>(out.size());
    const int ret = inflate(&strm, Z_FINISH);
    const std::uint64_t produced = strm.total_out;
    const uInt leftover = strm.avail_out;
    inflateEnd(&strm);
    if (ret == Z_STREAM_END) {
        if (produced != declared) throw TableError("table size does not match");
        out.resize(declared);
        return out;
    }
    if (ret == Z_BUF_ERROR && leftover == 0) throw TableError("table size does not match");
    throw TableError("table does not decompress");
}

Mat3 loadMatrix(const std::uint32_t *bits) {
    Mat3 out;
    for (int i = 0; i < 9; ++i) std::memcpy(&out.m[i], bits + i, sizeof(float));
    return out;
}

struct MatrixBook {
    Mat3 from[5];
    Mat3 to[5];
    MatrixBook() {
        for (int s = 0; s < 5; ++s) {
            from[s] = loadMatrix(FPK_FROM_SRGB[s]);
            to[s] = loadMatrix(FPK_TO_SRGB[s]);
        }
    }
};

const MatrixBook &matrices() {
    static const MatrixBook book;
    return book;
}

int spaceIndex(const std::string &space) {
    for (int i = 0; i < FPK_COLOR_SPACE_COUNT; ++i)
        if (space == FPK_COLOR_SPACES[i]) return i;
    return -1;
}

float encode1(float linear, const std::string &gamma) {
    const float x = clip01(linear);
    if (gamma == "srgb") {
        if (x <= kSrgbEncodeCut) return x * kSrgbA;
        const float powered = std::pow(x, kSrgbEncodeExp);
        const float scaled = kSrgbB * powered;
        return scaled - kSrgbC;
    }
    if (gamma == "1.8") return std::pow(x, kGamma18);
    if (gamma == "2.2") return std::pow(x, kGamma22);
    if (gamma == "rec2020") {
        if (x < kRecCut) return x * kRecSlope;
        const float powered = std::pow(x, kRecExp);
        const float scaled = kRecA * powered;
        return scaled - kRecB;
    }
    return x;
}

float decode1(float encoded, const std::string &gamma) {
    const float x = clip01(encoded);
    if (gamma == "srgb") {
        if (x <= kSrgbDecodeCut) return x / kSrgbA;
        const float shifted = x + kSrgbC;
        const float ratio = shifted / kSrgbB;
        return std::pow(ratio, kSrgbDecodeExp);
    }
    if (gamma == "1.8") return std::pow(x, kGamma18Inv);
    if (gamma == "2.2") return std::pow(x, kGamma22Inv);
    if (gamma == "rec2020") {
        if (x < kRecDecodeCut) return x / kRecSlope;
        const float shifted = x + kRecB;
        const float ratio = shifted / kRecA;
        return std::pow(ratio, kRecInv);
    }
    return x;
}

void mapFloats(const cv::Mat &in, cv::Mat &out, float (*fn)(float, const std::string &), const std::string &gamma) {
    if (in.depth() != CV_32F) throw std::runtime_error("NOT-PORTED: adobe_tables expects float32");
    out.create(in.size(), in.type());
    const int channels = in.channels();
    const int rowFloats = in.cols * channels;
    for (int y = 0; y < in.rows; ++y) {
        const float *src = in.ptr<float>(y);
        float *dst = out.ptr<float>(y);
        for (int x = 0; x < rowFloats; ++x) dst[x] = fn(src[x], gamma);
    }
}

int floorIndex(float x) {
    if (!std::isfinite(x)) return 0;
    const double floored = std::floor(static_cast<double>(x));
    if (floored >= static_cast<double>(std::numeric_limits<int>::max())) return std::numeric_limits<int>::max();
    if (floored <= static_cast<double>(std::numeric_limits<int>::min())) return std::numeric_limits<int>::min();
    return static_cast<int>(floored);
}

int wrapIndex(int index, int length) {
    if (length <= 0) return 0;
    int m = index % length;
    if (m < 0) m += length;
    return m;
}

void hsvOne(float red, float green, float blue, float &hue, float &sat, float &value) {
    value = maximum(maximum(red, green), blue);
    const float lowest = minimum(minimum(red, green), blue);
    const float gap = value - lowest;
    const float safe = gap > 0.f ? gap : 1.f;
    float h;
    if (value == red) {
        const float diff = green - blue;
        h = diff / safe;
    } else if (value == green) {
        const float diff = blue - red;
        h = 2.f + diff / safe;
    } else {
        const float diff = red - green;
        h = 4.f + diff / safe;
    }
    if (h < 0.f) h = h + 6.f;
    if (!(gap > 0.f)) h = 0.f;
    hue = h;
    if (gap > 0.f) {
        const float denom = value > 0.f ? value : 1.f;
        sat = gap / denom;
    } else {
        sat = 0.f;
    }
}

float npMod6(float hue) {
    const float q = std::floor(hue / 6.f);
    const float span = 6.f * q;
    return hue - span;
}

void hsvToRgbOne(float hue, float sat, float value, float &red, float &green, float &blue) {
    hue = npMod6(hue);
    const float floored = std::floor(hue);
    int sector = static_cast<int>(floored) % 6;
    if (sector < 0) sector += 6;
    const float fraction = hue - floored;
    const float oneMinusSat = 1.f - sat;
    const float p = value * oneMinusSat;
    const float satFrac = sat * fraction;
    const float q = value * (1.f - satFrac);
    const float oneMinusFrac = 1.f - fraction;
    const float satRest = sat * oneMinusFrac;
    const float t = value * (1.f - satRest);
    const float reds[6] = {value, q, p, p, t, value};
    const float greens[6] = {t, value, value, q, p, p};
    const float blues[6] = {p, p, t, value, value, q};
    red = reds[sector];
    green = greens[sector];
    blue = blues[sector];
}

struct RgbImage {
    cv::Mat out;
    std::vector<float> pix;
    int pixels = 0;
};

RgbImage takeRgb(const cv::Mat &in) {
    if (in.depth() != CV_32F) throw std::runtime_error("NOT-PORTED: adobe_tables expects float32");
    RgbImage image;
    if (in.type() == CV_32FC3) {
        image.pixels = in.rows * in.cols;
        image.pix.resize(static_cast<std::size_t>(image.pixels) * 3u);
        std::size_t k = 0;
        for (int y = 0; y < in.rows; ++y) {
            const cv::Vec3f *row = in.ptr<cv::Vec3f>(y);
            for (int x = 0; x < in.cols; ++x) {
                image.pix[k++] = row[x][0];
                image.pix[k++] = row[x][1];
                image.pix[k++] = row[x][2];
            }
        }
        image.out.create(in.rows, in.cols, CV_32FC3);
        return image;
    }
    if (in.type() == CV_32FC1 && in.cols == 3) {
        image.pixels = in.rows;
        image.pix.resize(static_cast<std::size_t>(image.pixels) * 3u);
        for (int y = 0; y < in.rows; ++y) {
            const float *row = in.ptr<float>(y);
            image.pix[static_cast<std::size_t>(y) * 3u] = row[0];
            image.pix[static_cast<std::size_t>(y) * 3u + 1u] = row[1];
            image.pix[static_cast<std::size_t>(y) * 3u + 2u] = row[2];
        }
        image.out.create(in.rows, 3, CV_32FC1);
        return image;
    }
    throw std::runtime_error("NOT-PORTED: adobe_tables image layout is not CV_32FC3 or (N, 3) CV_32FC1");
}

void storeRgb(RgbImage &image) {
    if (image.out.type() == CV_32FC3) {
        std::size_t k = 0;
        for (int y = 0; y < image.out.rows; ++y) {
            cv::Vec3f *row = image.out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < image.out.cols; ++x) {
                row[x][0] = image.pix[k++];
                row[x][1] = image.pix[k++];
                row[x][2] = image.pix[k++];
            }
        }
        return;
    }
    for (int y = 0; y < image.out.rows; ++y) {
        float *row = image.out.ptr<float>(y);
        row[0] = image.pix[static_cast<std::size_t>(y) * 3u];
        row[1] = image.pix[static_cast<std::size_t>(y) * 3u + 1u];
        row[2] = image.pix[static_cast<std::size_t>(y) * 3u + 2u];
    }
}

void convertInto(const float *rgb, float *out, int count, const Mat3 &matrix) {
    for (int i = 0; i < count; ++i) {
        const float r = rgb[i * 3];
        const float g = rgb[i * 3 + 1];
        const float b = rgb[i * 3 + 2];
        for (int channel = 0; channel < 3; ++channel) {
            const float m0 = matrix.m[channel * 3];
            const float m1 = matrix.m[channel * 3 + 1];
            const float m2 = matrix.m[channel * 3 + 2];
            float s = r * m0;
            s = s + g * m1;
            s = s + b * m2;
            out[i * 3 + channel] = s;
        }
    }
}

std::vector<float> scaledLook(const LookTable &table, double amount) {
    const double clipped = clipDouble(amount, table.minAmount, table.maxAmount);
    const float a = static_cast<float>(clipped);
    std::vector<float> deltas = table.deltas;
    for (std::size_t i = 0; i + 2 < deltas.size(); i += 3) {
        deltas[i] = deltas[i] * a;
        float sat = deltas[i + 1] - 1.f;
        sat = sat * a;
        deltas[i + 1] = 1.f + sat;
        float val = deltas[i + 2] - 1.f;
        val = val * a;
        deltas[i + 2] = 1.f + val;
    }
    return deltas;
}

const float *deltaAt(const std::vector<float> &deltas, int hueCount, int satCount, int val, int hue, int sat) {
    const std::size_t index =
        ((static_cast<std::size_t>(val) * static_cast<std::size_t>(hueCount) + static_cast<std::size_t>(hue)) *
             static_cast<std::size_t>(satCount) +
         static_cast<std::size_t>(sat)) *
        3u;
    return deltas.data() + index;
}

// Corner weights are float64: float32 minus an int32 index promotes in NumPy 2.
// Each layer is added back into the float32 accumulator as float32(float64(mod) + prod).
void lookProphoto(const float *pro, float *out, int count, const LookTable &table, const std::vector<float> &deltas) {
    const int hueCount = table.hueDivisions;
    const int satCount = table.satDivisions;
    const int valCount = table.valDivisions;
    if (hueCount < 1 || satCount < 2 || valCount < 1) throw TableError("look table divisions out of range");
    const std::uint64_t need = static_cast<std::uint64_t>(hueCount) * static_cast<std::uint64_t>(satCount) *
                               static_cast<std::uint64_t>(valCount) * 3u;
    if (need != deltas.size()) throw TableError("look table truncated");
    const float hueScale = hueCount > 1 ? f32(static_cast<double>(hueCount) / 6.0) : 0.f;
    const float satScale = static_cast<float>(satCount - 1);
    const float valScale = static_cast<float>(valCount - 1);
    for (int i = 0; i < count; ++i) {
        float hue, sat, value;
        hsvOne(pro[i * 3], pro[i * 3 + 1], pro[i * 3 + 2], hue, sat, value);
        const float hueScaled = hueCount > 1 ? hue * hueScale : 0.f;
        const float satScaled = sat * satScale;
        int hue0 = floorIndex(hueScaled);
        if (hue0 > hueCount - 1) hue0 = hueCount - 1;
        const int hue1 = hue0 >= hueCount - 1 ? 0 : hue0 + 1;
        const int hue0i = hue0 < 0 ? wrapIndex(hue0, hueCount) : hue0;
        const int hue1i = hue1 < 0 ? wrapIndex(hue1, hueCount) : hue1;
        const double hueF = static_cast<double>(hueScaled) - static_cast<double>(hue0);
        int sat0 = floorIndex(satScaled);
        if (sat0 > satCount - 2) sat0 = satCount - 2;
        const double satF = static_cast<double>(satScaled) - static_cast<double>(sat0);
        const int sat0i = sat0 < 0 ? wrapIndex(sat0, satCount) : sat0;
        const int sat1i = wrapIndex(sat0 + 1, satCount);
        float encoded = table.srgbEncoded ? encode1(value, "srgb") : clip01(value);
        float mod[3] = {0.f, 0.f, 0.f};
        const int layers = valCount > 1 ? 2 : 1;
        for (int layer = 0; layer < layers; ++layer) {
            int valIndex = 0;
            double weight = 1.0;
            if (valCount > 1) {
                const float valScaled = encoded * valScale;
                int val0 = floorIndex(valScaled);
                if (val0 < 0) val0 = 0;
                if (val0 > valCount - 2) val0 = valCount - 2;
                const double valF = static_cast<double>(valScaled) - static_cast<double>(val0);
                if (layer == 0) {
                    valIndex = val0;
                    weight = 1.0 - valF;
                } else {
                    valIndex = val0 + 1;
                    weight = valF;
                }
            }
            const float *d00 = deltaAt(deltas, hueCount, satCount, valIndex, hue0i, sat0i);
            const float *d10 = deltaAt(deltas, hueCount, satCount, valIndex, hue1i, sat0i);
            const float *d01 = deltaAt(deltas, hueCount, satCount, valIndex, hue0i, sat1i);
            const float *d11 = deltaAt(deltas, hueCount, satCount, valIndex, hue1i, sat1i);
            const double wh = 1.0 - hueF;
            const double ws = 1.0 - satF;
            for (int c = 0; c < 3; ++c) {
                double t0 = static_cast<double>(d00[c]) * wh;
                t0 = t0 * ws;
                double t1 = static_cast<double>(d10[c]) * hueF;
                t1 = t1 * ws;
                double t2 = static_cast<double>(d01[c]) * wh;
                t2 = t2 * satF;
                double t3 = static_cast<double>(d11[c]) * hueF;
                t3 = t3 * satF;
                double plane = t0 + t1;
                plane = plane + t2;
                plane = plane + t3;
                const double prod = plane * weight;
                mod[c] = static_cast<float>(static_cast<double>(mod[c]) + prod);
            }
        }
        const float shift = mod[0] * kHueToTurns;
        hue = hue + shift;
        float satScaledOut = sat * mod[1];
        if (satScaledOut > 1.f) satScaledOut = 1.f;
        float encodedOut = encoded * mod[2];
        encodedOut = clip01(encodedOut);
        value = table.srgbEncoded ? decode1(encodedOut, "srgb") : encodedOut;
        satScaledOut = clip01(satScaledOut);
        hsvToRgbOne(hue, satScaledOut, value, out[i * 3], out[i * 3 + 1], out[i * 3 + 2]);
    }
}

float interp1(double x, const double *xp, const double *fp, int n) {
    if (x <= xp[0]) return static_cast<float>(fp[0]);
    if (x >= xp[n - 1]) return static_cast<float>(fp[n - 1]);
    int j = 0;
    int hi = n - 1;
    while (j + 1 < hi) {
        const int mid = j + (hi - j) / 2;
        if (xp[mid] <= x) j = mid;
        else hi = mid;
    }
    const double span = xp[j + 1] - xp[j];
    const double slope = (fp[j + 1] - fp[j]) / span;
    const double diff = x - xp[j];
    const double scaled = slope * diff;
    const double y = scaled + fp[j];
    return static_cast<float>(y);
}

void linspace01(std::vector<float> &ramp, int n) {
    ramp.resize(static_cast<std::size_t>(n));
    if (n <= 0) return;
    if (n == 1) {
        ramp[0] = 0.f;
        return;
    }
    const double step = 1.0 / static_cast<double>(n - 1);
    for (int i = 0; i < n - 1; ++i) ramp[static_cast<std::size_t>(i)] = static_cast<float>(static_cast<double>(i) * step);
    ramp[static_cast<std::size_t>(n - 1)] = 1.f;
}

void oneDimensional(const std::vector<float> &samples, const float *encoded, float *mapped, int count) {
    const int n = static_cast<int>(samples.size() / 3u);
    if (n < 2) throw TableError("rgb table divisions out of range");
    std::vector<float> ramp;
    linspace01(ramp, n);
    std::vector<double> xp(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) xp[static_cast<std::size_t>(i)] = static_cast<double>(ramp[static_cast<std::size_t>(i)]);
    for (int channel = 0; channel < 3; ++channel) {
        std::vector<double> fp(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) fp[static_cast<std::size_t>(i)] = static_cast<double>(samples[static_cast<std::size_t>(i) * 3u + channel]);
        for (int i = 0; i < count; ++i)
            mapped[i * 3 + channel] = interp1(static_cast<double>(encoded[i * 3 + channel]), xp.data(), fp.data(), n);
    }
}

float sampleAt(const std::vector<float> &lut, int n, int r, int g, int b, int channel) {
    const std::size_t index =
        ((static_cast<std::size_t>(r) * static_cast<std::size_t>(n) + static_cast<std::size_t>(g)) * static_cast<std::size_t>(n) +
         static_cast<std::size_t>(b)) *
            3u +
        static_cast<std::size_t>(channel);
    return lut[index];
}

void tetrahedral(const std::vector<float> &lut, int n, const float *encoded, float *mapped, int count) {
    if (n < 2) throw TableError("rgb table divisions out of range");
    const float scale = static_cast<float>(n - 1);
    for (int i = 0; i < count; ++i) {
        float frac[3];
        int base[3];
        for (int c = 0; c < 3; ++c) {
            const float clipped = clip01(encoded[i * 3 + c]);
            const float scaled = clipped * scale;
            int b = floorIndex(scaled);
            if (b > n - 2) b = n - 2;
            if (b < 0) b = 0;
            base[c] = b;
            frac[c] = static_cast<float>(static_cast<double>(scaled) - static_cast<double>(b));
        }
        const int r0 = base[0], g0 = base[1], b0 = base[2];
        const float fr = frac[0], fg = frac[1], fb = frac[2];
        const bool rg = fr >= fg;
        const bool gb = fg >= fb;
        const bool rb = fr >= fb;
        for (int c = 0; c < 3; ++c) {
            const float c000 = sampleAt(lut, n, r0, g0, b0, c);
            float v;
            if (rg && gb) {
                const float c100 = sampleAt(lut, n, r0 + 1, g0, b0, c);
                const float c110 = sampleAt(lut, n, r0 + 1, g0 + 1, b0, c);
                const float c111 = sampleAt(lut, n, r0 + 1, g0 + 1, b0 + 1, c);
                float t = c100 - c000;
                t = fr * t;
                v = c000 + t;
                t = c110 - c100;
                t = fg * t;
                v = v + t;
                t = c111 - c110;
                t = fb * t;
                v = v + t;
            } else if (rg && rb) {
                const float c100 = sampleAt(lut, n, r0 + 1, g0, b0, c);
                const float c101 = sampleAt(lut, n, r0 + 1, g0, b0 + 1, c);
                const float c111 = sampleAt(lut, n, r0 + 1, g0 + 1, b0 + 1, c);
                float t = c100 - c000;
                t = fr * t;
                v = c000 + t;
                t = c101 - c100;
                t = fb * t;
                v = v + t;
                t = c111 - c101;
                t = fg * t;
                v = v + t;
            } else if (rg) {
                const float c001 = sampleAt(lut, n, r0, g0, b0 + 1, c);
                const float c101 = sampleAt(lut, n, r0 + 1, g0, b0 + 1, c);
                const float c111 = sampleAt(lut, n, r0 + 1, g0 + 1, b0 + 1, c);
                float t = c001 - c000;
                t = fb * t;
                v = c000 + t;
                t = c101 - c001;
                t = fr * t;
                v = v + t;
                t = c111 - c101;
                t = fg * t;
                v = v + t;
            } else if (!gb && !rb) {
                const float c001 = sampleAt(lut, n, r0, g0, b0 + 1, c);
                const float c011 = sampleAt(lut, n, r0, g0 + 1, b0 + 1, c);
                const float c111 = sampleAt(lut, n, r0 + 1, g0 + 1, b0 + 1, c);
                float t = c001 - c000;
                t = fb * t;
                v = c000 + t;
                t = c011 - c001;
                t = fg * t;
                v = v + t;
                t = c111 - c011;
                t = fr * t;
                v = v + t;
            } else if (!rb) {
                const float c010 = sampleAt(lut, n, r0, g0 + 1, b0, c);
                const float c011 = sampleAt(lut, n, r0, g0 + 1, b0 + 1, c);
                const float c111 = sampleAt(lut, n, r0 + 1, g0 + 1, b0 + 1, c);
                float t = c010 - c000;
                t = fg * t;
                v = c000 + t;
                t = c011 - c010;
                t = fb * t;
                v = v + t;
                t = c111 - c011;
                t = fr * t;
                v = v + t;
            } else {
                const float c010 = sampleAt(lut, n, r0, g0 + 1, b0, c);
                const float c110 = sampleAt(lut, n, r0 + 1, g0 + 1, b0, c);
                const float c111 = sampleAt(lut, n, r0 + 1, g0 + 1, b0 + 1, c);
                float t = c010 - c000;
                t = fg * t;
                v = c000 + t;
                t = c110 - c010;
                t = fr * t;
                v = v + t;
                t = c111 - c110;
                t = fb * t;
                v = v + t;
            }
            mapped[i * 3 + c] = v;
        }
    }
}

void rgbChunk(const float *rgb, float *out, int count, const RgbTable &table, float amount) {
    if (table.divisions < 2) throw TableError("rgb table divisions out of range");
    const std::uint64_t voxels = table.dimensions == 3
                                     ? static_cast<std::uint64_t>(table.divisions) * table.divisions * table.divisions
                                     : static_cast<std::uint64_t>(table.divisions);
    if (table.dimensions != 1 && table.dimensions != 3) throw TableError("rgb table must be 1D or 3D");
    if (voxels * 3u != table.samples.size()) throw TableError("rgb table truncated");
    const Mat3 &toNative = fromSrgbMatrix(table.primaries);
    const Mat3 &back = toSrgbMatrix(table.primaries);
    std::vector<float> native(static_cast<std::size_t>(count) * 3u), encoded(native.size()), mapped(native.size()),
        blended(native.size()), linear(native.size());
    convertInto(rgb, native.data(), count, toNative);
    for (std::size_t i = 0; i < encoded.size(); ++i) encoded[i] = encode1(native[i], table.gamma);
    if (table.dimensions == 3) tetrahedral(table.samples, table.divisions, encoded.data(), mapped.data(), count);
    else if (table.dimensions == 1) oneDimensional(table.samples, encoded.data(), mapped.data(), count);
    else throw TableError("rgb table must be 1D or 3D");
    for (int i = 0; i < count; ++i) {
        for (int c = 0; c < 3; ++c) {
            const float diff = mapped[i * 3 + c] - encoded[i * 3 + c];
            const float scaled = diff * amount;
            blended[i * 3 + c] = encoded[i * 3 + c] + scaled;
        }
    }
    for (std::size_t i = 0; i < linear.size(); ++i) linear[i] = decode1(blended[i], table.gamma);
    convertInto(linear.data(), out, count, back);
    for (int i = 0; i < count * 3; ++i) out[i] = clip01(out[i]);
}

void lookChunk(const float *rgb, float *out, int count, const LookTable &table, const std::vector<float> &deltas) {
    const Mat3 &toPro = fromSrgbMatrix("prophoto");
    const Mat3 &toS = toSrgbMatrix("prophoto");
    std::vector<float> pro(static_cast<std::size_t>(count) * 3u), looked(pro.size()), back(pro.size());
    convertInto(rgb, pro.data(), count, toPro);
    for (float &v : pro) v = clipMin0(v);
    lookProphoto(pro.data(), looked.data(), count, table, deltas);
    convertInto(looked.data(), back.data(), count, toS);
    for (int i = 0; i < count * 3; ++i) out[i] = clip01(back[static_cast<std::size_t>(i)]);
}

void runChunks(std::vector<float> &pix, int pixels, const std::function<void(const float *, float *, int)> &fn) {
    std::vector<float> out(pix.size());
    for (int start = 0; start < pixels; start += kChunk) {
        const int count = std::min(kChunk, pixels - start);
        fn(pix.data() + static_cast<std::size_t>(start) * 3u, out.data() + static_cast<std::size_t>(start) * 3u, count);
    }
    pix.swap(out);
}

std::vector<cv::Vec3f> pixelsOf(const cv::Mat &mapped) {
    RgbImage image = takeRgb(mapped);
    std::vector<cv::Vec3f> pixels(static_cast<std::size_t>(image.pixels));
    for (int i = 0; i < image.pixels; ++i)
        pixels[static_cast<std::size_t>(i)] =
            cv::Vec3f(image.pix[static_cast<std::size_t>(i) * 3u], image.pix[static_cast<std::size_t>(i) * 3u + 1u],
                      image.pix[static_cast<std::size_t>(i) * 3u + 2u]);
    return pixels;
}

BakedLut packTiles(const std::vector<cv::Vec3f> &pixels, int size) {
    if (static_cast<int>(pixels.size()) != size * size * size)
        throw std::runtime_error("NOT-PORTED: bake cube pixel count");
    cv::Mat tiles(size, size * size, CV_32FC3);
    for (int r = 0; r < size; ++r)
        for (int g = 0; g < size; ++g)
            for (int b = 0; b < size; ++b) {
                const int index = (r * size + g) * size + b;
                tiles.at<cv::Vec3f>(g, b * size + r) = pixels[static_cast<std::size_t>(index)];
            }
    BakedLut lut;
    lut.size = size;
    lut.tiles = tiles;
    return lut;
}

std::int64_t nopAt(int index, int divisions) {
    return (static_cast<std::int64_t>(index) * 0xFFFF + (divisions >> 1)) / (divisions - 1);
}

int u16le(const std::uint8_t *p) { return p[0] | (p[1] << 8); }

}  // namespace

const Mat3 &fromSrgbMatrix(const std::string &space) {
    const int index = spaceIndex(space);
    if (index < 0) throw TableError("unknown primaries");
    return matrices().from[index];
}

const Mat3 &toSrgbMatrix(const std::string &space) {
    const int index = spaceIndex(space);
    if (index < 0) throw TableError("unknown primaries");
    return matrices().to[index];
}

std::vector<std::uint8_t> decodeBlob(const std::string &text, const std::string &key) {
    if (text.size() > kMaxTableBytes * 2u) throw TableError("table too large");
    std::vector<int> codes;
    codes.reserve(text.size());
    const Digits &table = digits();
    for (unsigned char c : text) {
        const int digit = table.value[c];
        if (digit >= 0) codes.push_back(digit);
    }
    const std::size_t whole = codes.size() / 5u * 5u;
    std::vector<std::uint8_t> packed;
    packed.reserve(whole / 5u * 4u + 4u);
    for (std::size_t i = 0; i < whole; i += 5) {
        std::int64_t value = 0;
        std::int64_t place = 1;
        for (int k = 0; k < 5; ++k) {
            value += static_cast<std::int64_t>(codes[i + static_cast<std::size_t>(k)]) * place;
            place *= 85;
        }
        writeU32(packed, static_cast<std::uint32_t>(value & 0xffffffffLL));
    }
    if (codes.size() > whole) {
        std::int64_t value = 0;
        std::int64_t place = 1;
        const std::size_t rest = codes.size() - whole;
        for (std::size_t k = 0; k < rest; ++k) {
            value += static_cast<std::int64_t>(codes[whole + k]) * place;
            place *= 85;
        }
        const std::uint32_t word = static_cast<std::uint32_t>(value & 0xffffffffLL);
        const std::size_t keep = rest - 1u;
        for (std::size_t k = 0; k < keep; ++k)
            packed.push_back(static_cast<std::uint8_t>((word >> (8u * k)) & 0xffu));
    }
    if (packed.size() < 5) throw TableError("table too short");
    const std::uint32_t declared = readU32(packed.data());
    if (declared > kMaxTableBytes) throw TableError("table too large");
    std::vector<std::uint8_t> data = zlibDecompress(packed.data() + 4, packed.size() - 4, declared);
    if (!key.empty() && md5Hex(data.data(), data.size()) != upperAscii(key)) throw TableError("table does not match its key");
    return data;
}

std::string encodeBlob(const std::vector<std::uint8_t> &data) {
    if (data.size() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()))
        throw TableError("table too large");
    uLongf bound = compressBound(static_cast<uLong>(data.size()));
    std::vector<std::uint8_t> compressed(bound);
    const std::uint8_t emptyByte = 0;
    const Bytef *source = data.empty() ? reinterpret_cast<const Bytef *>(&emptyByte)
                                       : reinterpret_cast<const Bytef *>(data.data());
    const int z = compress2(compressed.data(), &bound, source, static_cast<uLong>(data.size()), Z_BEST_COMPRESSION);
    if (z != Z_OK) throw std::runtime_error("NOT-PORTED: zlib compress failed");
    compressed.resize(bound);
    std::vector<std::uint8_t> packed;
    writeU32(packed, static_cast<std::uint32_t>(data.size()));
    packed.insert(packed.end(), compressed.begin(), compressed.end());
    const std::size_t pad = (4u - packed.size() % 4u) % 4u;
    packed.insert(packed.end(), pad, 0);
    std::string chars;
    chars.reserve(packed.size() / 4u * 5u);
    for (std::size_t offset = 0; offset < packed.size(); offset += 4) {
        std::uint32_t value = readU32(packed.data() + offset);
        for (int i = 0; i < 5; ++i) {
            chars.push_back(kAlphabet[value % 85u]);
            value /= 85u;
        }
    }
    if (pad) chars.resize(chars.size() - pad);
    return chars;
}

std::string tableKey(const std::vector<std::uint8_t> &data) { return md5Hex(data.data(), data.size()); }

ParsedTable parseTable(const std::vector<std::uint8_t> &data) {
    if (data.size() < 20) throw TableError("table too short");
    const std::uint32_t kind = readU32(data.data());
    const std::uint32_t version = readU32(data.data() + 4);
    ParsedTable parsed;
    if (kind == kLookTable) {
        if (version != 1 && version != 2) throw TableError("unknown look table version");
        const std::uint32_t hue = readU32(data.data() + 8);
        const std::uint32_t sat = readU32(data.data() + 12);
        const std::uint32_t val = readU32(data.data() + 16);
        if (!(hue >= 1 && hue <= 360 && sat >= 2 && sat <= 256 && val >= 1 && val <= 256))
            throw TableError("look table divisions out of range");
        const std::uint64_t count = static_cast<std::uint64_t>(hue) * sat * val;
        const std::uint64_t end = 20u + count * 12u;
        if (end + 4u > data.size()) throw TableError("look table truncated");
        LookTable table;
        table.hueDivisions = static_cast<int>(hue);
        table.satDivisions = static_cast<int>(sat);
        table.valDivisions = static_cast<int>(val);
        table.deltas.resize(static_cast<std::size_t>(count) * 3u);
        std::memcpy(table.deltas.data(), data.data() + 20, static_cast<std::size_t>(count) * 12u);
        for (float v : table.deltas)
            if (!std::isfinite(v)) throw TableError("look table has bad numbers");
        const std::uint32_t encoding = readU32(data.data() + end);
        table.srgbEncoded = encoding == 1u;
        double low = 0, high = 2;
        if (version >= 2 && data.size() >= end + 20u) {
            low = readF64(data.data() + end + 4u);
            high = readF64(data.data() + end + 12u);
            if (!std::isfinite(low) || !std::isfinite(high) || !(high > low)) {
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
    if (kind != kRgbTable) throw TableError("unknown table kind");
    if (version != 1) throw TableError("unknown rgb table version");
    const std::uint32_t dimensions = readU32(data.data() + 8);
    const std::uint32_t divisions = readU32(data.data() + 12);
    std::uint64_t count = 0;
    if (dimensions == 3) {
        if (divisions < 2 || divisions > 128) throw TableError("rgb table divisions out of range");
        count = static_cast<std::uint64_t>(divisions) * divisions * divisions;
    } else if (dimensions == 1) {
        if (divisions < 2 || divisions > 4096) throw TableError("rgb table divisions out of range");
        count = divisions;
    } else {
        throw TableError("rgb table must be 1D or 3D");
    }
    const std::uint64_t end = 16u + count * 6u;
    if (end + 12u > data.size()) throw TableError("rgb table truncated");
    std::vector<float> samples(static_cast<std::size_t>(count) * 3u);
    const std::uint8_t *raw = data.data() + 16;
    if (dimensions == 3) {
        const int n = static_cast<int>(divisions);
        for (int r = 0; r < n; ++r) {
            const std::int64_t nopR = nopAt(r, n);
            for (int g = 0; g < n; ++g) {
                const std::int64_t nopG = nopAt(g, n);
                for (int b = 0; b < n; ++b) {
                    const std::int64_t nopB = nopAt(b, n);
                    const std::size_t i = (static_cast<std::size_t>(r) * n + g) * n + b;
                    const int ch0 = u16le(raw + i * 6u);
                    const int ch1 = u16le(raw + i * 6u + 2u);
                    const int ch2 = u16le(raw + i * 6u + 4u);
                    const int v0 = static_cast<int>((static_cast<std::int64_t>(ch0) + nopR) & 0xFFFF);
                    const int v1 = static_cast<int>((static_cast<std::int64_t>(ch1) + nopG) & 0xFFFF);
                    const int v2 = static_cast<int>((static_cast<std::int64_t>(ch2) + nopB) & 0xFFFF);
                    samples[i * 3u] = static_cast<float>(static_cast<double>(v0) / 65535.0);
                    samples[i * 3u + 1u] = static_cast<float>(static_cast<double>(v1) / 65535.0);
                    samples[i * 3u + 2u] = static_cast<float>(static_cast<double>(v2) / 65535.0);
                }
            }
        }
    } else {
        const int n = static_cast<int>(divisions);
        for (int i = 0; i < n; ++i) {
            const std::int64_t nop = nopAt(i, n);
            for (int c = 0; c < 3; ++c) {
                const int raw16 = u16le(raw + (static_cast<std::size_t>(i) * 3u + c) * 2u);
                const int value = static_cast<int>((static_cast<std::int64_t>(raw16) + nop) & 0xFFFF);
                samples[static_cast<std::size_t>(i) * 3u + c] = static_cast<float>(static_cast<double>(value) / 65535.0);
            }
        }
    }
    const std::uint32_t primaries = readU32(data.data() + end);
    const std::uint32_t gamma = readU32(data.data() + end + 4u);
    const std::uint32_t gamut = readU32(data.data() + end + 8u);
    RgbTable table;
    table.dimensions = static_cast<int>(dimensions);
    table.divisions = static_cast<int>(divisions);
    table.samples = std::move(samples);
    table.primaries = primaries < 5 ? kPrimaries[primaries] : "prophoto";
    table.gamma = gamma < 5 ? kGammas[gamma] : "linear";
    table.gamutExtend = gamut == 1u;
    double low = 0, high = 1;
    if (data.size() >= end + 28u) {
        low = readF64(data.data() + end + 12u);
        high = readF64(data.data() + end + 20u);
        if (!std::isfinite(low) || !std::isfinite(high) || !(high > low) || high > 16.0) {
            low = 0;
            high = 1;
        }
    }
    table.minAmount = low;
    table.maxAmount = high;
    parsed.rgbTable = std::move(table);
    return parsed;
}

cv::Mat encode(const cv::Mat &linear, const std::string &gamma) {
    cv::Mat out;
    mapFloats(linear, out, encode1, gamma);
    return out;
}

cv::Mat decode(const cv::Mat &encoded, const std::string &gamma) {
    cv::Mat out;
    mapFloats(encoded, out, decode1, gamma);
    return out;
}

void srgbEncodeInto(const float *linear, float *encoded, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) encoded[i] = encode1(linear[i], "srgb");
}

void srgbDecodeInto(const float *encoded, float *linear, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) linear[i] = decode1(encoded[i], "srgb");
}

cv::Mat srgbEncode(const cv::Mat &linear) { return encode(linear, "srgb"); }

cv::Mat srgbDecode(const cv::Mat &encoded) { return decode(encoded, "srgb"); }

cv::Mat convertRgb(const cv::Mat &rgb, const Mat3 &matrix) {
    RgbImage image = takeRgb(rgb);
    std::vector<float> out(image.pix.size());
    convertInto(image.pix.data(), out.data(), image.pixels, matrix);
    image.pix.swap(out);
    storeRgb(image);
    return image.out;
}

void rgbToHsv6(const float *rgb, float *hue, float *sat, float *value, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) hsvOne(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2], hue[i], sat[i], value[i]);
}

void hsv6ToRgb(const float *hue, const float *sat, const float *value, float *rgb, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) hsvToRgbOne(hue[i], sat[i], value[i], rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
}

cv::Mat applyLookTable(const cv::Mat &linearSrgb, const LookTable &table, double amount) {
    if (amount <= 0.0) return linearSrgb;
    RgbImage image = takeRgb(linearSrgb);
    const std::vector<float> deltas = scaledLook(table, amount);
    runChunks(image.pix, image.pixels, [&](const float *in, float *out, int count) { lookChunk(in, out, count, table, deltas); });
    storeRgb(image);
    return image.out;
}

cv::Mat applyLookTableProphoto(const cv::Mat &prophoto, const LookTable &table, double amount) {
    if (amount <= 0.0) return prophoto;
    RgbImage image = takeRgb(prophoto);
    for (float &v : image.pix) v = clipMin0(v);
    const std::vector<float> deltas = scaledLook(table, amount);
    runChunks(image.pix, image.pixels,
              [&](const float *in, float *out, int count) { lookProphoto(in, out, count, table, deltas); });
    storeRgb(image);
    return image.out;
}

cv::Mat applyRgbTable(const cv::Mat &linearSrgb, const RgbTable &table, double amountIn) {
    const double amount = clipDouble(amountIn, table.minAmount, table.maxAmount);
    if (amount <= 0.0) return linearSrgb;
    const float amountF = static_cast<float>(amount);
    RgbImage image = takeRgb(linearSrgb);
    runChunks(image.pix, image.pixels,
              [&](const float *in, float *out, int count) { rgbChunk(in, out, count, table, amountF); });
    storeRgb(image);
    return image.out;
}

BakedLut bakeLut(const cv::Mat &mappedCube, int size) {
    if (size < 2) throw std::runtime_error("NOT-PORTED: bake size < 2");
    return packTiles(pixelsOf(mappedCube), size);
}

BakedLut bake(const std::function<cv::Mat(const cv::Mat &)> &transform, int size) {
    if (size < 2) throw std::runtime_error("NOT-PORTED: bake size < 2");
    std::vector<float> ramp;
    linspace01(ramp, size);
    const int count = size * size * size;
    cv::Mat grid(count, 1, CV_32FC3);
    int i = 0;
    for (int r = 0; r < size; ++r)
        for (int g = 0; g < size; ++g)
            for (int b = 0; b < size; ++b)
                grid.at<cv::Vec3f>(i++) = cv::Vec3f(ramp[static_cast<std::size_t>(r)], ramp[static_cast<std::size_t>(g)],
                                                    ramp[static_cast<std::size_t>(b)]);
    const cv::Mat linear = srgbDecode(grid);
    const cv::Mat mapped = srgbEncode(transform(linear));
    return bakeLut(mapped, size);
}

cv::Mat applyBaked(const cv::Mat &encoded, const BakedLut &lut) {
    if (encoded.empty()) return encoded.clone();
    if (encoded.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: apply_baked expects CV_32FC3");
    if (lut.size < 2 || lut.tiles.empty()) throw std::runtime_error("NOT-PORTED: baked lut is empty");
    const int size = lut.size;
    const int h = encoded.rows, w = encoded.cols;
    cv::Mat mapLowX(h, w, CV_32F), mapHighX(h, w, CV_32F), mapY(h, w, CV_32F), weight(h, w, CV_32F);
    const float scale = static_cast<float>(size - 1);
    const float blueCap = static_cast<float>(size - 2);
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = encoded.ptr<cv::Vec3f>(y);
        float *lx = mapLowX.ptr<float>(y);
        float *hx = mapHighX.ptr<float>(y);
        float *yy = mapY.ptr<float>(y);
        float *wt = weight.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            const float red = clip01(in[x][0]) * scale;
            const float green = clip01(in[x][1]) * scale;
            const float blue = clip01(in[x][2]) * scale;
            float blue0 = std::floor(blue);
            if (blue0 > blueCap) blue0 = blueCap;
            const float lowX = blue0 * static_cast<float>(size);
            lx[x] = red + lowX;
            const float highBlue = blue0 + 1.f;
            const float highX = highBlue * static_cast<float>(size);
            hx[x] = red + highX;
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
            for (int c = 0; c < 3; ++c) {
                const float diff = b[x][c] - a[x][c];
                const float scaled = diff * wt[x];
                o[x][c] = clip01(a[x][c] + scaled);
            }
    }
    return out;
}

}  // namespace fpk::edit
