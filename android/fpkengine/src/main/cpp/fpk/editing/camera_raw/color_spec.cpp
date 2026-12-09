#include "color_spec.h"

#include <cmath>
#include <cstddef>
#include <stdexcept>

#include "../pending/temperature_api.h"

namespace fpk::edit {

namespace {

constexpr int kNeutralIterations = 30;

double clip(double value, double lo, double hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

// ndarray.max on three float64 values: keep the first of an equal pair.
double highest(double a, double b, double c) {
    double peak = a;
    if (b > peak) peak = b;
    if (c > peak) peak = c;
    return peak;
}

// n < 8 pairwise sum starts at -0 and adds in order.
double sum3(const double *value) {
    double total = -0.0;
    total += value[0];
    total += value[1];
    total += value[2];
    return total;
}

// np.maximum(value, 1e-9) with the scalar second. NaN stays NaN.
double atLeast(double value, double floor) {
    if (value < floor) return floor;
    return value;
}

// 3x3 @ 3x3 in double. One column is s = a0*b0; s = s+a1*b1; s = s+a2*b2.
Mat3d mul3(const Mat3d &a, const Mat3d &b) {
    Mat3d out;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            double sum = a.m[row * 3] * b.m[col];
            sum = sum + a.m[row * 3 + 1] * b.m[3 + col];
            sum = sum + a.m[row * 3 + 2] * b.m[6 + col];
            out.m[row * 3 + col] = sum;
        }
    }
    return out;
}

Vec3d mulv(const Mat3d &a, const Vec3d &v) {
    Vec3d out;
    for (int row = 0; row < 3; ++row) {
        double sum = a.m[row * 3] * v.v[0];
        sum = sum + a.m[row * 3 + 1] * v.v[1];
        sum = sum + a.m[row * 3 + 2] * v.v[2];
        out.v[row] = sum;
    }
    return out;
}

// Cofactor inverse. np.linalg.inv is LAPACK; float64 stays inside the 1e-12 rule.
// The same expression is adobe_tables.cpp inv3. A zero determinant is LinAlgError.
Mat3d inv3(const Mat3d &a) {
    const double a00 = a.m[0], a01 = a.m[1], a02 = a.m[2];
    const double a10 = a.m[3], a11 = a.m[4], a12 = a.m[5];
    const double a20 = a.m[6], a21 = a.m[7], a22 = a.m[8];
    const double c00 = a11 * a22 - a12 * a21;
    const double c01 = a12 * a20 - a10 * a22;
    const double c02 = a10 * a21 - a11 * a20;
    const double det = a00 * c00 + a01 * c01 + a02 * c02;
    if (det == 0.0 || !std::isfinite(det)) throw std::runtime_error("singular matrix");
    Mat3d out;
    out.m[0] = c00 / det;
    out.m[3] = c01 / det;
    out.m[6] = c02 / det;
    out.m[1] = (a02 * a21 - a01 * a22) / det;
    out.m[4] = (a00 * a22 - a02 * a20) / det;
    out.m[7] = (a01 * a20 - a00 * a21) / det;
    out.m[2] = (a01 * a12 - a02 * a11) / det;
    out.m[5] = (a02 * a10 - a00 * a12) / det;
    out.m[8] = (a00 * a11 - a01 * a10) / det;
    return out;
}

Mat3d diagonal(double a, double b, double c) {
    Mat3d out;
    out.m[0] = a;
    out.m[4] = b;
    out.m[8] = c;
    return out;
}

bool sameMapShape(const LookTable &a, const LookTable &b) {
    return a.hueDivisions == b.hueDivisions && a.satDivisions == b.satDivisions && a.valDivisions == b.valDivisions &&
           a.deltas.size() == b.deltas.size();
}

Mat3d requireMatrix(const std::optional<Mat3d> &matrix) {
    if (!matrix) throw std::runtime_error("color matrix is missing");
    return *matrix;
}

}  // namespace

Mat3d prophotoToXyz() {
    Mat3d out;
    const double values[9] = {0.7976749, 0.1351917, 0.0313534, 0.2880402, 0.7118741, 0.0000857, 0.0000000, 0.0000000,
                              0.8252100};
    for (int i = 0; i < 9; ++i) out.m[i] = values[i];
    return out;
}

