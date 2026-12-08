#include "analyze.h"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <opencv2/imgproc.hpp>

#include "embed.h"
#include "exif_read.h"
#include "focus.h"
#include "measure.h"
#include "npy.h"
#include "open_image.h"

namespace fpk::cull {

namespace {

// `value or fallback` for a number: Python treats 0 as missing.
double orElse(double value, double fallback) { return value != 0.0 ? value : fallback; }

cv::Mat toMat(const img::PilImage &image) {
    const auto packed = image.packed();
    cv::Mat m(image.height(), image.width(), image.mode() == img::Mode::L ? CV_8UC1 : CV_8UC3);
    std::memcpy(m.data, packed.data(), packed.size());
    return m;
}

double fractionTrue(const cv::Mat &mask) {
    return static_cast<double>(cv::countNonZero(mask)) / static_cast<double>(mask.total());
}

double meanAbsF32(const cv::Mat &values) {
    std::vector<float> flat;
    flat.reserve(values.total());
    for (int y = 0; y < values.rows; ++y) {
        const float *row = values.ptr<float>(y);
        for (int x = 0; x < values.cols; ++x) flat.push_back(std::fabs(row[x]));
    }
    return npy::meanF32(flat);
}

bool motionBlur(const cv::Mat &gray, double laplacian) {
    if (laplacian >= 18 || gray.total() < 400) return false;
    cv::Mat sx, sy;
    cv::Sobel(gray, sx, CV_32F, 1, 0, 3);
    cv::Sobel(gray, sy, CV_32F, 0, 1, 3);
    const double gx = meanAbsF32(sx), gy = meanAbsF32(sy);
    const double aniso = std::max(gx, gy) / (std::min(gx, gy) + 1e-6);
    return aniso >= 2.4;
}

std::string fmt2(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.2f", value);
    return buffer;
}

struct Layered {
    std::vector<Layer> layers;
    int layerPassed = 0, layerTotal = 0;
    double layerScore = 0;
    double mainEyesOpen = 0.7, mainLooking = 0.7, standingEyesMin = 1.0;
    int standingClosedCount = 0;
    std::vector<std::string> flags;
};

void addUnique(std::vector<std::string> &flags, const std::string &flag) {
    if (std::find(flags.begin(), flags.end(), flag) == flags.end()) flags.push_back(flag);
}

bool has(const std::vector<std::string> &flags, const std::string &flag) {
    return std::find(flags.begin(), flags.end(), flag) != flags.end();
}

Layered pack(const std::vector<Layer> &layers, const std::vector<std::string> &flags, const Face *main,
             const std::vector<const Face *> &standing) {
    Layered out;
    out.layers = layers;
    double scoreSum = 0.0;
    for (const auto &l : layers) {
        out.layerPassed += l.pass;
        scoreSum += l.score;
    }
    out.layerTotal = static_cast<int>(layers.size());
    out.layerScore = npy::pyRound(100.0 * (scoreSum / std::max<size_t>(1, layers.size())), 2);
    out.mainEyesOpen = main ? main->eyesOpen : 0.7;
    out.mainLooking = main ? main->looking : 0.7;
    if (!standing.empty()) {
        double lowest = standing[0]->eyesOpen;
        for (const Face *f : standing) lowest = std::min(lowest, f->eyesOpen);
        out.standingEyesMin = lowest;
    }
    for (const Face *f : standing) out.standingClosedCount += (f->eyeClosed || f->eyesOpen < BLINK_ABS + 0.08);
    for (const auto &f : flags) addUnique(out.flags, f);
    return out;
}

// layers.evaluate_layers
Layered evaluateLayers(bool decodeFailed, double lumaMean, double lumaStd, double laplacian,
                       const std::vector<std::string> &flags, const std::vector<Face> &faces, const Face *main,
                       const std::vector<const Face *> &standing) {
    std::vector<Layer> layers;
    auto add = [&](const char *id, const char *label, bool passed, double score, const std::string &detail = "") {
        layers.push_back({id, label, passed, npy::pyRound(std::max(0.0, std::min(1.0, score)), 3), detail});
    };
    add("decodeOk", "decode", !decodeFailed, decodeFailed ? 0.0 : 1.0);
    if (lumaMean < 26 && lumaStd < 28) {
        add("exposureOk", "exposure", false, 0.15, "too dark");
    } else if (lumaMean > 230) {
        add("exposureOk", "exposure", false, 0.2, "blown");
    } else {
        add("exposureOk", "exposure", true, std::min(1.0, lumaStd / 40.0) * 0.3 + 0.7);
    }
    add("globalFocus", "global focus", laplacian >= 8.0, std::min(1.0, laplacian / 40.0));
    if (faces.empty()) {
        add("facesDetected", "faces found", true, 0.7, "no faces \xe2\x80\x94 landscape path");
        static const char *rest[][2] = {
            {"mainIdentified", "main subject"}, {"mainEyesOpen", "main eyes open"},
            {"mainGazeCamera", "main looking at camera"}, {"mainFaceSharp", "main face sharp"},
            {"standingEyesOpen", "standing eyes open"}, {"groupEyesConsensus", "group eyes"},
            {"groupGaze", "group facing lens"}, {"faceInFrame", "faces in frame"},
            {"expressionOk", "expression"}, {"faceLightOk", "face light"}, {"noHardDefect", "no hard defect"},
        };
        for (const auto &r : rest) add(r[0], r[1], true, 0.7, "skipped");
        return pack(layers, flags, main, standing);
    }
    add("facesDetected", "faces found", true, std::min(1.0, faces.size() / 4.0), std::to_string(faces.size()) + " faces");
    add("mainIdentified", "main subject", main != nullptr, main ? 1.0 : 0.0);
    const double mainEyes = main ? main->eyesOpen : 0.5;
    const double mainLook = main ? main->looking : 0.5;
    const double mainSharp = main ? main->sharp : 0.5;
    add("mainEyesOpen", "main eyes open", mainEyes >= OPEN_ABS, mainEyes, fmt2(mainEyes));
    const bool ritual = has(flags, "prayerClosedEyes");
    add("mainGazeCamera", "main looking at camera", ritual || mainLook >= 0.62, ritual ? 0.75 : mainLook,
        ritual ? "ritual \xe2\x80\x94 gaze not required" : (mainLook < 0.62 ? "looking away" : "on camera"));
    add("mainFaceSharp", "main face sharp", mainSharp >= 0.35, mainSharp);
    double standingMin = 1.0;
    if (!standing.empty()) {
        standingMin = standing[0]->eyesOpen;
        for (const Face *f : standing) standingMin = std::min(standingMin, f->eyesOpen);
    }
    int standingClosed = 0;
    for (const Face *f : standing) standingClosed += (f->eyeClosed || f->eyesOpen < BLINK_ABS + 0.08);
    add("standingEyesOpen", "standing eyes open", standingClosed == 0 && standingMin >= 0.40, standingMin,
        standingClosed ? std::to_string(standingClosed) + " closed" : "all open");
    int openCount = 0;
    for (const auto &f : faces) openCount += f.eyesOpen >= OPEN_ABS;
    const double groupRate = static_cast<double>(openCount) / static_cast<double>(faces.size());
    add("groupEyesConsensus", "group eyes", groupRate >= 0.70, groupRate);
    std::vector<const Face *> lookPool;
    if (main) lookPool.push_back(main);
    lookPool.insert(lookPool.end(), standing.begin(), standing.end());
    int gazeCount = 0;
    for (const Face *f : lookPool) gazeCount += f->looking >= 0.50;
    const double gazeRate = static_cast<double>(gazeCount) / static_cast<double>(std::max<size_t>(1, lookPool.size()));
    add("groupGaze", "group facing lens", gazeRate >= 0.45, gazeRate);
    int clipped = 0;
    for (const auto &f : faces) clipped += f.clipped;
    add("faceInFrame", "faces in frame", clipped == 0, clipped == 0 ? 1.0 : 0.4);
    const double mouth = main ? main->mouthClosed : 0.7;
    add("expressionOk", "expression", mouth >= 0.20, mouth);
    const bool lightFail = has(flags, "faceBurn") || has(flags, "redEye") || has(flags, "tooBright");
    add("faceLightOk", "face light", !lightFail, lightFail ? 0.3 : 0.85);
    const bool hard = has(flags, "missedFocus") || has(flags, "softSubject") ||
                      (standingClosed > 0 && (main == nullptr || mainEyes < OPEN_ABS));
    add("noHardDefect", "no hard defect", !hard, hard ? 0.2 : 0.9);

    std::vector<std::string> extra = flags;
    if (main && mainLook < 0.58 && !has(extra, "lookingAway")) extra.push_back("lookingAway");
    const bool mainUncertain = main ? main->eyeUncertain : false;
    const bool prayer = has(extra, "prayerClosedEyes");
    if (standingClosed && (faces.size() <= 2 || (main && mainEyes < OPEN_ABS)) && !mainUncertain && !prayer &&
        !has(extra, "subjectBlink"))
        extra.push_back("subjectBlink");
    if (main && !mainUncertain && !prayer && mainEyes < BLINK_ABS && !has(extra, "subjectBlink"))
        extra.push_back("subjectBlink");
    return pack(layers, extra, main, standing);
}

std::vector<FaceMap> faceMaps(const Subjects &s) {
    std::vector<FaceMap> maps;
    const std::vector<Face> &source = s.hasMarkFaces ? s.markFaces : s.faces;
    for (size_t i = 0; i < source.size() && i < 64; ++i) {
        const Face &f = source[i];
        const double width = f.nx2 - f.nx1, height = f.ny2 - f.ny1;
        if (width < 0.004 || height < 0.004) continue;
        const bool glasses = f.glasses;
        const bool uncertain = f.eyeUncertain && !glasses;
        const bool turnedAway = f.yaw >= 0.24 && !f.profile;
        FaceMap m;
        m.x = npy::pyRound(std::max(0.0, f.nx1), 4);
        m.y = npy::pyRound(std::max(0.0, f.ny1), 4);
        m.w = npy::pyRound(std::min(1.0, width), 4);
        m.h = npy::pyRound(std::min(1.0, height), 4);
        m.eyesClosed = f.eyeClosed && !glasses && !uncertain;
        m.lookingAway = !glasses && !f.profile && f.looking < 0.58 && (!uncertain || turnedAway);
        m.blur = f.sharp < 0.30;
        m.glasses = glasses;
        maps.push_back(m);
    }
    return maps;
}

std::vector<double> identityVector(const Face *face) {
    if (!face || face->embedding.size() < 8) return {};
    std::vector<double> vec(face->embedding.begin(), face->embedding.end());
    double sq = 0.0;
    for (double v : vec) {
        if (!std::isfinite(v)) return {};
        sq += v * v;
    }
    const double norm = std::sqrt(sq);
    if (norm < 1e-9) return {};
    for (double &v : vec) v /= norm;
    return vec;
}

std::vector<FaceCard> faceCards(const Subjects &s) {
    std::vector<FaceCard> cards;
    const bool fromMarks = s.hasMarkFaces;
    const std::vector<Face> &pool = fromMarks ? s.markFaces : s.faces;
    const Face *main = s.mainIndex >= 0 ? &s.faces[s.mainIndex] : nullptr;
    for (const Face &f : pool) {
        auto vec = identityVector(&f);
        if (vec.empty()) continue;
        FaceCard c;
        c.vec = vec;
        c.eyesOpen = f.eyesOpen;
        c.eyeClosed = f.eyeClosed;
        c.eyesExcused = f.eyesExcused;
        c.lidOpen = f.lidOpen;
        c.pitch = f.pitch;
        c.mouthOpen = f.mouthOpen;
        c.looking = f.looking;
        c.mouthClosed = orElse(f.mouthClosed, 0.7);
        c.smileScore = (0.62 <= c.mouthClosed && c.mouthClosed <= 0.82) ? 0.85 : 0.0;
        // `face is main`: the desktop's main is one of the mark faces (the same dict).
        c.isMain = main && f.nx1 == main->nx1 && f.ny1 == main->ny1 && f.nx2 == main->nx2 && f.ny2 == main->ny2;
        for (int idx : s.standing) {
            const Face &st = s.faces[idx];
            if (f.nx1 == st.nx1 && f.ny1 == st.ny1 && f.nx2 == st.nx2 && f.ny2 == st.ny2) c.standing = true;
        }
        c.cx = orElse(f.cx, 0.5);
        c.cy = orElse(f.cy, 0.5);
        c.area = f.area;
        cards.push_back(c);
    }
    return cards;
}

std::string baseName(const std::string &path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

}  // namespace

TechFlags technicalFlags(const cv::Mat &rgb, double lumaMean, double lumaStd, double laplacian,
                         std::optional<double> iso, std::optional<double> subjectSharp) {
    TechFlags out;
    if (rgb.empty()) {
        out.flags = {"decodeFail"};
        return out;
    }
    cv::Mat gray, hsv;
    cv::cvtColor(rgb, gray, cv::COLOR_RGB2GRAY);
    out.highlightFrac = fractionTrue(gray > 248);
    out.shadowFrac = fractionTrue(gray < 12);
    cv::cvtColor(rgb, hsv, cv::COLOR_RGB2HSV);
    std::vector<cv::Mat> planes;
    cv::split(hsv, planes);
    out.yellowRitual = fractionTrue((planes[0] >= 15) & (planes[0] <= 40) & (planes[1] > 80));
    if (gray.rows > 16 && gray.cols > 16) {
        cv::Mat half((gray.rows + 1) / 2, (gray.cols + 1) / 2, CV_8U);
        for (int y = 0; y < half.rows; ++y)
            for (int x = 0; x < half.cols; ++x) half.at<uint8_t>(y, x) = gray.at<uint8_t>(y * 2, x * 2);
        img::GrayU8 g{half.cols, half.rows, std::vector<uint8_t>(half.datastart, half.dataend)};
        out.noise = img::laplacianVar(g);
    }
    if (lumaMean < 26 && lumaStd < 28) out.flags.push_back("tooDark");
    if (lumaMean > 230 || out.highlightFrac > 0.22) out.flags.push_back("tooBright");
    if (laplacian < 8 && lumaStd > 10) {
        if (!subjectSharp || *subjectSharp < 0.28) out.flags.push_back("missedFocus");
    }
    if (motionBlur(gray, laplacian)) out.flags.push_back("motionBlur");
    if (iso && *iso >= 2500 && out.noise > 80) out.flags.push_back("noisy");
    return out;
}

uint64_t phash64(const cv::Mat &gray) {
    cv::Mat small48, work;
    cv::resize(gray, small48, cv::Size(48, 48), 0, 0, cv::INTER_AREA);
    cv::resize(small48, work, cv::Size(32, 32), 0, 0, cv::INTER_AREA);
    cv::Mat f, dct;
    work.convertTo(f, CV_32F);
    cv::dct(f, dct);
    std::vector<float> low;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) low.push_back(dct.at<float>(y, x));
    const double median = npy::medianF32(low);
    uint64_t value = 0;
    for (float v : low) value = (value << 1) | (static_cast<double>(v) > median ? 1u : 0u);
    return value;
}

bool markKiss(const std::vector<Face> &faces) {
    if (faces.size() < 2) return false;
    const Face &left = faces[0], &right = faces[1];
    if (left.kpsN.size() < 5 || right.kpsN.size() < 5) return false;
    auto mid = [](const Face &f) {
        return std::make_pair((static_cast<double>(f.kpsN[3].x) + f.kpsN[4].x) * 0.5,
                              (static_cast<double>(f.kpsN[3].y) + f.kpsN[4].y) * 0.5);
    };
    const auto a = mid(left), b = mid(right);
    const double gap = std::hypot(a.first - b.first, a.second - b.second);
    auto areaFrac = [](const Face &f) { return std::max(0.0, f.nx2 - f.nx1) * std::max(0.0, f.ny2 - f.ny1); };
    const double size = std::min(areaFrac(left), areaFrac(right));
    const double dx = std::fabs(left.cx - right.cx), dy = std::fabs(left.cy - right.cy);
    if (gap > 0.085 || dx > 0.22 || dy > 0.14) return false;
    return size >= 0.003;
}

FrameRecord analyzeOne(const std::string &path, const faces::FaceModels &models) {
    FrameRecord r;
    img::ExifFields exif;
    try {
        exif = img::readExif(path);
    } catch (const std::exception &) {
    }
    try {
        r.contentKey = img::contentKey(path);
    } catch (const std::exception &) {
    }
    cv::Mat rgb, detect;
    try {
        auto [thumb, det] = img::decodeForAnalysis(path);
        rgb = toMat(thumb);
        if (det) detect = toMat(*det);
    } catch (const std::exception &) {
    }

    bool decodeFailed = false, analysisFailed = false;
    Subjects subjects;
    FocusReport focus, saliency;
    Layered layered;
    std::vector<std::string> flags;
    try {
        if (rgb.empty()) throw std::runtime_error("no pixels");
        const img::PilImage pil = img::PilImage::fromRgb(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step));
        const img::GrayU8 gray = img::grayU8(pil);
        const cv::Mat grayMat(gray.height, gray.width, CV_8UC1, const_cast<uint8_t *>(gray.pixels.data()));
        r.ahash = img::ahash64(gray);
        r.dhash = img::dhash64(gray);
        r.laplacian = img::laplacianVar(gray);
        std::tie(r.lumaMean, r.lumaStd) = img::lumaStats(gray);
        r.colorSig = img::colorSignature(pil);
        subjects = analyzeSubjects(rgb, path, detect, models);
        flags = subjects.flags;
        if (markKiss(subjects.faces)) addUnique(flags, "kiss");
        const Face *main = subjects.mainIndex >= 0 ? &subjects.faces[subjects.mainIndex] : nullptr;
        std::vector<const Face *> focusFaces;
        if (main) {
            focusFaces.push_back(main);
        } else {
            for (const auto &f : subjects.faces) focusFaces.push_back(&f);
        }
        focus = analyzeFocus(grayMat, focusFaces, "face", r.laplacian);
        if (focus.missedSubjectFocus && main) {
            std::vector<const Face *> partners;
            for (const auto &f : subjects.faces)
                if (&f != main && f.area >= 0.42 * main->area) partners.push_back(&f);
            if (partners.size() > 4) partners.resize(4);
            if (partnerHoldsFocus(grayMat, partners, r.laplacian)) focus.missedSubjectFocus = false;
        }
        saliency = focus.focusRegion == "salient" ? focus : analyzeFocus(grayMat, {}, "salient", r.laplacian);
        r.phash = phash64(grayMat);
        std::vector<Face> layoutFaces = subjects.faces;
        for (const auto &f : layoutFaces) r.faceLayout.push_back({orElse(f.cx, 0.5), orElse(f.cy, 0.5), f.area});
        std::stable_sort(r.faceLayout.begin(), r.faceLayout.end(),
                         [](const auto &a, const auto &b) { return a[2] > b[2]; });
        if (r.faceLayout.size() > 8) r.faceLayout.resize(8);
        const double subjectSharpArg = orElse(subjects.subjectSharp, 0.7);
        const TechFlags tech = technicalFlags(rgb, r.lumaMean, r.lumaStd, r.laplacian, exif.iso, subjectSharpArg);
        std::vector<std::string> merged;
        for (const auto &f : flags) addUnique(merged, f);
        for (const auto &f : tech.flags) addUnique(merged, f);
        std::vector<const Face *> standing;
        for (int idx : subjects.standing) standing.push_back(&subjects.faces[idx]);
        layered = evaluateLayers(false, r.lumaMean, r.lumaStd, r.laplacian, merged, subjects.faces, main, standing);
        r.width = rgb.cols;
        r.height = rgb.rows;
    } catch (const std::exception &) {
        analysisFailed = !rgb.empty();
        r.ahash = r.dhash = 0;
        r.laplacian = r.lumaMean = r.lumaStd = 0.0;
        r.colorSig.reset();
        r.phash = 0;
        r.faceLayout.clear();
        subjects = Subjects{};
        subjects.eyesOpenWeighted = subjects.lookingStraight = subjects.mouthClosed = subjects.subjectSharp = 0.0;
        subjects.groupEyesOpenRate = 0.0;
        subjects.colorRich = 0.0;
        subjects.flags.clear();
        flags.clear();
        focus = FocusReport{};
        focus.wholeFrameSoft = true;
        saliency = focus;
        layered = Layered{};
        r.width = static_cast<int>(exif.exifWidth.value_or(0));
        r.height = static_cast<int>(exif.exifHeight.value_or(0));
        decodeFailed = true;
    }

