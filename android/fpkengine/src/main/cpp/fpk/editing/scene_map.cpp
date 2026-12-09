// Desktop v5.0.3 scene_map.py. Operation order and dtypes follow that file
// (NumPy 2 NEP 50, OpenCV 4.13 calls, Python round / json.dumps via pyjson.h).
#include "scene_map.h"

#include "exif_read.h"
#include "fpkm.h"
#include "json_util.h"
#include "measure.h"
#include "np_random.h"
#include "npy.h"
#include "ort_session.h"
#include "subject_matte.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace fpk::edit {

namespace {

constexpr int kMapEdge = 512;
constexpr int kModelEdge = 256;
constexpr double kSure = 0.85;
constexpr double kMinShare = 0.004;
constexpr double kMinClothes = 0.40;
constexpr double kMaxOther = 0.25;
constexpr double kCloseShare = 0.05;
constexpr double kCloseFace = 0.30;
constexpr double kSkyEv = 10.0;
constexpr double kPi = 3.141592653589793;
constexpr int kRemembered = 16;
constexpr int kResizedCap = 64;
const char *kPeopleSha = "64ba8ecac03f4fbe06af2224c24bffe1e940405aa0a10db1ce54e37d05e0e670";
const char *kRegionNames[] = {"person", "skin", "hair", "clothes", "sky", "foliage", "water", "built", "ground", "other", "lights"};
const char *kCacheNames[] = {"person", "skin", "hair", "clothes", "sky", "foliage", "other", "lights"};
const char *kPaletteNames[] = {"person", "skin", "hair", "clothes", "sky", "foliage", "lights", "other"};

std::mutex gLock;
std::unique_ptr<fpk::models::OrtSession> gSession;
bool gFailed = false;

struct Memory {
    std::vector<std::uint8_t> stamp;
    std::map<std::string, cv::Mat> masks;
};

std::vector<Memory> gRemembered;

struct ResizeEntry {
    std::string key;
    cv::Mat mat;
};

std::vector<ResizeEntry> gResized;

namespace fs = std::filesystem;

float f32(double value) { return static_cast<float>(value); }

double pyR(double value, int digits) { return round(value, digits); }

std::string envTrim(const char *name) {
    const char *raw = std::getenv(name);
    if (!raw) return {};
    std::string text(raw);
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

std::string lowerCopy(std::string text) {
    for (char &ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

fs::path expandUser(const std::string &text) {
    if (text.empty() || text[0] != '~') return fs::path(text);
    const char *home = std::getenv("USERPROFILE");
    if (!home || !*home) home = std::getenv("HOME");
    if (!home || !*home) return fs::path(text);
    if (text.size() == 1) return fs::path(home);
    if (text[1] == '/' || text[1] == '\\') return fs::path(home) / text.substr(2);
    return fs::path(text);
}

bool isFile(const fs::path &path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool usable(const fs::path &path, std::uintmax_t minBytes) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    const auto size = fs::file_size(path, ec);
    return !ec && size >= minBytes;
}

bool statNs(const fs::path &path, std::uint64_t &size, std::uint64_t &mtimeNs) {
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesExW(path.wstring().c_str(), GetFileExInfoStandard, &info)) return false;
    ULARGE_INTEGER bytes;
    bytes.LowPart = info.nFileSizeLow;
    bytes.HighPart = info.nFileSizeHigh;
    size = bytes.QuadPart;
    ULARGE_INTEGER ticks;
    ticks.LowPart = info.ftLastWriteTime.dwLowDateTime;
    ticks.HighPart = info.ftLastWriteTime.dwHighDateTime;
    constexpr std::uint64_t kEpoch = 116444736000000000ULL;
    if (ticks.QuadPart < kEpoch) return false;
    mtimeNs = (ticks.QuadPart - kEpoch) * 100ULL;
    return true;
#else
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) return false;
    size = static_cast<std::uint64_t>(st.st_size);
#if defined(__APPLE__)
    mtimeNs = static_cast<std::uint64_t>(st.st_mtimespec.tv_sec) * 1000000000ULL +
              static_cast<std::uint64_t>(st.st_mtimespec.tv_nsec);
#else
    mtimeNs = static_cast<std::uint64_t>(st.st_mtim.tv_sec) * 1000000000ULL +
              static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
#endif
    return true;
#endif
}

int truncInt(double value) { return static_cast<int>(value); }

double wrap360(double degrees) {
    double wrapped = std::fmod(degrees, 360.0);
    if (wrapped < 0.0) wrapped += 360.0;
    return wrapped;
}

double hueDegrees(double b, double a) { return wrap360(std::atan2(b, a) * (180.0 / kPi)); }

cv::Mat continuous(const cv::Mat &image) { return image.isContinuous() ? image : image.clone(); }

cv::Mat zerosF32(int height, int width) { return cv::Mat::zeros(height, width, CV_32F); }

cv::Mat zerosU8(int height, int width) { return cv::Mat::zeros(height, width, CV_8U); }

bool anyU8(const cv::Mat &mask) {
    for (int y = 0; y < mask.rows; ++y) {
        const auto *row = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x)
            if (row[x]) return true;
    }
    return false;
}

int countU8(const cv::Mat &mask) {
    int count = 0;
    for (int y = 0; y < mask.rows; ++y) {
        const auto *row = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x) count += row[x] ? 1 : 0;
    }
    return count;
}

cv::Mat invert01(const cv::Mat &mask) {
    cv::Mat out(mask.size(), CV_8U);
    for (int y = 0; y < mask.rows; ++y) {
        const auto *src = mask.ptr<std::uint8_t>(y);
        auto *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x) dst[x] = src[x] ? 0 : 1;
    }
    return out;
}

cv::Mat and01(const cv::Mat &left, const cv::Mat &right) {
    cv::Mat out(left.size(), CV_8U);
    for (int y = 0; y < left.rows; ++y) {
        const auto *a = left.ptr<std::uint8_t>(y);
        const auto *b = right.ptr<std::uint8_t>(y);
        auto *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < left.cols; ++x) dst[x] = (a[x] && b[x]) ? 1 : 0;
    }
    return out;
}

cv::Mat or01(const cv::Mat &left, const cv::Mat &right) {
    cv::Mat out(left.size(), CV_8U);
    for (int y = 0; y < left.rows; ++y) {
        const auto *a = left.ptr<std::uint8_t>(y);
        const auto *b = right.ptr<std::uint8_t>(y);
        auto *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < left.cols; ++x) dst[x] = (a[x] || b[x]) ? 1 : 0;
    }
    return out;
}

cv::Mat f32From01(const cv::Mat &mask) {
    cv::Mat out(mask.size(), CV_32F);
    for (int y = 0; y < mask.rows; ++y) {
        const auto *src = mask.ptr<std::uint8_t>(y);
        auto *dst = out.ptr<float>(y);
        for (int x = 0; x < mask.cols; ++x) dst[x] = src[x] ? 1.f : 0.f;
    }
    return out;
}

cv::Mat thresholdF32(const cv::Mat &mask, float cut) {
    cv::Mat out(mask.size(), CV_8U);
    for (int y = 0; y < mask.rows; ++y) {
        const auto *src = mask.ptr<float>(y);
        auto *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x) dst[x] = src[x] > cut ? 1 : 0;
    }
    return out;
}

double meanWhere(const cv::Mat &values, const cv::Mat &keep) {
    std::vector<float> picked;
    picked.reserve(static_cast<std::size_t>(values.total()));
    for (int y = 0; y < values.rows; ++y) {
        const auto *src = values.ptr<float>(y);
        const auto *bit = keep.ptr<std::uint8_t>(y);
        for (int x = 0; x < values.cols; ++x)
            if (bit[x]) picked.push_back(src[x]);
    }
    if (picked.empty()) return 0.0;
    return static_cast<double>(fpk::npy::meanF32(picked));
}

double stdWhere(const std::vector<float> &values) {
    const float mean = fpk::npy::meanF32(values);
    std::vector<float> squares(values.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        const float delta = values[i] - mean;
        squares[i] = delta * delta;
    }
    const float variance = fpk::npy::pairwiseF32(squares.data(), squares.size()) / static_cast<float>(squares.size());
    return static_cast<double>(std::sqrt(variance));
}

cv::Mat boxReflect(const cv::Mat &image, int window) {
    cv::Mat out;
    cv::boxFilter(image, out, -1, cv::Size(window, window), cv::Point(-1, -1), true, cv::BORDER_REFLECT);
    return out;
}

cv::Mat deviation(const cv::Mat &channel) {
    cv::Mat squared;
    cv::multiply(channel, channel, squared);
    cv::Mat mean = boxReflect(channel, 7);
    cv::Mat meanSquare = boxReflect(squared, 7);
    cv::Mat product;
    cv::multiply(mean, mean, product);
    cv::Mat out(channel.size(), CV_32F);
    for (int y = 0; y < channel.rows; ++y) {
        const auto *sq = meanSquare.ptr<float>(y);
        const auto *mu = product.ptr<float>(y);
        auto *dst = out.ptr<float>(y);
        for (int x = 0; x < channel.cols; ++x) {
            float gap = sq[x] - mu[x];
            if (gap < f32(0.0)) gap = f32(0.0);
            dst[x] = std::sqrt(gap);
        }
    }
    return out;
}

cv::Mat up(const cv::Mat &mask, int width, int height) {
    cv::Mat src;
    if (mask.type() == CV_32F) src = mask;
    else mask.convertTo(src, CV_32F);
    cv::Mat dst;
    cv::resize(src, dst, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
    return dst;
}

std::vector<float> channelWhere(const cv::Mat &lab, const cv::Mat &mask, int channel) {
    std::vector<float> values;
    values.reserve(static_cast<std::size_t>(countU8(mask)));
    for (int y = 0; y < lab.rows; ++y) {
        const auto *row = lab.ptr<cv::Vec3f>(y);
        const auto *bit = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < lab.cols; ++x)
            if (bit[x]) values.push_back(row[x][channel]);
    }
    return values;
}

