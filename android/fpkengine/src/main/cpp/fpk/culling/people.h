// cullGrade/culling/people.py: faces that repeat across the shoot are its important people.
#pragma once

#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "frame_record.h"

namespace fpk::cull {

struct PersonRow {
    std::string personId, label;
    int frameCount = 0, lookingCount = 0, cleanCount = 0;
    bool important = false;
    int segmentCount = 0;
    std::string bestFileName;
    std::optional<int> openCount;
};

using BurstRank = std::tuple<int, int, int, double, int, int, int, int, double, double>;

bool isDisturbed(const FrameRecord &frame);
bool isLooking(const FrameRecord &frame);
std::tuple<int, double, int> vipEyeStats(const FrameRecord &frame, const std::set<std::string> &vipIds);
BurstRank burstRank(const FrameRecord &frame, const std::set<std::string> &vipIds);
std::vector<PersonRow> assignPeople(std::vector<FrameRecord *> &frames);
void refreshVipEyes(std::vector<FrameRecord *> &frames);
std::set<std::string> importantPersonIds(const std::vector<PersonRow> &people);

}  // namespace fpk::cull
