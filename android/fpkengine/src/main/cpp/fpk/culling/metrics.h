// cullGrade/culling/metrics.py and shoot_categories.py: the strictness knobs and the
// per-shoot-category rules that re-tune them.
#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "frame_record.h"

namespace fpk::cull {

// A Python knob dict: numbers and bools (1/0) in num, strings (focusRegion) in str.
struct Knobs {
    std::map<std::string, double> num;
    std::map<std::string, std::string> str;

    double operator[](const std::string &key) const {
        auto it = num.find(key);
        if (it == num.end()) throw std::out_of_range("knob " + key);
        return it->second;
    }
    double get(const std::string &key, double fallback) const {
        auto it = num.find(key);
        return it == num.end() ? fallback : it->second;
    }
    bool flag(const std::string &key, bool fallback = false) const { return get(key, fallback ? 1.0 : 0.0) != 0.0; }
    bool has(const std::string &key) const { return num.count(key) || str.count(key); }
    std::string text(const std::string &key, const std::string &fallback = "") const {
        auto it = str.find(key);
        return it == str.end() ? fallback : it->second;
    }
    void set(const std::string &key, double value) { num[key] = value; }
    void set(const std::string &key, bool value) { num[key] = value ? 1.0 : 0.0; }
    void set(const std::string &key, const char *value) { str[key] = value; }
    void set(const std::string &key, const std::string &value) { str[key] = value; }
};

inline const std::string FOCUS_FACE = "face", FOCUS_SALIENT = "salient", FOCUS_FRAME = "frame";
inline const std::string SUBJECT_PEOPLE = "people", SUBJECT_OBJECT = "object", SUBJECT_SCENE = "scene";

bool isMomentFamily(const std::string &family);

struct ShootProfile {
    std::string key, label, family;
    std::string subject = SUBJECT_PEOPLE, focusRegion = FOCUS_FACE;
    double eyeWeight = 1.0, eyeFloorScale = 1.0;
    bool closedEyesOk = false, gazeMatters = true;
    double focusFloorScale = 1.0, subjectSharpScale = 1.0;
    bool tackSharp = false;
    double groupGapScale = 1.0, groupSimilarityScale = 1.0;
    bool requireSamePeople = true;
    std::vector<std::pair<std::string, double>> weights;
    bool allowSingleBest = true, motionTolerant = false, groupMotion = false, lowLightTolerant = false;

    bool isPeople() const { return subject == SUBJECT_PEOPLE; }
    double weight(const std::string &name, double fallback = 0.0) const {
        for (const auto &[k, v] : weights)
            if (k == name) return v;
        return fallback;
    }
};

const ShootProfile &profileFor(const std::string &shootType);

constexpr double COSINE_CEILING = 0.975;
constexpr double CRISP_SUBJECT = 0.70;

Knobs tuneFocus(const Knobs &knobs, const ShootProfile &profile);
Knobs tuneBlink(const Knobs &knobs, const ShootProfile &profile);
Knobs tuneDuplicates(const Knobs &knobs, const ShootProfile &profile);
double effectiveSubjectSharp(const FrameRecord &frame, const ShootProfile &profile);
bool subjectFound(const FrameRecord &frame, const ShootProfile &profile);
bool subjectFocusMissed(const FrameRecord &frame, const ShootProfile &profile);

// personal.PersonalTuning: learned on a PC from the photographer's corrections. The phone
// has none, so it is always the desktop's NEUTRAL.
struct PersonalTuning {
    double focusScale = 1.0, eyeShift = 0.0;
    std::vector<double> rankWeights;
};

std::string normalizeIntensity(const std::string &value);
bool eyesOnByDefault(const std::string &shootType);

struct CullMetrics {
    std::string duplicates = "moderate", blinks = "moderate", focus = "moderate", shootType;
    bool detectDuplicates = true;
    bool detectEyes = true;
    bool detectBlur = true, detectHighlights = true;
    PersonalTuning personal;

    // CullMetrics(...).__post_init__; detectEyes -1 = None (the category's default).
    static CullMetrics make(const std::string &duplicates = "moderate", const std::string &blinks = "moderate",
                            const std::string &focus = "moderate", const std::string &shootType = "",
                            bool detectDuplicates = true, int detectEyes = -1, bool detectBlur = true,
                            bool detectHighlights = true);
    // The profile with the closed-eyes switch applied (metrics._profile).
    ShootProfile profile() const;
};

const CullMetrics &defaultMetrics();
Knobs duplicateKnobs(const CullMetrics *metrics);
Knobs blinkKnobs(const CullMetrics *metrics);
Knobs focusKnobs(const CullMetrics *metrics);

}  // namespace fpk::cull
