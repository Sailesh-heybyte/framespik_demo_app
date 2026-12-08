// cullGrade/culling/bursts.py: frames of one moment become a stack (club_frames), plus the
// stack kind and the RAW+JPEG twin pairing (raw_twins.py).
#pragma once

#include <array>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

#include "frame_record.h"
#include "metrics.h"

namespace fpk::cull {

struct Stack {
    std::string burstId, stackKind;
    std::vector<FrameRecord *> frames;
};

// imaging/hashes.py
int hamming64(uint64_t left, uint64_t right);
bool hashesMatch(uint64_t aa, uint64_t da, uint64_t ab, uint64_t db);
bool sceneSimilar(uint64_t aa, uint64_t da, uint64_t ab, uint64_t db, int maxA, int maxD);
double colorCorr(const std::optional<std::array<double, 64>> &left, const std::optional<std::array<double, 64>> &right);

// image_id(path): sha256 of the absolute path, first 24 hex digits.
std::string imageId(const std::string &path);
// datetime.timestamp() of a naive (local) capture time.
double shotTimestamp(const img::ShotTime &t);

std::optional<double> embedCosine(const FrameRecord &left, const FrameRecord &right);
double adaptiveGapSeconds(const std::vector<double> &recentGaps);
std::string classifyStackKind(const std::vector<FrameRecord *> &frames);
void markDimVsNeighbors(std::vector<FrameRecord *> &frames);
std::vector<Stack> clubFrames(const std::vector<FrameRecord *> &frames, const CullMetrics *metrics);
std::vector<Stack> mergeRelatedStacks(std::vector<Stack> stacks, const CullMetrics *metrics,
                                      const std::function<Knobs(const FrameRecord &)> *knobsFor);

using WinnerKey = std::tuple<int, int, int, int, int, int, double, double, double, double, int, double, double>;
WinnerKey burstWinnerKey(const FrameRecord &frame);

// raw_twins.py
std::pair<std::vector<FrameRecord *>, std::vector<std::pair<FrameRecord *, FrameRecord *>>> pairRawTwins(
    const std::vector<FrameRecord *> &frames);
void mirrorRawTwins(std::vector<Stack> &stacks, const std::vector<std::pair<FrameRecord *, FrameRecord *>> &pairs);

}  // namespace fpk::cull
