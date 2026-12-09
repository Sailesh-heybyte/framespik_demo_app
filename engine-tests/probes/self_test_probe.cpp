// editSelfTest. The case list is the same one probe.cpp already runs as edit-selftest.
// This name is the registry command. probe.cpp does not fall through for edit-selftest.
//
//   fpk_probe edit-self_test <inputDir> <outDir> [edit-data.bin]

#include "registry.h"

#include <cstdio>
#include <stdexcept>
#include <string>

#include "edit_api.h"
#include "self_test.h"

int editSelfTestProbe(int argc, char **argv) {
    if (argc < 4 || argv[2] == nullptr || argv[3] == nullptr)
        throw std::runtime_error("edit-self_test <inputDir> <outDir> [edit-data.bin]");
    if (argc >= 5 && argv[4] != nullptr && argv[4][0] != '\0') fpk::edit::setEditDataPath(argv[4]);
    std::printf("%s\n", fpk::edit::editSelfTest(argv[2], argv[3]).c_str());
    return 0;
}

FPK_PROBE("edit-self_test", editSelfTestProbe);
