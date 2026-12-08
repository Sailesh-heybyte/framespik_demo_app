#include "cull_api.h"

#include <cctype>
#include <cstdio>
#include <stdexcept>
#include <map>
#include <memory>
#include <mutex>

#include "analyze.h"
#include "bursts.h"
#include "frame_store.h"
#include "json_out.h"
#include "metrics.h"
#include "npy.h"
#include "scene.h"
#include "session.h"
#include "situation.h"

namespace fpk::cull {

namespace {

struct Models {
    std::string dir;
    std::unique_ptr<faces::FaceModels> faces;
    std::unique_ptr<SceneEmbedder> scene;
};

std::mutex g_lock;  // one photo at a time through the models, as the desktop's native lock does
Models g_models;

bool usable(const std::string &path, long minBytes) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fclose(f);
    return size >= minBytes;
}

// The desktop's packed copy (.fpkm) or the plain ONNX the app downloads, whichever is there.
std::string findModel(const std::string &dir, const char *packed, const char *plain, long minBytes) {
    for (const char *name : {packed, plain}) {
        const std::string path = dir + "/" + name;
        if (usable(path, minBytes)) return path;
    }
    return "";
}

Models &modelsFor(const std::string &dir) {
    if (g_models.dir != dir || !g_models.faces) {
        const std::string detect = findModel(dir, "face-detect.fpkm", "det_10g.onnx", 1000000);
        const std::string identity = findModel(dir, "face-identity.fpkm", "w600k_r50.onnx", 50000000);
        const std::string landmarks = findModel(dir, "face-landmarks.fpkm", "2d106det.onnx", 1000000);
        if (detect.empty() || identity.empty() || landmarks.empty())
            throw std::runtime_error("face models are not on this phone yet");
        g_models.faces = std::make_unique<faces::FaceModels>(detect, identity, landmarks);
        // Optional, as on the desktop: without it frames group by their image hashes.
        const std::string scene = findModel(dir, "scene-embed.fpkm", "dinov2-base-fp16.onnx", 50000000);
        g_models.scene = scene.empty() ? nullptr : std::make_unique<SceneEmbedder>(scene);
        g_models.dir = dir;
    }
    return g_models;
}

// analyze.live_image
std::string liveImage(const FrameRecord &f) {
    const bool cooling = hasFlag(f.flags, "coolingGlasses") || f.coolingGlasses;
    const bool blink = f.mainEyesOpen < 0.45 && !hasFlag(f.flags, "prayerClosedEyes") && !cooling && !f.eyeUncertain;
    std::vector<std::string> tags;
    if (cooling) {
        tags.push_back("coolingGlasses");
    } else if (blink || hasFlag(f.flags, "subjectBlink")) {
        tags.push_back("eyesClosed");
    } else if (f.mainEyesOpen >= 0.55) {
        tags.push_back("eyesOpen");
    }
    if (f.faceCount <= 0) tags.push_back("noHumans");
    if (f.mainLooking < 0.45 && !cooling) tags.push_back("lookingAway");
    Json j;
    j.beginObject();
    j.field("imageId", imageId(f.path)).field("fileName", f.fileName).field("path", f.path);
    j.key("capturedAt");
    if (f.capturedAt) {
        char b[32];
        const auto &t = *f.capturedAt;
        std::snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", t.year, t.month, t.day, t.hour, t.minute, t.second);
        j.value(std::string(b));
    } else {
        j.null();
    }
    j.key("faces").beginArray();
    for (const FaceMap &m : f.faceMaps) {
        j.beginObject().field("x", m.x).field("y", m.y).field("w", m.w).field("h", m.h);
        j.field("eyesClosed", m.eyesClosed).field("lookingAway", m.lookingAway).field("blur", m.blur).field("glasses", m.glasses);
        j.endObject();
    }
    j.endArray();
    j.field("starRating", blink ? 2 : 0).field("cullRole", blink ? "Review" : "");
    j.field("burstId", f.burstId.empty() ? f.fileName : f.burstId).field("burstSize", std::max(1, f.burstSize ? f.burstSize : 1));
    j.field("isBurstWinner", true).field("mainEyesOpen", npy::pyRound(f.mainEyesOpen, 3));
    j.field("lookingAtCamera", f.mainLooking >= 0.62);
    j.key("flags").strings(f.flags);
    j.key("aiTags").strings(tags);
    j.field("faceCount", f.faceCount).field("situation", f.situation).field("vipClosedCount", f.vipClosedCount);
    j.field("importantPerson", f.importantPerson).field("isDisturbed", f.isDisturbed);
    j.field("live", true).field("arrivedAt", f.fileName);
    j.endObject();
    return j.str();
}

// A flat JSON object of strings, booleans and nulls: enough for the cull options.
std::map<std::string, std::string> flatJson(const std::string &text) {
    std::map<std::string, std::string> out;
    size_t i = 0;
    auto skip = [&] { while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i; };
    auto str = [&] {
        std::string s;
        ++i;
        while (i < text.size() && text[i] != '"') {
            if (text[i] == '\\' && i + 1 < text.size()) ++i;
            s += text[i++];
        }
        ++i;
        return s;
    };
    skip();
    if (i >= text.size() || text[i] != '{') return out;
    ++i;
    while (true) {
        skip();
        if (i >= text.size() || text[i] == '}') break;
        if (text[i] != '"') break;
        const std::string key = str();
        skip();
        if (i < text.size() && text[i] == ':') ++i;
        skip();
        std::string value;
        if (i < text.size() && text[i] == '"') {
            value = str();
        } else {
            while (i < text.size() && text[i] != ',' && text[i] != '}') value += text[i++];
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
        }
        out[key] = value;
        skip();
        if (i < text.size() && text[i] == ',') ++i;
    }
    return out;
}

std::string level(const std::map<std::string, std::string> &o, const char *key) {
    auto it = o.find(key);
    if (it != o.end() && !it->second.empty()) return it->second;
    auto s = o.find("strictness");
    if (s != o.end()) {
        if (s->second == "H") return "strict";
        if (s->second == "L") return "lenient";
        if (s->second == "M") return "moderate";
        return s->second;
    }
    return "moderate";
}

bool flag(const std::map<std::string, std::string> &o, const char *key, bool fallback) {
    auto it = o.find(key);
    if (it == o.end() || it->second == "null") return fallback;
    return it->second == "true";
}

}  // namespace

