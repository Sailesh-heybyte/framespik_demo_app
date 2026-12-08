// Runs one engine function on a file and prints or writes the result, so a Python script
// can run the desktop's function on the same file and compare.
//
//   fpk_probe open <photo> <maxEdge|0> <out.px>
//   fpk_probe thumb <photo> <maxEdge> <out.px>
//   fpk_probe analysis <photo> <out-thumb.px> <out-detect.px>
//   fpk_probe measure <photo>                       → JSON on stdout
//   fpk_probe resize <in.px> <w> <h> <filter> <gap|0> <out.px>
//   fpk_probe thumbnail <in.px> <w> <h> <filter> <out.px>
//   fpk_probe reduce <in.px> <fx> <fy> <out.px>
//   fpk_probe transpose <in.px> <op 0-6> <out.px>
//   fpk_probe gray <in.px> <out.px>                 → Image.convert('L')
//   fpk_probe sum <in.f64>                          → numpy-style sum, mean, var as hex floats
//   fpk_probe sumu8 <in.u8>                         → mean and std of uint8 values
//   fpk_probe exif <photo>                          → read_exif as JSON
//   fpk_probe embedpre <photo> <out.f32>            → decode_thumb(672) then preprocess; prints W H
//   fpk_probe embedpost <hidden.f32> <batch> <tokens> <out.f32>
//   fpk_probe facecrop <photo> <x> <y> <w> <h> <out.px> <out.jpg>
//   fpk_probe report <photo>                        → the same JSON FpkNative.imagingReport gives on the phone
//   fpk_probe orient                                → compose/split/clean_turn tables
//   fpk_probe sourceorient <photo>
//
// A .px file is "<width> <height> <channels>\n" then the packed pixels.
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "diagnostics.h"
#include "embed.h"
#include "exif_read.h"
#include "face_crop.h"
#include "measure.h"
#include "orientation.h"
#include "open_image.h"
#include "pil_image.h"

using namespace fpk::img;

namespace {

void writePx(const std::string &path, const PilImage &image) {
    std::ofstream out(path, std::ios::binary);
    const int channels = image.mode() == Mode::L ? 1 : 3;
    out << image.width() << " " << image.height() << " " << channels << "\n";
    const auto data = image.packed();
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}

PilImage readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    int w, h, c;
    in >> w >> h >> c;
    in.get();
    std::vector<uint8_t> data(static_cast<size_t>(w) * h * c);
    in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size()));
    return c == 1 ? PilImage::fromGray(data.data(), w, h, w) : PilImage::fromRgb(data.data(), w, h, w * 3);
}

Filter filterOf(const std::string &name) {
    if (name == "box") return Filter::Box;
    if (name == "bilinear") return Filter::Bilinear;
    if (name == "hamming") return Filter::Hamming;
    if (name == "bicubic") return Filter::Bicubic;
    if (name == "lanczos") return Filter::Lanczos;
    throw std::invalid_argument("filter " + name);
}

