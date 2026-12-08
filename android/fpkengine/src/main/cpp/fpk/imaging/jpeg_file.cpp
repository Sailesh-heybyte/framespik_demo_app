#include "jpeg_file.h"

#include <algorithm>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>

extern "C" {
#include <jerror.h>
#include <jpeglib.h>
}

namespace fpk::img {

namespace {

uint16_t be16(const uint8_t *p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

bool isSof(int marker) {
    return (marker >= 0xFFC0 && marker <= 0xFFCF && marker != 0xFFC4 && marker != 0xFFC8 && marker != 0xFFCC) ||
           marker == 0xFFDE;
}

// Markers Pillow reads a length and body for (SOF, DHT, DAC, SOS, DQT, DNL, DRI, DHP, EXP, APPn, COM).
bool hasSegment(int marker) {
    if (isSof(marker)) return true;
    switch (marker) {
        case 0xFFC4: case 0xFFCC: case 0xFFDA: case 0xFFDB: case 0xFFDC: case 0xFFDD: case 0xFFDF: case 0xFFFE:
            return true;
        default:
            return marker >= 0xFFE0 && marker <= 0xFFEF;
    }
}

bool inMarkerTable(int marker) { return marker >= 0xFFC0 && marker <= 0xFFFE; }

struct ErrorManager {
    jpeg_error_mgr pub;
    jmp_buf jump;
};

void onError(j_common_ptr cinfo) {
    auto *err = reinterpret_cast<ErrorManager *>(cinfo->err);
    std::longjmp(err->jump, 1);
}

void onMessage(j_common_ptr cinfo, int level) {
    // A file that ends early is an error to Pillow ("image file is truncated").
    if (level == -1 && cinfo->err->msg_code == JWRN_JPEG_EOF) {
        auto *err = reinterpret_cast<ErrorManager *>(cinfo->err);
        std::longjmp(err->jump, 1);
    }
}

}  // namespace

JpegInfo readJpegInfo(const uint8_t *data, size_t size) {
    if (size < 3 || data[0] != 0xFF || data[1] != 0xD8 || data[2] != 0xFF) {
        throw std::runtime_error("not a JPEG file");
    }
    JpegInfo info;
    std::vector<std::vector<uint8_t>> icclist;
    bool sawSof = false;
    size_t pos = 3;
    int s = 0xFF;  // the byte last read, as in JpegImageFile._open
    while (true) {
        int marker;
        if (s == 0xFF) {
            if (pos >= size) throw std::runtime_error("truncated JPEG header");
            marker = (0xFF << 8) | data[pos++];
        } else {
            if (pos >= size) throw std::runtime_error("truncated JPEG header");
            s = data[pos++];
            continue;
        }
        if (inMarkerTable(marker)) {
            if (hasSegment(marker)) {
                if (pos + 2 > size) throw std::runtime_error("truncated JPEG header");
                const int n = be16(data + pos) - 2;
                pos += 2;
                if (n < 0 || pos + static_cast<size_t>(n) > size) throw std::runtime_error("truncated JPEG header");
                const uint8_t *seg = data + pos;
                if (isSof(marker)) {
                    if (n < 6) throw std::runtime_error("bad SOF");
                    info.height = be16(seg + 1);
                    info.width = be16(seg + 3);
                    if (seg[0] != 8) throw std::runtime_error("cannot handle non 8-bit layers");
                    info.components = seg[5];
                    if (info.components != 1 && info.components != 3 && info.components != 4) {
                        throw std::runtime_error("cannot handle this many layers");
                    }
                    sawSof = true;
                    if (!icclist.empty()) {
                        std::sort(icclist.begin(), icclist.end());
                        if (icclist[0].size() > 13 && icclist[0][13] == icclist.size()) {
                            std::vector<uint8_t> profile;
                            for (const auto &part : icclist) {
                                if (part.size() > 14) profile.insert(profile.end(), part.begin() + 14, part.end());
                            }
                            info.icc = profile;
                        } else {
                            info.icc = std::nullopt;
                        }
                        icclist.clear();
                    }
                } else if (marker == 0xFFE1 && n >= 6 && std::memcmp(seg, "Exif\0\0", 6) == 0) {
                    if (info.exif.empty()) {
                        info.exif.assign(seg, seg + n);
                    } else {
                        info.exif.insert(info.exif.end(), seg + 6, seg + n);
                    }
                } else if (marker == 0xFFE1 && n >= 29 && std::memcmp(seg, "http://ns.adobe.com/xap/1.0/\0", 29) == 0) {
                    info.xmp.assign(seg + 29, seg + n);
                } else if (marker == 0xFFE2 && n >= 12 && std::memcmp(seg, "ICC_PROFILE\0", 12) == 0) {
                    icclist.emplace_back(seg, seg + n);
                } else if (marker == 0xFFDB) {
                    // DQT: Pillow rejects a table shorter than it says.
                    size_t at = 0;
                    while (at < static_cast<size_t>(n)) {
                        const int precision = (seg[at] / 16 == 0) ? 1 : 2;
                        const size_t length = 1 + precision * 64;
                        if (static_cast<size_t>(n) - at < length) throw std::runtime_error("bad quantization table");
                        at += length;
                    }
                }
                pos += static_cast<size_t>(n);
            }
            if (marker == 0xFFDA) break;
            if (pos >= size) throw std::runtime_error("truncated JPEG header");
            s = data[pos++];
        } else if (marker == 0xFF00 + 0xFF || marker == 0xFF00 + 0x00) {
            // i in {0, 0xFFFF}: padding. 0xFF00 itself is handled below.
            if (marker == 0xFF00) {
                if (pos >= size) throw std::runtime_error("truncated JPEG header");
                s = data[pos++];
            } else {
                s = 0xFF;
            }
        } else {
            throw std::runtime_error("no marker found");
        }
    }
    if (!sawSof || info.width <= 0 || info.height <= 0) {
        throw std::runtime_error("not identified as JPEG");
    }
    return info;
}

int draftScale(const JpegInfo &info, int requestWidth, int requestHeight) {
    const int scale = std::min(info.width / requestWidth, info.height / requestHeight);
    for (int s : {8, 4, 2, 1}) {
        if (scale >= s) return s;
    }
    return 1;
}

PilImage decodeJpeg(const uint8_t *data, size_t size, const JpegInfo &info, int scale) {
    jpeg_decompress_struct cinfo{};
    ErrorManager err{};
    cinfo.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = onError;
    err.pub.emit_message = onMessage;
    PilImage out;
    std::vector<uint8_t> line;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&cinfo);
        throw std::runtime_error("JPEG decode failed");
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, static_cast<unsigned long>(size));
    jpeg_read_header(&cinfo, TRUE);

