#include "bursts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <map>
#include <unistd.h>

#include "identity.h"
#include "lids.h"
#include "measure.h"
#include "npy.h"
#include "raw_file.h"
#include "situation.h"

namespace fpk::cull {

namespace {

constexpr double SPAN_MAX_SECONDS = 30.0;
constexpr double FOCAL_SPLIT_MM = 8.0;
constexpr double EV_BRACKET_MIN = 0.9;
constexpr double COLOR_SCENE_MIN = 0.88;
constexpr double COLOR_NEAR_MIN = 0.80;
constexpr double EMBED_COSINE_MIN = 0.94;
constexpr double CLOSE_COSINE = 0.980;
constexpr double BURST_GAP_MAX = 4.2;
constexpr double BURST_SPAN_MAX = 8.0;
constexpr double PACE_GAP_FACTOR = 2.5;
constexpr double PACE_GAP_FLOOR = 3.0;
constexpr double PACE_BREAK_SECONDS = 60.0;
constexpr double REFRAME_PAUSE = 0.8;
constexpr double REFRAME_PAUSE_FACTOR = 0.0;
constexpr int REFRAME_PHASH_BITS = 12;
constexpr double REFRAME_KEEP_COSINE = 0.985;
constexpr double REFRAME_PACE_MAX = 1.5;
constexpr double RETAKE_PACE_FACTOR = 4.5;
constexpr double RETAKE_COSINE = 0.90;
constexpr double COPY_COSINE_MIN = 0.995;
constexpr int COPY_HASH_BITS = 3;
constexpr double COPY_IDENTITY_MIN = 0.90;
constexpr double DIM_NEIGHBOR_DROP = 22.0;
constexpr double DIM_NEIGHBOR_RATIO = 0.78;
constexpr double DIM_NEIGHBOR_BRIGHT_FLOOR = 70.0;
constexpr double TWIN_WINDOW_SECONDS = 2.0;

using KnobsFor = std::function<Knobs(const FrameRecord &)>;

// `float(knobs.get(a) or knobs.get(b) or default)`
double knobOr(const Knobs &k, std::initializer_list<const char *> keys, double fallback) {
    for (const char *key : keys) {
        const double v = k.get(key, 0.0);
        if (v != 0.0) return v;
    }
    return fallback;
}

// _name_key: digit runs compare as numbers, the rest as lowercase text.
struct NamePart {
    int kind;             // 0 number, 1 text
    std::string number;   // digits without leading zeros
    std::string text;
    bool operator<(const NamePart &o) const {
        if (kind != o.kind) return kind < o.kind;
        if (kind == 0) {
            if (number.size() != o.number.size()) return number.size() < o.number.size();
            if (number != o.number) return number < o.number;
            return text < o.text;
        }
        return text < o.text;
    }
    bool operator==(const NamePart &o) const { return kind == o.kind && number == o.number && text == o.text; }
};

std::vector<NamePart> nameKey(const std::string &name) {
    std::string lower = name;
    for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::vector<NamePart> parts;
    size_t i = 0;
    while (i < lower.size()) {
        const bool digit = std::isdigit(static_cast<unsigned char>(lower[i]));
        size_t j = i;
        while (j < lower.size() && static_cast<bool>(std::isdigit(static_cast<unsigned char>(lower[j]))) == digit) ++j;
        const std::string part = lower.substr(i, j - i);
        if (digit) {
            size_t z = 0;
            while (z + 1 < part.size() && part[z] == '0') ++z;
            parts.push_back({0, part.substr(z), ""});
        } else {
            parts.push_back({1, "", part});
        }
        i = j;
    }
    return parts;
}

bool sortLess(const FrameRecord *a, const FrameRecord *b) {
    const int ka = a->capturedAt ? 0 : 1, kb = b->capturedAt ? 0 : 1;
    if (ka != kb) return ka < kb;
    const double ta = a->capturedAt ? shotTimestamp(*a->capturedAt) : 0.0;
    const double tb = b->capturedAt ? shotTimestamp(*b->capturedAt) : 0.0;
    if (ta != tb) return ta < tb;
    const auto na = nameKey(a->fileName), nb = nameKey(b->fileName);
    return std::lexicographical_compare(na.begin(), na.end(), nb.begin(), nb.end());
}

void sortFrames(std::vector<FrameRecord *> &frames) { std::stable_sort(frames.begin(), frames.end(), sortLess); }

std::optional<double> gapSeconds(const FrameRecord &left, const FrameRecord &right) {
    if (left.capturedAt && right.capturedAt)
        return std::fabs(static_cast<double>(right.capturedAt->ordinalMicros() - left.capturedAt->ordinalMicros()) / 1e6);
    return std::nullopt;
}

bool focalSplit(const FrameRecord &l, const FrameRecord &r) {
    if (!l.focalLength || !r.focalLength) return false;
    return std::fabs(*l.focalLength - *r.focalLength) >= FOCAL_SPLIT_MM;
}

bool looksLikePano(const FrameRecord &l, const FrameRecord &r) {
    return hamming64(l.ahash, r.ahash) <= 10 && hamming64(l.dhash, r.dhash) <= 10;
}

bool similarDims(const FrameRecord &l, const FrameRecord &r) {
    if (l.width <= 0 || r.width <= 0 || l.height <= 0 || r.height <= 0) return true;
    const double wd = std::abs(l.width - r.width) / static_cast<double>(std::max(l.width, r.width));
    const double hd = std::abs(l.height - r.height) / static_cast<double>(std::max(l.height, r.height));
    return wd <= 0.08 && hd <= 0.08;
}

bool filenameNear(const FrameRecord &l, const FrameRecord &r, long window) {
    if (!l.fileNameIndex || !r.fileNameIndex) return false;
    return std::llabs(*l.fileNameIndex - *r.fileNameIndex) <= window;
}

double pauseMax(const Knobs &k) { return knobOr(k, {"pauseMax", "closeGap", "poseGap"}, 12.0); }
double cosineFloor(const Knobs &k) { return knobOr(k, {"embedCosineMin"}, EMBED_COSINE_MIN); }
double closeCosine(const Knobs &k) { return knobOr(k, {"closeCosine"}, CLOSE_COSINE); }

double likenessLimit(double cosine, const Knobs &k) {
    const double pose = k["poseGap"];
    if (cosine >= closeCosine(k)) return std::min(knobOr(k, {"closeGap"}, pose), pauseMax(k));
    return std::min({knobOr(k, {"burstGap"}, BURST_GAP_MAX), pose, pauseMax(k)});
}

double spanLimit(double cosine, const Knobs &k) {
    if (cosine >= closeCosine(k)) return knobOr(k, {"closeSpan"}, k["spanMax"]);
    return knobOr(k, {"burstSpan"}, BURST_SPAN_MAX);
}

bool differentPeople(const FrameRecord &left, const FrameRecord &right) {
    const auto lv = faceVectors(left), rv = faceVectors(right);
    if (lv.empty() || rv.empty()) return false;
    double best = 0.0;
    for (const auto &a : lv)
        for (const auto &b : rv) best = std::max(best, identitySim(a, b));
    return best < SAME_PERSON_COSINE;
}

bool sameShutter(const FrameRecord &prev, const FrameRecord &next, std::optional<double> gap) {
    if (!gap || *gap > 1.25) return false;
    if (!filenameNear(prev, next, 1)) return false;
    const auto lv = faceVectors(prev), rv = faceVectors(next);
    if (lv.empty() && rv.empty()) return prev.faceCount == 0 && next.faceCount == 0;
    if (lv.empty() || rv.empty()) return false;
    double best = 0.0;
    for (const auto &a : lv)
        for (const auto &b : rv) best = std::max(best, identitySim(a, b));
    return best >= 0.88;
}

bool reframed(const FrameRecord &prev, const FrameRecord &next, double gap, std::optional<double> cosine, const Knobs &k) {
    if (gap <= knobOr(k, {"reframePause"}, REFRAME_PAUSE) || !prev.phash || !next.phash) return false;
    if (cosine && *cosine >= REFRAME_KEEP_COSINE) return false;
    return hamming64(prev.phash, next.phash) > REFRAME_PHASH_BITS;
}

bool posedRetake(const FrameRecord &prev, const FrameRecord &next, std::optional<double> cosine, double gap,
                 std::optional<double> span, const Knobs &k) {
    if (gap > k.get("retakeMax", 0.0) || !cosine || *cosine < RETAKE_COSINE) return false;
    const double retakeSpan = knobOr(k, {"closeSpan", "spanMax"}, 30.0);
    if (span && *span > retakeSpan) return false;
    const auto lv = faceVectors(prev), rv = faceVectors(next);
    if (lv.empty() || rv.empty()) return false;
    const long diff = std::labs(static_cast<long>(lv.size()) - static_cast<long>(rv.size()));
    if (diff > (std::max(lv.size(), rv.size()) >= 3 ? 1 : 0)) return false;
    return facesSameSet(prev, next);
}

bool facesConfirmRetake(const FrameRecord &prev, const FrameRecord &next, std::optional<double> cosine,
                        std::optional<double> gap, std::optional<double> span, const Knobs &k) {
    if (!gap || *gap > pauseMax(k)) return false;
    const double retakeSpan = knobOr(k, {"closeSpan", "spanMax"}, 30.0);
    if (span && *span > retakeSpan) return false;
    const auto pv = faceVectors(prev), nv = faceVectors(next);
    const long np = static_cast<long>(pv.size()), nn = static_cast<long>(nv.size());
    if (std::max(np, nn) >= 3) {
        if (*gap > std::max(7.0, k.get("burstGap", 0.0))) return false;
        if (std::labs(np - nn) >= 2) return false;
    }
    bool sceneMatch;
    if (cosine) {
        sceneMatch = *cosine >= 0.84;
    } else {
        const double c = colorCorr(prev.colorSig, next.colorSig);
        const int ha = hamming64(prev.ahash, next.ahash), hd = hamming64(prev.dhash, next.dhash);
        const bool near = filenameNear(prev, next, static_cast<long>(k.get("filenameNear", 3)));
        sceneMatch = (near || c >= 0.80) && (c >= 0.88 || (ha <= 22 && hd <= 28));
    }
    if (!sceneMatch) return false;
    if (facesSameSet(prev, next) && !pv.empty() && !nv.empty()) return true;
    return bestIdentity(prev, next) >= 0.92;
}

bool turnedHead(const FrameRecord &prev, const FrameRecord &next, std::optional<double> cosine,
                std::optional<double> gap, const Knobs &k) {
    if (!k.flag("trustSceneOverFace") || !cosine || !gap || *gap > std::min(8.0, pauseMax(k))) return false;
    if (*cosine < closeCosine(k)) return false;
    return bestIdentity(prev, next) >= 0.40;
}

bool sameShotWithoutClock(const FrameRecord &prev, const FrameRecord &next, const Knobs &k) {
    if (prev.fileNameIndex && next.fileNameIndex) {
        if (!filenameNear(prev, next, static_cast<long>(k.get("filenameNear", 3)))) return false;
    }
    const auto cosine = embedCosine(prev, next);
    if (cosine) return *cosine >= closeCosine(k) && !differentPeople(prev, next);
    return hashesMatch(prev.ahash, prev.dhash, next.ahash, next.dhash) && facesSameSet(prev, next);
}

bool hashSceneJoin(const FrameRecord &prev, const FrameRecord &next, double gap, double gapMax, const Knobs &k) {
    const bool tight = hashesMatch(prev.ahash, prev.dhash, next.ahash, next.dhash);
    if (tight && gap <= std::max(gapMax, 2.0)) return true;
    const double poseGap = std::min(k["poseGap"], pauseMax(k));
    const bool near = filenameNear(prev, next, static_cast<long>(k["filenameNear"]));
    const bool sameScene = sceneSimilar(prev.ahash, prev.dhash, next.ahash, next.dhash, static_cast<int>(k["sceneA"]),
                                        static_cast<int>(k["sceneD"]));
    const bool colorClose = colorCorr(prev.colorSig, next.colorSig) >= COLOR_SCENE_MIN;
    const bool loose = hamming64(prev.ahash, next.ahash) <= static_cast<int>(k["looseA"]) &&
                       hamming64(prev.dhash, next.dhash) <= static_cast<int>(k["looseD"]);
    if (near && gap <= poseGap && (sameScene || loose)) return true;
    if (sameScene && colorClose && gap <= poseGap) return true;
    const double burstGap = std::min(knobOr(k, {"burstGap"}, 4.5), pauseMax(k));
    const int ha = hamming64(prev.ahash, next.ahash), hd = hamming64(prev.dhash, next.dhash);
    return k.flag("useColorJoin") && near && colorClose && gap <= burstGap && ha <= 20 && hd <= 24;
}

bool shouldJoin(const FrameRecord &prev, const FrameRecord &next, std::optional<double> gap, double gapMax,
                const std::vector<FrameRecord *> &current, const Knobs &k) {
    if (prev.decodeFailed || next.decodeFailed) return false;
    if (prev.camera.value_or("") != next.camera.value_or("")) return false;
    if (!similarDims(prev, next)) return false;
    const auto span = gapSeconds(*current[0], next);
    if (span && *span > k["spanMax"]) return false;
    if (focalSplit(prev, next) && !looksLikePano(prev, next)) return false;
    if (!gap) return sameShotWithoutClock(prev, next, k);
    const auto cosine = embedCosine(prev, next);
    if (k.flag("framingHolds") && reframed(prev, next, *gap, cosine, k)) return false;
    if (*gap > pauseMax(k)) return posedRetake(prev, next, cosine, *gap, span, k);
    if (facesConfirmRetake(prev, next, cosine, gap, span, k)) return true;
    if (!cosine && k.flag("requireSamePeople", true)) {
        const double c = colorCorr(prev.colorSig, next.colorSig);
        if (*gap <= pauseMax(k)) {
            if (facesSameSet(prev, next) && !faceVectors(prev).empty()) {
                const int ha = hamming64(prev.ahash, next.ahash), hd = hamming64(prev.dhash, next.dhash);
                const bool near = filenameNear(prev, next, static_cast<long>(k.get("filenameNear", 3)));
                if ((near || c >= COLOR_NEAR_MIN) && ha <= 22 && hd <= 26) return true;
            }
        }
    }
    bool sceneOk;
    if (cosine) {
        if (span && *span > spanLimit(*cosine, k)) return false;
        sceneOk = *cosine >= cosineFloor(k) && *gap <= likenessLimit(*cosine, k);
    } else {
        sceneOk = hashSceneJoin(prev, next, *gap, gapMax, k);
    }
    if (!sceneOk) return false;
    if (!k.flag("requireSamePeople", true)) return true;
    if (facesSameSet(prev, next)) return true;
    if (cosine && *cosine >= closeCosine(k) && !differentPeople(prev, next)) return true;
    if (turnedHead(prev, next, cosine, gap, k)) return true;
    return sameShutter(prev, next, gap);
}

std::map<std::string, double> cameraPaces(const std::vector<FrameRecord *> &frames) {
    std::vector<std::pair<std::string, std::vector<double>>> stamps;
    for (const FrameRecord *f : frames) {
        if (!f->capturedAt || f->decodeFailed) continue;
        const std::string cam = f->camera.value_or("");
        auto it = std::find_if(stamps.begin(), stamps.end(), [&](const auto &e) { return e.first == cam; });
        if (it == stamps.end()) {
            stamps.push_back({cam, {}});
            it = stamps.end() - 1;
        }
        it->second.push_back(shotTimestamp(*f->capturedAt));
    }
    std::map<std::string, double> paces;
    for (auto &[cam, times] : stamps) {
        std::sort(times.begin(), times.end());
        std::vector<double> gaps;
        for (size_t i = 1; i < times.size(); ++i)
            if (times[i] - times[i - 1] <= PACE_BREAK_SECONDS) gaps.push_back(times[i] - times[i - 1]);
        if (!gaps.empty()) paces[cam] = npy::medianF64(gaps);
    }
    return paces;
}

Knobs pacedKnobs(const Knobs &knobs, std::optional<double> pace) {
    Knobs tuned = knobs;
    const double ceiling = knobOr(knobs, {"closeGap", "poseGap"}, 12.0);
    tuned.set("pauseMax", pace ? std::max(PACE_GAP_FLOOR, std::min(ceiling, PACE_GAP_FACTOR * *pace)) : ceiling);
    const bool holds = pace && *pace <= REFRAME_PACE_MAX;
    tuned.set("framingHolds", holds);
    tuned.set("reframePause", pace ? std::max(REFRAME_PAUSE, REFRAME_PAUSE_FACTOR * *pace) : REFRAME_PAUSE);
    const bool posed = pace && !holds;
    tuned.set("retakeMax", posed ? std::max(tuned["pauseMax"], std::min(ceiling, RETAKE_PACE_FACTOR * *pace))
                                 : tuned["pauseMax"]);
    return tuned;
}

KnobsFor cameraKnobs(const Knobs &knobs, const std::vector<FrameRecord *> &frames) {
    const Knobs unpaced = pacedKnobs(knobs, std::nullopt);
    std::map<std::string, Knobs> byCamera;
    for (const auto &[cam, pace] : cameraPaces(frames)) byCamera[cam] = pacedKnobs(knobs, pace);
    return [unpaced, byCamera](const FrameRecord &f) {
        auto it = byCamera.find(f.camera.value_or(""));
        return it == byCamera.end() ? unpaced : it->second;
    };
}

std::array<std::tuple<int, int, int, int>, 4> phashBands(const FrameRecord &f) {
    std::array<std::tuple<int, int, int, int>, 4> bands;
    for (int b = 0; b < 4; ++b)
        bands[b] = {f.width, f.height, b, static_cast<int>((f.phash >> (16 * b)) & 0xFFFF)};
    return bands;
}

bool samePicture(const FrameRecord &l, const FrameRecord &r) {
    if (l.faceCount != r.faceCount) return false;
    const int d = std::max({hamming64(l.phash, r.phash), hamming64(l.ahash, r.ahash), hamming64(l.dhash, r.dhash)});
    if (d > COPY_HASH_BITS) return false;
    const auto cosine = embedCosine(l, r);
    if (!cosine || *cosine < COPY_COSINE_MIN) return false;
    if (l.faceCount == 0) return true;
    return identitySim(l.identityVec, r.identityVec) >= COPY_IDENTITY_MIN;
}

using Copies = std::map<const FrameRecord *, std::vector<FrameRecord *>>;

std::vector<FrameRecord *> foldCopies(const std::vector<FrameRecord *> &ordered, Copies &copies) {
    std::vector<FrameRecord *> leads;
    std::map<std::string, FrameRecord *> byBytes;
    std::map<std::tuple<int, int, int, int>, std::vector<FrameRecord *>> byBand;
    for (FrameRecord *frame : ordered) {
        if (frame->decodeFailed) {
            leads.push_back(frame);
            continue;
        }
        FrameRecord *lead = nullptr;
        if (!frame->contentKey.empty()) {
            auto it = byBytes.find(frame->contentKey);
            if (it != byBytes.end()) lead = it->second;
        }
        if (lead == nullptr && frame->phash) {
            std::vector<FrameRecord *> seen;
            for (const auto &band : phashBands(*frame)) {
                auto it = byBand.find(band);
                if (it == byBand.end()) continue;
                for (FrameRecord *c : it->second)
                    if (std::find(seen.begin(), seen.end(), c) == seen.end()) seen.push_back(c);
            }
            for (FrameRecord *c : seen)
                if (samePicture(*c, *frame)) {
                    lead = c;
                    break;
                }
        }
        if (lead == nullptr) {
            leads.push_back(frame);
            if (!frame->contentKey.empty()) byBytes.emplace(frame->contentKey, frame);
            if (frame->phash)
                for (const auto &band : phashBands(*frame)) byBand[band].push_back(frame);
            continue;
        }
        copies[lead].push_back(frame);
    }
    return leads;
}

Stack finishStack(std::vector<FrameRecord *> frames) {
    markDimVsNeighbors(frames);
    Stack s;
    s.stackKind = classifyStackKind(frames);
    for (size_t i = 0; i < frames.size(); ++i) {
        const std::string id = imageId(frames[i]->path);
        if (i == 0 || id < s.burstId) s.burstId = id;
    }
    s.frames = std::move(frames);
    return s;
}

std::vector<Stack> unfoldCopies(std::vector<Stack> stacks, const Copies &copies) {
    if (copies.empty()) return stacks;
    std::vector<Stack> out;
    for (Stack &stack : stacks) {
        std::vector<FrameRecord *> extra;
        for (FrameRecord *f : stack.frames) {
            auto it = copies.find(f);
            if (it != copies.end()) extra.insert(extra.end(), it->second.begin(), it->second.end());
        }
        if (extra.empty()) {
            out.push_back(std::move(stack));
            continue;
        }
        std::vector<FrameRecord *> all = stack.frames;
        all.insert(all.end(), extra.begin(), extra.end());
        sortFrames(all);
        out.push_back(finishStack(all));
    }
    return out;
}

bool outersSame(const Stack &left, const Stack &right, const KnobsFor &knobsFor) {
    const FrameRecord &prev = *left.frames.back();
    const FrameRecord &next = *right.frames.front();
    return shouldJoin(prev, next, gapSeconds(prev, next), adaptiveGapSeconds({}), left.frames, knobsFor(prev));
}

std::string normPath(const std::string &path) {
    // posixpath.normpath(posixpath.join(os.getcwd(), path))
    std::string full = path;
    if (full.empty() || full[0] != '/') {
        char cwd[4096];
        const std::string base = getcwd(cwd, sizeof cwd) ? cwd : "/";
        full = base + (base.size() && base.back() == '/' ? "" : "/") + path;
    }
    const bool twoSlashes = full.size() >= 2 && full[0] == '/' && full[1] == '/' && (full.size() == 2 || full[2] != '/');
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= full.size()) {
        size_t j = full.find('/', i);
        if (j == std::string::npos) j = full.size();
        const std::string comp = full.substr(i, j - i);
        if (comp.empty() || comp == ".") {
        } else if (comp == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(comp);
        }
        i = j + 1;
    }
    std::string out = twoSlashes ? "//" : "/";
    for (size_t k = 0; k < parts.size(); ++k) out += (k ? "/" : "") + parts[k];
    return out;
}

std::string pathStemLower(const std::string &path, std::string &parent) {
    const auto slash = path.find_last_of('/');
    parent = slash == std::string::npos ? "." : (slash == 0 ? "/" : path.substr(0, slash));
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos && dot != 0) name = name.substr(0, dot);
    for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

}  // namespace

