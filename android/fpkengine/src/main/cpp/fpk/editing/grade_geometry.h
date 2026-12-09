// grade.py crop, rotate, perspective and the post-crop vignette.
//
// Names keep Python's leading underscore so `_vignette` is not an overload of
// local_ops.vignette (float midpoint/feather). The integrator calls these from
// apply_grade after the masks (grade.py:157) and from the geometry-only return
// (grade.py:120).
#pragma once

#include <array>
#include <optional>

#include <opencv2/core.hpp>

namespace fpk::edit {

// The develop fields these functions read. A missing key is nullopt.
// `uncut` is spec['uncut'] (absent is false). `fx` is the six-int fx list;
// only the first four feed the vignette.
struct GeometrySpec {
    std::optional<std::array<int, 2>> orient;
    bool uncut = false;
    std::optional<std::array<int, 5>> crop;
    std::optional<std::array<int, 7>> persp;
    std::optional<std::array<int, 6>> fx;
};

// _crop_box / _geometry frame: left, top, right, bottom. right and bottom are
// exclusive, the same numbers the Python tuple holds. This is not a cv::Rect.
struct CropBox {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct GeometryOut {
    cv::Mat image;
    std::optional<CropBox> frame;
};

// _vignette_shape: midpoint, roundness, feather, highlights, each / 100.
struct VignetteShape {
    double midpoint = 0.5;
    double roundness = 0;
    double feather = 0.5;
    double highlights = 0;
};

// grade.py:280
VignetteShape _vignetteShape(const GeometrySpec &spec);

// grade.py:290. picture supplies the width and height; it is not sampled.
std::optional<CropBox> _vignetteFrame(const GeometrySpec &spec, const cv::Mat &picture);

// grade.py:755. amount 0 returns `rgb` unchanged (same buffer). Any other amount
// on CV_32FC3 returns CV_64FC3: the radius is divided by np.sqrt(2.0), a float64
// scalar, and that promotes the rest. `frame` nullptr is the whole picture.
cv::Mat _vignette(const cv::Mat &rgb, double amount, int mid = 50, int roundness = 0, int feather = 50,
                  int highlights = 0, const CropBox *frame = nullptr);

// grade.py:1006. nullopt orient returns `image` unchanged. Quarter turns are
// Pillow's ROTATE_270 / ROTATE_180 / ROTATE_90 (clockwise 90 / 180 / counterclockwise 90).
cv::Mat applyOrientation(const cv::Mat &image, const std::optional<std::array<int, 2>> &orient);

// grade.py:1034. Pillow path: orientation, then apply_crop unless uncut.
cv::Mat _geometryImage(const cv::Mat &image, const GeometrySpec &spec);

// grade.py:1041. width is columns, height is rows. None when the box is thinner
// than 2 pixels or is the whole frame.
std::optional<CropBox> _cropBox(const std::array<int, 5> &crop, int width, int height);

// grade.py:1054. Float path used after the colour stages. Frame is the crop box
// when uncut keeps the whole picture; otherwise nullopt.
GeometryOut _geometry(const cv::Mat &rgb, const GeometrySpec &spec);

// grade.py:1086. nullopt crop returns `image` unchanged. A non-zero angle is
// Pillow Image.rotate(angle/100, BICUBIC, expand=False), then the crop.
cv::Mat applyCrop(const cv::Mat &image, const std::optional<std::array<int, 5>> &crop);

// grade.py:1607. One cv::warpPerspective, INTER_CUBIC, BORDER_CONSTANT 0, then
// np.clip to 0..1 in the warp's dtype (float32 after the ascontiguousarray cast).
cv::Mat _perspective(const cv::Mat &rgb, const std::array<int, 7> &values);

}  // namespace fpk::edit
