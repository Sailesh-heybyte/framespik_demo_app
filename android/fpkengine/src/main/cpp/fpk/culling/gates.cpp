#include "gates.h"

#include <algorithm>
#include <cmath>

#include "identity.h"
#include "lids.h"
#include "situation.h"

namespace fpk::cull {

namespace {

void addFlag(std::vector<std::string> &flags, const std::string &flag) {
    if (!hasFlag(flags, flag)) flags.push_back(flag);
}

std::vector<std::string> unique(const std::vector<std::string> &tags) {
    std::vector<std::string> out;
    for (const auto &t : tags) addFlag(out, t);
    return out;
}

bool focusReject(const FrameRecord &frame, const CullMetrics &metrics) {
    const Knobs knobs = focusKnobs(&metrics);
    const ShootProfile profile = metrics.profile();
    const double sharp = effectiveSubjectSharp(frame, profile);
    const bool measured = frame.faceCount != 0 || subjectFound(frame, profile);
    const auto &flags = frame.flags;
    if (hasFlag(flags, "motionBlur") && !knobs.flag("allowMotion") && !(measured && sharp >= CRISP_SUBJECT)) return true;
    if (subjectFocusMissed(frame, profile)) return true;
    if (knobs.flag("useMissedFlag") && hasFlag(flags, "missedFocus") && frame.laplacian < knobs["lapReject"]) return true;
    if (frame.laplacian < knobs["lapReject"] && frame.lumaStd > 10) {
        if (!(measured && sharp >= knobs["sharpReject"])) return true;
    }
    if (frame.faceCount && hasFlag(flags, "softSubject") && sharp < knobs["softReject"]) return true;
    if (sharp < knobs["sharpReject"] && hasFlag(flags, "lookingAway")) return true;
    if (!profile.isPeople() && subjectFound(frame, profile) && sharp < knobs["sharpReject"]) return true;
    return false;
}

bool accidentalBlink(const FrameRecord &frame, const CullMetrics &metrics) {
    if (isRitual(frame) || frame.situation == "ritual") return false;
    const Knobs knobs = blinkKnobs(&metrics);
    if (!knobs.flag("rejectOnBlink", true)) return false;
    const auto &flags = frame.flags;
    if (frame.mainEyesOpen < knobs["eyeFloor"] && (hasFlag(flags, "subjectBlink") || knobs.flag("partialCounts")))
        return true;
    if (knobs.flag("standingGroup") && frame.standingClosedCount >= 1 && frame.faceCount >= 3) {
        const bool mainOpen = frame.mainEyesOpen >= OPEN_ABS && !hasFlag(flags, "subjectBlink");
        if (!(mainOpen && isMomentFamily(metrics.profile().family))) return true;
    }
    return knobs.flag("partialCounts") && hasFlag(flags, "subjectBlink") && frame.mainEyesOpen < 0.55;
}

std::pair<std::string, std::string> classify(const FrameRecord &frame, const CullMetrics &metrics) {
    const auto &flags = frame.flags;
    if (frame.hardDead || frame.decodeFailed || hasFlag(flags, "decodeFail"))
        return {"rejectDecode", "unreadable or crushed file"};
    if (focusReject(frame, metrics))
        return {"rejectBlur", hasFlag(flags, "motionBlur") ? "motion blur" : "missed focus"};
    if (frame.lumaMean < 18 && frame.lumaStd < 16) return {"rejectExposure", "too dark to use"};
    if (frame.lumaMean > 242 || (hasFlag(flags, "tooBright") && frame.lumaMean > 220))
        return {"rejectExposure", "blown exposure"};
    if (accidentalBlink(frame, metrics)) return {"rejectBlink", "accidental blink"};
    return {"pass", "cleared technical gates"};
}

std::vector<double> rankValues(const std::vector<double> &values) {
    if (values.empty()) return {};
    const double lo = *std::min_element(values.begin(), values.end());
    const double hi = *std::max_element(values.begin(), values.end());
    if (hi - lo < 1e-9) return std::vector<double>(values.size(), 0.5);
    std::vector<double> out;
    for (double v : values) out.push_back((v - lo) / (hi - lo));
    return out;
}

std::string joinComma(const std::vector<std::string> &items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) out += (i ? ", " : "") + items[i];
    return out;
}

double singleScore(const FrameRecord &frame) {
    if (frame.hardDead) return 20.0;
    auto it = frame.axes.find("technical");
    double score = 55.0 + 15.0 * (it != frame.axes.end() ? it->second : 0.0);
    if (hasFlag(frame.flags, "subjectBlink") && !isRitual(frame)) score -= 12;
    if (hasFlag(frame.flags, "tooDark") || hasFlag(frame.flags, "tooBright")) score -= 10;
    if (hasFlag(frame.flags, "faceBurn") || hasFlag(frame.flags, "redEye")) score -= 8;
    return score;
}

std::string singleReason(const FrameRecord &frame) {
    if (frame.hardDead) return "Only frame \xe2\x80\x94 unusable exposure or decode.";
    if (hasFlag(frame.flags, "prayerClosedEyes")) return "Only frame \xe2\x80\x94 prayer / ritual, eyes closed on purpose.";
    if (!frame.flags.empty()) return "Only frame in this moment \xe2\x80\x94 review (" + joinComma(frame.flags) + ").";
    return "Only frame in this moment.";
}

void judgeOne(Stack &stack) {
    std::vector<FrameRecord *> frames;
    for (FrameRecord *f : stack.frames)
        if (!f->hardDead) frames.push_back(f);
    if (frames.empty()) frames = stack.frames;
    if (frames.size() == 1) {
        frames[0]->judgeScore = singleScore(*frames[0]);
        frames[0]->reason = singleReason(*frames[0]);
        return;
    }
    std::vector<double> e, s, l, m, c, t;
    for (FrameRecord *f : frames) {
        e.push_back(f->eyesOpenWeighted);
        s.push_back(f->subjectSharp);
        l.push_back(f->lookingStraight);
        m.push_back(f->mouthClosed);
        c.push_back(f->colorRich);
        t.push_back(f->laplacian);
    }
    const auto eyes = rankValues(e), sharp = rankValues(s), look = rankValues(l), mouth = rankValues(m),
               color = rankValues(c), tech = rankValues(t);
    const double maxSharp = *std::max_element(sharp.begin(), sharp.end());
    const double maxEyes = *std::max_element(eyes.begin(), eyes.end());
    const double maxLook = *std::max_element(look.begin(), look.end());
    const double maxMouth = *std::max_element(mouth.begin(), mouth.end());
    for (size_t i = 0; i < frames.size(); ++i) {
        FrameRecord &frame = *frames[i];
        std::vector<std::string> notes;
        int defect = 0;
        const bool ritual = isRitual(frame);
        const bool glasses = hasFlag(frame.flags, "coolingGlasses") || frame.coolingGlasses;
        int closed = 0;
        if (!glasses) {
            closed = frame.closedPrimaryCount;
            if (!closed) closed = (hasFlag(frame.flags, "subjectBlink") && frame.eyesOpenWeighted < BLINK_ABS) ? 1 : 0;
        }
        if (ritual && (closed || (!glasses && frame.eyesOpenWeighted < BLINK_ABS))) {
            notes.push_back("eyes closed in ritual / prayer");
        } else if (closed && frame.mainEyesOpen < OPEN_ABS) {
            defect += 12 * closed;
            notes.push_back(closed == 1 ? "subject blinked" : std::to_string(closed) + " subjects blinked");
            addFlag(frame.flags, "subjectBlink");
        } else if (closed) {
            notes.push_back("guest blinked");
        }
        if (frame.subjectSharp < 0.32 && sharp[i] <= 0.18 && maxSharp >= 0.6) {
            defect += 2;
            notes.push_back("softer on the main faces");
            addFlag(frame.flags, "softSubject");
        }
        const std::string situation = !frame.situation.empty() ? frame.situation : classifyFrame(frame);
        const bool lookMatters = (situation == "formalGroup" || situation == "portrait") &&
                                 frame.eyesOpenWeighted >= OPEN_ABS && maxEyes - eyes[i] < 0.25;
        if (lookMatters && frame.lookingStraight < 0.28 && look[i] <= 0.15 && maxLook >= 0.7) {
            defect += 1;
            notes.push_back("looking away");
            addFlag(frame.flags, "lookingAway");
        }
        if (frame.mouthClosed < 0.22 && mouth[i] <= 0.12 && maxMouth >= 0.7 && frame.eyesOpenWeighted >= OPEN_ABS) {
            defect += 1;
            notes.push_back("mid-speech");
            addFlag(frame.flags, "talking");
        }
        static const std::pair<const char *, const char *> labels[] = {
            {"tooDark", "very dark"},     {"tooBright", "blown light"},      {"faceBurn", "face burn"},
            {"redEye", "red eye"},        {"missedFocus", "missed focus"},   {"noisy", "noisy night frame"}};
        for (const auto &[flag, label] : labels)
            if (hasFlag(frame.flags, flag)) {
                defect += 1;
                notes.push_back(label);
            }
        frame.judgeScore = 30.0 - 10.0 * defect + 16.0 * eyes[i] + 6.0 * frame.groupEyesOpenRate + 2.0 * sharp[i] +
                           0.8 * look[i] + 0.6 * mouth[i] + 0.4 * color[i] + 0.3 * tech[i];
        frame.reason = notes.empty() ? "Same moment \xe2\x80\x94 weaker than the keeper on the main faces."
                                     : "Same moment \xe2\x80\x94 " + joinComma(notes) + ".";
    }
}

constexpr double SLOT_MATCH = 0.10;

std::vector<std::array<double, 3>> stableFaceSlots(const std::vector<FrameRecord *> &frames, double minFrac = 0.5) {
    std::vector<std::vector<std::array<double, 3>>> buckets;
    for (const FrameRecord *f : frames) {
        for (const auto &item : f->faceLayout) {
            const double cx = item[0], cy = item[1];
            bool placed = false;
            for (auto &bucket : buckets) {
                double sx = 0.0, sy = 0.0;
                for (const auto &b : bucket) sx += b[0];
                for (const auto &b : bucket) sy += b[1];
                const double mx = sx / bucket.size(), my = sy / bucket.size();
                if ((cx - mx) * (cx - mx) + (cy - my) * (cy - my) <= SLOT_MATCH * SLOT_MATCH) {
                    bucket.push_back(item);
                    placed = true;
                    break;
                }
            }
            if (!placed) buckets.push_back({item});
        }
    }
    const size_t need = frames.size() < 2 ? 1 : std::max<size_t>(2, static_cast<size_t>(std::ceil(frames.size() * minFrac)));
    std::vector<std::array<double, 3>> slots;
    for (const auto &bucket : buckets) {
        if (bucket.size() < need) continue;
        double a = 0, b = 0, c = 0;
        for (const auto &x : bucket) a += x[0];
        for (const auto &x : bucket) b += x[1];
        for (const auto &x : bucket) c += x[2];
        slots.push_back({a / bucket.size(), b / bucket.size(), c / bucket.size()});
    }
    return slots;
}

double walkInScore(const FrameRecord &frame, const std::vector<std::array<double, 3>> &slots, int baseCount) {
    const int extra = std::max(0, frame.faceCount - baseCount);
    std::vector<std::array<double, 3>> unmatched;
    for (const auto &item : frame.faceLayout) {
        bool any = false;
        for (const auto &s : slots)
            if (std::pow((item[0] - s[0]) * (item[0] - s[0]) + (item[1] - s[1]) * (item[1] - s[1]), 0.5) <= SLOT_MATCH) {
                any = true;
                break;
            }
        if (!any) unmatched.push_back(item);
    }
    if (extra <= 0 && unmatched.empty()) return 0.0;
    double score = 0.18 * extra;
    if (slots.empty()) return std::min(1.0, score);
    double left = slots[0][0], right = slots[0][0];
    for (const auto &s : slots) {
        left = std::min(left, s[0]);
        right = std::max(right, s[0]);
    }
    const double span = std::max(0.20, right - left);
    const double mid = (left + right) * 0.5;
    std::vector<double> areas;
    for (const auto &s : slots) areas.push_back(s[2]);
    std::sort(areas.begin(), areas.end());
    const double medianArea = areas[areas.size() / 2];
    for (const auto &item : unmatched) {
        const double cx = item[0], cy = item[1], area = item[2];
        const bool small = area < 0.72 * medianArea;
        const double t = (cx - left) / span;
        const bool interior = 0.18 < t && t < 0.82;
        const bool walkingHeight = 0.16 <= cy && cy <= 0.48;
        const double midX = std::max(0.0, std::min(1.0, 1.0 - std::fabs(cx - mid) / (span * 0.5)));
        const bool onSide = cx <= 0.22 || cx >= 0.78;
        if (onSide) {
            score += 0.55;
        } else if (small && interior && walkingHeight) {
            score += 0.32 + 0.42 * midX;
        } else if (extra) {
            score += 0.12;
        }
    }
    return std::min(1.0, score);
}

}  // namespace

