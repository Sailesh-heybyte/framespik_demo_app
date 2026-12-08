// cullGrade/culling/bursts.py FrameRecord: everything culling knows about one photo.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "exif_read.h"

namespace fpk::cull {

struct Layer {
    std::string id, label;
    bool pass = false;
    double score = 0;
    std::string detail;
};

struct FaceMap {
    double x = 0, y = 0, w = 0, h = 0;
    bool eyesClosed = false, lookingAway = false, blur = false, glasses = false;
};

struct FaceCard {
    std::vector<double> vec;
    double eyesOpen = 0;
    bool eyeClosed = false, eyesExcused = false;
    std::optional<double> lidOpen, pitch, mouthOpen;
    double looking = 0, mouthClosed = 0.7, smileScore = 0;
    bool isMain = false, standing = false;
    double cx = 0.5, cy = 0.5, area = 0;
    // Keys the session pass adds to the card dict.
    bool vip = false, relativeBlink = false, lidsShut = false, excusedFlag = false, standingSettled = false;
    std::optional<double> excusedEyes;
    std::optional<std::pair<double, double>> excusedFrame;
    std::string personId;
};

struct VipEye {
    std::string personId;
    double eyesOpen = 0;
    bool closed = false;
};

struct FrameRecord {
    std::string path, fileName;
    std::optional<int64_t> fileNameIndex;
    std::optional<img::ShotTime> capturedAt;
    double mtime = 0;
    std::optional<std::string> camera;
    int width = 0, height = 0;
    std::optional<double> exposureBias, exposureTime, fNumber, iso, focalLength;
    uint64_t ahash = 0, dhash = 0;
    double laplacian = 0, lumaMean = 0, lumaStd = 0;
    std::optional<std::array<double, 64>> colorSig;
    std::vector<double> embedVec;
    bool decodeFailed = false;
    int faceCount = 0, primaryFaceCount = 0;
    double eyesOpenWeighted = 0.7, lookingStraight = 0.7, mouthClosed = 0.7, smileScore = 0.0;
    double groupEmotion = 0.0, gazeDrop = 0.0;
    double subjectSharp = 0.7, subjectSharpRaw = 0.0, groupEyesOpenRate = 1.0;
    int closedPrimaryCount = 0;
    double colorRich = 0.5;
    int layerPassed = 0, layerTotal = 15;
    double layerScore = 0.0;
    std::vector<Layer> layers;
    double mainEyesOpen = 0.7, mainLooking = 0.7, standingEyesMin = 1.0;
    int standingClosedCount = 0;
    double eyeBandMean = 0.0;
    double salientSharp = 0, salientBackgroundSharp = 0, salientFocusRatio = 1.0, salientCoverage = 0;
    bool salientFound = false;
    std::vector<int> salientBox;
    bool missedSubjectFocus = false, wholeFrameSoft = false;
    double saliencySharp = 0, saliencyFocusRatio = 1.0;
    bool saliencyFound = false, saliencyMissedFocus = false;
    std::string focusRegion;
    std::vector<std::string> flags;
    double judgeScore = 0;
    std::string reason, burstId;
    int burstIndex = 0, burstSize = 1;
    bool isBurstWinner = true;
    std::string stackKind = "single";
    double qualityScore = 0;
    int starRating = 0;
    std::map<std::string, double> axes;
    bool hardDead = false;
    std::string situation;
    double composeScore = 0.55, compareVotes = 0;
    std::string compareReason;
    double crownMargin = 1.0;
    bool crownConfident = true;
    std::string bucket;
    int keepRank = 0;
    double momentQuality = 0;
    std::map<std::string, double> criteria;
    std::string basicStatus = "pass", basicReason, cullRole;
    std::vector<std::string> keywords, aiTags;
    uint64_t phash = 0;
    std::vector<std::array<double, 3>> faceLayout;
    std::vector<double> identityVec;
    std::vector<std::string> sceneCues;
    double walkInScore = 0;
    std::vector<std::string> hardDefects;
    std::string eventCategory, eventCategoryCode;
    bool joyfulMoment = false, lookingAtCamera = false;
    std::string personId;
    std::vector<std::string> personIds;
    int personAppearances = 0;
    bool importantPerson = false, isDisturbed = false;
    std::vector<FaceCard> faceCards;
    std::vector<VipEye> vipEyes;
    double vipEyesMin = 0;
    int vipClosedCount = 0, vipFaceCount = 0;
    bool eyeUncertain = false, eyesUnconfirmed = false, onlyTakeKept = false, analysisFailed = false;
    bool coolingGlasses = false;
    // Set by identity._mark_relative_blink on a frame with no card for the main face.
    bool relativeBlink = false;
    std::vector<FaceMap> faceMaps;
    std::string twinOf;
    std::vector<std::string> twinPaths;
    std::string contentKey;
    // record._embed_thumb: the cull thumb resized for the scene embedding (RGB, packed).
    std::vector<uint8_t> embedThumb;
    int embedThumbW = 0, embedThumbH = 0;
};

}  // namespace fpk::cull
