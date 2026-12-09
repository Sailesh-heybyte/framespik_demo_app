// pipeline._camera (pipeline.py:83). pipeline_api.h does not declare it.
// Declarations only would leave the symbol missing; the definition is the two-line
// Python body (read_exif camera, or ''). A later strong pipeline.cpp definition of
// the same name replaces this one on clang/gcc.
#pragma once

#include <string>

namespace fpk::edit {

std::string camera(const std::string &path);

}  // namespace fpk::edit
