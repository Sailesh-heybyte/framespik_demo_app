#include "frame_store.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace fpk::cull {

namespace {

constexpr char MAGIC[8] = {'F', 'P', 'K', 'F', 'R', 'M', '0', '3'};

struct Writer {
    std::vector<uint8_t> out;
    void raw(const void *p, size_t n) { out.insert(out.end(), static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n); }
    void u64(uint64_t v) { raw(&v, 8); }
    void i64(int64_t v) { raw(&v, 8); }
    void d(double v) { raw(&v, 8); }
    void b(bool v) { const uint8_t x = v; raw(&x, 1); }
    void i(int v) { i64(v); }
    void s(const std::string &v) { u64(v.size()); raw(v.data(), v.size()); }
    void od(const std::optional<double> &v) { b(v.has_value()); if (v) d(*v); }
    void os(const std::optional<std::string> &v) { b(v.has_value()); if (v) s(*v); }
    void vs(const std::vector<std::string> &v) { u64(v.size()); for (const auto &x : v) s(x); }
    void vd(const std::vector<double> &v) { u64(v.size()); for (double x : v) d(x); }
    void vi(const std::vector<int> &v) { u64(v.size()); for (int x : v) i(x); }
    void md(const std::map<std::string, double> &m) { u64(m.size()); for (const auto &[k, v] : m) { s(k); d(v); } }
};

struct Reader {
    const std::vector<uint8_t> &in;
    size_t at = 0;
    void raw(void *p, size_t n) {
        if (at + n > in.size()) throw std::runtime_error("frame record is cut short");
        std::memcpy(p, in.data() + at, n);
        at += n;
    }
    uint64_t u64() { uint64_t v; raw(&v, 8); return v; }
    int64_t i64() { int64_t v; raw(&v, 8); return v; }
    double d() { double v; raw(&v, 8); return v; }
    bool b() { uint8_t x; raw(&x, 1); return x != 0; }
    int i() { return static_cast<int>(i64()); }
    size_t count() {
        const uint64_t n = u64();
        if (n > in.size()) throw std::runtime_error("frame record is damaged");
        return static_cast<size_t>(n);
    }
    std::string s() { const size_t n = count(); std::string v(n, '\0'); raw(v.data(), n); return v; }
    std::optional<double> od() { if (!b()) return std::nullopt; return d(); }
    std::optional<std::string> os() { if (!b()) return std::nullopt; return s(); }
    std::vector<std::string> vs() { std::vector<std::string> v(count()); for (auto &x : v) x = s(); return v; }
    std::vector<double> vd() { std::vector<double> v(count()); for (auto &x : v) x = d(); return v; }
    std::vector<int> vi() { std::vector<int> v(count()); for (auto &x : v) x = i(); return v; }
    std::map<std::string, double> md() { std::map<std::string, double> m; const size_t n = count(); for (size_t k = 0; k < n; ++k) { std::string key = s(); m[key] = d(); } return m; }
};


void shot(Writer &w, const std::optional<img::ShotTime> &t) {
    w.b(t.has_value());
    if (!t) return;
    for (int v : {t->year, t->month, t->day, t->hour, t->minute, t->second}) w.i(v);
    w.i64(t->micro);
}
std::optional<img::ShotTime> shot(Reader &r) {
    if (!r.b()) return std::nullopt;
    img::ShotTime t;
    t.year = r.i(); t.month = r.i(); t.day = r.i(); t.hour = r.i(); t.minute = r.i(); t.second = r.i();
    t.micro = r.i64();
    return t;
}

void card(Writer &w, const FaceCard &c) {
    w.vd(c.vec); w.d(c.eyesOpen); w.b(c.eyeClosed); w.b(c.eyesExcused); w.od(c.lidOpen); w.od(c.pitch); w.od(c.mouthOpen);
    w.d(c.looking); w.d(c.mouthClosed); w.d(c.smileScore); w.b(c.isMain); w.b(c.standing); w.d(c.cx); w.d(c.cy); w.d(c.area);
    w.b(c.vip); w.b(c.relativeBlink); w.b(c.lidsShut); w.b(c.excusedFlag); w.b(c.standingSettled); w.od(c.excusedEyes);
    w.b(c.excusedFrame.has_value());
    if (c.excusedFrame) { w.d(c.excusedFrame->first); w.d(c.excusedFrame->second); }
    w.s(c.personId);
}
FaceCard card(Reader &r) {
    FaceCard c;
    c.vec = r.vd(); c.eyesOpen = r.d(); c.eyeClosed = r.b(); c.eyesExcused = r.b(); c.lidOpen = r.od(); c.pitch = r.od();
    c.mouthOpen = r.od(); c.looking = r.d(); c.mouthClosed = r.d(); c.smileScore = r.d(); c.isMain = r.b(); c.standing = r.b();
    c.cx = r.d(); c.cy = r.d(); c.area = r.d(); c.vip = r.b(); c.relativeBlink = r.b(); c.lidsShut = r.b(); c.excusedFlag = r.b();
    c.standingSettled = r.b(); c.excusedEyes = r.od();
    if (r.b()) { const double a = r.d(); const double b = r.d(); c.excusedFrame = std::make_pair(a, b); }
    c.personId = r.s();
    return c;
}

}  // namespace

