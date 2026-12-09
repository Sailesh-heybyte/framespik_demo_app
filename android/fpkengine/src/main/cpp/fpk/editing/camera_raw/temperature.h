// Temperature and tint as Lightroom shows them, to and from CIE xy.
// camera_raw/temperature.py. Python floats are double here.
#pragma once

#include <utility>

namespace fpk::edit {

constexpr double TINT_SCALE = -3000.0;
constexpr double MIN_TEMPERATURE = 2000.0;
constexpr double MAX_TEMPERATURE = 50000.0;

// temperature.xy_to_temperature
std::pair<double, double> xyToTemperature(double x, double y);
// temperature.temperature_to_xy
std::pair<double, double> temperatureToXy(double temperature, double tint);

}  // namespace fpk::edit
