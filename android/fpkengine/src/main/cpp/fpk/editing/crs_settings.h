// Camera Raw crs: fields, shared by presets, profiles and the XMP writer.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "json_util.h"

namespace fpk::edit {

struct FieldName {
    const char *panel;
    const char *crs;
};

inline constexpr FieldName kSliderFields[] = {
    {"contrast", "Contrast2012"},
    {"highlights", "Highlights2012"},
    {"shadows", "Shadows2012"},
    {"whites", "Whites2012"},
    {"blacks", "Blacks2012"},
    {"texture", "Texture"},
    {"clarity", "Clarity2012"},
    {"dehaze", "Dehaze"},
    {"vibrance", "Vibrance"},
    {"saturation", "Saturation"},
    {"warmth", "IncrementalTemperature"},
    {"tint", "IncrementalTint"},
    {"vignette", "PostCropVignetteAmount"},
    {"vignetteMid", "PostCropVignetteMidpoint"},
    {"vignetteRound", "PostCropVignetteRoundness"},
    {"vignetteFeather", "PostCropVignetteFeather"},
    {"vignetteHighlights", "PostCropVignetteHighlightContrast"},
    {"grain", "GrainAmount"},
    {"grainSize", "GrainSize"},
    {"grainRough", "GrainFrequency"},
    {"sharpen", "Sharpness"},
    {"sharpenDetail", "SharpenDetail"},
    {"sharpenMask", "SharpenEdgeMasking"},
    {"noiseLuma", "LuminanceSmoothing"},
    {"noiseColor", "ColorNoiseReduction"},
    {"noiseLumaDetail", "LuminanceNoiseReductionDetail"},
    {"noiseLumaContrast", "LuminanceNoiseReductionContrast"},
    {"noiseColorDetail", "ColorNoiseReductionDetail"},
    {"noiseColorSmooth", "ColorNoiseReductionSmoothness"},
    {"lensVignette", "VignetteAmount"},
    {"lensVignetteMid", "VignetteMidpoint"},
    {"defringePurple", "DefringePurpleAmount"},
    {"defringeGreen", "DefringeGreenAmount"},
    {"perspVertical", "PerspectiveVertical"},
    {"perspHorizontal", "PerspectiveHorizontal"},
    {"perspAspect", "PerspectiveAspect"},
    {"perspScale", "PerspectiveScale"},
    {"perspX", "PerspectiveX"},
    {"perspY", "PerspectiveY"},
    {"calShadowTint", "ShadowTint"},
    {"calRedHue", "RedHue"},
    {"calRedSat", "RedSaturation"},
    {"calGreenHue", "GreenHue"},
    {"calGreenSat", "GreenSaturation"},
    {"calBlueHue", "BlueHue"},
    {"calBlueSat", "BlueSaturation"},
};

inline constexpr const char *kHslKeys[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
inline constexpr const char *kHslCrs[] = {"Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple", "Magenta"};
inline constexpr const char *kCurveKeys[] = {"luma", "red", "green", "blue"};
inline constexpr const char *kCurveCrs[] = {"ToneCurvePV2012", "ToneCurvePV2012Red", "ToneCurvePV2012Green", "ToneCurvePV2012Blue"};

// Point curves keep the order Python dicts keep: CURVE_NAMES, or the order a Lua file wrote them.
using CurvePairs = std::vector<std::pair<int, int>>;
using CurveMap = std::vector<std::pair<std::string, CurvePairs>>;

// html.unescape, str.strip, and re.sub(r'\s+', ' ', text).strip().
std::string htmlUnescape(const std::string &text);
std::string pyStrip(const std::string &text);
std::string pyFold(const std::string &text);
std::string pyCollapseSpace(const std::string &text);
std::string pyFirstChars(const std::string &text, std::size_t count);
// Path.read_text newlines: CR LF and lone CR become LF.
std::string pythonText(const std::string &raw);

double crsAmount(const std::string &text);
std::map<std::string, std::string> crsAttributes(const std::string &tag);
std::string crsDescriptionTag(const std::string &content);
CurveMap curvePairs(const std::string &body);
fpk::editjson::Json panelFromFields(const std::map<std::string, std::string> &found, const CurveMap &curves);
struct PacketParts {
    std::map<std::string, std::string> fields;
    CurveMap curves;
    fpk::editjson::Json look;
};
PacketParts readPacket(const std::string &content);

}  // namespace fpk::edit