void saveFrame(const FrameRecord &f, const std::string &path) {
    Writer w;
    w.raw(MAGIC, 8);
    w.s(f.path); w.s(f.fileName);
    w.b(f.fileNameIndex.has_value()); if (f.fileNameIndex) w.i64(*f.fileNameIndex);
    shot(w, f.capturedAt);
    w.d(f.mtime); w.os(f.camera); w.i(f.width); w.i(f.height);
    w.od(f.exposureBias); w.od(f.exposureTime); w.od(f.fNumber); w.od(f.iso); w.od(f.focalLength);
    w.u64(f.ahash); w.u64(f.dhash); w.d(f.laplacian); w.d(f.lumaMean); w.d(f.lumaStd);
    w.b(f.colorSig.has_value()); if (f.colorSig) for (double v : *f.colorSig) w.d(v);
    w.vd(f.embedVec); w.b(f.decodeFailed); w.i(f.faceCount); w.i(f.primaryFaceCount);
    for (double v : {f.eyesOpenWeighted, f.lookingStraight, f.mouthClosed, f.smileScore, f.groupEmotion, f.gazeDrop,
                     f.subjectSharp, f.subjectSharpRaw, f.groupEyesOpenRate}) w.d(v);
    w.i(f.closedPrimaryCount); w.d(f.colorRich); w.i(f.layerPassed); w.i(f.layerTotal); w.d(f.layerScore);
    w.u64(f.layers.size());
    for (const Layer &l : f.layers) { w.s(l.id); w.s(l.label); w.b(l.pass); w.d(l.score); w.s(l.detail); }
    w.d(f.mainEyesOpen); w.d(f.mainLooking); w.d(f.standingEyesMin); w.i(f.standingClosedCount); w.d(f.eyeBandMean);
    w.d(f.salientSharp); w.d(f.salientBackgroundSharp); w.d(f.salientFocusRatio); w.d(f.salientCoverage);
    w.b(f.salientFound); w.vi(f.salientBox); w.b(f.missedSubjectFocus); w.b(f.wholeFrameSoft);
    w.d(f.saliencySharp); w.d(f.saliencyFocusRatio); w.b(f.saliencyFound); w.b(f.saliencyMissedFocus); w.s(f.focusRegion);
    w.vs(f.flags); w.d(f.judgeScore); w.s(f.reason); w.s(f.burstId); w.i(f.burstIndex); w.i(f.burstSize);
    w.b(f.isBurstWinner); w.s(f.stackKind); w.d(f.qualityScore); w.i(f.starRating); w.md(f.axes); w.b(f.hardDead);
    w.s(f.situation); w.d(f.composeScore); w.d(f.compareVotes); w.s(f.compareReason); w.d(f.crownMargin);
    w.b(f.crownConfident); w.s(f.bucket); w.i(f.keepRank); w.d(f.momentQuality); w.md(f.criteria);
    w.s(f.basicStatus); w.s(f.basicReason); w.s(f.cullRole); w.vs(f.keywords); w.vs(f.aiTags); w.u64(f.phash);
    w.u64(f.faceLayout.size()); for (const auto &a : f.faceLayout) for (double v : a) w.d(v);
    w.vd(f.identityVec); w.vs(f.sceneCues); w.d(f.walkInScore); w.vs(f.hardDefects); w.s(f.eventCategory);
    w.s(f.eventCategoryCode); w.b(f.joyfulMoment); w.b(f.lookingAtCamera); w.s(f.personId); w.vs(f.personIds);
    w.i(f.personAppearances); w.b(f.importantPerson); w.b(f.isDisturbed);
    w.u64(f.faceCards.size()); for (const FaceCard &c : f.faceCards) card(w, c);
    w.u64(f.vipEyes.size()); for (const VipEye &e : f.vipEyes) { w.s(e.personId); w.d(e.eyesOpen); w.b(e.closed); }
    w.d(f.vipEyesMin); w.i(f.vipClosedCount); w.i(f.vipFaceCount); w.b(f.eyeUncertain); w.b(f.eyesUnconfirmed);
    w.b(f.onlyTakeKept); w.b(f.analysisFailed); w.b(f.coolingGlasses); w.b(f.relativeBlink);
    w.u64(f.faceMaps.size());
    for (const FaceMap &m : f.faceMaps) { w.d(m.x); w.d(m.y); w.d(m.w); w.d(m.h); w.b(m.eyesClosed); w.b(m.lookingAway); w.b(m.blur); w.b(m.glasses); }
    w.s(f.twinOf); w.vs(f.twinPaths); w.s(f.contentKey);
    // The embed thumb is only needed until the photo is embedded; it is not stored.

    const std::string tmp = path + ".part";
    FILE *file = std::fopen(tmp.c_str(), "wb");
    if (!file) throw std::runtime_error("cannot write " + tmp);
    const bool ok = std::fwrite(w.out.data(), 1, w.out.size(), file) == w.out.size();
    std::fclose(file);
    if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        throw std::runtime_error("cannot write " + path);
    }
}