int hamming64(uint64_t left, uint64_t right) { return __builtin_popcountll(left ^ right); }

bool hashesMatch(uint64_t aa, uint64_t da, uint64_t ab, uint64_t db) {
    return hamming64(aa, ab) <= 5 && hamming64(da, db) <= 5;
}

bool sceneSimilar(uint64_t aa, uint64_t da, uint64_t ab, uint64_t db, int maxA, int maxD) {
    return hamming64(aa, ab) <= maxA && hamming64(da, db) <= maxD;
}

double colorCorr(const std::optional<std::array<double, 64>> &left, const std::optional<std::array<double, 64>> &right) {
    if (!left || !right) return 0.0;
    std::vector<double> a(left->begin(), left->end()), b(right->begin(), right->end());
    const double ma = npy::meanF64(a), mb = npy::meanF64(b);
    double na = 0.0, nb = 0.0, dot = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        a[i] -= ma;
        b[i] -= mb;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        na += a[i] * a[i];
        nb += b[i] * b[i];
        dot += a[i] * b[i];
    }
    const double denom = std::sqrt(na) * std::sqrt(nb);
    if (denom < 1e-9) return 0.0;
    return dot / denom;
}

std::string imageId(const std::string &path) {
    const std::string normalized = normPath(path);
    return img::sha256Hex(std::vector<uint8_t>(normalized.begin(), normalized.end())).substr(0, 24);
}

