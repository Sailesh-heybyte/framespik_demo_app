#include "identity.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "lids.h"
#include "npy.h"
#include "situation.h"

namespace fpk::cull {

namespace {

double orElse(double value, double fallback) { return value != 0.0 ? value : fallback; }

void dropFlag(FrameRecord &frame, const std::string &flag) {
    frame.flags.erase(std::remove(frame.flags.begin(), frame.flags.end(), flag), frame.flags.end());
}

bool glassesFrame(const FrameRecord &f) { return f.coolingGlasses || hasFlag(f.flags, "coolingGlasses"); }

double norm(const std::vector<double> &v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return std::sqrt(s);
}

bool isSideExtra(const FaceCard &card, double medianArea) {
    const double cx = card.cx;
    const double area = card.area;
    const bool onEdge = cx <= 0.18 || cx >= 0.82;
    const bool small = medianArea > 0 && area > 0 && area < 0.48 * medianArea;
    return onEdge || small;
}

int greedyFaceMatches(const std::vector<std::vector<double>> &left, const std::vector<std::vector<double>> &right,
                      double floor) {
    std::set<size_t> unused;
    for (size_t i = 0; i < right.size(); ++i) unused.insert(i);
    int matched = 0;
    for (const auto &vec : left) {
        long bestI = -1;
        double best = -1.0;
        for (size_t index : unused) {  // a Python set of small ints iterates in ascending order
            const double score = identitySim(vec, right[index]);
            if (score > best) {
                best = score;
                bestI = static_cast<long>(index);
            }
        }
        if (bestI >= 0 && best >= floor) {
            unused.erase(static_cast<size_t>(bestI));
            ++matched;
        }
    }
    return matched;
}

// One face (or a frame without cards) in a comparison.
struct Obs {
    FrameRecord *frame = nullptr;
    FaceCard *card = nullptr;
    bool isMain = true;
    double eyesOpen = 0;
    bool excused = false;
    double lidOpen = 0;
    std::optional<double> pitch, mouthOpen;
    double mouth = 0.7, smile = 0, looking = 0.7;
    bool standing = false;
    std::vector<double> vec;
    bool frameToken = false;  // ('frame', id(frame)): matches nothing
};

double simObs(const Obs &a, const Obs &b) {
    if (a.frameToken || b.frameToken) return 0.0;
    return identitySim(a.vec, b.vec);
}

std::vector<std::vector<Obs *>> firstMatchClusters(std::vector<Obs> &obs, double threshold) {
    // Every observation here has a real vector. Group by length, then first-made cluster wins.
    std::vector<std::pair<size_t, std::vector<size_t>>> bySize;
    for (size_t i = 0; i < obs.size(); ++i) {
        const size_t n = obs[i].vec.size();
        auto it = std::find_if(bySize.begin(), bySize.end(), [&](const auto &e) { return e.first == n; });
        if (it == bySize.end()) {
            bySize.push_back({n, {i}});
        } else {
            it->second.push_back(i);
        }
    }
    std::vector<std::vector<size_t>> clusters;
    for (const auto &[n, indexes] : bySize) {
        std::vector<std::vector<double>> unit(indexes.size());
        for (size_t k = 0; k < indexes.size(); ++k) {
            unit[k] = obs[indexes[k]].vec;
            const double nm = norm(unit[k]);
            for (double &x : unit[k]) x = nm >= 1e-9 ? x / nm : 0.0;
        }
        std::vector<long> labels(indexes.size(), -1);
        std::vector<std::vector<size_t>> members;
        for (size_t local = 0; local < indexes.size(); ++local) {
            long label = -1;
            for (size_t j = 0; j < local; ++j) {
                double dot = 0.0;
                for (size_t d = 0; d < n; ++d) dot += unit[local][d] * unit[j][d];
                if (dot >= threshold && (label < 0 || labels[j] < label)) label = labels[j];
            }
            if (label < 0) {
                label = static_cast<long>(members.size());
                members.emplace_back();
            }
            labels[local] = label;
            members[label].push_back(indexes[local]);
        }
        for (auto &m : members) clusters.push_back(m);
    }
    std::stable_sort(clusters.begin(), clusters.end(), [](const auto &a, const auto &b) { return a[0] < b[0]; });
    std::vector<std::vector<Obs *>> out;
    for (const auto &rows : clusters) {
        std::vector<Obs *> c;
        for (size_t i : rows) c.push_back(&obs[i]);
        out.push_back(c);
    }
    return out;
}

Obs observation(FrameRecord *frame, FaceCard *card, const std::vector<double> &vec, bool token = false) {
    Obs o;
    o.frame = frame;
    o.card = card;
    o.isMain = card == nullptr ? true : card->isMain;
    if (card != nullptr) {
        o.eyesOpen = card->eyesOpen;
    } else {
        const double main = orElse(frame->mainEyesOpen, 0.7);
        const double weighted = orElse(frame->eyesOpenWeighted, main);
        o.eyesOpen = std::min(main, weighted);
    }
    if (card != nullptr) {
        o.mouth = orElse(card->mouthClosed, 0.7);
    } else if (o.isMain) {
        o.mouth = orElse(frame->mouthClosed, 0.7);
    }
    double smile = card != nullptr ? card->smileScore : 0.0;
    if (o.isMain) smile = std::max(smile, frame->smileScore);
    o.smile = smile;
    if (card != nullptr) {
        o.looking = card->looking;
    } else if (o.isMain) {
        o.looking = orElse(frame->mainLooking, 0.7);
    }
    o.excused = card != nullptr && card->eyesExcused;
    o.lidOpen = (card != nullptr && card->lidOpen) ? *card->lidOpen : o.eyesOpen;
    if (card != nullptr) {
        o.pitch = card->pitch;
        o.mouthOpen = card->mouthOpen;
    }
    o.standing = card != nullptr && card->standing;
    o.vec = vec;
    o.frameToken = token;
    return o;
}

std::vector<std::vector<Obs *>> personClusters(const std::vector<FrameRecord *> &frames, std::vector<Obs> &store) {
    store.clear();
    for (FrameRecord *frame : frames) {
        bool used = false;
        for (FaceCard &card : frame->faceCards) {
            if (card.vec.empty()) continue;
            used = true;
            store.push_back(observation(frame, &card, card.vec));
        }
        if (used) continue;
        if (!frame->identityVec.empty()) {
            store.push_back(observation(frame, nullptr, frame->identityVec));
            continue;
        }
        if (frame->faceCount == 1) store.push_back(observation(frame, nullptr, {}, true));
    }
    if (store.empty()) return {};
    std::vector<Obs *> lone;
    for (Obs &o : store)
        if (o.frameToken) lone.push_back(&o);
    if (!lone.empty() && lone.size() == store.size() && frames.size() >= 2) {
        bool allSingle = true;
        for (FrameRecord *f : frames) allSingle = allSingle && f->faceCount <= 1;
        if (allSingle) return {lone};
        return {};
    }
    std::vector<std::vector<Obs *>> clusters;
    for (Obs &o : store) {
        if (o.frameToken) continue;
        bool placed = false;
        for (auto &cluster : clusters) {
            bool any = false;
            for (Obs *other : cluster)
                if (simObs(o, *other) >= SAME_PERSON_COSINE) {
                    any = true;
                    break;
                }
            if (any) {
                cluster.push_back(&o);
                placed = true;
                break;
            }
        }
        if (!placed) clusters.push_back({&o});
    }
    return clusters;
}

bool sameExpression(const Obs &item, const Obs &reference) {
    if (!item.pitch || !reference.pitch || !item.mouthOpen || !reference.mouthOpen) return false;
    return std::fabs(*item.pitch - *reference.pitch) <= 0.05 && std::fabs(*item.mouthOpen - *reference.mouthOpen) <= 0.10;
}

bool lidsMeasuredShut(const Obs &item) { return item.card != nullptr && item.card->lidsShut; }

bool wasCalledClosed(const Obs &item) {
    if (item.card != nullptr) return item.card->eyeClosed || item.card->relativeBlink || item.eyesOpen < 0.36;
    if (item.isMain && hasFlag(item.frame->flags, "subjectBlink")) return true;
    return item.eyesOpen < 0.36;
}

FaceMap *faceBox(FrameRecord &frame, const FaceCard *card, bool isMain) {
    auto &maps = frame.faceMaps;
    if (maps.empty()) return nullptr;
    if (card != nullptr) {
        const double cx = card->cx != 0.0 ? card->cx : -1.0;
        const double cy = card->cy != 0.0 ? card->cy : -1.0;
        FaceMap *best = nullptr;
        double bestDistance = 1.0;
        for (FaceMap &box : maps) {
            const double bx = box.x + box.w / 2;
            const double by = box.y + box.h / 2;
            const double distance = (bx - cx) * (bx - cx) + (by - cy) * (by - cy);
            if (distance < bestDistance) {
                best = &box;
                bestDistance = distance;
            }
        }
        if (best != nullptr && bestDistance <= 0.02 * 0.02) return best;
    }
    if (isMain) {
        FaceMap *largest = &maps[0];
        for (FaceMap &box : maps)
            if (box.w * box.h > largest->w * largest->h) largest = &box;
        return largest;
    }
    return nullptr;
}

void setBoxClosed(FrameRecord &frame, const FaceCard *card, bool isMain, bool closed) {
    FaceMap *box = faceBox(frame, card, isMain);
    if (box == nullptr || box->glasses) return;
    box->eyesClosed = closed;
}

void clearFalseBlink(Obs &item, std::optional<double> floor = std::nullopt) {
    FrameRecord &frame = *item.frame;
    FaceCard *card = item.card;
    const bool wasClosed = wasCalledClosed(item);
    if (card != nullptr) {
        card->eyeClosed = false;
        card->relativeBlink = false;
        if (floor) {
            card->eyesOpen = std::max(card->eyesOpen, *floor);
            item.eyesOpen = std::max(item.eyesOpen, *floor);
        }
    }
    if (!item.isMain) {
        if (wasClosed && item.standing && frame.standingClosedCount > 0)
            frame.standingClosedCount = std::max(0, frame.standingClosedCount - 1);
        setBoxClosed(frame, card, item.isMain, false);
        return;
    }
    if (floor) {
        frame.mainEyesOpen = std::max(frame.mainEyesOpen, *floor);
        frame.eyesOpenWeighted = std::max(frame.eyesOpenWeighted, *floor);
    } else if (item.eyesOpen < 0.50) {
        const double calibrated = std::min(1.0, 0.72 + 0.20 * (item.eyesOpen / 0.48));
        frame.mainEyesOpen = std::max(frame.mainEyesOpen, calibrated);
        frame.eyesOpenWeighted = std::max(frame.eyesOpenWeighted, calibrated);
    }
    if (wasClosed && hasFlag(frame.flags, "subjectBlink")) dropFlag(frame, "subjectBlink");
    if (wasClosed && frame.closedPrimaryCount > 0) frame.closedPrimaryCount = std::max(0, frame.closedPrimaryCount - 1);
    setBoxClosed(frame, card, item.isMain, false);
}

void markRelativeBlink(Obs &item) {
    FrameRecord &frame = *item.frame;
    FaceCard *card = item.card;
    if (card != nullptr) {
        if (card->relativeBlink) return;
        card->relativeBlink = true;
    } else if (frame.relativeBlink) {
        return;
    } else {
        frame.relativeBlink = true;
    }
    if (!item.isMain) {
        frame.closedPrimaryCount += 1;
        setBoxClosed(frame, card, item.isMain, true);
        return;
    }
    const bool already = hasFlag(frame.flags, "subjectBlink");
    if (!already) frame.flags.push_back("subjectBlink");
    if (!already && frame.closedPrimaryCount <= 0) frame.closedPrimaryCount = 1;
    setBoxClosed(frame, card, item.isMain, true);
}

void markRelativeBlinks(std::vector<FrameRecord *> &frames) {
    std::vector<Obs> store;
    auto clusters = personClusters(frames, store);
    for (auto &cluster : clusters) {
        if (cluster.size() < 2) continue;
        double baseline = cluster[0]->eyesOpen;
        const Obs *reference = cluster[0];
        for (Obs *o : cluster)
            if (o->eyesOpen > baseline) {
                baseline = o->eyesOpen;
                reference = o;
            }
        if (baseline < 0.50) {
            for (Obs *item : cluster) {
                if (lidsMeasuredShut(*item)) continue;
                if (item->eyesOpen / std::max(0.24, baseline) >= 0.72) clearFalseBlink(*item);
            }
            continue;
        }
        for (Obs *item : cluster) {
            if (eyesExcused(*item->frame) || lidsMeasuredShut(*item)) continue;
            double current = item->eyesOpen;
            if (item->excused) {
                if (!sameExpression(*item, *reference)) continue;
                current = item->lidOpen;
            }
            const double drop = baseline - current;
            if (item->looking < 0.55 && drop < 0.40 && baseline >= 0.48) {
                clearFalseBlink(*item, std::min(baseline, 0.70));
                continue;
            }
            if (baseline < 0.68 || current >= 0.56 || drop < 0.22 || current > baseline * 0.70) {
                if (wasCalledClosed(*item)) clearFalseBlink(*item);
                continue;
            }
            markRelativeBlink(*item);
        }
    }
}

void markUnconfirmedLids(std::vector<FrameRecord *> &frames, bool eyesCount) {
    double opened = 0.0;
    for (size_t i = 0; i < frames.size(); ++i) {
        const double v = frames[i]->mainEyesOpen;
        opened = i == 0 ? v : std::max(opened, v);
    }
    for (FrameRecord *frame : frames) {
        frame->eyesUnconfirmed = false;
        if (!eyesCount || opened >= OPEN_REFERENCE) continue;
        const FaceCard *main = nullptr;
        for (const FaceCard &c : frame->faceCards)
            if (c.isMain) {
                main = &c;
                break;
            }
        if (main == nullptr || !main->eyesExcused || !main->lidOpen) continue;
        frame->eyesUnconfirmed = *main->lidOpen < UNCONFIRMED_LID && main->pitch.value_or(0.0) >= HEAD_BOWED &&
                                 main->mouthOpen.value_or(0.0) < LAUGH_MOUTH_OPEN;
    }
}

void assignGroupGaze(std::vector<FrameRecord *> &frames) {
    std::vector<Obs> store;
    auto all = personClusters(frames, store);
    std::vector<std::vector<Obs *>> clusters;
    for (auto &c : all)
        if (c.size() >= 2) clusters.push_back(c);
    if (clusters.empty()) return;
    auto key = [](const std::vector<Obs *> &c) {
        int mains = 0;
        double best = c[0]->looking;
        for (Obs *o : c) {
            mains += o->isMain;
            best = std::max(best, o->looking);
        }
        return std::make_tuple(mains, best, c.size());
    };
    const std::vector<Obs *> *hero = &clusters[0];
    for (const auto &c : clusters)
        if (key(c) > key(*hero)) hero = &c;
    double baseline = (*hero)[0]->looking;
    for (Obs *o : *hero) baseline = std::max(baseline, o->looking);
    if (baseline < 0.58) return;
    for (Obs *item : *hero) {
        const double drop = std::max(0.0, baseline - item->looking);
        item->frame->gazeDrop = std::max(item->frame->gazeDrop, drop);
    }
}

void assignGroupEmotion(std::vector<FrameRecord *> &frames) {
    if (frames.size() < 2) {
        for (FrameRecord *f : frames) f->groupEmotion = 0.0;
        return;
    }
    std::vector<Obs> store;
    auto clusters = personClusters(frames, store);
    std::map<const FrameRecord *, std::vector<std::pair<double, bool>>> happy;
    for (auto &cluster : clusters) {
        for (Obs *item : cluster) {
            std::set<std::string> flags;
            if (item->isMain) flags.insert(item->frame->flags.begin(), item->frame->flags.end());
            if (item->smile >= 0.45) flags.insert("smile");
            happy[item->frame].push_back({faceHappiness(item->mouth, item->smile, flags), item->isMain});
        }
    }
    for (FrameRecord *frame : frames) {
        auto it = happy.find(frame);
        if (it == happy.end() || it->second.empty()) {
            frame->groupEmotion = 0.0;
            continue;
        }
        std::vector<double> mains, others;
        for (const auto &[v, m] : it->second) (m ? mains : others).push_back(v);
        if (!mains.empty() && !others.empty()) {
            double sum = 0.0;
            for (double v : others) sum += v;
            frame->groupEmotion = 0.70 * *std::max_element(mains.begin(), mains.end()) + 0.30 * (sum / others.size());
        } else {
            double best = it->second[0].first;
            for (const auto &[v, m] : it->second) best = std::max(best, v);
            frame->groupEmotion = best;
        }
    }
}

void shutLids(FrameRecord &frame, FaceCard &card, double lid) {
    const double excused = card.eyesOpen;
    card.lidsShut = true;
    card.excusedEyes = excused;
    card.eyesOpen = std::min(excused, lid);
    frame.closedPrimaryCount += 1;
    if (card.isMain) {
        card.excusedFrame = std::make_pair(frame.mainEyesOpen, frame.eyesOpenWeighted);
        const double share = frame.primaryFaceCount <= 1 ? 1.0 : 0.62;
        const double drop = std::max(0.0, frame.mainEyesOpen - lid);
        frame.mainEyesOpen = std::min(frame.mainEyesOpen, lid);
        frame.eyesOpenWeighted = std::max(0.0, frame.eyesOpenWeighted - share * drop);
        if (!hasFlag(frame.flags, "subjectBlink")) {
            frame.flags.push_back("subjectBlink");
            card.excusedFlag = true;
        }
    }
    setBoxClosed(frame, &card, card.isMain, true);
}

void reopenLids(FrameRecord &frame, FaceCard &card) {
    card.lidsShut = false;
    card.eyesOpen = card.excusedEyes.value_or(card.eyesOpen);
    card.excusedEyes.reset();
    frame.closedPrimaryCount = std::max(0, frame.closedPrimaryCount - 1);
    if (card.excusedFrame) {
        frame.mainEyesOpen = card.excusedFrame->first;
        frame.eyesOpenWeighted = card.excusedFrame->second;
    }
    card.excusedFrame.reset();
    if (card.excusedFlag) dropFlag(frame, "subjectBlink");
    card.excusedFlag = false;
    setBoxClosed(frame, &card, card.isMain, false);
}

}  // namespace

double identitySim(const std::vector<double> &left, const std::vector<double> &right) {
    if (left.empty() || right.empty() || left.size() != right.size()) return 0.0;
    const double scale = norm(left) * norm(right);
    if (scale < 1e-9) return 0.0;
    double dot = 0.0;
    for (size_t i = 0; i < left.size(); ++i) dot += left[i] * right[i];
    return std::max(0.0, std::min(1.0, dot / scale));
}

std::vector<FaceCard> frameCards(const FrameRecord &frame) {
    std::vector<FaceCard> cards;
    for (const FaceCard &c : frame.faceCards)
        if (!c.vec.empty()) cards.push_back(c);
    if (!cards.empty()) return cards;
    if (!frame.identityVec.empty()) {
        FaceCard c;
        c.vec = frame.identityVec;
        c.isMain = true;
        c.cx = 0.5;
        c.cy = 0.55;
        c.area = 1.0;
        return {c};
    }
    return {};
}

std::vector<FaceCard> coreCards(const FrameRecord &frame) {
    std::vector<FaceCard> cards = frameCards(frame);
    if (cards.size() <= 1) return cards;
    std::vector<double> areas;
    for (const FaceCard &c : cards)
        if (c.area > 0) areas.push_back(c.area);
    if (areas.empty()) return cards;
    std::vector<double> ordered = areas;
    std::sort(ordered.begin(), ordered.end());
    if (ordered.size() >= 2 && ordered.back() > 3.0 * ordered[ordered.size() - 2]) {
        ordered.pop_back();
        areas = ordered;
    }
    std::sort(areas.begin(), areas.end());
    const size_t n = areas.size();
    const double mid = n % 2 ? areas[n / 2] : (areas[n / 2 - 1] + areas[n / 2]) / 2.0;
    std::vector<FaceCard> cores;
    for (const FaceCard &c : cards) {
        if (c.isMain) {
            cores.push_back(c);
            continue;
        }
        if (isSideExtra(c, mid)) continue;
        cores.push_back(c);
    }
    return cores.empty() ? cards : cores;
}

double bestIdentity(const FrameRecord &left, const FrameRecord &right) {
    double best = 0.0;
    for (const FaceCard &a : frameCards(left))
        for (const FaceCard &b : frameCards(right)) best = std::max(best, identitySim(a.vec, b.vec));
    return best;
}

std::vector<std::vector<double>> faceVectors(const FrameRecord &frame) {
    std::vector<std::vector<double>> out;
    for (const FaceCard &c : coreCards(frame))
        if (!c.vec.empty()) out.push_back(c.vec);
    return out;
}

bool facesSameSet(const FrameRecord &left, const FrameRecord &right) {
    const auto leftCores = coreCards(left), rightCores = coreCards(right);
    if (leftCores.empty() && rightCores.empty()) return left.faceCount == 0 && right.faceCount == 0;
    if (leftCores.empty() || rightCores.empty()) return false;
    std::vector<std::vector<double>> lv, rv;
    for (const auto &c : leftCores)
        if (!c.vec.empty()) lv.push_back(c.vec);
    for (const auto &c : rightCores)
        if (!c.vec.empty()) rv.push_back(c.vec);
    if (lv.empty() || rv.empty()) return false;
    const size_t needed = std::min(lv.size(), rv.size());
    const double floor = needed >= 2 ? GROUP_PAIR_MIN : FACE_PAIR_MIN;
    const int matched = greedyFaceMatches(lv, rv, floor);
    if (needed >= 2) return matched >= std::max<long>(2, npy::pyRoundInt(needed * 0.67));
    return matched >= static_cast<int>(needed);
}

void calibratePersonEyesAcrossFrames(std::vector<FrameRecord *> &frames, double simThreshold) {
    if (frames.empty()) return;
    for (FrameRecord *frame : frames) {
        if (glassesFrame(*frame)) {
            dropFlag(*frame, "subjectBlink");
            continue;
        }
        const double mouthClosed = frame->mouthClosed;
        const double mainEyes = orElse(frame->mainEyesOpen, 0.7);
        const bool smiling = hasFlag(frame->flags, "smile") || frame->joyfulMoment || frame->smileScore >= 0.40;
        if (smiling && mouthClosed < 0.40 && 0.38 <= mainEyes && mainEyes < 0.48) {
            const double calibrated = std::min(0.75, mainEyes + 0.25);
            frame->mainEyesOpen = calibrated;
            frame->eyesOpenWeighted = std::max(frame->eyesOpenWeighted, calibrated);
            dropFlag(*frame, "subjectBlink");
            if (frame->closedPrimaryCount > 0) frame->closedPrimaryCount = std::max(0, frame->closedPrimaryCount - 1);
        }
    }
    if (frames.size() < 2) return;
    std::vector<Obs> obs;
    for (FrameRecord *frame : frames) {
        if (glassesFrame(*frame)) continue;
        if (!frame->faceCards.empty()) {
            for (FaceCard &card : frame->faceCards) {
                if (card.vec.empty()) continue;
                Obs o;
                o.frame = frame;
                o.card = &card;
                o.isMain = card.isMain;
                o.eyesOpen = orElse(card.eyesOpen, card.isMain ? frame->mainEyesOpen : 0.7);
                o.vec = card.vec;
                obs.push_back(o);
            }
        } else if (!frame->identityVec.empty()) {
            Obs o;
            o.frame = frame;
            o.isMain = true;
            o.eyesOpen = orElse(frame->mainEyesOpen, 0.7);
            o.vec = frame->identityVec;
            obs.push_back(o);
        }
    }
    if (obs.size() < 2) return;
    auto clusters = firstMatchClusters(obs, simThreshold);
    for (auto &cluster : clusters) {
        if (cluster.size() < 2) continue;
        double maxOpen = cluster[0]->eyesOpen;
        for (Obs *o : cluster) maxOpen = std::max(maxOpen, o->eyesOpen);
        if (!(maxOpen < 0.48 && maxOpen >= 0.22)) continue;
        const double baseline = std::max(0.24, maxOpen);
        for (Obs *item : cluster) {
            const double ratio = item->eyesOpen / baseline;
            FrameRecord &frame = *item->frame;
            if (ratio < 0.70) continue;
            const double calibrated = std::min(1.0, 0.72 + 0.28 * ratio);
            item->eyesOpen = calibrated;
            if (item->card != nullptr) item->card->eyesOpen = calibrated;
            if (item->isMain) {
                frame.mainEyesOpen = std::max(frame.mainEyesOpen, calibrated);
                frame.eyesOpenWeighted = std::max(frame.eyesOpenWeighted, calibrated);
                dropFlag(frame, "subjectBlink");
                if (frame.closedPrimaryCount > 0) frame.closedPrimaryCount = std::max(0, frame.closedPrimaryCount - 1);
            }
        }
    }
}

void prepareGroupComparison(std::vector<FrameRecord *> &frames, const CullMetrics *metrics) {
    if (frames.empty()) return;
    const bool eyesOff = metrics != nullptr && !metrics->detectEyes;
    bool eyesCount = !eyesOff;
    if (eyesCount && metrics != nullptr) {
        const ShootProfile p = metrics->profile();
        eyesCount = !(p.closedEyesOk || p.eyeWeight <= 0.0);
    }
    if (eyesCount && frames.size() >= 2) {
        markRelativeBlinks(frames);
        settleStandingBlinks(frames);
    }
    markUnconfirmedLids(frames, eyesCount);
    if (frames.size() >= 2) assignGroupGaze(frames);
    assignGroupEmotion(frames);
}

bool faceCounts(const FaceCard &card, const std::vector<FaceCard> &cards) {
    if (card.isMain || card.vip) return true;
    if (!card.standing || static_cast<int>(cards.size()) > POSED_ROW_MAX) return false;
    double largest = 0.0;
    for (size_t i = 0; i < cards.size(); ++i) largest = i == 0 ? cards[i].area : std::max(largest, cards[i].area);
    return card.area >= POSED_ROW_AREA * largest;
}

bool cardEyesShut(const FaceCard &card) { return card.eyeClosed || card.relativeBlink || card.lidsShut; }

int countedClosed(const FrameRecord &frame) {
    int n = 0;
    for (const FaceCard &c : frame.faceCards) n += cardEyesShut(c) && faceCounts(c, frame.faceCards);
    return n;
}

void settleExcusedLids(std::vector<FrameRecord *> &frames, const CullMetrics *metrics) {
    const Knobs knobs = blinkKnobs(metrics);
    const double below = knobs.flag("rejectOnBlink", true) ? knobs.get("excusedLidBelow", 0.0) : 0.0;
    for (FrameRecord *frame : frames) {
        const double cutoff = eyesExcused(*frame) ? 0.0 : below;
        for (FaceCard &card : frame->faceCards) {
            const bool shut = card.eyesExcused && card.lidOpen && *card.lidOpen < cutoff && faceCounts(card, frame->faceCards);
            if (shut && !card.lidsShut) {
                shutLids(*frame, card, *card.lidOpen);
            } else if (!shut && card.lidsShut) {
                reopenLids(*frame, card);
            }
        }
    }
}

void resetExcusedLids(std::vector<FrameRecord *> &frames) {
    for (FrameRecord *frame : frames)
        for (FaceCard &card : frame->faceCards)
            if (card.lidsShut) reopenLids(*frame, card);
}

void settleStandingBlinks(std::vector<FrameRecord *> &frames) {
    std::vector<Obs> store;
    for (auto &cluster : personClusters(frames, store)) {
        std::vector<Obs *> standing;
        for (Obs *o : cluster)
            if (o->standing && !o->isMain) standing.push_back(o);
        if (cluster.size() < 2 || standing.empty()) continue;
        double baseline = cluster[0]->eyesOpen;
        for (Obs *o : cluster) baseline = std::max(baseline, o->eyesOpen);
        for (Obs *item : standing) {
            if (item->card != nullptr && item->card->standingSettled) continue;
            if (item->card != nullptr) item->card->standingSettled = true;
            const double current = item->eyesOpen;
            if (current >= BLINK_ABS + 0.08) continue;
            const double drop = baseline - current;
            const bool realBlink = baseline >= 0.68 && current < 0.56 && drop >= 0.22 && current <= baseline * 0.70;
            if (realBlink) continue;
            FrameRecord &frame = *item->frame;
            if (frame.standingClosedCount > 0) frame.standingClosedCount -= 1;
            if (frame.standingClosedCount <= 0)
                frame.standingEyesMin = std::max(frame.standingEyesMin, std::max(current, 0.55));
        }
    }
}

bool eyesExcused(const FrameRecord &frame) {
    if (glassesFrame(frame)) return true;
    if (hasFlag(frame.flags, "prayerClosedEyes") || hasFlag(frame.flags, "haldiRitual")) return true;
    std::string cat = frame.eventCategory;
    for (char &c : cat) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (cat.find("newborn") != std::string::npos || cat.find("cradling") != std::string::npos) return true;
    return frame.situation == "ritual";
}

}  // namespace fpk::cull
