#include "grade_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <opencv2/imgproc.hpp>

#if __has_include("pyjson.h")
#include "pyjson.h"
#else
#include "pending/pyjson_api.h"
// round(value, ndigits) is not in the pending header yet. Agent 44 defines it
// in pyjson.h. This is the declaration the integrator links.
namespace fpk::edit {
double pyRound(double value, int ndigits);
}
#endif

namespace fpk::edit {

namespace {

constexpr double kPyPi = 0x1.921fb54442d18p+1;  // math.pi
constexpr double kVignetteDark = 0.85;          // TUNING['vignette_dark']
constexpr double kVignetteLight = 0.7;          // TUNING['vignette_light']

int floorDiv(int a, int b) {
    int q = a / b;
    const int r = a % b;
    if (r != 0 && ((a < 0) != (b < 0))) --q;
    return q;
}

double pyMod(double a, double b) {
    double r = std::fmod(a, b);
    if (r != 0.0 && ((a < 0.0) != (b < 0.0))) r += b;
    if (r == 0.0) return 0.0;
    return r;
}

double clip64(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

float clip32(float v) {
    if (v < 0.f) return 0.f;
    if (v > 1.f) return 1.f;
    return v;
}

void clip01(cv::Mat &image) {
    if (image.depth() == CV_32F) {
        for (int y = 0; y < image.rows; ++y) {
            float *p = image.ptr<float>(y);
            const int n = image.cols * image.channels();
            for (int i = 0; i < n; ++i) p[i] = clip32(p[i]);
        }
        return;
    }
    if (image.depth() == CV_64F) {
        for (int y = 0; y < image.rows; ++y) {
            double *p = image.ptr<double>(y);
            const int n = image.cols * image.channels();
            for (int i = 0; i < n; ++i) p[i] = clip64(p[i]);
        }
        return;
    }
    throw std::runtime_error("NOT-PORTED: np.clip to 0..1 on this warp dtype");
}

// np.ascontiguousarray(..., dtype=np.float32). One cast when the depth changes.
cv::Mat asContiguousF32(const cv::Mat &src) {
    if (src.channels() != 3) throw std::runtime_error("NOT-PORTED: geometry image is not 3-channel");
    if (src.type() == CV_32FC3 && src.isContinuous()) return src;
    if (src.depth() == CV_32F) {
        cv::Mat out;
        src.copyTo(out);
        return out;
    }
    cv::Mat out(src.rows, src.cols, CV_32FC3);
    if (src.depth() == CV_64F || src.depth() == CV_8U) {
        for (int y = 0; y < src.rows; ++y) {
            float *o = out.ptr<float>(y);
            const int n = src.cols * 3;
            if (src.depth() == CV_64F) {
                const double *in = src.ptr<double>(y);
                for (int i = 0; i < n; ++i) o[i] = static_cast<float>(in[i]);
            } else {
                const std::uint8_t *in = src.ptr<std::uint8_t>(y);
                for (int i = 0; i < n; ++i) o[i] = static_cast<float>(in[i]);
            }
        }
        return out;
    }
    throw std::runtime_error("NOT-PORTED: ascontiguousarray dtype float32 from this depth");
}

float lumaAt(const cv::Vec3f &p) {
    // rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722, float32.
    float luma = p[0] * 0.2126f;
    const float green = p[1] * 0.7152f;
    luma = luma + green;
    const float blue = p[2] * 0.0722f;
    luma = luma + blue;
    return luma;
}

int floorCoord(double v) {
    if (v < 0.0) return static_cast<int>(std::floor(v));
    return static_cast<int>(v);
}

double cubic(double v1, double v2, double v3, double v4, double d) {
    // Pillow Geometry.c BICUBIC macro. All arithmetic is double.
    const double p1 = v2;
    const double p2 = -v1 + v3;
    const double p3 = 2.0 * (v1 - v2) + v3 - v4;
    const double p4 = -v1 + v2 - v3 + v4;
    return p1 + d * (p2 + d * (p3 + d * p4));
}

std::uint8_t quantize8(double v) {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return static_cast<std::uint8_t>(v);
}

// Pillow 12.2.0 Geometry.c bicubic_filter32RGB + ImagingGenericTransform affine.
// RGB is stored here as 3 packed bytes; Pillow's 4th pad byte is never read.
void sampleBicubic(const cv::Mat &src, double xin, double yin, std::uint8_t out[3]) {
    const int width = src.cols;
    const int height = src.rows;
    if (xin < 0.0 || xin >= width || yin < 0.0 || yin >= height) {
        out[0] = out[1] = out[2] = 0;
        return;
    }
    xin -= 0.5;
    yin -= 0.5;
    int x = floorCoord(xin);
    int y = floorCoord(yin);
    const double dx = xin - x;
    const double dy = yin - y;
    --x;
    --y;
    int xs[4];
    for (int k = 0; k < 4; ++k) {
        int xx = x + k;
        if (xx < 0) xx = 0;
        else if (xx >= width) xx = width - 1;
        xs[k] = xx;
    }
    auto rowCubic = [&](int yy, int band) {
        const std::uint8_t *in = src.ptr<std::uint8_t>(yy);
        return cubic(in[xs[0] * 3 + band], in[xs[1] * 3 + band], in[xs[2] * 3 + band], in[xs[3] * 3 + band], dx);
    };
    for (int band = 0; band < 3; ++band) {
        const int y0 = y < 0 ? 0 : (y < height ? y : height - 1);
        double v1 = rowCubic(y0, band);
        double v2 = v1;
        if (y + 1 >= 0 && y + 1 < height) v2 = rowCubic(y + 1, band);
        double v3 = v2;
        if (y + 2 >= 0 && y + 2 < height) v3 = rowCubic(y + 2, band);
        double v4 = v3;
        if (y + 3 >= 0 && y + 3 < height) v4 = rowCubic(y + 3, band);
        out[band] = quantize8(cubic(v1, v2, v3, v4, dy));
    }
}

cv::Mat pillowRotate(const cv::Mat &image, double degrees) {
    // Image.rotate: angle % 360, then the exact-degree copies, else affine BICUBIC.
    const double wrapped = pyMod(degrees, 360.0);
    if (wrapped == 0.0) return image.clone();
    if (wrapped == 180.0) {
        cv::Mat out;
        cv::rotate(image, out, cv::ROTATE_180);
        return out;
    }
    if ((wrapped == 90.0 || wrapped == 270.0) && image.cols == image.rows) {
        cv::Mat out;
        cv::rotate(image, out, wrapped == 90.0 ? cv::ROTATE_90_COUNTERCLOCKWISE : cv::ROTATE_90_CLOCKWISE);
        return out;
    }
    if (image.type() != CV_8UC3)
        throw std::runtime_error("NOT-PORTED: Image.rotate BICUBIC is Pillow RGB uint8; this image is another mode");
    const double ang = -wrapped * kPyPi / 180.0;
    const double a0 = pyRound(std::cos(ang), 15);
    const double a1 = pyRound(std::sin(ang), 15);
    const double a3 = pyRound(-std::sin(ang), 15);
    const double a4 = pyRound(std::cos(ang), 15);
    const double cx = image.cols / 2.0;
    const double cy = image.rows / 2.0;
    const double a2 = ((a0 * -cx + a1 * -cy) + 0.0) + cx;
    const double a5 = ((a3 * -cx + a4 * -cy) + 0.0) + cy;
    const cv::Mat src = image.isContinuous() ? image : image.clone();
    cv::Mat out(src.rows, src.cols, CV_8UC3, cv::Scalar(0, 0, 0));
    for (int y = 0; y < out.rows; ++y) {
        std::uint8_t *row = out.ptr<std::uint8_t>(y);
        for (int x = 0; x < out.cols; ++x) {
            const double xin = static_cast<double>(x) + 0.5;
            const double yin = static_cast<double>(y) + 0.5;
            const double xx = (a0 * xin + a1 * yin) + a2;
            const double yy = (a3 * xin + a4 * yin) + a5;
            sampleBicubic(src, xx, yy, row + static_cast<std::ptrdiff_t>(x) * 3);
        }
    }
    return out;
}

cv::Mat cropRect(const cv::Mat &image, const CropBox &box) {
    const cv::Rect roi(box.left, box.top, box.right - box.left, box.bottom - box.top);
    if (roi.x < 0 || roi.y < 0 || roi.x + roi.width > image.cols || roi.y + roi.height > image.rows)
        throw std::runtime_error("NOT-PORTED: crop box falls outside the picture");
    return image(roi).clone();
}

// np.rot90(m, k=-(rotate // 90)) on the first two axes, then the caller casts.
cv::Mat rot90Turns(const cv::Mat &image, int rotate) {
    int turns = -floorDiv(rotate, 90);
    turns %= 4;
    if (turns < 0) turns += 4;
    if (turns == 0) return image;
    cv::Mat out;
    if (turns == 1) cv::rotate(image, out, cv::ROTATE_90_COUNTERCLOCKWISE);
    else if (turns == 2) cv::rotate(image, out, cv::ROTATE_180);
    else cv::rotate(image, out, cv::ROTATE_90_CLOCKWISE);
    return out;
}

void mul3(const double a[9], const double b[9], double c[9]) {
    // Three-term product, s = a0*b0; s = s+a1*b1; s = s+a2*b2, in double.
    // NumPy's `@` on this machine is OpenBLAS and can differ by about 1e-14.
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            double s = a[i * 3 + 0] * b[0 * 3 + j];
            s = s + a[i * 3 + 1] * b[1 * 3 + j];
            s = s + a[i * 3 + 2] * b[2 * 3 + j];
            c[i * 3 + j] = s;
        }
    }
}

}  // namespace