double shotTimestamp(const img::ShotTime &t) {
    std::tm tm{};
    tm.tm_year = t.year - 1900;
    tm.tm_mon = t.month - 1;
    tm.tm_mday = t.day;
    tm.tm_hour = t.hour;
    tm.tm_min = t.minute;
    tm.tm_sec = t.second;
    tm.tm_isdst = -1;
    const std::time_t s = std::mktime(&tm);
    return static_cast<double>(s) + static_cast<double>(t.micro) / 1e6;
}

std::optional<double> embedCosine(const FrameRecord &left, const FrameRecord &right) {
    if (left.embedVec.empty() || right.embedVec.empty()) return std::nullopt;
    if (left.embedVec.size() != right.embedVec.size()) return std::nullopt;
    // float32 arrays: norms and dot come back float32, so the ratio is float32 too.
    double ll = 0.0, rr = 0.0, lr = 0.0;
    for (size_t i = 0; i < left.embedVec.size(); ++i) {
        const double a = static_cast<float>(left.embedVec[i]), b = static_cast<float>(right.embedVec[i]);
        ll += a * a;
        rr += b * b;
        lr += a * b;
    }
    const float scale = static_cast<float>(std::sqrt(static_cast<float>(ll))) * static_cast<float>(std::sqrt(static_cast<float>(rr)));
    if (scale <= 1e-8f) return std::nullopt;
    return static_cast<double>(static_cast<float>(lr) / scale);
}

