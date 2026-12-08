#include "score.h"

#include <algorithm>
#include <cmath>

#include "compare.h"
#include "focus.h"
#include "gates.h"
#include "npy.h"
#include "situation.h"

namespace fpk::cull {

namespace {

constexpr double LUMA_LOW = 8.0, LUMA_HIGH = 248.0, LUMA_FLAT = 8.0, LAP_DEAD = 2.0;
constexpr double REVIEW_STRONG = 70.0, REVIEW_FAIR = 48.0;

const std::vector<std::pair<std::string, double>> BASE_MIX = {
    {"technical", 0.12},      {"exposure", 0.08},          {"burstPeak", 0.06},    {"mainEyesOpen", 0.22},
    {"mainLooking", 0.16},    {"standingEyesMin", 0.14},   {"groupEyesOpenRate", 0.08},
    {"subjectSharp", 0.06},   {"colorRich", 0.04},         {"mouthClosed", 0.04}};

bool eyeTerm(const std::string &t) { return t == "mainEyesOpen" || t == "standingEyesMin" || t == "groupEyesOpenRate"; }
bool glasses(const FrameRecord &f) { return hasFlag(f.flags, "coolingGlasses") || f.coolingGlasses; }
double axis(const FrameRecord &f, const char *name) {
    auto it = f.axes.find(name);
    return it == f.axes.end() ? 0.0 : it->second;
}

void markHardDead(const std::vector<FrameRecord *> &frames) {
    for (FrameRecord *f : frames) {
        if (f->decodeFailed) {
            f->hardDead = true;
            continue;
        }
        const bool flat = f->lumaStd < LUMA_FLAT;
        const bool crushed = f->lumaMean < LUMA_LOW || f->lumaMean > LUMA_HIGH;
        const bool mush = f->laplacian < LAP_DEAD;
        f->hardDead = (crushed && flat) || mush;
    }
}

double rankedSharp(const FrameRecord &f, const ShootProfile &p) {
    const double unit = effectiveSubjectSharp(f, p);
    const double raw = f.subjectSharpRaw;
    if (f.faceCount && p.isPeople() && p.focusRegion == FOCUS_FACE && raw > 0.0) return rankSharp(raw);
    return unit;
}

double quantile(const std::vector<double> &ordered, double q) {
    if (ordered.empty()) return 0.0;
    const long i = npy::pyRoundInt((ordered.size() - 1) * q);
    return ordered[std::max<long>(0, std::min<long>(static_cast<long>(ordered.size()) - 1, i))];
}

std::pair<double, double> clipRange(std::vector<double> values) {
    if (values.empty()) return {0.0, 1.0};
    std::sort(values.begin(), values.end());
    const double lo = quantile(values, 0.08), hi = quantile(values, 0.92);
    if (hi - lo < 1e-6) return {lo, lo + 1.0};
    return {lo, hi};
}

double unitOf(double v, double lo, double hi) { return std::max(0.0, std::min(1.0, (v - lo) / (hi - lo))); }

double exposureOk(double mean, double std) {
    if (std < 4 && (mean < 12 || mean > 244)) return 0.05;
    if (55 <= mean && mean <= 200) return 1.0;
    if (mean < 55) return std::max(0.1, mean / 55.0);
    return std::max(0.1, (255.0 - mean) / 55.0);
}

double expressionScore(const FrameRecord &f, const ShootProfile &p) {
    const double closed = f.mouthClosed;
    if (f.situation == "action" || f.situation == "candid" || f.situation == "ritual" || f.joyfulMoment ||
        p.family == "candid" || p.family == "ritual" || p.family == "ceremony")
        return std::max(closed, 0.95 * (1.0 - closed));
    return closed;
}

double mix(const FrameRecord &f, const ShootProfile &p) {
    const double technical = axis(f, "technical"), exposure = axis(f, "exposure"), burstPeak = axis(f, "burstPeak");
    const double sharp = rankedSharp(f, p);
    if (!p.isPeople()) return 100.0 * (0.42 * technical + 0.30 * exposure + 0.28 * sharp);
    if (!f.faceCount) return 100.0 * (0.50 * technical + 0.30 * exposure + 0.20 * burstPeak);
    if (!p.weights.empty()) {
        const double eyes = 0.45 * f.mainEyesOpen + 0.35 * f.standingEyesMin + 0.20 * f.groupEyesOpenRate;
        auto value = [&](const std::string &name, bool &known) {
            known = true;
            if (name == "technical") return technical;
            if (name == "exposure") return exposure;
            if (name == "eyes") return eyes;
            if (name == "look") return f.mainLooking;
            if (name == "subjectSharp") return sharp;
            if (name == "color") return f.colorRich;
            if (name == "mouth") return expressionScore(f, p);
            known = false;
            return 0.0;
        };
        std::vector<std::pair<double, double>> used;  // (value, weight) in weights order
        double total = 0.0;
        for (const auto &[name, weight] : p.weights) {
            bool known;
            const double v = value(name, known);
            if (!known) continue;
            used.push_back({v, std::max(0.0, weight)});
        }
        for (const auto &u : used) total += u.second;
        if (total == 0.0) total = 1.0;
        double sum = 0.0;
        for (const auto &u : used) sum += u.first * u.second;
        const double core = 100.0 * sum / total;
        if (!f.layers.empty()) return 0.50 * f.layerScore + 0.50 * core;
        return core;
    }
    auto value = [&](const std::string &t) {
        if (t == "technical") return technical;
        if (t == "exposure") return exposure;
        if (t == "burstPeak") return burstPeak;
        if (t == "mainEyesOpen") return f.mainEyesOpen;
        if (t == "mainLooking") return f.mainLooking;
        if (t == "standingEyesMin") return f.standingEyesMin;
        if (t == "groupEyesOpenRate") return f.groupEyesOpenRate;
        if (t == "subjectSharp") return sharp;
        if (t == "colorRich") return f.colorRich;
        return expressionScore(f, p);
    };
    const double gazeScale = p.gazeMatters ? 1.0 : 0.35;
    std::vector<double> weights;
    double total = 0.0;
    for (const auto &[term, base] : BASE_MIX) {
        const double w = eyeTerm(term) ? base * p.eyeWeight : (term == "mainLooking" ? base * gazeScale : base);
        weights.push_back(w);
    }
    for (double w : weights) total += w;
    if (total == 0.0) total = 1.0;
    double sum = 0.0;
    for (size_t i = 0; i < BASE_MIX.size(); ++i) sum += value(BASE_MIX[i].first) * weights[i];
    const double core = 100.0 * sum / total;
    if (!f.layers.empty()) return 0.50 * f.layerScore + 0.50 * core;
    return core;
}

void fillBaseAxes(const std::vector<FrameRecord *> &frames, const ShootProfile &p) {
    std::vector<double> laps;
    for (const FrameRecord *f : frames)
        if (!f->decodeFailed) laps.push_back(f->laplacian);
    const auto [lo, hi] = clipRange(laps);
    for (FrameRecord *f : frames) {
        if (f->decodeFailed) {
            f->axes = {{"technical", 0.0}, {"exposure", 0.0}, {"burstPeak", 0.0}, {"eyes", 0.0},
                       {"look", 0.0},      {"mouth", 0.0},    {"subjectSharp", 0.0}, {"color", 0.0}};
            continue;
        }
        const double sharp = rankedSharp(*f, p);
        double technical = unitOf(f->laplacian, lo, hi);
        if (f->faceCount || (!p.isPeople() && subjectFound(*f, p))) technical = 0.35 * technical + 0.65 * sharp;
        f->axes["technical"] = technical;
        f->axes["exposure"] = exposureOk(f->lumaMean, f->lumaStd);
        f->axes["eyes"] = f->eyesOpenWeighted;
        f->axes["look"] = f->lookingStraight;
        f->axes["mouth"] = expressionScore(*f, p);
        f->axes["subjectSharp"] = sharp;
        f->axes["color"] = f->colorRich;
        f->axes.emplace("burstPeak", 0.7);
        f->qualityScore = mix(*f, p);
    }
}

bool strongSceneDetail(const FrameRecord &f, const CullMetrics &s) {
    return f.situation == "scene" && effectiveSubjectSharp(f, s.profile()) >= 0.72 && f.composeScore >= 0.65 &&
           f.laplacian >= 24.0 && 32.0 <= f.lumaMean && f.lumaMean <= 225.0;
}

bool usableKeeper(const FrameRecord &f, const CullMetrics &s) {
    const ShootProfile p = s.profile();
    const bool eyesCount = s.detectEyes && p.eyeWeight > 0.0 && !p.closedEyesOk;
    if (hardReject(f, &s)) return false;
    if (isRitual(f) || f.situation == "ritual") return true;
    if (!p.isPeople()) return true;
    if (f.faceCount == 0) return strongSceneDetail(f, s);
    if (!eyesCount || glasses(f)) return true;
    if (hasFlag(f.sceneCues, "MAKEUP")) return false;
    if (f.mainEyesOpen < 0.48) return false;
    if (hasFlag(f.flags, "noisy") && f.faceCount <= 2 && f.mainLooking < 0.50) return false;
    if (f.faceCount >= 3) return true;
    if ((f.situation == "action" || f.situation == "candid") && f.mainLooking >= 0.18) return true;
    if (f.mainLooking < 0.50) return false;
    return true;
}

bool stackHasKeeper(const Stack &stack, const CullMetrics &s) {
    for (const FrameRecord *f : stack.frames)
        if (usableKeeper(*f, s)) return true;
    return false;
}

int capSubjectStar(const FrameRecord &f, int star, const CullMetrics &metrics) {
    const ShootProfile profile = metrics.profile();
    int value = star;
    const bool ritual = isRitual(f);
    const bool eyesCount = metrics.detectEyes && profile.eyeWeight > 0.0 && !profile.closedEyesOk;
    const Knobs knobs = blinkKnobs(&metrics);
    const double closedBelow = knobs["closedBelow"], repeatedBelow = knobs["repeatedBelow"];
    const bool g = glasses(f);
    const bool repeated = f.importantPerson || f.personAppearances >= 2 || !f.personId.empty();
    if (eyesCount && !ritual && !g && f.faceCount > 0) {
        const double mainEyes = f.mainEyesOpen, weighted = f.eyesOpenWeighted;
        const bool guestOnly = isMomentFamily(profile.family) && mainEyes >= 0.48 && !hasFlag(f.flags, "subjectBlink");
        if (mainEyes < closedBelow || weighted < closedBelow || vipEyesClosed(f, closedBelow) ||
            (f.closedPrimaryCount > 0 && !guestOnly) || (repeated && (mainEyes < repeatedBelow || weighted < repeatedBelow))) {
            value = std::min(value, 2);
        } else if (hasFlag(f.flags, "subjectBlink") || f.basicStatus == "rejectBlink" || f.eyesUnconfirmed) {
            value = std::min(value, 3);
        }
    } else if (eyesCount && hasFlag(f.flags, "subjectBlink") && !ritual) {
        value = std::min(value, f.mainEyesOpen < 0.34 ? 2 : 3);
    }
    if (eyesCount && f.standingClosedCount) {
        const bool guestOnly = isMomentFamily(profile.family) && f.mainEyesOpen >= 0.48 && !hasFlag(f.flags, "subjectBlink");
        value = std::min(value, guestOnly ? 4 : 3);
    }
    if (!f.layers.empty() && f.layerPassed < 11 && profile.isPeople()) value = std::min(value, 4);
    const bool blurCounts = metrics.detectBlur;
    if (blurCounts && hasFlag(f.flags, "softSubject")) value = std::min(value, 2);
    if (eyesCount && profile.gazeMatters && hasFlag(f.flags, "lookingAway") && !ritual && f.situation != "ritual" &&
        f.situation != "action" && f.situation != "candid")
        value = std::min(value, 4);
    if (eyesCount && hasFlag(f.flags, "talking") && profile.gazeMatters) value = std::min(value, 4);
    if (hasFlag(f.flags, "tooDark") || hasFlag(f.flags, "tooBright")) value = std::min(value, 3);
    if (hasFlag(f.flags, "noisy")) value = std::min(value, 4);
    if (hasFlag(f.flags, "faceBurn") || hasFlag(f.flags, "redEye")) value = std::min(value, 3);
    if (blurCounts && hasFlag(f.flags, "missedFocus")) value = std::min(value, 2);
    if (blurCounts && subjectFocusMissed(f, profile)) value = std::min(value, 2);
    if (eyesCount && f.faceCount >= 5 && f.groupEyesOpenRate < 0.45) value = std::min(value, 3);
    if (ritual && f.eyesOpenWeighted < 0.30) {
        value = std::max(value, 3);
        if (effectiveSubjectSharp(f, profile) >= 0.45) value = std::max(value, 4);
    }
    return std::max(1, value);
}

int reviewStar(const FrameRecord &f, const CullMetrics &s) {
    const double score = f.qualityScore;
    int star = score >= REVIEW_STRONG ? 4 : (score >= REVIEW_FAIR ? 3 : 2);
    if (f.basicStatus != "pass") star = std::min(star, f.basicStatus == "rejectBlur" ? 2 : 3);
    return std::max(2, std::min(4, capSubjectStar(f, star, s)));
}

bool canBeBest(const FrameRecord &f, const Stack &stack, const CullMetrics &s) {
    const ShootProfile profile = s.profile();
    const bool ritual = isRitual(f);
    const bool joyful = f.joyfulMoment;
    const bool g = glasses(f);
    const bool eyesCount = s.detectEyes && profile.eyeWeight > 0.0 && !profile.closedEyesOk;
    const Knobs knobs = blinkKnobs(&s);
    const double closedBelow = knobs["closedBelow"], repeatedBelow = knobs["repeatedBelow"];
    if (eyesCount && !ritual && !g && f.faceCount > 0) {
        if (f.basicStatus == "rejectBlink" || hasFlag(f.flags, "subjectBlink")) return false;
        if (hasFlag(f.aiTags, "eyesClosed") || hasFlag(f.keywords, "Closed Eyes")) return false;
        if (f.eyesUnconfirmed) return false;
        if (vipEyesClosed(f, closedBelow) || f.closedPrimaryCount > 0) return false;
        const double weighted = f.eyesOpenWeighted != 0.0 ? f.eyesOpenWeighted : 1.0;
        if (f.mainEyesOpen < closedBelow || weighted < closedBelow) return false;
        const bool repeated = f.importantPerson || f.personAppearances >= 2 || !f.personId.empty();
        if (repeated && f.mainEyesOpen < repeatedBelow) return false;
        if (stack.frames.size() == 1 && f.mainEyesOpen < 0.50) return false;
    }
    if (profile.isPeople() && f.situation == "scene") return strongSceneDetail(f, s);
    if (f.faceCount <= 1 && f.composeScore < 0.42) return false;
    if (!g && f.eyeUncertain && f.faceCount <= 2 && !joyful && !ritual) return false;
    if (!usableKeeper(f, s)) return false;
    if (stack.frames.size() == 1 && f.faceCount >= 3 && eyesCount && !g)
        return f.mainLooking >= 0.40 || f.groupEyesOpenRate >= 0.50;
    if (stack.frames.size() == 1 && f.situation == "portrait" && eyesCount && !g)
        return f.mainEyesOpen >= 0.70 && f.mainLooking >= 0.68;
    if (stack.frames.size() == 1 && (f.situation == "candid" || f.situation == "action") && !joyful && eyesCount && !g)
        return f.mainEyesOpen >= 0.70;
    return true;
}

std::vector<std::string> keywordTags(const FrameRecord &f) {
    std::vector<std::string> tags;
    const auto &cues = f.sceneCues;
    if (hasFlag(cues, "NO HUMANS") || f.faceCount <= 0) {
        tags.push_back("NO HUMANS");
    } else if (hasFlag(f.flags, "subjectBlink") && f.mainEyesOpen < 0.40 && !isRitual(f)) {
        tags.push_back("Closed Eyes");
    } else if (f.eyesUnconfirmed || (f.faceCount && 0.28 <= f.mainEyesOpen && f.mainEyesOpen < 0.55)) {
        tags.push_back("Partially Closed Eyes");
    } else if (f.mainEyesOpen >= 0.48 && f.mainLooking >= 0.35) {
        tags.push_back("Open Eyes");
    } else if (f.faceCount) {
        tags.push_back("Partially Closed Eyes");
    }
    if (hasFlag(f.flags, "kiss")) tags.push_back("KISS");
    if (hasFlag(cues, "MAKEUP") ||
        (f.faceCount <= 2 && f.mainLooking < 0.35 && hasFlag(f.flags, "lookingAway") && !isRitual(f)))
        tags.push_back("MAKEUP");
    if (hasFlag(cues, "DANCING")) tags.push_back("DANCING");
    if (hasFlag(f.flags, "walkIn")) tags.push_back("Walk-In");
    if (hasFlag(f.flags, "missedFocus")) {
        tags.push_back("Out of Focus");
    } else if (hasFlag(f.flags, "softSubject") || (f.faceCount && f.subjectSharp < 0.42)) {
        tags.push_back("Partial Out Of Focus");
    } else {
        tags.push_back("Perfect Focus");
    }
    std::vector<std::string> out;
    for (const auto &t : tags)
        if (!hasFlag(out, t)) out.push_back(t);
    return out;
}

void assignStarsImpl(std::vector<Stack> &stacks, const CullMetrics &s) {
    const ShootProfile profile = s.profile();
    for (Stack &stack : stacks) {
        const bool keeperOk = stackHasKeeper(stack, s);
        for (FrameRecord *fp : stack.frames) {
            FrameRecord &f = *fp;
            f.keywords = keywordTags(f);
            assignAiTags(f);
            f.focusRegion = profile.focusRegion;
            if (f.analysisFailed) {
                f.starRating = 2;
                f.cullRole = "Review";
                f.reason = "This photo could not be analysed. Please check it by hand.";
                continue;
            }
            if (hardReject(f, &s)) {
                f.starRating = 1;
                f.cullRole = "Rejected";
            } else if (f.isBurstWinner && keeperOk && f.basicStatus == "pass" && f.crownConfident && canBeBest(f, stack, s)) {
                f.starRating = capSubjectStar(f, 5, s);
                f.cullRole = f.starRating >= 5 ? "Best" : "Review";
            } else {
                f.starRating = reviewStar(f, s);
                if (stack.frames.size() >= 2 && !f.isBurstWinner) f.starRating = std::min(3, f.starRating);
                f.cullRole = "Review";
            }
        }
    }
}

void fillAllCriteria(std::vector<Stack> &stacks) {
    for (Stack &stack : stacks) {
        const size_t size = std::max<size_t>(1, stack.frames.size());
        for (FrameRecord *f : stack.frames) {
            double unique = f->isBurstWinner ? 1.0 : std::max(0.25, 0.55 - 0.08 * (static_cast<double>(size) - 1));
            if (size == 1) unique = 0.78;
            fillCriteria(*f, unique);
        }
    }
}

}  // namespace

void scoreSession(std::vector<Stack> &stacks, const CullMetrics *metrics) {
    const CullMetrics &settings = metrics ? *metrics : defaultMetrics();
    const ShootProfile profile = settings.profile();
    std::vector<FrameRecord *> frames;
    for (Stack &s : stacks) frames.insert(frames.end(), s.frames.begin(), s.frames.end());
    markHardDead(frames);
    fillBaseAxes(frames, profile);
    for (FrameRecord *f : frames) {
        f->situation = classifyFrame(*f);
        applySceneCues(*f);
    }
    applyBasicCull(stacks, &settings);
    judgeStacks(stacks);
    applyStackRoles(stacks, &settings);
    for (FrameRecord *f : frames) f->qualityScore = mix(*f, profile);
    assignStarsImpl(stacks, settings);
    assignCullBuckets(stacks, &settings);
    fillAllCriteria(stacks);
    assignKeepRanks(stacks);
}

void assignStars(std::vector<Stack> &stacks, const CullMetrics *metrics) {
    assignStarsImpl(stacks, metrics ? *metrics : defaultMetrics());
}

}  // namespace fpk::cull
