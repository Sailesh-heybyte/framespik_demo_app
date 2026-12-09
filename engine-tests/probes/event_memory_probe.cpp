// edit-event_memory record <folder|-> <name> <row.json>
//
// folder "-" is Python None. An empty name is the empty string. row.json is the
// dict record() stores; the bytes that matter are <folder>/auto-event.json.
#include "event_memory.h"
#include "registry.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

std::string readAll(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

int editEventMemory(int argc, char **argv) {
    if (argc < 6 || argv[2] == nullptr || std::string(argv[2]) != "record") {
        std::fprintf(stderr, "edit-event_memory record <folder|-> <name> <row.json>\n");
        return 2;
    }
    try {
        std::optional<std::string> folder;
        if (std::string(argv[3]) != "-") folder = argv[3];
        const std::string name = argv[4] != nullptr ? argv[4] : "";
        fpk::edit::record(folder, name, fpk::edit::loads(readAll(argv[5])));
        return 0;
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}

}  // namespace

FPK_PROBE("edit-event_memory", editEventMemory);