double adaptiveGapSeconds(const std::vector<double> &recentGaps) {
    if (recentGaps.empty()) return 2.0;
    std::vector<double> window = recentGaps.size() >= 3
                                     ? std::vector<double>(recentGaps.end() - std::min<size_t>(5, recentGaps.size()), recentGaps.end())
                                     : recentGaps;
    const double mid = npy::medianF64(window);
    if (mid < 0.15) return 0.35;
    if (mid < 0.40) return 1.2;
    return 2.0;
}

std::string classifyStackKind(const std::vector<FrameRecord *> &frames) {
    if (frames.size() < 2) return "single";
    std::vector<double> evs, focals;
    for (const FrameRecord *f : frames) {
        if (f->exposureBias) evs.push_back(*f->exposureBias);
        if (f->focalLength) focals.push_back(*f->focalLength);
    }
    if (evs.size() >= 2 && *std::max_element(evs.begin(), evs.end()) - *std::min_element(evs.begin(), evs.end()) >= EV_BRACKET_MIN)
        return "bracket";
    if (focals.size() >= 2 &&
        *std::max_element(focals.begin(), focals.end()) - *std::min_element(focals.begin(), focals.end()) >= FOCAL_SPLIT_MM)
        return "panorama";
    return "burst";
}

void markDimVsNeighbors(std::vector<FrameRecord *> &frames) {
    for (FrameRecord *f : frames)
        f->flags.erase(std::remove(f->flags.begin(), f->flags.end(), "dimVsNeighbors"), f->flags.end());
    if (frames.size() < 2) return;
    for (size_t i = 0; i < frames.size(); ++i) {
        std::vector<double> neighbors;
        if (i > 0) neighbors.push_back(frames[i - 1]->lumaMean);
        if (i + 1 < frames.size()) neighbors.push_back(frames[i + 1]->lumaMean);
        if (neighbors.empty()) continue;
        const double bright = *std::max_element(neighbors.begin(), neighbors.end());
        if (bright < DIM_NEIGHBOR_BRIGHT_FLOOR) continue;
        const double reference = npy::medianF64(neighbors);
        const bool dimmer = frames[i]->lumaMean <= reference - DIM_NEIGHBOR_DROP;
        const bool ratio = frames[i]->lumaMean <= bright * DIM_NEIGHBOR_RATIO;
        if (dimmer || ratio) frames[i]->flags.push_back("dimVsNeighbors");
    }
}

