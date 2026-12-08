#include "cull.h"

#include "json_util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "measure.h"

namespace fpk::cull {

namespace {

constexpr double BLINK_LINE = 0.28;
constexpr double CLOSED_BELOW = 0.45;
constexpr double REVIEW_STRONG = 70.0;
constexpr double REVIEW_FAIR = 48.0;

// Desktop metrics.py focus + a shorter burst window. judgeSession is called under one lock.
struct Knobs {
    double lapReject = 6.0;
    double sharpReject = 0.16;
    double softReject = 0.16;
    double poseGap = 4.2;
};
Knobs knobs;

void applyStrictness(const std::string &level) {
    if (level == "strict") knobs = {10.0, 0.28, 0.32, 8.0};
    else if (level == "lenient") knobs = {4.0, 0.08, 0.10, 3.0};
    else knobs = {6.0, 0.16, 0.16, 4.2};
}

enum class Clock { None, Captured, Mtime };

struct Shot {
    std::string id;
    std::string fileName;
    std::string camera;
    std::string userRole;
    std::string userBucket;
    int userStar = 0;
    Clock clock = Clock::None;
    double stamp = 0;
    uint64_t ahash = 0;
    uint64_t dhash = 0;
    bool hasFocal = false;
    double focal = 0;
    bool hasExposure = false;
    double exposureBias = 0;
    double laplacian = 0;
    double lumaMean = 0;
    double lumaStd = 0;
    int faceCount = 0;
    double eyes = 0.7;
    double mainEyes = 0.7;
    double looking = 0.7;
    double mouth = 0.7;
    double sharp = 0.7;
    double groupEyes = 1;
    int closedPrimary = 0;
    int standingClosed = 0;
    bool decodeFailed = false;
    bool analysisFailed = false;
    std::vector<std::string> flags;