std::vector<uint8_t> readAll(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: see probe.cpp\n");
        return 2;
    }
    const std::string cmd = argv[1];
    try {
        if (cmd == "open") {
            const int edge = std::stoi(argv[3]);
            writePx(argv[4], openRgb(argv[2], edge > 0 ? std::optional<int>(edge) : std::nullopt));
        } else if (cmd == "thumb") {
            writePx(argv[4], decodeThumb(argv[2], std::stoi(argv[3])));
        } else if (cmd == "analysis") {
            auto [thumb, detect] = decodeForAnalysis(argv[2]);
            writePx(argv[3], thumb);
            if (detect) writePx(argv[4], *detect);
            std::printf("%s\n", detect ? "detect" : "none");
        } else if (cmd == "measure") {
            const PilImage thumb = decodeThumb(argv[2]);
            const GrayU8 gray = grayU8(thumb);
            const auto [mean, std] = lumaStats(gray);
            std::printf("{\"contentKey\":\"%s\",\"laplacian\":\"%a\",\"lumaMean\":\"%a\",\"lumaStd\":\"%a\",",
                        contentKey(argv[2]).c_str(), laplacianVar(gray), mean, std);
            std::printf("\"ahash\":\"%" PRIu64 "\",\"dhash\":\"%" PRIu64 "\",\"signature\":[", ahash64(gray), dhash64(gray));
            const auto sig = colorSignature(thumb);
            for (size_t i = 0; i < sig.size(); ++i) std::printf("%s\"%a\"", i ? "," : "", sig[i]);
            std::printf("]}\n");
        } else if (cmd == "resize") {
            const double gap = std::stod(argv[6]);
            writePx(argv[7], readPx(argv[2]).resize(std::stoi(argv[3]), std::stoi(argv[4]), filterOf(argv[5]),
                                                    std::nullopt, gap > 0 ? std::optional<double>(gap) : std::nullopt));
        } else if (cmd == "thumbnail") {
            PilImage image = readPx(argv[2]);
            image.thumbnail(std::stoi(argv[3]), std::stoi(argv[4]), filterOf(argv[5]));
            writePx(argv[6], image);
        } else if (cmd == "reduce") {
            writePx(argv[5], readPx(argv[2]).reduce(std::stoi(argv[3]), std::stoi(argv[4])));
        } else if (cmd == "transpose") {
            writePx(argv[4], readPx(argv[2]).transpose(static_cast<Transpose>(std::stoi(argv[3]))));
        } else if (cmd == "gray") {
            writePx(argv[3], readPx(argv[2]).toGray());
        } else if (cmd == "sum") {
            const auto bytes = readAll(argv[2]);
            const auto *values = reinterpret_cast<const double *>(bytes.data());
            const size_t n = bytes.size() / sizeof(double);
            std::printf("%a %a %a\n", numpySum(values, n), numpyMean(values, n), numpyVar(values, n));
        } else if (cmd == "sumu8") {
            const auto bytes = readAll(argv[2]);
            std::printf("%a %a\n", numpyMeanU8(bytes.data(), bytes.size()), numpyStdU8(bytes.data(), bytes.size()));
        } else if (cmd == "exif") {
            const ExifFields f = readExif(argv[2]);
            auto num = [](const std::optional<double> &v) { return v ? ([&] { char b[40]; std::snprintf(b, sizeof b, "\"%a\"", *v); return std::string(b); })() : std::string("null"); };
            std::printf("{\"capturedAt\":%s,\"camera\":%s,\"exposureBias\":%s,\"exposureTime\":%s,\"fNumber\":%s,"
                        "\"iso\":%s,\"focalLength\":%s,\"exifWidth\":%s,\"exifHeight\":%s,\"kelvin\":%d,\"index\":%s}\n",
                        f.capturedAt ? ("\"" + f.capturedAt->iso() + "\"").c_str() : "null",
                        f.camera ? ("\"" + *f.camera + "\"").c_str() : "null", num(f.exposureBias).c_str(),
                        num(f.exposureTime).c_str(), num(f.fNumber).c_str(), num(f.iso).c_str(), num(f.focalLength).c_str(),
                        f.exifWidth ? std::to_string(*f.exifWidth).c_str() : "null",
                        f.exifHeight ? std::to_string(*f.exifHeight).c_str() : "null", lightSourceKelvin(argv[2]),
                        fileNameIndex(argv[2]) ? std::to_string(*fileNameIndex(argv[2])).c_str() : "null");
        } else if (cmd == "embedpre") {
            int w = 0, h = 0;
            const auto tensor = embedPreprocess(decodeThumb(argv[2], EMBED_LONG_EDGE * 2), w, h);
            std::ofstream out(argv[3], std::ios::binary);
            out.write(reinterpret_cast<const char *>(tensor.data()), static_cast<std::streamsize>(tensor.size() * sizeof(float)));
            std::printf("%d %d\n", w, h);
        } else if (cmd == "embedpost") {
            const auto bytes = readAll(argv[2]);
            std::vector<float> hidden(bytes.size() / sizeof(float));
            std::memcpy(hidden.data(), bytes.data(), hidden.size() * sizeof(float));
            const auto out = embedFromHidden(hidden, std::stoi(argv[3]), std::stoi(argv[4]));
            std::ofstream file(argv[5], std::ios::binary);
            file.write(reinterpret_cast<const char *>(out.data()), static_cast<std::streamsize>(out.size() * sizeof(float)));
        } else if (cmd == "facecrop") {
            FaceBox box{std::stod(argv[3]), std::stod(argv[4]), std::stod(argv[5]), std::stod(argv[6])};
            writePx(argv[7], faceCrop(argv[2], box));
            const auto jpeg = faceCropJpeg(argv[2], box);
            std::ofstream out(argv[8], std::ios::binary);
            out.write(reinterpret_cast<const char *>(jpeg.data()), static_cast<std::streamsize>(jpeg.size()));
        } else if (cmd == "report") {
            std::printf("%s\n", imagingReport(argv[2]).c_str());
        } else if (cmd == "orient") {
            for (int exifValue = 0; exifValue <= 9; ++exifValue)
                for (int rotate = -450; rotate <= 450; rotate += 45)
                    for (int flip = 0; flip <= 1; ++flip)
                        std::printf("c %d %d %d %d\n", exifValue, rotate, flip, composeOrientation(exifValue, rotate, flip));
            for (int total = 0; total <= 9; ++total)
                for (int exifValue = 0; exifValue <= 9; ++exifValue) {
                    const auto t = splitOrientation(total, exifValue);
                    std::printf("s %d %d %d %d\n", total, exifValue, t.first, t.second ? 1 : 0);
                }
        } else if (cmd == "sourceorient") {
            std::printf("%d\n", sourceOrientation(argv[2]));
        } else {
            std::fprintf(stderr, "unknown command %s\n", cmd.c_str());
            return 2;
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
