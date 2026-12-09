#include "auto_colour.h"

#if defined(__has_include)
#  if __has_include("pyjson.h")
#    include "pyjson.h"
#  else
#    include "pending/pyjson_api.h"
#  endif
#else
#  include "pending/pyjson_api.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "npy.h"

namespace fpk::edit {

namespace {

// auto_settings.py:108. A scene that is not listed uses 24.
double chromaTarget(const std::string &scene) {
    if (scene == "landscape" || scene == "sunset") return 30.0;
    if (scene == "hazy") return 26.0;
    if (scene == "night" || scene == "lowKey") return 22.0;
    return 24.0;
}

void setNumber(PanelValues &values, const std::string &key, double n, bool isInt) {
    for (auto &item : values) {
        if (item.first == key) {
            item.second.n = n;
            item.second.isInt = isInt;
            return;
        }
    }
    values.emplace_back(key, PanelNumber{n, isInt});
}

void setBand(Hsl &hsl, const std::string &band, HslRow row) {
    for (auto &item : hsl) {
        if (item.first == band) {
            item.second = row;
            return;
        }
    }
    hsl.emplace_back(band, row);
}

// ndarray.mean of a contiguous float32 buffer: pairwise sum, then divide in float32.
float meanF32(const float *data, std::size_t n) {
    if (n == 0) return std::numeric_limits<float>::quiet_NaN();
    return (0.0f + fpk::npy::pairwiseF32(data, n)) / static_cast<float>(n);
}

bool tagIs(const SceneReading &reading, const std::string &name) {
    for (const std::string &tag : reading.tags) {
        if (tag == name) return true;
    }
    return false;
}

}  // namespace

// auto_settings.py:153
// np.clip to [0, 1] in float32 (0.0 and 1.0 are exact), then cv2.COLOR_RGB2LAB.
cv::Mat lab(const cv::Mat &rgb) {
    if (rgb.type() != CV_32FC3) throw std::runtime_error("lab: RGB float32");
    cv::Mat clipped(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *out = clipped.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            out[x][0] = std::min(1.0f, std::max(0.0f, in[x][0]));
            out[x][1] = std::min(1.0f, std::max(0.0f, in[x][1]));
            out[x][2] = std::min(1.0f, std::max(0.0f, in[x][2]));
        }
    }
    cv::Mat labImage;
    cv::cvtColor(clipped, labImage, cv::COLOR_RGB2Lab);
    return labImage;
}

std::pair<PanelValues, Hsl> colourOnRender(const cv::Mat &rendered, PanelValues values,
                                           const SceneReading &reading, const cv::Mat &skinMask,
                                           double *meanOut) {
    if (rendered.type() != CV_32FC3) throw std::runtime_error("colour: rendered RGB float32");
    const bool useSkin = !skinMask.empty();
    if (useSkin && (skinMask.type() != CV_8UC1 || skinMask.rows != rendered.rows || skinMask.cols != rendered.cols))
        throw std::runtime_error("colour: skin_mask shape");

    // _lab, then np.hypot on a and b (float32 hypotf). Brightness keep is the unclipped render.
    const cv::Mat labImage = lab(rendered);
    if (labImage.type() != CV_32FC3 || labImage.rows != rendered.rows || labImage.cols != rendered.cols)
        throw std::runtime_error("colour: lab shape");

    const std::size_t n = static_cast<std::size_t>(rendered.rows) * static_cast<std::size_t>(rendered.cols);
    std::vector<float> chroma;
    std::vector<float> kept;
    chroma.reserve(n);
    // NEP 50: the Python float is cast to float32 before the compare.
    const float keepThr = static_cast<float>(0.06);
    for (int y = 0; y < rendered.rows; ++y) {
        const cv::Vec3f *rgb = rendered.ptr<cv::Vec3f>(y);
        const cv::Vec3f *labRow = labImage.ptr<cv::Vec3f>(y);
        const std::uint8_t *skin = useSkin ? skinMask.ptr<std::uint8_t>(y) : nullptr;
        for (int x = 0; x < rendered.cols; ++x) {
            const float channels[3] = {rgb[x][0], rgb[x][1], rgb[x][2]};
            const float light = meanF32(channels, 3);
            bool keep = light > keepThr;
            if (skin != nullptr && skin[x] != 0) keep = false;
            // float32 hypotf. A double hypot would not match np.hypot on float32.
            const float a = labRow[x][1];
            const float b = labRow[x][2];
            const float c = std::hypot(a, b);
            chroma.push_back(c);
            if (keep) kept.push_back(c);
        }
    }

    // float(...) of the float32 mean. Masked mean only when more than 100 pixels qualify.
    const float mean32 = kept.size() > 100 ? meanF32(kept.data(), kept.size()) : meanF32(chroma.data(), chroma.size());
    const double meanChroma = static_cast<double>(mean32);
    if (meanOut != nullptr) *meanOut = meanChroma;

    Hsl hsl;
    if (reading.light == "stage") {
        setNumber(values, "vibrance", 0, true);
        const double span = std::min(18.0, std::max(0.0, (meanChroma - 40.0) * 0.6));
        setNumber(values, "saturation", static_cast<double>(-roundInt(span)), true);
        if (!reading.dominant.empty()) {
            const float clipThr = static_cast<float>(0.985);
            std::size_t clipped = 0;
            for (int y = 0; y < rendered.rows; ++y) {
                const cv::Vec3f *rgb = rendered.ptr<cv::Vec3f>(y);
                for (int x = 0; x < rendered.cols; ++x) {
                    const float peak = std::max(rgb[x][0], std::max(rgb[x][1], rgb[x][2]));
                    if (peak > clipThr) ++clipped;
                }
            }
            const double clipMean = n == 0 ? std::numeric_limits<double>::quiet_NaN()
                                           : static_cast<double>(clipped) / static_cast<double>(n);
            if (clipMean > 0.01 || meanChroma > 55.0)
                setBand(hsl, reading.dominant, HslRow{0, -15, 0});
        }
        return {std::move(values), std::move(hsl)};
    }

    double target = chromaTarget(reading.scene);
    if (reading.light == "night") target = std::min(target, 22.0);
    double vibrance = (target - meanChroma) * 1.4;
    if (reading.faces != 0) vibrance = std::min(vibrance, 10.0);
    setNumber(values, "vibrance", static_cast<double>(roundInt(std::max(-6.0, std::min(24.0, vibrance)))), true);
    if (meanChroma > 42.0) {
        const double span = std::min(12.0, (meanChroma - 42.0) * 0.5);
        setNumber(values, "saturation", static_cast<double>(-roundInt(span)), true);
    } else if (reading.scene == "landscape" && meanChroma < 22.0) {
        setNumber(values, "saturation", 4, true);
    }
    return {std::move(values), std::move(hsl)};
}

void colourSky(Hsl &hsl, const std::string &intent, const SceneReading &reading) {
    if (intent == "low") return;
    if (reading.scene != "landscape" && reading.scene != "sunset" && reading.scene != "general") return;
    if (!tagIs(reading, "sky")) return;
    if (reading.light == "stage") return;
    setBand(hsl, "blue", HslRow{0, 8, -10});
}

}  // namespace fpk::edit
