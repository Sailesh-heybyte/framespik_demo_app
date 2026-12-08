// One photo's imaging results as JSON, with every float as a hex float, so results from
// the phone can be compared with the desktop's to the last bit.
#pragma once

#include <string>

namespace fpk::img {

// decode_for_analysis sizes, read_exif, gray/Laplacian/luma, aHash/dHash, colour signature,
// content key and source orientation of one photo.
std::string imagingReport(const std::string &path);

}  // namespace fpk::img