Mat3d xyzToProphoto() {
    static const Mat3d cached = inv3(prophotoToXyz());
    return cached;
}

Mat3d bradfordMatrix() {
    Mat3d out;
    const double values[9] = {0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
    for (int i = 0; i < 9; ++i) out.m[i] = values[i];
    return out;
}

double illuminant(int code) {
    switch (code) {
    case 1:
        return 5500.0;
    case 2:
        return 4150.0;
    case 3:
        return 2850.0;
    case 4:
        return 5500.0;
    case 9:
        return 5500.0;
    case 10:
        return 6500.0;
    case 11:
        return 7500.0;
    case 12:
        return 6430.0;
    case 13:
        return 5000.0;
    case 14:
        return 4150.0;
    case 15:
        return 3450.0;
    case 16:
        return 2940.0;
    case 17:
        return 2856.0;
    case 18:
        return 4874.0;
    case 19:
        return 6774.0;
    case 20:
        return 5503.0;
    case 21:
        return 6504.0;
    case 22:
        return 7504.0;
    case 23:
        return 5003.0;
    case 24:
        return 3200.0;
    default:
        return 5000.0;
    }
}

Vec3d xyToXyz(std::pair<double, double> xy) {
    const double x = xy.first;
    const double y = xy.second;
    Vec3d out;
    out.v[0] = x / y;
    out.v[1] = 1.0;
    out.v[2] = ((1.0 - x) - y) / y;
    return out;
}

std::pair<double, double> xyzToXy(const Vec3d &xyz) {
    const double total = sum3(xyz.v);
    if (total <= 0) return D50_XY;
    return {xyz.v[0] / total, xyz.v[1] / total};
}

Mat3d bradford(std::pair<double, double> sourceXy, std::pair<double, double> targetXy) {
    const Mat3d matrix = bradfordMatrix();
    const Vec3d source = mulv(matrix, xyToXyz(sourceXy));
    const Vec3d target = mulv(matrix, xyToXyz(targetXy));
    double scale[3];
    for (int i = 0; i < 3; ++i) {
        const double ratio = target.v[i] / atLeast(source.v[i], 1e-9);
        scale[i] = clip(ratio, 0.1, 10.0);
    }
    const Mat3d adapted = mul3(inv3(matrix), diagonal(scale[0], scale[1], scale[2]));
    return mul3(adapted, matrix);
}

std::optional<Mat3d> blend(const std::optional<Mat3d> &first, const std::optional<Mat3d> &second, double weight) {
    if (!first) return second;
    if (!second) return first;
    const double oneMinus = 1.0 - weight;
    Mat3d out;
    for (int i = 0; i < 9; ++i) {
        const double a = weight * first->m[i];
        const double b = oneMinus * second->m[i];
        out.m[i] = a + b;
    }
    return out;
}

double blendWeight(const CameraProfile &profile, std::pair<double, double> xy) {
    if (!profile.dualIlluminant()) return 1.0;
    double t1 = illuminant(profile.illuminant1);
    double t2 = illuminant(profile.illuminant2);
    bool flipped = false;
    if (t1 > t2) {
        const double swap = t1;
        t1 = t2;
        t2 = swap;
        flipped = true;
    }
    const double temperature = xyToTemperature(xy.first, xy.second).first;
    double weight;
    if (temperature <= t1) weight = 1.0;
    else if (temperature >= t2) weight = 0.0;
    else {
        const double invTemperature = 1.0 / temperature;
        const double invT1 = 1.0 / t1;
        const double invT2 = 1.0 / t2;
        weight = (invTemperature - invT2) / (invT1 - invT2);
    }
    if (flipped) return 1.0 - weight;
    return weight;
}

std::optional<LookTable> blendMap(const CameraProfile &profile, double weight) {
    const std::optional<LookTable> &one = profile.hueSatMap1;
    const std::optional<LookTable> &two = profile.hueSatMap2;
    if (!one || !two || !sameMapShape(*one, *two)) return one ? one : two;
    // NumPy 2 keeps a Python float times float32 in float32. 1.0 - weight is float64, then cast.
    const float share = static_cast<float>(weight);
    const float rest = static_cast<float>(1.0 - weight);
    LookTable out;
    out.hueDivisions = one->hueDivisions;
    out.satDivisions = one->satDivisions;
    out.valDivisions = one->valDivisions;
    out.srgbEncoded = one->srgbEncoded;
    out.minAmount = 0.0;
    out.maxAmount = 1.0;
    out.deltas.resize(one->deltas.size());
    for (std::size_t i = 0; i < one->deltas.size(); ++i) {
        const float a = share * one->deltas[i];
        const float b = rest * two->deltas[i];
        out.deltas[i] = a + b;
    }
    return out;
}

std::optional<Mat3d> colorMatrix(const CameraProfile &profile, std::pair<double, double> xy) {
    return blend(profile.colorMatrix1, profile.colorMatrix2, blendWeight(profile, xy));
}

Vec3d neutralForXy(const CameraProfile &profile, std::pair<double, double> xy) {
    const Mat3d matrix = requireMatrix(colorMatrix(profile, xy));
    Vec3d neutral = mulv(matrix, xyToXyz(xy));
    const double peak = highest(neutral.v[0], neutral.v[1], neutral.v[2]);
    const double scale = peak < 1e-9 ? 1e-9 : peak;
    for (int i = 0; i < 3; ++i) neutral.v[i] = clip(neutral.v[i] / scale, 0.001, 1.0);
    return neutral;
}

std::pair<double, double> xyForNeutral(const CameraProfile &profile, const Vec3d &neutral) {
    std::pair<double, double> xy = D50_XY;
    for (int iteration = 0; iteration < kNeutralIterations; ++iteration) {
        const Mat3d matrix = requireMatrix(colorMatrix(profile, xy));
        const Vec3d foundXyz = mulv(inv3(matrix), neutral);
        const std::pair<double, double> found = xyzToXy(foundXyz);
        const double gap = std::fabs(found.first - xy.first) + std::fabs(found.second - xy.second);
        if (gap < 1e-7) return found;
        const double nextX = (xy.first + found.first) / 2.0;
        const double nextY = (xy.second + found.second) / 2.0;
        xy = std::pair<double, double>(nextX, nextY);
    }
    return xy;
}

std::pair<double, double> temperatureForNeutral(const CameraProfile &profile, const Vec3d &neutral) {
    const std::pair<double, double> xy = xyForNeutral(profile, neutral);
    return xyToTemperature(xy.first, xy.second);
}

ColorTransform colorTransform(const CameraProfile &profile, double temperature, double tint) {
    const std::pair<double, double> xy = temperatureToXy(temperature, tint);
    const double weight = blendWeight(profile, xy);
    const Vec3d neutral = neutralForXy(profile, xy);
    const std::optional<Mat3d> forward = blend(profile.forwardMatrix1, profile.forwardMatrix2, weight);
    Mat3d cameraToXyz;
    if (forward) {
        const Mat3d diag = diagonal(1.0 / neutral.v[0], 1.0 / neutral.v[1], 1.0 / neutral.v[2]);
        cameraToXyz = mul3(*forward, diag);
    } else {
        const Mat3d matrix = requireMatrix(colorMatrix(profile, xy));
        Mat3d toCamera = mul3(matrix, bradford(D50_XY, xy));
        const Vec3d white = mulv(toCamera, xyToXyz(D50_XY));
        const double peak = highest(white.v[0], white.v[1], white.v[2]);
        for (int i = 0; i < 9; ++i) {
            const double scaled = toCamera.m[i] / peak;
            toCamera.m[i] = scaled;
        }
        cameraToXyz = inv3(toCamera);
    }
    const Mat3d prophoto = mul3(xyzToProphoto(), cameraToXyz);
    ColorTransform out;
    for (int i = 0; i < 9; ++i) out.cameraToProphoto.m[i] = static_cast<float>(prophoto.m[i]);
    out.hueSatMap = blendMap(profile, weight);
    out.weight = weight;
    out.neutral = neutral;
    out.temperature = temperature;
    out.tint = tint;
    return out;
}

}  // namespace fpk::edit
