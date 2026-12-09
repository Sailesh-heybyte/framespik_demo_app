#include "auto_exposure.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "edit_source.h"
#include "grade.h"
#include "json_dump.h"
#include "npy.h"
#include "open_image.h"
#include "panel.h"
#include "pil_image.h"
#include "raw_file.h"

#if __has_include("pyjson.h")
#include "pyjson.h"
#else
namespace fpk::edit {
// Python round(value, ndigits). Defined by agent 44 in pyjson.h.
double pyRound(double value, int ndigits);
}  // namespace fpk::edit
#endif

namespace fpk::edit {

namespace {

constexpr float kSrgbCut = 0.04045f;
constexpr float kSrgbScale = 12.92f;
constexpr float kSrgbOffset = 0.055f;
constexpr float kSrgbDen = 1.055f;
constexpr float kSrgbGamma = 2.4f;
constexpr float kLumaR = 0.2126f;
constexpr float kLumaG = 0.7152f;
constexpr float kLumaB = 0.0722f;
constexpr float kClipLo = 1e-4f;
constexpr float kClipHi = 1.0f;
// np.deg2rad on float32 multiplies by float32(pi / 180).
constexpr float kDeg2Rad = static_cast<float>(0x1.921fb54442d18p+1 / 180.0);
constexpr double kPyPi = 0x1.921fb54442d18p+1;

constexpr int kRawStartEdge = 1600;       // auto_settings.py:887 RAW_START_EDGE
constexpr int kCameraMatchEdge = 360;     // auto_settings.py:911
constexpr double kCameraMatchLimit = 40;  // auto_settings.py:914
constexpr double kExposureSteps = 20;     // auto_settings.py:49

struct Band {
    const char *name;
    double centre;
};

// auto_settings.py:111. Insertion order is the tie break.
constexpr Band kBands[] = {
    {"red", 0.0},    {"orange", 30.0}, {"yellow", 60.0}, {"green", 120.0},
    {"aqua", 180.0}, {"blue", 240.0},  {"purple", 275.0}, {"magenta", 315.0},
};

void requireRgb(const cv::Mat &rgb) {
    if (rgb.type() != CV_32FC3 || rgb.dims != 2) throw std::runtime_error("rgb is not float32 RGB");
    if (rgb.rows < 1 || rgb.cols < 1) throw std::runtime_error("rgb is empty");
}

void requireMask(const cv::Mat &mask, int height, int width) {
    if (mask.type() != CV_8UC1 || mask.rows != height || mask.cols != width)
        throw std::runtime_error("mask is not a bool image of this frame");
}

// np.astype(uint8) on a float32 value: truncate toward zero, then the low 8 bits.
// Non-finite values become 0 (NumPy warns and writes 0).
std::uint8_t numpyUint8(float value) {
    if (!std::isfinite(value)) return 0;
    const double widened = static_cast<double>(value);
    if (widened >= 9223372036854775808.0 || widened <= -9223372036854775808.0) return 0;
    const auto truncated = static_cast<std::int64_t>(widened);
    return static_cast<std::uint8_t>(static_cast<std::uint64_t>(truncated));
}

float meanF32(const float *data, std::size_t n) {
    return (0.0f + fpk::npy::pairwiseF32(data, n)) / static_cast<float>(n);
}

float meanF32(const std::vector<float> &values) { return meanF32(values.data(), values.size()); }

// rgb.mean(axis=2) for one pixel: pairwise sum of 3 float32 channels, then / 3 in float32.
float pixelMean(float red, float green, float blue) {
    const float px[3] = {red, green, blue};
    return meanF32(px, 3);
}

// np.percentile(..., method='linear') on float32. The rank is float64. The lerp is float32,
// and 1-t is computed in float64 before the cast (verified on numpy 2.4.4).
float percentileF32(std::vector<float> values, double q) {
    if (values.empty()) return std::numeric_limits<float>::quiet_NaN();
    std::sort(values.begin(), values.end());
    const double rank = (static_cast<double>(values.size()) - 1.0) * (q / 100.0);
    const std::size_t lo = static_cast<std::size_t>(std::floor(rank));
    const std::size_t hi = std::min(lo + 1, values.size() - 1);
    const double t = rank - static_cast<double>(lo);
    const float a = values[lo];
    const float b = values[hi];
    const float diff = b - a;
    if (t >= 0.5) return b - diff * static_cast<float>(1.0 - t);
    return a + diff * static_cast<float>(t);
}

// Python `%` for a positive divisor: the sign follows the divisor, and -0 becomes 0.
double pyMod(double value, double divisor) {
    double wrapped = std::fmod(value, divisor);
    if (wrapped != 0.0 && ((value < 0.0) != (divisor < 0.0))) wrapped += divisor;
    if (wrapped == 0.0) return 0.0;
    return wrapped;
}

// Numpy slice stop: a negative stop counts from the end, then both ends clip to [0, n].
int sliceStop(int stop, int length) {
    if (stop < 0) stop += length;
    if (stop < 0) return 0;
    if (stop > length) return length;
    return stop;
}

int clampToInt(std::int64_t index) {
    if (index > std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
    if (index < std::numeric_limits<int>::min()) return std::numeric_limits<int>::min();
    return static_cast<int>(index);
}

int sliceStart(int start, int length) {
    if (start < 0) return 0;
    if (start > length) return length;
    return start;
}

std::vector<float> flatten(const cv::Mat &image) {
    std::vector<float> out;
    out.reserve(static_cast<std::size_t>(image.rows) * static_cast<std::size_t>(image.cols));
    for (int y = 0; y < image.rows; ++y) {
        const float *row = image.ptr<float>(y);
        out.insert(out.end(), row, row + image.cols);
    }
    return out;
}

std::array<float, 3> meanChannels(const cv::Mat &linear, const std::vector<int> *ys, const std::vector<int> *xs) {
    std::array<std::vector<float>, 3> channel;
    if (ys == nullptr) {
        const std::size_t n = static_cast<std::size_t>(linear.rows) * static_cast<std::size_t>(linear.cols);
        for (auto &column : channel) column.reserve(n);
        for (int y = 0; y < linear.rows; ++y) {
            const cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x)
                for (int c = 0; c < 3; ++c) channel[c].push_back(row[x][c]);
        }
    } else {
        channel[0].reserve(ys->size());
        channel[1].reserve(ys->size());
        channel[2].reserve(ys->size());
        for (std::size_t i = 0; i < ys->size(); ++i) {
            const cv::Vec3f pixel = linear.at<cv::Vec3f>((*ys)[i], (*xs)[i]);
            for (int c = 0; c < 3; ++c) channel[c].push_back(pixel[c]);
        }
    }
    std::array<float, 3> means{};
    for (int c = 0; c < 3; ++c) means[c] = meanF32(channel[c]);
    return means;
}

// (rgb * 255).astype(uint8), or the clipped form read_light uses.
cv::Mat hsvOf(const cv::Mat &rgb, bool clipUnit) {
    cv::Mat rgb8(rgb.rows, rgb.cols, CV_8UC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3b *out = rgb8.ptr<cv::Vec3b>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                float value = in[x][c];
                if (clipUnit) {
                    if (value < 0.0f) value = 0.0f;
                    if (value > 1.0f) value = 1.0f;
                }
                out[x][c] = numpyUint8(value * 255.0f);
            }
        }
    }
    cv::Mat hsv8;
    cv::cvtColor(rgb8, hsv8, cv::COLOR_RGB2HSV);
    return hsv8;
}

