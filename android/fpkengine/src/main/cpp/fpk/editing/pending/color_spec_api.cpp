// temperatureForNeutral and colorTransform are defined in camera_raw/color_spec.cpp.
// That file is compiled against pending/dcp_api.h's CameraProfile (Mat3d).
// This header's declarations use dcp.h's CameraProfile (Matrix9). dcp_api.h
// asserts the two optional-matrix layouts match. A second function body here
// would be the one MSVC links, so this file does not define them.
#include "pending/color_spec_api.h"
