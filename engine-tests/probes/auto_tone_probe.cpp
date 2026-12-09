// fpk_probe edit-auto-tone <mode> ...
//
// Floats on stdout are little-endian hex, struct.pack('<d').hex().
// Images are .px (u8 or f32). A mask path of "-" is Python None.
//
//   shown   <u8.px> <stops> <outRgb.px> <outLight.px>
//   intent  <u8.px> <skin|-> <face|-> <scene> <light> <faces> <stops> <grey.px>
//   face    <u8.px> <skin|-> <face|->
//   step    <key> <face> <top> <bright> <clip> <floor> <low> <scene> <light> <faces> <faceTarget> <allowed> <target>
//   measure <f32.px> <skin|-> <face|->
//   preview <u8.px> <skin|-> <face|-> <grey|-> <outU8.px> <outSkin.px> <outFace.px> <outGrey.px>
//   take    <exposure|none> <step>
//   after   <f32.px> <scene> <light> <intent> [key=value ...]
//   tone    <u8.px> <skin|-> <face|-> <scene> <light> <faces> <clipped> <develop|-> [key=value|bias:name=value ...]
//   section <u8.px> <f32.px> <skin|-> <face|-> <scene> <light> <faces> <clipped> <develop|-> [key=value|bias:name=value ...]

#include "auto_tone.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "io.h"
#include "registry.h"

namespace {

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream head(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    head >> height >> width >> channels >> dtype;
    if (!head || height < 0 || width < 0 || channels < 1) throw std::runtime_error("px header " + header);
    int item = 0;
    int depth = 0;
    if (dtype == "u8") {
        item = 1;
        depth = CV_8U;
    } else if (dtype == "f32") {
        item = 4;
        depth = CV_32F;
    } else {
        throw std::runtime_error("px dtype " + dtype);
    }
    const size_t bytes = static_cast<size_t>(height) * static_cast<size_t>(width) * static_cast<size_t>(channels) *
                         static_cast<size_t>(item);
    std::vector<char> body(bytes);
    if (bytes > 0) in.read(body.data(), static_cast<std::streamsize>(bytes));
    if (static_cast<size_t>(in.gcount()) != bytes) throw std::runtime_error("truncated px " + path);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    if (bytes > 0) std::memcpy(image.data, body.data(), bytes);
    return image;
}

cv::Mat readMask(const char *path) {
    if (path == nullptr || std::strcmp(path, "-") == 0) return cv::Mat();
    cv::Mat mask = readPx(path);
    if (mask.type() != CV_8UC1) throw std::runtime_error("mask wants u8 one channel");
    return mask;
}

double parseDouble(const char *text) {
    if (text == nullptr) throw std::runtime_error("missing number");
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text) throw std::runtime_error(std::string("bad number ") + text);
    return value;
}

void printDouble(const char *name, double value) { std::cout << name << ' ' << fpk::probe::hexFloat64(value) << '\n'; }

void printSliders(const std::map<std::string, double> &values) {
    for (const auto &item : values) std::cout << "slider " << item.first << ' ' << fpk::probe::hexFloat64(item.second) << '\n';
}

fpk::edit::WorkCopy workFrom(const cv::Mat &image, const cv::Mat &skin, const cv::Mat &face, const cv::Mat &grey, double clipped,
                             const std::string &develop, const std::map<std::string, double> &bias) {
    fpk::edit::WorkCopy work;
    work.image = image;
    work.skinMask = skin;
    work.faceMask = face;
    work.greyMask = grey;
    work.clipped = clipped;
    work.develop = develop;
    work.bias = bias;
    return work;
}

fpk::edit::SceneReading readingFrom(const std::string &scene, const std::string &light, int faces) {
    fpk::edit::SceneReading reading;
    reading.scene = scene;
    reading.light = light;
    reading.faces = faces;
    return reading;
}