    std::string basic = "pass";
    std::string basicReason;
    bool hard = false;
    double quality = 0;
    double judgeScore = 0;
    int stars = 3;
    std::string role = "Review";
    std::string bucket = "maybe";
    std::string reason;
    bool winner = false;
    int burstSize = 1;
    int burstIndex = 0;
    std::string burstId;
    std::string stackKind = "single";
    int keepRank = 0;
};

bool flagged(const Shot &shot, const char *name) {
    return std::find(shot.flags.begin(), shot.flags.end(), name) != shot.flags.end();
}

uint64_t parseU64(const std::string &text) {
    if (text.empty()) return 0;
    return std::strtoull(text.c_str(), nullptr, 10);
}

bool parseI64(const std::string &text, long long &out) {
    if (text.empty()) return false;
    char *end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') return false;
    out = value;
    return true;
}

std::string joinFlags(const std::vector<std::string> &flags) {
    std::ostringstream out;
    for (size_t i = 0; i < flags.size(); ++i) out << (i ? ", " : "") << flags[i];
    return out.str();
}

void classifyBasic(Shot &shot) {
    if (shot.decodeFailed || flagged(shot, "decodeFail")) {
        shot.basic = "rejectDecode";
        shot.basicReason = "unreadable or crushed file";
        return;
    }
    const bool measured = shot.faceCount > 0 || shot.sharp > 0;
    const bool crisp = measured && shot.sharp >= 0.70;
    bool blur = false;
    if (flagged(shot, "motionBlur") && !crisp) blur = true;
    if (flagged(shot, "missedFocus") && shot.laplacian < knobs.lapReject) blur = true;
    if (shot.laplacian < knobs.lapReject && shot.lumaStd > 10 && !(measured && shot.sharp >= knobs.sharpReject)) blur = true;
    if (shot.faceCount && flagged(shot, "softSubject") && shot.sharp < knobs.softReject) blur = true;
    if (shot.sharp < knobs.sharpReject && flagged(shot, "lookingAway")) blur = true;
    if (blur) {
        shot.basic = "rejectBlur";
        shot.basicReason = flagged(shot, "motionBlur") ? "motion blur" : "missed focus";
        return;
    }
    if (shot.lumaMean < 18 && shot.lumaStd < 16) {
        shot.basic = "rejectExposure";
        shot.basicReason = "too dark to use";
        return;
    }
    if (shot.lumaMean > 242 || (flagged(shot, "tooBright") && shot.lumaMean > 220)) {
        shot.basic = "rejectExposure";
        shot.basicReason = "blown exposure";
        return;
    }
    if (shot.mainEyes < 0.48 && flagged(shot, "subjectBlink")) {
        shot.basic = "rejectBlink";
        shot.basicReason = "accidental blink";
        return;
    }
    if (shot.standingClosed >= 1 && shot.faceCount >= 3 && !(shot.mainEyes >= 0.48 && !flagged(shot, "subjectBlink"))) {
        shot.basic = "rejectBlink";
        shot.basicReason = "accidental blink";
        return;
    }
    shot.basic = "pass";
    shot.basicReason = "cleared technical gates";
}

void markHard(Shot &shot) {
    shot.hard = shot.decodeFailed || shot.basic == "rejectDecode" ||
                (shot.laplacian < knobs.lapReject && shot.sharp < knobs.sharpReject) ||
                (flagged(shot, "missedFocus") && shot.sharp < knobs.softReject) ||
                (shot.sharp < 0.10 && shot.looking < 0.40 && flagged(shot, "lookingAway"));
}

bool usable(const Shot &shot) {
    if (shot.decodeFailed || shot.basic != "pass") return false;
    if (flagged(shot, "subjectBlink")) return false;
    if (shot.closedPrimary > 0) return false;
    return true;
}

double rankValue(const std::vector<double> &values, size_t index) {
    if (values.empty()) return 0.5;
    const double lo = *std::min_element(values.begin(), values.end());
    const double hi = *std::max_element(values.begin(), values.end());
    if (hi - lo < 1e-9) return 0.5;
    return (values[index] - lo) / (hi - lo);
}

bool samePicture(const Shot &left, const Shot &right, double gap) {
    if (fpk::img::hashesMatch(left.ahash, left.dhash, right.ahash, right.dhash)) return true;
    return gap <= 4.2 && fpk::img::sceneSimilar(left.ahash, left.dhash, right.ahash, right.dhash);
}

double adaptiveGap(const std::vector<double> &recent) {
    if (recent.size() < 3) return knobs.poseGap;
    std::vector<double> ordered = recent;
    std::sort(ordered.begin(), ordered.end());
    const double median = ordered[ordered.size() / 2];
    return std::min(8.0, std::max(3.0, median * 2.5));
}

Shot readShot(const Json &node) {
    Shot shot;
    shot.id = node.str("id");
    shot.fileName = node.str("fileName");
    shot.camera = node.str("camera");
    shot.userRole = node.str("userRole");
    shot.userBucket = node.str("userBucket");
    shot.userStar = node.hasNumber("userStar") ? static_cast<int>(node.number("userStar", 0)) : 0;
    long long micros = 0;
    if (parseI64(node.str("capturedAtMicros"), micros)) {
        shot.clock = Clock::Captured;
        shot.stamp = static_cast<double>(micros) / 1e6;
    } else if (node.hasNumber("mtimeSec") && node.number("mtimeSec", 0) > 0) {
        shot.clock = Clock::Mtime;
        shot.stamp = node.number("mtimeSec", 0);
    }
    shot.ahash = parseU64(node.str("ahash"));
    shot.dhash = parseU64(node.str("dhash"));
    shot.hasFocal = node.hasNumber("focalLength");
    shot.focal = node.number("focalLength", 0);
    shot.hasExposure = node.hasNumber("exposureBias");
    shot.exposureBias = node.number("exposureBias", 0);
    shot.laplacian = node.number("laplacian", 0);
    shot.lumaMean = node.number("lumaMean", 0);
    shot.lumaStd = node.number("lumaStd", 0);
    shot.faceCount = static_cast<int>(node.number("faceCount", 0));
    shot.eyes = node.number("eyesOpenWeighted", 0.7);
    shot.mainEyes = node.number("mainEyesOpen", shot.eyes);
    shot.looking = node.number("lookingStraight", 0.7);
    shot.mouth = node.number("mouthClosed", 0.7);
    shot.sharp = node.number("subjectSharp", 0.7);
    shot.groupEyes = node.number("groupEyesOpenRate", 1);
    shot.closedPrimary = static_cast<int>(node.number("closedPrimaryCount", 0));
    shot.standingClosed = static_cast<int>(node.number("standingClosedCount", 0));
    shot.decodeFailed = node.boolean("decodeFailed", false);
    shot.analysisFailed = node.boolean("analysisFailed", false);
    shot.flags = node.strings("flags");
    return shot;
}

bool canBeBest(const Shot &shot) {
    if (shot.analysisFailed || shot.basic != "pass" || shot.hard) return false;
    if (shot.faceCount > 0) {
        if (flagged(shot, "subjectBlink") || shot.basic == "rejectBlink") return false;
        if (shot.closedPrimary > 0) return false;
        if (shot.mainEyes < CLOSED_BELOW || shot.eyes < CLOSED_BELOW) return false;
        if (shot.mainEyes < 0.50) return false;
    }
    return true;
}

int reviewStar(const Shot &shot) {
    int star = 2;
    if (shot.quality >= REVIEW_STRONG) star = 4;
    else if (shot.quality >= REVIEW_FAIR) star = 3;
    if (shot.basic != "pass") star = std::min(star, shot.basic == "rejectBlur" ? 2 : 3);
    if (flagged(shot, "subjectBlink") || shot.mainEyes < BLINK_LINE) star = std::min(star, 2);
    return std::max(2, std::min(4, star));
}

void applyUserRole(Shot &shot) {
    if (shot.userStar >= 1 && shot.userStar <= 5) {
        shot.stars = shot.userStar;
        if (shot.userStar >= 5) {
            shot.role = "Best";
            shot.bucket = shot.winner ? "highlight" : "selected";
        } else if (shot.userStar <= 1) {
            shot.role = "Rejected";
            shot.bucket = "blurry";
        } else {
            shot.role = "Review";
            shot.bucket = shot.userStar >= 4 ? "selected" : "maybe";
        }
    } else if (shot.userRole == "Best") {
        shot.stars = 5;
        shot.role = "Best";
        shot.bucket = shot.winner ? "highlight" : "selected";
    } else if (shot.userRole == "Review") {
        shot.stars = 3;
        shot.role = "Review";
        shot.bucket = "maybe";
    } else if (shot.userRole == "Rejected") {
        shot.stars = 1;
        shot.role = "Rejected";
        shot.bucket = "blurry";
    } else {
        return;
    }
    if (!shot.userBucket.empty()) shot.bucket = shot.userBucket;
}

std::string shotJson(const Shot &shot) {
    std::ostringstream out;
    out << "{\"id\":" << quote(shot.id);
    out << ",\"fileName\":" << quote(shot.fileName);
    out << ",\"starRating\":" << shot.stars;
    out << ",\"cullRole\":" << quote(shot.role);
    out << ",\"bucket\":" << quote(shot.bucket);
    out << ",\"isBurstWinner\":" << (shot.winner ? "true" : "false");
    out << ",\"burstId\":" << quote(shot.burstId);
    out << ",\"burstSize\":" << shot.burstSize;
    out << ",\"burstIndex\":" << shot.burstIndex;
    out << ",\"stackKind\":" << quote(shot.stackKind);
    out << ",\"reason\":" << quote(shot.reason);
    out << ",\"keepRank\":" << shot.keepRank;
    out << ",\"basicStatus\":" << quote(shot.basic);
    out << ",\"basicReason\":" << quote(shot.basicReason);
    out << ",\"qualityScore\":" << num(shot.quality);
    out << ",\"judgeScore\":" << num(shot.judgeScore);
    out << ",\"flags\":[";
    for (size_t i = 0; i < shot.flags.size(); ++i) out << (i ? "," : "") << quote(shot.flags[i]);
    out << "]}";
    return out.str();
}

}  // namespace

std::string judgeSession(const std::string &photosJson) {
    Json root;
    try {
        root = parseJson(photosJson.empty() ? "[]" : photosJson);
    } catch (const std::exception &) {
        root = Json{};
        root.type = Json::Type::Array;
    }
    std::vector<Shot> shots;
    if (root.type == Json::Type::Array) {
        for (const Json &node : root.a) {
            if (node.type != Json::Type::Object) continue;
            Shot shot = readShot(node);
            if (shot.id.empty()) continue;
            if (shots.empty()) applyStrictness(node.str("strictness"));
            classifyBasic(shot);
            markHard(shot);
            const double exposure = (shot.lumaMean >= 26 && shot.lumaMean <= 230) ? 1.0 : 0.35;
            shot.quality = 100.0 * (0.34 * shot.eyes + 0.28 * shot.sharp + 0.18 * shot.looking + 0.12 * exposure + 0.08 * shot.mouth);
            shots.push_back(std::move(shot));
        }
    }
    std::sort(shots.begin(), shots.end(), [](const Shot &left, const Shot &right) {
        if (left.camera != right.camera) return left.camera < right.camera;
        if (left.stamp != right.stamp) return left.stamp < right.stamp;
        return left.fileName < right.fileName;
    });

    std::vector<std::vector<size_t>> stacks;
    std::vector<double> recentGaps;
    bool bracket = false;
    auto finish = [&](std::vector<size_t> &current, bool isBracket) {
        if (current.empty()) return;
        const std::string kind = current.size() == 1 ? "single" : (isBracket ? "bracket" : "burst");
        std::string burstId = shots[current[0]].id;
        for (size_t index : current) burstId = std::min(burstId, shots[index].id);
        for (size_t n = 0; n < current.size(); ++n) {
            Shot &shot = shots[current[n]];
            shot.burstId = burstId;
            shot.burstSize = static_cast<int>(current.size());
            shot.burstIndex = static_cast<int>(n);
            shot.stackKind = kind;
        }
        stacks.push_back(current);
        current.clear();
    };

    std::vector<size_t> current;
    for (size_t i = 0; i < shots.size(); ++i) {
        if (current.empty()) {
            current.push_back(i);
            recentGaps.clear();
            bracket = false;
            continue;
        }
        const Shot &previous = shots[current.back()];
        const Shot &next = shots[i];
        const double gap = next.stamp - previous.stamp;
        const bool focalOk = !previous.hasFocal || !next.hasFocal || std::abs(previous.focal - next.focal) < 8.0;
        const bool timeOk = previous.clock == next.clock && previous.clock != Clock::None && gap >= -0.05 && gap <= 30.0 &&
                            gap <= adaptiveGap(recentGaps);
        const bool join = previous.camera == next.camera && timeOk && focalOk && samePicture(previous, next, gap);
        if (!join) {
            finish(current, bracket);
            current.push_back(i);
            recentGaps.clear();
            bracket = false;
            continue;
        }
        if (gap > 0) {
            recentGaps.push_back(gap);
            if (recentGaps.size() > 8) recentGaps.erase(recentGaps.begin());
        }
        if (previous.hasExposure && next.hasExposure && std::abs(previous.exposureBias - next.exposureBias) >= 0.9) bracket = true;
        current.push_back(i);
    }
    finish(current, bracket);

    for (const std::vector<size_t> &stack : stacks) {
        std::vector<double> eyes, sharp, look, mouth, tech;
        for (size_t index : stack) {
            eyes.push_back(shots[index].eyes);
            sharp.push_back(shots[index].sharp);
            look.push_back(shots[index].looking);
            mouth.push_back(shots[index].mouth);
            tech.push_back(shots[index].laplacian);
        }
        std::vector<size_t> alive;
        for (size_t index : stack) {
            if (usable(shots[index])) alive.push_back(index);
        }
        const std::vector<size_t> &pool = alive.empty() ? stack : alive;
        size_t winner = pool.front();
        for (size_t n = 0; n < stack.size(); ++n) {
            Shot &shot = shots[stack[n]];
            double defect = 0;
            std::vector<std::string> notes;
            if (shot.closedPrimary > 0 && shot.mainEyes < 0.48) {
                defect += 12.0 * std::max(1, shot.closedPrimary);
                notes.push_back(shot.closedPrimary == 1 ? "subject blinked" : "subjects blinked");
            }
            if (shot.sharp < 0.32 && rankValue(sharp, n) <= 0.18 && *std::max_element(sharp.begin(), sharp.end()) >= 0.6) {
                defect += 2;
                notes.push_back("softer on the main faces");
            }
            if (shot.looking < 0.28 && rankValue(look, n) <= 0.15) {
                defect += 1;
                notes.push_back("looking away");
            }
            for (const char *flag : {"tooDark", "tooBright", "redEye", "missedFocus", "noisy"}) {
                if (flagged(shot, flag)) {
                    defect += 1;
                    notes.push_back(flag);
                }
            }
            shot.judgeScore = 30.0 - 10.0 * defect + 16.0 * rankValue(eyes, n) + 6.0 * shot.groupEyes + 2.0 * rankValue(sharp, n) +
                              0.8 * rankValue(look, n) + 0.6 * rankValue(mouth, n) + 0.3 * rankValue(tech, n);
            if (stack.size() == 1) {
                shot.reason = shot.hard ? "Only frame — unusable exposure or decode."
                                        : (shot.flags.empty() ? "Only frame in this moment."
                                                              : "Only frame in this moment — review (" + joinFlags(shot.flags) + ").");
            } else if (notes.empty()) {
                shot.reason = "Same moment — weaker than the keeper on the main faces.";
            } else {
                shot.reason = "Same moment — " + joinFlags(notes) + ".";
            }
            if (shot.judgeScore > shots[winner].judgeScore) winner = stack[n];
        }
        size_t bestUsable = pool.front();
        for (size_t index : pool) {
            if (shots[index].judgeScore > shots[bestUsable].judgeScore) bestUsable = index;
        }
        winner = bestUsable;
        shots[winner].winner = true;
        if (stack.size() > 1 && shots[winner].reason.find("weaker than") != std::string::npos) {
            shots[winner].reason = "Best of this moment.";
        }
        const bool keeper = std::any_of(stack.begin(), stack.end(), [&](size_t index) { return usable(shots[index]) && !shots[index].hard; });
        double runner = -1e9;
        for (size_t index : stack) {
            if (index == winner) continue;
            runner = std::max(runner, shots[index].judgeScore);
        }
        const bool crown = stack.size() == 1 || shots[winner].judgeScore >= runner + 4.0;
        for (size_t index : stack) {
            Shot &shot = shots[index];
            if (shot.analysisFailed) {
                shot.stars = 2;
                shot.role = "Review";
                shot.reason = "This photo could not be analysed. Please check it by hand.";
            } else if (shot.hard) {
                shot.stars = 1;
                shot.role = "Rejected";
            } else if (shot.winner && keeper && shot.basic == "pass" && crown && canBeBest(shot)) {
                shot.stars = 5;
                shot.role = "Best";
            } else {
                shot.stars = reviewStar(shot);
                if (stack.size() >= 2 && !shot.winner) shot.stars = std::min(3, shot.stars);
                shot.role = "Review";
            }
        }
        const bool bunch = stack.size() > 1;
        bool anyKeep = false;
        for (size_t index : stack) {
            Shot &shot = shots[index];
            const bool closedEyes = shot.faceCount > 0 && (shot.mainEyes < CLOSED_BELOW || shot.eyes < CLOSED_BELOW || shot.closedPrimary > 0 ||
                                                           shot.basic == "rejectBlink");
            if (shot.analysisFailed) shot.bucket = "maybe";
            else if (shot.basic == "rejectBlur" || shot.basic == "rejectDecode" || shot.hard) shot.bucket = "blurry";
            else if (closedEyes) {
                shot.bucket = "closedEyes";
                shot.role = "Review";
                shot.stars = std::min(shot.stars, 2);
                if (shot.stars < 2) shot.stars = 2;
            } else if (shot.basic == "rejectExposure") shot.bucket = "maybe";
            else if (shot.winner && shot.role == "Best") shot.bucket = "highlight";
            else if (shot.winner && shot.stars >= 4 && shot.basic == "pass") shot.bucket = "selected";
            else if (!shot.winner && bunch && shot.stackKind != "bracket") shot.bucket = "duplicate";
            else shot.bucket = "maybe";
            if (shot.bucket == "highlight" || shot.bucket == "selected") anyKeep = true;
        }
        if (bunch && !anyKeep && shots[winner].bucket != "blurry" && !shots[winner].decodeFailed) {
            shots[winner].bucket = "selected";
            if (shots[winner].role == "Rejected") shots[winner].role = "Review";
            if (shots[winner].stars < 2) shots[winner].stars = 2;
        }
        for (size_t index : stack) applyUserRole(shots[index]);
    }

    std::vector<size_t> bests, reviews;
    for (size_t i = 0; i < shots.size(); ++i) {
        if (!shots[i].winner) continue;
        if (shots[i].role == "Best") bests.push_back(i);
        else if (shots[i].role == "Review") reviews.push_back(i);
    }
    auto byQuality = [&](size_t left, size_t right) { return shots[left].quality > shots[right].quality; };
    std::sort(bests.begin(), bests.end(), byQuality);
    std::sort(reviews.begin(), reviews.end(), byQuality);
    int rank = 1;
    for (size_t index : bests) shots[index].keepRank = rank++;
    for (size_t index : reviews) shots[index].keepRank = rank++;

    int best = 0, review = 0, rejected = 0, winners = 0, bursts = 0;
    int highlight = 0, selected = 0, maybe = 0, duplicate = 0, closed = 0, blurry = 0;
    for (const Shot &shot : shots) {
        if (shot.role == "Best") ++best;
        else if (shot.role == "Rejected") ++rejected;
        else ++review;
        if (shot.winner) ++winners;
        if (shot.burstSize > 1 && shot.burstIndex == 0) ++bursts;
        if (shot.bucket == "highlight") ++highlight;
        else if (shot.bucket == "selected") ++selected;
        else if (shot.bucket == "duplicate") ++duplicate;
        else if (shot.bucket == "closedEyes") ++closed;
        else if (shot.bucket == "blurry") ++blurry;
        else ++maybe;
    }
    std::ostringstream out;
    out << "{\"stage\":\"4.3\",\"imageCount\":" << shots.size();
    out << ",\"stackCount\":" << stacks.size();
    out << ",\"winnerCount\":" << winners;
    out << ",\"burstStackCount\":" << bursts;
    out << ",\"roles\":{\"Best\":" << best << ",\"Review\":" << review << ",\"Rejected\":" << rejected << "}";
    out << ",\"cullGroups\":{\"highlight\":" << highlight << ",\"selected\":" << selected << ",\"maybe\":" << maybe;
    out << ",\"duplicate\":" << duplicate << ",\"closedEyes\":" << closed << ",\"blurry\":" << blurry << "}";
    out << ",\"images\":[";
    for (size_t i = 0; i < shots.size(); ++i) out << (i ? "," : "") << shotJson(shots[i]);
    out << "]}";
    return out.str();
}

}  // namespace fpk::cull
