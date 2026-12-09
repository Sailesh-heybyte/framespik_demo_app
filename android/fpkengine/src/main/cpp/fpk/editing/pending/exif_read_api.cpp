#include "pending/exif_read_api.h"

#include <stdexcept>

namespace fpk::img {

// xmp_write.cpp calls this. fpk/imaging has no asShotWhite. The EXIF path is
// not invented here.
std::pair<int, int> asShotWhite(const std::string &) {
    throw std::runtime_error(
        "NOT-PORTED: imaging.exif_read.as_shot_white is not in fpk/imaging");
}

}  // namespace fpk::img
