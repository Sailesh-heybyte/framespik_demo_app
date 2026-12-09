// Host probe for scene_map.py. Floats are little-endian hex. Images are .px.
#include "registry.h"
#include "io.h"

#include "scene_map.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace {

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    std::istringstream line(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    line >> height >> width >> channels >> dtype;
    if (!line || height < 1 || width < 1 || channels < 1) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    in.read(reinterpret_cast<char *>(image.data), static_cast<std::streamsize>(image.total() * image.elemSize()));
    if (!in) throw std::runtime_error("px short " + path);
    return image;
}

void writeText(const std::string &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    out << text;
}

bool take(int &i, int argc, char **argv, std::string &out) {
    if (i + 1 >= argc) return false;
    out = argv[++i];
    return true;
}

std::vector<double> four(const std::string &text) {
    std::string copy = text;
    for (char &ch : copy)
        if (ch == ',') ch = ' ';
    std::istringstream line(copy);
    std::vector<double> values(4);
    for (double &value : values) {
        if (!(line >> value)) throw std::runtime_error("box wants x,y,w,h");
    }
    return values;
}

void writeValues(const std::string &path, const fpk::edit::SceneMap &map) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    for (const auto &item : map.regions) {
        const fpk::edit::Region &region = item.second;
        const auto field = [&](const char *name, double value) {
            out << "region\t" << item.first << '\t' << name << '\t' << fpk::probe::hexFloat64(value) << '\n';
        };
        field("share", region.share);
        field("lightness", region.lightness);
        field("spread", region.spread);
        field("a", region.a);
        field("b", region.b);
        field("hue", region.hue);
        field("clippedWhite", region.clippedWhite);
        field("crushedBlack", region.crushedBlack);
        out << "region\t" << item.first << "\tsource\t" << region.source << '\n';
        field("confidence", region.confidence);
    }
    for (std::size_t i = 0; i < map.palette.size(); ++i) {
        const fpk::edit::Swatch &swatch = map.palette[i];
        const auto field = [&](const char *name, double value) {
            out << "swatch\t" << i << '\t' << name << '\t' << fpk::probe::hexFloat64(value) << '\n';
        };
        field("lightness", swatch.lightness);
        field("a", swatch.a);
        field("b", swatch.b);
        field("share", swatch.share);
        out << "swatch\t" << i << "\tregion\t" << swatch.region << '\n';
        out << "swatch\t" << i << "\trelation\t" << swatch.relation << '\n';
    }
    if (map.ev) out << "ev\t" << fpk::probe::hexFloat64(*map.ev) << '\n';
    else out << "ev\tnone\n";
    if (!map.mainBox) {
        out << "main\tnone\n";
    } else {
        out << "main\tleft\t" << fpk::probe::hexFloat64(map.mainBox->left) << '\n';
        out << "main\ttop\t" << fpk::probe::hexFloat64(map.mainBox->top) << '\n';
        out << "main\right\t" << fpk::probe::hexFloat64(map.mainBox->right) << '\n';
        out << "main\tbottom\t" << fpk::probe::hexFloat64(map.mainBox->bottom) << '\n';
        out << "main\tfeather\t" << map.mainBox->feather << '\n';
    }
}

void writeMasks(const std::filesystem::path &dir, const std::string &prefix, const fpk::edit::SceneMap &map) {
    for (const auto &item : map.masks)
        fpk::probe::writePx((dir / (prefix + item.first + ".px")).string(), item.second);
}

