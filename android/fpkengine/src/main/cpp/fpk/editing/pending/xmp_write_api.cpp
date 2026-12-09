// shiftedKelvin is defined in xmp_write.cpp. A second body, weak or not, is a
// duplicate symbol on MSVC. The constants and the declaration stay in the header
// because edit_source.cpp reads TINT_STEP from there.
#include "pending/xmp_write_api.h"
