#include "pending/pipeline_camera_api.h"

#include "exif_read.h"

#if defined(__GNUC__) || defined(__clang__)
#define FPK_EDIT_WEAK __attribute__((weak))
#else
#define FPK_EDIT_WEAK
#endif

namespace fpk::edit {

// pipeline._camera: read_exif(path).get('camera') or ''
FPK_EDIT_WEAK std::string camera(const std::string &path) {
    const fpk::img::ExifFields fields = fpk::img::readExif(path);
    if (fields.camera && !fields.camera->empty()) return *fields.camera;
    return std::string();
}

}  // namespace fpk::edit