std::string analyzePhoto(const std::string &photoPath, const std::string &modelsDir, const std::string &recordPath) {
    std::lock_guard<std::mutex> hold(g_lock);
    Models &m = modelsFor(modelsDir);
    FrameRecord frame = analyzeOne(photoPath, *m.faces);
    std::vector<FrameRecord *> one = {&frame};
    if (m.scene) m.scene->embedPending(one);  // batch size does not change the vectors (checked bit for bit)
    saveFrame(frame, recordPath);
    return liveImage(frame);
}

std::string cullSession(const std::vector<std::string> &recordPaths, const std::string &optionsJson) {
    const auto o = flatJson(optionsJson);
    auto shoot = o.find("shootType");
    const int eyes = o.count("detectEyes") && o.at("detectEyes") != "null" ? (o.at("detectEyes") == "true" ? 1 : 0) : -1;
    const CullMetrics metrics = CullMetrics::make(level(o, "duplicates"), level(o, "blinks"), level(o, "focus"),
                                                  shoot == o.end() ? "" : shoot->second, flag(o, "detectDuplicates", true),
                                                  eyes, flag(o, "detectBlur", true), flag(o, "detectHighlights", true));
    std::vector<FrameRecord> frames;
    frames.reserve(recordPaths.size());
    for (const auto &p : recordPaths) {
        try {
            frames.push_back(loadFrame(p));
        } catch (const std::exception &) {
        }
    }
    std::vector<FrameRecord *> refs;
    for (auto &f : frames) refs.push_back(&f);
    return finishSession(refs, &metrics);
}

}  // namespace fpk::cull
