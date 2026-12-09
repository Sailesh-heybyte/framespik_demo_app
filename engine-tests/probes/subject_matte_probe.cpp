// edit-subject_matte: subject_matte.py key, faces, cut, grabcut, forget.
//
//   fpk_probe edit-subject_matte key <in.px>
//   fpk_probe edit-subject_matte grabcut <in.px> <out.px> <boxes>
//   fpk_probe edit-subject_matte cut <in.px> <out.px> <faces> [people.fpkm|-] [detect.fpkm|-] [cascade.xml|-]
//   fpk_probe edit-subject_matte faces <in.px> [detect.fpkm|-] [cascade.xml|-]
//   fpk_probe edit-subject_matte cache <in.px> <out1.px> <out2.px> <out3.px> [people.fpkm|-] [detect.fpkm|-] [cascade.xml|-]
//   fpk_probe edit-subject_matte forget
//
// boxes and faces are "x,y,w,h;x,y,w,h" or "-" for an empty list. Each number is 16
// little-endian hex chars (struct.pack('<d', v).hex()) or a decimal.
// faces uses "none" for the Python default None. "-" for the model or the cascade means unset.
// A .px file is the editing layout from probes/io.h.
#include "registry.h"
#include "io.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "portrait_faces.h"
#include "subject_matte.h"

namespace {

cv::Mat readEditPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream line(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    if (!(line >> height >> width >> channels >> dtype)) throw std::runtime_error("px header wants h w c dtype");
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    if (height < 0 || width < 0 || channels < 1) throw std::runtime_error("px size");
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    if (bytes > 0) in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px truncated " + path);
    return image;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 16 little-endian hex chars (struct.pack('<d', v).hex()) or a decimal.
double parseDouble(const std::string &text) {
    if (text.size() == 16) {
        std::uint64_t bits = 0;
        bool ok = true;
        for (int i = 0; i < 8; ++i) {
            const int hi = hexNibble(text[static_cast<size_t>(i) * 2]);
            const int lo = hexNibble(text[static_cast<size_t>(i) * 2 + 1]);
            if (hi < 0 || lo < 0) {
                ok = false;
                break;
            }
            bits |= static_cast<std::uint64_t>(hi * 16 + lo) << (8 * i);
        }
        if (ok) {
            double value = 0;
            std::memcpy(&value, &bits, sizeof value);
            return value;
        }
    }
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str()) throw std::runtime_error("bad float " + text);
    return value;
}

std::vector<std::array<double, 4>> parseBoxes(const std::string &text) {
    if (text.empty() || text == "-") return {};
    std::vector<std::array<double, 4>> boxes;
    std::string pending;
    auto finish = [&]() {
        if (pending.empty()) return;
        std::array<double, 4> box{};
        int field = 0;
        std::string token;
        for (size_t i = 0; i <= pending.size(); ++i) {
            const bool split = i == pending.size() || pending[i] == ' ';
            if (!split) {
                token.push_back(pending[i]);
                continue;
            }
            if (token.empty()) continue;
            if (field >= 4) throw std::runtime_error("bad box " + pending);
            box[static_cast<size_t>(field)] = parseDouble(token);
            ++field;
            token.clear();
        }
        if (field != 4) throw std::runtime_error("bad box " + pending);
        boxes.push_back(box);
        pending.clear();
    };
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == ';') finish();
        else pending.push_back(text[i] == ',' ? ' ' : text[i]);
    }
    return boxes;
}

const char *argOr(int argc, char **argv, int index, const char *fallback) {
    return index < argc ? argv[index] : fallback;
}

void setOptionalPath(const char *text, void (*set)(const std::string &)) {
    if (text == nullptr || std::strcmp(text, "-") == 0) set("");
    else set(text);
}

void setDetect(const char *model, const char *cascade) {
    setOptionalPath(model, fpk::edit::setFaceDetectPath);
    setOptionalPath(cascade, fpk::edit::setHaarCascadePath);
}

void writeMatte(const std::string &path, const cv::Mat &matte) {
    if (matte.depth() != CV_32F) throw std::runtime_error("matte is not float32");
    fpk::probe::writePx(path, matte);
}

}  // namespace

int editSubjectMatte(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("edit-subject_matte key|grabcut|cut|faces|cache|forget ...");
    const std::string op = argv[2];
    if (op == "key") {
        if (argc < 4) throw std::runtime_error("edit-subject_matte key <in.px>");
        std::cout << fpk::edit::key(readEditPx(argv[3])) << '\n';
    } else if (op == "grabcut") {
        if (argc < 6) throw std::runtime_error("edit-subject_matte grabcut <in.px> <out.px> <boxes>");
        writeMatte(argv[4], fpk::edit::grabcut(readEditPx(argv[3]), parseBoxes(argv[5])));
    } else if (op == "cut") {
        if (argc < 6) throw std::runtime_error("edit-subject_matte cut <in.px> <out.px> <faces> [people] [detect] [cascade]");
        setOptionalPath(argOr(argc, argv, 6, "-"), fpk::edit::setPeopleModelPath);
        setDetect(argOr(argc, argv, 7, "-"), argOr(argc, argv, 8, "-"));
        const std::string faces = argv[5];
        cv::Mat matte;
        if (faces == "none") matte = fpk::edit::cut(readEditPx(argv[3]));
        else matte = fpk::edit::cut(readEditPx(argv[3]), parseBoxes(faces));
        writeMatte(argv[4], matte);
    } else if (op == "faces") {
        if (argc < 4) throw std::runtime_error("edit-subject_matte faces <in.px> [detect] [cascade]");
        setDetect(argOr(argc, argv, 4, "-"), argOr(argc, argv, 5, "-"));
        const auto found = fpk::edit::faces(readEditPx(argv[3]));
        std::cout << "count " << found.size() << '\n';
        for (const auto &box : found) {
            std::cout << fpk::probe::hexFloat64(box[0]) << ' ' << fpk::probe::hexFloat64(box[1]) << ' '
                      << fpk::probe::hexFloat64(box[2]) << ' ' << fpk::probe::hexFloat64(box[3]) << '\n';
        }
    } else if (op == "cache") {
        // cut, cut again (hit), forget, cut. Each GrabCut inside starts from the fresh RNG.
        if (argc < 7) throw std::runtime_error("edit-subject_matte cache <in.px> <out1.px> <out2.px> <out3.px> [people] [detect] [cascade]");
        setOptionalPath(argOr(argc, argv, 7, "-"), fpk::edit::setPeopleModelPath);
        setDetect(argOr(argc, argv, 8, "-"), argOr(argc, argv, 9, "-"));
        const cv::Mat image = readEditPx(argv[3]);
        writeMatte(argv[4], fpk::edit::cut(image));
        writeMatte(argv[5], fpk::edit::cut(image));
        fpk::edit::subjectMatteForget();
        writeMatte(argv[6], fpk::edit::cut(image));
    } else if (op == "forget") {
        fpk::edit::subjectMatteForget();
        std::cout << "ok\n";
    } else {
        throw std::runtime_error("edit-subject_matte key|grabcut|cut|faces|cache|forget");
    }
    return 0;
}

FPK_PROBE("edit-subject_matte", editSubjectMatte);
