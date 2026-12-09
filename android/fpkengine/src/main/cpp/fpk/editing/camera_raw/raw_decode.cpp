#include "raw_decode.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>

#include <libraw/libraw.h>
#include <opencv2/imgproc.hpp>

#include "pending/pyjson_api.h"

namespace fpk::edit {

namespace {

struct Sizes {
    int width = 0;
    int height = 0;
    int flip = 0;
    int cropWidth = 0;
    int cropHeight = 0;
    int cropLeft = 0;
    int cropTop = 0;
};

struct MemImage {
    libraw_processed_image_t *image = nullptr;
    explicit MemImage(libraw_processed_image_t *made) : image(made) {}
    ~MemImage() {
        if (image) LibRaw::dcraw_clear_mem(image);
    }
    MemImage(const MemImage &) = delete;
    MemImage &operator=(const MemImage &) = delete;
};

// rawpy.imread → open_file, then set_unpack_params(shot_select=0), then unpack
// on the first property read. handle_error raises when the code is non-zero or
// LibRaw counted a data error (rawpy/_rawpy.pyx handle_error).
void checkCall(LibRaw &raw, int code, const char *step) {
    if (code > 0) throw std::runtime_error(std::string(step) + " failed");
    if (code < 0) throw std::runtime_error(std::string(step) + ": " + libraw_strerror(code));
    if (raw.error_count() > 0) throw std::runtime_error(std::string(step) + ": Data error or unsupported file format");
}

int openPath(LibRaw &raw, const std::string &path) {
#if defined(_WIN32)
    // rawpy on Windows calls open_file(wchar_t). The narrow path is the CRT's
    // code-page argv; filesystem::path reads that same encoding.
    const std::wstring wide = std::filesystem::path(path).wstring();
    return raw.open_file(wide.c_str());
#else
    return raw.open_file(path.c_str());
#endif
}

void openUnpacked(LibRaw &raw, const std::string &path) {
    checkCall(raw, openPath(raw, path), "open");
    raw.imgdata.rawparams.shot_select = 0;
    checkCall(raw, raw.unpack(), "unpack");
}

// _neutral (raw_decode.py:38). First three multipliers, float32 promoted to
// float64, then 1/gains and divide by the max. Both sources failing → ones(3).
std::array<double, 3> neutral(const float *multipliers, const float *fallback) {
    const float *sources[2] = {multipliers, fallback};
    for (const float *source : sources) {
        const double gains[3] = {static_cast<double>(source[0]), static_cast<double>(source[1]),
                                 static_cast<double>(source[2])};
        if (!(gains[0] > 0.0 && gains[1] > 0.0 && gains[2] > 0.0)) continue;
        const double scaled[3] = {1.0 / gains[0], 1.0 / gains[1], 1.0 / gains[2]};
        const double peak = std::max(scaled[0], std::max(scaled[1], scaled[2]));
        return {scaled[0] / peak, scaled[1] / peak, scaled[2] / peak};
    }
    return {1.0, 1.0, 1.0};
}

// _matrix (raw_decode.py:47). rgb_xyz_matrix is (4, 3) float32. astype float64,
// keep the first three rows. None when every element is 0.
std::optional<cv::Mat> colorMatrix(const float camXyz[4][3]) {
    cv::Mat matrix(3, 3, CV_64F);
    bool any = false;
    for (int row = 0; row < 3; ++row) {
        double *out = matrix.ptr<double>(row);
        for (int col = 0; col < 3; ++col) {
            out[col] = static_cast<double>(camXyz[row][col]);
            if (out[col] != 0.0) any = true;
        }
    }
    if (!any) return std::nullopt;
    return matrix;
}

// raw.sizes, captured before postprocess. cleft/ctop of 65535 mean "not set"
// (rawpy/_rawpy.pyx sizes). cwidth/cheight are left as stored, including 65535.
Sizes snapshotSizes(const LibRaw &raw) {
    const libraw_image_sizes_t &sizes = raw.imgdata.sizes;
    const libraw_raw_inset_crop_t &crop = sizes.raw_inset_crops[0];
    Sizes out;
    out.width = sizes.width;
    out.height = sizes.height;
    out.flip = sizes.flip;
    out.cropWidth = crop.cwidth;
    out.cropHeight = crop.cheight;
    out.cropLeft = crop.cleft == 65535 ? 0 : static_cast<int>(crop.cleft);
    out.cropTop = crop.ctop == 65535 ? 0 : static_cast<int>(crop.ctop);
    return out;
}

// rawpy 0.27 Params + apply_params for the call in raw_decode.py:84-96.
// Fields rawpy does not assign stay at the LibRaw 0.22.1 constructor
// (use_fuji_rotate, use_camera_matrix, use_p1_correction, user_cblack, gamm[2..]).
void applyPostprocess(LibRaw &raw, bool halfSize) {
    libraw_output_params_t &params = raw.imgdata.params;
    params.user_qual = -1;
    params.half_size = halfSize ? 1 : 0;
    params.four_color_rgb = 0;
    params.dcb_iterations = 0;
    params.dcb_enhance_fl = 0;
    params.fbdd_noiserd = 0;
    params.threshold = 0.f;
    params.med_passes = 0;
    params.use_camera_wb = 0;
    params.use_auto_wb = 0;
    params.user_mul[0] = 1.f;
    params.user_mul[1] = 1.f;
    params.user_mul[2] = 1.f;
    params.user_mul[3] = 1.f;
    params.output_color = 0;
    params.output_bps = 16;
    params.user_flip = 0;
    params.user_black = -1;
    params.user_sat = -1;
    params.no_auto_bright = 1;
    params.no_auto_scale = 0;
    params.auto_bright_thr = LIBRAW_DEFAULT_AUTO_BRIGHTNESS_THRESHOLD;
    params.adjust_maximum_thr = 0.f;
    params.bright = 1.f;
    params.highlight = 0;
    params.exp_correc = -1;
    params.exp_shift = 1.f;
    params.exp_preser = 0.f;
    params.bad_pixels = nullptr;
    // gamma=(1, 1) → gamm = (1/1, 1). Only the first two entries, as apply_params.
    params.gamm[0] = 1.0;
    params.gamm[1] = 1.0;
    params.aber[0] = 1.0;
    params.aber[2] = 1.0;
}

// pixels.astype(np.float32) / 65535.0. NumPy 2 keeps float32 (NEP 50).
// 0..65535 are exact in float32, and 65535.0 is exact, so this is one float32 divide.
cv::Mat cameraFloat(const libraw_processed_image_t *image) {
    if (image->type != LIBRAW_IMAGE_BITMAP || image->bits != 16)
        throw std::runtime_error("NOT-PORTED: postprocess image is not 16-bit bitmap");
    if (image->colors < 1 || image->colors > 4)
        throw std::runtime_error("NOT-PORTED: postprocess colors outside 1..4");
    const int channels = image->colors;
    cv::Mat out(image->height, image->width, CV_MAKETYPE(CV_32F, channels));
    const auto *src = reinterpret_cast<const std::uint16_t *>(image->data);
    const std::size_t rowSamples = static_cast<std::size_t>(image->width) * static_cast<std::size_t>(channels);
    for (int y = 0; y < image->height; ++y) {
        const std::uint16_t *row = src + static_cast<std::size_t>(y) * rowSamples;
        float *dst = out.ptr<float>(y);
        for (std::size_t i = 0; i < rowSamples; ++i) dst[i] = static_cast<float>(row[i]) / 65535.0f;
    }
    return out;
}

// _default_crop (raw_decode.py:64). Margins are in sensor pixels; half_size uses scale 2.
// A crop that would run past the image is ignored, same as the desktop.
cv::Mat defaultCrop(const cv::Mat &rgb, const Sizes &sizes, int scale) {
    if (sizes.cropWidth == 0 || sizes.cropHeight == 0) return rgb;
    const int left = sizes.cropLeft / scale;
    const int top = sizes.cropTop / scale;
    const int right = left + sizes.cropWidth / scale;
    const int bottom = top + sizes.cropHeight / scale;
    if (right > rgb.cols || bottom > rgb.rows) return rgb;
    const int width = right - left;
    const int height = bottom - top;
    if (width < 0 || height < 0) return rgb;
    return rgb(cv::Rect(left, top, width, height)).clone();
}

// _QUARTER_TURNS (raw_decode.py:61): LibRaw flip 3/5/6 → np.rot90 k=2/1/3.
// user_flip=0 leaves the LibRaw buffer unrotated; this is the turn the desktop applies after.
int quarterTurns(int flip) {
    if (flip == 3) return 2;
    if (flip == 5) return 1;
    if (flip == 6) return 3;
    return 0;
}

cv::Mat rotateQuarter(const cv::Mat &rgb, int turns) {
    cv::Mat out;
    if (turns == 1) cv::rotate(rgb, out, cv::ROTATE_90_COUNTERCLOCKWISE);
    else if (turns == 2) cv::rotate(rgb, out, cv::ROTATE_180);
    else if (turns == 3) cv::rotate(rgb, out, cv::ROTATE_90_CLOCKWISE);
    else return rgb;
    return out;
}

// cv2.resize(..., interpolation=cv2.INTER_AREA). Python round() is pyRoundInt.
// size is (width, height). Each side is at least 1.
cv::Mat resizeArea(const cv::Mat &rgb, int maxEdge) {
    const int longEdge = std::max(rgb.rows, rgb.cols);
    if (!(longEdge > maxEdge)) return rgb;
    if (longEdge == 0) throw std::runtime_error("resize scale on an empty image");
    const double scale = static_cast<double>(maxEdge) / static_cast<double>(longEdge);
    const long long width = std::max<long long>(1, pyRoundInt(static_cast<double>(rgb.cols) * scale));
    const long long height = std::max<long long>(1, pyRoundInt(static_cast<double>(rgb.rows) * scale));
    if (width > std::numeric_limits<int>::max() || height > std::numeric_limits<int>::max())
        throw std::overflow_error("resize dimension");
    cv::Mat out;
    cv::resize(rgb, out, cv::Size(static_cast<int>(width), static_cast<int>(height)), 0, 0, cv::INTER_AREA);
    return out;
}

}  // namespace

RawWhite readWhite(const std::string &path) {
    LibRaw raw;
    openUnpacked(raw, path);
    // camera_whitebalance is rawdata.color.cam_mul; daylight is pre_mul (rawpy 0.27).
    const libraw_colordata_t &color = raw.imgdata.rawdata.color;
    RawWhite out;
    out.asShotNeutral = neutral(color.cam_mul, color.pre_mul);
    out.colorMatrix = colorMatrix(color.cam_xyz);
    return out;
}

RawCapture decode(const std::string &path, std::optional<int> maxEdge) {
    LibRaw raw;
    openUnpacked(raw, path);
    const libraw_colordata_t &color = raw.imgdata.rawdata.color;
    const std::array<double, 3> asShot = neutral(color.cam_mul, color.pre_mul);
    std::optional<cv::Mat> matrix = colorMatrix(color.cam_xyz);
    // sizes, including flip, before postprocess. half_size changes them afterwards.
    const Sizes sizes = snapshotSizes(raw);
    const bool requested = maxEdge.has_value() && *maxEdge != 0;
    const int longEdge = std::max(sizes.width, sizes.height);
    const bool small = requested && static_cast<long long>(longEdge) >= 2LL * static_cast<long long>(*maxEdge);
    applyPostprocess(raw, small);
    checkCall(raw, raw.dcraw_process(), "dcraw_process");
    int error = 0;
    MemImage processed(raw.dcraw_make_mem_image(&error));
    // rawpy handle_error(errcode) then asserts the buffer is a bitmap.
    checkCall(raw, error, "dcraw_make_mem_image");
    if (!processed.image) throw std::runtime_error("dcraw_make_mem_image: null image");
    cv::Mat rgb = cameraFloat(processed.image);
    LibRaw::dcraw_clear_mem(processed.image);
    processed.image = nullptr;
    rgb = defaultCrop(rgb, sizes, small ? 2 : 1);
    const int turns = quarterTurns(sizes.flip);
    if (turns) rgb = rotateQuarter(rgb, turns);
    // The pinned desktop has cv2. A missing cv2 on the desktop skips this resize.
    if (requested) rgb = resizeArea(rgb, *maxEdge);
    RawCapture capture;
    capture.cameraRgb = rgb;
    capture.asShotNeutral = asShot;
    capture.colorMatrix = std::move(matrix);
    return capture;
}

}  // namespace fpk::edit