void applyBasicCull(std::vector<Stack> &stacks, const CullMetrics *metrics) {
    const CullMetrics &settings = metrics ? *metrics : defaultMetrics();
    for (Stack &stack : stacks) {
        if (stack.frames.size() >= 2) settleStandingBlinks(stack.frames);
        for (FrameRecord *f : stack.frames) std::tie(f->basicStatus, f->basicReason) = classify(*f, settings);
    }
}

std::vector<FrameRecord *> basicSurvivors(const std::vector<FrameRecord *> &frames) {
    std::vector<FrameRecord *> alive, passed;
    for (FrameRecord *f : frames)
        if (!f->hardDead) alive.push_back(f);
    for (FrameRecord *f : alive)
        if (f->basicStatus == "pass") passed.push_back(f);
    if (!passed.empty()) return passed;
    if (!alive.empty()) return alive;
    return frames;
}

bool hardReject(const FrameRecord &frame, const CullMetrics *metrics) {
    const CullMetrics &settings = metrics ? *metrics : defaultMetrics();
    if (frame.hardDead || frame.decodeFailed) return true;
    if (!frame.hardDefects.empty()) return true;
    if (frame.basicStatus == "rejectDecode") return true;
    const Knobs knobs = focusKnobs(&settings);
    const ShootProfile profile = settings.profile();
    const double faceSharp = effectiveSubjectSharp(frame, profile);
    if (frame.laplacian < knobs["lapReject"] && faceSharp < knobs["sharpReject"]) return true;
    if (knobs.flag("useMissedFlag") && hasFlag(frame.flags, "missedFocus") && faceSharp < knobs["softReject"]) return true;
    if (subjectFocusMissed(frame, profile) && faceSharp < knobs["softReject"]) return true;
    if (profile.gazeMatters && faceSharp < 0.10 && frame.mainLooking < 0.40 && hasFlag(frame.flags, "lookingAway") &&
        !isRitual(frame))
        return true;
    return frame.basicStatus == "rejectBlur" && settings.focus == "strict";
}