Region regionOf(const cv::Mat &rgb, const cv::Mat &lab, const cv::Mat &mask, const std::string &source, double confidence) {
    if (!anyU8(mask)) return {};
    const auto light = channelWhere(lab, mask, 0);
    const auto channelA = channelWhere(lab, mask, 1);
    const auto channelB = channelWhere(lab, mask, 2);
    const double a = static_cast<double>(fpk::npy::meanF32(channelA));
    const double b = static_cast<double>(fpk::npy::meanF32(channelB));
    const double total = static_cast<double>(mask.rows) * static_cast<double>(mask.cols);
    int whiteCount = 0;
    int blackCount = 0;
    int seen = 0;
    const float whiteCut = f32(254.0 / 255.0);
    const float blackCut = f32(4.0 / 255.0);
    for (int y = 0; y < rgb.rows; ++y) {
        const auto *row = rgb.ptr<cv::Vec3f>(y);
        const auto *bit = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            if (!bit[x]) continue;
            const float peak = std::max(row[x][0], std::max(row[x][1], row[x][2]));
            whiteCount += peak >= whiteCut ? 1 : 0;
            blackCount += peak <= blackCut ? 1 : 0;
            ++seen;
        }
    }
    Region region;
    region.share = static_cast<double>(seen) / total;
    region.lightness = static_cast<double>(fpk::npy::meanF32(light));
    region.spread = stdWhere(light);
    region.a = a;
    region.b = b;
    region.hue = hueDegrees(b, a);
    region.clippedWhite = static_cast<double>(whiteCount) / static_cast<double>(seen);
    region.crushedBlack = static_cast<double>(blackCount) / static_cast<double>(seen);
    region.source = source;
    region.confidence = confidence;
    return region;
}

std::string relationOf(double hue, double chroma, double skinHue, bool faces) {
    if (chroma < 8.0) return "neutral";
    const double gap = std::fabs(wrap360(hue - skinHue + 180.0) - 180.0);
    if (gap < 32.0) return "neighbour";
    if (gap > 150.0) return "complementary";
    const bool green = 95.0 <= hue && hue <= 165.0;
    const bool magenta = 285.0 <= hue && hue <= 345.0;
    if (faces && chroma > 14.0 && (green || magenta)) return "clash";
    return "other";
}

double kahan(const double *values, std::size_t count) {
    double sum = 0.0;
    double c = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const double y = values[i] - c;
        const double t = sum + y;
        c = (t - sum) - y;
        sum = t;
    }
    return sum;
}

// Generator.choice(size, replace=False, p=...) from NumPy 2.4.4. p is already float64.
std::vector<std::int64_t> weightedChoice(Generator &rng, std::vector<double> p, std::int64_t size) {
    if (size < 0) throw std::runtime_error("scene_map choice size");
    const double atol = std::sqrt(static_cast<double>(std::numeric_limits<float>::epsilon()));
    const double total = kahan(p.data(), p.size());
    if (!(std::fabs(total - 1.0) <= atol)) throw std::runtime_error("scene_map choice probabilities do not sum to 1");
    std::int64_t positive = 0;
    for (double value : p)
        if (value > 0.0) ++positive;
    if (positive < size) throw std::runtime_error("scene_map choice fewer positive weights than samples");
    std::vector<std::int64_t> found(static_cast<std::size_t>(size));
    std::int64_t nUniq = 0;
    while (nUniq < size) {
        const std::size_t need = static_cast<std::size_t>(size - nUniq);
        std::vector<double> draw(need);
        rng.random(draw.data(), need);
        if (nUniq > 0) {
            for (std::int64_t i = 0; i < nUniq; ++i) p[static_cast<std::size_t>(found[static_cast<std::size_t>(i)])] = 0.0;
        }
        std::vector<double> cdf(p.size());
        double acc = 0.0;
        for (std::size_t i = 0; i < p.size(); ++i) {
            acc += p[i];
            cdf[i] = acc;
        }
        const double last = cdf.back();
        for (double &value : cdf) value /= last;
        std::vector<char> seen(p.size(), 0);
        std::vector<std::int64_t> fresh;
        fresh.reserve(need);
        for (double x : draw) {
            const std::size_t index = static_cast<std::size_t>(std::upper_bound(cdf.begin(), cdf.end(), x) - cdf.begin());
            if (index >= p.size()) throw std::runtime_error("scene_map choice index");
            if (seen[index]) continue;
            seen[index] = 1;
            fresh.push_back(static_cast<std::int64_t>(index));
        }
        for (std::int64_t index : fresh) found[static_cast<std::size_t>(nUniq++)] = index;
    }
    return found;
}

std::pair<std::vector<Swatch>, double> paletteOf(const cv::Mat &lab, const std::map<std::string, cv::Mat> &masks, const Region *skin) {
    std::vector<float> flat;
    for (int y = 0; y < lab.rows; y += 3) {
        const auto *row = lab.ptr<cv::Vec3f>(y);
        for (int x = 0; x < lab.cols; x += 3) {
            flat.push_back(row[x][0]);
            flat.push_back(row[x][1]);
            flat.push_back(row[x][2]);
        }
    }
    const int count = static_cast<int>(flat.size() / 3);
    if (count < 5) throw std::runtime_error("scene_map palette has fewer than 5 samples");
    std::vector<float> weight(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const float chroma = std::hypot(flat[static_cast<std::size_t>(i) * 3 + 1], flat[static_cast<std::size_t>(i) * 3 + 2]);
        weight[static_cast<std::size_t>(i)] = f32(0.2) + chroma / f32(30.0);
    }
    const float weightSum = fpk::npy::pairwiseF32(weight.data(), weight.size());
    std::vector<double> probability(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i)
        probability[static_cast<std::size_t>(i)] = static_cast<double>(weight[static_cast<std::size_t>(i)] / weightSum);
    Generator rng = defaultRng(0);
    const int take = std::min(2000, count);
    const std::vector<std::int64_t> chosen = weightedChoice(rng, probability, take);
    cv::Mat samples(take, 3, CV_32F);
    for (int i = 0; i < take; ++i) {
        const std::size_t index = static_cast<std::size_t>(chosen[static_cast<std::size_t>(i)]) * 3;
        auto *dst = samples.ptr<float>(i);
        dst[0] = flat[index];
        dst[1] = flat[index + 1];
        dst[2] = flat[index + 2];
    }
    cv::Mat labels, centers;
    cv::kmeans(samples, 5, labels, cv::TermCriteria(cv::TermCriteria::EPS + cv::TermCriteria::MAX_ITER, 24, 0.4), 3,
               cv::KMEANS_PP_CENTERS, centers);
    auto center = [&](int cluster, int channel) -> float {
        if (centers.channels() == 1) return centers.at<float>(cluster, channel);
        return centers.at<cv::Vec3f>(cluster, 0)[channel];
    };
    std::vector<int> nearest(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        int best = 0;
        float bestDistance = 0.f;
        for (int cluster = 0; cluster < 5; ++cluster) {
            float sum = -0.f;
            for (int channel = 0; channel < 3; ++channel) {
                const float delta = flat[static_cast<std::size_t>(i) * 3 + channel] - center(cluster, channel);
                sum += delta * delta;
            }
            if (cluster == 0 || sum < bestDistance) {
                bestDistance = sum;
                best = cluster;
            }
        }
        nearest[static_cast<std::size_t>(i)] = best;
    }
    std::map<std::string, std::vector<char>> reduced;
    for (const char *name : kPaletteNames) {
        const auto found = masks.find(name);
        if (found == masks.end()) throw std::runtime_error(std::string("scene_map palette missing ") + name);
        std::vector<char> bits;
        const cv::Mat &mask = found->second;
        for (int y = 0; y < mask.rows; y += 3) {
            const auto *row = mask.ptr<float>(y);
            for (int x = 0; x < mask.cols; x += 3) bits.push_back(row[x] > f32(0.45) ? 1 : 0);
        }
        if (static_cast<int>(bits.size()) != count) throw std::runtime_error("scene_map palette mask size");
        reduced.emplace(name, std::move(bits));
    }
    const double skinHue = skin && skin->share > 0.0 ? skin->hue : 50.0;
    const bool faces = skin && skin->share > 0.0;
    const double total = static_cast<double>(count);
    std::vector<Swatch> swatches;
    for (int cluster = 0; cluster < 5; ++cluster) {
        int members = 0;
        for (int index : nearest)
            if (index == cluster) ++members;
        std::string home = "other";
        double best = 0.0;
        for (const char *name : kPaletteNames) {
            int overlap = 0;
            const auto &bits = reduced[name];
            for (int i = 0; i < count; ++i)
                if (nearest[static_cast<std::size_t>(i)] == cluster && bits[static_cast<std::size_t>(i)]) ++overlap;
            const double share = static_cast<double>(overlap) / total;
            if (share > best) {
                best = share;
                home = name;
            }
        }
        const double a = static_cast<double>(center(cluster, 1));
        const double b = static_cast<double>(center(cluster, 2));
        Swatch swatch;
        swatch.lightness = static_cast<double>(center(cluster, 0));
        swatch.a = a;
        swatch.b = b;
        swatch.share = static_cast<double>(members) / total;
        swatch.region = home;
        swatch.relation = relationOf(hueDegrees(b, a), std::hypot(a, b), skinHue, faces);
        swatches.push_back(swatch);
    }
    std::stable_sort(swatches.begin(), swatches.end(), [](const Swatch &left, const Swatch &right) { return left.share > right.share; });
    return {swatches, skinHue};
}

bool holdsFace(const cv::Mat &mask, const std::vector<FaceBox> &boxes) {
    for (const FaceBox &box : boxes) {
        const int left = std::max(0, truncInt(box.x));
        const int top = std::max(0, truncInt(box.y));
        const int right = std::min(kModelEdge, static_cast<int>(std::ceil(box.x + box.w)));
        const int bottom = std::min(kModelEdge, static_cast<int>(std::ceil(box.y + box.h)));
        if (right <= left || bottom <= top) continue;
        if (top >= mask.rows || left >= mask.cols || bottom > mask.rows || right > mask.cols)
            throw std::runtime_error("scene_map holds_face is outside the probability map");
        for (int y = top; y < bottom; ++y) {
            const auto *row = mask.ptr<std::uint8_t>(y);
            for (int x = left; x < right; ++x)
                if (row[x]) return true;
        }
    }
    return false;
}

struct Piece {
    cv::Mat mask;
    double share = 0;
    double sure = 0;
    double clothes = 0;
    double other = 0;
    double faceSkin = 0;
    double hair = 0;
    bool face = false;
    bool kept = false;
    std::string reason;
};

