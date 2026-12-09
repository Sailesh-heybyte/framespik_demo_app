#include "subject_matte.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <list>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

#include <opencv2/imgproc.hpp>

#include "portrait_faces.h"
#include "scene_map.h"

namespace fpk::edit {

namespace {

// subject_matte.py: CUT_EDGE 26, DETECT_EDGE 27, _CACHE 28.
constexpr int kCutEdge = 480;
constexpr int kDetectEdge = 960;
constexpr int kCache = 16;

std::string gPeoplePath;

// Python int(value): truncate toward zero. Non-finite and out-of-range raise,
// which cut() turns into a zero mask when the call is inside its try.
std::int64_t truncInt(double value) {
    if (!std::isfinite(value) || value >= 9223372036854775808.0 || value <= -9223372036854775808.0)
        throw std::runtime_error("int() of a coordinate subject_matte cannot store");
    return static_cast<std::int64_t>(value);
}

// NumPy 2 float -> uint8 astype on this desktop (numpy 2.4.4): non-finite -> 0,
// values outside int32 -> 0, otherwise truncate toward zero and keep the low 8 bits.
// 255.9 -> 255, 256 -> 0, -1 -> 255, -0.9 -> 0. The key path multiplies a 0..255
// resize by 255, so the product stays well inside int32.
uint8_t numpyToUint8(double value) {
    if (!std::isfinite(value)) return 0;
    if (value >= 2147483648.0 || value < -2147483648.0) return 0;
    const auto truncated = static_cast<std::int32_t>(value);
    return static_cast<uint8_t>(static_cast<std::uint32_t>(truncated) & 0xffu);
}

// MD5 (RFC 1321). Lowercase hex, hashlib.md5().hexdigest().
std::string md5Hex(const uint8_t *data, size_t count) {
    uint32_t s0 = 0x67452301u, s1 = 0xefcdab89u, s2 = 0x98badcfeu, s3 = 0x10325476u;
    static const uint32_t kConstants[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int kShifts[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                                    14, 20, 5,  9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                    4,  11, 16, 23, 6,  10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6,  10, 15, 21};
    std::vector<uint8_t> message(data, data + count);
    const uint64_t bits = static_cast<uint64_t>(count) * 8;
    message.push_back(0x80);
    while (message.size() % 64 != 56) message.push_back(0);
    for (int i = 0; i < 8; ++i) message.push_back(static_cast<uint8_t>((bits >> (8 * i)) & 0xff));
    auto rotl = [](uint32_t x, int c) { return (x << c) | (x >> (32 - c)); };
    for (size_t offset = 0; offset < message.size(); offset += 64) {
        uint32_t words[16];
        for (int i = 0; i < 16; ++i) {
            const uint8_t *p = message.data() + offset + static_cast<size_t>(i) * 4;
            words[i] = static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
        }
        uint32_t a = s0, b = s1, c = s2, d = s3;
        for (int i = 0; i < 64; ++i) {
            uint32_t f, g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = static_cast<uint32_t>(i);
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = static_cast<uint32_t>((5 * i + 1) % 16);
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = static_cast<uint32_t>((3 * i + 5) % 16);
            } else {
                f = c ^ (b | ~d);
                g = static_cast<uint32_t>((7 * i) % 16);
            }
            const uint32_t next = d;
            d = c;
            c = b;
            b = b + rotl(a + f + kConstants[i] + words[g], kShifts[i]);
            a = next;
        }
        s0 += a;
        s1 += b;
        s2 += c;
        s3 += d;
    }
    uint8_t digest[16];
    const uint32_t state[4] = {s0, s1, s2, s3};
    for (int i = 0; i < 4; ++i) {
        digest[i * 4] = static_cast<uint8_t>(state[i] & 0xff);
        digest[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 8) & 0xff);
        digest[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 16) & 0xff);
        digest[i * 4 + 3] = static_cast<uint8_t>((state[i] >> 24) & 0xff);
    }
    static const char *digits = "0123456789abcdef";
    std::string hex(32, '0');
    for (int i = 0; i < 16; ++i) {
        hex[static_cast<size_t>(i) * 2] = digits[digest[i] >> 4];
        hex[static_cast<size_t>(i) * 2 + 1] = digits[digest[i] & 0xf];
    }
    return hex;
}

