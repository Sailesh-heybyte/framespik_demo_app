// edit_styles.apply_style / normalize_style.
//
// The desktop function does not open the photo. <photo> is required so the
// command matches `edit-style <name> <photo>`, and its pixels are not read.
//
// probe.cpp already handles argv[1] == "edit-style" for style_memory
// (residual|suggest) and does not fall through to this registry. The name
// that dispatch can reach is edit-edit_styles. Both names call this function.
//
//   fpk_probe edit-edit_styles <name> <photo> [panel.json] [light]
//
// Prints one JSON object: styles, defaultStyle, normalized, panel.

#include "registry.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "edit_styles.h"
#include "json_dump.h"

namespace {

std::string readFile(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    std::ostringstream body;
    body << in.rdbuf();
    return body.str();
}

}  // namespace

int editStylesProbe(int argc, char **argv) {
    if (argc < 4 || argv[2] == nullptr || argv[3] == nullptr)
        throw std::runtime_error("edit-edit_styles <name> <photo> [panel.json] [light]");
    const std::string name = argv[2];
    const std::string photo = argv[3];
    // apply_style does not read the photo. The path is the required argument only.
    (void)photo;
    fpk::editjson::Json panel;
    panel.type = fpk::editjson::Json::Type::Object;
    if (argc >= 5 && argv[4] != nullptr && argv[4][0] != '\0') panel = fpk::editjson::parseJson(readFile(argv[4]));
    // apply_style's default is the literal 'daylight'. The body never reads it.
    const std::string light = (argc >= 6 && argv[5] != nullptr) ? std::string(argv[5]) : "daylight";
    fpk::editjson::Json root;
    root.type = fpk::editjson::Json::Type::Object;
    fpk::editjson::Json styleList;
    styleList.type = fpk::editjson::Json::Type::Array;
    for (int i = 0; i < fpk::edit::styleCount; ++i) {
        fpk::editjson::Json item;
        item.type = fpk::editjson::Json::Type::String;
        item.s = fpk::edit::styles[i];
        styleList.a.push_back(std::move(item));
    }
    root.o.emplace_back("styles", std::move(styleList));
    fpk::editjson::Json fallback;
    fallback.type = fpk::editjson::Json::Type::String;
    fallback.s = fpk::edit::defaultStyle;
    root.o.emplace_back("defaultStyle", std::move(fallback));
    fpk::editjson::Json normalized;
    normalized.type = fpk::editjson::Json::Type::String;
    normalized.s = fpk::edit::normalizeStyle(name);
    root.o.emplace_back("normalized", std::move(normalized));
    root.o.emplace_back("panel", fpk::edit::applyStyle(panel, name, light));
    std::printf("%s\n", fpk::edit::dumpJson(root).c_str());
    return 0;
}

FPK_PROBE("edit-edit_styles", editStylesProbe);
FPK_PROBE("edit-style", editStylesProbe);
