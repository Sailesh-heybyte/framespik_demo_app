// Probe for grade.py `_engine_develop` and the stages it calls.
// Floats on the command line and in the develop request are little-endian hex
// (struct.pack('<d', value).hex()). Images are .px files.

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "grade_engine.h"
#include "io.h"
#include "registry.h"

namespace {

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream line(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    line >> height >> width >> channels >> dtype;
    if (!line || height < 0 || width < 0 || channels < 1) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    const int type = CV_MAKETYPE(depth, channels);
    cv::Mat image(height, width, type);
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px short " + path);
    return image;
}

double hexF64(const std::string &hex) {
    if (hex.size() != 16) throw std::runtime_error("float64 hex " + hex);
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const unsigned byte = std::stoul(hex.substr(static_cast<size_t>(i) * 2, 2), nullptr, 16);
        bits |= static_cast<std::uint64_t>(byte) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::vector<float> readTable(const std::string &path) {
    const cv::Mat image = readPx(path);
    if (image.depth() != CV_32F) throw std::runtime_error("table is not f32");
    std::vector<float> out(image.total() * static_cast<size_t>(image.channels()));
    if (image.isContinuous()) {
        std::memcpy(out.data(), image.data, out.size() * sizeof(float));
        return out;
    }
    size_t at = 0;
    for (int y = 0; y < image.rows; ++y) {
        const float *row = image.ptr<float>(y);
        const size_t n = static_cast<size_t>(image.cols * image.channels());
        std::memcpy(out.data() + at, row, n * sizeof(float));
        at += n;
    }
    return out;
}

fpk::edit::BakedLut readLut(int size, const std::string &path) {
    const cv::Mat tiles = readPx(path);
    if (tiles.type() != CV_32FC3 || tiles.rows != size || tiles.cols != size * size)
        throw std::runtime_error("lut tiles do not match size");
    fpk::edit::BakedLut lut;
    lut.size = size;
    lut.tiles = tiles;
    return lut;
}

void writeImage(const std::string &path, const cv::Mat &image) { fpk::probe::writePx(path, image); }

std::vector<std::string> argsFrom(int argc, char **argv, int first) {
    std::vector<std::string> out;
    for (int i = first; i < argc; ++i) out.emplace_back(argv[i]);
    return out;
}

double argF(const std::vector<std::string> &args, size_t index) {
    if (index >= args.size()) throw std::runtime_error("missing float");
    return hexF64(args[index]);
}

int runStage(const std::vector<std::string> &args) {
    // stage <name> <in.px> <out.px> [float64 hex...]
    if (args.size() < 3) throw std::runtime_error("stage needs name, in, out");
    const std::string &name = args[0];
    const cv::Mat in = readPx(args[1]);
    const std::string &outPath = args[2];
    std::vector<std::string> num(args.begin() + 3, args.end());
    cv::Mat out;
    if (name == "luma") out = fpk::edit::luma(in);
    else if (name == "to-linear") out = fpk::edit::gradeEngineToLinear(in);
    else if (name == "to-srgb") out = fpk::edit::toSrgb(in);
    else if (name == "balance") out = fpk::edit::balance(in, argF(num, 0), argF(num, 1));
    else if (name == "exposure") out = fpk::edit::exposure(in, argF(num, 0));
    else if (name == "smoothstep") out = fpk::edit::gradeEngineSmoothstep(argF(num, 0), argF(num, 1), in);
    else if (name == "tone")
        out = fpk::edit::tone(in, argF(num, 0), argF(num, 1), argF(num, 2), argF(num, 3), argF(num, 4));
    else if (name == "fade") out = fpk::edit::fade(in, argF(num, 0));
    else if (name == "clarity") out = fpk::edit::clarity(in, argF(num, 0));
    else if (name == "colour") out = fpk::edit::colour(in, argF(num, 0), argF(num, 1));
    else if (name == "texture") out = fpk::edit::texture(in, argF(num, 0));
    else if (name == "dehaze") out = fpk::edit::dehaze(in, argF(num, 0));
    else if (name == "split-tone") out = fpk::edit::splitTone(in, argF(num, 0), argF(num, 1));
    else if (name == "band-weight") out = fpk::edit::bandWeight(in, argF(num, 0));
    else if (name == "to-hsv") {
        cv::Mat hue, sat, val;
        fpk::edit::toHsv(in, hue, sat, val);
        out = cv::Mat(in.rows, in.cols, CV_32FC3);
        for (int y = 0; y < in.rows; ++y) {
            const float *h = hue.ptr<float>(y);
            const float *s = sat.ptr<float>(y);
            const float *v = val.ptr<float>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < in.cols; ++x) o[x] = cv::Vec3f(h[x], s[x], v[x]);
        }
    } else if (name == "from-hsv") {
        if (in.type() != CV_32FC3) throw std::runtime_error("from-hsv wants hue, sat, val in three channels");
        cv::Mat hue(in.rows, in.cols, CV_32F), sat(in.rows, in.cols, CV_32F), val(in.rows, in.cols, CV_32F);
        for (int y = 0; y < in.rows; ++y) {
            const cv::Vec3f *p = in.ptr<cv::Vec3f>(y);
            float *h = hue.ptr<float>(y);
            float *s = sat.ptr<float>(y);
            float *v = val.ptr<float>(y);
            for (int x = 0; x < in.cols; ++x) {
                h[x] = p[x][0];
                s[x] = p[x][1];
                v[x] = p[x][2];
            }
        }
        out = fpk::edit::fromHsv(hue, sat, val);
    } else if (name == "monochrome") {
        std::vector<double> mixer;
        for (size_t i = 1; i < num.size(); ++i) mixer.push_back(hexF64(num[i]));
        out = fpk::edit::monochrome(in, mixer, argF(num, 0));
    } else if (name == "hsl") {
        std::vector<fpk::edit::HslRow> rows;
        for (size_t i = 1; i + 3 < num.size(); i += 4) {
            fpk::edit::HslRow row;
            row.first = num[i];
            row.second = {hexF64(num[i + 1]), hexF64(num[i + 2]), hexF64(num[i + 3])};
            rows.push_back(row);
        }
        out = fpk::edit::hsl(in, &rows, argF(num, 0));
    } else if (name == "wheels") {
        fpk::edit::EngineWheels spec;
        spec.present = true;
        spec.blend = argF(num, 1);
        spec.balance = argF(num, 2);
        for (size_t i = 3; i + 3 < num.size(); i += 4) {
            fpk::edit::EngineWheel region;
            region.name = num[i];
            region.hue = hexF64(num[i + 1]);
            region.sat = hexF64(num[i + 2]);
            region.lum = hexF64(num[i + 3]);
            spec.regions.push_back(region);
        }
        out = fpk::edit::wheels(in, &spec, argF(num, 0));
    } else if (name == "calibration") {
        std::vector<double> values;
        for (size_t i = 1; i < num.size(); ++i) values.push_back(hexF64(num[i]));
        out = fpk::edit::calibration(in, &values, argF(num, 0));
    } else {
        throw std::runtime_error("unknown stage " + name);
    }
    writeImage(outPath, out);
    return 0;
}

struct DevelopRequest {
    double scale = 1;
    bool mono = false;
    std::map<std::string, double> amount;
    std::vector<fpk::edit::HslRow> hsl;
    bool hasHsl = false;
    fpk::edit::EngineExtra extra;
    fpk::edit::EngineSpec spec;
    std::map<std::string, std::vector<float>> tables;
    std::vector<double> cal;
    bool hasCal = false;
    fpk::edit::EngineLayer layer;
    bool hasLayer = false;
};

DevelopRequest readRequest(const std::string &path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("could not read " + path);
    DevelopRequest req;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        std::string key;
        row >> key;
        if (key == "scale") {
            std::string hex;
            row >> hex;
            req.scale = hexF64(hex);
        } else if (key == "mono") {
            int flag = 0;
            row >> flag;
            req.mono = flag != 0;
        } else if (key == "amount") {
            std::string name, hex;
            row >> name >> hex;
            req.amount[name] = hexF64(hex);
        } else if (key == "hsl") {
            std::string color, a, b, c;
            row >> color >> a >> b >> c;
            req.hsl.push_back({color, {hexF64(a), hexF64(b), hexF64(c)}});
            req.hasHsl = true;
        } else if (key == "mixer") {
            std::string band, hex;
            row >> band >> hex;
            req.extra.mixer[band] = hexF64(hex);
        } else if (key == "spec-mono") {
            std::string token;
            std::vector<double> values;
            while (row >> token) values.push_back(hexF64(token));
            req.spec.mono = values;
        } else if (key == "cal") {
            std::string token;
            while (row >> token) req.cal.push_back(hexF64(token));
            req.hasCal = true;
        } else if (key == "extra-blend") {
            std::string hex;
            row >> hex;
            req.extra.wheels.present = true;
            req.extra.wheels.blend = hexF64(hex);
        } else if (key == "extra-balance") {
            std::string hex;
            row >> hex;
            req.extra.wheels.present = true;
            req.extra.wheels.balance = hexF64(hex);
        } else if (key == "extra-wheel") {
            std::string name, a, b, c;
            row >> name >> a >> b >> c;
            req.extra.wheels.present = true;
            req.extra.wheels.regions.push_back({name, hexF64(a), hexF64(b), hexF64(c)});
        } else if (key == "spec-blend") {
            std::string hex;
            row >> hex;
            req.spec.wheels.present = true;
            req.spec.wheels.blend = hexF64(hex);
        } else if (key == "spec-balance") {
            std::string hex;
            row >> hex;
            req.spec.wheels.present = true;
            req.spec.wheels.balance = hexF64(hex);
        } else if (key == "spec-wheel") {
            std::string name, a, b, c;
            row >> name >> a >> b >> c;
            req.spec.wheels.present = true;
            req.spec.wheels.regions.push_back({name, hexF64(a), hexF64(b), hexF64(c)});
        } else if (key == "extra-table" || key == "table") {
            std::string channel, file;
            row >> channel >> file;
            auto &dest = key == "extra-table" ? req.extra.tables : req.tables;
            dest[channel] = readTable(file);
        } else if (key == "look" || key == "rgb") {
            int size = 0;
            std::string file;
            row >> size >> file;
            fpk::edit::BakedLut lut = readLut(size, file);
            req.hasLayer = true;
            if (key == "look") req.layer.lookLut = lut;
            else req.layer.rgbLut = lut;
        } else {
            throw std::runtime_error("unknown request line " + key);
        }
    }
    return req;
}