// np.asarray + the uint8 branch of cut(), or clip to [0, 1] * 255 then astype(uint8).
// Python does this outside the try, so a dtype we do not know stays an exception.
cv::Mat asUint8(const cv::Mat &picture) {
    if (picture.dims != 2) throw std::runtime_error("NOT-PORTED: cut image is not a 2D array");
    if (picture.depth() == CV_8U) return picture;
    if (picture.depth() != CV_32F && picture.depth() != CV_64F)
        throw std::runtime_error("NOT-PORTED: cut image dtype is not uint8, float32, or float64");
    cv::Mat out(picture.rows, picture.cols, CV_MAKETYPE(CV_8U, picture.channels()));
    const int width = picture.cols * picture.channels();
    for (int y = 0; y < picture.rows; ++y) {
        uint8_t *dst = out.ptr<uint8_t>(y);
        if (picture.depth() == CV_32F) {
            const float *src = picture.ptr<float>(y);
            for (int x = 0; x < width; ++x) {
                float value = src[x];
                // np.clip(nan) stays nan and astype(uint8) is 0. inf clips to the bound.
                if (std::isnan(value)) {
                    dst[x] = 0;
                    continue;
                }
                if (value < 0.f) value = 0.f;
                else if (value > 1.f) value = 1.f;
                // (clip * 255) is a float32 multiply. Promoting first would be a different product.
                dst[x] = numpyToUint8(static_cast<double>(value * 255.f));
            }
        } else {
            const double *src = picture.ptr<double>(y);
            for (int x = 0; x < width; ++x) {
                double value = src[x];
                if (std::isnan(value)) {
                    dst[x] = 0;
                    continue;
                }
                if (value < 0.0) value = 0.0;
                else if (value > 1.0) value = 1.0;
                dst[x] = numpyToUint8(value * 255.0);
            }
        }
    }
    return out;
}

// float32 * Python int stays float32 (NumPy 2). astype(uint8) truncates that product.
void scaleToBytes(const cv::Mat &sample, std::vector<uint8_t> &bytes) {
    const int width = sample.cols * sample.channels();
    bytes.resize(static_cast<size_t>(sample.rows) * static_cast<size_t>(width));
    for (int y = 0; y < sample.rows; ++y) {
        const float *src = sample.ptr<float>(y);
        uint8_t *dst = bytes.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = 0; x < width; ++x) dst[x] = numpyToUint8(static_cast<double>(src[x] * 255.f));
    }
}

// np.max. NaN anywhere makes the result NaN, and float(nan) < 0.05 is false.
double numpyMax(const cv::Mat &matte) {
    if (matte.empty() || matte.depth() != CV_32F) throw std::runtime_error("np.max of an empty matte");
    bool seen = false;
    double peak = 0;
    const int width = matte.cols * matte.channels();
    for (int y = 0; y < matte.rows; ++y) {
        const float *row = matte.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            const float value = row[x];
            if (std::isnan(value)) return std::numeric_limits<double>::quiet_NaN();
            if (!seen || static_cast<double>(value) > peak) {
                peak = static_cast<double>(value);
                seen = true;
            }
        }
    }
    if (!seen) throw std::runtime_error("np.max of an empty matte");
    return peak;
}

// Numpy slice assignment. A negative stop is measured from the end, then clipped.
void paint(cv::Mat &mask, std::int64_t top, std::int64_t bottom, std::int64_t left, std::int64_t right, uint8_t value) {
    auto norm = [](std::int64_t index, int length) -> int {
        if (index < 0) index += length;
        if (index < 0) return 0;
        if (index > length) return length;
        return static_cast<int>(index);
    };
    const int y0 = norm(top, mask.rows);
    const int y1 = norm(bottom, mask.rows);
    const int x0 = norm(left, mask.cols);
    const int x1 = norm(right, mask.cols);
    if (y1 <= y0 || x1 <= x0) return;
    mask(cv::Rect(x0, y0, x1 - x0, y1 - y0)).setTo(value);
}

struct CacheEntry {
    std::string key;
    cv::Mat matte;
};