struct HsvPlanes {
    cv::Mat hue;
    cv::Mat sat;
    cv::Mat val;
};

// hsv.astype(float32), then hue * 2, sat / 255, val / 255. All float32.
HsvPlanes splitHsv(const cv::Mat &hsv8) {
    HsvPlanes planes;
    planes.hue = cv::Mat(hsv8.rows, hsv8.cols, CV_32F);
    planes.sat = cv::Mat(hsv8.rows, hsv8.cols, CV_32F);
    planes.val = cv::Mat(hsv8.rows, hsv8.cols, CV_32F);
    for (int y = 0; y < hsv8.rows; ++y) {
        const cv::Vec3b *in = hsv8.ptr<cv::Vec3b>(y);
        float *hue = planes.hue.ptr<float>(y);
        float *sat = planes.sat.ptr<float>(y);
        float *val = planes.val.ptr<float>(y);
        for (int x = 0; x < hsv8.cols; ++x) {
            hue[x] = static_cast<float>(in[x][0]) * 2.0f;
            sat[x] = static_cast<float>(in[x][1]) / 255.0f;
            val[x] = static_cast<float>(in[x][2]) / 255.0f;
        }
    }
    return planes;
}

double boolMean(std::int64_t count, std::int64_t total) {
    return static_cast<double>(count) / static_cast<double>(total);
}