std::vector<std::string> applySceneCues(FrameRecord &frame) {
    std::vector<std::string> cues;
    if (frame.faceCount <= 0) {
        cues.push_back("NO HUMANS");
        frame.sceneCues = cues;
        return cues;
    }
    double fill = 0.0;
    if (!frame.faceLayout.empty()) {
        fill = frame.faceLayout[0][2];
        for (const auto &item : frame.faceLayout) fill = std::max(fill, item[2]);
    }
    const bool downcast = frame.mainLooking < 0.32 && hasFlag(frame.flags, "lookingAway");
    if (frame.faceCount <= 2 && downcast && !isRitual(frame) &&
        (hasFlag(frame.flags, "noisy") || (fill >= 5000 && frame.mainLooking < 0.25)))
        cues.push_back("MAKEUP");
    const bool dancing = (frame.situation == "action" || frame.situation == "candid") && frame.faceCount >= 1 &&
                         !hasFlag(cues, "MAKEUP") && !(hasFlag(frame.flags, "noisy") && frame.mainLooking < 0.35) &&
                         0.18 <= frame.mainLooking && frame.mainLooking < 0.40;
    if (dancing) cues.push_back("DANCING");
    std::vector<double> looks;
    for (const FaceCard &card : frame.faceCards) looks.push_back(card.looking);
    if (looks.size() >= 3) {
        std::sort(looks.begin(), looks.end());
        const double mid = looks[looks.size() / 2];
        double sum = 0.0;
        for (const FaceCard &card : frame.faceCards) sum += card.eyesOpen;
        const double openEyes = frame.faceCards.empty() ? 0.0 : sum / frame.faceCards.size();
        if (mid < 0.46 && openEyes >= 0.55 && !hasFlag(frame.flags, "subjectBlink")) cues.push_back("PRAYER");
    }
    frame.sceneCues = cues;
    return cues;
}

