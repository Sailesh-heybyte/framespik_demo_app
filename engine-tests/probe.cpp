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
//   fpk_probe faces <rgb.px> <detect> <landmarks|-> <identity|->  → SCRFD raw, album detect, 106 points, ArcFace
//   fpk_probe subjects <photo> <detect> <landmarks> <identity>  → analyze_subjects as JSON
//   fpk_probe analyze <photo> <detect> <landmarks> <identity>   → _analyze_one's FrameRecord as JSON
//   fpk_probe scene <detect> <landmarks> <identity> <scene-embed> <photo>...   → embedVec per photo
//   fpk_probe session <detect> <landmarks> <identity> <scene-embed> <shootType|-> <photo>...   → finish_session JSON
//   fpk_probe app <modelsDir> <recordsDir> <optionsJson> <photo>...   → cullSession via saved records
//   fpk_probe normcrop <rgb.px> <x1 y1 ... x5 y5> <out.px>       → face_align.norm_crop (112)
//   fpk_probe edit-selftest <inputDir> <outDir>                  → case list only, no pixels
//   fpk_probe edit-preset <file.xmp>                             → panel JSON
//   fpk_probe edit-space                                         → working_space float32 bits, little-endian hex
//   fpk_probe edit-curve <text>                                  → spline tables as little-endian hex, or para:s,d,l,h,ss,ms,hs
//   fpk_probe edit-xmp <panel.json> <photo>                      → sidecar packet
//   fpk_probe edit-jpegxmp read <jpeg> | pad <packet> | fit <packet>
//   fpk_probe edit-event peers|scene|balance|skin|finish ...
//   fpk_probe edit-style residual|suggest ...
//   fpk_probe edit-raw <photo>                                   → NOT-PORTED until camera_raw is translated
//   fpk_probe edit-matte                                         → NOT-PORTED until portrait.detect_faces exists
//   fpk_probe edit-corrected                                     → NOT-PORTED until write_corrected exists
//   fpk_probe edit-open <photo> <out.px>                         → edit_source.open_for_edit
//   fpk_probe edit-dehaze <edit-data.bin> <out.f32>              → local_ops.dehaze on a fixed 8x8
//   fpk_probe edit-compose <edit-data.bin> <stages.json> <out.f32>
//   fpk_probe edit-grade <edit-data.bin> <photo> <panel.json> <out.px>
//
// A .px file is "<width> <height> <channels>\n" then the packed pixels.
#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "probes/registry.h"

#include "diagnostics.h"
#include "embed.h"
#include "exif_read.h"
#include "insight.h"
#include "subjects.h"
#include "analyze.h"
#include "scene.h"
#include "session.h"
#include "cull_api.h"
#include <opencv2/imgproc.hpp>
#include "face_crop.h"
#include "measure.h"
#include "orientation.h"
#include "open_image.h"
#include "pil_image.h"
#include "edit_api.h"
#include "edit_source.h"
#include "grade.h"
#include "local_ops.h"
#include "event_memory.h"
#include "style_memory.h"
#include "jpeg_xmp.h"
#include "json_util.h"
#include "json_dump.h"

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

