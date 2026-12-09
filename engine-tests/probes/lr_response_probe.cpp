// Probe for desktop lr_response. argv[1] is edit-compose.
#include "registry.h"
#include "io.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "edit_blob.h"
#include "json_util.h"
#include "lr_response.h"
#include "measure.h"

namespace {

using fpk::edit::CurvePoints;
using fpk::edit::Stage;
using fpk::editjson::Json;

int fail(const std::string &text) {
    std::cerr << text << '\n';
    return 1;
}

double hexFloat64(const std::string &hex) {
    if (hex.size() != 16) throw std::runtime_error("float64 hex wants 16 characters");
    std::uint8_t bytes[8];
    for (int i = 0; i < 8; ++i) {
        auto nybble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = nybble(hex[i * 2]);
        const int lo = nybble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("float64 hex is not hex");
        bytes[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    double value = 0;
    std::memcpy(&value, bytes, 8);
    return value;
}

Json mustParse(const char *text) {
    if (!text) throw std::runtime_error("missing json argument");
    return fpk::editjson::parseJson(text);
}

Stage parseStage(const Json &row) {
    if (row.type != Json::Type::Array || row.a.size() < 2) throw std::runtime_error("stage is not a tuple");
    Stage stage;
    const std::string kind = row.a[0].s;
    if (kind == "grade") {
        stage.kind = Stage::Kind::Grade;
        stage.region = row.a[1].s;
        stage.hue = row.a[2].n;
        stage.sat = row.a[3].n;
        stage.shift = row.a[4].n;
        return stage;
    }
    if (kind == "wheel") {
        stage.kind = Stage::Kind::Wheel;
        stage.region = row.a[1].s;
        stage.hue = row.a[2].n;
        stage.sat = row.a[3].n;
        stage.lum = row.a[4].n;
        return stage;
    }
    if (kind == "balance") {
        stage.kind = Stage::Kind::Balance;
        stage.value = row.a[1].n;
        return stage;
    }
    if (kind == "blend") {
        stage.kind = Stage::Kind::Blend;
        stage.value = row.a[1].n;
        return stage;
    }
    stage.kind = Stage::Kind::Slider;
    stage.key = kind;
    stage.value = row.a[1].n;
    if (row.a.size() > 2 && row.a[2].type == Json::Type::Array && !row.a[2].a.empty()) {
        const Json &extra = row.a[2];
        if (extra.a[0].type == Json::Type::String) {
            stage.hasTag = true;
            stage.tag = extra.a[0].s;
            stage.tagN = extra.a[1].n;
        } else {
            if (extra.a.size() != 3) throw std::runtime_error("NOT-PORTED: parametric splits are not 3 numbers");
            stage.hasSplits = true;
            for (int i = 0; i < 3; ++i) stage.splits[i] = extra.a[i].n;
        }
    }
    return stage;
}

std::vector<Stage> parseStages(const Json &doc) {
    if (doc.type == Json::Type::Null) return {};
    if (doc.type != Json::Type::Array) throw std::runtime_error("stages are not a list");
    std::vector<Stage> stages;
    for (const Json &row : doc.a) stages.push_back(parseStage(row));
    return stages;
}

std::map<std::string, double> parseAmount(const Json &doc) {
    std::map<std::string, double> amount;
    if (doc.type == Json::Type::Null) return amount;
    if (doc.type != Json::Type::Object) throw std::runtime_error("amount is not an object");
    for (const auto &item : doc.o) amount.emplace(item.first, item.second.n);
    return amount;
}

std::vector<double> parseNumbers(const Json &doc) {
    std::vector<double> values;
    if (doc.type != Json::Type::Array) throw std::runtime_error("number list is not a list");
    for (const Json &item : doc.a) values.push_back(item.n);
    return values;
}

std::map<std::string, std::vector<double>> parseHsl(const Json &doc) {
    std::map<std::string, std::vector<double>> hsl;
    if (doc.type == Json::Type::Null) return hsl;
    if (doc.type != Json::Type::Object) throw std::runtime_error("hsl is not an object");
    for (const auto &item : doc.o) hsl.emplace(item.first, parseNumbers(item.second));
    return hsl;
}

std::map<std::string, CurvePoints> parseCurves(const Json &doc, bool *present) {
    std::map<std::string, CurvePoints> curves;
    *present = doc.type != Json::Type::Null;
    if (!*present) return curves;
    if (doc.type != Json::Type::Object) throw std::runtime_error("curves are not an object");
    for (const auto &item : doc.o) {
        CurvePoints points;
        for (const Json &pair : item.second.a) points.emplace_back(pair.a[0].n, pair.a[1].n);
        curves.emplace(item.first, std::move(points));
    }
    return curves;
}

void printStage(const Stage &stage) {
    if (stage.kind == Stage::Kind::Grade) {
        std::cout << "grade " << stage.region << ' ' << fpk::probe::hexFloat64(stage.hue) << ' ' << fpk::probe::hexFloat64(stage.sat)
                  << ' ' << fpk::probe::hexFloat64(stage.shift) << '\n';
        return;
    }
    if (stage.kind == Stage::Kind::Wheel) {
        std::cout << "wheel " << stage.region << ' ' << fpk::probe::hexFloat64(stage.hue) << ' ' << fpk::probe::hexFloat64(stage.sat)
                  << ' ' << fpk::probe::hexFloat64(stage.lum) << '\n';
        return;
    }
    if (stage.kind == Stage::Kind::Balance) {
        std::cout << "balance " << fpk::probe::hexFloat64(stage.value) << '\n';
        return;
    }
    if (stage.kind == Stage::Kind::Blend) {
        std::cout << "blend " << fpk::probe::hexFloat64(stage.value) << '\n';
        return;
    }
    std::cout << "slider " << stage.key << ' ' << fpk::probe::hexFloat64(stage.value);
    if (stage.hasTag) std::cout << ' ' << stage.tag << ' ' << fpk::probe::hexFloat64(stage.tagN);
    if (stage.hasSplits) {
        std::cout << " splits";
        for (double split : stage.splits) std::cout << ' ' << fpk::probe::hexFloat64(split);
    }
    std::cout << '\n';
}

void printStages(const std::vector<Stage> &stages) {
    for (const Stage &stage : stages) printStage(stage);
}

cv::Mat readPx(const std::string &path) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) throw std::runtime_error("could not read " + path);
    int height = 0, width = 0, channels = 0;
    char dtype[16] = {};
    if (std::fscanf(file, "%d %d %d %15s\n", &height, &width, &channels, dtype) != 4) {
        std::fclose(file);
        throw std::runtime_error("px header");
    }
    if (std::strcmp(dtype, "f32") != 0 || channels != 3) {
        std::fclose(file);
        throw std::runtime_error("picture px wants f32 and 3 channels");
    }
    cv::Mat image(height, width, CV_32FC3);
    const size_t bytes = static_cast<size_t>(height) * width * channels * sizeof(float);
    const size_t got = std::fread(image.data, 1, bytes, file);
    std::fclose(file);
    if (got != bytes) throw std::runtime_error("px body is short");
    return image;
}

int editCompose(int argc, char **argv) {
    try {
        if (argc < 4) return fail("edit-compose <edit-data.bin> <meta|arrays|compose|group-table|group-key|light|tone|colour|hsl|finish|picture|handles> ...");
        fpk::edit::loadEditBlob(argv[2]);
        fpk::edit::forgetResponse();
        const std::string op = argv[3];
        if (op == "meta") {
            const fpk::edit::ResponseView view = fpk::edit::load();
            std::cout << "present " << (view.present ? 1 : 0) << "\nspace " << fpk::edit::space() << "\nlevels " << view.levels << '\n';
            return 0;
        }
        if (op == "arrays") {
            std::vector<std::string> names = fpk::edit::blobNames();
            std::sort(names.begin(), names.end());
            for (const std::string &name : names) {
                const fpk::edit::BlobArray *array = fpk::edit::blobFind(name);
                if (!array) continue;
                std::cout << name << '\t' << static_cast<int>(array->dtype) << '\t';
                for (size_t i = 0; i < array->shape.size(); ++i) {
                    if (i) std::cout << ',';
                    std::cout << array->shape[i];
                }
                std::cout << '\t' << fpk::img::sha256Hex(array->bytes) << '\n';
            }
            return 0;
        }
        if (op == "compose") {
            if (argc < 6) return fail("compose <out.px> <stages-json>");
            const auto lut = fpk::edit::compose(parseStages(mustParse(argv[5])));
            if (!lut) {
                std::cout << "none\n";
                return 0;
            }
            fpk::probe::writePx(argv[4], lut->tiles);
            std::cout << "ok\n";
            return 0;
        }
        if (op == "group-table") {
            if (argc < 8) return fail("group-table <out.px> <group> <stages-json> <curves-json>");
            bool hasCurves = false;
            const auto curves = parseCurves(mustParse(argv[7]), &hasCurves);
            const auto lut = fpk::edit::groupTable(argv[5], parseStages(mustParse(argv[6])), hasCurves ? &curves : nullptr);
            if (!lut) {
                std::cout << "none\n";
                return 0;
            }
            fpk::probe::writePx(argv[4], lut->tiles);
            std::cout << "ok\n";
            return 0;
        }
        if (op == "group-key") {
            if (argc < 7) return fail("group-key <group> <stages-json> <curves-json>");
            bool hasCurves = false;
            const auto curves = parseCurves(mustParse(argv[6]), &hasCurves);
            std::cout << fpk::edit::groupKey(argv[4], parseStages(mustParse(argv[5])), hasCurves ? &curves : nullptr) << '\n';
            return 0;
        }
        if (op == "light") {
            if (argc < 8) return fail("light <amount-json> <cal-json-or-null> <hsl-json-or-null> <scale>");
            const Json calDoc = mustParse(argv[5]);
            const Json hslDoc = mustParse(argv[6]);
            std::vector<double> cal;
            if (calDoc.type != Json::Type::Null) cal = parseNumbers(calDoc);
            const auto hsl = parseHsl(hslDoc);
            const double scale = mustParse(argv[7]).n;
            printStages(fpk::edit::lightStages(parseAmount(mustParse(argv[4])), calDoc.type == Json::Type::Null ? nullptr : &cal,
                                               hslDoc.type == Json::Type::Null ? nullptr : &hsl, scale));
            return 0;
        }
        if (op == "tone") {
            if (argc < 8) return fail("tone <amount-json> <para-json-or-null> <key-or-null> <highlights-or-null>");
            const Json paraDoc = mustParse(argv[5]);
            const Json keyDoc = mustParse(argv[6]);
            const Json highDoc = mustParse(argv[7]);
            std::vector<int> para;
            if (paraDoc.type != Json::Type::Null) {
                for (double value : parseNumbers(paraDoc)) para.push_back(static_cast<int>(value));
            }
            double key = keyDoc.type == Json::Type::Null ? 0 : keyDoc.n;
            double highlights = highDoc.type == Json::Type::Null ? 0 : highDoc.n;
            printStages(fpk::edit::toneStages(parseAmount(mustParse(argv[4])), paraDoc.type == Json::Type::Null ? nullptr : &para,
                                              keyDoc.type == Json::Type::Null ? nullptr : &key, highDoc.type == Json::Type::Null ? nullptr : &highlights));
            return 0;
        }
        if (op == "colour") {
            if (argc < 8) return fail("colour <regions-json> <blend> <balance> <scale>");
            const Json regionsDoc = mustParse(argv[4]);
            std::vector<std::pair<std::string, std::vector<double>>> regions;
            if (regionsDoc.type == Json::Type::Array) {
                for (const Json &row : regionsDoc.a) regions.emplace_back(row.a[0].s, parseNumbers(row.a[1]));
            }
            const double blend = mustParse(argv[5]).n;
            const double balance = mustParse(argv[6]).n;
            const double scale = mustParse(argv[7]).n;
            const bool has = regionsDoc.type != Json::Type::Null;
            printStages(fpk::edit::colourStages({}, has ? &regions : nullptr, blend, balance, has, scale));
            return 0;
        }
        if (op == "hsl") {
            if (argc < 6) return fail("hsl <hsl-json> <scale>");
            const Json hslDoc = mustParse(argv[4]);
            const auto hsl = parseHsl(hslDoc);
            printStages(fpk::edit::hslStages(hslDoc.type == Json::Type::Null ? nullptr : &hsl, mustParse(argv[5]).n));
            return 0;
        }
        if (op == "finish") {
            if (argc < 8) return fail("finish <regions-json> <blend> <balance> <scale>");
            const Json regionsDoc = mustParse(argv[4]);
            std::map<std::string, std::vector<double>> regions;
            if (regionsDoc.type == Json::Type::Object) {
                for (const auto &item : regionsDoc.o) regions.emplace(item.first, parseNumbers(item.second));
            }
            const bool has = regionsDoc.type != Json::Type::Null;
            printStages(fpk::edit::finishIdentity(has ? &regions : nullptr, mustParse(argv[5]).n, mustParse(argv[6]).n, has, mustParse(argv[7]).n));
            return 0;
        }
        if (op == "picture") {
            if (argc < 6) return fail("picture <in.px> <exposure-f64-hex>");
            const cv::Mat image = readPx(argv[4]);
            const double exposure = hexFloat64(argv[5]);
            std::cout << "key " << fpk::probe::hexFloat64(fpk::edit::pictureKey(image, exposure)) << " high "
                      << fpk::probe::hexFloat64(fpk::edit::pictureHighlights(image, exposure)) << '\n';
            return 0;
        }
        if (op == "handles") {
            if (argc < 5) return fail("handles <stages-json>");
            std::cout << (fpk::edit::handles(parseStages(mustParse(argv[4]))) ? 1 : 0) << '\n';
            return 0;
        }
        return fail("unknown edit-compose op " + op);
    } catch (const std::exception &error) {
        return fail(error.what());
    }
}

}  // namespace

FPK_PROBE("edit-compose", editCompose);