VignetteShape _vignetteShape(const GeometrySpec &spec) {
    const int mid = spec.fx ? (*spec.fx)[0] : 50;
    const int roundness = spec.fx ? (*spec.fx)[1] : 0;
    const int feather = spec.fx ? (*spec.fx)[2] : 50;
    const int highlights = spec.fx ? (*spec.fx)[3] : 0;
    VignetteShape shape;
    shape.midpoint = static_cast<double>(mid) / 100.0;
    shape.roundness = static_cast<double>(roundness) / 100.0;
    shape.feather = static_cast<double>(feather) / 100.0;
    shape.highlights = static_cast<double>(highlights) / 100.0;
    return shape;
}

std::optional<CropBox> _cropBox(const std::array<int, 5> &crop, int width, int height) {
    // int(round(x)): pending pyjson declares pyRound(double) -> int64, ties to even.
    const int left = static_cast<int>(pyRound(crop[0] / 1000.0 * width));
    const int top = static_cast<int>(pyRound(crop[1] / 1000.0 * height));
    const int right = static_cast<int>(pyRound(crop[2] / 1000.0 * width));
    const int bottom = static_cast<int>(pyRound(crop[3] / 1000.0 * height));
    if (right - left < 2 || bottom - top < 2 || (left == 0 && top == 0 && right == width && bottom == height)) return std::nullopt;
    return CropBox{left, top, right, bottom};
}

