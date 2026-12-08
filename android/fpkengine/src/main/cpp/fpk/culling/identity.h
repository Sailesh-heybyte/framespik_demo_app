// cullGrade/culling/identity.py: the same person across frames (album ArcFace cosine), and the
// per-person eye, gaze and expression comparisons built on it.
#pragma once

#include <vector>

#include "frame_record.h"
#include "metrics.h"

namespace fpk::cull {

constexpr double SAME_PERSON_COSINE = 0.54;  // utility.embeddings.album_v3
constexpr double UNCONFIRMED_LID = 0.30;
constexpr double OPEN_REFERENCE = 0.68;
constexpr double FACE_PAIR_MIN = SAME_PERSON_COSINE;
constexpr double GROUP_PAIR_MIN = SAME_PERSON_COSINE;
constexpr int POSED_ROW_MAX = 6;
constexpr double POSED_ROW_AREA = 0.60;

double identitySim(const std::vector<double> &left, const std::vector<double> &right);
double bestIdentity(const FrameRecord &left, const FrameRecord &right);
std::vector<std::vector<double>> faceVectors(const FrameRecord &frame);
bool facesSameSet(const FrameRecord &left, const FrameRecord &right);

void calibratePersonEyesAcrossFrames(std::vector<FrameRecord *> &frames, double simThreshold = SAME_PERSON_COSINE);
void prepareGroupComparison(std::vector<FrameRecord *> &frames, const CullMetrics *metrics);
bool faceCounts(const FaceCard &card, const std::vector<FaceCard> &cards);
bool cardEyesShut(const FaceCard &card);
int countedClosed(const FrameRecord &frame);
void settleExcusedLids(std::vector<FrameRecord *> &frames, const CullMetrics *metrics);
void resetExcusedLids(std::vector<FrameRecord *> &frames);
void settleStandingBlinks(std::vector<FrameRecord *> &frames);
bool eyesExcused(const FrameRecord &frame);

// _frame_cards / _core_cards: the cards a frame is matched by (a synthetic card from
// identityVec when the frame has none).
std::vector<FaceCard> frameCards(const FrameRecord &frame);
std::vector<FaceCard> coreCards(const FrameRecord &frame);

}  // namespace fpk::cull