std::mutex gLock;
std::list<CacheEntry> gCache;
std::unordered_map<std::string, std::list<CacheEntry>::iterator> gIndex;

std::optional<cv::Mat> cacheTake(const std::string &cacheKey) {
    std::lock_guard<std::mutex> guard(gLock);
    const auto found = gIndex.find(cacheKey);
    if (found == gIndex.end()) return std::nullopt;
    gCache.splice(gCache.end(), gCache, found->second);
    return found->second->matte;
}

void cacheStore(const std::string &cacheKey, const cv::Mat &matte) {
    std::lock_guard<std::mutex> guard(gLock);
    const auto existing = gIndex.find(cacheKey);
    // OrderedDict assignment updates the value and leaves the position.
    if (existing != gIndex.end()) {
        existing->second->matte = matte;
        return;
    }
    gCache.push_back(CacheEntry{cacheKey, matte});
    gIndex.emplace(cacheKey, std::prev(gCache.end()));
    while (static_cast<int>(gCache.size()) > kCache) {
        gIndex.erase(gCache.front().key);
        gCache.pop_front();
    }
}

}  // namespace

void setPeopleModelPath(const std::string &path) { gPeoplePath = path; }

const std::string &peopleModelPath() { return gPeoplePath; }

std::string key(const cv::Mat &rgb) {
    // _key: ascontiguousarray(..., float32), resize 48×48 INTER_AREA, (small * 255).astype(uint8).
    if (rgb.dims != 2) throw std::runtime_error("NOT-PORTED: key image is not a 2D array");
    if (rgb.depth() != CV_8U && rgb.depth() != CV_32F && rgb.depth() != CV_64F)
        throw std::runtime_error("NOT-PORTED: key image dtype is not uint8, float32, or float64");
    cv::Mat sample;
    if (rgb.depth() == CV_32F) sample = rgb;
    else rgb.convertTo(sample, CV_MAKETYPE(CV_32F, rgb.channels()));
    cv::Mat small;
    cv::resize(sample, small, cv::Size(48, 48), 0, 0, cv::INTER_AREA);
    std::vector<uint8_t> bytes;
    scaleToBytes(small, bytes);
    return std::to_string(rgb.rows) + "x" + std::to_string(rgb.cols) + ":" + md5Hex(bytes.data(), bytes.size());
}

std::vector<std::array<double, 4>> faces(const cv::Mat &rgb8) {
    // _faces. DETECT_EDGE / float(max(height, width)). INTER_AREA when scale < 1, else INTER_CUBIC.
    const int height = rgb8.rows;
    const int width = rgb8.cols;
    if (height <= 0 || width <= 0) throw std::runtime_error("faces() on an empty image");
    const double scale = static_cast<double>(kDetectEdge) / static_cast<double>(std::max(height, width));
    const int interpolation = scale < 1.0 ? cv::INTER_AREA : cv::INTER_CUBIC;
    const int smallWidth = std::max(1, static_cast<int>(truncInt(static_cast<double>(width) * scale)));
    const int smallHeight = std::max(1, static_cast<int>(truncInt(static_cast<double>(height) * scale)));
    cv::Mat small;
    cv::resize(rgb8, small, cv::Size(smallWidth, smallHeight), 0, 0, interpolation);
    std::vector<std::array<double, 4>> found;
    const double frameWidth = static_cast<double>(small.cols);
    const double frameHeight = static_cast<double>(small.rows);
    for (const Face &face : detectFaces(small)) {
        found.push_back({static_cast<double>(face.box[0]) / frameWidth, static_cast<double>(face.box[1]) / frameHeight,
                         static_cast<double>(face.box[2]) / frameWidth, static_cast<double>(face.box[3]) / frameHeight});
    }
    return found;
}