int runDevelop(const std::string &inPath, const std::string &outPath, const std::string &requestPath) {
    const DevelopRequest req = readRequest(requestPath);
    const cv::Mat in = readPx(inPath);
    const std::vector<fpk::edit::HslRow> *hsl = req.hasHsl ? &req.hsl : nullptr;
    const std::vector<double> *cal = req.hasCal ? &req.cal : nullptr;
    const fpk::edit::EngineLayer *layer = req.hasLayer ? &req.layer : nullptr;
    const cv::Mat out = fpk::edit::engineDevelop(in, req.amount, layer, req.extra, req.spec, req.tables, cal, hsl, req.mono,
                                                 req.scale);
    writeImage(outPath, out);
    return 0;
}

void printF32(const std::array<float, 3> &values) {
    for (float value : values) std::cout << fpk::probe::hexFloat32(value);
    std::cout << '\n';
}

void printF64(const std::vector<double> &values) {
    for (double value : values) std::cout << fpk::probe::hexFloat64(value);
    std::cout << '\n';
}

}  // namespace

int editGradeEngine(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("usage: edit-grade_engine <stage|develop|pure|merged-mixer|guard-throw|guard-shape|guard-stop> ...");
        const std::string cmd = argv[2];
        if (cmd == "stage") return runStage(argsFrom(argc, argv, 3));
        if (cmd == "develop") {
            if (argc < 6) throw std::runtime_error("develop needs in, out, request");
            return runDevelop(argv[3], argv[4], argv[5]);
        }
        if (cmd == "pure") {
            if (argc < 4) throw std::runtime_error("pure needs a float64 hex hue");
            printF32(fpk::edit::pure(hexF64(argv[3])));
            return 0;
        }
        if (cmd == "merged-mixer") {
            if (argc < 4) throw std::runtime_error("merged-mixer needs none|empty|values");
            const std::string mode = argv[3];
            const std::vector<double> *own = nullptr;
            std::vector<double> owned;
            std::map<std::string, double> profile;
            int index = 4;
            if (mode == "none") {
                own = nullptr;
            } else if (mode == "empty") {
                own = &owned;
            } else if (mode == "values") {
                if (argc < 5) throw std::runtime_error("values needs a count");
                const int count = std::stoi(argv[4]);
                index = 5;
                for (int i = 0; i < count; ++i) owned.push_back(hexF64(argv[index++]));
                own = &owned;
            } else {
                throw std::runtime_error("merged-mixer mode");
            }
            while (index + 1 < argc) {
                profile[argv[index]] = hexF64(argv[index + 1]);
                index += 2;
            }
            printF64(fpk::edit::mergedMixer(own, profile));
            return 0;
        }
        if (cmd == "guard-throw" || cmd == "guard-shape") {
            if (argc < 5) throw std::runtime_error("guard needs in and out");
            const cv::Mat in = readPx(argv[3]);
            cv::Mat out;
            if (cmd == "guard-throw") {
                out = fpk::edit::guard(in, []() -> cv::Mat { throw std::runtime_error("stage"); });
            } else {
                out = fpk::edit::guard(in, [] { return cv::Mat(1, 1, CV_32FC3); });
            }
            writeImage(argv[4], out);
            return 0;
        }
        if (cmd == "guard-stop") {
            auto hold = fpk::edit::stopWhen([] { return true; });
            const cv::Mat in(2, 2, CV_32FC3, cv::Scalar(0.2f, 0.3f, 0.4f));
            fpk::edit::guard(in, [&] { return in.clone(); });
            throw std::runtime_error("guard-stop did not stop");
        }
        throw std::runtime_error("unknown edit-grade_engine command");
    } catch (const fpk::edit::RenderStopped &) {
        std::cerr << "RenderStopped\n";
        return 3;
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-grade_engine", editGradeEngine);