int readCommand(int argc, char **argv) {
    if (argc < 5) {
        std::cerr << "usage: edit-scene-map read <image.px> <out-dir> [--box x,y,w,h] [--path file] [--event dir] [--provider name] [--twice]\n";
        return 2;
    }
    const cv::Mat image = readPx(argv[3]);
    const std::filesystem::path out(argv[4]);
    std::filesystem::create_directories(out);
    std::vector<cv::Rect> boxes;
    const std::string *path = nullptr;
    const std::string *eventDir = nullptr;
    std::string pathText, eventText;
    std::vector<std::string> providers;
    bool twice = false;
    for (int i = 5; i < argc; ++i) {
        const std::string flag = argv[i];
        if (flag == "--box") {
            std::string text;
            if (!take(i, argc, argv, text)) return 2;
            const std::vector<double> value = four(text);
            boxes.emplace_back(static_cast<int>(value[0]), static_cast<int>(value[1]), static_cast<int>(value[2]), static_cast<int>(value[3]));
        } else if (flag == "--path") {
            if (!take(i, argc, argv, pathText)) return 2;
            path = &pathText;
        } else if (flag == "--event") {
            if (!take(i, argc, argv, eventText)) return 2;
            eventDir = &eventText;
        } else if (flag == "--provider") {
            std::string name;
            if (!take(i, argc, argv, name)) return 2;
            providers.push_back(name);
        } else if (flag == "--twice") {
            twice = true;
        } else {
            std::cerr << "unknown flag " << flag << '\n';
            return 2;
        }
    }
    cv::setRNGSeed(0);
    const std::vector<cv::Rect> *faces = boxes.empty() ? nullptr : &boxes;
    const std::vector<std::string> *providerList = providers.empty() ? nullptr : &providers;
    const fpk::edit::SceneMap first = fpk::edit::read(image, faces, path, eventDir, providerList);
    writeText((out / "scene.json").string(), first.asDict());
    writeValues((out / "values.txt").string(), first);
    writeMasks(out, "mask_", first);
    if (twice) {
        const fpk::edit::SceneMap second = fpk::edit::read(image, faces, path, eventDir, providerList);
        writeText((out / "scene2.json").string(), second.asDict());
        writeValues((out / "values2.txt").string(), second);
        writeMasks(out, "mask2_", second);
    }
    std::cout << "OK\n";
    return 0;
}

int acceptCommand(int argc, char **argv) {
    if (argc < 7) {
        std::cerr << "usage: edit-scene-map accept <prob.px> <width> <height> <out-dir> [--box x,y,w,h]\n";
        return 2;
    }
    const cv::Mat probabilities = readPx(argv[3]);
    const int width = std::stoi(argv[4]);
    const int height = std::stoi(argv[5]);
    const std::filesystem::path out(argv[6]);
    std::filesystem::create_directories(out);
    std::vector<fpk::edit::FaceBox> faces;
    for (int i = 7; i < argc; ++i) {
        if (std::string(argv[i]) != "--box") {
            std::cerr << "unknown flag " << argv[i] << '\n';
            return 2;
        }
        std::string text;
        if (!take(i, argc, argv, text)) return 2;
        const std::vector<double> value = four(text);
        faces.push_back(fpk::edit::FaceBox{value[0], value[1], value[2], value[3]});
    }
    const auto accepted = fpk::edit::accept(probabilities, faces, width, height);
    fpk::probe::writePx((out / "accepted.px").string(), accepted.first);
    writeText((out / "decisions.json").string(), fpk::edit::decisionsJson(accepted.second));
    std::cout << "OK\n";
    return 0;
}

std::map<std::string, cv::Mat> masksFrom(int argc, char **argv, int &i, const std::string &flag) {
    std::map<std::string, cv::Mat> masks;
    for (; i < argc; ++i) {
        if (std::string(argv[i]) != flag) break;
        std::string spec;
        if (!take(i, argc, argv, spec)) throw std::runtime_error("mask wants name=file.px");
        const auto at = spec.find('=');
        if (at == std::string::npos) throw std::runtime_error("mask wants name=file.px");
        masks.emplace(spec.substr(0, at), readPx(spec.substr(at + 1)));
    }
    return masks;
}