std::optional<CropBox> _vignetteFrame(const GeometrySpec &spec, const cv::Mat &picture) {
    if (!spec.crop) return std::nullopt;
    return _cropBox(*spec.crop, picture.cols, picture.rows);
}

cv::Mat _vignette(const cv::Mat &rgb, double amount, int mid, int roundness, int feather, int highlights,
                  const CropBox *frame) {
    if (amount == 0.0) return rgb;
    if (rgb.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: _vignette on a non-float32 RGB image");
    const int h = rgb.rows;
    const int w = rgb.cols;
    const int left = frame ? frame->left : 0;
    const int top = frame ? frame->top : 0;
    const int right = frame ? frame->right : w;
    const int bottom = frame ? frame->bottom : h;
    const float halfX = static_cast<float>(std::max((right - left - 1) / 2.0, 1.0));
    const float halfY = static_cast<float>(std::max((bottom - top - 1) / 2.0, 1.0));
    const float centreX = static_cast<float>((left + right - 1) / 2.0);
    const float centreY = static_cast<float>((top + bottom - 1) / 2.0);
    const float stretch = static_cast<float>(1.0 + (static_cast<double>(roundness) / 100.0) * 0.65);
    const double sqrt2 = std::sqrt(2.0);
    const bool plain = mid == 50 && roundness == 0 && feather == 50;
    const double start = 0.12 + (static_cast<double>(mid) / 100.0) * 0.7;
    const double width = 0.08 + (static_cast<double>(feather) / 100.0) * 0.85;
    cv::Mat out(h, w, CV_64FC3);
    for (int y = 0; y < h; ++y) {
        const float yy = (static_cast<float>(y) - centreY) / halfY;
        const float ys = yy / stretch;
        const float y2 = ys * ys;
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
        for (int x = 0; x < w; ++x) {
            const float xx = (static_cast<float>(x) - centreX) / halfX;
            const float xs = xx * stretch;
            const float sum = xs * xs + y2;
            const double radius = static_cast<double>(std::sqrt(sum)) / sqrt2;
            double fall;
            if (plain) {
                fall = (radius - 0.45) / 0.55;
                fall = clip64(fall);
            } else {
                double t = (radius - start) / width;
                t = clip64(t);
                fall = t * t * (3.0 - 2.0 * t);
            }
            if (highlights) {
                float keep = (lumaAt(in[x]) - 0.55f) / 0.4f;
                keep = clip32(keep);
                keep = keep * static_cast<float>(static_cast<double>(highlights) / 100.0);
                const float oneMinus = 1.0f - keep;
                fall = fall * static_cast<double>(oneMinus);
            }
            if (amount < 0.0) {
                const double term = 1.0 - (fall * (-amount)) * kVignetteDark;
                for (int c = 0; c < 3; ++c) o[x][c] = clip64(static_cast<double>(in[x][c]) * term);
            } else {
                const double term = (fall * amount) * kVignetteLight;
                for (int c = 0; c < 3; ++c) {
                    const float oneMinus = 1.0f - in[x][c];
                    const double mixed = static_cast<double>(in[x][c]) + static_cast<double>(oneMinus) * term;
                    o[x][c] = clip64(mixed);
                }
            }
        }
    }
    return out;
}

cv::Mat applyOrientation(const cv::Mat &image, const std::optional<std::array<int, 2>> &orient) {
    if (!orient) return image;
    const int rotate = (*orient)[0];
    const int flip = (*orient)[1];
    // Flip copies. Sharing `image`'s buffer would rewrite the caller's pixels; Pillow returns a new image.
    cv::Mat out = image;
    if (flip) {
        cv::Mat flipped;
        cv::flip(image, flipped, 1);
        out = flipped;
    }
    if (rotate != 90 && rotate != 180 && rotate != 270) return out;
    cv::Mat turned;
    const int code = rotate == 90 ? cv::ROTATE_90_CLOCKWISE : rotate == 180 ? cv::ROTATE_180 : cv::ROTATE_90_COUNTERCLOCKWISE;
    cv::rotate(out, turned, code);
    return turned;
}

cv::Mat applyCrop(const cv::Mat &image, const std::optional<std::array<int, 5>> &crop) {
    if (!crop) return image;
    cv::Mat out = image;
    if ((*crop)[4]) out = pillowRotate(image, (*crop)[4] / 100.0);
    const std::optional<CropBox> box = _cropBox(*crop, out.cols, out.rows);
    if (!box) return out;
    return cropRect(out, *box);
}

cv::Mat _geometryImage(const cv::Mat &image, const GeometrySpec &spec) {
    cv::Mat out = applyOrientation(image, spec.orient);
    if (spec.uncut) return out;
    return applyCrop(out, spec.crop);
}

cv::Mat _perspective(const cv::Mat &rgb, const std::array<int, 7> &values) {
    const double vertical = values[0];
    const double horizontal = values[1];
    const double rotate = values[2];
    const double aspect = values[3];
    const double scale = values[4];
    const double shiftX = values[5];
    const double shiftY = values[6];
    const cv::Mat src = asContiguousF32(rgb);
    const double height = src.rows;
    const double width = src.cols;
    const double centreX = (width - 1) / 2.0;
    const double centreY = (height - 1) / 2.0;
    const double halfW = std::max(centreX, 1.0);
    const double halfH = std::max(centreY, 1.0);
    double toCentre[9], tilt[9], turn[9], stretch[9], back[9];
    toCentre[0] = 1;
    toCentre[1] = 0;
    toCentre[2] = -centreX;
    toCentre[3] = 0;
    toCentre[4] = 1;
    toCentre[5] = -centreY;
    toCentre[6] = 0;
    toCentre[7] = 0;
    toCentre[8] = 1;
    tilt[0] = 1;
    tilt[1] = 0;
    tilt[2] = 0;
    tilt[3] = 0;
    tilt[4] = 1;
    tilt[5] = 0;
    tilt[6] = horizontal / 100.0 * 0.4 / halfW;
    tilt[7] = vertical / 100.0 * 0.4 / halfH;
    tilt[8] = 1;
    const double theta = (rotate / 10.0) * kPyPi / 180.0;
    const double co = std::cos(theta);
    const double sn = std::sin(theta);
    turn[0] = co;
    turn[1] = -sn;
    turn[2] = 0;
    turn[3] = sn;
    turn[4] = co;
    turn[5] = 0;
    turn[6] = 0;
    turn[7] = 0;
    turn[8] = 1;
    const double size = scale / 100.0;
    stretch[0] = size * (1.0 + std::max(0.0, -aspect) / 200.0);
    stretch[1] = 0;
    stretch[2] = 0;
    stretch[3] = 0;
    stretch[4] = size * (1.0 + std::max(0.0, aspect) / 200.0);
    stretch[5] = 0;
    stretch[6] = 0;
    stretch[7] = 0;
    stretch[8] = 1;
    back[0] = 1;
    back[1] = 0;
    back[2] = centreX + shiftX / 100.0 * 0.5 * width;
    back[3] = 0;
    back[4] = 1;
    back[5] = centreY + shiftY / 100.0 * 0.5 * height;
    back[6] = 0;
    back[7] = 0;
    back[8] = 1;
    // matrix = back @ stretch @ turn @ tilt @ to_centre
    double m0[9], m1[9], m2[9], matrix[9];
    mul3(back, stretch, m0);
    mul3(m0, turn, m1);
    mul3(m1, tilt, m2);
    mul3(m2, toCentre, matrix);
    cv::Mat homography(3, 3, CV_64F);
    std::copy(matrix, matrix + 9, homography.ptr<double>());
    cv::Mat warped;
    cv::warpPerspective(src, warped, homography, src.size(), cv::INTER_CUBIC, cv::BORDER_CONSTANT, cv::Scalar(0, 0, 0));
    clip01(warped);
    return warped;
}

GeometryOut _geometry(const cv::Mat &rgb, const GeometrySpec &spec) {
    cv::Mat out = rgb;
    if (spec.orient) {
        const int rotate = (*spec.orient)[0];
        const int flip = (*spec.orient)[1];
        if (flip) {
            cv::Mat flipped;
            cv::flip(out, flipped, 1);
            out = flipped;
        }
        out = asContiguousF32(rot90Turns(out, rotate));
    }
    if (spec.persp) out = _perspective(out, *spec.persp);
    if (!spec.crop) return {out, std::nullopt};
    const int angle = (*spec.crop)[4];
    if (angle && !spec.uncut) {
        const float cx = static_cast<float>((out.cols - 1) / 2.0);
        const float cy = static_cast<float>((out.rows - 1) / 2.0);
        const cv::Mat matrix = cv::getRotationMatrix2D(cv::Point2f(cx, cy), angle / 100.0, 1.0);
        cv::Mat spun;
        cv::warpAffine(out, spun, matrix, out.size(), cv::INTER_CUBIC, cv::BORDER_CONSTANT, cv::Scalar(0, 0, 0));
        clip01(spun);
        out = spun;
    }
    const std::optional<CropBox> box = _cropBox(*spec.crop, out.cols, out.rows);
    if (!box) return {out, std::nullopt};
    if (spec.uncut) return {out, box};
    return {cropRect(out, *box), std::nullopt};
}

}  // namespace fpk::edit
