// Small numpy behaviours the culling code leans on, kept identical where they decide things.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace fpk::npy {

// np.interp(x, xp, fp) for increasing xp (ties keep numpy's right-hand pick).
inline double interp(double x, const double *xp, const double *fp, size_t n) {
    if (n == 0) return 0.0;
    if (x <= xp[0]) return x < xp[0] ? fp[0] : fp[0];
    if (x >= xp[n - 1]) return fp[n - 1];
    size_t j = 0;
    while (j + 1 < n && xp[j + 1] <= x) ++j;
    if (xp[j] == x) return fp[j];
    const double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
    return slope * (x - xp[j]) + fp[j];
}

template <size_t N>
inline double interp(double x, const double (&xp)[N], const double (&fp)[N]) {
    return interp(x, xp, fp, N);
}

// Python round(value, digits): correctly rounded, ties to even on the exact binary value.
inline double pyRound(double value, int digits) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.*f", digits, value);
    return std::strtod(buffer, nullptr);
}

// Python round(value) to an int (ties to even).
inline long pyRoundInt(double value) { return static_cast<long>(std::nearbyint(value)); }

// np.percentile(values, q) with the default 'linear' method.
inline double percentile(std::vector<double> values, double q) {
    if (values.empty()) return std::nan("");
    std::sort(values.begin(), values.end());
    const double rank = q / 100.0 * static_cast<double>(values.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(rank));
    const size_t hi = std::min(lo + 1, values.size() - 1);
    const double t = rank - static_cast<double>(lo);
    // numpy's _lerp: a + (b - a) * t, flipped to b - (b - a) * (1 - t) past the midpoint.
    const double a = values[lo], b = values[hi];
    const double diff = b - a;
    return t >= 0.5 ? b - diff * (1.0 - t) : a + diff * t;
}

// np.median of float32 values: the middle value, or the float32 mean of the middle two.
inline float medianF32(std::vector<float> values) {
    if (values.empty()) return std::nanf("");
    const size_t n = values.size();
    std::sort(values.begin(), values.end());
    if (n % 2) return values[n / 2];
    return (values[n / 2 - 1] + values[n / 2]) / 2.0f;
}

// numpy's pairwise sum for float32 data, accumulated in float32 (ndarray.sum / mean).
inline float pairwiseF32(const float *a, size_t n) {
    if (n < 8) {
        float res = -0.0f;
        for (size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= 128) {
        float r[8];
        for (int j = 0; j < 8; ++j) r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8)
            for (int j = 0; j < 8; ++j) r[j] += a[i + j];
        float res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwiseF32(a, n2) + pairwiseF32(a + n2, n - n2);
}

inline float meanF32(const std::vector<float> &v) {
    return (0.0f + pairwiseF32(v.data(), v.size())) / static_cast<float>(v.size());
}

inline double clip(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }


// numpy's pairwise sum for float64 data (ndarray.sum / mean on float64).
inline double pairwiseF64(const double *a, size_t n) {
    if (n < 8) {
        double res = -0.0;
        for (size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= 128) {
        double r[8];
        for (int j = 0; j < 8; ++j) r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8)
            for (int j = 0; j < 8; ++j) r[j] += a[i + j];
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwiseF64(a, n2) + pairwiseF64(a + n2, n - n2);
}

inline double meanF64(const std::vector<double> &values) {
    return pairwiseF64(values.data(), values.size()) / static_cast<double>(values.size());
}

// np.median / statistics.median of float64 values.
inline double medianF64(std::vector<double> values) {
    if (values.empty()) return std::nan("");
    const size_t n = values.size();
    std::sort(values.begin(), values.end());
    if (n % 2) return values[n / 2];
    return (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

}  // namespace fpk::npy
