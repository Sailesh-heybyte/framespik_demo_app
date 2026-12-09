// fpk_probe edit-lc_render_a <op> ...
// consts
// xy <x> <y>
// xyz <rx> <ry> <gx> <gy> <bx> <by> <wx> <wy>
// hsv <deg>
// oklch <deg>
// mul <matrix.px> <rgb.px> <out.px>
// srgb-to-linear <in.px> <out.px>
// linear-to-srgb <in.px> <out.px>
// smooth <edge0> <edge1> <in.px> <out.px>
// blur <sigma> <in.px> <out.px>
// guided <sigma> <eps> <in.px> <out.px>
// oklab-from <in.px> <out.px>
// oklab-to <in.px> <out.px>
// lab-to-lch <in.px> <L.px> <C.px> <H.px>
// lch-to-lab <L.px> <C.px> <H.px> <out.px>
// wrap <in.px> <out.px>
// bands <in.px> <out.px>
// lut <contrast> <whites> <blacks> <out.px>
#include "registry.h"
#include "io.h"

#include "lc_render_a.h"

#include <array>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>

namespace {

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string line;
    std::getline(in, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::istringstream header(line);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    header >> height >> width >> channels >> dtype;
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    if (depth < 0 || height < 0 || width < 0 || channels < 1 || !header) throw std::runtime_error("bad px " + path);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("short px " + path);
    return image;
}

void need(int argc, int last) {
    if (argc <= last) throw std::runtime_error("missing argument");
}

double argD(int argc, char **argv, int index) {
    need(argc, index);
    std::size_t used = 0;
    const double value = std::stod(argv[index], &used);
    if (used == 0 || argv[index][used] != '\0') throw std::runtime_error(std::string("bad number ") + argv[index]);
    return value;
}

std::string hexF32(const float *data, std::size_t n) {
    std::string out;
    fpk::probe::appendFloat32Hex(out, data, n);
    return out;
}

std::string hexF64(const double *data, std::size_t n) {
    std::string out;
    fpk::probe::appendFloat64Hex(out, data, n);
    return out;
}

std::string hexMat(const cv::Mat &matrix) {
    if (matrix.depth() == CV_32F) {
        float values[9];
        for (int i = 0; i < 9; ++i) values[i] = matrix.at<float>(i / 3, i % 3);
        return hexF32(values, 9);
    }
    double values[9];
    for (int i = 0; i < 9; ++i) values[i] = matrix.at<double>(i / 3, i % 3);
    return hexF64(values, 9);
}

void printConsts() {
    using namespace fpk::edit;
    const double greys[] = {GREY, LUT_MIN_EV, LUT_MAX_EV, PI, TAU, CALIB_HUE, CALIB_SAT, BASE_EPS, CLARITY_EPS};
    const char *names[] = {"GREY", "LUT_MIN_EV", "LUT_MAX_EV", "PI", "TAU", "CALIB_HUE", "CALIB_SAT", "BASE_EPS",
                           "CLARITY_EPS"};
    for (int i = 0; i < 9; ++i) std::cout << names[i] << ' ' << hexF64(&greys[i], 1) << '\n';
    std::cout << "LUT_N " << LUT_N << '\n';
    std::cout << "LUMA_2020 " << hexF32(luma2020().data(), 3) << '\n';
    std::cout << "LUMA_SRGB " << hexF32(lumaSrgb().data(), 3) << '\n';
    std::cout << "MIXER_HUES_DEG " << hexF64(MIXER_HUES_DEG, 8) << '\n';
    std::cout << "SRGB_XYZ " << hexMat(srgbXyz()) << '\n';
    std::cout << "REC_XYZ " << hexMat(recXyz()) << '\n';
    std::cout << "XYZ_TO_LMS " << hexMat(xyzToLms()) << '\n';
    std::cout << "LMS_TO_LAB " << hexMat(lmsToLab()) << '\n';
    std::cout << "SRGB_TO_REC " << hexMat(srgbToRec()) << '\n';
    std::cout << "REC_TO_SRGB " << hexMat(recToSrgb()) << '\n';
    std::cout << "TO_LMS " << hexMat(toLms()) << '\n';
    std::cout << "FROM_LMS " << hexMat(fromLms()) << '\n';
    std::cout << "TO_LAB " << hexMat(toLab()) << '\n';
    std::cout << "FROM_LAB " << hexMat(fromLab()) << '\n';
    std::cout << "BAND_HUES " << hexF32(bandHues().data(), 8) << '\n';
    const double skin = skinHue();
    std::cout << "SKIN_HUE " << hexF64(&skin, 1) << '\n';
    std::cout << "MIXER";
    for (int i = 0; i < 8; ++i) std::cout << (i ? "," : " ") << MIXER[i];
    std::cout << '\n';
}

void writeOut(const std::string &path, const cv::Mat &image) { fpk::probe::writePx(path, image); }

}  // namespace

