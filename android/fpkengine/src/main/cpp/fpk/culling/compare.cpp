#include "compare.h"

#include <algorithm>
#include <cmath>

#include "focus.h"
#include "gates.h"
#include "identity.h"
#include "lids.h"
#include "people.h"
#include "situation.h"

namespace fpk::cull {

namespace {

const std::string FLAWED_KEEPER_NOTE = "Every take of this moment is flawed; kept the best one";
const std::string ONLY_TAKE_KEPT_NOTE = "Only photo of this moment, kept with eyes closed.";
const std::string EYES_CLOSED = "eyes closed";

double orElse(double value, double fallback) { return value != 0.0 ? value : fallback; }
bool glasses(const FrameRecord &f) { return hasFlag(f.flags, "coolingGlasses") || f.coolingGlasses; }

bool mainEyesOpen(const FrameRecord &f) { return f.mainEyesOpen >= OPEN_ABS && !hasFlag(f.flags, "subjectBlink"); }

double focusReading(const FrameRecord &f) {
    if (f.subjectSharpRaw > 0.0) return rankSharp(f.subjectSharpRaw);
    return f.subjectSharp;
}

bool subjectClosed(const FrameRecord &f, bool ignoreGuest) {
    if (f.faceCount <= 0) return false;
    const bool guest = ignoreGuest && mainEyesOpen(f);
    return f.basicStatus == "rejectBlink" || hasFlag(f.flags, "subjectBlink") || f.vipClosedCount > 0 ||
           (!guest && f.closedPrimaryCount > 0) || f.mainEyesOpen < 0.45 || orElse(f.eyesOpenWeighted, 1.0) < 0.45;
}

bool technicallyClean(const FrameRecord &f, bool moment) {
    if (f.hardDead || f.decodeFailed) return false;
    if (f.basicStatus == "rejectBlur" || f.basicStatus == "rejectDecode" || f.basicStatus == "rejectBlink") return false;
    if (f.faceCount && f.subjectSharp < 0.40) return false;
    if (isRitual(f) || glasses(f)) return f.subjectSharp >= 0.40 || !f.faceCount;
    if (f.faceCount <= 0) return f.subjectSharp >= 0.45;
    const bool guestOnly = moment && mainEyesOpen(f);
    return !(hasFlag(f.flags, "subjectBlink") || (!guestOnly && f.closedPrimaryCount > 0) ||
             (!guestOnly && f.standingClosedCount > 0) || f.vipClosedCount > 0 || f.mainEyesOpen < 0.48 ||
             orElse(f.eyesOpenWeighted, 1.0) < 0.48);
}

std::string axisLabel(const std::string &axis) {
    static const std::map<std::string, std::string> labels = {
        {"mainEyes", "main eyes more open"},   {"mainGaze", "main more on the lens"},
        {"standingEyes", "standing eyes cleaner"}, {"groupEyes", "more faces open"},
        {"sharp", "sharper on the subject"},   {"expression", "happier expression"},
        {"compose", "stronger frame"},         {"color", "richer color"}};
    auto it = labels.find(axis);
    return it == labels.end() ? axis : it->second;
}

double axisFor(const FrameRecord &f, const std::string &axis, const ShootProfile *profile) {
    if (axis == "sharp" && profile != nullptr) return effectiveSubjectSharp(f, *profile);
    return axisValue(f, axis);
}

// An ordered dict of axis weights.
struct Weights {
    std::vector<std::pair<std::string, double>> items;
    double *find(const std::string &k) {
        for (auto &[name, w] : items)
            if (name == k) return &w;
        return nullptr;
    }
    double get(const std::string &k, double fallback) {
        double *w = find(k);
        return w ? *w : fallback;
    }
    void set(const std::string &k, double v) {
        if (double *w = find(k)) {
            *w = v;
        } else {
            items.push_back({k, v});
        }
    }
    double pop(const std::string &k) {
        for (auto it = items.begin(); it != items.end(); ++it)
            if (it->first == k) {
                const double v = it->second;
                items.erase(it);
                return v;
            }
        return 0.0;
    }
};

std::pair<double, std::vector<std::string>> pairVote(const FrameRecord &left, const FrameRecord &right,
                                                    const std::string &situation, const CullMetrics *metrics) {
    auto base = SITUATION_WEIGHTS.find(situation);
    if (base == SITUATION_WEIGHTS.end()) base = SITUATION_WEIGHTS.find("candid");
    Weights weights{base->second};
    std::optional<ShootProfile> profile;
    if (metrics != nullptr) profile = metrics->profile();
    const ShootProfile *pp = profile ? &*profile : nullptr;
    if (profile && !profile->gazeMatters) {
        if (weights.find("mainGaze")) {
            const double gazeW = weights.pop("mainGaze");
            weights.set("expression", weights.get("expression", 0.16) + gazeW * 0.60);
            weights.set("sharp", weights.get("sharp", 0.18) + gazeW * 0.40);
        }
    } else if (profile && isMomentFamily(profile->family) && situation == "formalGroup") {
        weights.set("expression", std::max(weights.get("expression", 0.0), 0.18));
        if (weights.find("mainGaze")) weights.set("mainGaze", std::min(*weights.find("mainGaze"), 0.06));
    }
    const bool moment = profile && isMomentFamily(profile->family);
    const bool bothMainOpen = mainEyesOpen(left) && mainEyesOpen(right);
    const double sharpGap = std::fabs(focusReading(left) - focusReading(right));
    const bool sharperMoment = moment && bothMainOpen && sharpGap >= 0.12;
    if (sharperMoment && weights.find("standingEyes"))
        weights.set("standingEyes", std::min(*weights.find("standingEyes"), 0.04));

    double total = 0.0;
    std::vector<std::string> reasons;
    auto front = [&](const std::string &r) { reasons.insert(reasons.begin(), r); };
    for (const auto &[axis, weight] : weights.items) {
        const double gap = axisFor(left, axis, pp) - axisFor(right, axis, pp);
        if (std::fabs(gap) < 0.035) continue;
        total += weight * gap;
        if (std::fabs(gap) >= 0.07) reasons.push_back(axisLabel(axis));
    }
    const bool closedEyesOk = (profile && (profile->closedEyesOk || profile->eyeWeight <= 0.0)) || situation == "ritual" ||
                              isRitual(left) || isRitual(right) || (left.joyfulMoment && right.joyfulMoment);
    if (!closedEyesOk) {
        const bool lb = subjectClosed(left, sharperMoment) && !glasses(left);
        const bool rb = subjectClosed(right, sharperMoment) && !glasses(right);
        if (lb != rb) {
            total += rb ? 0.55 : -0.55;
            front("main eyes open");
        }
        if (!sharperMoment) {
            if (left.standingClosedCount < right.standingClosedCount) {
                total += 0.22;
                front("fewer standing blinks");
            } else if (right.standingClosedCount < left.standingClosedCount) {
                total -= 0.22;
                front("fewer standing blinks");
            }
        }
    }
    const bool gazeMatters = (!profile || profile->gazeMatters) && situation != "ritual" && situation != "candid" &&
                             situation != "action";
    if (gazeMatters && (situation == "portrait" || situation == "formalGroup")) {
        const bool lAway = hasFlag(left.flags, "lookingAway") || left.mainLooking < 0.48;
        const bool rAway = hasFlag(right.flags, "lookingAway") || right.mainLooking < 0.48;
        if (lAway != rAway) {
            total += rAway ? 0.38 : -0.38;
            front("main looking at camera");
        } else if (std::fabs(left.mainLooking - right.mainLooking) >= 0.12) {
            total += left.mainLooking > right.mainLooking ? 0.16 : -0.16;
            front("main more on the lens");
        }
        if (std::fabs(left.gazeDrop - right.gazeDrop) >= 0.14) {
            total += left.gazeDrop < right.gazeDrop ? 0.30 : -0.30;
            front("same face more toward the lens");
        }
    }
    if (situation == "action" || situation == "formalGroup" || situation == "candid") {
        const double lm = 0.60 * orElse(left.composeScore, 0.55) + 0.40 * left.groupEyesOpenRate;
        const double rm = 0.60 * orElse(right.composeScore, 0.55) + 0.40 * right.groupEyesOpenRate;
        const double mg = lm - rm;
        if (std::fabs(mg) >= 0.08) {
            total += 0.18 * mg;
            front("stronger moment");
        }
    }
    const double walkGap = right.walkInScore - left.walkInScore;
    if (std::fabs(walkGap) >= 0.14) {
        total += 0.55 * walkGap;
        front("no one walking through");
    }
    if (technicallyClean(left, moment) && technicallyClean(right, moment)) {
        const double gap = emotionScore(left) - emotionScore(right);
        const double lead = moment ? 0.08 : 0.10;
        if (std::fabs(gap) >= lead) {
            total += 0.82 * gap;
            front("happier expression");
        }
    }
    if (sharperMoment) {
        total += 0.45 * (focusReading(left) - focusReading(right));
        front("sharper on the subject");
    }
    return {total, reasons};
}

const FaceCard *mainCard(const FrameRecord &f) {
    for (const FaceCard &c : f.faceCards)
        if (c.isMain) return &c;
    return nullptr;
}

double mainLid(const FrameRecord &f) {
    const FaceCard *c = mainCard(f);
    if (c != nullptr && c->lidOpen) return *c->lidOpen;
    return f.mainEyesOpen;
}

bool blinkCalled(const FrameRecord &f, const Knobs &k) {
    const bool called = f.basicStatus == "rejectBlink" || hasFlag(f.flags, "subjectBlink") ||
                        hasFlag(f.aiTags, "eyesClosed") || hasFlag(f.keywords, "Closed Eyes");
    return called && mainLid(f) < k["blinkLidBelow"];
}

bool excusedLidsShut(const FrameRecord &f, const Knobs &k) {
    const FaceCard *c = mainCard(f);
    return c != nullptr && c->eyesExcused && mainLid(f) < k["excusedLidBelow"];
}

bool unreadable(const FrameRecord &f) { return f.hardDead || f.decodeFailed || f.basicStatus == "rejectDecode"; }

std::string flawOf(const FrameRecord &f) {
    if (f.bucket == "closedEyes") return EYES_CLOSED;
    if (f.bucket != "blurry") return "";
    if ((f.basicStatus == "rejectBlur" || f.basicStatus == "rejectBlink") && !f.basicReason.empty()) return f.basicReason;
    return "soft on the subject";
}

bool usable(const FrameRecord &f) {
    if (f.hardDead) return false;
    if ((f.basicStatus.empty() ? "pass" : f.basicStatus) != "pass") return false;
    const bool g = glasses(f);
    if (hasFlag(f.flags, "subjectBlink") && !g) return false;
    if (f.vipClosedCount > 0 && !g) return false;
    if (f.closedPrimaryCount > 0 && !g) return false;
    return true;
}

bool fixesVipDefect(const FrameRecord &current, const FrameRecord &candidate, const std::set<std::string> &vipIds) {
    if (!usable(candidate)) return false;
    const int cc = std::get<0>(vipEyeStats(current, vipIds));
    const int nc = std::get<0>(vipEyeStats(candidate, vipIds));
    if (cc > nc) return true;
    if (nc > cc) return false;
    return isDisturbed(current) && !isDisturbed(candidate) && candidate.starRating >= current.starRating - 1;
}

}  // namespace

FrameRecord *pickBest(const std::vector<FrameRecord *> &frames, const CullMetrics *metrics) {
    std::vector<FrameRecord *> alive;
    for (FrameRecord *f : basicSurvivors(frames))
        if (!hardReject(*f, nullptr)) alive.push_back(f);
    if (alive.empty()) alive = basicSurvivors(frames);
    markWalkIns(alive);
    std::string situation = classifyStack(alive);
    std::optional<ShootProfile> profile;
    if (metrics != nullptr) profile = metrics->profile();
    if (profile && profile->family == "ritual" && profile->closedEyesOk) situation = "ritual";
    for (FrameRecord *f : frames)
        if (f->situation.empty()) f->situation = classifyFrame(*f);
    if (alive.size() == 1) {
        alive[0]->compareVotes = 0.0;
        alive[0]->compareReason = situation + " \xe2\x80\x94 only usable frame";
        return alive[0];
    }
    std::map<const FrameRecord *, double> votes;
    std::map<const FrameRecord *, std::vector<std::string>> why;
    for (FrameRecord *f : alive) {
        votes[f] = 0.0;
        why[f] = {};
    }
    for (size_t i = 0; i < alive.size(); ++i)
        for (size_t j = i + 1; j < alive.size(); ++j) {
            auto [delta, reasons] = pairVote(*alive[i], *alive[j], situation, metrics);
            FrameRecord *gets = delta > 0.03 ? alive[i] : (delta < -0.03 ? alive[j] : nullptr);
            if (gets == nullptr) continue;
            votes[gets] += 1.0 + std::min(0.8, std::fabs(delta));
            for (size_t r = 0; r < reasons.size() && r < 2; ++r) why[gets].push_back(reasons[r]);
        }
    for (FrameRecord *f : alive) f->compareVotes = votes[f];
    // rank_key: (votes, burst_winner_key) — or, when gaze does not matter, a shorter key.
    auto less = [&](const FrameRecord *a, const FrameRecord *b) {
        const auto ka = burstWinnerKey(*a), kb = burstWinnerKey(*b);
        if (profile && !profile->gazeMatters) {
            const auto ra = std::make_tuple(votes[a], std::get<0>(ka), std::get<1>(ka), std::get<2>(ka), std::get<3>(ka),
                                            axisValue(*a, "expression"), std::get<7>(ka), std::get<8>(ka));
            const auto rb = std::make_tuple(votes[b], std::get<0>(kb), std::get<1>(kb), std::get<2>(kb), std::get<3>(kb),
                                            axisValue(*b, "expression"), std::get<7>(kb), std::get<8>(kb));
            return ra < rb;
        }
        return std::make_tuple(votes[a], ka) < std::make_tuple(votes[b], kb);
    };
    FrameRecord *winner = alive[0];
    for (FrameRecord *f : alive)
        if (less(winner, f)) winner = f;
    FrameRecord *runnerUp = nullptr;
    for (FrameRecord *f : alive) {
        if (f == winner) continue;
        if (runnerUp == nullptr || less(runnerUp, f)) runnerUp = f;
    }
    // personal_prefers needs learned rank weights; the phone has none, so lean is 0.
    const double lean = 0.0;
    winner->crownMargin = (votes[winner] - votes[runnerUp]) / std::max(1.0, static_cast<double>(alive.size()) - 1.0);
    winner->crownConfident = winner->crownMargin >= CROWN_MARGIN_MIN || lean != 0;
    std::vector<std::string> notes;
    const auto &w = why[winner];
    for (size_t i = 0; i < w.size() && i < 3; ++i)
        if (!hasFlag(notes, w[i])) notes.push_back(w[i]);
    std::string joined;
    for (size_t i = 0; i < notes.size(); ++i) joined += (i ? ", " : "") + notes[i];
    winner->compareReason = situation + " \xe2\x80\x94 " + (notes.empty() ? "strongest overall in this moment" : joined);
    return winner;
}

bool vipEyesClosed(const FrameRecord &f, double closedBelow, double moderate) {
    const int count = f.vipClosedCount;
    if (!f.vipFaceCount) return count > 0;
    const double lowest = f.vipEyesMin;
    if (closedBelow < moderate) return count > 0 && lowest < closedBelow;
    if (closedBelow > moderate) return count > 0 || lowest < closedBelow;
    return count > 0;
}

void assignCullBuckets(std::vector<Stack> &stacks, const CullMetrics *metrics) {
    const CullMetrics &settings = metrics ? *metrics : defaultMetrics();
    const ShootProfile profile = settings.profile();
    const Knobs knobs = blinkKnobs(&settings);
    const double closedBelow = knobs["closedBelow"], repeatedBelow = knobs["repeatedBelow"];
    for (Stack &stack : stacks) {
        auto &frames = stack.frames;
        const bool bunch = frames.size() > 1;
        FrameRecord *winner = frames[0];
        for (FrameRecord *f : frames)
            if (f->isBurstWinner) {
                winner = f;
                break;
            }
        for (FrameRecord *fp : frames) {
            FrameRecord &frame = *fp;
            if (frame.analysisFailed) {
                frame.bucket = "maybe";
                continue;
            }
            const bool ritual = isRitual(frame);
            const bool eyesCount = settings.detectEyes && !profile.closedEyesOk && !glasses(frame);
            const bool repeated = frame.importantPerson || frame.personAppearances >= 2 || !frame.personId.empty();
            const double mainEyes = frame.mainEyesOpen, eyesWeighted = frame.eyesOpenWeighted;
            const bool closedEyes =
                eyesCount && !ritual && frame.faceCount > 0 &&
                (blinkCalled(frame, knobs) || vipEyesClosed(frame, closedBelow) || mainEyes < closedBelow ||
                 eyesWeighted < closedBelow || (repeated && mainEyes < repeatedBelow) || excusedLidsShut(frame, knobs) ||
                 (knobs.flag("standingGroup") && countedClosed(frame) > 0));
            if (frame.basicStatus == "rejectBlur" || frame.basicStatus == "rejectDecode" || frame.hardDead ||
                hardReject(frame, &settings)) {
                frame.bucket = "blurry";
            } else if (closedEyes) {
                frame.bucket = "closedEyes";
                const bool mainClosed = mainEyes < closedBelow || eyesWeighted < closedBelow ||
                                        vipEyesClosed(frame, closedBelow) || (repeated && mainEyes < repeatedBelow);
                if (mainClosed) frame.starRating = std::min(frame.starRating ? frame.starRating : 1, 2);
                frame.cullRole = "Review";
            } else if (frame.basicStatus == "rejectExposure") {
                frame.bucket = "maybe";
            } else if (fp == winner) {
                const bool cleanGood = frame.basicStatus == "pass" && !frame.hardDead && !hardReject(frame, &settings) && !closedEyes;
                if (bunch) {
                    if (cleanGood && frame.cullRole == "Best") {
                        if (settings.detectHighlights) {
                            frame.bucket = "highlight";
                            frame.starRating = 5;
                        } else {
                            frame.bucket = "selected";
                            frame.starRating = std::max(4, frame.starRating);
                        }
                    } else if (cleanGood && frame.starRating >= 4) {
                        frame.bucket = "selected";
                    } else {
                        frame.bucket = "maybe";
                    }
                } else if (settings.detectHighlights && frame.starRating >= 5 && cleanGood &&
                           orElse(frame.mainEyesOpen, 1.0) >= 0.50) {
                    frame.bucket = "highlight";
                } else if (frame.starRating >= 4 && cleanGood) {
                    frame.bucket = "selected";
                } else {
                    frame.bucket = "maybe";
                }
            } else if (stack.stackKind == "bracket") {
                frame.bucket = frame.starRating >= 4 ? "selected" : "maybe";
            } else if (bunch) {
                frame.bucket = "duplicate";
            } else {
                frame.bucket = "maybe";
            }
        }
        const std::string flaw = flawOf(*winner);
        winner->onlyTakeKept = false;
        if (bunch) {
            bool kept = false;
            for (FrameRecord *f : frames) kept = kept || f->bucket == "highlight" || f->bucket == "selected";
            if (!kept && !unreadable(*winner)) {
                winner->bucket = "selected";
                if (!flaw.empty() && winner->reason.rfind(FLAWED_KEEPER_NOTE, 0) != 0) {
                    std::string r = FLAWED_KEEPER_NOTE + " (" + flaw + "). " + winner->reason;
                    while (!r.empty() && std::isspace(static_cast<unsigned char>(r.back()))) r.pop_back();
                    winner->reason = r;
                }
            }
        } else if (!flaw.empty() && !hardReject(*winner, &settings)) {
            if (flaw == EYES_CLOSED && winner->faceCount > 0) {
                winner->bucket = "selected";
                winner->onlyTakeKept = true;
                winner->reason = ONLY_TAKE_KEPT_NOTE;
            } else {
                winner->bucket = "maybe";
                winner->reason = "Only take of this moment, kept for review (" + flaw + ").";
            }
        }
    }
}

void assignKeepRanks(std::vector<Stack> &stacks) {
    for (Stack &s : stacks)
        for (FrameRecord *f : s.frames) f->keepRank = 0;
    std::vector<FrameRecord *> bests, reviews;
    for (Stack &s : stacks)
        for (FrameRecord *f : s.frames) {
            if (f->isBurstWinner && f->cullRole == "Best") bests.push_back(f);
            if (f->isBurstWinner && f->cullRole == "Review") reviews.push_back(f);
        }
    auto greater = [](const FrameRecord *a, const FrameRecord *b) {
        return std::make_tuple(a->qualityScore, a->compareVotes, a->momentQuality) >
               std::make_tuple(b->qualityScore, b->compareVotes, b->momentQuality);
    };
    std::stable_sort(bests.begin(), bests.end(), greater);
    std::stable_sort(reviews.begin(), reviews.end(), greater);
    for (size_t i = 0; i < bests.size(); ++i) bests[i]->keepRank = static_cast<int>(i + 1);
    for (size_t i = 0; i < reviews.size(); ++i) reviews[i]->keepRank = static_cast<int>(bests.size() + i + 1);
    for (Stack &s : stacks)
        for (FrameRecord *f : s.frames)
            if (f->keepRank == 0 && f->isBurstWinner) f->keepRank = 10000;
}

std::vector<std::pair<std::string, std::vector<std::string>>> cullGroups(const std::vector<Stack> &stacks) {
    std::vector<std::pair<std::string, std::vector<std::string>>> groups = {
        {"highlight", {}}, {"selected", {}}, {"maybe", {}}, {"duplicate", {}}, {"blurry", {}}, {"closedEyes", {}}};
    for (const Stack &s : stacks)
        for (const FrameRecord *f : s.frames) {
            const std::string bucket = f->bucket.empty() ? "maybe" : f->bucket;
            auto it = std::find_if(groups.begin(), groups.end(), [&](const auto &g) { return g.first == bucket; });
            if (it == groups.end()) {
                groups.push_back({bucket, {}});
                it = groups.end() - 1;
            }
            it->second.push_back(f->fileName);
        }
    return groups;
}

size_t pickWinnerIndex(const std::vector<FrameRecord *> &frames, const std::string &stackKind, const CullMetrics *metrics) {
    if (stackKind == "bracket") {
        size_t best = 0;
        auto key = [&](size_t i) {
            return std::make_pair(std::fabs(frames[i]->exposureBias ? *frames[i]->exposureBias : 99.0), i);
        };
        for (size_t i = 1; i < frames.size(); ++i)
            if (key(i) < key(best)) best = i;
        return best;
    }
    FrameRecord *axisWinner = pickBest(frames, metrics);
    std::set<std::string> vipIds;
    for (const FrameRecord *f : frames)
        if (f->importantPerson && !f->personId.empty()) vipIds.insert(f->personId);
    size_t bestIndex = 0;
    for (size_t i = 1; i < frames.size(); ++i)
        if (burstRank(*frames[i], vipIds) > burstRank(*frames[bestIndex], vipIds)) bestIndex = i;
    FrameRecord *rankWinner = frames[bestIndex];
    const size_t axisIndex = static_cast<size_t>(std::find(frames.begin(), frames.end(), axisWinner) - frames.begin());
    if (rankWinner == axisWinner) return bestIndex;
    const auto rk = burstRank(*rankWinner, vipIds), ak = burstRank(*axisWinner, vipIds);
    const bool moment = metrics != nullptr && isMomentFamily(metrics->profile().family) &&
                        axisWinner->mainEyesOpen >= OPEN_ABS && !hasFlag(axisWinner->flags, "subjectBlink");
    if (moment) {
        if (std::make_pair(std::get<0>(rk), std::get<4>(rk)) > std::make_pair(std::get<0>(ak), std::get<4>(ak))) return bestIndex;
        return axisIndex;
    }
    if (std::make_tuple(std::get<0>(rk), std::get<1>(rk), std::get<4>(rk)) >
        std::make_tuple(std::get<0>(ak), std::get<1>(ak), std::get<4>(ak)))
        return bestIndex;
    return axisIndex;
}

void applyStackRoles(std::vector<Stack> &stacks, const CullMetrics *metrics) {
    for (Stack &stack : stacks) {
        prepareGroupComparison(stack.frames, metrics);
        const std::string kind = stack.stackKind;
        const size_t wi = pickWinnerIndex(stack.frames, kind, metrics);
        FrameRecord &winner = *stack.frames[wi];
        for (size_t i = 0; i < stack.frames.size(); ++i) {
            FrameRecord &f = *stack.frames[i];
            f.burstId = stack.burstId;
            f.burstIndex = static_cast<int>(i);
            f.burstSize = static_cast<int>(stack.frames.size());
            f.stackKind = kind;
            f.isBurstWinner = i == wi;
            f.axes["burstPeak"] = (kind == "bracket" || kind == "panorama" || f.isBurstWinner) ? 1.0 : 0.4;
        }
        if (kind != "bracket" && kind != "panorama" && stack.frames.size() > 1) {
            std::vector<std::string> keep;
            if (winner.standingClosedCount == 0 && winner.mainEyesOpen >= OPEN_ABS) {
                keep.push_back("eyes open");
            } else if (winner.standingClosedCount) {
                keep.push_back("fewest standing blinks");
            }
            if (winner.mainLooking >= 0.62) {
                keep.push_back("main facing camera");
            } else if (winner.situation != "ritual") {
                keep.push_back("main looking away");
            }
            if (!winner.compareReason.empty()) keep.push_back(winner.compareReason);
            std::string joined;
            for (size_t i = 0; i < keep.size(); ++i) joined += (i ? ", " : "") + keep[i];
            winner.reason = "Best of this moment \xe2\x80\x94 " + (joined.empty() ? "fewest subject defects" : joined) + ".";
        }
    }
}

std::string roleFromStars(int stars) {
    if (stars <= 1) return "Rejected";
    if (stars >= 5) return "Best";
    return "Review";
}

void settleBurstWinners(std::vector<Stack> &stacks, const std::set<std::string> &vipIds) {
    for (Stack &stack : stacks) {
        auto &frames = stack.frames;
        if (frames.empty()) continue;
        std::vector<FrameRecord *> ranked = frames;
        std::stable_sort(ranked.begin(), ranked.end(), [&](const FrameRecord *a, const FrameRecord *b) {
            return burstRank(*a, vipIds) > burstRank(*b, vipIds);
        });
        std::vector<FrameRecord *> usableRanked;
        for (FrameRecord *f : ranked)
            if (usable(*f)) usableRanked.push_back(f);
        FrameRecord *current = nullptr;
        for (FrameRecord *f : frames)
            if (f->isBurstWinner) {
                current = f;
                break;
            }
        FrameRecord *winner;
        if (current == nullptr || !usable(*current)) {
            winner = usableRanked.empty() ? ranked[0] : usableRanked[0];
        } else {
            winner = current;
            for (FrameRecord *candidate : (usableRanked.empty() ? ranked : usableRanked)) {
                if (candidate == current) break;
                if (fixesVipDefect(*current, *candidate, vipIds)) {
                    winner = candidate;
                    break;
                }
            }
        }
        const std::string &kind = stack.stackKind;
        for (FrameRecord *f : frames) {
            f->isBurstWinner = f == winner;
            f->axes["burstPeak"] = (kind == "bracket" || kind == "panorama" || f->isBurstWinner) ? 1.0 : 0.4;
        }
        if (kind == "bracket" || kind == "panorama" || frames.size() <= 1) continue;
        for (FrameRecord *f : frames) {
            if (f == winner) continue;
            if (f->starRating >= 3 && f->starRating >= winner->starRating) {
                f->starRating = std::max(1, winner->starRating - 1);
                f->cullRole = roleFromStars(f->starRating);
            }
        }
    }
}

}  // namespace fpk::cull
