// cullGrade/culling/situation.py: what kind of moment a frame is, and its criteria card.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "frame_record.h"

namespace fpk::cull {

extern const std::vector<std::string> SITUATIONS;
extern const std::map<std::string, std::vector<std::pair<std::string, double>>> SITUATION_WEIGHTS;
extern const std::vector<std::string> CRITERIA_IDS;

bool hasFlag(const std::vector<std::string> &flags, const std::string &flag);
std::string classifyFrame(const FrameRecord &frame);
std::string classifyStack(std::vector<FrameRecord *> &frames);
double expressionQuality(const FrameRecord &frame);
double emotionScore(const FrameRecord &frame);
double faceHappiness(double mouth, double smile, const std::set<std::string> &flags);
double axisValue(const FrameRecord &frame, const std::string &axis);
bool isRitual(const FrameRecord &frame);
std::map<std::string, double> fillCriteria(FrameRecord &frame, double unique = 0.7);

}  // namespace fpk::cull