FrameRecord loadFrame(const std::string &path) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) throw std::runtime_error("cannot read " + path);
    std::vector<uint8_t> in;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, file)) > 0) in.insert(in.end(), buf, buf + n);
    std::fclose(file);
    Reader r{in};
    char magic[8];
    r.raw(magic, 8);
    if (std::memcmp(magic, MAGIC, 8) != 0) throw std::runtime_error("not a frame record: " + path);
    FrameRecord f;
    f.path = r.s(); f.fileName = r.s();
    if (r.b()) f.fileNameIndex = r.i64();
    f.capturedAt = shot(r);
    f.mtime = r.d(); f.camera = r.os(); f.width = r.i(); f.height = r.i();
    f.exposureBias = r.od(); f.exposureTime = r.od(); f.fNumber = r.od(); f.iso = r.od(); f.focalLength = r.od();
    f.ahash = r.u64(); f.dhash = r.u64(); f.laplacian = r.d(); f.lumaMean = r.d(); f.lumaStd = r.d();
    if (r.b()) { std::array<double, 64> sig; for (double &v : sig) v = r.d(); f.colorSig = sig; }
    f.embedVec = r.vd(); f.decodeFailed = r.b(); f.faceCount = r.i(); f.primaryFaceCount = r.i();
    for (double *v : {&f.eyesOpenWeighted, &f.lookingStraight, &f.mouthClosed, &f.smileScore, &f.groupEmotion, &f.gazeDrop,
                      &f.subjectSharp, &f.subjectSharpRaw, &f.groupEyesOpenRate}) *v = r.d();
    f.closedPrimaryCount = r.i(); f.colorRich = r.d(); f.layerPassed = r.i(); f.layerTotal = r.i(); f.layerScore = r.d();
    f.layers.resize(r.count());
    for (Layer &l : f.layers) { l.id = r.s(); l.label = r.s(); l.pass = r.b(); l.score = r.d(); l.detail = r.s(); }
    f.mainEyesOpen = r.d(); f.mainLooking = r.d(); f.standingEyesMin = r.d(); f.standingClosedCount = r.i(); f.eyeBandMean = r.d();
    f.salientSharp = r.d(); f.salientBackgroundSharp = r.d(); f.salientFocusRatio = r.d(); f.salientCoverage = r.d();
    f.salientFound = r.b(); f.salientBox = r.vi(); f.missedSubjectFocus = r.b(); f.wholeFrameSoft = r.b();
    f.saliencySharp = r.d(); f.saliencyFocusRatio = r.d(); f.saliencyFound = r.b(); f.saliencyMissedFocus = r.b(); f.focusRegion = r.s();
    f.flags = r.vs(); f.judgeScore = r.d(); f.reason = r.s(); f.burstId = r.s(); f.burstIndex = r.i(); f.burstSize = r.i();
    f.isBurstWinner = r.b(); f.stackKind = r.s(); f.qualityScore = r.d(); f.starRating = r.i(); f.axes = r.md(); f.hardDead = r.b();
    f.situation = r.s(); f.composeScore = r.d(); f.compareVotes = r.d(); f.compareReason = r.s(); f.crownMargin = r.d();
    f.crownConfident = r.b(); f.bucket = r.s(); f.keepRank = r.i(); f.momentQuality = r.d(); f.criteria = r.md();
    f.basicStatus = r.s(); f.basicReason = r.s(); f.cullRole = r.s(); f.keywords = r.vs(); f.aiTags = r.vs(); f.phash = r.u64();
    f.faceLayout.resize(r.count()); for (auto &a : f.faceLayout) for (double &v : a) v = r.d();
    f.identityVec = r.vd(); f.sceneCues = r.vs(); f.walkInScore = r.d(); f.hardDefects = r.vs(); f.eventCategory = r.s();
    f.eventCategoryCode = r.s(); f.joyfulMoment = r.b(); f.lookingAtCamera = r.b(); f.personId = r.s(); f.personIds = r.vs();
    f.personAppearances = r.i(); f.importantPerson = r.b(); f.isDisturbed = r.b();
    f.faceCards.resize(r.count()); for (FaceCard &c : f.faceCards) c = card(r);
    f.vipEyes.resize(r.count()); for (VipEye &e : f.vipEyes) { e.personId = r.s(); e.eyesOpen = r.d(); e.closed = r.b(); }
    f.vipEyesMin = r.d(); f.vipClosedCount = r.i(); f.vipFaceCount = r.i(); f.eyeUncertain = r.b(); f.eyesUnconfirmed = r.b();
    f.onlyTakeKept = r.b(); f.analysisFailed = r.b(); f.coolingGlasses = r.b(); f.relativeBlink = r.b();
    f.faceMaps.resize(r.count());
    for (FaceMap &m : f.faceMaps) { m.x = r.d(); m.y = r.d(); m.w = r.d(); m.h = r.d(); m.eyesClosed = r.b(); m.lookingAway = r.b(); m.blur = r.b(); m.glasses = r.b(); }
    f.twinOf = r.s(); f.twinPaths = r.vs(); f.contentKey = r.s();
    if (r.at != in.size()) throw std::runtime_error("frame record has trailing bytes: " + path);
    return f;
}

}  // namespace fpk::cull