cv::Mat grabcut(const cv::Mat &rgb8, const std::vector<std::array<double, 4>> &boxes) {
    const int height = rgb8.rows;
    const int width = rgb8.cols;
    if (boxes.empty()) return cv::Mat::zeros(height, width, CV_32F);
    const int longest = std::max(height, width);
    if (longest <= 0) throw std::runtime_error("grabcut on an empty image");
    // min(1.0, CUT_EDGE / float(max(height, width))), then max(8, int(side * scale)), INTER_AREA.
    const double scale = std::min(1.0, static_cast<double>(kCutEdge) / static_cast<double>(longest));
    const int smallWidth = std::max(8, static_cast<int>(truncInt(static_cast<double>(width) * scale)));
    const int smallHeight = std::max(8, static_cast<int>(truncInt(static_cast<double>(height) * scale)));
    cv::Mat small;
    cv::resize(rgb8, small, cv::Size(smallWidth, smallHeight), 0, 0, cv::INTER_AREA);
    const int sh = small.rows;
    const int sw = small.cols;
    cv::Mat mask(sh, sw, CV_8U, cv::Scalar(cv::GC_BGD));
    double largest = boxes[0][2] * boxes[0][3];
    for (size_t i = 1; i < boxes.size(); ++i) largest = std::max(largest, boxes[i][2] * boxes[i][3]);
    std::vector<std::array<double, 4>> main;
    for (const auto &box : boxes)
        if (box[2] * box[3] >= largest * 0.2) main.push_back(box);

    auto rect = [&](double x0, double y0, double x1, double y1, uint8_t value) {
        // max(0, int(...)), min(side, int(...)). A negative stop is a numpy end-relative slice.
        const std::int64_t left = std::max<std::int64_t>(0, truncInt(x0 * static_cast<double>(sw)));
        const std::int64_t top = std::max<std::int64_t>(0, truncInt(y0 * static_cast<double>(sh)));
        const std::int64_t right = std::min<std::int64_t>(sw, truncInt(x1 * static_cast<double>(sw)));
        const std::int64_t bottom = std::min<std::int64_t>(sh, truncInt(y1 * static_cast<double>(sh)));
        paint(mask, top, bottom, left, right, value);
    };
    for (const auto &box : main)
        rect(box[0] - 1.4 * box[2], box[1] - 0.5 * box[3], box[0] + 2.4 * box[2], box[1] + 8.0 * box[3], cv::GC_PR_FGD);
    for (const auto &box : main) {
        rect(box[0] + 0.15 * box[2], box[1] + 0.1 * box[3], box[0] + 0.85 * box[2], box[1] + 0.9 * box[3], cv::GC_FGD);
        rect(box[0] - 0.1 * box[2], box[1] + 1.3 * box[3], box[0] + 1.1 * box[2], box[1] + 3.2 * box[3], cv::GC_FGD);
    }
    bool anyBackground = false;
    for (int y = 0; y < sh && !anyBackground; ++y) {
        const uint8_t *row = mask.ptr<uint8_t>(y);
        for (int x = 0; x < sw; ++x)
            if (row[x] == cv::GC_BGD) {
                anyBackground = true;
                break;
            }
    }
    if (!anyBackground) {
        const int border = std::max(2, static_cast<int>(std::min(sh, sw) * 0.02));
        paint(mask, 0, border, 0, sw, cv::GC_BGD);
        paint(mask, -static_cast<std::int64_t>(border), sh, 0, sw, cv::GC_BGD);
        paint(mask, 0, sh, 0, border, cv::GC_BGD);
        paint(mask, 0, sh, -static_cast<std::int64_t>(border), sw, cv::GC_BGD);
    }
    cv::Mat background(1, 65, CV_64F, cv::Scalar(0));
    cv::Mat foreground(1, 65, CV_64F, cv::Scalar(0));
    cv::Mat bgr;
    cv::cvtColor(small, bgr, cv::COLOR_RGB2BGR);
    // Desktop subject_matte.py does not call setRNGSeed. A fresh thread's theRNG is
    // state 0xffffffff, which is what setRNGSeed(0) stores (RNG replaces 0 with that
    // state). GrabCut's k-means++ reads that state, and a different seed changes the
    // mask. Pin the fresh-thread state immediately before the call so earlier RNG use
    // on this thread does not move it. Verified in the desktop venv: a fresh
    // interpreter's first grabCut matches cv2.setRNGSeed(0), and seeds 0 and 1 do not
    // match each other (120×160 noise, sums 9892.9375 and 9889.9375).
    cv::setRNGSeed(0);
    cv::grabCut(bgr, mask, cv::Rect(), background, foreground, 4, cv::GC_INIT_WITH_MASK);
    // (mask == FGD) | (mask == PR_FGD) is bool, and astype(uint8) is 0 or 1, not 0 or 255.
    cv::Mat person(sh, sw, CV_8U, cv::Scalar(0));
    for (int y = 0; y < sh; ++y) {
        const uint8_t *src = mask.ptr<uint8_t>(y);
        uint8_t *dst = person.ptr<uint8_t>(y);
        for (int x = 0; x < sw; ++x) dst[x] = (src[x] == cv::GC_FGD || src[x] == cv::GC_PR_FGD) ? 1 : 0;
    }
    cv::Mat labels;
    cv::connectedComponents(person, labels, 8, CV_32S);
    cv::Mat keep = cv::Mat::zeros(person.size(), CV_8U);
    for (const auto &box : main) {
        const std::int64_t cx = std::min<std::int64_t>(static_cast<std::int64_t>(sw) - 1, truncInt((box[0] + box[2] / 2.0) * sw));
        const std::int64_t cy = std::min<std::int64_t>(static_cast<std::int64_t>(sh) - 1, truncInt((box[1] + box[3] / 2.0) * sh));
        if (cx < 0 || cy < 0) throw std::runtime_error("face centre is outside the cut");
        const int id = labels.at<int>(static_cast<int>(cy), static_cast<int>(cx));
        if (id) keep.setTo(1, labels == id);
    }
    cv::morphologyEx(keep, keep, cv::MORPH_CLOSE, cv::Mat::ones(5, 5, CV_8U));
    cv::Mat matte;
    keep.convertTo(matte, CV_32F);
    cv::resize(matte, matte, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
    const double soft = std::max(1.0, static_cast<double>(std::max(height, width)) * 0.006);
    cv::GaussianBlur(matte, matte, cv::Size(0, 0), soft);
    cv::min(matte, 1.0, matte);
    cv::max(matte, 0.0, matte);
    return matte;
}

cv::Mat cut(const cv::Mat &rgb, const std::optional<std::vector<std::array<double, 4>>> &facesIn) {
    // Shape and the uint8 conversion sit outside the try. key() does too.
    if (rgb.dims != 2) throw std::runtime_error("NOT-PORTED: cut image is not a 2D array");
    const int height = rgb.rows;
    const int width = rgb.cols;
    const cv::Mat rgb8 = asUint8(rgb);
    const bool useCache = !facesIn.has_value();
    std::string cacheKey;
    if (useCache) {
        cacheKey = key(rgb8);
        if (const std::optional<cv::Mat> found = cacheTake(cacheKey)) {
            if (found->rows == height && found->cols == width) return *found;
            cv::Mat resized;
            cv::resize(*found, resized, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
            return resized;
        }
    }
    cv::Mat matte;
    try {
        const std::vector<std::array<double, 4>> boxes = facesIn ? *facesIn : faces(rgb8);
        bool missing = false;
        try {
            // C++ personMatte throws when the model is missing. Python person_matte returns None.
            std::vector<cv::Rect2d> rects;
            rects.reserve(boxes.size());
            for (const auto &box : boxes) rects.emplace_back(box[0], box[1], box[2], box[3]);
            matte = personMatte(rgb8, &rects);
        } catch (const std::exception &) {
            missing = true;
        }
        // None, or a model that finds no one where a face was seen: the colour cut still runs.
        // float(np.max) < 0.05 is false for NaN, so a NaN peak does not take the cut.
        bool useGrab = missing;
        if (!useGrab) useGrab = numpyMax(matte) < 0.05 && !boxes.empty();
        if (useGrab) matte = grabcut(rgb8, boxes);
    } catch (const std::exception &) {
        // The desktop logs 'Subject could not be cut out'. The returned mask is zeros.
        matte = cv::Mat::zeros(height, width, CV_32F);
    }
    if (useCache) cacheStore(cacheKey, matte);
    return matte;
}

void subjectMatteForget() {
    std::lock_guard<std::mutex> guard(gLock);
    gCache.clear();
    gIndex.clear();
}

}  // namespace fpk::edit
