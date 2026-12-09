#include "registry.h"

#include <cstdio>

#include "edit_presets.h"

namespace {

int editPreset(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "edit-preset <file>\n");
        return 2;
    }
    std::printf("%s\n", fpk::edit::presetPanelJson(argv[2]).c_str());
    return 0;
}

}  // namespace

FPK_PROBE("edit-preset", editPreset);