void judgeStacks(std::vector<Stack> &stacks) {
    for (Stack &s : stacks) judgeOne(s);
}

std::vector<std::string> assignAiTags(FrameRecord &frame) {
    std::vector<std::string> tags;
    const bool ritual = isRitual(frame) || frame.situation == "ritual";
    const auto &cues = frame.sceneCues;
    const auto &kw = frame.keywords;
    if (hasFlag(cues, "NO HUMANS") || frame.faceCount <= 0) tags.push_back("noHumans");
    if (hasFlag(frame.flags, "kiss")) tags.push_back("kiss");
    if (ritual) {
        tags.push_back("ritual");
    } else if (hasFlag(frame.flags, "subjectBlink") && frame.mainEyesOpen < 0.40) {
        tags.push_back("eyesClosed");
    } else if (frame.faceCount && 0.28 <= frame.mainEyesOpen && frame.mainEyesOpen < 0.55) {
        tags.push_back("eyesPartial");
    } else if (frame.faceCount && frame.mainEyesOpen >= 0.55) {
        tags.push_back("eyesOpen");
    }
    if (hasFlag(cues, "MAKEUP") || hasFlag(kw, "MAKEUP")) tags.push_back("makeup");
    if (hasFlag(cues, "DANCING") || hasFlag(kw, "DANCING")) tags.push_back("dancing");
    if (hasFlag(frame.flags, "walkIn") || hasFlag(kw, "Walk-In")) tags.push_back("walkIn");
    if (hasFlag(frame.flags, "lookingAway")) tags.push_back("lookingAway");
    if (hasFlag(frame.flags, "missedFocus") || hasFlag(kw, "Out of Focus")) tags.push_back("outOfFocus");
    if (frame.situation == "candid") tags.push_back("candid");
    if (hasFlag(frame.flags, "dimVsNeighbors")) tags.push_back("dimVsNeighbors");
    if (hasFlag(frame.flags, "tooDark")) tags.push_back("tooDark");
    if (hasFlag(frame.flags, "tooBright")) tags.push_back("tooBright");
    if (frame.vipClosedCount > 0) tags.push_back("vipBlink");
    if (frame.faceCount == 1) {
        tags.push_back("oneFace");
    } else if (frame.faceCount == 2) {
        tags.push_back("twoFaces");
    } else if (frame.faceCount >= 3) {
        tags.push_back("groupFaces");
    }
    if ((frame.burstSize ? frame.burstSize : 1) > 1 && !frame.isBurstWinner) tags.push_back("twins");
    frame.aiTags = unique(tags);
    return frame.aiTags;
}

void markWalkIns(std::vector<FrameRecord *> &frames) {
    if (frames.size() < 2) {
        for (FrameRecord *f : frames) f->walkInScore = 0.0;
        return;
    }
    const auto slots = stableFaceSlots(frames);
    int base = 0;
    bool any = false;
    for (const FrameRecord *f : frames)
        if (f->faceCount) {
            base = any ? std::min(base, f->faceCount) : f->faceCount;
            any = true;
        }
    for (FrameRecord *f : frames) {
        const double score = walkInScore(*f, slots, base);
        f->walkInScore = score;
        if (score >= 0.40) addFlag(f->flags, "walkIn");
    }
}

}  // namespace fpk::cull