cv::Mat touchingTop(const cv::Mat &candidate, double minimum) {
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(candidate, labels, stats, centroids, 8, CV_32S);
    cv::Mat keep = zerosU8(candidate.rows, candidate.cols);
    const double areaMin = static_cast<double>(candidate.rows) * static_cast<double>(candidate.cols) * minimum;
    for (int index = 1; index < count; ++index) {
        const int top = stats.at<int>(index, cv::CC_STAT_TOP);
        const int area = stats.at<int>(index, cv::CC_STAT_AREA);
        if (top <= 1 && static_cast<double>(area) >= areaMin) keep.setTo(1, labels == index);
    }
    return keep;
}

cv::Mat skyMask(const cv::Mat &light, const cv::Mat &a, const cv::Mat &b, const cv::Mat &person, const std::optional<double> &ev) {
    if (ev && *ev < kSkyEv) return zerosU8(light.rows, light.cols);
    cv::Mat chroma(light.size(), CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const auto *aa = a.ptr<float>(y);
        const auto *bb = b.ptr<float>(y);
        auto *dst = chroma.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) dst[x] = std::hypot(aa[x], bb[x]);
    }
    cv::Mat smooth = deviation(light);
    cv::Mat candidate(light.size(), CV_8U);
    for (int y = 0; y < light.rows; ++y) {
        const auto *ll = light.ptr<float>(y);
        const auto *bb = b.ptr<float>(y);
        const auto *cc = chroma.ptr<float>(y);
        const auto *ss = smooth.ptr<float>(y);
        const auto *pp = person.ptr<std::uint8_t>(y);
        auto *dst = candidate.ptr<std::uint8_t>(y);
        for (int x = 0; x < light.cols; ++x) {
            const bool calm = ss[x] < f32(4.5);
            const bool blue = bb[x] < f32(-4) && ll[x] > f32(42) && calm;
            const bool neutral = cc[x] < f32(14) && ll[x] > f32(75) && calm;
            dst[x] = (blue || neutral) && !pp[x] ? 1 : 0;
        }
    }
    return touchingTop(candidate, ev ? 0.008 : 0.08);
}

cv::Mat foliageMask(const cv::Mat &light, const cv::Mat &a, const cv::Mat &b, const cv::Mat &person) {
    cv::Mat textured = deviation(light);
    cv::Mat out(light.size(), CV_8U);
    for (int y = 0; y < light.rows; ++y) {
        const auto *ll = light.ptr<float>(y);
        const auto *aa = a.ptr<float>(y);
        const auto *bb = b.ptr<float>(y);
        const auto *tt = textured.ptr<float>(y);
        const auto *pp = person.ptr<std::uint8_t>(y);
        auto *dst = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < light.cols; ++x) {
            const float chroma = std::hypot(aa[x], bb[x]);
            const bool green = aa[x] < f32(-6) && bb[x] > f32(5) && chroma > f32(10) && ll[x] > f32(10) && ll[x] < f32(78);
            dst[x] = green && tt[x] > f32(1.8) && !pp[x] ? 1 : 0;
        }
    }
    return out;
}

cv::Mat lightsMask(const cv::Mat &light, const cv::Mat &a, const cv::Mat &b, const cv::Mat &sky) {
    cv::Mat blobs(light.size(), CV_8U);
    for (int y = 0; y < light.rows; ++y) {
        const auto *ll = light.ptr<float>(y);
        const auto *aa = a.ptr<float>(y);
        const auto *bb = b.ptr<float>(y);
        const auto *ss = sky.ptr<std::uint8_t>(y);
        auto *dst = blobs.ptr<std::uint8_t>(y);
        for (int x = 0; x < light.cols; ++x) {
            const float chroma = std::hypot(aa[x], bb[x]);
            dst[x] = ll[x] > f32(88) && chroma > f32(22) && !ss[x] ? 1 : 0;
        }
    }
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(blobs, labels, stats, centroids, 8, CV_32S);
    cv::Mat keep = zerosU8(light.rows, light.cols);
    const double limit = static_cast<double>(light.rows) * static_cast<double>(light.cols) * 0.015;
    for (int index = 1; index < count; ++index) {
        const int area = stats.at<int>(index, cv::CC_STAT_AREA);
        if (area >= 8 && static_cast<double>(area) <= limit) keep.setTo(1, labels == index);
    }
    return keep;
}

cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius) {
    const int window = radius * 2 + 1;
    const cv::Mat meanI = boxReflect(guide, window);
    const cv::Mat meanP = boxReflect(source, window);
    cv::Mat guide2, both;
    cv::multiply(guide, guide, guide2);
    cv::multiply(guide, source, both);
    cv::Mat meanI2, meanIP;
    cv::multiply(meanI, meanI, meanI2);
    cv::multiply(meanI, meanP, meanIP);
    cv::Mat variance, covariance;
    cv::subtract(boxReflect(guide2, window), meanI2, variance);
    cv::subtract(boxReflect(both, window), meanIP, covariance);
    cv::Mat denom, slope;
    cv::add(variance, cv::Scalar(f32(1e-3)), denom);
    cv::divide(covariance, denom, slope);
    cv::Mat slopeMean, intercept;
    cv::multiply(slope, meanI, slopeMean);
    cv::subtract(meanP, slopeMean, intercept);
    cv::Mat slopeBox = boxReflect(slope, window);
    cv::Mat term;
    cv::multiply(slopeBox, guide, term);
    cv::Mat out;
    cv::add(term, boxReflect(intercept, window), out);
    return out;
}

cv::Mat refine(const cv::Mat &rgb8, const cv::Mat &person) {
    const int height = rgb8.rows;
    const int width = rgb8.cols;
    const int longest = std::max(height, width);
    const double scale = std::min(1.0, 1024.0 / static_cast<double>(longest));
    cv::Mat guide(height, width, CV_32FC3);
    if (rgb8.type() == CV_8UC3) {
        for (int y = 0; y < height; ++y) {
            const auto *src = rgb8.ptr<cv::Vec3b>(y);
            auto *dst = guide.ptr<cv::Vec3f>(y);
            for (int x = 0; x < width; ++x)
                for (int c = 0; c < 3; ++c) dst[x][c] = static_cast<float>(src[x][c]) / f32(255.0);
        }
    } else if (rgb8.type() == CV_32FC3) {
        for (int y = 0; y < height; ++y) {
            const auto *src = rgb8.ptr<cv::Vec3f>(y);
            auto *dst = guide.ptr<cv::Vec3f>(y);
            for (int x = 0; x < width; ++x)
                for (int c = 0; c < 3; ++c) dst[x][c] = src[x][c] / f32(255.0);
        }
    } else {
        throw std::runtime_error("scene_map refine image dtype");
    }
    int smallW = width;
    int smallH = height;
    if (scale < 1.0) {
        smallW = std::max(1, truncInt(static_cast<double>(width) * scale));
        smallH = std::max(1, truncInt(static_cast<double>(height) * scale));
        cv::Mat scaled;
        cv::resize(guide, scaled, cv::Size(smallW, smallH), 0, 0, cv::INTER_AREA);
        guide = scaled;
    }
    cv::Mat source = up(person, smallW, smallH);
    cv::Mat light(smallH, smallW, CV_32F);
    for (int y = 0; y < smallH; ++y) {
        const auto *row = guide.ptr<cv::Vec3f>(y);
        auto *dst = light.ptr<float>(y);
        for (int x = 0; x < smallW; ++x) {
            float sum = -0.f;
            sum += row[x][0];
            sum += row[x][1];
            sum += row[x][2];
            dst[x] = sum / 3.f;
        }
    }
    const int radius = std::max(2, truncInt(static_cast<double>(std::max(smallH, smallW)) / 64.0));
    cv::Mat refined = guided(light, source, radius);
    if (smallW != width || smallH != height) {
        cv::Mat full;
        cv::resize(refined, full, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
        refined = full;
    }
    cv::Mat out(height, width, CV_32F);
    for (int y = 0; y < height; ++y) {
        const auto *src = refined.ptr<float>(y);
        auto *dst = out.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            float value = src[x];
            if (value < f32(0.0)) value = f32(0.0);
            if (value > f32(1.0)) value = f32(1.0);
            dst[x] = value;
        }
    }
    return out;
}

cv::Mat present(const cv::Mat &mask, int height, int width, const cv::Mat *skin) {
    cv::Mat scaled = up(mask, width, height);
    cv::Mat hard = thresholdF32(scaled, f32(0.45));
    const cv::Mat kernel = cv::Mat::ones(3, 3, CV_8U);
    cv::morphologyEx(hard, hard, cv::MORPH_CLOSE, kernel);
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(hard, labels, stats, centroids, 8, CV_32S);
    cv::Mat keep = zerosU8(height, width);
    const double limit = static_cast<double>(hard.total()) * 0.01;
    for (int index = 1; index < count; ++index) {
        const int area = stats.at<int>(index, cv::CC_STAT_AREA);
        if (static_cast<double>(area) >= limit) keep.setTo(1, labels == index);
    }
    const double radius = std::max(1.0, 0.015 * static_cast<double>(std::max(height, width)));
    cv::Mat soft;
    cv::GaussianBlur(f32From01(keep), soft, cv::Size(0, 0), radius);
    if (skin) {
        cv::Mat cover = up(*skin, width, height);
        for (int y = 0; y < height; ++y) {
            auto *row = cover.ptr<float>(y);
            for (int x = 0; x < width; ++x) {
                if (row[x] < f32(0.0)) row[x] = f32(0.0);
                if (row[x] > f32(1.0)) row[x] = f32(1.0);
            }
        }
        cv::Mat blurred;
        cv::GaussianBlur(cover, blurred, cv::Size(0, 0), radius);
        for (int y = 0; y < height; ++y) {
            auto *dst = soft.ptr<float>(y);
            const auto *coverRow = blurred.ptr<float>(y);
            for (int x = 0; x < width; ++x) dst[x] = dst[x] * (f32(1.0) - coverRow[x]);
        }
    }
    for (int y = 0; y < height; ++y) {
        auto *row = soft.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            if (row[x] < f32(0.0)) row[x] = f32(0.0);
            if (row[x] > f32(1.0)) row[x] = f32(1.0);
        }
    }
    return soft;
}

