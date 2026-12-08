#include "people.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>

#include "identity.h"
#include "lids.h"
#include "situation.h"

namespace fpk::cull {

namespace {

constexpr double IDENTITY_JOIN = SAME_PERSON_COSINE;
constexpr double IDENTITY_ANCHOR_SLACK = 0.03;
constexpr double CLUSTER_SHARE_MAX = 0.22;
constexpr double LOOKING_MIN = 0.62;
constexpr double EYES_MIN = 0.45;

double orElse(double value, double fallback) { return value != 0.0 ? value : fallback; }

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool contains(const std::string &hay, const char *needle) { return hay.find(needle) != std::string::npos; }

double eyesScore(const FrameRecord &frame) {
    const double main = frame.mainEyesOpen;
    const double weighted = orElse(frame.eyesOpenWeighted, main);
    const double score = std::min(main, weighted);
    if (hasFlag(frame.flags, "prayerClosedEyes")) return score;
    if (hasFlag(frame.flags, "subjectBlink")) return std::min(score, 0.20);
    return score;
}

struct Row {
    FrameRecord *frame;
    FaceCard *card;
};

struct Cluster {
    std::vector<double> centroid, anchor;
    std::vector<Row> cards;
};

double norm(const std::vector<double> &v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return std::sqrt(s);
}

bool canJoin(const std::vector<double> &vec, const Cluster &cluster, double join) {
    if (identitySim(vec, cluster.centroid) < join) return false;
    const std::vector<double> &anchor = cluster.anchor.empty() ? cluster.centroid : cluster.anchor;
    return identitySim(vec, anchor) >= join - IDENTITY_ANCHOR_SLACK;
}

std::vector<Cluster> centroidClusters(const std::vector<Row> &rows, double join, bool cannotLink) {
    std::vector<Cluster> clusters;
    std::vector<std::vector<double>> unit, total;
    std::map<const FrameRecord *, std::set<size_t>> members;
    for (const Row &row : rows) {
        const std::vector<double> &v = row.card->vec;
        const double nv = norm(v);
        long bestI = -1;
        const size_t k = clusters.size();
        if (k && nv >= 1e-9) {
            std::vector<double> sims(k);
            for (size_t c = 0; c < k; ++c) {
                double dot = 0.0;
                for (size_t d = 0; d < v.size(); ++d) dot += unit[c][d] * (v[d] / nv);
                sims[c] = std::max(0.0, std::min(1.0, dot));
            }
            if (cannotLink) {
                auto it = members.find(row.frame);
                if (it != members.end())
                    for (size_t index : it->second) sims[index] = 0.0;
            }
            size_t index = 0;
            for (size_t c = 1; c < k; ++c)
                if (sims[c] > sims[index]) index = c;
            if (sims[index] > 0.0) bestI = static_cast<long>(index);
        }
        size_t target;
        if (bestI >= 0 && canJoin(v, clusters[bestI], join)) {
            Cluster &cluster = clusters[bestI];
            cluster.cards.push_back(row);
            const double n = static_cast<double>(cluster.cards.size());
            for (size_t d = 0; d < v.size(); ++d) total[bestI][d] = ((n - 1) * total[bestI][d] + v[d]) / n;
            cluster.centroid = total[bestI];
            const double cn = norm(total[bestI]);
            for (size_t d = 0; d < v.size(); ++d) unit[bestI][d] = cn >= 1e-9 ? total[bestI][d] / cn : 0.0;
            target = static_cast<size_t>(bestI);
        } else {
            total.push_back(v);
            std::vector<double> u(v.size());
            for (size_t d = 0; d < v.size(); ++d) u[d] = nv >= 1e-9 ? v[d] / nv : 0.0;
            unit.push_back(u);
            clusters.push_back({v, v, {row}});
            target = k;
        }
        members[row.frame].insert(target);
    }
    return clusters;
}

size_t frameSpan(const Cluster &c) {
    std::set<const FrameRecord *> seen;
    for (const Row &r : c.cards) seen.insert(r.frame);
    return seen.size();
}

std::vector<Cluster> splitOvergrown(std::vector<Cluster> clusters, size_t frameCount) {
    if (frameCount < 80) return clusters;
    const size_t limit = std::max<size_t>(40, static_cast<size_t>(frameCount * CLUSTER_SHARE_MAX));
    std::vector<Cluster> out;
    for (Cluster &cluster : clusters) {
        if (frameSpan(cluster) <= limit) {
            out.push_back(std::move(cluster));
            continue;
        }
        std::vector<Row> rows;
        for (const Row &r : cluster.cards)
            if (!r.card->vec.empty()) rows.push_back(r);
        auto again = centroidClusters(rows, IDENTITY_JOIN + 0.04, false);
        if (again.empty()) again.push_back({{}, {}, cluster.cards});
        for (auto &c : again) out.push_back(std::move(c));
    }
    return out;
}

}  // namespace

bool isDisturbed(const FrameRecord &frame) {
    if (hasFlag(frame.hardDefects, "walkIn") || hasFlag(frame.hardDefects, "personInMiddle")) return true;
    if (hasFlag(frame.flags, "walkIn")) return true;
    return frame.walkInScore >= 0.55;
}

bool isLooking(const FrameRecord &frame) {
    if (frame.lookingAtCamera) return true;
    return frame.mainLooking >= LOOKING_MIN;
}

std::tuple<int, double, int> vipEyeStats(const FrameRecord &frame, const std::set<std::string> &vipIds) {
    if (!frame.vipEyes.empty()) {
        int closed = 0;
        double lowest = frame.vipEyes[0].eyesOpen;
        for (const VipEye &e : frame.vipEyes) {
            closed += e.eyesOpen < EYES_MIN;
            lowest = std::min(lowest, e.eyesOpen);
        }
        return {closed, steadyOpen(lowest), static_cast<int>(frame.vipEyes.size())};
    }
    if (frame.vipFaceCount) return {frame.vipClosedCount, steadyOpen(frame.vipEyesMin), frame.vipFaceCount};
    const double open = eyesScore(frame);
    const bool vip = frame.importantPerson || (!vipIds.empty() && vipIds.count(frame.personId));
    if (vip || vipIds.empty()) return {open >= EYES_MIN ? 0 : 1, steadyOpen(open), 1};
    return {0, 1.0, 0};
}

BurstRank burstRank(const FrameRecord &frame, const std::set<std::string> &vipIds) {
    auto [closed, vipEyes, vipFaces] = vipEyeStats(frame, vipIds);
    const std::string cat = lower(frame.eventCategory);
    const std::string &sit = frame.situation;
    const bool closedOk = hasFlag(frame.flags, "prayerClosedEyes") || hasFlag(frame.flags, "haldiRitual") ||
                          sit == "ritual" || contains(cat, "newborn") || contains(cat, "cradling");
    if (closedOk) closed = 0;
    const bool vip = frame.importantPerson || (vipIds.count(frame.personId) && !frame.personId.empty());
    int guestClosed = std::max(frame.standingClosedCount, frame.closedPrimaryCount);
    if (vipFaces) guestClosed = std::max(0, frame.closedPrimaryCount - closed);
    const bool candid = sit == "ritual" || sit == "action" || sit == "candid" || frame.joyfulMoment ||
                        contains(cat, "couple") || contains(cat, "pre wedding") || contains(cat, "maternity");
    const int looking = (isLooking(frame) || candid) ? 1 : 0;
    return {-closed, -guestClosed, vipFaces ? 1 : 0, vipEyes, isDisturbed(frame) ? 0 : 1, looking, vip ? 1 : 0,
            frame.starRating, frame.mainLooking, frame.qualityScore};
}

std::vector<PersonRow> assignPeople(std::vector<FrameRecord *> &frames) {
    std::vector<FrameRecord *> ordered = frames;
    std::stable_sort(ordered.begin(), ordered.end(), [](const FrameRecord *a, const FrameRecord *b) {
        const bool na = !a->capturedAt, nb = !b->capturedAt;
        if (na != nb) return na < nb;
        if (!na) {
            const auto ma = a->capturedAt->ordinalMicros(), mb = b->capturedAt->ordinalMicros();
            if (ma != mb) return ma < mb;
        } else if (a->mtime != b->mtime) {
            return a->mtime < b->mtime;
        }
        return a->fileName < b->fileName;
    });
    std::map<const FrameRecord *, size_t> order;
    for (size_t i = 0; i < ordered.size(); ++i) order[ordered[i]] = i;
    const size_t segmentCount = std::min<size_t>(6, std::max<size_t>(1, ordered.size() / 12 + 1));

    // _face_cards: a frame with no cards answers with a card made from identityVec. Changes to
    // that card (vip) never reach the frame, as on the desktop.
    std::deque<FaceCard> synthetic;
    std::vector<Row> rows;
    for (FrameRecord *frame : frames) {
        frame->personId.clear();
        frame->personIds.clear();
        frame->personAppearances = 0;
        frame->importantPerson = false;
        frame->vipEyes.clear();
        frame->vipEyesMin = 0.0;
        frame->vipClosedCount = 0;
        frame->vipFaceCount = 0;
        frame->isDisturbed = isDisturbed(*frame);
        if (!frame->faceCards.empty()) {
            for (FaceCard &card : frame->faceCards) {
                card.vip = false;
                if (!card.vec.empty()) rows.push_back({frame, &card});
            }
        } else if (!frame->identityVec.empty()) {
            FaceCard c;
            c.vec = frame->identityVec;
            c.eyesOpen = orElse(frame->mainEyesOpen, 0.7);
            c.looking = orElse(frame->mainLooking, 0.7);
            c.isMain = true;
            synthetic.push_back(c);
            rows.push_back({frame, &synthetic.back()});
        }
    }
    std::vector<Cluster> clusters = centroidClusters(rows, IDENTITY_JOIN, true);
    clusters = splitOvergrown(std::move(clusters), frames.size());
    std::stable_sort(clusters.begin(), clusters.end(),
                     [](const Cluster &a, const Cluster &b) { return frameSpan(a) > frameSpan(b); });
    const size_t floor = std::max<size_t>(3, static_cast<size_t>(frames.size() * 0.04));
    std::vector<PersonRow> people;
    for (size_t idx = 0; idx < clusters.size(); ++idx) {
        const size_t index = idx + 1;
        const std::string personId = "p" + std::to_string(index);
        std::vector<FrameRecord *> group;
        for (const Row &r : clusters[idx].cards)
            if (std::find(group.begin(), group.end(), r.frame) == group.end()) group.push_back(r.frame);
        const size_t count = group.size();
        const size_t topCount = frameSpan(clusters[0]);
        const size_t need = std::max<size_t>(3, floor);
        std::set<size_t> segments;
        for (FrameRecord *f : group)
            segments.insert(std::min(segmentCount - 1, order[f] * segmentCount / std::max<size_t>(1, ordered.size())));
        const bool coverageOk = ordered.size() < 30 || segments.size() >= 2;
        const bool important = count >= need && index <= 4 &&
                               (index == 1 || count >= std::max<size_t>(3, static_cast<size_t>(topCount * 0.25))) &&
                               coverageOk;
        int lookingCount = 0, cleanCount = 0;
        for (FrameRecord *f : group) {
            lookingCount += isLooking(*f);
            cleanCount += !isDisturbed(*f);
        }
        for (const Row &r : clusters[idx].cards) {
            FrameRecord &frame = *r.frame;
            if (!hasFlag(frame.personIds, personId)) frame.personIds.push_back(personId);
            if (frame.personId.empty() || r.card->isMain) frame.personId = personId;
            frame.personAppearances = std::max(frame.personAppearances, static_cast<int>(count));
            if (important) {
                frame.importantPerson = true;
                r.card->vip = true;
                frame.vipEyes.push_back({personId, r.card->eyesOpen, false});
            }
        }
        PersonRow row;
        row.personId = personId;
        row.label = "Person " + std::to_string(index);
        row.frameCount = static_cast<int>(count);
        row.lookingCount = lookingCount;
        row.cleanCount = cleanCount;
        row.important = important;
        row.segmentCount = static_cast<int>(segments.size());
        row.bestFileName = group[0]->fileName;
        people.push_back(row);
    }
    const auto vipIds = importantPersonIds(people);
    for (FrameRecord *frame : frames) {
        frame->vipFaceCount = static_cast<int>(frame->vipEyes.size());
        frame->vipClosedCount = 0;
        for (const VipEye &e : frame->vipEyes) frame->vipClosedCount += e.eyesOpen < EYES_MIN;
        if (!frame->vipEyes.empty()) {
            double lowest = frame->vipEyes[0].eyesOpen;
            for (const VipEye &e : frame->vipEyes) lowest = std::min(lowest, e.eyesOpen);
            frame->vipEyesMin = lowest;
        } else {
            frame->vipEyesMin = frame->mainEyesOpen;
        }
        frame->isDisturbed = isDisturbed(*frame);
    }
    for (PersonRow &row : people) {
        std::vector<FrameRecord *> group;
        for (FrameRecord *f : frames)
            if (hasFlag(f->personIds, row.personId)) group.push_back(f);
        if (group.empty()) continue;
        FrameRecord *best = group[0];
        for (FrameRecord *f : group)
            if (burstRank(*f, vipIds) > burstRank(*best, vipIds)) best = f;
        row.bestFileName = best->fileName;
        int open = 0;
        for (FrameRecord *f : group) open += f->vipClosedCount == 0;
        row.openCount = open;
    }
    return people;
}

void refreshVipEyes(std::vector<FrameRecord *> &frames) {
    for (FrameRecord *frame : frames) {
        std::vector<VipEye> eyes;
        for (const FaceCard &card : frame->faceCards)
            if (card.vip) eyes.push_back({"", card.eyesOpen, false});
        if (eyes.empty()) continue;
        frame->vipEyes = eyes;
        frame->vipFaceCount = static_cast<int>(eyes.size());
        frame->vipClosedCount = 0;
        double lowest = eyes[0].eyesOpen;
        for (const VipEye &e : eyes) {
            frame->vipClosedCount += e.eyesOpen < EYES_MIN;
            lowest = std::min(lowest, e.eyesOpen);
        }
        frame->vipEyesMin = lowest;
    }
}

std::set<std::string> importantPersonIds(const std::vector<PersonRow> &people) {
    std::set<std::string> ids;
    for (const PersonRow &row : people)
        if (row.important) ids.insert(row.personId);
    return ids;
}

}  // namespace fpk::cull
