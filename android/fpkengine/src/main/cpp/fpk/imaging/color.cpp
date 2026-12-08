#include "color.h"

#include <algorithm>
#include <cwctype>
#include <string>

#include <lcms2.h>

namespace fpk::img {

namespace {

// Pillow's ImagingUtils.h
inline int clip8(int v) { return v <= 0 ? 0 : v < 256 ? v : 255; }
inline int muldiv255(int a, int b) {
    const int tmp = a * b + 128;
    return ((tmp >> 8) + tmp) >> 8;
}

std::wstring lowerTrimmed(std::wstring text) {
    const auto first = text.find_first_not_of(L" \t\n\r\f\v");
    if (first == std::wstring::npos) return L"";
    const auto last = text.find_last_not_of(L" \t\n\r\f\v");
    text = text.substr(first, last - first + 1);
    for (auto &c : text) c = static_cast<wchar_t>(std::towlower(c));
    return text;
}

// _is_srgb: ImageCms.getProfileDescription, read the way _imagingcms.c reads it.
bool isSrgb(cmsHPROFILE profile) {
    if (!cmsIsTag(profile, cmsSigProfileDescriptionTag)) return false;
    auto *mlu = static_cast<cmsMLU *>(cmsReadTag(profile, cmsSigProfileDescriptionTag));
    if (!mlu) return false;
    const cmsUInt32Number bytes = cmsMLUgetWide(mlu, "en", cmsNoCountry, nullptr, 0);
    if (bytes == 0) return false;
    std::wstring buffer(bytes / sizeof(wchar_t) + 1, L'\0');
    cmsMLUgetWide(mlu, "en", cmsNoCountry, buffer.data(), bytes);
    buffer.resize(std::wcslen(buffer.c_str()));
    const std::wstring description = lowerTrimmed(buffer);
    for (const wchar_t *name : {L"srgb", L"iec61966-2.1", L"iec 61966-2-1"}) {
        if (description.find(name) != std::wstring::npos) return true;
    }
    return false;
}

cmsUInt32Number lcmsType(Mode mode) {
    if (mode == Mode::RGB) return TYPE_RGBA_8;
    if (mode == Mode::CMYK) return TYPE_CMYK_8;
    return TYPE_GRAY_8;
}

}  // namespace

PilImage convertToRgb(const PilImage &image) {
    if (image.mode() == Mode::RGB) return image.copy();
    if (image.mode() == Mode::L) return image.toRgb();
    // cmyk2rgb in Pillow's Convert.c
    PilImage out(Mode::RGB, image.width(), image.height());
    for (int y = 0; y < image.height(); ++y) {
        const uint8_t *in = image.row(y);
        uint8_t *dst = out.row(y);
        for (int x = 0; x < image.width(); ++x, in += 4, dst += 4) {
            const int nk = 255 - in[3];
            dst[0] = static_cast<uint8_t>(clip8(nk - muldiv255(in[0], nk)));
            dst[1] = static_cast<uint8_t>(clip8(nk - muldiv255(in[1], nk)));
            dst[2] = static_cast<uint8_t>(clip8(nk - muldiv255(in[2], nk)));
            dst[3] = 255;
        }
    }
    return out;
}

SrgbResult toSrgb(PilImage image, const std::optional<std::vector<uint8_t>> &icc) {
    if (!icc || icc->empty()) {
        if (image.mode() != Mode::RGB) return {convertToRgb(image), true};
        return {std::move(image), true};
    }
    cmsHPROFILE source = cmsOpenProfileFromMem(icc->data(), static_cast<cmsUInt32Number>(icc->size()));
    if (!source) {
        return {convertToRgb(image), true};
    }
    if (isSrgb(source) && image.mode() == Mode::RGB) {
        cmsCloseProfile(source);
        return {std::move(image), true};
    }
    cmsHPROFILE srgb = cmsCreate_sRGBProfile();
    cmsHTRANSFORM transform = cmsCreateTransform(source, lcmsType(image.mode()), srgb, TYPE_RGBA_8,
                                                 INTENT_RELATIVE_COLORIMETRIC, 0);
    cmsCloseProfile(srgb);
    cmsCloseProfile(source);
    if (!transform) {
        return {convertToRgb(image), true};
    }
    PilImage out(Mode::RGB, image.width(), image.height());
    for (int y = 0; y < image.height(); ++y) {
        uint8_t *dst = out.row(y);
        // Image.new('RGB') starts at 0, and lcms leaves the padding byte alone.
        for (int x = 0; x < image.width(); ++x) dst[x * 4 + 3] = 0;
        cmsDoTransform(transform, image.row(y), dst, static_cast<cmsUInt32Number>(image.width()));
    }
    cmsDeleteTransform(transform);
    return {std::move(out), false};
}

}  // namespace fpk::img