std::vector<std::uint8_t> stampOf(const cv::Mat &rgb) {
    cv::Mat image;
    if (rgb.depth() == CV_8U) {
        image = continuous(rgb);
    } else if (rgb.depth() == CV_32F || rgb.depth() == CV_64F) {
        cv::Mat clipped(rgb.size(), rgb.type());
        if (rgb.depth() == CV_32F) {
            for (int y = 0; y < rgb.rows; ++y) {
                const auto *src = rgb.ptr<float>(y);
                auto *dst = clipped.ptr<float>(y);
                const int n = rgb.cols * rgb.channels();
                for (int i = 0; i < n; ++i) {
                    float value = src[i];
                    if (value < f32(0.0)) value = f32(0.0);
                    if (value > f32(1.0)) value = f32(1.0);
                    dst[i] = value * f32(255.0);
                }
            }
        } else {
            for (int y = 0; y < rgb.rows; ++y) {
                const auto *src = rgb.ptr<double>(y);
                auto *dst = clipped.ptr<double>(y);
                const int n = rgb.cols * rgb.channels();
                for (int i = 0; i < n; ++i) {
                    double value = src[i];
                    if (value < 0.0) value = 0.0;
                    if (value > 1.0) value = 1.0;
                    dst[i] = value * 255.0;
                }
            }
        }
        clipped.convertTo(image, CV_8U);
    } else {
        throw std::runtime_error("scene_map stamp dtype");
    }
    cv::Mat small;
    cv::resize(image, small, cv::Size(16, 16), 0, 0, cv::INTER_AREA);
    small = continuous(small);
    std::vector<std::uint8_t> bytes(small.total() * small.elemSize());
    std::memcpy(bytes.data(), small.data, bytes.size());
    for (std::uint8_t &value : bytes) value = static_cast<std::uint8_t>(value / 12);
    return bytes;
}

cv::Mat asF32(const cv::Mat &mask) {
    if (mask.type() == CV_32F) return mask.clone();
    cv::Mat out;
    mask.convertTo(out, CV_32F);
    return out;
}

std::string maskKey(const cv::Mat &mask, const cv::Mat *skin, const std::string &name, int height, int width) {
    cv::Mat packed = continuous(mask.type() == CV_32F ? mask : asF32(mask));
    std::vector<std::uint8_t> bytes(packed.total() * packed.elemSize());
    std::memcpy(bytes.data(), packed.data, bytes.size());
    if (skin) {
        cv::Mat skinPacked = continuous(skin->type() == CV_32F ? *skin : asF32(*skin));
        const std::size_t at = bytes.size();
        bytes.resize(at + skinPacked.total() * skinPacked.elemSize());
        std::memcpy(bytes.data() + at, skinPacked.data, skinPacked.total() * skinPacked.elemSize());
    }
    return fpk::img::sha256Hex(bytes) + "\n" + name + "\n" + std::to_string(height) + "x" + std::to_string(width);
}

