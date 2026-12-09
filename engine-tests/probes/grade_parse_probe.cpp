// edit-grade-parse develop-file <text-file>
// edit-grade-parse ints-file <count> <text-file>
//
// The file is the raw develop string or the raw _ints text, UTF-8, with no
// extra newline added by the caller. Stdout is one JSON line (json.dumps).
#include "registry.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include "grade_parse.h"

namespace {

std::string readAll(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    std::ostringstream buffered;
    buffered << in.rdbuf();
    return buffered.str();
}

int parseCount(const char *text) {
    char *end = nullptr;
    errno = 0;
    const long value = std::strtol(text, &end, 10);
    if (text[0] == '\0' || end == nullptr || *end != '\0' || errno == ERANGE) throw std::runtime_error("ints count");
    if (value > 2147483647L || value < -2147483647L - 1) throw std::runtime_error("ints count");
    return static_cast<int>(value);
}

}  // namespace

int editGradeParse(int argc, char **argv) {
    try {
        if (argc == 4 && std::strcmp(argv[2], "develop-file") == 0) {
            const fpk::edit::DevelopValue spec = fpk::edit::parseDevelop(readAll(argv[3]));
            std::cout << fpk::edit::parseDevelopJson(spec) << '\n';
            return 0;
        }
        if (argc == 5 && std::strcmp(argv[2], "ints-file") == 0) {
            const std::vector<fpk::edit::PyInt> values = fpk::edit::ints(readAll(argv[4]), parseCount(argv[3]));
            fpk::edit::DevelopValue list;
            list.kind = fpk::edit::DevelopValue::Kind::List;
            for (const fpk::edit::PyInt &value : values) {
                fpk::edit::DevelopValue item;
                item.kind = fpk::edit::DevelopValue::Kind::Int;
                item.integer = value;
                list.list.push_back(std::move(item));
            }
            std::cout << fpk::edit::parseDevelopJson(list) << '\n';
            return 0;
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cerr << "usage: edit-grade-parse develop-file <text-file> | ints-file <count> <text-file>\n";
    return 2;
}

FPK_PROBE("edit-grade-parse", editGradeParse);