cv::Mat u8FromPil(const fpk::img::PilImage &image) {
    if (image.empty() || image.mode() != fpk::img::Mode::RGB || image.pixelSize() != 3)
        throw std::runtime_error("NOT-PORTED: camera_exposure picture is not RGB");
    const std::vector<std::uint8_t> packed = image.packed();
    cv::Mat mat(image.height(), image.width(), CV_8UC3);
    if (packed.size() != mat.total() * mat.elemSize())
        throw std::runtime_error("NOT-PORTED: camera_exposure RGB packing");
    if (!packed.empty()) std::memcpy(mat.data, packed.data(), packed.size());
    return mat;
}

cv::Mat floatFromU8(const cv::Mat &u8) {
    cv::Mat out(u8.rows, u8.cols, CV_32FC3);
    for (int y = 0; y < u8.rows; ++y) {
        const cv::Vec3b *in = u8.ptr<cv::Vec3b>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < u8.cols; ++x) {
            dst[x][0] = static_cast<float>(in[x][0]) / 255.0f;
            dst[x][1] = static_cast<float>(in[x][1]) / 255.0f;
            dst[x][2] = static_cast<float>(in[x][2]) / 255.0f;
        }
    }
    return out;
}

bool startsWith(const char *text, const char *prefix) {
    if (text == nullptr) return false;
    return std::strncmp(text, prefix, std::strlen(prefix)) == 0;
}

std::string lookOf(const std::string &base) {
    // str.partition('=')[2] or 'color'
    const auto eq = base.find('=');
    if (eq == std::string::npos) return "color";
    const std::string tail = base.substr(eq + 1);
    return tail.empty() ? "color" : tail;
}

}  // namespace

cv::Mat autoExposureToLinear(const cv::Mat &rgb) {
    requireRgb(rgb);
    cv::Mat linear(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *out = linear.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float value = in[x][c];
                if (value <= kSrgbCut) {
                    out[x][c] = value / kSrgbScale;
                } else {
                    const float raised = (value + kSrgbOffset) / kSrgbDen;
                    out[x][c] = std::pow(raised, kSrgbGamma);
                }
            }
        }
    }
    return linear;
}

cv::Mat luminance(const cv::Mat &linear) {
    requireRgb(linear);
    cv::Mat light(linear.rows, linear.cols, CV_32F);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *out = light.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) {
            const float red = in[x][0] * kLumaR;
            const float green = in[x][1] * kLumaG;
            const float blue = in[x][2] * kLumaB;
            out[x] = (red + green) + blue;
        }
    }
    return light;
}

double key(const cv::Mat &light) {
    if (light.type() != CV_32FC1 || light.rows < 1 || light.cols < 1) throw std::runtime_error("light is not float32");
    std::vector<float> logs;
    logs.reserve(static_cast<std::size_t>(light.rows) * static_cast<std::size_t>(light.cols));
    for (int y = 0; y < light.rows; ++y) {
        const float *row = light.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            float value = row[x];
            if (value < kClipLo) value = kClipLo;
            if (value > kClipHi) value = kClipHi;
            logs.push_back(std::log(value));
        }
    }
    const float mean = meanF32(logs);
    return static_cast<double>(std::exp(mean));
}

std::string bandOf(double hue) {
    std::string best = "red";
    double gap = 400.0;
    for (const Band &band : kBands) {
        double distance = pyMod(std::fabs(hue - band.centre), 360.0);
        distance = std::min(distance, 360.0 - distance);
        if (distance < gap) {
            best = band.name;
            gap = distance;
        }
    }
    return best;
}

