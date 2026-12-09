// xmp_write.py TINT_STEP (xmp_write.py:38) and shifted_kelvin (xmp_write.py:406).
// xmp_write.h does not export them. A strong definition in xmp_write.cpp overrides the weak one.
#pragma once

namespace fpk::edit {

// Python floats. 1.15 is not a binary-exact tenth; the literal is the same rounding as Python's 1.15.
constexpr double TINT_STEP = 1.15;
constexpr double MIRED_PER_STEP = 2.5;
constexpr double MIN_KELVIN = 2000.0;
constexpr double MAX_KELVIN = 50000.0;

// shifted_kelvin(warmth, base). Both arguments are Python floats (double).
double shiftedKelvin(double warmth, double base);

}  // namespace fpk::edit
