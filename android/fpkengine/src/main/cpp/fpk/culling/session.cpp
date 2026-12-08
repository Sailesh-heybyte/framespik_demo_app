#include "session.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "bursts.h"
#include "compare.h"
#include "identity.h"
#include "json_out.h"
#include "npy.h"
#include "people.h"
#include "score.h"

namespace fpk::cull {

namespace {

double r(double v, int digits) { return npy::pyRound(v, digits); }

std::string isoSeconds(const img::ShotTime &t) {
    char b[32];
    std::snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", t.year, t.month, t.day, t.hour, t.minute, t.second);
    return b;
}

void faceMapsJson(Json &j, const std::vector<FaceMap> &maps) {
    j.beginArray();
    for (const FaceMap &m : maps) {
        j.beginObject();
        j.field("x", m.x).field("y", m.y).field("w", m.w).field("h", m.h);
        j.field("eyesClosed", m.eyesClosed).field("lookingAway", m.lookingAway).field("blur", m.blur).field("glasses", m.glasses);
        j.endObject();
    }
    j.endArray();
}

void frameJson(Json &j, const FrameRecord &f) {
    j.beginObject();
    j.field("imageId", imageId(f.path)).field("path", f.path).field("fileName", f.fileName);
    j.key("capturedAt");
    if (f.capturedAt) {
        j.value(isoSeconds(*f.capturedAt));
    } else {
        j.null();
    }
    j.field("camera", f.camera).field("width", f.width).field("height", f.height);
    j.field("exposureBias", f.exposureBias).field("exposureTime", f.exposureTime).field("fNumber", f.fNumber);
    j.field("iso", f.iso).field("focalLength", f.focalLength);
    j.field("burstId", f.burstId).field("burstIndex", f.burstIndex).field("burstSize", f.burstSize);
    j.field("isBurstWinner", f.isBurstWinner).field("stackKind", f.stackKind).field("starRating", f.starRating);
    j.key("hardDefects").strings(f.hardDefects);
    j.field("eventCategory", f.eventCategory).field("eventCategoryCode", f.eventCategoryCode);
    j.field("joyfulMoment", f.joyfulMoment).field("lookingAtCamera", f.lookingAtCamera || f.mainLooking >= 0.62);
    j.field("personId", f.personId).field("personAppearances", f.personAppearances);
    j.field("importantPerson", f.importantPerson).field("isDisturbed", f.isDisturbed);
    j.key("personIds").strings(f.personIds);
    j.field("vipClosedCount", f.vipClosedCount).field("vipEyesMin", r(f.vipEyesMin, 3)).field("vipFaceCount", f.vipFaceCount);
    j.field("qualityScore", r(f.qualityScore, 2));
    j.key("axes").beginObject();
    for (const auto &[k, v] : f.axes) j.field(k, r(v, 3));
    j.endObject();
    j.field("hardDead", f.hardDead).field("decodeFailed", f.decodeFailed).field("analysisFailed", f.analysisFailed);
    j.field("eyesUnconfirmed", f.eyesUnconfirmed).field("onlyTakeKept", f.onlyTakeKept);
    j.field("laplacian", r(f.laplacian, 2)).field("faceCount", f.faceCount).field("primaryFaceCount", f.primaryFaceCount);
    j.field("eyesOpenWeighted", r(f.eyesOpenWeighted, 3)).field("lookingStraight", r(f.lookingStraight, 3));
    j.field("mouthClosed", r(f.mouthClosed, 3)).field("subjectSharp", r(f.subjectSharp, 3));
    j.field("groupEyesOpenRate", r(f.groupEyesOpenRate, 3)).field("closedPrimaryCount", f.closedPrimaryCount);
    j.field("colorRich", r(f.colorRich, 3)).field("layerPassed", f.layerPassed).field("layerTotal", f.layerTotal);
    j.field("layerScore", r(f.layerScore, 2));
    j.key("layers").beginArray();
    for (const Layer &l : f.layers) {
        j.beginObject();
        j.field("id", l.id).field("label", l.label).field("pass", l.pass).field("score", l.score).field("detail", l.detail);
        j.endObject();
    }
    j.endArray();
    j.field("mainEyesOpen", r(f.mainEyesOpen, 3)).field("eyeUncertain", f.eyeUncertain);
    j.field("mainLooking", r(f.mainLooking, 3)).field("standingEyesMin", r(f.standingEyesMin, 3));
    j.field("standingClosedCount", f.standingClosedCount);
    j.key("flags").strings(f.flags);
    j.field("judgeScore", r(f.judgeScore, 2)).field("reason", f.reason).field("situation", f.situation);
    j.field("composeScore", r(f.composeScore, 3)).field("compareVotes", r(f.compareVotes, 3));
    j.field("compareReason", f.compareReason).field("crownMargin", r(f.crownMargin, 3)).field("crownConfident", f.crownConfident);
    j.field("bucket", f.bucket).field("keepRank", f.keepRank).field("momentQuality", r(f.momentQuality, 3));
    j.key("criteria").beginObject();
    for (const auto &[k, v] : f.criteria) j.field(k, r(v, 3));
    j.endObject();
    j.field("basicStatus", f.basicStatus).field("basicReason", f.basicReason).field("cullRole", f.cullRole);
    j.key("keywords").strings(f.keywords);
    j.key("aiTags").strings(f.aiTags);
    j.key("sceneCues").strings(f.sceneCues);
    j.key("faces");
    faceMapsJson(j, f.faceMaps);
    j.field("twinOf", f.twinOf.empty() ? std::string() : imageId(f.twinOf));
    j.key("twinImageIds").beginArray();
    for (const auto &p : f.twinPaths) j.value(imageId(p));
    j.endArray();
    j.endObject();
}

void stackJson(Json &j, const Stack &s) {
    const FrameRecord *w = s.frames[0];
    for (const FrameRecord *f : s.frames)
        if (f->isBurstWinner) {
            w = f;
            break;
        }
    j.beginObject();
    j.field("burstId", s.burstId).field("stackKind", s.stackKind).field("burstSize", s.frames.size());
    j.field("winnerFileName", w->fileName).field("winnerStarRating", w->starRating);
    j.field("winnerQualityScore", r(w->qualityScore, 2));
    j.key("winnerFlags").strings(w->flags);
    j.field("winnerReason", w->reason).field("winnerSituation", w->situation);
    j.field("winnerEventCategory", w->eventCategory).field("winnerBucket", w->bucket);
    j.field("winnerCompareReason", w->compareReason).field("winnerRole", w->cullRole);
    j.key("winnerKeywords").strings(w->keywords);
    j.key("winnerAiTags").strings(w->aiTags);
    j.key("fileNames").beginArray();
    for (const FrameRecord *f : s.frames) j.value(f->fileName);
    j.endArray();
    j.endObject();
}

}  // namespace

std::string finishSession(std::vector<FrameRecord *> &frames, const CullMetrics *metrics) {
    const CullMetrics &settings = metrics ? *metrics : defaultMetrics();
    resetExcusedLids(frames);
    calibratePersonEyesAcrossFrames(frames);
    auto [scored, twins] = pairRawTwins(frames);
    std::vector<Stack> stacks = clubFrames(scored, &settings);
    for (Stack &s : stacks) {
        for (size_t i = 0; i < s.frames.size(); ++i) {
            const std::string id = imageId(s.frames[i]->path);
            if (i == 0 || id < s.burstId) s.burstId = id;
        }
    }
    std::vector<FrameRecord *> flat;
    for (Stack &s : stacks) flat.insert(flat.end(), s.frames.begin(), s.frames.end());
    std::vector<PersonRow> people = assignPeople(flat);
    settleExcusedLids(flat, &settings);
    refreshVipEyes(flat);
    scoreSession(stacks, &settings);
    settleBurstWinners(stacks, importantPersonIds(people));
    assignStars(stacks, &settings);
    assignCullBuckets(stacks, &settings);
    assignKeepRanks(stacks);
    int burstStackCount = 0;
    for (const Stack &s : stacks) burstStackCount += s.frames.size() > 1;
    mirrorRawTwins(stacks, twins);

    std::vector<const FrameRecord *> images;
    for (const Stack &s : stacks) images.insert(images.end(), s.frames.begin(), s.frames.end());
    int winners = 0, basicRejects = 0, failed = 0, best = 0, review = 0, rejected = 0;
    std::vector<std::pair<std::string, int>> situations;
    for (const FrameRecord *f : images) {
        winners += f->isBurstWinner && f->twinOf.empty();
        basicRejects += (f->basicStatus.empty() ? "pass" : f->basicStatus) != "pass";
        failed += f->analysisFailed;
        best += f->cullRole == "Best";
        review += f->cullRole == "Review";
        rejected += f->cullRole == "Rejected";
        std::string sit = f->situation;
        while (!sit.empty() && std::isspace(static_cast<unsigned char>(sit.back()))) sit.pop_back();
        while (!sit.empty() && std::isspace(static_cast<unsigned char>(sit.front()))) sit.erase(sit.begin());
        if (sit.empty()) continue;
        auto it = std::find_if(situations.begin(), situations.end(), [&](const auto &e) { return e.first == sit; });
        if (it == situations.end()) {
            situations.push_back({sit, 1});
        } else {
            it->second += 1;
        }
    }
    Json j;
    j.beginObject();
    j.field("imageCount", images.size()).field("stackCount", stacks.size()).field("winnerCount", winners);
    j.field("burstStackCount", burstStackCount).field("rawTwinCount", twins.size());
    j.field("basicRejectCount", basicRejects).field("analysisFailedCount", failed);
    j.key("roles").beginObject().field("Best", best).field("Review", review).field("Rejected", rejected).endObject();
    j.key("people").beginArray();
    for (const PersonRow &p : people) {
        j.beginObject();
        j.field("personId", p.personId).field("label", p.label).field("frameCount", p.frameCount);
        j.field("lookingCount", p.lookingCount).field("cleanCount", p.cleanCount).field("important", p.important);
        j.field("segmentCount", p.segmentCount).field("bestFileName", p.bestFileName);
        if (p.openCount) j.field("openCount", *p.openCount);
        j.endObject();
    }
    j.endArray();
    j.key("situations").beginObject();
    for (const auto &[k, v] : situations) j.field(k, v);
    j.endObject();
    static const char *guide[][3] = {{"5", "5 \xc2\xb7 Peak keep", "Best frame of this moment"},
                                     {"4", "4 \xc2\xb7 Strong keep", "Usable, slightly off the peak"},
                                     {"3", "3 \xc2\xb7 Review", "Story is there \xe2\x80\x94 check twins"},
                                     {"2", "2 \xc2\xb7 Weak", "Blink, look-away on a posed face, or soft"},
                                     {"1", "1 \xc2\xb7 Reject", "Missed focus, crushed dark, or a walk-in"}};
    j.key("starGuide").beginObject();
    for (const auto &g : guide) j.key(g[0]).beginObject().field("label", g[1]).field("hint", g[2]).endObject();
    j.endObject();
    j.key("cullGroups").beginObject();
    for (const auto &[k, names] : cullGroups(stacks)) j.field(k, names.size());
    j.endObject();
    const ShootProfile p = settings.profile();
    j.key("metrics").beginObject();
    j.field("duplicates", settings.duplicates).field("blinks", settings.blinks).field("focus", settings.focus);
    j.field("shootType", settings.shootType).field("detectDuplicates", settings.detectDuplicates);
    j.field("detectEyes", settings.detectEyes).field("detectBlur", settings.detectBlur);
    j.field("detectHighlights", settings.detectHighlights);
    j.key("profile").beginObject();
    j.field("key", p.key).field("label", p.label).field("family", p.family).field("subject", p.subject);
    j.field("focusRegion", p.focusRegion).field("closedEyesOk", p.closedEyesOk).field("gazeMatters", p.gazeMatters);
    j.field("tackSharp", p.tackSharp).field("motionTolerant", p.motionTolerant).field("groupMotion", p.groupMotion);
    j.field("lowLightTolerant", p.lowLightTolerant);
    j.endObject();
    j.key("personal").beginObject();
    j.field("focusScale", r(settings.personal.focusScale, 3)).field("eyeShift", r(settings.personal.eyeShift, 3));
    j.field("ranker", !settings.personal.rankWeights.empty());
    j.endObject();
    j.endObject();
    j.key("images").beginArray();
    for (const FrameRecord *f : images) frameJson(j, *f);
    j.endArray();
    j.key("stacks").beginArray();
    for (const Stack &s : stacks) stackJson(j, s);
    j.endArray();
    j.endObject();
    return j.str();
}

}  // namespace fpk::cull
