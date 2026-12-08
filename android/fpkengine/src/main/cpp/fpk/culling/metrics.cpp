#include "metrics.h"

#include <algorithm>
#include <cctype>

#include "lids.h"
#include "npy.h"

namespace fpk::cull {

namespace {
#include "shoot_profiles.inc"

std::string lowerStrip(const std::string &text) {
    size_t a = 0, b = text.size();
    while (a < b && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) --b;
    std::string out = text.substr(a, b - a);
    // str.lower(): shoot ids and aliases are ASCII.
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string strip(const std::string &text) {
    size_t a = 0, b = text.size();
    while (a < b && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) --b;
    return text.substr(a, b - a);
}

double scale(double value, double factor, double low, double high) {
    return std::max(low, std::min(high, value * factor));
}

double orElse(double value, double fallback) { return value != 0.0 ? value : fallback; }

Knobs duplicateBase(const std::string &level) {
    Knobs k;
    if (level == "lenient") {
        k.num = {{"poseGap", 4.0}, {"spanMax", 16.0}, {"filenameNear", 1}, {"sceneA", 10}, {"sceneD", 12},
                 {"looseA", 6}, {"looseD", 6}, {"useColorJoin", 0}, {"embedCosineMin", 0.96}};
    } else if (level == "strict") {
        k.num = {{"poseGap", 14.0}, {"spanMax", 36.0}, {"filenameNear", 4}, {"sceneA", 18}, {"sceneD", 22},
                 {"looseA", 10}, {"looseD", 12}, {"useColorJoin", 1}, {"embedCosineMin", 0.92}};
    } else {
        k.num = {{"poseGap", 12.0}, {"spanMax", 30.0}, {"filenameNear", 3}, {"sceneA", 14}, {"sceneD", 16},
                 {"looseA", 8}, {"looseD", 8}, {"useColorJoin", 0}, {"embedCosineMin", 0.94}};
    }
    return k;
}

Knobs blinkBase(const std::string &level) {
    Knobs k;
    if (level == "lenient") {
        k.num = {{"eyeFloor", 0.22}, {"standingGroup", 0}, {"partialCounts", 0}, {"closedBelow", 0.30},
                 {"repeatedBelow", 0.30}, {"blinkLidBelow", 0.28}, {"excusedLidBelow", 0.0}};
    } else if (level == "strict") {
        k.num = {{"eyeFloor", 0.48}, {"standingGroup", 1}, {"partialCounts", 1}, {"closedBelow", 0.52},
                 {"repeatedBelow", 0.55}, {"blinkLidBelow", 1.0}, {"excusedLidBelow", 0.45}};
    } else {
        k.num = {{"eyeFloor", 0.48}, {"standingGroup", 1}, {"partialCounts", 0}, {"closedBelow", 0.45},
                 {"repeatedBelow", 0.48}, {"blinkLidBelow", 1.0}, {"excusedLidBelow", BLINK_ABS}};
    }
    return k;
}

Knobs focusBase(const std::string &level) {
    Knobs k;
    if (level == "lenient") {
        k.num = {{"lapReject", 4.0}, {"sharpReject", 0.08}, {"useMissedFlag", 0}, {"softReject", 0.10}};
    } else if (level == "strict") {
        k.num = {{"lapReject", 10.0}, {"sharpReject", 0.28}, {"useMissedFlag", 1}, {"softReject", 0.32}};
    } else {
        k.num = {{"lapReject", 6.0}, {"sharpReject", 0.16}, {"useMissedFlag", 1}, {"softReject", 0.16}};
    }
    return k;
}

}  // namespace

bool isMomentFamily(const std::string &family) {
    return family == "ceremony" || family == "reception" || family == "candid" || family == "ritual";
}

const ShootProfile &profileFor(const std::string &shootType) {
    const std::string text = lowerStrip(shootType);
    if (text.empty()) return kDefaultProfile;
    for (const auto &[key, profile] : kProfiles)
        if (key == text) return profile;
    for (const auto &[alias, target] : kAliases) {
        if (alias != text) continue;
        for (const auto &[key, profile] : kProfiles)
            if (key == target) return profile;
        break;
    }
    return kDefaultProfile;
}

Knobs tuneFocus(const Knobs &knobs, const ShootProfile &profile) {
    Knobs tuned = knobs;
    tuned.set("lapReject", scale(knobs["lapReject"], profile.focusFloorScale, 1.0, 40.0));
    tuned.set("sharpReject", scale(knobs["sharpReject"], profile.subjectSharpScale, 0.02, 0.80));
    tuned.set("softReject", scale(knobs["softReject"], profile.subjectSharpScale, 0.02, 0.80));
    tuned.set("focusRegion", profile.focusRegion);
    tuned.set("tackSharp", profile.tackSharp);
    tuned.set("useMissedFlag", knobs.flag("useMissedFlag") || profile.focusRegion != FOCUS_FACE);
    if (profile.motionTolerant) tuned.set("allowMotion", true);
    return tuned;
}

Knobs tuneBlink(const Knobs &knobs, const ShootProfile &profile) {
    Knobs tuned = knobs;
    if (profile.eyeWeight <= 0.0 || profile.closedEyesOk) {
        tuned.set("eyeFloor", scale(knobs["eyeFloor"], profile.eyeFloorScale, 0.0, 0.9));
        tuned.set("standingGroup", false);
        tuned.set("partialCounts", false);
        tuned.set("rejectOnBlink", false);
        return tuned;
    }
    tuned.set("eyeFloor", scale(knobs["eyeFloor"], profile.eyeFloorScale, 0.05, 0.9));
    tuned.set("rejectOnBlink", true);
    return tuned;
}

double effectiveSubjectSharp(const FrameRecord &frame, const ShootProfile &profile) {
    const double faceSharp = frame.subjectSharp;
    const double salient = frame.salientSharp;
    if (profile.focusRegion == FOCUS_FRAME || profile.focusRegion == FOCUS_SALIENT) return frame.saliencySharp;
    if (frame.faceCount > 0) return faceSharp;
    return frame.salientFound ? salient : faceSharp;
}

bool subjectFound(const FrameRecord &frame, const ShootProfile &profile) {
    if (profile.focusRegion == FOCUS_FRAME || profile.focusRegion == FOCUS_SALIENT) return frame.saliencyFound;
    return frame.salientFound;
}

bool subjectFocusMissed(const FrameRecord &frame, const ShootProfile &profile) {
    if (profile.focusRegion == FOCUS_FRAME) return false;
    if (profile.focusRegion == FOCUS_SALIENT) {
        if (!frame.saliencyMissedFocus) return false;
        if (profile.motionTolerant) return orElse(frame.saliencyFocusRatio, 1.0) >= 2.4;
        return true;
    }
    if (!frame.missedSubjectFocus) return false;
    const double salient = frame.salientSharp;
    const double salientBg = frame.salientBackgroundSharp;
    const double coverage = orElse(frame.salientCoverage, 1.0);
    if (salient >= 0.55 && salientBg <= 0.18 && coverage <= 0.50) return false;
    if (profile.isPeople() && frame.subjectSharp >= CRISP_SUBJECT) return false;
    if (profile.motionTolerant) return orElse(frame.salientFocusRatio, 1.0) >= 2.4;
    return true;
}

Knobs tuneDuplicates(const Knobs &knobs, const ShootProfile &profile) {
    Knobs tuned = knobs;
    tuned.set("poseGap", scale(knobs["poseGap"], profile.groupGapScale, 1.0, 40.0));
    tuned.set("spanMax", scale(knobs["spanMax"], profile.groupGapScale, 2.0, 90.0));
    const double inverse = 1.0 / std::max(0.1, profile.groupSimilarityScale);
    for (const char *key : {"sceneA", "sceneD", "looseA", "looseD"})
        tuned.set(key, static_cast<double>(npy::pyRoundInt(scale(knobs[key], inverse, 2.0, 40.0))));
    const double baseCosine = knobs.get("embedCosineMin", 0.94);
    const double margin = std::max(1e-4, 1.0 - baseCosine);
    tuned.set("embedCosineMin",
              std::max(0.80, std::min(COSINE_CEILING, 1.0 - margin / std::max(0.1, profile.groupSimilarityScale))));
    tuned.set("requireSamePeople", profile.requireSamePeople);
    if (profile.groupMotion) {
        tuned.set("closeCosine", 0.955);
        tuned.set("closeGap", 16.5);
        tuned.set("closeSpan", 32.0);
        tuned.set("burstGap", 5.0);
        tuned.set("burstSpan", 10.0);
        tuned.set("trustSceneOverFace", true);
        tuned.set("bridgeCutaway", true);
        tuned.set("useColorJoin", true);
    } else {
        tuned.set("closeCosine", 0.980);
        tuned.set("closeGap", tuned["poseGap"]);
        tuned.set("closeSpan", tuned["spanMax"]);
        tuned.set("burstGap", 4.2);
        tuned.set("burstSpan", 8.0);
        tuned.set("trustSceneOverFace", false);
        tuned.set("bridgeCutaway", false);
    }
    return tuned;
}

std::string normalizeIntensity(const std::string &value) {
    const std::string text = lowerStrip(value.empty() ? "moderate" : value);
    if (text == "lenient" || text == "moderate" || text == "strict") return text;
    return "moderate";
}

bool eyesOnByDefault(const std::string &shootType) {
    const ShootProfile &p = profileFor(shootType);
    return !(p.closedEyesOk || p.eyeWeight <= 0.0);
}

CullMetrics CullMetrics::make(const std::string &duplicates, const std::string &blinks, const std::string &focus,
                              const std::string &shootType, bool detectDuplicates, int detectEyes, bool detectBlur,
                              bool detectHighlights) {
    CullMetrics m;
    m.duplicates = normalizeIntensity(duplicates);
    m.blinks = normalizeIntensity(blinks);
    m.focus = normalizeIntensity(focus);
    m.shootType = strip(shootType);
    m.detectDuplicates = detectDuplicates;
    m.detectEyes = detectEyes < 0 ? eyesOnByDefault(m.shootType) : detectEyes != 0;
    m.detectBlur = detectBlur;
    m.detectHighlights = detectHighlights;
    return m;
}

ShootProfile CullMetrics::profile() const {
    ShootProfile p = profileFor(shootType);
    if (!detectEyes || !(p.closedEyesOk || p.eyeWeight <= 0.0)) return p;
    p.closedEyesOk = false;
    p.eyeWeight = p.eyeWeight > 0.0 ? p.eyeWeight : 1.0;
    p.eyeFloorScale = p.eyeFloorScale > 0.0 ? p.eyeFloorScale : 1.0;
    return p;
}

const CullMetrics &defaultMetrics() {
    static const CullMetrics metrics = CullMetrics::make();
    return metrics;
}

Knobs duplicateKnobs(const CullMetrics *metrics) {
    const CullMetrics &s = metrics ? *metrics : defaultMetrics();
    return tuneDuplicates(duplicateBase(s.duplicates), s.profile());
}

Knobs blinkKnobs(const CullMetrics *metrics) {
    const CullMetrics &s = metrics ? *metrics : defaultMetrics();
    Knobs tuned = tuneBlink(blinkBase(s.blinks), s.profile());
    for (const char *key : {"eyeFloor", "closedBelow", "repeatedBelow"}) tuned.set(key, tuned[key] + s.personal.eyeShift);
    if (!s.detectEyes) {
        tuned.set("rejectOnBlink", false);
        tuned.set("standingGroup", false);
        tuned.set("partialCounts", false);
    }
    return tuned;
}

Knobs focusKnobs(const CullMetrics *metrics) {
    const CullMetrics &s = metrics ? *metrics : defaultMetrics();
    Knobs tuned = tuneFocus(focusBase(s.focus), s.profile());
    for (const char *key : {"lapReject", "sharpReject", "softReject"}) tuned.set(key, tuned[key] * s.personal.focusScale);
    if (!s.detectBlur) {
        tuned.set("lapReject", 0.0);
        tuned.set("sharpReject", 0.0);
        tuned.set("softReject", 0.0);
        tuned.set("useMissedFlag", false);
    }
    return tuned;
}

}  // namespace fpk::cull
