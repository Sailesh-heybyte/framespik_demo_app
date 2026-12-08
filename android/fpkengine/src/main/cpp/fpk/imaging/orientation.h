// cullGrade/imaging/orientation.py: Rotate & Flip against the file's own orientation.
// A transform is (clockwise degrees, mirrored), the mirror applied first.
#pragma once

#include <optional>
#include <string>
#include <utility>

namespace fpk::img {

using Turn = std::pair<int, bool>;

// EXIF_TRANSFORMS[value]; nullopt for a value outside 1..8.
std::optional<Turn> exifTransform(int value);
// EXIF_FROM_TRANSFORM[turn]
int exifFromTransform(const Turn &turn);
// clean_turn(rotate, flip): quarter turns rounded the way Python's round() does (half to even).
Turn cleanTurn(double rotate, bool flip);
// compose(user, base): `user` applied after `base`.
Turn compose(const Turn &user, const Turn &base);
int composeOrientation(int exifValue, int rotate, bool flip);
// split_orientation: the photographer's own turn inside an XMP orientation.
Turn splitOrientation(int totalValue, int exifValue);
// source_orientation: the camera's orientation for a photo, 1 when it has none.
int sourceOrientation(const std::string &path);

}  // namespace fpk::img