int recallCommand(int argc, char **argv) {
    if (argc < 6) {
        std::cerr << "usage: edit-scene-map recall <rgb.px> <name> <out.px> --mask name=file.px ...\n";
        return 2;
    }
    const cv::Mat rgb = readPx(argv[3]);
    const std::string name = argv[4];
    const std::string out = argv[5];
    int i = 6;
    fpk::edit::remember(rgb, masksFrom(argc, argv, i, "--mask"));
    const cv::Mat found = fpk::edit::recall(rgb, name);
    if (found.empty()) {
        std::cout << "NONE\n";
        return 0;
    }
    fpk::probe::writePx(out, found);
    std::cout << "OK\n";
    return 0;
}

int recallTwoCommand(int argc, char **argv) {
    if (argc < 8) {
        std::cerr << "usage: edit-scene-map recall-two <rgb1.px> <rgb2.px> <name> <out1.px> <out2.px> --a name=file.px ... --b name=file.px ...\n";
        return 2;
    }
    const cv::Mat first = readPx(argv[3]);
    const cv::Mat second = readPx(argv[4]);
    const std::string name = argv[5];
    int i = 8;
    fpk::edit::remember(first, masksFrom(argc, argv, i, "--a"));
    if (i >= argc || std::string(argv[i]) != "--b") {
        std::cerr << "recall-two wants --b after --a\n";
        return 2;
    }
    fpk::edit::remember(second, masksFrom(argc, argv, i, "--b"));
    const cv::Mat back = fpk::edit::recall(first, name);
    const cv::Mat front = fpk::edit::recall(second, name);
    if (back.empty() || front.empty()) {
        std::cout << "NONE\n";
        return 0;
    }
    fpk::probe::writePx(argv[6], back);
    fpk::probe::writePx(argv[7], front);
    std::cout << "OK\n";
    return 0;
}

int personCommand(int argc, char **argv) {
    if (argc < 5) {
        std::cerr << "usage: edit-scene-map person <rgb.px> <out.px> [--frac x,y,w,h]\n";
        return 2;
    }
    const cv::Mat rgb = readPx(argv[3]);
    std::vector<cv::Rect2d> faces;
    for (int i = 5; i < argc; ++i) {
        if (std::string(argv[i]) != "--frac") {
            std::cerr << "unknown flag " << argv[i] << '\n';
            return 2;
        }
        std::string text;
        if (!take(i, argc, argv, text)) return 2;
        const std::vector<double> value = four(text);
        faces.emplace_back(value[0], value[1], value[2], value[3]);
    }
    try {
        const cv::Mat mask = fpk::edit::personMatte(rgb, faces.empty() ? nullptr : &faces);
        fpk::probe::writePx(argv[4], mask);
        std::cout << "OK\n";
        return 0;
    } catch (const std::runtime_error &error) {
        if (std::string(error.what()) == "scene_map::person_matte") {
            std::cout << "NONE\n";
            return 0;
        }
        throw;
    }
}

int evCommand(int argc, char **argv) {
    if (argc < 4) {
        std::cerr << "usage: edit-scene-map ev <photo>\n";
        return 2;
    }
    const std::optional<double> value = fpk::edit::exposureValue(argv[3]);
    if (!value) std::cout << "none\n";
    else std::cout << fpk::probe::hexFloat64(*value) << '\n';
    return 0;
}

}  // namespace

int editSceneMap(int argc, char **argv) {
    try {
        if (argc < 3) {
            std::cerr << "usage: edit-scene-map read|accept|recall|recall-two|person|ev ...\n";
            return 2;
        }
        const std::string command = argv[2];
        if (command == "read") return readCommand(argc, argv);
        if (command == "accept") return acceptCommand(argc, argv);
        if (command == "recall") return recallCommand(argc, argv);
        if (command == "recall-two") return recallTwoCommand(argc, argv);
        if (command == "person") return personCommand(argc, argv);
        if (command == "ev") return evCommand(argc, argv);
        std::cerr << "unknown scene-map command " << command << '\n';
        return 2;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-scene-map", editSceneMap);