cv::Mat greyPixels(const cv::Mat &rgb, const cv::Mat *exclude) {
    requireRgb(rgb);
    if (exclude) requireMask(*exclude, rgb.rows, rgb.cols);
    const int height = rgb.rows;
    const int width = rgb.cols;
    cv::Mat peak(height, width, CV_32F);
    cv::Mat low(height, width, CV_32F);
    cv::Mat light(height, width, CV_32F);
    std::vector<std::uint8_t> usable(static_cast<std::size_t>(height) * static_cast<std::size_t>(width), 0);
    std::int64_t usableCount = 0;
    for (int y = 0; y < height; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *peakRow = peak.ptr<float>(y);
        float *lowRow = low.ptr<float>(y);
        float *lightRow = light.ptr<float>(y);
        const std::uint8_t *drop = exclude ? exclude->ptr<std::uint8_t>(y) : nullptr;
        for (int x = 0; x < width; ++x) {
            const float r = in[x][0];
            const float g = in[x][1];
            const float b = in[x][2];
            const float hi = std::max(r, std::max(g, b));
            const float lo = std::min(r, std::min(g, b));
            peakRow[x] = hi;
            lowRow[x] = lo;
            lightRow[x] = pixelMean(r, g, b);
            bool keep = lightRow[x] > 0.12f && hi < 0.96f && lightRow[x] < 0.92f;
            if (drop && drop[x]) keep = false;
            if (keep) {
                usable[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = 1;
                ++usableCount;
            }
        }
    }
    cv::Mat mask(height, width, CV_8UC1, cv::Scalar(0));
    if (usableCount < 200) return mask;
    std::vector<float> chromaUsable;
    chromaUsable.reserve(static_cast<std::size_t>(usableCount));
    cv::Mat chroma(height, width, CV_32F);
    for (int y = 0; y < height; ++y) {
        const float *peakRow = peak.ptr<float>(y);
        const float *lowRow = low.ptr<float>(y);
        float *chromaRow = chroma.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            const float denom = std::max(peakRow[x], 1e-3f);
            chromaRow[x] = (peakRow[x] - lowRow[x]) / denom;
            if (usable[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)])
                chromaUsable.push_back(chromaRow[x]);
        }
    }
    const double cutoff = std::min(static_cast<double>(percentileF32(std::move(chromaUsable), 15.0)), 0.32);
    const float limit = static_cast<float>(cutoff);
    for (int y = 0; y < height; ++y) {
        const float *chromaRow = chroma.ptr<float>(y);
        std::uint8_t *out = mask.ptr<std::uint8_t>(y);
        for (int x = 0; x < width; ++x) {
            const bool grey = usable[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] &&
                              chromaRow[x] <= limit;
            out[x] = grey ? 1 : 0;
        }
    }
    return mask;
}