int editLcRenderA(int argc, char **argv) {
    try {
        if (argc < 3 || argv[2] == nullptr) {
            std::cerr << "edit-lc_render_a <op> ...\n";
            return 2;
        }
        const std::string op = argv[2];
        if (op == "consts") {
            printConsts();
            return 0;
        }
        if (op == "xy") {
            const cv::Mat v = fpk::edit::xyXyz(argD(argc, argv, 3), argD(argc, argv, 4));
            double values[3] = {v.at<double>(0, 0), v.at<double>(0, 1), v.at<double>(0, 2)};
            std::cout << hexF64(values, 3) << '\n';
            return 0;
        }
        if (op == "xyz") {
            const std::array<std::pair<double, double>, 3> primaries = {{
                {argD(argc, argv, 3), argD(argc, argv, 4)},
                {argD(argc, argv, 5), argD(argc, argv, 6)},
                {argD(argc, argv, 7), argD(argc, argv, 8)},
            }};
            const cv::Mat m = fpk::edit::rgbToXyz(primaries, {argD(argc, argv, 9), argD(argc, argv, 10)});
            std::cout << hexMat(m) << '\n';
            return 0;
        }
        if (op == "hsv") {
            const cv::Mat rgb = fpk::edit::hsvToRgb(argD(argc, argv, 3));
            float values[3] = {rgb.at<float>(0, 0), rgb.at<float>(0, 1), rgb.at<float>(0, 2)};
            std::cout << hexF32(values, 3) << '\n';
            return 0;
        }
        if (op == "oklch") {
            const double hue = fpk::edit::oklchHue(argD(argc, argv, 3));
            std::cout << hexF64(&hue, 1) << '\n';
            return 0;
        }
        if (op == "mul") {
            need(argc, 5);
            writeOut(argv[5], fpk::edit::mul(readPx(argv[3]), readPx(argv[4])));
            return 0;
        }
        if (op == "srgb-to-linear") {
            need(argc, 4);
            writeOut(argv[4], fpk::edit::srgbToLinear(readPx(argv[3])));
            return 0;
        }
        if (op == "linear-to-srgb") {
            need(argc, 4);
            writeOut(argv[4], fpk::edit::linearToSrgb(readPx(argv[3])));
            return 0;
        }
        if (op == "smooth") {
            need(argc, 6);
            writeOut(argv[6], fpk::edit::smooth(argD(argc, argv, 3), argD(argc, argv, 4), readPx(argv[5])));
            return 0;
        }
        if (op == "blur") {
            need(argc, 5);
            writeOut(argv[5], fpk::edit::blur(readPx(argv[4]), argD(argc, argv, 3)));
            return 0;
        }
        if (op == "guided") {
            need(argc, 6);
            writeOut(argv[6], fpk::edit::guided(readPx(argv[5]), argD(argc, argv, 3), argD(argc, argv, 4)));
            return 0;
        }
        if (op == "oklab-from") {
            need(argc, 4);
            writeOut(argv[4], fpk::edit::oklabFrom2020(readPx(argv[3])));
            return 0;
        }
        if (op == "oklab-to") {
            need(argc, 4);
            writeOut(argv[4], fpk::edit::oklabTo2020(readPx(argv[3])));
            return 0;
        }
        if (op == "lab-to-lch") {
            need(argc, 6);
            const auto parts = fpk::edit::labToLch(readPx(argv[3]));
            writeOut(argv[4], std::get<0>(parts));
            writeOut(argv[5], std::get<1>(parts));
            writeOut(argv[6], std::get<2>(parts));
            return 0;
        }
        if (op == "lch-to-lab") {
            need(argc, 6);
            writeOut(argv[6], fpk::edit::lchToLab(readPx(argv[3]), readPx(argv[4]), readPx(argv[5])));
            return 0;
        }
        if (op == "wrap") {
            need(argc, 4);
            writeOut(argv[4], fpk::edit::wrap(readPx(argv[3])));
            return 0;
        }
        if (op == "bands") {
            need(argc, 4);
            writeOut(argv[4], fpk::edit::bandWeights(readPx(argv[3])));
            return 0;
        }
        if (op == "lut") {
            need(argc, 6);
            writeOut(argv[6], fpk::edit::displayToneLut(argD(argc, argv, 3), argD(argc, argv, 4), argD(argc, argv, 5)));
            return 0;
        }
        std::cerr << "unknown edit-lc_render_a op " << op << '\n';
        return 2;
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-lc_render_a", editLcRenderA);
