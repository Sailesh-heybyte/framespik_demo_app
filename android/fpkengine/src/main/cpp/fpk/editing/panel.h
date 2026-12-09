#pragma once

#include <string>

#include "json_util.h"

namespace fpk::edit {

// panel_to_engine's (grade, curve, develop). Grade numbers are Python ints except
// exposure, which is the float from round(value, 2).
struct EngineInputs {
    fpk::editjson::Json grade;
    std::string curve;
    std::string develop;
};

bool panelHasEdits(const fpk::editjson::Json &edit);
fpk::editjson::Json engineGrade(const fpk::editjson::Json &edit);
std::string curvePayload(const fpk::editjson::Json &edit);
std::string profileId(const fpk::editjson::Json &edit);
bool isMonochrome(const fpk::editjson::Json &edit);
std::string lookPart(const fpk::editjson::Json &edit);
std::string basePart(const fpk::editjson::Json &edit);
std::string monoPart(const fpk::editjson::Json &edit);
std::string parametricPart(const fpk::editjson::Json &edit);
std::string orientPart(const fpk::editjson::Json &edit);
fpk::editjson::Json cleanMasks(const fpk::editjson::Json &edit);
int maskAmount(const fpk::editjson::Json &edit);
std::string masksPart(const fpk::editjson::Json &edit);
std::string noisePart(const fpk::editjson::Json &edit);
std::string lensManualPart(const fpk::editjson::Json &edit);
std::string transformPart(const fpk::editjson::Json &edit);
std::string developPayload(const fpk::editjson::Json &edit, bool withCrop = true);
std::string cropPayload(const fpk::editjson::Json &edit);
EngineInputs panelToEngine(const fpk::editjson::Json &edit);

// json.dumps([grade, curve, develop]) with Python's default separators.
// withCrop true is panel_to_engine. withCrop false is develop_payload(..., False):
// a crop plus uncut=1 when effects still need the crop centre.
std::string panelEngineJson(const fpk::editjson::Json &edit, bool withCrop = true);

}  // namespace fpk::edit