std::vector<Stack> mergeRelatedStacks(std::vector<Stack> stacks, const CullMetrics *metrics, const KnobsFor *knobsFor) {
    const CullMetrics &settings = metrics ? *metrics : defaultMetrics();
    if (stacks.size() < 3) return stacks;
    const Knobs knobs = duplicateKnobs(&settings);
    if (settings.duplicates != "strict" && !knobs.flag("bridgeCutaway")) return stacks;
    const KnobsFor fallback = cameraKnobs(knobs, {});
    const KnobsFor &kf = knobsFor ? *knobsFor : fallback;
    std::vector<Stack> merged = std::move(stacks);
    size_t index = 0;
    while (index + 2 < merged.size()) {
        Stack mid = merged[index + 1];
        if (mid.frames.size() == 1 && outersSame(merged[index], merged[index + 2], kf)) {
            std::vector<FrameRecord *> frames = merged[index].frames;
            frames.insert(frames.end(), merged[index + 2].frames.begin(), merged[index + 2].frames.end());
            sortFrames(frames);
            Stack joined = finishStack(frames);
            merged.erase(merged.begin() + index, merged.begin() + index + 3);
            merged.insert(merged.begin() + index, {joined, mid});
            index += 2;
        } else {
            index += 1;
        }
    }
    return merged;
}