std::pair<std::string, std::string> readLight(const cv::Mat &rgb, const cv::Mat *greyMask) {
    requireRgb(rgb);
    const int height = rgb.rows;
    const int width = rgb.cols;
    const cv::Mat linear = autoExposureToLinear(rgb);
    const cv::Mat light = luminance(linear);
    const HsvPlanes hsv = splitHsv(hsvOf(rgb, true));
    std::int64_t litCount = 0;
    std::int64_t strongCount = 0;
    std::vector<float> sine;
    std::vector<float> cosine;
    std::vector<float> weights;
    for (int y = 0; y < height; ++y) {
        const float *sat = hsv.sat.ptr<float>(y);
        const float *val = hsv.val.ptr<float>(y);
        const float *hue = hsv.hue.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            if (!(val[x] > 0.12f)) continue;
            ++litCount;
            if (!(sat[x] > 0.55f)) continue;
            ++strongCount;
        }
    }
    if (litCount > 200 && strongCount > 100) {
        const double share = static_cast<double>(strongCount) / static_cast<double>(litCount);
        const double strongMean =
            static_cast<double>(strongCount) / static_cast<double>(static_cast<std::int64_t>(height) * width);
        if (strongMean > 0.18) {
            sine.reserve(static_cast<std::size_t>(strongCount));
            cosine.reserve(static_cast<std::size_t>(strongCount));
            weights.reserve(static_cast<std::size_t>(strongCount));
            for (int y = 0; y < height; ++y) {
                const float *sat = hsv.sat.ptr<float>(y);
                const float *val = hsv.val.ptr<float>(y);
                const float *hue = hsv.hue.ptr<float>(y);
                for (int x = 0; x < width; ++x) {
                    if (!(val[x] > 0.12f) || !(sat[x] > 0.55f)) continue;
                    const float angle = hue[x] * kDeg2Rad;
                    const float weight = sat[x];
                    sine.push_back(std::sin(angle) * weight);
                    cosine.push_back(std::cos(angle) * weight);
                    weights.push_back(weight);
                }
            }
            const float sumSin = fpk::npy::pairwiseF32(sine.data(), sine.size());
            const float sumCos = fpk::npy::pairwiseF32(cosine.data(), cosine.size());
            const float sumWeight = fpk::npy::pairwiseF32(weights.data(), weights.size());
            const double meanHue =
                pyMod(std::atan2(static_cast<double>(sumSin), static_cast<double>(sumCos)) * 180.0 / kPyPi, 360.0);
            const float spreadF = std::hypot(sumSin, sumCos) / sumWeight;
            const double spread = static_cast<double>(spreadF);
            const std::string band = bandOf(meanHue);
            const bool warmBand = band == "orange" || band == "yellow";
            if (share > 0.45 && spread > 0.8 && (!warmBand || share > 0.7)) return {"stage", band};
            const bool coolBand =
                band == "blue" || band == "purple" || band == "magenta" || band == "aqua" || band == "green";
            if (share > 0.22 && spread > 0.75 && coolBand) return {"stage", band};
        }
    }

    cv::Mat owned;
    const cv::Mat *grey = greyMask;
    if (grey == nullptr) {
        owned = greyPixels(rgb, nullptr);
        grey = &owned;
    } else {
        requireMask(*grey, height, width);
    }
    const double sceneKey = key(light);
    std::int64_t greyCount = 0;
    std::vector<int> ys;
    std::vector<int> xs;
    for (int y = 0; y < height; ++y) {
        const std::uint8_t *row = grey->ptr<std::uint8_t>(y);
        for (int x = 0; x < width; ++x) {
            if (!row[x]) continue;
            ys.push_back(y);
            xs.push_back(x);
            ++greyCount;
        }
    }
    if (greyCount > 300) {
        const double halfW = static_cast<double>(width) / 2.0;
        const double halfH = static_cast<double>(height) / 2.0;
        std::vector<double> sides;
        for (int part = 0; part < 4; ++part) {
            std::vector<int> partY;
            std::vector<int> partX;
            for (std::size_t i = 0; i < xs.size(); ++i) {
                const bool keep = part == 0 ? static_cast<double>(xs[i]) < halfW
                                  : part == 1 ? static_cast<double>(xs[i]) >= halfW
                                  : part == 2 ? static_cast<double>(ys[i]) < halfH
                                              : static_cast<double>(ys[i]) >= halfH;
                if (!keep) continue;
                partY.push_back(ys[i]);
                partX.push_back(xs[i]);
            }
            if (static_cast<std::int64_t>(partX.size()) <= 80) continue;
            std::array<float, 3> means = meanChannels(linear, &partY, &partX);
            for (float &value : means)
                if (value < kClipLo) value = kClipLo;
            sides.push_back(std::log2(static_cast<double>(means[0] / means[2])));
        }
        std::array<float, 3> whole = meanChannels(linear, &ys, &xs);
        for (float &value : whole)
            if (value < kClipLo) value = kClipLo;
        const double warm = std::log2(static_cast<double>(whole[0] / whole[2]));
        if (sides.size() >= 3) {
            const auto span = std::minmax_element(sides.begin(), sides.end());
            if (*span.second - *span.first > 0.9) return {"mixed", ""};
        }
        if (sceneKey < 0.035) return {"night", ""};
        if (warm > 0.75) return {"warm", ""};
    } else if (sceneKey < 0.035) {
        return {"night", ""};
    }
    return {"daylight", ""};
}

