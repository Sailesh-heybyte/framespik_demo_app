// fpk_probe edit-baseline dng <file>
// fpk_probe edit-baseline converter
// fpk_probe edit-baseline exposure <file> <camera>
// fpk_probe edit-baseline warm <file>...
// fpk_probe edit-baseline warm-bg <file>...
// fpk_probe edit-baseline remember <camera> <float> [<camera> <float> ...]
//
// A camera argument that starts with hex: is the hex of its UTF-8 bytes.
// Floats are little-endian hex (struct.pack('<d')). dng prints none when Python returns None.
// warm and warm-bg print ok. remember prints ok after _remember.

#include <cstdint>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "baseline.h"
#include "io.h"
#include "registry.h"

namespace {

int usage() {
    std::cerr << "edit-baseline dng <file>\n"
                 "edit-baseline converter\n"
                 "edit-baseline exposure <file> <camera>\n"
                 "edit-baseline warm <file>...\n"
                 "edit-baseline warm-bg <file>...\n"
                 "edit-baseline remember <camera> <float>...\n";
    return 2;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string cameraArg(const std::string &text) {
    const std::string prefix = "hex:";
    if (text.rfind(prefix, 0) != 0) return text;
    const std::string hex = text.substr(prefix.size());
    if (hex.size() % 2 != 0) throw std::runtime_error("camera hex length");
    std::string out;
    out.resize(hex.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = hexNibble(hex[i * 2]);
        const int lo = hexNibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("camera hex");
        out[i] = static_cast<char>((hi << 4) | lo);
    }
    return out;
}

double parseDouble(const std::string &text) {
    std::size_t used = 0;
    const double value = std::stod(text, &used);
    if (used != text.size()) throw std::invalid_argument(text);
    return value;
}

std::vector<std::string> tail(int argc, char **argv, int from) {
    std::vector<std::string> out;
    for (int i = from; i < argc; ++i) out.emplace_back(argv[i]);
    return out;
}

int editBaseline(int argc, char **argv) {
    try {
        if (argc < 3) return usage();
        const std::string cmd = argv[2];
        if (cmd == "dng") {
            if (argc != 4) return usage();
            const std::optional<double> value = fpk::edit::dngBaseline(argv[3]);
            if (!value) std::cout << "none\n";
            else std::cout << fpk::probe::hexFloat64(*value) << '\n';
            return 0;
        }
        if (cmd == "converter") {
            if (argc != 3) return usage();
            const std::optional<std::string> path = fpk::edit::converterPath();
            std::cout << (path ? *path : "none") << '\n';
            return 0;
        }
        if (cmd == "exposure") {
            if (argc != 5) return usage();
            const double value = fpk::edit::baselineExposure(argv[3], cameraArg(argv[4]));
            std::cout << fpk::probe::hexFloat64(value) << '\n';
            return 0;
        }
        if (cmd == "warm") {
            fpk::edit::warm(tail(argc, argv, 3));
            std::cout << "ok\n";
            return 0;
        }
        if (cmd == "warm-bg") {
            fpk::edit::warmInBackground(tail(argc, argv, 3));
            fpk::edit::joinWarmThreads();
            std::cout << "ok\n";
            return 0;
        }
        if (cmd == "remember") {
            if (argc < 5 || ((argc - 3) % 2) != 0) return usage();
            for (int i = 3; i < argc; i += 2) fpk::edit::remember(cameraArg(argv[i]), parseDouble(argv[i + 1]));
            std::cout << "ok\n";
            return 0;
        }
        return usage();
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-baseline", editBaseline);

}  // namespace