std::vector<Stack> clubFrames(const std::vector<FrameRecord *> &frames, const CullMetrics *metrics) {
    std::vector<FrameRecord *> ordered = frames;
    sortFrames(ordered);
    if (ordered.empty()) return {};
    if (metrics != nullptr && !metrics->detectDuplicates) {
        std::vector<Stack> out;
        for (FrameRecord *f : ordered) out.push_back(finishStack({f}));
        return out;
    }
    Copies copies;
    const std::vector<FrameRecord *> leads = foldCopies(ordered, copies);
    const KnobsFor knobsFor = cameraKnobs(duplicateKnobs(metrics ? metrics : &defaultMetrics()), leads);
    std::vector<Stack> stacks;
    std::vector<FrameRecord *> current = {leads[0]};
    std::vector<double> recentGaps;
    for (size_t i = 0; i + 1 < leads.size(); ++i) {
        const FrameRecord &prev = *leads[i];
        FrameRecord *next = leads[i + 1];
        const auto gap = gapSeconds(prev, *next);
        const double gapMax = adaptiveGapSeconds(recentGaps);
        if (shouldJoin(prev, *next, gap, gapMax, current, knobsFor(prev))) {
            if (gap) {
                recentGaps.push_back(*gap);
                if (recentGaps.size() > 8) recentGaps.erase(recentGaps.begin(), recentGaps.end() - 8);
            }
            current.push_back(next);
            continue;
        }
        stacks.push_back(finishStack(current));
        current = {next};
        recentGaps.clear();
    }
    stacks.push_back(finishStack(current));
    return unfoldCopies(mergeRelatedStacks(std::move(stacks), metrics, &knobsFor), copies);
}

