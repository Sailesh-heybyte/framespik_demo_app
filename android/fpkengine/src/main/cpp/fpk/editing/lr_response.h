// Lightroom's measured colour response, composed into one table per edit.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "adobe_tables.h"
#include "curves.h"

namespace fpk::edit {

struct Stage {
    enum class Kind { Slider, Grade, Wheel, Balance, Blend };
    Kind kind = Kind::Slider;
    std::string key;
    double value = 0;
    std::string region;
    double hue = 0;
    double sat = 0;
    double lum = 0;
    double shift = 0;
    bool hasTag = false;
    std::string tag;
    double tagN = 0;
    bool hasSplits = false;
    double splits[3]{};
};

struct ResponseView {
    bool present = false;
    std::string space = "srgb";
    int levels = 0;
};

// load() is None when the tables are not in the blob: present is false.
// space() is that working space, or "srgb" when load() is None.
// lrResponseForget() is Python forget(). It drops the cached response, preset tables, and composed LUTs.
ResponseView load();
std::string space();
void lrResponseForget();

// Names grade.cpp and edit_api.cpp already call. load/space/forget are the Python names.
inline ResponseView responseView() { return load(); }
inline std::string responseSpace() { return space(); }
void forgetResponse();

std::string groupKey(const std::string &group, const std::vector<Stage> &stages,
                     const std::map<std::string, CurvePoints> *curves = nullptr);
// finish_identity(wheels, scale). wheels is regions (sorted by name inside), blend, balance.
// hasWheels false is wheels None. Hue is not scaled; sat and lum are.
std::vector<Stage> finishIdentity(const std::map<std::string, std::vector<double>> *regions, double blend, double balance,
                                  bool hasWheels, double scale);

std::optional<BakedLut> groupTable(const std::string &group, const std::vector<Stage> &stages,
                                   const std::map<std::string, CurvePoints> *curves = nullptr);
std::optional<BakedLut> compose(const std::vector<Stage> &stages);

std::vector<Stage> hslStages(const std::map<std::string, std::vector<double>> *hsl, double scale);
std::vector<Stage> lightStages(const std::map<std::string, double> &amount, const std::vector<double> *cal,
                               const std::map<std::string, std::vector<double>> *hsl, double scale);
std::vector<Stage> toneStages(const std::map<std::string, double> &amount, const std::vector<int> *para, double *key,
                              double *highlights);
// colour_stages(amount, hsl, wheels, scale). hsl is unused in the Python body.
// regions is wheels['regions'] in insertion order, not sorted. hasWheels false is wheels None.
// amount is accepted and unused, matching the Python signature.
std::vector<Stage> colourStages(const std::map<std::string, double> &amount,
                                const std::vector<std::pair<std::string, std::vector<double>>> *regions, double blend,
                                double balance, bool hasWheels, double scale);

double pictureKey(const cv::Mat &srgb, double exposure = 0.0);
double pictureHighlights(const cv::Mat &srgb, double exposure = 0.0);
bool handles(const std::vector<Stage> &stages);

}  // namespace fpk::edit
