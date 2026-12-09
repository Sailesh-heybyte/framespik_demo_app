// Pillow 12.2 JPEG save at quality 95, and the EXIF/ICC that write_corrected passes in.
//
// Desktop:
//   imaging/color_management.py:19 SRGB_ICC, :56 jpeg_save_options, :64 upright_exif
//   editing/auto_color.py:250
//     fixed.save(dest, 'JPEG', quality=95, optimize=True, **jpeg_save_options(exif))
// Pillow 12.2.0:
//   JpegImagePlugin.py:663 _save
//   src/libImaging/JpegEncode.c ImagingJpegEncode
//   src/encode.c PyImaging_JpegEncoderNew (RGB is fed as JCS_EXT_RGBX)
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// color_management.py:20 SRGB_ICC. Pillow 12.2 ImageCms.createProfile('sRGB').tobytes().
const std::vector<std::uint8_t> &srgbIcc();

// color_management.py:56 jpeg_save_options(exif=None).
// hasExif is false when exif is null or empty (Python `if exif`).
struct JpegSaveOptions {
    std::vector<std::uint8_t> iccProfile;
    std::vector<std::uint8_t> exif;
    bool hasExif = false;
};

JpegSaveOptions jpegSaveOptions(const std::uint8_t *exif, std::size_t exifSize);

// color_management.py:64 upright_exif(path). Empty means None.
std::vector<std::uint8_t> uprightExif(const std::string &path);

// JpegImagePlugin._save keyword arguments, in the order _save reads them.
// image is 8-bit L (1 channel) or RGB (3 channels), the channel order Pillow stores.
// quality -1 leaves libjpeg's default (75). subsampling -1 is libjpeg's default 4:2:0;
// 0 is 4:4:4, 1 is 4:2:2, 2 is 4:2:0. qtables empty means none (use quality).
struct JpegSaveParams {
    double xDpi = 0;
    double yDpi = 0;
    int quality = -1;
    int subsampling = -1;
    std::vector<std::vector<unsigned>> qtables;
    std::vector<std::uint8_t> extra;
    std::vector<std::uint8_t> xmp;
    std::vector<std::uint8_t> iccProfile;
    std::vector<std::uint8_t> comment;
    bool hasComment = false;
    bool progressive = false;
    bool optimize = false;
    std::vector<std::uint8_t> exif;
    int smooth = 0;
    bool keepRgb = false;
    int streamtype = 0;
    int restartMarkerBlocks = 0;
    int restartMarkerRows = 0;
};

// Image.save(fp, 'JPEG', **params). Bytes are the file Pillow writes.
std::vector<std::uint8_t> save(const cv::Mat &image, const JpegSaveParams &params);

// auto_color.py:250. exif null or empty omits the EXIF marker, same as jpeg_save_options.
std::vector<std::uint8_t> save(const cv::Mat &image, int quality, bool optimize, const JpegSaveOptions &options);

}  // namespace fpk::edit
