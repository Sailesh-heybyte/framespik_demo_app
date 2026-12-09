// jpeg_xmp.py (desktop v5.0.3): the XMP packet inside a JPEG.
// Packet strings are the UTF-8 bytes of the Python str (what str.encode('utf-8') returns).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fpk::edit {

// embeds_xmp. True when the suffix is .jpg or .jpeg, any case.
bool embedsXmp(const std::string &imagePath);

// xmp_span. Byte range of the XMP APP1 segment, or nullopt when there is none
// or the file cannot be read.
std::optional<std::pair<std::int64_t, std::int64_t>> xmpSpan(const std::string &imagePath);

// read_packet. The packet text, or "" when the file has none or cannot be read.
// Invalid UTF-8 in the segment is dropped, as decode(..., errors='ignore').
// readJpegPacket: crs_settings.h already owns readPacket (PacketParts).
std::string readJpegPacket(const std::string &imagePath);

// without_padding. The packet with its trailing pad collapsed to one newline.
std::string withoutPadding(const std::string &packet);

// write_packet. Replaces the XMP APP1 segment, or inserts one after APP0/EXIF.
// orientation None is nullopt. Returns imagePath. The file is replaced in place.
std::string writePacket(const std::string &imagePath, const std::string &packet,
                        std::optional<int> orientation = std::nullopt);

// Names engine-tests/probe.cpp already calls. They are the functions above.
inline bool jpegEmbedsXmp(const std::string &path) { return embedsXmp(path); }
inline std::string jpegReadPacket(const std::string &path) { return readJpegPacket(path); }
inline std::string jpegWithoutPadding(const std::string &packet) { return withoutPadding(packet); }
// _fit, as the bytes embedded in the APP1 segment.
std::vector<std::uint8_t> jpegFitPacket(const std::string &packet);

}  // namespace fpk::edit