    struct stat info {};
    r.mtime = ::stat(path.c_str(), &info) == 0
                  ? static_cast<double>(info.st_mtim.tv_sec) + static_cast<double>(info.st_mtim.tv_nsec) / 1e9
                  : 0.0;
    r.path = path;
    r.fileName = baseName(path);
    r.fileNameIndex = img::fileNameIndex(path);
    r.capturedAt = exif.capturedAt;
    r.camera = exif.camera;
    r.exposureBias = exif.exposureBias;
    r.exposureTime = exif.exposureTime;
    r.fNumber = exif.fNumber;
    r.iso = exif.iso;
    r.focalLength = exif.focalLength;
    r.decodeFailed = decodeFailed;
    r.analysisFailed = analysisFailed;
    r.faceCount = subjects.faceCount;
    r.primaryFaceCount = subjects.primaryFaceCount;
    r.eyesOpenWeighted = orElse(subjects.eyesOpenWeighted, 0.7);
    r.lookingStraight = orElse(subjects.lookingStraight, 0.7);
    r.mouthClosed = orElse(subjects.mouthClosed, 0.7);
    r.smileScore = subjects.smileScore.value_or(0.0);
    r.subjectSharp = orElse(subjects.subjectSharp, 0.7);
    r.subjectSharpRaw = subjects.subjectSharpRaw.value_or(0.0);
    r.salientSharp = focus.subjectSharp;
    r.salientBackgroundSharp = focus.backgroundSharp;
    r.salientFocusRatio = orElse(focus.focusRatio, 1.0);
    r.salientCoverage = focus.subjectCoverage;
    r.salientFound = focus.subjectFound;
    if (focus.subjectBox) r.salientBox.assign(focus.subjectBox->begin(), focus.subjectBox->end());
    r.missedSubjectFocus = focus.missedSubjectFocus;
    r.wholeFrameSoft = focus.wholeFrameSoft;
    r.saliencySharp = saliency.subjectSharp;
    r.saliencyFocusRatio = orElse(saliency.focusRatio, 1.0);
    r.saliencyFound = saliency.subjectFound;
    r.saliencyMissedFocus = saliency.missedSubjectFocus;
    r.focusRegion = focus.focusRegion;
    r.groupEyesOpenRate = orElse(subjects.groupEyesOpenRate, 1.0);
    r.closedPrimaryCount = subjects.closedPrimaryCount;
    r.colorRich = orElse(subjects.colorRich, 0.5);
    r.eyeBandMean = subjects.eyeBandMean;
    r.flags = decodeFailed ? std::vector<std::string>{} : layered.flags;
    r.layerPassed = layered.layerPassed;
    r.layerTotal = layered.layerTotal != 0 ? layered.layerTotal : 15;
    r.layerScore = layered.layerScore;
    r.layers = layered.layers;
    if (decodeFailed) {
        r.mainEyesOpen = orElse(r.eyesOpenWeighted, 0.7);
        r.mainLooking = orElse(r.lookingStraight, 0.7);
        r.standingEyesMin = 1.0;
        r.standingClosedCount = 0;
    } else {
        r.mainEyesOpen = orElse(layered.mainEyesOpen, orElse(subjects.eyesOpenWeighted, 0.7));
        r.mainLooking = orElse(layered.mainLooking, orElse(subjects.lookingStraight, 0.7));
        r.standingEyesMin = orElse(layered.standingEyesMin, 1.0);
        r.standingClosedCount = layered.standingClosedCount;
    }
    r.composeScore = orElse(subjects.composeScore, 0.55);
    const Face *main = subjects.mainIndex >= 0 ? &subjects.faces[subjects.mainIndex] : nullptr;
    if (!decodeFailed) {
        r.identityVec = identityVector(main);
        r.faceCards = faceCards(subjects);
        r.faceMaps = faceMaps(subjects);
        r.eyeUncertain = main ? main->eyeUncertain : false;
        const auto [ow, oh] = img::embedTargetSize(rgb.cols, rgb.rows);
        cv::Mat small;
        cv::resize(rgb, small, cv::Size(ow, oh), 0, 0, cv::INTER_AREA);
        r.embedThumb.assign(small.datastart, small.dataend);
        r.embedThumbW = ow;
        r.embedThumbH = oh;
    }
    return r;
}

}  // namespace fpk::cull
