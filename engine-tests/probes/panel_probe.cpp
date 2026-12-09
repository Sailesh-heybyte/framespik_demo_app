#include "registry.h"

#include "json_util.h"
#include "panel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

std::string readFile(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

bool pythonFloat(const std::string &text, double &out) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    if (begin >= end) return false;
    const std::string body = text.substr(begin, end - begin);
    try {
        size_t used = 0;
        const double value = std::stod(body, &used);
        if (used != body.size()) return false;
        out = value;
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

fpk::editjson::Json strengthValue(const std::string &text) {
    fpk::editjson::Json node;
    if (text == "true" || text == "false") {
        node.type = fpk::editjson::Json::Type::Bool;
        node.b = text == "true";
        return node;
    }
    if (text == "null") return node;
    double number = 0;
    if (!pythonFloat(text, number)) throw std::runtime_error("strength is not a Python float, true, false, or null");
    node.type = fpk::editjson::Json::Type::Number;
    node.n = number;
    return node;
}

void assignStrength(fpk::editjson::Json &edit, fpk::editjson::Json strength) {
    auto &fields = edit.o;
    fields.erase(std::remove_if(fields.begin(), fields.end(),
                                [](const auto &item) { return item.first == "strength"; }),
                 fields.end());
    fields.emplace_back("strength", std::move(strength));
}

}  // namespace

int editPanel(int argc, char **argv) {
    try {
        if (argc < 4 || argv[2] == nullptr || argv[3] == nullptr) {
            std::fprintf(stderr, "usage: fpk_probe edit-panel <preset.json> <strength> [0|1]\n");
            return 2;
        }
        bool withCrop = true;
        if (argc >= 5 && argv[4] != nullptr) {
            const std::string flag = argv[4];
            if (flag == "0") withCrop = false;
            else if (flag == "1") withCrop = true;
            else {
                std::fprintf(stderr, "withCrop must be 0 or 1\n");
                return 2;
            }
        }
        fpk::editjson::Json edit = fpk::editjson::parseJson(readFile(argv[2]));
        if (edit.type != fpk::editjson::Json::Type::Object) {
            edit = fpk::editjson::Json{};
            edit.type = fpk::editjson::Json::Type::Object;
        }
        assignStrength(edit, strengthValue(argv[3]));
        std::cout << fpk::edit::panelEngineJson(edit, withCrop) << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

FPK_PROBE("edit-panel", editPanel);