SceneReading readScene(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &faces, std::optional<double> iso) {
    requireRgb(rgb);
    const int height = rgb.rows;
    const int width = rgb.cols;
    const cv::Mat linear = autoExposureToLinear(rgb);
    const cv::Mat light = luminance(linear);
    const double sceneKey = key(light);
    const HsvPlanes hsv = splitHsv(hsvOf(rgb, false));
    const int topRows = std::max(1, height / 3);
    const std::int64_t topCount = static_cast<std::int64_t>(topRows) * width;
    const std::int64_t frameCount = static_cast<std::int64_t>(height) * width;
    std::int64_t skyCount = 0;
    std::int64_t foliageCount = 0;
    std::int64_t warmTopCount = 0;
    std::int64_t lightCount = 0;
    std::int64_t neutralCount = 0;
    std::vector<float> greyValues;
    greyValues.reserve(static_cast<std::size_t>(frameCount));
    std::vector<int> neutralY;
    std::vector<int> neutralX;
    for (int y = 0; y < height; ++y) {
        const float *hue = hsv.hue.ptr<float>(y);
        const float *sat = hsv.sat.ptr<float>(y);
        const float *val = hsv.val.ptr<float>(y);
        const cv::Vec3f *pixel = rgb.ptr<cv::Vec3f>(y);
        const float *lum = light.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            greyValues.push_back(pixelMean(pixel[x][0], pixel[x][1], pixel[x][2]));
            if (lum[x] > 0.6f) ++lightCount;
            const bool skyPixel = hue[x] >= 180.0f && hue[x] <= 250.0f && sat[x] > 0.12f && val[x] > 0.45f;
            const bool foliagePixel = hue[x] >= 65.0f && hue[x] <= 160.0f && sat[x] > 0.22f && val[x] > 0.15f;
            const bool warmPixel = (hue[x] <= 50.0f || hue[x] >= 340.0f) && sat[x] > 0.35f && val[x] > 0.5f;
            if (y < topRows && skyPixel) ++skyCount;
            if (foliagePixel) ++foliageCount;
            if (y < topRows && warmPixel) ++warmTopCount;
            if (sat[x] < 0.25f && val[x] > 0.2f && val[x] < 0.92f) {
                neutralY.push_back(y);
                neutralX.push_back(x);
                ++neutralCount;
            }
        }
    }
    const double sky = boolMean(skyCount, topCount);
    const double foliage = boolMean(foliageCount, frameCount);
    const double warmTop = boolMean(warmTopCount, topCount);
    const double lights = boolMean(lightCount, frameCount);
    const float p97 = percentileF32(greyValues, 97.0);
    const float p3 = percentileF32(greyValues, 3.0);
    const double spread = static_cast<double>(p97 - p3);
    const double floor = static_cast<double>(percentileF32(std::move(greyValues), 1.5));
    const std::array<float, 3> means =
        neutralCount > 200 ? meanChannels(linear, &neutralY, &neutralX) : meanChannels(linear, nullptr, nullptr);
    const double denominator = std::max(static_cast<double>(means[2]), 1e-4);
    const float warmRatio = means[0] / static_cast<float>(denominator);
    const double warmCast = static_cast<double>(warmRatio);
    const std::pair<std::string, std::string> lightKind = readLight(rgb, nullptr);

    const double area = static_cast<double>(frameCount);
    std::vector<double> sizes;
    sizes.reserve(faces.size());
    for (const std::array<int, 4> &box : faces) {
        const double boxArea = static_cast<double>(static_cast<std::int64_t>(box[2]) * box[3]);
        sizes.push_back(boxArea / area);
    }
    std::optional<double> faceLight;
    if (!faces.empty()) {
        std::vector<std::uint8_t> face(static_cast<std::size_t>(frameCount), 0);
        for (const std::array<int, 4> &box : faces) {
            const int y0 = sliceStart(std::max(0, box[1]), height);
            const int y1 = sliceStop(clampToInt(static_cast<std::int64_t>(box[1]) + box[3]), height);
            const int x0 = sliceStart(std::max(0, box[0]), width);
            const int x1 = sliceStop(clampToInt(static_cast<std::int64_t>(box[0]) + box[2]), width);
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x)
                    face[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = 1;
        }
        std::vector<float> faceValues;
        for (int y = 0; y < height; ++y) {
            const float *row = light.ptr<float>(y);
            for (int x = 0; x < width; ++x)
                if (face[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)])
                    faceValues.push_back(row[x]);
        }
        if (!faceValues.empty()) faceLight = static_cast<double>(meanF32(faceValues));
    }

    std::vector<std::string> tags;
    if (sky > 0.18) tags.emplace_back("sky");
    if (foliage > 0.18) tags.emplace_back("foliage");
    if (iso && *iso != 0.0 && *iso >= 3200.0) tags.emplace_back("highIso");
    if (!faces.empty()) tags.emplace_back("people");

    const double surround = static_cast<double>(meanF32(flatten(light)));
    std::string scene;
    const double largest = sizes.empty() ? 0.0 : *std::max_element(sizes.begin(), sizes.end());
    if (faceLight && *faceLight < 0.55 * surround && surround > 0.2) scene = "backlit";
    else if (sceneKey < 0.035 && lights > 0.002) scene = "night";
    else if (warmTop > 0.2 && sceneKey < 0.25 && faces.empty()) scene = "sunset";
    else if (faces.size() >= 3) scene = "group";
    else if (!faces.empty() && largest > 0.015) scene = "portrait";
    else if (sky > 0.18 || foliage > 0.22) scene = "landscape";
    else if (warmCast > 1.45 && sceneKey < 0.2) scene = "indoorWarm";
    else if (floor > 0.12 && spread < 0.55) scene = "hazy";
    else if (sceneKey > 0.32) scene = "highKey";
    else if (sceneKey < 0.06) scene = "lowKey";
    else scene = "general";
    if (!faces.empty() && warmCast > 1.45 && sceneKey < 0.2) tags.emplace_back("warmLight");
    if (lightKind.first == "stage" || lightKind.first == "mixed") tags.push_back(lightKind.first + "Light");

    SceneReading reading;
    reading.scene = scene;
    reading.tags = std::move(tags);
    reading.faces = static_cast<int>(faces.size());
    reading.faceLight = faceLight;
    reading.key = sceneKey;
    reading.iso = iso;
    reading.light = lightKind.first;
    reading.dominant = lightKind.second;
    return reading;
}