WinnerKey burstWinnerKey(const FrameRecord &f) {
    const double eyes = f.mainEyesOpen;
    const int hasBlink = (hasFlag(f.flags, "subjectBlink") || f.closedPrimaryCount > 0) ? 1 : 0;
    return {-f.vipClosedCount, -hasBlink, -f.closedPrimaryCount, eyes >= OPEN_ABS ? 1 : 0,
            f.mainLooking >= 0.58 ? 1 : 0, -f.standingClosedCount, steadyOpen(eyes), f.mainLooking, eyes,
            f.standingEyesMin, f.layerPassed, f.layerScore, f.judgeScore};
}

std::pair<std::vector<FrameRecord *>, std::vector<std::pair<FrameRecord *, FrameRecord *>>> pairRawTwins(
    const std::vector<FrameRecord *> &frames) {
    std::vector<std::pair<std::pair<std::string, std::string>, std::vector<FrameRecord *>>> groups;
    for (FrameRecord *f : frames) {
        f->twinOf.clear();
        f->twinPaths.clear();
        std::string parent;
        const std::string stem = pathStemLower(f->path, parent);
        const auto key = std::make_pair(parent, stem);
        auto it = std::find_if(groups.begin(), groups.end(), [&](const auto &g) { return g.first == key; });
        if (it == groups.end()) {
            groups.push_back({key, {f}});
        } else {
            it->second.push_back(f);
        }
    }
    auto rank = [](const FrameRecord *f) {
        return std::make_tuple(f->decodeFailed ? 0 : 1, img::isRawPath(f->path) ? 0 : 1,
                               static_cast<long long>(f->width) * static_cast<long long>(f->height));
    };
    std::map<const FrameRecord *, std::pair<FrameRecord *, FrameRecord *>> shadowed;
    std::vector<const FrameRecord *> order;
    for (auto &[key, group] : groups) {
        bool anyRaw = false;
        for (FrameRecord *f : group) anyRaw = anyRaw || img::isRawPath(f->path);
        if (group.size() < 2 || !anyRaw) continue;
        FrameRecord *canonical = group[0];
        for (FrameRecord *f : group)
            if (rank(f) > rank(canonical)) canonical = f;
        for (FrameRecord *f : group) {
            if (f == canonical || !img::isRawPath(f->path)) continue;
            bool same = true;
            if (f->capturedAt && canonical->capturedAt) {
                const double delta =
                    std::fabs(static_cast<double>(f->capturedAt->ordinalMicros() - canonical->capturedAt->ordinalMicros()) / 1e6);
                same = delta <= TWIN_WINDOW_SECONDS;
            }
            if (same && !shadowed.count(f)) {
                shadowed[f] = {f, canonical};
                order.push_back(f);
            }
        }
    }
    std::vector<FrameRecord *> scored;
    for (FrameRecord *f : frames)
        if (!shadowed.count(f)) scored.push_back(f);
    std::vector<std::pair<FrameRecord *, FrameRecord *>> pairs;
    for (const FrameRecord *f : order) pairs.push_back(shadowed[f]);
    return {scored, pairs};
}

