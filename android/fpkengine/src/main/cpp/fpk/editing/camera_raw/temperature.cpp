#include "temperature.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace fpk::edit {

namespace {

// temperature._ROBERTSON. Reciprocal megakelvin, u, v, slope. The decimal
// text is the Python tuple, so each double is the same rounding.
struct IsoLine {
    double reciprocal;
    double u;
    double v;
    double slope;
};

constexpr IsoLine kRobertson[] = {
    {0.0, 0.18006, 0.26352, -0.24341},   {10.0, 0.18066, 0.26589, -0.25479},
    {20.0, 0.18133, 0.26846, -0.26876},  {30.0, 0.18208, 0.27119, -0.28539},
    {40.0, 0.18293, 0.27407, -0.30470},  {50.0, 0.18388, 0.27709, -0.32675},
    {60.0, 0.18494, 0.28021, -0.35156},  {70.0, 0.18611, 0.28342, -0.37915},
    {80.0, 0.18740, 0.28668, -0.40955},  {90.0, 0.18880, 0.28997, -0.44278},
    {100.0, 0.19032, 0.29326, -0.47888}, {125.0, 0.19462, 0.30141, -0.58204},
    {150.0, 0.19962, 0.30921, -0.70471}, {175.0, 0.20525, 0.31647, -0.84901},
    {200.0, 0.21142, 0.32312, -1.0182},  {225.0, 0.21807, 0.32909, -1.2168},
    {250.0, 0.22511, 0.33439, -1.4512},  {275.0, 0.23247, 0.33904, -1.7298},
    {300.0, 0.24010, 0.34308, -2.0637},  {325.0, 0.24702, 0.34655, -2.4681},
    {350.0, 0.25591, 0.34951, -2.9641},  {375.0, 0.26400, 0.35200, -3.5814},
    {400.0, 0.27218, 0.35407, -4.3633},  {425.0, 0.28039, 0.35577, -5.3762},
    {450.0, 0.28863, 0.35714, -6.7262},  {475.0, 0.29685, 0.35823, -8.5955},
    {500.0, 0.30505, 0.35907, -11.324},  {525.0, 0.31320, 0.35968, -15.628},
    {550.0, 0.32129, 0.36011, -23.325},  {575.0, 0.32931, 0.36038, -40.770},
    {600.0, 0.33724, 0.36051, -116.45},
};

constexpr int kRobertsonCount = static_cast<int>(sizeof kRobertson / sizeof kRobertson[0]);
static_assert(kRobertsonCount == 31, "temperature._ROBERTSON has 31 rows");

// temperature._unit. math.hypot(du, dv), then each component divided by that length.
std::pair<double, double> _unit(double du, double dv) {
    const double length = std::hypot(du, dv);
    return {du / length, dv / length};
}

}  // namespace

std::pair<double, double> xyToTemperature(double x, double y) {
    const double denominator = 1.5 - x + 6.0 * y;
    const double u = 2.0 * x / denominator;
    const double v = 3.0 * y / denominator;
    double lastDt = 0.0;
    double lastDu = 0.0;
    double lastDv = 0.0;
    const int last = kRobertsonCount - 1;
    for (int index = 1; index <= last; ++index) {
        const std::pair<double, double> step = _unit(1.0, kRobertson[index].slope);
        const double du = step.first;
        const double dv = step.second;
        double uu = u - kRobertson[index].u;
        double vv = v - kRobertson[index].v;
        double dt = -uu * dv + vv * du;
        if (dt <= 0.0 || index == last) {
            dt = -std::min(dt, 0.0);
            const double f = index == 1 ? 0.0 : dt / (lastDt + dt);
            const IsoLine &low = kRobertson[index - 1];
            const IsoLine &high = kRobertson[index];
            const double temperature = 1.0e6 / (low.reciprocal * f + high.reciprocal * (1.0 - f));
            uu = u - (low.u * f + high.u * (1.0 - f));
            vv = v - (low.v * f + high.v * (1.0 - f));
            const std::pair<double, double> direction =
                _unit(du * (1.0 - f) + lastDu * f, dv * (1.0 - f) + lastDv * f);
            return {temperature, (uu * direction.first + vv * direction.second) * TINT_SCALE};
        }
        lastDt = dt;
        lastDu = du;
        lastDv = dv;
    }
    throw std::runtime_error("unreachable");
}

std::pair<double, double> temperatureToXy(double temperature, double tint) {
    const double reciprocal = 1.0e6 / std::max(MIN_TEMPERATURE, std::min(MAX_TEMPERATURE, temperature));
    const double offset = tint / TINT_SCALE;
    const int last = kRobertsonCount - 2;
    for (int index = 0; index < kRobertsonCount - 1; ++index) {
        const IsoLine &low = kRobertson[index];
        const IsoLine &high = kRobertson[index + 1];
        if (reciprocal < high.reciprocal || index == last) {
            const double f = (high.reciprocal - reciprocal) / (high.reciprocal - low.reciprocal);
            double u = low.u * f + high.u * (1.0 - f);
            double v = low.v * f + high.v * (1.0 - f);
            const std::pair<double, double> du1 = _unit(1.0, low.slope);
            const std::pair<double, double> du2 = _unit(1.0, high.slope);
            const std::pair<double, double> direction = _unit(du1.first * f + du2.first * (1.0 - f), du1.second * f + du2.second * (1.0 - f));
            u += direction.first * offset;
            v += direction.second * offset;
            const double denominator = u - 4.0 * v + 2.0;
            return {1.5 * u / denominator, v / denominator};
        }
    }
    throw std::runtime_error("unreachable");
}

}  // namespace fpk::edit
