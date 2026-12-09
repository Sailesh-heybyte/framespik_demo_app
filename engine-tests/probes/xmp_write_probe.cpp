#include "registry.h"

#include "json_util.h"
#include "xmp_write.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

std::string readFile(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

}  // namespace

// edit-xmp <panel.json>
// The panel is the edit dict. source is None: develop_crs(edit, None), then the fresh packet.
int editXmp(int argc, char **argv) {
    try {
        if (argc < 3 || argv[2] == nullptr) {
            std::fprintf(stderr, "usage: fpk_probe edit-xmp <panel.json>\n");
            return 2;
        }
        const fpk::editjson::Json edit = fpk::editjson::parseJson(readFile(argv[2]));
        const std::string packet =
            fpk::edit::applyDevelopFields(fpk::edit::packet({}), fpk::edit::developCrs(edit, nullptr));
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        if (!packet.empty()) std::fwrite(packet.data(), 1, packet.size(), stdout);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

FPK_PROBE("edit-xmp", editXmp);