void mirrorRawTwins(std::vector<Stack> &stacks, const std::vector<std::pair<FrameRecord *, FrameRecord *>> &pairs) {
    if (pairs.empty()) return;
    for (const auto &[shadow, canonical] : pairs) {
        // Everything but the file's own identity and pixels is the exposure's verdict.
        FrameRecord own = *shadow;
        *shadow = *canonical;
        shadow->path = own.path;
        shadow->fileName = own.fileName;
        shadow->fileNameIndex = own.fileNameIndex;
        shadow->mtime = own.mtime;
        shadow->width = own.width;
        shadow->height = own.height;
        shadow->decodeFailed = own.decodeFailed;
        shadow->twinPaths = own.twinPaths;
        shadow->relativeBlink = own.relativeBlink;  // not a dataclass field on the desktop
        shadow->embedThumb = std::move(own.embedThumb);
        shadow->embedThumbW = own.embedThumbW;
        shadow->embedThumbH = own.embedThumbH;
        shadow->twinOf = canonical->path;
        if (std::find(canonical->twinPaths.begin(), canonical->twinPaths.end(), shadow->path) == canonical->twinPaths.end())
            canonical->twinPaths.push_back(shadow->path);
        for (Stack &stack : stacks) {
            auto it = std::find(stack.frames.begin(), stack.frames.end(), canonical);
            if (it == stack.frames.end()) continue;
            if (std::find(stack.frames.begin(), stack.frames.end(), shadow) == stack.frames.end())
                stack.frames.insert(it + 1, shadow);
            break;
        }
    }
}

}  // namespace fpk::cull