// spaceProbe / curveProbe print each float with %08x of its IEEE word, which is
// the bytes in big-endian order. Compare scripts read struct.pack('<f').hex().
std::string littleEndianFloatText(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t nl = text.find('\n', start);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = text.substr(start, nl - start);
        const auto space = line.find(' ');
        bool hex = space != std::string::npos && ((line.size() - space - 1) % 8) == 0 && space + 1 < line.size();
        if (hex) {
            for (std::size_t k = space + 1; k < line.size(); ++k) {
                if (!std::isxdigit(static_cast<unsigned char>(line[k]))) {
                    hex = false;
                    break;
                }
            }
        }
        if (!hex) {
            out += line;
        } else {
            out.append(line, 0, space + 1);
            for (std::size_t k = space + 1; k < line.size(); k += 8) {
                out.append(line, k + 6, 2);
                out.append(line, k + 4, 2);
                out.append(line, k + 2, 2);
                out.append(line, k, 2);
            }
        }
        if (nl < text.size()) out.push_back('\n');
        if (nl == text.size()) break;
        start = nl + 1;
    }
    return out;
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
        } else if (cmd == "faces") {
            const PilImage rgb = readPx(argv[2]);
            const auto packed = rgb.packed();
            cv::Mat mat(rgb.height(), rgb.width(), CV_8UC3, const_cast<uint8_t *>(packed.data()));
            cv::Mat bgr;
            cv::cvtColor(mat, bgr, cv::COLOR_RGB2BGR);
            const std::string lm = argv[4], id = argv[5];
            fpk::faces::FaceModels models(argv[3], id == "-" ? "" : id, lm == "-" ? "" : lm);
            auto dump = [](const std::vector<fpk::faces::Detection> &dets) {
                std::printf("[");
                for (size_t i = 0; i < dets.size(); ++i) {
                    const auto &d = dets[i];
                    std::printf("%s[\"%a\",\"%a\",\"%a\",\"%a\",\"%a\"", i ? "," : "", d.x1, d.y1, d.x2, d.y2, d.score);
                    for (const auto &p : d.kps) std::printf(",\"%a\",\"%a\"", p.x, p.y);
                    std::printf("]");
                }
                std::printf("]");
            };
            std::printf("{\"raw\":");
            dump(models.scrfdRaw(bgr));
            const auto album = models.detect(bgr, 0.70, true);
            std::printf(",\"album\":");
            dump(album);
            std::printf(",\"landmarks\":");
            const auto points = models.landmarks106(bgr, album);
            if (!points) {
                std::printf("null");
            } else {
                std::printf("[");
                for (size_t i = 0; i < points->size(); ++i) {
                    std::printf("%s[", i ? "," : "");
                    for (size_t k = 0; k < (*points)[i].size(); ++k)
                        std::printf("%s\"%a\",\"%a\"", k ? "," : "", (*points)[i][k].x, (*points)[i][k].y);
                    std::printf("]");
                }
                std::printf("]");
            }
            std::vector<fpk::faces::Kps> kps;
            for (const auto &d : album) kps.push_back(d.kps);
            const auto vecs = models.embed(bgr, kps);
            std::printf(",\"embeddings\":[");
            for (size_t i = 0; i < vecs.size(); ++i) {
                std::printf("%s[", i ? "," : "");
                for (size_t k = 0; k < vecs[i].size(); ++k) std::printf("%s\"%a\"", k ? "," : "", vecs[i][k]);
                std::printf("]");
            }
            std::printf("]}\n");
        } else if (cmd == "subjects") {
            auto [thumb, detect] = decodeForAnalysis(argv[2]);
            auto toMat = [](const PilImage &image) {
                const auto packed = image.packed();
                cv::Mat m(image.height(), image.width(), CV_8UC3);
                std::memcpy(m.data, packed.data(), packed.size());
                return m;
            };
            const cv::Mat rgb = toMat(thumb);
            const cv::Mat det = detect ? toMat(*detect) : cv::Mat();
            fpk::faces::FaceModels models(argv[3], argv[5], argv[4]);
            const auto s = fpk::cull::analyzeSubjects(rgb, argv[2], det, models);
            auto opt = [](const std::optional<double> &v) {
                char b[48];
                if (!v) return std::string("null");
                std::snprintf(b, sizeof b, "%.17g", *v);
                return std::string(b);
            };
            std::printf("{\"faceCount\":%d,\"primaryFaceCount\":%d,\"eyesOpenWeighted\":%.17g,\"lookingStraight\":%.17g,"
                        "\"mouthClosed\":%.17g,\"smileScore\":%s,\"subjectSharp\":%.17g,\"subjectSharpRaw\":%s,"
                        "\"groupEyesOpenRate\":%.17g,\"closedPrimaryCount\":%d,\"colorRich\":%.17g,\"eyeBandMean\":%.17g,"
                        "\"composeScore\":%.17g,\"mainIndex\":%d,\"standing\":[",
                        s.faceCount, s.primaryFaceCount, s.eyesOpenWeighted, s.lookingStraight, s.mouthClosed,
                        opt(s.smileScore).c_str(), s.subjectSharp, opt(s.subjectSharpRaw).c_str(), s.groupEyesOpenRate,
                        s.closedPrimaryCount, s.colorRich, s.eyeBandMean, s.composeScore, s.mainIndex);
            for (size_t i = 0; i < s.standing.size(); ++i) std::printf("%s%d", i ? "," : "", s.standing[i]);
            std::printf("],\"flags\":[");
            for (size_t i = 0; i < s.flags.size(); ++i) std::printf("%s\"%s\"", i ? "," : "", s.flags[i].c_str());
            std::printf("],\"faces\":[");
            for (size_t i = 0; i < s.faces.size(); ++i) {
                const auto &f = s.faces[i];
                std::printf("%s{\"cx\":%.17g,\"cy\":%.17g,\"area\":%.17g,\"eyesOpen\":%.17g,\"eyeClosed\":%s,"
                            "\"eyeUncertain\":%s,\"eyesExcused\":%s,\"glasses\":%s,\"profile\":%s,\"state\":\"%s\","
                            "\"lidOpen\":%s,\"pitch\":%s,\"mouthOpen\":%s,\"looking\":%.17g,\"yaw\":%.17g,"
                            "\"mouthClosed\":%.17g,\"sharpRaw\":%.17g,\"eyeBandMean\":%.17g,\"colorSat\":%.17g,"
                            "\"subjectness\":%.17g,\"weight\":%.17g,\"embedding\":%d}",
                            i ? "," : "", f.cx, f.cy, f.area, f.eyesOpen, f.eyeClosed ? "true" : "false",
                            f.eyeUncertain ? "true" : "false", f.eyesExcused ? "true" : "false", f.glasses ? "true" : "false",
                            f.profile ? "true" : "false", f.eyeSignals.state.c_str(), opt(f.lidOpen).c_str(),
                            opt(f.pitch).c_str(), opt(f.mouthOpen).c_str(), f.looking, f.yaw, f.mouthClosed, f.sharpRaw,
                            f.eyeBandMean, f.colorSat, f.subjectness, f.weight, static_cast<int>(f.embedding.size()));
            }
            std::printf("]}\n");
        } else if (cmd == "app") {
            std::vector<std::string> records;
            for (int i = 5; i < argc; ++i) {
                const std::string photo = argv[i];
                const std::string rec = std::string(argv[3]) + "/" + photo.substr(photo.find_last_of('/') + 1) + ".frame";
                fpk::cull::analyzePhoto(photo, argv[2], rec);
                records.push_back(rec);
            }
            std::printf("%s\n", fpk::cull::cullSession(records, argv[4]).c_str());
        } else if (cmd == "session") {
            fpk::faces::FaceModels models(argv[2], argv[4], argv[3]);
            fpk::cull::SceneEmbedder scene(argv[5]);
            // <shootType>[;duplicates;blinks;focus]
            std::string spec = std::string(argv[6]) == "-" ? "" : argv[6];
            std::vector<std::string> parts;
            size_t at = 0;
            while (true) {
                const size_t semi = spec.find(';', at);
                parts.push_back(spec.substr(at, semi == std::string::npos ? std::string::npos : semi - at));
                if (semi == std::string::npos) break;
                at = semi + 1;
            }
            while (parts.size() < 4) parts.push_back("moderate");
            const std::string shoot = parts[0];
            std::vector<fpk::cull::FrameRecord> frames;
            frames.reserve(argc);
            for (int i = 7; i < argc; ++i) frames.push_back(fpk::cull::analyzeOne(argv[i], models));
            std::vector<fpk::cull::FrameRecord *> refs;
            for (auto &f : frames) refs.push_back(&f);
            scene.embedPending(refs);
            const auto metrics = fpk::cull::CullMetrics::make(parts[1], parts[2], parts[3], shoot);
            std::printf("%s\n", fpk::cull::finishSession(refs, &metrics).c_str());
        } else if (cmd == "scene") {
            fpk::faces::FaceModels models(argv[2], argv[4], argv[3]);
            fpk::cull::SceneEmbedder scene(argv[5]);
            std::vector<fpk::cull::FrameRecord> frames;
            for (int i = 6; i < argc; ++i) frames.push_back(fpk::cull::analyzeOne(argv[i], models));
            std::vector<fpk::cull::FrameRecord *> refs;
            for (auto &f : frames) refs.push_back(&f);
            scene.embedPending(refs);
            std::printf("[");
            for (size_t i = 0; i < frames.size(); ++i) {
                std::printf("%s[", i ? "," : "");
                for (size_t k = 0; k < frames[i].embedVec.size(); ++k) std::printf("%s%.9g", k ? "," : "", frames[i].embedVec[k]);
                std::printf("]");
            }
            std::printf("]\n");
        } else if (cmd == "analyze") {
            fpk::faces::FaceModels models(argv[3], argv[5], argv[4]);
            const auto r = fpk::cull::analyzeOne(argv[2], models);
            auto num = [](double v) { char b[48]; std::snprintf(b, sizeof b, "%.17g", v); return std::string(b); };
            auto opt = [&](const std::optional<double> &v) { return v ? num(*v) : std::string("null"); };
            std::string j = "{";
            auto field = [&](const char *k, const std::string &v) { j += (j.size() > 1 ? "," : ""); j += "\""; j += k; j += "\":" + v; };
            auto b = [](bool v) { return std::string(v ? "true" : "false"); };
            auto list = [](const std::vector<std::string> &v) { std::string o = "["; for (size_t i = 0; i < v.size(); ++i) o += (i ? ",\"" : "\"") + v[i] + "\""; return o + "]"; };
            field("fileName", "\"" + r.fileName + "\"");
            field("fileNameIndex", r.fileNameIndex ? std::to_string(*r.fileNameIndex) : "null");
            field("capturedAt", r.capturedAt ? "\"" + r.capturedAt->iso() + "\"" : "null");
            field("camera", r.camera ? "\"" + *r.camera + "\"" : "null");
            field("width", std::to_string(r.width)); field("height", std::to_string(r.height));
            field("iso", opt(r.iso)); field("exposureTime", opt(r.exposureTime)); field("fNumber", opt(r.fNumber));
            field("ahash", "\"" + std::to_string(r.ahash) + "\""); field("dhash", "\"" + std::to_string(r.dhash) + "\"");
            field("phash", "\"" + std::to_string(r.phash) + "\"");
            field("laplacian", num(r.laplacian)); field("lumaMean", num(r.lumaMean)); field("lumaStd", num(r.lumaStd));
            field("decodeFailed", b(r.decodeFailed)); field("analysisFailed", b(r.analysisFailed));
            field("faceCount", std::to_string(r.faceCount)); field("primaryFaceCount", std::to_string(r.primaryFaceCount));
            for (auto [k, v] : std::vector<std::pair<const char *, double>>{
                     {"eyesOpenWeighted", r.eyesOpenWeighted}, {"lookingStraight", r.lookingStraight}, {"mouthClosed", r.mouthClosed},
                     {"smileScore", r.smileScore}, {"subjectSharp", r.subjectSharp}, {"subjectSharpRaw", r.subjectSharpRaw},
                     {"salientSharp", r.salientSharp}, {"salientBackgroundSharp", r.salientBackgroundSharp},
                     {"salientFocusRatio", r.salientFocusRatio}, {"salientCoverage", r.salientCoverage},
                     {"saliencySharp", r.saliencySharp}, {"saliencyFocusRatio", r.saliencyFocusRatio},
                     {"groupEyesOpenRate", r.groupEyesOpenRate}, {"colorRich", r.colorRich}, {"eyeBandMean", r.eyeBandMean},
                     {"layerScore", r.layerScore}, {"mainEyesOpen", r.mainEyesOpen}, {"mainLooking", r.mainLooking},
                     {"standingEyesMin", r.standingEyesMin}, {"composeScore", r.composeScore}})
                field(k, num(v));
            field("salientFound", b(r.salientFound)); field("missedSubjectFocus", b(r.missedSubjectFocus));
            field("wholeFrameSoft", b(r.wholeFrameSoft)); field("saliencyFound", b(r.saliencyFound));
            field("saliencyMissedFocus", b(r.saliencyMissedFocus)); field("focusRegion", "\"" + r.focusRegion + "\"");
            std::string box = "["; for (size_t i = 0; i < r.salientBox.size(); ++i) box += (i ? "," : "") + std::to_string(r.salientBox[i]); field("salientBox", box + "]");
            field("closedPrimaryCount", std::to_string(r.closedPrimaryCount)); field("layerPassed", std::to_string(r.layerPassed));
            field("layerTotal", std::to_string(r.layerTotal)); field("standingClosedCount", std::to_string(r.standingClosedCount));
            field("flags", list(r.flags)); field("eyeUncertain", b(r.eyeUncertain));
            std::string layers = "["; for (size_t i = 0; i < r.layers.size(); ++i) layers += std::string(i ? "," : "") + "[\"" + r.layers[i].id + "\"," + b(r.layers[i].pass) + "," + num(r.layers[i].score) + "]"; field("layers", layers + "]");
            std::string layout = "["; for (size_t i = 0; i < r.faceLayout.size(); ++i) layout += std::string(i ? "," : "") + "[" + num(r.faceLayout[i][0]) + "," + num(r.faceLayout[i][1]) + "," + num(r.faceLayout[i][2]) + "]"; field("faceLayout", layout + "]");
            std::string maps = "["; for (size_t i = 0; i < r.faceMaps.size(); ++i) { const auto &m = r.faceMaps[i]; maps += std::string(i ? "," : "") + "[" + num(m.x) + "," + num(m.y) + "," + num(m.w) + "," + num(m.h) + "," + b(m.eyesClosed) + "," + b(m.lookingAway) + "," + b(m.blur) + "," + b(m.glasses) + "]"; } field("faceMaps", maps + "]");
            std::string cards = "["; for (size_t i = 0; i < r.faceCards.size(); ++i) { const auto &c = r.faceCards[i]; cards += std::string(i ? "," : "") + "[" + num(c.eyesOpen) + "," + b(c.isMain) + "," + b(c.standing) + "," + num(c.looking) + "]"; } field("faceCards", cards + "]");
            field("identityVec", std::to_string(r.identityVec.size()));
            field("embedThumb", "\"" + std::to_string(r.embedThumbW) + "x" + std::to_string(r.embedThumbH) + ":" + fpk::img::sha256Hex(r.embedThumb).substr(0, 16) + "\"");
            j += "}";
            std::printf("%s\n", j.c_str());
        } else if (cmd == "normcrop") {
            const PilImage rgb = readPx(argv[2]);
            const auto packed = rgb.packed();
            cv::Mat mat(rgb.height(), rgb.width(), CV_8UC3, const_cast<uint8_t *>(packed.data()));
            fpk::faces::Kps kps;
            for (int i = 0; i < 5; ++i) kps[i] = cv::Point2f(std::stof(argv[3 + i * 2]), std::stof(argv[4 + i * 2]));
            const cv::Mat crop = fpk::faces::normCrop(mat, kps, 112);
            writePx(argv[13], PilImage::fromRgb(crop.data, crop.cols, crop.rows, static_cast<int>(crop.step)));
        } else if (cmd == "sourceorient") {
            std::printf("%d\n", sourceOrientation(argv[2]));
        } else if (cmd == "edit-selftest") {
            if (argc < 4) throw std::runtime_error("edit-selftest <inputDir> <outDir>");
            std::printf("%s\n", fpk::edit::editSelfTest(argv[2], argv[3]).c_str());
        } else if (cmd == "edit-preset") {
            if (argc < 3) throw std::runtime_error("edit-preset <file>");
            std::printf("%s\n", fpk::edit::presetPanelJson(argv[2]).c_str());
        } else if (cmd == "edit-space") {
            std::printf("%s", littleEndianFloatText(fpk::edit::spaceProbe()).c_str());
        } else if (cmd == "edit-curve") {
            if (argc < 3) throw std::runtime_error("edit-curve <text>");
            std::printf("%s", littleEndianFloatText(fpk::edit::curveProbe(argv[2])).c_str());
        } else if (cmd == "edit-xmp") {
            if (argc < 4) throw std::runtime_error("edit-xmp <panel.json> <photo>");
            const auto bytes = readAll(argv[2]);
            std::printf("%s", fpk::edit::sidecarText(argv[3], std::string(bytes.begin(), bytes.end())).c_str());
        } else if (cmd == "edit-jpegxmp") {
            if (argc < 4) throw std::runtime_error("edit-jpegxmp read|pad|fit <file>");
            const std::string which = argv[2];
            if (which == "read") {
                std::printf("%s", fpk::edit::jpegReadPacket(argv[3]).c_str());
            } else {
                const auto bytes = readAll(argv[3]);
                const std::string packet(bytes.begin(), bytes.end());
                if (which == "pad") std::printf("%s", fpk::edit::jpegWithoutPadding(packet).c_str());
                else if (which == "fit") {
                    const auto fitted = fpk::edit::jpegFitPacket(packet);
                    for (unsigned char byte : fitted) std::printf("%02x", byte);
                    std::printf("\n");
                } else throw std::runtime_error("edit-jpegxmp read|pad|fit");
            }
        } else if (cmd == "edit-event") {
            if (argc < 4) throw std::runtime_error("edit-event <op> <json> ...");
            const auto bytes = readAll(argv[3]);
            const auto store = fpk::editjson::parseJson(std::string(bytes.begin(), bytes.end()));
            const std::string op = argv[2];
            auto optional = [](const char *text) -> const fpk::editjson::Json * {
                static fpk::editjson::Json number;
                static fpk::editjson::Json cast;
                if (!text || std::string(text) == "-") return nullptr;
                const std::string body = text;
                const auto comma = body.find(',');
                if (comma == std::string::npos) {
                    number.type = fpk::editjson::Json::Type::Number;
                    number.n = std::strtod(text, nullptr);
                    return &number;
                }
                cast.type = fpk::editjson::Json::Type::Array;
                fpk::editjson::Json a;
                a.type = fpk::editjson::Json::Type::Number;
                a.n = std::strtod(body.c_str(), nullptr);
                fpk::editjson::Json b = a;
                b.n = std::strtod(body.c_str() + comma + 1, nullptr);
                cast.a = {a, b};
                return &cast;
            };
            if ((op == "peers" || op == "scene") && argc < 8) throw std::runtime_error("edit-event peers|scene <json> <name> <light> <stamp|-> <cast|->");
            if (op == "peers") {
                std::printf("%s\n", fpk::edit::dumpJson(fpk::edit::eventPeers(store, argv[4], argv[5], optional(argv[6]), optional(argv[7]))).c_str());
            } else if (op == "scene") {
                std::printf("%s\n", fpk::edit::eventSceneLight(store, argv[4], argv[5], optional(argv[6]), optional(argv[7])).c_str());
            } else if (op == "balance") std::printf("%s\n", fpk::edit::dumpJson(fpk::edit::eventBalanceAnchor(store)).c_str());
            else if (op == "skin") std::printf("%s\n", fpk::edit::dumpJson(fpk::edit::eventSkinAnchor(store)).c_str());
            else if (op == "finish") std::printf("%s\n", fpk::edit::dumpJson(fpk::edit::eventFinishAnchor(store)).c_str());
            else throw std::runtime_error("edit-event peers|scene|balance|skin|finish");
        } else if (cmd == "edit-style") {
            if (argc < 5) throw std::runtime_error("edit-style residual|suggest ...");
            const auto first = readAll(argv[3]);
            const auto second = readAll(argv[4]);
            const auto left = fpk::editjson::parseJson(std::string(first.begin(), first.end()));
            const auto right = fpk::editjson::parseJson(std::string(second.begin(), second.end()));
            if (std::string(argv[2]) == "residual") {
                std::printf("%s\n", fpk::edit::dumpJson(fpk::edit::styleResidual(left, right, argc > 5 && std::string(argv[5]) == "1")).c_str());
            } else if (std::string(argv[2]) == "suggest") {
                if (argc < 6) throw std::runtime_error("edit-style suggest <store.json> <features.json> <light> [skip]");
                std::printf("%s\n", fpk::edit::dumpJson(fpk::edit::styleSuggest(left, right, argv[5], argc > 6 ? argv[6] : "")).c_str());
            } else throw std::runtime_error("edit-style residual|suggest");
        } else if (cmd == "edit-raw") {
            std::printf("NOT-PORTED camera_raw pipeline.py develop() and raw_decode.py are not translated\n");
        } else if (cmd == "edit-matte") {
            std::printf("NOT-PORTED portrait.py detect_faces is not translated, so subject_matte GrabCut is not compared\n");
        } else if (cmd == "edit-corrected") {
            std::printf("NOT-PORTED auto_color.write_corrected is not translated (apply_portrait and plan_for_pixels are unread)\n");
        } else if (cmd == "edit-open") {
            if (argc < 4) throw std::runtime_error("edit-open <photo> <out.px>");
            int edge = 0;
            cv::Mat opened = fpk::edit::openForEdit(argv[2], 0, "color", &edge, nullptr).clone();
            cv::Mat eight;
            if (opened.type() == CV_8UC3) eight = opened;
            else if (opened.type() == CV_32FC3) {
                eight.create(opened.size(), CV_8UC3);
                for (int y = 0; y < opened.rows; ++y) {
                    const cv::Vec3f *in = opened.ptr<cv::Vec3f>(y);
                    cv::Vec3b *o = eight.ptr<cv::Vec3b>(y);
                    for (int x = 0; x < opened.cols; ++x)
                        for (int c = 0; c < 3; ++c) {
                            const float v = std::min(1.f, std::max(0.f, in[x][c]));
                            o[x][c] = static_cast<unsigned char>(std::nearbyint(v * 255.f));
                        }
                }
            } else throw std::runtime_error("edit-open picture is not RGB");
            writePx(argv[3], PilImage::fromRgb(eight.data, eight.cols, eight.rows, static_cast<int>(eight.step)));
        } else if (cmd == "edit-dehaze") {
            if (argc < 4) throw std::runtime_error("edit-dehaze <edit-data.bin> <out.f32>");
            fpk::edit::setEditDataPath(argv[2]);
            cv::Mat rgb(8, 8, CV_32FC3);
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x)
                    rgb.at<cv::Vec3f>(y, x) = cv::Vec3f(x / 7.f, y / 7.f, 0.25f);
            const cv::Mat out = fpk::edit::dehaze(rgb, 0.5f, "srgb");
            std::ofstream file(argv[3], std::ios::binary);
            if (!file) throw std::runtime_error("edit-dehaze could not write");
            for (int y = 0; y < out.rows; ++y) file.write(reinterpret_cast<const char *>(out.ptr<cv::Vec3f>(y)), out.cols * 3 * sizeof(float));
        } else if (cmd == "edit-compose") {
            if (argc < 5) throw std::runtime_error("edit-compose <edit-data.bin> <stages.json> <out.f32>");
            fpk::edit::setEditDataPath(argv[2]);
            const auto text = readAll(argv[3]);
            if (!fpk::edit::writeComposedLut(std::string(text.begin(), text.end()), argv[4]))
                throw std::runtime_error("edit-compose could not write the table");
        } else if (cmd == "edit-grade") {
            if (argc < 6) throw std::runtime_error("edit-grade <edit-data.bin> <photo> <panel.json> <out.px>");
            fpk::edit::setEditDataPath(argv[2]);
            const auto text = readAll(argv[4]);
            int edge = 0;
            cv::Mat rgb = fpk::edit::openForEdit(argv[3], 0, "color", &edge, nullptr);
            cv::Mat graded = fpk::edit::applyGrade(rgb, fpk::editjson::parseJson(std::string(text.begin(), text.end())), "", "", edge).clone();
            if (graded.type() != CV_8UC3) throw std::runtime_error("edit-grade output is not 8-bit RGB");
            writePx(argv[5], PilImage::fromRgb(graded.data, graded.cols, graded.rows, static_cast<int>(graded.step)));
        } else {
            int status = 2;
            if (fpk::probe::dispatch(argc, argv, status)) return status;
            std::fprintf(stderr, "unknown command %s\n", cmd.c_str());
            return 2;
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