double cameraExposure(const std::string &path, const fpk::editjson::Json *profileEdit) {
    // auto_settings.py:929. A JPEG, TIFF, or anything else that is not RAW is already the camera picture.
    if (!fpk::img::isRawPath(path)) return 0.0;
    std::uint64_t fileSize = 0;
    std::int64_t mtimeNs = 0;
    try {
        fileSize = static_cast<std::uint64_t>(std::filesystem::file_size(path));
        const auto stamp = std::filesystem::last_write_time(path);
        mtimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(stamp.time_since_epoch()).count();
    } catch (const std::filesystem::filesystem_error &) {
        return 0.0;
    }

    fpk::editjson::Json empty = jsonObj();
    const bool missing = profileEdit == nullptr || profileEdit->type == fpk::editjson::Json::Type::Null;
    const std::string look = lookOf(basePart(missing ? empty : *profileEdit));

    struct Key {
        std::string path;
        std::int64_t mtimeNs = 0;
        std::uint64_t size = 0;
        std::string look;
        bool operator==(const Key &other) const {
            return path == other.path && mtimeNs == other.mtimeNs && size == other.size && look == other.look;
        }
    };
    struct Hash {
        std::size_t operator()(const Key &key) const {
            std::size_t h = std::hash<std::string>{}(key.path);
            h ^= std::hash<std::int64_t>{}(key.mtimeNs) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= std::hash<std::uint64_t>{}(key.size) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= std::hash<std::string>{}(key.look) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    static std::unordered_map<Key, double, Hash> cache;
    const Key cacheKey{path, mtimeNs, fileSize, look};
    const auto foundCached = cache.find(cacheKey);
    if (foundCached != cache.end()) return foundCached->second;

    double found = 0.0;
    try {
        fpk::editjson::Json develop = jsonObj();
        jsonPut(develop, "base", jsonStr(look));
        EditSource source =
            openForEdit(path, std::optional<int>(kRawStartEdge), std::nullopt, std::optional<fpk::editjson::Json>(std::move(develop)));
        if (source.developed) {
            fpk::img::PilImage developed = source.image.copy();
            developed.thumbnail(kCameraMatchEdge, kCameraMatchEdge, fpk::img::Filter::Bilinear, 2.0);
            fpk::img::PilImage preview = fpk::img::openRgb(path);
            preview.thumbnail(kCameraMatchEdge, kCameraMatchEdge, fpk::img::Filter::Bilinear, 2.0);
            const cv::Mat developedU8 = u8FromPil(developed);
            const double want = key(luminance(autoExposureToLinear(floatFromU8(u8FromPil(preview)))));
            double steps = 0.0;
            for (int pass = 0; pass < 4; ++pass) {
                fpk::editjson::Json values = jsonObj();
                jsonPut(values, "exposure", jsonNum(steps));
                const cv::Mat shownU8 = applyGrade(developedU8, values, "", "", 0);
                const double shownKey = key(luminance(autoExposureToLinear(floatFromU8(shownU8))));
                const double gap = std::log2(std::max(want, 1e-4) / std::max(shownKey, 1e-4));
                if (std::fabs(gap) < 0.03) break;
                steps = std::max(-kCameraMatchLimit, std::min(kCameraMatchLimit, steps + gap * kExposureSteps));
            }
            found = std::fabs(steps) >= 2.0 ? pyRound(steps, 1) : 0.0;
        }
    } catch (const std::exception &err) {
        if (startsWith(err.what(), "NOT-PORTED:")) throw;
    }
    if (cache.size() > 4000) cache.clear();
    cache[cacheKey] = found;
    return found;
}

}  // namespace fpk::edit
