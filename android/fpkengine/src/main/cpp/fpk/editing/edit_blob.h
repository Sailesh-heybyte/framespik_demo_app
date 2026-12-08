// The edit-data blob written by engine-tests/gen/gen_edit_data.py.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fpk::edit {

enum class BlobDtype : uint8_t {
    F4 = 1,
    F8 = 2,
    I4 = 3,
    I8 = 4,
    U1 = 5,
    U2 = 6,
    B1 = 7,
    Bytes = 8,
    StrList = 9,
    I2 = 10,  // int16, used by the Lightroom response tables
};

struct BlobArray {
    BlobDtype dtype = BlobDtype::Bytes;
    std::vector<uint64_t> shape;
    std::vector<uint8_t> bytes;
    std::vector<std::string> strings;
};

// Loads and verifies the blob. Throws if the file is missing, the magic or version is wrong,
// or the SHA-256 of the entry section does not match. A failed load leaves the previous store empty.
void loadEditBlob(const std::string &path);

bool editBlobLoaded();
std::string editBlobDesktop();

const BlobArray *blobFind(const std::string &name);
std::vector<std::string> blobNames();

const float *blobF32(const BlobArray &array, size_t *count);
const double *blobF64(const BlobArray &array, size_t *count);
std::string blobUtf8(const BlobArray &array);

}  // namespace fpk::edit