void takeAssignments(int argc, char **argv, int first, std::map<std::string, double> &values, std::map<std::string, double> &bias) {
    for (int i = first; i < argc; ++i) {
        const std::string token = argv[i];
        const std::string prefix = "bias:";
        std::string body = token;
        std::map<std::string, double> *dest = &values;
        if (token.compare(0, prefix.size(), prefix) == 0) {
            body = token.substr(prefix.size());
            dest = &bias;
        }
        const size_t eq = body.find('=');
        if (eq == std::string::npos || eq == 0) throw std::runtime_error("want key=value, got " + token);
        (*dest)[body.substr(0, eq)] = parseDouble(body.c_str() + eq + 1);
    }
}

void writeMask(const std::string &path, const cv::Mat &mask, const char *name) {
    if (mask.empty()) {
        std::cout << name << " none\n";
        return;
    }
    fpk::probe::writePx(path, mask);
    std::cout << name << " px\n";
}

int editAutoTone(int argc, char **argv) {
    if (argc < 3 || argv[2] == nullptr) {
        std::cerr << "usage: fpk_probe edit-auto-tone <shown|intent|face|step|measure|preview|take|after|tone|section> ...\n";
        return 2;
    }
    try {
        const std::string mode = argv[2];
        if (mode == "shown") {
            if (argc < 7) throw std::runtime_error("shown <u8.px> <stops> <outRgb.px> <outLight.px>");
            fpk::edit::WorkCopy work;
            work.image = readPx(argv[3]);
            const fpk::edit::Shown out = fpk::edit::shown(work, parseDouble(argv[4]));
            fpk::probe::writePx(argv[5], out.rgb);
            fpk::probe::writePx(argv[6], out.light);
        } else if (mode == "intent") {
            if (argc < 11) throw std::runtime_error("intent <u8> <skin> <face> <scene> <light> <faces> <stops> <grey.px>");
            const fpk::edit::WorkCopy work = workFrom(readPx(argv[3]), readMask(argv[4]), readMask(argv[5]), cv::Mat(), 0, "", {});
            const fpk::edit::SceneReading reading = readingFrom(argv[6], argv[7], std::atoi(argv[8]));
            const fpk::edit::PictureIntent stats = fpk::edit::pictureIntent(work, reading, parseDouble(argv[9]));
            std::cout << "intent " << stats.intent << '\n';
            printDouble("key", stats.key);
            printDouble("face", stats.face);
            printDouble("clip", stats.clip);
            printDouble("mean", stats.mean);
            fpk::probe::writePx(argv[10], stats.grey);
        } else if (mode == "face") {
            if (argc < 6) throw std::runtime_error("face <u8> <skin> <face>");
            const fpk::edit::WorkCopy work = workFrom(readPx(argv[3]), readMask(argv[4]), readMask(argv[5]), cv::Mat(), 0, "", {});
            fpk::edit::SceneReading reading;
            printDouble("value", fpk::edit::faceTarget(work, reading));
        } else if (mode == "step") {
            if (argc < 16) throw std::runtime_error("step needs 13 numbers and strings");
            fpk::edit::Measure measured;
            measured.key = parseDouble(argv[3]);
            measured.face = parseDouble(argv[4]);
            measured.top = parseDouble(argv[5]);
            measured.bright = parseDouble(argv[6]);
            measured.clip = parseDouble(argv[7]);
            measured.floor = parseDouble(argv[8]);
            measured.low = parseDouble(argv[9]);
            const fpk::edit::SceneReading reading = readingFrom(argv[10], argv[11], std::atoi(argv[12]));
            printDouble("step", fpk::edit::exposureStep(measured, reading, parseDouble(argv[13]), parseDouble(argv[14]),
                                                        parseDouble(argv[15])));
        } else if (mode == "measure") {
            if (argc < 6) throw std::runtime_error("measure <f32> <skin> <face>");
            const cv::Mat rgb = readPx(argv[3]);
            const fpk::edit::WorkCopy work = workFrom(cv::Mat(rgb.rows, rgb.cols, CV_8UC3), readMask(argv[4]), readMask(argv[5]),
                                                      cv::Mat(), 0, "", {});
            const fpk::edit::Measure measured = fpk::edit::measure(rgb, work);
            printDouble("key", measured.key);
            printDouble("face", measured.face);
            printDouble("top", measured.top);
            printDouble("bright", measured.bright);
            printDouble("clip", measured.clip);
            printDouble("floor", measured.floor);
            printDouble("low", measured.low);
        } else if (mode == "preview") {
            if (argc < 11) throw std::runtime_error("preview <u8> <skin> <face> <grey> <outU8> <outSkin> <outFace> <outGrey>");
            fpk::edit::WorkCopy work =
                workFrom(readPx(argv[3]), readMask(argv[4]), readMask(argv[5]), readMask(argv[6]), 0.25, "look=color", {});
            work.whiteNeutral = true;
            const fpk::edit::WorkCopy small = fpk::edit::previewWork(work);
            fpk::probe::writePx(argv[7], small.image);
            writeMask(argv[8], small.skinMask, "skin");
            writeMask(argv[9], small.faceMask, "face");
            writeMask(argv[10], small.greyMask, "grey");
            std::cout << "develop " << small.develop << '\n';
            printDouble("clipped", small.clipped);
            std::cout << "whiteNeutral " << (small.whiteNeutral ? 1 : 0) << '\n';
        } else if (mode == "take") {
            if (argc < 5) throw std::runtime_error("take <exposure|none> <step>");
            std::map<std::string, double> values;
            if (std::strcmp(argv[3], "none") != 0) values["exposure"] = parseDouble(argv[3]);
            fpk::edit::takeExposureStep(values, parseDouble(argv[4]));
            printDouble("exposure", values["exposure"]);
        } else if (mode == "after") {
            if (argc < 7) throw std::runtime_error("after <f32> <scene> <light> <intent> [key=value]");
            std::map<std::string, double> values;
            std::map<std::string, double> bias;
            takeAssignments(argc, argv, 7, values, bias);
            fpk::edit::toneAfter(values, readingFrom(argv[4], argv[5], 0), readPx(argv[3]), argv[6]);
            std::cout << "intent " << argv[6] << '\n';
            printSliders(values);
        } else if (mode == "tone" || mode == "section") {
            if (argc < 11) throw std::runtime_error("tone/section <u8> <rgb-for-section-or-> <skin> <face> ...");
            // tone:   u8 skin face scene light faces clipped develop [assignments]
            // section: u8 f32 skin face scene light faces clipped develop [assignments]
            int cursor = 3;
            const cv::Mat image = readPx(argv[cursor++]);
            cv::Mat prior;
            if (mode == "section") prior = readPx(argv[cursor++]);
            const cv::Mat skin = readMask(argv[cursor++]);
            const cv::Mat face = readMask(argv[cursor++]);
            const std::string scene = argv[cursor++];
            const std::string light = argv[cursor++];
            const int faces = std::atoi(argv[cursor++]);
            const double clipped = parseDouble(argv[cursor++]);
            const std::string develop = std::strcmp(argv[cursor], "-") == 0 ? std::string() : std::string(argv[cursor]);
            ++cursor;
            std::map<std::string, double> values;
            std::map<std::string, double> bias;
            takeAssignments(argc, argv, cursor, values, bias);
            fpk::edit::WorkCopy work = workFrom(image, skin, face, cv::Mat(), clipped, develop, bias);
            const fpk::edit::SceneReading reading = readingFrom(scene, light, faces);
            const std::string intent = mode == "section" ? fpk::edit::toneSection(work, values, reading, prior)
                                                         : fpk::edit::tone(work, values, reading);
            std::cout << "intent " << intent << '\n';
            printSliders(values);
        } else {
            throw std::runtime_error("unknown auto-tone mode " + mode);
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}

FPK_PROBE("edit-auto-tone", editAutoTone);

}  // namespace
