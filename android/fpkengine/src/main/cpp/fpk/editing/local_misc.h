// local_ops.py functions that are not dehaze, detail, grain_soften, texture, or clarity.
// Python names in camelCase. Optional dicts are nullptr (Python None).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

// Python GRAIN_SEED. A fresh np.random.default_rng(grainSeed), first draw only.
constexpr std::uint64_t grainSeed = 20251;

// One stored tuning value. A list of lists is Kind::Curves (band_detail).
struct Param {
    enum class Kind { Number, List, Curves };
    Kind kind = Kind::Number;
    double number = 0;
    std::vector<double> list;
    std::vector<std::vector<double>> curves;
};

// One operator dict. `order` is the desktop insertion order.
struct OpParams {
    std::vector<std::string> order;
    std::map<std::string, Param> values;
};

struct OpBook {
    std::vector<std::string> order;
    std::map<std::string, OpParams> ops;
    const OpParams &at(const std::string &name) const { return ops.at(name); }
};

// Numpy image shape (height, width) and the vignette crop box (left, top, right, bottom).
struct Hw {
    int height = 0;
    int width = 0;
};

struct CropBox {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

// JSON value that keeps ints distinct from floats, for save_tuning.
struct PyValue {
    enum class Kind { Null, Bool, Int, Float, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolean = false;
    std::string integer;
    double number = 0;
    std::string text;
    std::vector<PyValue> array;
    std::vector<std::pair<std::string, PyValue>> object;
};

// Desktop reads photoCulling/data/local_tuning.json. The phone uses the same JSON
// from the edit blob ("local_tuning.json") when this path is empty.
// A probe sets the desktop file so both sides merge the same text.
void setTuningFile(const std::string &path);

const OpBook &tuning();
void localMiscForget();
std::string tuningReport();

PyValue parseStoredJson(const std::string &text);
void saveTuning(const PyValue &stored);

// _luma. Float32 linear uses working_space luma. Float64 linear does the same
// weights in float64 and casts to float32 once, which is what ws.luma does.
cv::Mat luma(const cv::Mat &linear, const std::string &space = "srgb");

int pixels(double fraction, const cv::Mat &rgb);

cv::Mat box(const cv::Mat &x, int size);
cv::Mat gaussian(const cv::Mat &x, double sigma);

// _interp: np.interp in float64, then one astype to x's dtype.
cv::Mat interp(const cv::Mat &x, const std::vector<double> &knots, const std::vector<double> &values);

// np.interp itself: always float64, same shape. grain's tone weight uses this.
cv::Mat npInterp(const cv::Mat &x, const std::vector<double> &knots, const std::vector<double> &values);

cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius, double eps);
cv::Mat smoothBase(const cv::Mat &picture, double fraction, double eps);

cv::Mat withSaturation(const cv::Mat &rgb, double factor, const std::string &space = "srgb");
cv::Mat withSaturation(const cv::Mat &rgb, const cv::Mat &factor, const std::string &space = "srgb");

cv::Mat localMiscSmoothstep(double edge0, double edge1, const cv::Mat &value);

cv::Mat highlights(const cv::Mat &rgb, double amount, const OpParams *params = nullptr,
                   const std::string &space = "srgb");
cv::Mat shadows(const cv::Mat &rgb, double amount, const OpParams *params = nullptr,
                const std::string &space = "srgb");
cv::Mat regions(const cv::Mat &rgb, double highlightAmount, double shadowAmount,
                const std::string &space = "srgb");
double photoKey(const cv::Mat &luma);
cv::Mat regionTone(const cv::Mat &rgb, double amount, const OpParams &params,
                   const std::string &space = "srgb");

cv::Mat vignetteMask(Hw shape, double midpoint = 0.5, double roundness = 0.0, double feather = 0.5,
                     const CropBox *frame = nullptr, const OpParams *params = nullptr);
cv::Mat vignetteFactor(const cv::Mat &mask, const cv::Mat &bright, double amount, double highlights = 0.0,
                       const OpParams *params = nullptr);
cv::Mat vignette(const cv::Mat &rgb, double amount, double midpoint = 0.5, double roundness = 0.0,
                 double feather = 0.5, double highlights = 0.0, const CropBox *frame = nullptr,
                 const OpParams *params = nullptr);

cv::Mat sharpen(const cv::Mat &rgb, double amount, double radius, double detail, double masking,
                double ratio = 1.0, const OpParams *params = nullptr);
cv::Mat denoise(const cv::Mat &rgb, double lumaAmount, double colorAmount, double ratio = 1.0,
                const OpParams *params = nullptr);

// `seed` is a fresh np.random.default_rng(seed). These draws are that generator's
// first standard_normal. grain passes grainSeed that way.
cv::Mat mixedNoise(Hw shape, double lag, std::uint64_t seed);
cv::Mat particleNoise(Hw shape, double sigma, double ring, std::uint64_t seed);
std::pair<cv::Mat, double> fullGrain(Hw shape, double amount, double size, double roughness, const OpParams &params,
                                    std::uint64_t seed);
cv::Mat grain(const cv::Mat &rgb, double amount, double size = 25.0, double roughness = 50.0, double ratio = 1.0,
              const OpParams *params = nullptr, bool soften = true);

// Build one operator dict from a JSON object (probe / tests). Not a Python function.
OpParams opParamsFromJson(const std::string &objectText);

}  // namespace fpk::edit
