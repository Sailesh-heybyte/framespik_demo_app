#include "situation.h"

#include <algorithm>
#include <tuple>

#include "npy.h"

namespace fpk::cull {

namespace {
double orElse(double value, double fallback) { return value != 0.0 ? value : fallback; }
double clip3(double value) { return npy::pyRound(std::max(0.0, std::min(1.0, value)), 3); }
}  // namespace

const std::vector<std::string> SITUATIONS = {"formalGroup", "ritual", "portrait", "action", "candid", "scene"};

const std::map<std::string, std::vector<std::pair<std::string, double>>> SITUATION_WEIGHTS = {
    {"formalGroup", {{"standingEyes", 0.20}, {"groupEyes", 0.16}, {"mainEyes", 0.16}, {"mainGaze", 0.12},
                     {"sharp", 0.14}, {"compose", 0.12}, {"expression", 0.08}, {"color", 0.02}}},
    {"ritual", {{"sharp", 0.22}, {"compose", 0.16}, {"expression", 0.16}, {"color", 0.12}, {"groupEyes", 0.10},
                {"standingEyes", 0.08}, {"mainEyes", 0.08}, {"mainGaze", 0.08}}},
    {"portrait", {{"mainEyes", 0.26}, {"mainGaze", 0.24}, {"sharp", 0.18}, {"expression", 0.16}, {"compose", 0.12},
                  {"color", 0.04}}},
    {"action", {{"compose", 0.20}, {"groupEyes", 0.16}, {"mainEyes", 0.16}, {"sharp", 0.16}, {"expression", 0.14},
                {"standingEyes", 0.10}, {"color", 0.06}, {"mainGaze", 0.02}}},
    {"candid", {{"expression", 0.22}, {"compose", 0.20}, {"mainEyes", 0.18}, {"sharp", 0.16}, {"groupEyes", 0.10},
                {"standingEyes", 0.08}, {"color", 0.04}, {"mainGaze", 0.02}}},
    {"scene", {{"sharp", 0.40}, {"compose", 0.30}, {"color", 0.30}}},
};

const std::vector<std::string> CRITERIA_IDS = {
    "emotionExpression", "focusSharpness", "groupAttention", "compositionFraming", "storytellingMoment",
    "poseInteraction", "portraitQuality", "creativityUniqueness", "accidentalBlinks", "technicalQuality"};

bool hasFlag(const std::vector<std::string> &flags, const std::string &flag) {
    return std::find(flags.begin(), flags.end(), flag) != flags.end();
}

std::string classifyFrame(const FrameRecord &frame) {
    if (isRitual(frame)) return "ritual";
    if (frame.faceCount == 0) return "scene";
    if (hasFlag(frame.sceneCues, "DANCING")) return "action";
    if (frame.faceCount >= 4 || (frame.faceCount >= 3 && frame.primaryFaceCount >= 3)) return "formalGroup";
    if (frame.faceCount <= 2 && frame.mainLooking >= 0.62) return "portrait";
    if (frame.faceCount <= 2 && frame.mainEyesOpen >= 0.45 && frame.mainLooking < 0.62) return "candid";
    if (frame.mainEyesOpen >= 0.45 && frame.mainLooking < 0.58) return "action";
    return "candid";
}

std::string classifyStack(std::vector<FrameRecord *> &frames) {
    if (frames.empty()) return "candid";
    for (FrameRecord *f : frames) f->situation = classifyFrame(*f);
    for (FrameRecord *f : frames)
        if (isRitual(*f)) return "ritual";
    std::vector<FrameRecord *> usable;
    for (FrameRecord *f : frames)
        if (!f->hardDead) usable.push_back(f);
    if (usable.empty()) usable = frames;
    int formal = 0, action = 0, portrait = 0, candid = 0;
    for (FrameRecord *f : usable) {
        const std::string k = classifyFrame(*f);
        formal += k == "formalGroup";
        action += k == "action";
        portrait += k == "portrait";
        candid += k == "candid";
    }
    if (formal >= 1) return "formalGroup";
    if (action > portrait) return "action";
    if (candid > portrait) return "candid";
    auto key = [](const FrameRecord *f) {
        return std::make_tuple((f->mainLooking >= 0.62 && f->mainEyesOpen >= 0.45) ? 1 : 0, f->mainEyesOpen,
                               f->mainLooking, f->standingEyesMin, f->subjectSharp);
    };
    const FrameRecord *anchor = usable[0];
    for (const FrameRecord *f : usable)
        if (key(f) > key(anchor)) anchor = f;
    return classifyFrame(*anchor);
}

double expressionQuality(const FrameRecord &frame) {
    const double closed = orElse(frame.mouthClosed, 0.7);
    const auto &flags = frame.flags;
    const auto &tags = frame.aiTags;
    const std::string &sit = frame.situation;
    const bool smiling = hasFlag(flags, "smiling") || hasFlag(tags, "smile") || hasFlag(tags, "laugh") ||
                         hasFlag(flags, "joy") || hasFlag(tags, "KISS") || hasFlag(flags, "kiss");
    const bool joyful = sit == "action" || sit == "candid" || sit == "ritual" || frame.joyfulMoment || smiling ||
                        hasFlag(frame.sceneCues, "DANCING");
    if (joyful) {
        const double mainEyes = orElse(frame.mainEyesOpen, 0.5);
        if (closed < 0.45 && mainEyes >= 0.38) return 0.94;
        if (closed < 0.60) return 0.86;
        return 0.72;
    }
    if (hasFlag(flags, "talking")) return 0.38;
    if (smiling) return 0.90;
    if (closed >= 0.60) return 0.78;
    return std::max(0.40, closed);
}

double emotionScore(const FrameRecord &frame) {
    const double grouped = frame.groupEmotion;
    if (grouped > 0.0) return grouped;
    const double base = expressionQuality(frame);
    const double smile = frame.smileScore;
    const auto &flags = frame.flags;
    if (hasFlag(flags, "talking") && smile < 0.45 && !hasFlag(flags, "smile") && !hasFlag(flags, "smiling"))
        return std::min(base, 0.42);
    if (smile >= 0.45 || hasFlag(flags, "smile") || hasFlag(flags, "smiling")) return std::max(base, 0.90);
    const double mouth = orElse(frame.mouthClosed, 0.7);
    if (0.62 <= mouth && mouth <= 0.82) return std::max(base, 0.84);
    return base;
}

double faceHappiness(double mouth, double smile, const std::set<std::string> &flags) {
    if (flags.count("talking") && smile < 0.45) return 0.40;
    if (smile >= 0.45 || flags.count("smile") || flags.count("smiling") || flags.count("joy")) return 0.92;
    if (0.62 <= mouth && mouth <= 0.82) return 0.84;
    if (mouth < 0.40) return 0.42;
    return 0.70;
}

double axisValue(const FrameRecord &frame, const std::string &axis) {
    if (axis == "mainEyes") return frame.mainEyesOpen;
    if (axis == "mainGaze") return frame.mainLooking;
    if (axis == "standingEyes") return frame.standingEyesMin;
    if (axis == "groupEyes") return frame.groupEyesOpenRate;
    if (axis == "sharp") return frame.subjectSharp;
    if (axis == "expression") return emotionScore(frame);
    if (axis == "compose") return frame.composeScore != 0.0 ? frame.composeScore : 0.55;
    if (axis == "color") return frame.colorRich;
    return 0.5;
}

bool isRitual(const FrameRecord &frame) {
    const auto &flags = frame.flags;
    if (hasFlag(flags, "prayerClosedEyes")) return true;
    if (hasFlag(frame.sceneCues, "PRAYER") || hasFlag(frame.sceneCues, "CEREMONY")) return true;
    const bool smiling = frame.mouthClosed < 0.40;
    if (smiling && frame.mainLooking >= 0.50) return false;
    return (frame.colorRich >= 0.65 || hasFlag(flags, "haldiRitual")) && frame.mainEyesOpen < 0.40 &&
           frame.mainLooking < 0.45;
}

std::map<std::string, double> fillCriteria(FrameRecord &frame, double unique) {
    const bool ritual = isRitual(frame) || frame.situation == "ritual";
    const bool glasses = hasFlag(frame.flags, "coolingGlasses") || frame.coolingGlasses;
    double blinkOk = 1.0;
    if (!glasses && hasFlag(frame.flags, "subjectBlink") && !ritual) {
        blinkOk = frame.mainEyesOpen < 0.34 ? 0.15 : 0.40;
    } else if (!glasses && frame.standingClosedCount && !ritual) {
        blinkOk = std::max(0.20, 1.0 - 0.35 * frame.standingClosedCount);
    }
    const double expr = emotionScore(frame);
    const double emotion = ritual ? 0.70 * expr + 0.30 * frame.subjectSharp : 0.60 * expr + 0.40 * frame.mainEyesOpen;
    const double eyesPart = ritual ? 0.70 : frame.mainEyesOpen;
    const double story = 0.35 * frame.subjectSharp + 0.25 * frame.composeScore + 0.20 * eyesPart + 0.20 * expr;
    const double portrait = 0.40 * frame.mainEyesOpen + 0.35 * frame.mainLooking + 0.25 * frame.subjectSharp;
    const double pose = frame.situation == "candid" ? 0.55 * frame.composeScore + 0.45 * frame.mainEyesOpen
                                                    : 0.55 * frame.mainLooking + 0.45 * frame.groupEyesOpenRate;
    const double group = 0.55 * frame.groupEyesOpenRate + 0.45 * frame.standingEyesMin;
    auto it = frame.axes.find("technical");
    const double technical = (it != frame.axes.end() && it->second != 0.0) ? it->second : frame.subjectSharp;
    std::map<std::string, double> criteria = {
        {"emotionExpression", clip3(emotion)},   {"focusSharpness", clip3(frame.subjectSharp)},
        {"groupAttention", clip3(group)},        {"compositionFraming", clip3(frame.composeScore)},
        {"storytellingMoment", clip3(story)},    {"poseInteraction", clip3(pose)},
        {"portraitQuality", clip3(portrait)},    {"creativityUniqueness", clip3(unique)},
        {"accidentalBlinks", clip3(blinkOk)},    {"technicalQuality", clip3(technical)},
    };
    frame.criteria = criteria;
    frame.momentQuality = criteria["storytellingMoment"];
    return criteria;
}

}  // namespace fpk::cull
