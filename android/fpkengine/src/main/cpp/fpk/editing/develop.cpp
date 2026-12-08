#include "develop.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include <libraw/libraw.h>

#include "exif_read.h"
#include "json_util.h"
#include "measure.h"
#include "open_image.h"
#include "raw_file.h"

namespace fpk::edit {

namespace {

constexpr int EDIT_EDGE = 2048;

struct Neutral {
    bool ok = false;
    double r = 1, g = 1, b = 1;
};

Neutral asShotNeutral(const std::string &path) {
    Neutral out;
    LibRaw raw;
    if (raw.open_file(path.c_str()) != LIBRAW_SUCCESS) return out;
    const float *mul = raw.imgdata.color.cam_mul;
    if (mul[0] < 1e-6f || mul[1] < 1e-6f || mul[2] < 1e-6f) mul = raw.imgdata.color.pre_mul;
    if (mul[0] < 1e-6f || mul[1] < 1e-6f || mul[2] < 1e-6f) return out;
    out.r = 1.0 / mul[0];
    out.g = 1.0 / mul[1];
    out.b = 1.0 / mul[2];
    const double peak = std::max(out.r, std::max(out.g, out.b));
    if (peak > 0) {
        out.r /= peak;
        out.g /= peak;
        out.b /= peak;
    }
    out.ok = true;
    return out;
}

void applyGain(fpk::img::PilImage &image, double gain) {
    if (std::abs(gain - 1.0) < 0.02) return;
    const int step = std::max(3, image.pixelSize());
    for (int y = 0; y < image.height(); ++y) {
        uint8_t *row = image.row(y);
        for (int x = 0; x < image.width(); ++x) {
            for (int channel = 0; channel < 3; ++channel) {
                const double value = row[x * step + channel] * gain;
                row[x * step + channel] = static_cast<uint8_t>(std::max(0.0, std::min(255.0, value)));
            }
        }
    }
}

double exposureGain(const fpk::img::PilImage &image, double &appliedEv) {
    appliedEv = 0;
    const fpk::img::GrayU8 gray = fpk::img::grayU8(image);
    if (gray.pixels.empty()) return 1;
    const double mean = fpk::img::lumaStats(gray).first;
    if (mean < 8 || mean > 245) return 1;
    const double ev = std::log2(118.0 / mean);
    appliedEv = std::max(-1.25, std::min(1.25, ev)) * 0.55;
    return std::pow(2.0, appliedEv);
}

void writeJpeg(const std::string &outPath, const fpk::img::PilImage &image) {
    const std::vector<uint8_t> bytes = fpk::img::encodeJpeg(image, 90);
    std::ofstream out(outPath, std::ios::binary);
    if (!out) throw std::runtime_error("could not write the edit: " + outPath);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("could not write the edit: " + outPath);
}

std::string settingsJson(const std::string &source, int width, int height, double exposureEv, int kelvin, const Neutral &neutral) {
    std::ostringstream json;
    json << "{\"stage\":\"4.5\",\"source\":\"" << source << "\",\"whiteBalance\":\"asShot\"";
    json << ",\"temperatureK\":" << kelvin;
    json << ",\"exposureEv\":" << fpk::editjson::num(exposureEv);
    json << ",\"width\":" << width << ",\"height\":" << height;
    if (neutral.ok) {
        json << ",\"asShotNeutral\":[" << fpk::editjson::num(neutral.r) << "," << fpk::editjson::num(neutral.g) << ","
             << fpk::editjson::num(neutral.b) << "]";
    } else {
        json << ",\"asShotNeutral\":null";
    }
    json << "}";
    return json.str();
}

}  // namespace

fpk::img::PilImage halfDevelopRgb(const std::string &path, std::optional<int> maxEdge, bool applyCameraFlip) {
    LibRaw raw;
    const int opened = raw.open_file(path.c_str());
    if (opened != LIBRAW_SUCCESS) throw std::runtime_error(std::string("could not open RAW: ") + libraw_strerror(opened));
    raw.imgdata.params.use_camera_wb = 1;
    raw.imgdata.params.use_auto_wb = 0;
    raw.imgdata.params.no_auto_bright = 1;
    raw.imgdata.params.output_bps = 8;
    raw.imgdata.params.output_color = LIBRAW_COLORSPACE_sRGB;
    raw.imgdata.params.half_size = 1;
    raw.imgdata.params.highlight = 0;
    raw.imgdata.params.user_flip = applyCameraFlip ? -1 : 0;
    int error = raw.unpack();
    if (error != LIBRAW_SUCCESS) throw std::runtime_error(std::string("could not unpack RAW: ") + libraw_strerror(error));
    error = raw.dcraw_process();
    if (error != LIBRAW_SUCCESS) throw std::runtime_error(std::string("could not develop RAW: ") + libraw_strerror(error));
    libraw_processed_image_t *image = raw.dcraw_make_mem_image(&error);
    if (!image || error != LIBRAW_SUCCESS) {
        if (image) LibRaw::dcraw_clear_mem(image);
        throw std::runtime_error("could not read the developed RAW");
    }
    if (image->colors != 3 || image->bits != 8) {
        LibRaw::dcraw_clear_mem(image);
        throw std::runtime_error("developed RAW was not 8-bit RGB");
    }
    fpk::img::PilImage rgb = fpk::img::PilImage::fromRgb(image->data, image->width, image->height, image->width * image->colors);
    LibRaw::dcraw_clear_mem(image);
    if (maxEdge && std::max(rgb.width(), rgb.height()) > *maxEdge) {
        rgb.thumbnail(*maxEdge, *maxEdge, fpk::img::Filter::Box);
    }
    return rgb;
}

std::string developPhoto(const std::string &path, const std::string &outPath) {
    const bool rawFile = fpk::img::isRawPath(path);
    fpk::img::PilImage image = rawFile ? halfDevelopRgb(path, EDIT_EDGE, true) : fpk::img::openRgb(path, EDIT_EDGE);
    if (!rawFile && std::max(image.width(), image.height()) > EDIT_EDGE) {
        image.thumbnail(EDIT_EDGE, EDIT_EDGE, fpk::img::Filter::Box);
    }
    double exposureEv = 0;
    applyGain(image, exposureGain(image, exposureEv));
    writeJpeg(outPath, image);
    const Neutral neutral = rawFile ? asShotNeutral(path) : Neutral{};
    return settingsJson(rawFile ? "raw" : "jpeg", image.width(), image.height(), exposureEv, fpk::img::lightSourceKelvin(path),
                        neutral);
}

}  // namespace fpk::edit