std::string trimCopy(std::string text) {
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

bool gpuAsked() {
    // Same `or` as pick_onnx_execution_providers: a whitespace-only value is still set.
    const char *cull = std::getenv("CULL_ORT_EP");
    const char *v3 = std::getenv("V3_ORT_EP");
    std::string mode = cull && *cull ? cull : (v3 && *v3 ? v3 : "auto");
    mode = lowerCopy(trimCopy(mode));
    return mode == "dml" || mode == "cuda";
}

fs::path homePath() {
    const char *home = std::getenv("USERPROFILE");
    if (!home || !*home) home = std::getenv("HOME");
    if (!home || !*home) return {};
    return fs::path(home);
}

fs::path fetchedDir() {
    const std::string raw = envTrim("FRAMESPIK_WORKSPACE_DATA_DIR");
    if (!raw.empty()) return expandUser(raw) / "models";
#if defined(_WIN32)
    const std::string roaming = envTrim("APPDATA");
    fs::path root = roaming.empty() ? homePath() / "AppData" / "Roaming" / "framespik" : fs::path(roaming) / "framespik";
#elif defined(__APPLE__)
    fs::path root = homePath() / "Library" / "Application Support" / "framespik";
#else
    const std::string xdg = envTrim("XDG_CONFIG_HOME");
    fs::path root = xdg.empty() ? homePath() / ".config" / "framespik" : expandUser(xdg) / "framespik";
#endif
    return root / "django" / "models";
}

std::vector<fs::path> storeDirs() {
    std::vector<fs::path> dirs;
    const std::string overrideDir = envTrim("FPK_MODELS_DIR");
    if (!overrideDir.empty()) dirs.push_back(expandUser(overrideDir));
    const std::string django = envTrim("FPK_SCENE_MAP_DJANGO_ROOT");
    if (!django.empty()) {
        const fs::path root = expandUser(django);
        dirs.push_back(root / "ml_models");
        dirs.push_back(root / "utility" / "insightface_bundle" / "models");
    }
    dirs.push_back(fetchedDir());
    return dirs;
}

std::vector<fs::path> legacyDirs() {
    std::vector<fs::path> dirs;
    const std::string insight = envTrim("INSIGHTFACE_ROOT");
    if (!insight.empty()) dirs.push_back(expandUser(insight) / "models" / "buffalo_l");
    const std::string cull = envTrim("CULL_MODELS_DIR");
    if (!cull.empty()) dirs.push_back(expandUser(cull));
    const std::string django = envTrim("FPK_SCENE_MAP_DJANGO_ROOT");
    if (!django.empty()) {
        const fs::path root = expandUser(django);
        const fs::path dev[] = {root / "ml_models", root / "utility" / "insightface_bundle" / "models"};
        for (const fs::path &folder : dev) {
            dirs.push_back(folder / "buffalo_l");
            dirs.push_back(folder);
        }
    }
    const fs::path home = homePath();
    if (!home.empty()) dirs.push_back(home / ".insightface" / "models" / "buffalo_l");
    return dirs;
}

std::optional<fs::path> findModelFile() {
    constexpr std::uintmax_t kMin = 1000000;
    for (const fs::path &folder : storeDirs()) {
        const fs::path path = folder / "people-parts.fpkm";
        if (usable(path, kMin)) return path;
    }
    for (const fs::path &folder : storeDirs()) {
        const fs::path path = folder / "people-parts-256.onnx";
        if (usable(path, kMin)) return path;
    }
    for (const fs::path &folder : legacyDirs()) {
        const fs::path path = folder / "people-parts-256.onnx";
        if (usable(path, kMin)) return path;
    }
    return std::nullopt;
}

std::optional<std::vector<std::uint8_t>> acceptedPayload(const fs::path &path) {
    try {
        std::vector<std::uint8_t> payload = fpk::models::readModelBytes(path.string());
        if (fpk::img::sha256Hex(payload) != kPeopleSha) return std::nullopt;
        return payload;
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

std::vector<fs::path> candidatePaths() {
    std::vector<fs::path> paths;
    const std::string overridePath = envTrim("FPK_PEOPLE_MODEL");
    if (!overridePath.empty()) {
        const fs::path path = expandUser(overridePath);
        if (isFile(path)) paths.push_back(path);
    }
    const std::string &phone = peopleModelPath();
    if (!phone.empty() && isFile(phone)) paths.push_back(fs::path(phone));
    if (const auto found = findModelFile()) paths.push_back(*found);
    for (const fs::path &folder : storeDirs()) {
        const fs::path legacy = folder / "people-parts-256.onnx";
        if (isFile(legacy)) paths.push_back(legacy);
    }
    std::vector<fs::path> unique;
    std::vector<std::string> seen;
    for (const fs::path &path : paths) {
        const std::string key = path.generic_string();
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        unique.push_back(path);
    }
    return unique;
}

std::optional<fs::path> findCheckedModel() {
    for (const fs::path &path : candidatePaths()) {
        if (acceptedPayload(path)) return path;
    }
    return std::nullopt;
}

std::unique_ptr<fpk::models::OrtSession> openSession() {
    const auto path = findCheckedModel();
    if (!path) return nullptr;
    const auto payload = acceptedPayload(*path);
    if (!payload) return nullptr;
    try {
        return std::make_unique<fpk::models::OrtSession>(*payload);
    } catch (const std::exception &) {
        return nullptr;
    }
}

fpk::models::OrtSession *cachedSession() {
    if (gSession || gFailed) return gSession.get();
    std::lock_guard<std::mutex> lock(gLock);
    if (gSession || gFailed) return gSession.get();
    if (gpuAsked()) {
        const char *cull = std::getenv("CULL_ORT_EP");
        const char *v3 = std::getenv("V3_ORT_EP");
        const std::string mode = lowerCopy(trimCopy(cull && *cull ? cull : (v3 && *v3 ? v3 : "auto")));
        throw std::runtime_error("NOT-PORTED: scene_map._load pick_onnx_providers requested " + mode + "; OrtSession is CPU-only");
    }
    auto opened = openSession();
    if (!opened) {
        gFailed = true;
        return nullptr;
    }
    gSession = std::move(opened);
    return gSession.get();
}

cv::Mat softmaxOf(const fpk::models::Tensor &raw) {
    bool channelsFirst = false;
    int height = 0;
    int width = 0;
    const auto &shape = raw.shape;
    if (shape.size() == 4 && shape[0] == 1 && shape[1] == 6) {
        channelsFirst = true;
        height = static_cast<int>(shape[2]);
        width = static_cast<int>(shape[3]);
    } else if (shape.size() == 4 && shape[0] == 1 && shape[3] == 6) {
        height = static_cast<int>(shape[1]);
        width = static_cast<int>(shape[2]);
    } else if (shape.size() == 3 && shape[0] == 6) {
        channelsFirst = true;
        height = static_cast<int>(shape[1]);
        width = static_cast<int>(shape[2]);
    } else if (shape.size() == 3 && shape[2] == 6) {
        height = static_cast<int>(shape[0]);
        width = static_cast<int>(shape[1]);
    } else {
        throw std::runtime_error("NOT-PORTED: scene_map softmax output shape");
    }
    if (height < 1 || width < 1) throw std::runtime_error("NOT-PORTED: scene_map softmax output shape");
    const std::size_t plane = static_cast<std::size_t>(height) * static_cast<std::size_t>(width);
    if (raw.data.size() < plane * 6) throw std::runtime_error("NOT-PORTED: scene_map softmax output size");
    cv::Mat scores(height, width, CV_32FC(6));
    for (int y = 0; y < height; ++y) {
        auto *dst = scores.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            float values[6];
            for (int c = 0; c < 6; ++c) {
                std::size_t index;
                if (channelsFirst) index = static_cast<std::size_t>(c) * plane + static_cast<std::size_t>(y) * width + x;
                else index = (static_cast<std::size_t>(y) * width + x) * 6 + c;
                values[c] = raw.data[index];
            }
            float peak = values[0];
            for (int c = 1; c < 6; ++c)
                if (values[c] > peak) peak = values[c];
            float sum = -0.f;
            float exps[6];
            for (int c = 0; c < 6; ++c) {
                exps[c] = std::exp(values[c] - peak);
                sum += exps[c];
            }
            for (int c = 0; c < 6; ++c) dst[x * 6 + c] = exps[c] / sum;
        }
    }
    return scores;
}

cv::Mat infer(const cv::Mat &image, const std::vector<std::string> *providers) {
    if (image.dims != 2 || image.channels() != 3) throw std::runtime_error("scene_map image is not HxWx3");
    fpk::models::OrtSession *session = nullptr;
    std::unique_ptr<fpk::models::OrtSession> local;
    if (providers) {
        if (providers->size() != 1 || (*providers)[0] != "CPUExecutionProvider")
            throw std::runtime_error("NOT-PORTED: scene_map._load providers are not CPUExecutionProvider");
        local = openSession();
        session = local.get();
    } else {
        session = cachedSession();
    }
    if (!session) return {};
    cv::Mat small;
    cv::resize(image, small, cv::Size(kModelEdge, kModelEdge), 0, 0, cv::INTER_AREA);
    fpk::models::Tensor input;
    input.shape = {1, kModelEdge, kModelEdge, 3};
    input.data.resize(static_cast<std::size_t>(kModelEdge) * kModelEdge * 3);
    if (small.type() == CV_8UC3) {
        for (int y = 0; y < kModelEdge; ++y) {
            const auto *row = small.ptr<cv::Vec3b>(y);
            for (int x = 0; x < kModelEdge; ++x)
                for (int c = 0; c < 3; ++c)
                    input.data[(static_cast<std::size_t>(y) * kModelEdge + x) * 3 + c] =
                        (static_cast<float>(row[x][c]) - 127.5f) / 127.5f;
        }
    } else if (small.type() == CV_32FC3) {
        for (int y = 0; y < kModelEdge; ++y) {
            const auto *row = small.ptr<cv::Vec3f>(y);
            for (int x = 0; x < kModelEdge; ++x)
                for (int c = 0; c < 3; ++c)
                    input.data[(static_cast<std::size_t>(y) * kModelEdge + x) * 3 + c] = (row[x][c] - 127.5f) / 127.5f;
        }
    } else {
        cv::Mat converted;
        small.convertTo(converted, CV_32F);
        for (int y = 0; y < kModelEdge; ++y) {
            const auto *row = converted.ptr<float>(y);
            for (int x = 0; x < kModelEdge; ++x)
                for (int c = 0; c < converted.channels(); ++c)
                    input.data[(static_cast<std::size_t>(y) * kModelEdge + x) * 3 + c] =
                        (row[x * converted.channels() + c] - 127.5f) / 127.5f;
        }
    }
    try {
        const auto outputs = session->run(input);
        if (outputs.empty()) return {};
        return softmaxOf(outputs[0]);
    } catch (const std::runtime_error &error) {
        const std::string text = error.what();
        if (text.rfind("NOT-PORTED:", 0) == 0) throw;
        return {};
    } catch (const std::exception &) {
        return {};
    }
}

cv::Mat uint8Image(const cv::Mat &rgb) {
    if (rgb.type() == CV_8UC3) return continuous(rgb);
    cv::Mat out(rgb.rows, rgb.cols, CV_8UC3);
    if (rgb.type() == CV_32FC3) {
        for (int y = 0; y < rgb.rows; ++y) {
            const auto *src = rgb.ptr<cv::Vec3f>(y);
            auto *dst = out.ptr<cv::Vec3b>(y);
            for (int x = 0; x < rgb.cols; ++x)
                for (int c = 0; c < 3; ++c) {
                    float value = src[x][c];
                    if (value < f32(0.0)) value = f32(0.0);
                    if (value > f32(1.0)) value = f32(1.0);
                    dst[x][c] = static_cast<std::uint8_t>(value * f32(255.0));
                }
        }
        return out;
    }
    if (rgb.type() == CV_64FC3) {
        for (int y = 0; y < rgb.rows; ++y) {
            const auto *src = rgb.ptr<cv::Vec3d>(y);
            auto *dst = out.ptr<cv::Vec3b>(y);
            for (int x = 0; x < rgb.cols; ++x)
                for (int c = 0; c < 3; ++c) {
                    double value = src[x][c];
                    if (value < 0.0) value = 0.0;
                    if (value > 1.0) value = 1.0;
                    dst[x][c] = static_cast<std::uint8_t>(value * 255.0);
                }
        }
        return out;
    }
    throw std::runtime_error("scene_map image dtype");
}

struct Fitted {
    cv::Mat image;
    std::vector<FaceBox> faces;
};

Fitted fit(const cv::Mat &rgb, const std::vector<cv::Rect> *faces) {
    Fitted fitted;
    fitted.image = uint8Image(rgb);
    const int height = fitted.image.rows;
    const int width = fitted.image.cols;
    const int longest = std::max(height, width);
    std::vector<cv::Rect> source;
    if (faces) source = *faces;
    if (longest <= kMapEdge) {
        for (const cv::Rect &rect : source) fitted.faces.push_back(FaceBox{static_cast<double>(rect.x), static_cast<double>(rect.y),
                                                                            static_cast<double>(rect.width), static_cast<double>(rect.height)});
        return fitted;
    }
    const double scale = static_cast<double>(kMapEdge) / static_cast<double>(longest);
    const int newW = std::max(1, truncInt(static_cast<double>(width) * scale));
    const int newH = std::max(1, truncInt(static_cast<double>(height) * scale));
    cv::Mat scaled;
    cv::resize(fitted.image, scaled, cv::Size(newW, newH), 0, 0, cv::INTER_AREA);
    fitted.image = scaled;
    for (const cv::Rect &rect : source) {
        fitted.faces.push_back(FaceBox{static_cast<double>(truncInt(static_cast<double>(rect.x) * scale)),
                                        static_cast<double>(truncInt(static_cast<double>(rect.y) * scale)),
                                        static_cast<double>(std::max(1, truncInt(static_cast<double>(rect.width) * scale))),
                                        static_cast<double>(std::max(1, truncInt(static_cast<double>(rect.height) * scale)))});
    }
    return fitted;
}

cv::Mat linearOf(const cv::Mat &image) {
    cv::Mat linear(image.rows, image.cols, CV_32FC3);
    for (int y = 0; y < image.rows; ++y) {
        const auto *src = image.ptr<cv::Vec3b>(y);
        auto *dst = linear.ptr<cv::Vec3f>(y);
        for (int x = 0; x < image.cols; ++x)
            for (int c = 0; c < 3; ++c) dst[x][c] = static_cast<float>(src[x][c]) / f32(255.0);
    }
    return linear;
}

std::optional<MainBox> mainBoxOf(const cv::Mat &person) {
    bool any = false;
    int minX = 0, minY = 0, maxX = 0, maxY = 0;
    for (int y = 0; y < person.rows; ++y) {
        const auto *row = person.ptr<std::uint8_t>(y);
        for (int x = 0; x < person.cols; ++x) {
            if (!row[x]) continue;
            if (!any) {
                minX = maxX = x;
                minY = maxY = y;
                any = true;
            } else {
                minX = std::min(minX, x);
                minY = std::min(minY, y);
                maxX = std::max(maxX, x);
                maxY = std::max(maxY, y);
            }
        }
    }
    if (!any) return std::nullopt;
    MainBox box;
    box.left = pyR(static_cast<double>(minX) / static_cast<double>(person.cols), 4);
    box.top = pyR(static_cast<double>(minY) / static_cast<double>(person.rows), 4);
    box.right = pyR(static_cast<double>(maxX + 1) / static_cast<double>(person.cols), 4);
    box.bottom = pyR(static_cast<double>(maxY + 1) / static_cast<double>(person.rows), 4);
    box.feather = 70;
    return box;
}

const char *sourceOf(const std::string &name) {
    if (name == "person" || name == "skin" || name == "hair" || name == "clothes") return "model";
    if (name == "sky" || name == "foliage" || name == "lights" || name == "other") return "colour";
    return "none";
}

SceneMap build(const cv::Mat &image, const std::vector<FaceBox> &faces, const std::string *path, const std::vector<std::string> *providers) {
    const int height = image.rows;
    const int width = image.cols;
    cv::Mat probabilities = infer(image, providers);
    std::vector<Decision> decisions;
    cv::Mat personProb, hair, skin, clothes;
    if (probabilities.empty()) {
        personProb = zerosF32(kModelEdge, kModelEdge);
        hair = zerosF32(kModelEdge, kModelEdge);
        skin = zerosF32(kModelEdge, kModelEdge);
        clothes = zerosF32(kModelEdge, kModelEdge);
    } else {
        auto accepted = accept(probabilities, faces, width, height);
        decisions = std::move(accepted.second);
        const cv::Mat &keep = accepted.first;
        personProb = zerosF32(probabilities.rows, probabilities.cols);
        hair = zerosF32(probabilities.rows, probabilities.cols);
        skin = zerosF32(probabilities.rows, probabilities.cols);
        clothes = zerosF32(probabilities.rows, probabilities.cols);
        for (int y = 0; y < probabilities.rows; ++y) {
            const auto *src = probabilities.ptr<float>(y);
            const auto *bit = keep.ptr<std::uint8_t>(y);
            auto *personRow = personProb.ptr<float>(y);
            auto *hairRow = hair.ptr<float>(y);
            auto *skinRow = skin.ptr<float>(y);
            auto *clothesRow = clothes.ptr<float>(y);
            for (int x = 0; x < probabilities.cols; ++x) {
                const float gate = bit[x] ? 1.f : 0.f;
                const float *pixel = src + x * 6;
                personRow[x] = (f32(1.0) - pixel[0]) * gate;
                hairRow[x] = pixel[1] * gate;
                skinRow[x] = (pixel[2] + pixel[3]) * gate;
                clothesRow[x] = pixel[4] * gate;
            }
        }
    }
    cv::Mat person = up(personProb, width, height);
    cv::Mat skinMask = up(skin, width, height);
    cv::Mat hairMask = up(hair, width, height);
    cv::Mat clothesMask = up(clothes, width, height);
    cv::Mat personHard = thresholdF32(person, f32(0.45));
    cv::Mat linear = linearOf(image);
    cv::Mat lab;
    cv::cvtColor(linear, lab, cv::COLOR_RGB2Lab);
    std::vector<cv::Mat> labChannels;
    cv::split(lab, labChannels);
    const std::optional<double> ev = path ? exposureValue(*path) : std::nullopt;
    cv::Mat sky = skyMask(labChannels[0], labChannels[1], labChannels[2], personHard, ev);
    cv::Mat foliage = foliageMask(labChannels[0], labChannels[1], labChannels[2], personHard);
    cv::Mat lights = lightsMask(labChannels[0], labChannels[1], labChannels[2], sky);
    sky = and01(sky, invert01(lights));
    cv::Mat covered = or01(or01(personHard, sky), or01(foliage, lights));
    cv::Mat other = invert01(covered);
    std::map<std::string, cv::Mat> masks;
    masks.emplace("person", person);
    masks.emplace("skin", skinMask);
    masks.emplace("hair", hairMask);
    masks.emplace("clothes", clothesMask);
    masks.emplace("sky", f32From01(sky));
    masks.emplace("foliage", f32From01(foliage));
    masks.emplace("water", zerosF32(height, width));
    masks.emplace("built", zerosF32(height, width));
    masks.emplace("ground", zerosF32(height, width));
    masks.emplace("other", f32From01(other));
    masks.emplace("lights", f32From01(lights));
    const bool skinOn = anyU8(thresholdF32(skinMask, f32(0.45)));
    const bool hairOn = anyU8(thresholdF32(hairMask, f32(0.45)));
    const bool clothesOn = anyU8(thresholdF32(clothesMask, f32(0.45)));
    const bool skyOn = anyU8(sky);
    const bool foliageOn = anyU8(foliage);
    const bool lightsOn = anyU8(lights);
    const bool otherOn = anyU8(other);
    const bool personOn = anyU8(personHard);
    std::map<std::string, double> confidence;
    confidence["person"] = personOn ? meanWhere(person, personHard) : 0.0;
    confidence["skin"] = skinOn ? meanWhere(skinMask, thresholdF32(skinMask, f32(0.45))) : 0.0;
    confidence["hair"] = hairOn ? meanWhere(hairMask, thresholdF32(hairMask, f32(0.45))) : 0.0;
    confidence["clothes"] = clothesOn ? meanWhere(clothesMask, thresholdF32(clothesMask, f32(0.45))) : 0.0;
    confidence["sky"] = ev && skyOn ? 0.7 : (skyOn ? 0.45 : 0.0);
    confidence["foliage"] = foliageOn ? 0.6 : 0.0;
    confidence["lights"] = lightsOn ? 0.5 : 0.0;
    confidence["other"] = otherOn ? 1.0 : 0.0;
    SceneMap map;
    map.masks = masks;
    map.ev = ev;
    map.decisions = std::move(decisions);
    map.mainBox = mainBoxOf(personHard);
    for (const char *name : kRegionNames) {
        const bool soft = std::string(name) == "person" || std::string(name) == "skin" || std::string(name) == "hair" ||
                          std::string(name) == "clothes";
        cv::Mat hard = thresholdF32(masks[name], f32(soft ? 0.45 : 0.5));
        const bool on = anyU8(hard);
        const char *source = sourceOf(name);
        const std::string used = on && std::string(source) != "none" ? source : "none";
        const double conf = on ? confidence[name] : 0.0;
        map.regions.emplace_back(name, regionOf(linear, lab, hard, used, conf));
    }
    const Region *skinRegion = nullptr;
    for (const auto &item : map.regions)
        if (item.first == "skin") skinRegion = &item.second;
    auto palette = paletteOf(lab, masks, skinRegion);
    map.palette = std::move(palette.first);
    map.skinHue = palette.second;
    return map;
}

PyJson objectOf(std::vector<std::pair<std::string, PyJson>> entries) { return pyObj(std::move(entries)); }

PyJson regionJson(const Region &region) {
    std::vector<std::pair<std::string, PyJson>> fields;
    fields.emplace_back("share", pyFloat(pyR(region.share, 4)));
    fields.emplace_back("lightness", pyFloat(pyR(region.lightness, 2)));
    fields.emplace_back("spread", pyFloat(pyR(region.spread, 2)));
    fields.emplace_back("a", pyFloat(pyR(region.a, 2)));
    fields.emplace_back("b", pyFloat(pyR(region.b, 2)));
    fields.emplace_back("hue", pyFloat(pyR(region.hue, 1)));
    fields.emplace_back("clippedWhite", pyFloat(pyR(region.clippedWhite, 4)));
    fields.emplace_back("crushedBlack", pyFloat(pyR(region.crushedBlack, 4)));
    fields.emplace_back("source", pyStr(region.source));
    fields.emplace_back("confidence", pyFloat(pyR(region.confidence, 3)));
    return objectOf(std::move(fields));
}

PyJson swatchJson(const Swatch &swatch) {
    std::vector<std::pair<std::string, PyJson>> fields;
    fields.emplace_back("lightness", pyFloat(pyR(swatch.lightness, 2)));
    fields.emplace_back("a", pyFloat(pyR(swatch.a, 2)));
    fields.emplace_back("b", pyFloat(pyR(swatch.b, 2)));
    fields.emplace_back("share", pyFloat(pyR(swatch.share, 4)));
    fields.emplace_back("region", pyStr(swatch.region));
    fields.emplace_back("relation", pyStr(swatch.relation));
    return objectOf(std::move(fields));
}

PyJson decisionJson(const Decision &row) {
    std::vector<std::pair<std::string, PyJson>> fields;
    fields.emplace_back("kept", pyBool(row.kept));
    fields.emplace_back("reason", pyStr(row.reason));
    fields.emplace_back("share", pyFloat(row.share));
    fields.emplace_back("sure", pyFloat(row.sure));
    fields.emplace_back("clothes", pyFloat(row.clothes));
    fields.emplace_back("other", pyFloat(row.other));
    fields.emplace_back("face", pyBool(row.face));
    return objectOf(std::move(fields));
}

PyJson harmonyJson(const SceneMap &map) {
    if (map.harmonyFromCache) return map.harmonyCache;
    std::vector<PyJson> neighbours, complementary, clash;
    for (const Swatch &swatch : map.palette) {
        PyJson row = swatchJson(swatch);
        if (swatch.relation == "neighbour") neighbours.push_back(std::move(row));
        else if (swatch.relation == "complementary") complementary.push_back(std::move(row));
        else if (swatch.relation == "clash") clash.push_back(std::move(row));
    }
    std::vector<std::pair<std::string, PyJson>> fields;
    fields.emplace_back("skinHue", pyFloat(pyR(map.skinHue, 1)));
    fields.emplace_back("neighbours", pyArr(std::move(neighbours)));
    fields.emplace_back("complementary", pyArr(std::move(complementary)));
    fields.emplace_back("clash", pyArr(std::move(clash)));
    return objectOf(std::move(fields));
}

PyJson fromParsed(const fpk::editjson::Json &node) {
    using Type = fpk::editjson::Json::Type;
    switch (node.type) {
    case Type::Null:
        return pyNull();
    case Type::Bool:
        return pyBool(node.b);
    case Type::Number:
        return pyFloat(node.n);
    case Type::String:
        return pyStr(node.s);
    case Type::Array: {
        std::vector<PyJson> items;
        for (const auto &item : node.a) items.push_back(fromParsed(item));
        return pyArr(std::move(items));
    }
    case Type::Object: {
        std::vector<std::pair<std::string, PyJson>> entries;
        for (const auto &item : node.o) entries.emplace_back(item.first, fromParsed(item.second));
        return pyObj(std::move(entries));
    }
    }
    return pyNull();
}

const fpk::editjson::Json *field(const fpk::editjson::Json &object, const char *key) {
    if (object.type != fpk::editjson::Json::Type::Object) return nullptr;
    for (const auto &item : object.o)
        if (item.first == key) return &item.second;
    return nullptr;
}

double fieldNumber(const fpk::editjson::Json &object, const char *key, double fallback) {
    const fpk::editjson::Json *value = field(object, key);
    if (!value || value->type != fpk::editjson::Json::Type::Number) return fallback;
    return value->n;
}

std::string fieldString(const fpk::editjson::Json &object, const char *key, const std::string &fallback) {
    const fpk::editjson::Json *value = field(object, key);
    if (!value || value->type != fpk::editjson::Json::Type::String) return fallback;
    return value->s;
}

bool cachePair(const fs::path &path, const fs::path &eventDir, std::string &jsonPath, std::string &pngPath) {
    std::uint64_t size = 0;
    std::uint64_t mtime = 0;
    if (!statNs(path, size, mtime)) return false;
    std::string safe = path.filename().string();
    for (char &ch : safe)
        if (ch == ' ') ch = '_';
    const fs::path stem = eventDir / "scene-map" / (safe + "-" + std::to_string(size) + "-" + std::to_string(mtime));
    jsonPath = stem.string() + ".json";
    pngPath = stem.string() + ".png";
    return true;
}

std::optional<SceneMap> loadCache(const std::string *path, const std::string *eventDir) {
    if (!path || !eventDir) return std::nullopt;
    try {
        std::string jsonPath, pngPath;
        if (!cachePair(*path, *eventDir, jsonPath, pngPath)) return std::nullopt;
        std::ifstream in(jsonPath, std::ios::binary);
        if (!in) return std::nullopt;
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const fpk::editjson::Json payload = fpk::editjson::parseJson(text);
        cv::Mat stack = cv::imread(pngPath, cv::IMREAD_GRAYSCALE);
        if (stack.empty()) return std::nullopt;
        constexpr int kNames = 8;
        const int height = stack.rows / kNames;
        if (height < 1 || stack.rows != height * kNames) return std::nullopt;
        const int width = stack.cols;
        SceneMap map;
        for (int index = 0; index < kNames; ++index) {
            cv::Mat strip = stack.rowRange(index * height, (index + 1) * height);
            cv::Mat mask(height, width, CV_32F);
            for (int y = 0; y < height; ++y) {
                const auto *src = strip.ptr<std::uint8_t>(y);
                auto *dst = mask.ptr<float>(y);
                for (int x = 0; x < width; ++x) dst[x] = static_cast<float>(src[x]) / 255.f;
            }
            map.masks.emplace(kCacheNames[index], mask);
        }
        for (const char *name : {"water", "built", "ground"}) map.masks.emplace(name, zerosF32(height, width));
        const fpk::editjson::Json *regions = field(payload, "regions");
        if (regions) {
            if (regions->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("scene_map cache regions");
            for (const auto &item : regions->o) {
                if (item.second.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("scene_map cache region");
                Region region;
                region.share = fieldNumber(item.second, "share", 0.0);
                region.lightness = fieldNumber(item.second, "lightness", 0.0);
                region.spread = fieldNumber(item.second, "spread", 0.0);
                region.a = fieldNumber(item.second, "a", 0.0);
                region.b = fieldNumber(item.second, "b", 0.0);
                region.hue = fieldNumber(item.second, "hue", 0.0);
                region.clippedWhite = fieldNumber(item.second, "clippedWhite", 0.0);
                region.crushedBlack = fieldNumber(item.second, "crushedBlack", 0.0);
                region.source = fieldString(item.second, "source", "none");
                region.confidence = fieldNumber(item.second, "confidence", 0.0);
                map.regions.emplace_back(item.first, region);
            }
        }
        const fpk::editjson::Json *palette = field(payload, "palette");
        if (palette) {
            if (palette->type != fpk::editjson::Json::Type::Array) throw std::runtime_error("scene_map cache palette");
            for (const auto &row : palette->a) {
                if (row.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("scene_map cache swatch");
                Swatch swatch;
                swatch.lightness = fieldNumber(row, "lightness", 0.0);
                swatch.a = fieldNumber(row, "a", 0.0);
                swatch.b = fieldNumber(row, "b", 0.0);
                swatch.share = fieldNumber(row, "share", 0.0);
                swatch.region = fieldString(row, "region", "");
                swatch.relation = fieldString(row, "relation", "");
                map.palette.push_back(swatch);
            }
        }
        const fpk::editjson::Json *harmony = field(payload, "harmony");
        map.harmonyFromCache = true;
        map.harmonyCache = harmony ? fromParsed(*harmony) : pyObj(std::vector<std::pair<std::string, PyJson>>{});
        const fpk::editjson::Json *box = field(payload, "mainBox");
        if (box && box->type == fpk::editjson::Json::Type::Null) {
            map.mainBox = std::nullopt;
        } else if (box) {
            if (box->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("scene_map cache mainBox");
            MainBox main;
            main.left = fieldNumber(*box, "left", 0.0);
            main.top = fieldNumber(*box, "top", 0.0);
            main.right = fieldNumber(*box, "right", 0.0);
            main.bottom = fieldNumber(*box, "bottom", 0.0);
            main.feather = static_cast<int>(fieldNumber(*box, "feather", 70.0));
            map.mainBox = main;
        }
        const fpk::editjson::Json *ev = field(payload, "ev");
        if (ev && ev->type == fpk::editjson::Json::Type::Number) map.ev = ev->n;
        const fpk::editjson::Json *decisions = field(payload, "decisions");
        if (decisions) {
            if (decisions->type != fpk::editjson::Json::Type::Array) throw std::runtime_error("scene_map cache decisions");
            for (const auto &row : decisions->a) {
                if (row.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("scene_map cache decision");
                Decision decision;
                const fpk::editjson::Json *kept = field(row, "kept");
                decision.kept = kept && kept->type == fpk::editjson::Json::Type::Bool && kept->b;
                decision.reason = fieldString(row, "reason", "");
                decision.share = fieldNumber(row, "share", 0.0);
                decision.sure = fieldNumber(row, "sure", 0.0);
                decision.clothes = fieldNumber(row, "clothes", 0.0);
                decision.other = fieldNumber(row, "other", 0.0);
                const fpk::editjson::Json *face = field(row, "face");
                decision.face = face && face->type == fpk::editjson::Json::Type::Bool && face->b;
                map.decisions.push_back(decision);
            }
        }
        return map;
    } catch (const std::runtime_error &error) {
        const std::string text = error.what();
        if (text.rfind("scene_map cache", 0) == 0) throw;
        return std::nullopt;
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void saveCache(const SceneMap &found, const std::string *path, const std::string *eventDir) {
    if (!path || !eventDir) return;
    try {
        std::string jsonPath, pngPath;
        if (!cachePair(*path, *eventDir, jsonPath, pngPath)) return;
        std::error_code ec;
        fs::create_directories(fs::path(jsonPath).parent_path(), ec);
        if (ec) return;
        std::vector<cv::Mat> strips;
        for (const char *name : kCacheNames) {
            const auto foundMask = found.masks.find(name);
            if (foundMask == found.masks.end()) return;
            const cv::Mat &mask = foundMask->second;
            cv::Mat strip(mask.rows, mask.cols, CV_8U);
            for (int y = 0; y < mask.rows; ++y) {
                const auto *src = mask.ptr<float>(y);
                auto *dst = strip.ptr<std::uint8_t>(y);
                for (int x = 0; x < mask.cols; ++x) {
                    float value = src[x] * 255.f;
                    if (value < 0.f) value = 0.f;
                    if (value > 255.f) value = 255.f;
                    dst[x] = static_cast<std::uint8_t>(value);
                }
            }
            strips.push_back(strip);
        }
        cv::Mat stack;
        cv::vconcat(strips, stack);
        try {
            cv::imwrite(pngPath, stack);
        } catch (const cv::Exception &) {
        }
        const std::string temp = jsonPath + ".tmp";
        {
            std::ofstream out(temp, std::ios::binary);
            if (!out) return;
            out << found.asDict();
            if (!out) return;
        }
        fs::rename(temp, jsonPath, ec);
        if (ec) {
            fs::remove(jsonPath, ec);
            fs::rename(temp, jsonPath, ec);
            if (ec) fs::remove(temp, ec);
        }
    } catch (const std::exception &) {
    }
}

}  // namespace

std::string SceneMap::asDict() const {
    std::vector<std::pair<std::string, PyJson>> regions;
    for (const auto &item : this->regions) regions.emplace_back(item.first, regionJson(item.second));
    std::vector<PyJson> palette;
    for (const Swatch &swatch : this->palette) palette.push_back(swatchJson(swatch));
    PyJson box = pyNull();
    if (mainBox) {
        std::vector<std::pair<std::string, PyJson>> fields;
        fields.emplace_back("left", pyFloat(mainBox->left));
        fields.emplace_back("top", pyFloat(mainBox->top));
        fields.emplace_back("right", pyFloat(mainBox->right));
        fields.emplace_back("bottom", pyFloat(mainBox->bottom));
        fields.emplace_back("feather", pyInt(static_cast<std::int64_t>(mainBox->feather)));
        box = pyObj(std::move(fields));
    }
    std::vector<PyJson> decisions;
    for (const Decision &row : this->decisions) decisions.push_back(decisionJson(row));
    std::vector<std::pair<std::string, PyJson>> fields;
    fields.emplace_back("regions", pyObj(std::move(regions)));
    fields.emplace_back("palette", pyArr(std::move(palette)));
    fields.emplace_back("harmony", harmonyJson(*this));
    fields.emplace_back("mainBox", std::move(box));
    fields.emplace_back("ev", this->ev ? pyFloat(pyR(*this->ev, 2)) : pyNull());
    fields.emplace_back("decisions", pyArr(std::move(decisions)));
    return dumps(pyObj(std::move(fields)));
}

std::string decisionsJson(const std::vector<Decision> &rows) {
    std::vector<PyJson> items;
    for (const Decision &row : rows) items.push_back(decisionJson(row));
    return dumps(pyArr(std::move(items)));
}

std::pair<cv::Mat, std::vector<Decision>> accept(const cv::Mat &probabilities, const std::vector<FaceBox> &faces, int width, int height) {
    if (probabilities.channels() != 6 || probabilities.depth() != CV_32F) throw std::runtime_error("scene_map accept probabilities");
    cv::Mat label(probabilities.rows, probabilities.cols, CV_8U);
    cv::Mat person(probabilities.rows, probabilities.cols, CV_8U);
    cv::Mat sureMap(probabilities.rows, probabilities.cols, CV_32F);
    for (int y = 0; y < probabilities.rows; ++y) {
        const auto *src = probabilities.ptr<float>(y);
        auto *lab = label.ptr<std::uint8_t>(y);
        auto *who = person.ptr<std::uint8_t>(y);
        auto *sure = sureMap.ptr<float>(y);
        for (int x = 0; x < probabilities.cols; ++x) {
            const float *pixel = src + static_cast<std::ptrdiff_t>(x) * 6;
            int best = 0;
            float peak = pixel[0];
            for (int c = 1; c < 6; ++c)
                if (pixel[c] > peak) {
                    peak = pixel[c];
                    best = c;
                }
            lab[x] = static_cast<std::uint8_t>(best);
            who[x] = best != 0 ? 1 : 0;
            sure[x] = f32(1.0) - pixel[0];
        }
    }
    cv::Mat labels, stats, centroids;
    const int count = cv::connectedComponentsWithStats(person, labels, stats, centroids, 8, CV_32S);
    const double scaleX = static_cast<double>(kModelEdge) / static_cast<double>(std::max(width, 1));
    const double scaleY = static_cast<double>(kModelEdge) / static_cast<double>(std::max(height, 1));
    std::vector<FaceBox> scaled;
    for (const FaceBox &box : faces)
        scaled.push_back(FaceBox{box.x * scaleX, box.y * scaleY, box.w * scaleX, box.h * scaleY});
    std::vector<Piece> pieces;
    for (int index = 1; index < count; ++index) {
        const int area = stats.at<int>(index, cv::CC_STAT_AREA);
        if (area < 12) continue;
        cv::Mat mask = zerosU8(labels.rows, labels.cols);
        std::vector<float> sureValues;
        int partCount = 0;
        int clothesCount = 0;
        int otherCount = 0;
        int faceCount = 0;
        int hairCount = 0;
        for (int y = 0; y < labels.rows; ++y) {
            const auto *ids = labels.ptr<int>(y);
            const auto *labs = label.ptr<std::uint8_t>(y);
            const auto *sure = sureMap.ptr<float>(y);
            auto *bit = mask.ptr<std::uint8_t>(y);
            for (int x = 0; x < labels.cols; ++x) {
                if (ids[x] != index) continue;
                bit[x] = 1;
                sureValues.push_back(sure[x]);
                ++partCount;
                clothesCount += labs[x] == 4 ? 1 : 0;
                otherCount += labs[x] == 5 ? 1 : 0;
                faceCount += labs[x] == 3 ? 1 : 0;
                hairCount += labs[x] == 1 ? 1 : 0;
            }
        }
        const double parts = static_cast<double>(std::max(1, partCount));
        Piece piece;
        piece.mask = mask;
        piece.share = static_cast<double>(area) / static_cast<double>(kModelEdge * kModelEdge);
        piece.sure = static_cast<double>(fpk::npy::meanF32(sureValues));
        piece.clothes = static_cast<double>(clothesCount) / parts;
        piece.other = static_cast<double>(otherCount) / parts;
        piece.faceSkin = static_cast<double>(faceCount) / parts;
        piece.hair = static_cast<double>(hairCount) / parts;
        piece.face = holdsFace(mask, scaled);
        pieces.push_back(std::move(piece));
    }
    bool anyFace = false;
    for (const Piece &piece : pieces)
        if (piece.face) anyFace = true;
    if (anyFace) {
        cv::Mat near = zerosU8(labels.rows, labels.cols);
        for (const Piece &piece : pieces)
            if (piece.face)
                for (int y = 0; y < piece.mask.rows; ++y) {
                    const auto *src = piece.mask.ptr<std::uint8_t>(y);
                    auto *dst = near.ptr<std::uint8_t>(y);
                    for (int x = 0; x < piece.mask.cols; ++x)
                        if (src[x]) dst[x] = 1;
                }
        const int radius = std::max(3, truncInt(static_cast<double>(kModelEdge) * 0.08));
        cv::dilate(near, near, cv::Mat::ones(radius, radius, CV_8U));
        for (Piece &piece : pieces) {
            bool beside = false;
            for (int y = 0; y < piece.mask.rows && !beside; ++y) {
                const auto *bit = piece.mask.ptr<std::uint8_t>(y);
                const auto *touch = near.ptr<std::uint8_t>(y);
                for (int x = 0; x < piece.mask.cols; ++x)
                    if (bit[x] && touch[x]) beside = true;
            }
            piece.kept = piece.face || beside;
            if (piece.face) piece.reason = "face";
            else if (piece.kept) piece.reason = "beside a face";
            else piece.reason = "no face in this region";
        }
    } else {
        for (Piece &piece : pieces) {
            const bool clothesOk = piece.sure >= kSure && piece.share >= kMinShare && piece.clothes >= kMinClothes && piece.other < kMaxOther;
            const bool closeOk = piece.sure >= kSure && piece.other < kMaxOther && piece.share >= kCloseShare &&
                                 (piece.faceSkin + piece.hair) >= kCloseFace;
            piece.kept = clothesOk || closeOk;
            if (clothesOk) piece.reason = "no face, parts hold";
            else if (closeOk) piece.reason = "no face, close-up";
            else piece.reason = "no face, parts do not hold";
        }
    }
    cv::Mat accepted = zerosU8(labels.rows, labels.cols);
    std::vector<Decision> rows;
    for (const Piece &piece : pieces) {
        if (piece.kept) {
            for (int y = 0; y < piece.mask.rows; ++y) {
                const auto *src = piece.mask.ptr<std::uint8_t>(y);
                auto *dst = accepted.ptr<std::uint8_t>(y);
                for (int x = 0; x < piece.mask.cols; ++x)
                    if (src[x]) dst[x] = 1;
            }
        }
        if (piece.kept || piece.share >= 0.002) {
            Decision row;
            row.kept = piece.kept;
            row.reason = piece.reason;
            row.share = pyR(piece.share, 4);
            row.sure = pyR(piece.sure, 3);
            row.clothes = pyR(piece.clothes, 3);
            row.other = pyR(piece.other, 3);
            row.face = piece.face;
            rows.push_back(row);
        }
    }
    return {accepted, rows};
}

void remember(const cv::Mat &rgb, const std::map<std::string, cv::Mat> &masks) {
    Memory row;
    row.stamp = stampOf(rgb);
    for (const char *name : kCacheNames) {
        const auto found = masks.find(name);
        if (found != masks.end()) row.masks.emplace(name, asF32(found->second));
    }
    std::vector<Memory> next;
    next.push_back(std::move(row));
    int extra = 0;
    for (auto &saved : gRemembered) {
        if (saved.stamp == next.front().stamp) continue;
        if (extra >= kRemembered - 1) break;
        next.push_back(std::move(saved));
        ++extra;
    }
    gRemembered = std::move(next);
}

cv::Mat recall(const cv::Mat &rgb, const std::string &name) {
    if (rgb.dims != 2 || rgb.rows < 1 || rgb.cols < 1) return {};
    const std::vector<std::uint8_t> stamp = stampOf(rgb);
    const std::map<std::string, cv::Mat> *found = nullptr;
    int nearest = 24;
    for (const Memory &saved : gRemembered) {
        if (!saved.masks.count(name)) continue;
        if (saved.stamp == stamp) {
            found = &saved.masks;
            break;
        }
        if (saved.stamp.size() != stamp.size()) throw std::runtime_error("scene_map stamp length");
        int distance = 0;
        for (std::size_t i = 0; i < stamp.size(); ++i) distance += saved.stamp[i] != stamp[i] ? 1 : 0;
        if (distance < nearest) {
            nearest = distance;
            found = &saved.masks;
        }
    }
    if (!found) return {};
    const int height = rgb.rows;
    const int width = rgb.cols;
    const cv::Mat *skin = nullptr;
    if (name != "skin") {
        const auto skinIt = found->find("skin");
        if (skinIt != found->end()) skin = &skinIt->second;
    }
    const std::string key = maskKey(found->at(name), skin, name, height, width);
    for (const ResizeEntry &entry : gResized)
        if (entry.key == key) return entry.mat.clone();
    cv::Mat presented = present(found->at(name), height, width, skin);
    gResized.push_back(ResizeEntry{key, presented});
    if (static_cast<int>(gResized.size()) > kResizedCap) gResized.erase(gResized.begin());
    return presented.clone();
}

cv::Mat sceneRecall(const cv::Mat &rgb, const std::string &name) { return recall(rgb, name); }

std::optional<double> exposureValue(const std::string &path) {
    fpk::img::ExifFields exif;
    try {
        exif = fpk::img::readExif(path);
    } catch (const std::exception &) {
        return std::nullopt;
    }
    if (!exif.fNumber || !exif.exposureTime || !exif.iso) return std::nullopt;
    const double aperture = *exif.fNumber;
    const double shutter = *exif.exposureTime;
    const double iso = *exif.iso;
    if (aperture == 0.0 || shutter <= 0.0 || iso <= 0.0) return std::nullopt;
    return std::log2((aperture * aperture) / shutter) - std::log2(iso / 100.0);
}

SceneMap read(const cv::Mat &rgb, const std::vector<cv::Rect> *faces, const std::string *path, const std::string *eventDir,
              const std::vector<std::string> *providers) {
    if (rgb.dims != 2 || rgb.channels() != 3) throw std::runtime_error("scene_map image is not HxWx3");
    if (auto cached = loadCache(path, eventDir)) {
        remember(rgb, cached->masks);
        return *cached;
    }
    Fitted fitted = fit(rgb, faces);
    SceneMap found = build(fitted.image, fitted.faces, path, providers);
    remember(fitted.image, found.masks);
    saveCache(found, path, eventDir);
    return found;
}

cv::Mat personMatte(const cv::Mat &rgb8, const std::vector<cv::Rect2d> *faces) {
    if (rgb8.dims != 2 || rgb8.channels() != 3 || rgb8.rows < 1 || rgb8.cols < 1)
        throw std::runtime_error("scene_map::person_matte");
    cv::Mat probabilities;
    try {
        probabilities = infer(rgb8, nullptr);
    } catch (const std::runtime_error &error) {
        const std::string text = error.what();
        if (text.rfind("NOT-PORTED:", 0) == 0) throw;
        throw std::runtime_error("scene_map::person_matte");
    }
    if (probabilities.empty()) throw std::runtime_error("scene_map::person_matte");
    std::vector<FaceBox> boxes;
    if (faces && !faces->empty()) {
        const int width = rgb8.cols;
        const int height = rgb8.rows;
        for (const cv::Rect2d &face : *faces) {
            boxes.push_back(FaceBox{static_cast<double>(truncInt(face.x * static_cast<double>(width))),
                                     static_cast<double>(truncInt(face.y * static_cast<double>(height))),
                                     static_cast<double>(std::max(1, truncInt(face.width * static_cast<double>(width)))),
                                     static_cast<double>(std::max(1, truncInt(face.height * static_cast<double>(height))))});
        }
    }
    auto accepted = accept(probabilities, boxes, kModelEdge, kModelEdge);
    if (!anyU8(accepted.first)) return zerosF32(rgb8.rows, rgb8.cols);
    cv::Mat person(probabilities.rows, probabilities.cols, CV_32F);
    for (int y = 0; y < probabilities.rows; ++y) {
        const auto *src = probabilities.ptr<float>(y);
        const auto *bit = accepted.first.ptr<std::uint8_t>(y);
        auto *dst = person.ptr<float>(y);
        for (int x = 0; x < probabilities.cols; ++x) dst[x] = (f32(1.0) - src[x * 6]) * (bit[x] ? 1.f : 0.f);
    }
    return refine(rgb8, person);
}

}  // namespace fpk::edit