    Mode mode;
    if (info.components == 1) {
        cinfo.out_color_space = JCS_GRAYSCALE;
        mode = Mode::L;
    } else if (info.components == 3) {
        cinfo.out_color_space = JCS_RGB;
        mode = Mode::RGB;
    } else {
        cinfo.out_color_space = JCS_CMYK;
        mode = Mode::CMYK;
    }
    if (scale > 1) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = static_cast<unsigned int>(scale);
    }
    jpeg_start_decompress(&cinfo);
    const int width = static_cast<int>(cinfo.output_width);
    const int height = static_cast<int>(cinfo.output_height);
    const int channels = cinfo.output_components;
    out = PilImage(mode, width, height);
    line.resize(static_cast<size_t>(width) * channels);
    while (cinfo.output_scanline < cinfo.output_height) {
        const int y = static_cast<int>(cinfo.output_scanline);
        JSAMPROW rows[1] = {line.data()};
        jpeg_read_scanlines(&cinfo, rows, 1);
        uint8_t *dst = out.row(y);
        if (mode == Mode::L) {
            std::memcpy(dst, line.data(), static_cast<size_t>(width));
        } else if (mode == Mode::RGB) {
            for (int x = 0; x < width; ++x) {
                dst[x * 4] = line[x * 3];
                dst[x * 4 + 1] = line[x * 3 + 1];
                dst[x * 4 + 2] = line[x * 3 + 2];
                dst[x * 4 + 3] = 255;
            }
        } else {
            // "CMYK;I": Adobe stores CMYK inverted.
            for (int x = 0; x < width * 4; ++x) {
                dst[x] = static_cast<uint8_t>(~line[x]);
            }
        }
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return out;
}

std::vector<uint8_t> encodeJpegLikePillow(const PilImage &image, int quality) {
    jpeg_compress_struct cinfo{};
    ErrorManager err{};
    cinfo.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = onError;
    unsigned char *buffer = nullptr;
    unsigned long size = 0;
    if (setjmp(err.jump)) {
        jpeg_destroy_compress(&cinfo);
        std::free(buffer);
        throw std::runtime_error("JPEG encode failed");
    }
    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, &buffer, &size);
    const bool gray = image.mode() == Mode::L;
    cinfo.image_width = static_cast<JDIMENSION>(image.width());
    cinfo.image_height = static_cast<JDIMENSION>(image.height());
    cinfo.input_components = gray ? 1 : 3;
    cinfo.in_color_space = gray ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    cinfo.smoothing_factor = 0;
    cinfo.optimize_coding = FALSE;
    cinfo.restart_interval = 0;
    cinfo.restart_in_rows = 0;
    jpeg_start_compress(&cinfo, TRUE);
    std::vector<uint8_t> line(static_cast<size_t>(image.width()) * (gray ? 1 : 3));
    while (cinfo.next_scanline < cinfo.image_height) {
        const uint8_t *src = image.row(static_cast<int>(cinfo.next_scanline));
        if (gray) {
            std::memcpy(line.data(), src, line.size());
        } else {
            for (int x = 0; x < image.width(); ++x) {
                line[x * 3] = src[x * 4];
                line[x * 3 + 1] = src[x * 4 + 1];
                line[x * 3 + 2] = src[x * 4 + 2];
            }
        }
        JSAMPROW rows[1] = {line.data()};
        jpeg_write_scanlines(&cinfo, rows, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    std::vector<uint8_t> out(buffer, buffer + size);
    std::free(buffer);
    return out;
}

bool jpegLooksValid(const uint8_t *data, size_t size) {
    try {
        readJpegInfo(data, size);
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

std::vector<uint8_t> readFile(const std::string &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("cannot open " + path);
    const auto size = static_cast<size_t>(file.tellg());
    std::vector<uint8_t> data(size);
    file.seekg(0);
    file.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(size));
    return data;
}

}  // namespace fpk::img
