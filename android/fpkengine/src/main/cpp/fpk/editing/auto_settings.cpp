// auto_settings.py auto_values (1917) in the EDIT_CALLGRAPH order:
// camera exposure, read scene, scene map, event memory, balance, tone,
// colour, polish, style, the natural render check, subject masks, then the
// place-colour and finish steps that live in this file (1830 and 1623).
#pragma STDC FP_CONTRACT OFF

#include "auto_settings.h"

#include "pending/auto_settings_api.h"

#include "auto_balance.h"
#include "auto_colour.h"
#include "auto_polish.h"
#include "auto_scene_notes.h"
#include "edit_styles.h"
#include "exif_read.h"
#include "grade.h"
#include "npy.h"
#include "panel.h"
#include "pil_image.h"
#include "pyjson.h"
#include "scene_map.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fpk::edit {

namespace {

using Json = fpk::editjson::Json;

const char *kProfileKeys[] = {"profile", "profileOn", "profileAmount"};
const char *kPeopleScenes[] = {"portrait", "group", "backlit"};
const char *kSkinBands[] = {"red", "orange", "yellow"};
const char *kPlaceNames[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const double kPlaceCentres[] = {0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 275.0, 315.0};
const char *kBands[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const double kBandStart[] = {345, 18, 42, 75, 150, 200, 255, 310};
const double kBandEnd[] = {18, 42, 75, 150, 200, 255, 310, 345};
constexpr double kPlaceKeep = 0.85;
constexpr double kPlaceTurn = 6.0;

std::string &boundEvent() {
    static std::string dir;
    return dir;
}

bool &boundOn() {
    static bool on = false;
    return on;
}

bool notPorted(const std::exception &ex) {
    const char *text = ex.what();
    return text != nullptr && std::strncmp(text, "NOT-PORTED:", 11) == 0;
}

double pyMod(double value, double divisor) {
    double wrapped = std::fmod(value, divisor);
    if (wrapped < 0.0) wrapped += divisor;
    return wrapped;
}

float pyModF(float value, float divisor) {
    float wrapped = std::fmod(value, divisor);
    if (wrapped < 0.f) wrapped += divisor;
    return wrapped;
}

int pyTrunc(double value) {
    if (!std::isfinite(value) || value >= 2147483648.0 || value <= -2147483649.0)
        throw std::overflow_error("OverflowError: int() out of range");
    return static_cast<int>(value);
}

long long asInt64(double value) {
    if (!std::isfinite(value) || value >= 9223372036854775808.0 || value <= -9223372036854775808.0)
        throw std::runtime_error("NOT-PORTED: slider does not fit in int64");
    return static_cast<long long>(value);
}

std::string fileNameOf(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool isObject(const Json &node) { return node.type == Json::Type::Object; }
bool isNumber(const Json &node) { return node.type == Json::Type::Number; }
bool isString(const Json &node) { return node.type == Json::Type::String; }

const Json *findKey(const Json &obj, const std::string &key) {
    if (!isObject(obj)) return nullptr;
    for (const auto &item : obj.o)
        if (item.first == key) return &item.second;
    return nullptr;
}

void setKey(Json &obj, const std::string &key, Json value) {
    if (obj.type != Json::Type::Object) obj.type = Json::Type::Object;
    for (auto &item : obj.o) {
        if (item.first == key) {
            item.second = std::move(value);
            return;
        }
    }
    obj.o.emplace_back(key, std::move(value));
}

Json jStr(const std::string &text) {
    Json node;
    node.type = Json::Type::String;
    node.s = text;
    return node;
}

Json jBool(bool value) {
    Json node;
    node.type = Json::Type::Bool;
    node.b = value;
    return node;
}

Json jNull() {
    Json node;
    node.type = Json::Type::Null;
    return node;
}

bool truthy(const Json *node) {
    if (node == nullptr) return false;
    switch (node->type) {
    case Json::Type::Null:
        return false;
    case Json::Type::Bool:
        return node->b;
    case Json::Type::Number:
        return node->n != 0.0;
    case Json::Type::String:
        return !node->s.empty();
    case Json::Type::Array:
        return !node->a.empty();
    case Json::Type::Object:
        return !node->o.empty();
    }
    return false;
}

double numberOr(const Json &obj, const std::string &key, double fallback) {
    const Json *node = findKey(obj, key);
    if (!node || !isNumber(*node) || node->n == 0.0) return fallback;
    return node->n;
}

long long intOr(const Json &obj, const std::string &key, long long fallback) {
    const Json *node = findKey(obj, key);
    if (!node || !isNumber(*node) || node->n == 0.0) return fallback;
    return asInt64(node->n);
}

bool hasTag(const std::vector<std::string> &tags, const std::string &name) {
    return std::find(tags.begin(), tags.end(), name) != tags.end();
}

bool peopleScene(const std::string &scene) {
    for (const char *name : kPeopleScenes)
        if (scene == name) return true;
    return false;
}

bool skinBand(const std::string &band) {
    for (const char *name : kSkinBands)
        if (band == name) return true;
    return false;
}

cv::Mat rgb8Of(const fpk::img::PilImage &image) {
    const int width = image.width();
    const int height = image.height();
    const std::vector<uint8_t> bytes = image.packed();
    if (width < 0 || height < 0 || bytes.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3)
        throw std::runtime_error("NOT-PORTED: work image is not packed RGB");
    cv::Mat mat(height, width, CV_8UC3);
    if (!bytes.empty()) std::memcpy(mat.data, bytes.data(), bytes.size());
    return mat;
}

cv::Mat unitFromU8(const cv::Mat &image) {
    if (image.type() != CV_8UC3) throw std::runtime_error("NOT-PORTED: graded image is not uint8 RGB");
    cv::Mat out(image.rows, image.cols, CV_32FC3);
    for (int y = 0; y < image.rows; ++y) {
        const cv::Vec3b *in = image.ptr<cv::Vec3b>(y);
        cv::Vec3f *row = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < image.cols; ++x)
            for (int c = 0; c < 3; ++c) row[x][c] = static_cast<float>(in[x][c]) / 255.0f;
    }
    return out;
}

float mean3(float r, float g, float b) {
    float sum = -0.0f;
    sum = sum + r;
    sum = sum + g;
    sum = sum + b;
    return sum / 3.0f;
}

cv::Mat channelMean(const cv::Mat &rgb) {
    cv::Mat grey(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *out = grey.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) out[x] = mean3(in[x][0], in[x][1], in[x][2]);
    }
    return grey;
}

cv::Mat channelMax(const cv::Mat &rgb) {
    cv::Mat peak(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *out = peak.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) out[x] = std::max(in[x][0], std::max(in[x][1], in[x][2]));
    }
    return peak;
}

double boolMean(const cv::Mat &flags) {
    const double n = static_cast<double>(flags.total());
    if (n == 0.0) return 0.0;
    std::uint64_t count = 0;
    for (int y = 0; y < flags.rows; ++y) {
        const uint8_t *row = flags.ptr<uint8_t>(y);
        for (int x = 0; x < flags.cols; ++x) count += row[x] ? 1 : 0;
    }
    return static_cast<double>(count) / n;
}

std::uint64_t maskCount(const cv::Mat &flags) {
    std::uint64_t count = 0;
    for (int y = 0; y < flags.rows; ++y) {
        const uint8_t *row = flags.ptr<uint8_t>(y);
        for (int x = 0; x < flags.cols; ++x) count += row[x] ? 1 : 0;
    }
    return count;
}

bool maskAny(const cv::Mat &flags) { return maskCount(flags) > 0; }

float percentileF32(const float *data, std::size_t n, double qPercent) {
    if (n == 0) throw std::runtime_error("percentile of an empty array");
    std::vector<float> sorted(data, data + n);
    std::sort(sorted.begin(), sorted.end());
    const double index = static_cast<double>(n - 1) * (qPercent / 100.0);
    std::size_t previous = 0;
    std::size_t next = 0;
    if (index >= static_cast<double>(n - 1)) previous = next = n - 1;
    else if (index < 0.0) previous = next = 0;
    else {
        previous = static_cast<std::size_t>(std::floor(index));
        next = previous + 1;
    }
    const float left = sorted[previous];
    const float right = sorted[next];
    const float diff = right - left;
    const double gamma = index - static_cast<double>(previous);
    float result = left + diff * static_cast<float>(gamma);
    if (gamma >= 0.5) result = right - diff * static_cast<float>(1.0 - gamma);
    return result;
}

std::vector<float> flattenF32(const cv::Mat &image) {
    std::vector<float> values;
    values.reserve(static_cast<std::size_t>(image.total()));
    if (image.type() == CV_32F) {
        for (int y = 0; y < image.rows; ++y) {
            const float *row = image.ptr<float>(y);
            values.insert(values.end(), row, row + image.cols);
        }
    }
    return values;
}

float percentileOf(const cv::Mat &image, double q) {
    const std::vector<float> values = flattenF32(image);
    return percentileF32(values.data(), values.size(), q);
}

std::vector<float> gather(const cv::Mat &plane, const cv::Mat &mask) {
    std::vector<float> values;
    for (int y = 0; y < plane.rows; ++y) {
        const float *row = plane.ptr<float>(y);
        const uint8_t *keep = mask.ptr<uint8_t>(y);
        for (int x = 0; x < plane.cols; ++x)
            if (keep[x]) values.push_back(row[x]);
    }
    return values;
}

double meanWidened(const std::vector<float> &values) {
    if (values.empty()) throw std::runtime_error("NOT-PORTED: mean of an empty mask");
    return static_cast<double>(fpk::npy::meanF32(values));
}

cv::Mat planeOf(const cv::Mat &lab, int channel) {
    cv::Mat plane(lab.rows, lab.cols, CV_32F);
    for (int y = 0; y < lab.rows; ++y) {
        const cv::Vec3f *in = lab.ptr<cv::Vec3f>(y);
        float *out = plane.ptr<float>(y);
        for (int x = 0; x < lab.cols; ++x) out[x] = in[x][channel];
    }
    return plane;
}

double maskedMean(const cv::Mat &lab, int channel, const cv::Mat &mask) {
    return meanWidened(gather(planeOf(lab, channel), mask));
}

double hypotMean(const cv::Mat &lab) {
    std::vector<float> values;
    values.reserve(static_cast<std::size_t>(lab.total()));
    for (int y = 0; y < lab.rows; ++y) {
        const cv::Vec3f *row = lab.ptr<cv::Vec3f>(y);
        for (int x = 0; x < lab.cols; ++x) values.push_back(std::hypot(row[x][1], row[x][2]));
    }
    return meanWidened(values);
}

double hypotMean(const cv::Mat &lab, const cv::Mat &mask) {
    std::vector<float> values;
    for (int y = 0; y < lab.rows; ++y) {
        const cv::Vec3f *row = lab.ptr<cv::Vec3f>(y);
        const uint8_t *keep = mask.ptr<uint8_t>(y);
        for (int x = 0; x < lab.cols; ++x)
            if (keep[x]) values.push_back(std::hypot(row[x][1], row[x][2]));
    }
    return meanWidened(values);
}

cv::Mat paint(const cv::Mat &image, const Json &panel) {
    const EngineInputs inputs = panelToEngine(panel);
    return unitFromU8(applyGrade(image, inputs.grade, inputs.curve, inputs.develop, 0));
}

Json slidersToJson(const PanelValues &values) {
    Json out;
    out.type = Json::Type::Object;
    for (const auto &item : values) {
        if (item.second.isInt) out.o.emplace_back(item.first, jsonInt(asInt64(item.second.n)));
        else out.o.emplace_back(item.first, jsonFloat(item.second.n));
    }
    return out;
}

PanelValues slidersFromJson(const Json &values) {
    if (!isObject(values)) throw std::runtime_error("NOT-PORTED: slider dict is not an object");
    PanelValues out;
    for (const auto &item : values.o) {
        if (!isNumber(item.second)) throw std::runtime_error("NOT-PORTED: slider is not a number");
        out.push_back({item.first, PanelNumber{item.second.n, !item.second.s.empty()}});
    }
    return out;
}

Json hslToJson(const Hsl &hsl) {
    Json out;
    out.type = Json::Type::Object;
    for (const auto &item : hsl) {
        Json row;
        row.type = Json::Type::Object;
        row.o.emplace_back("hue", jsonInt(item.second.hue));
        row.o.emplace_back("saturation", jsonInt(item.second.saturation));
        row.o.emplace_back("luminance", jsonInt(item.second.luminance));
        out.o.emplace_back(item.first, std::move(row));
    }
    return out;
}

Hsl hslFromJson(const Json &node) {
    Hsl hsl;
    if (!isObject(node)) return hsl;
    for (const auto &item : node.o) {
        if (!isObject(item.second)) continue;
        HslRow row;
        const Json *hue = findKey(item.second, "hue");
        const Json *saturation = findKey(item.second, "saturation");
        const Json *luminance = findKey(item.second, "luminance");
        if (hue && isNumber(*hue)) row.hue = pyTrunc(hue->n);
        if (saturation && isNumber(*saturation)) row.saturation = pyTrunc(saturation->n);
        if (luminance && isNumber(*luminance)) row.luminance = pyTrunc(luminance->n);
        hsl.push_back({item.first, row});
    }
    return hsl;
}

void setSlider(PanelValues &values, const std::string &key, PanelNumber number) {
    for (auto &item : values) {
        if (item.first == key) {
            item.second = number;
            return;
        }
    }
    values.push_back({key, number});
}

PanelNumber sliderOr(const PanelValues &values, const std::string &key, PanelNumber fallback) {
    for (const auto &item : values)
        if (item.first == key) return item.second;
    return fallback;
}

bool sliderTruthy(const PanelNumber &number) { return number.n != 0.0; }

void clampContrast(PanelValues &values) {
    const double raw = sliderOr(values, "contrast", PanelNumber{0, true}).n;
    const double clamped = std::max(-4.0, std::min(18.0, raw));
    setSlider(values, "contrast", PanelNumber{static_cast<double>(asInt64(clamped)), true});
}

void clampExposure(PanelValues &values, double opening) {
    const double current = sliderOr(values, "exposure", PanelNumber{0, true}).n;
    if (current < opening) setSlider(values, "exposure", PanelNumber{fpk::edit::round(opening, 1), false});
}

SceneReading readingOf(const SceneView &view) {
    SceneReading reading;
    reading.scene = view.scene;
    reading.tags = view.tags;
    reading.faces = view.faces;
    reading.hasFaceLight = view.hasFaceLight;
    reading.faceLight = view.faceLight;
    reading.key = view.key;
    reading.hasIso = view.hasIso;
    reading.iso = view.iso;
    reading.light = view.light;
    reading.dominant = view.dominant;
    return reading;
}

Json pyToEdit(const PyJson &node);

Json pyToEdit(const PyJson &node) {
    Json out;
    switch (node.kind) {
    case Kind::Null:
        out.type = Json::Type::Null;
        break;
    case Kind::Bool:
        out.type = Json::Type::Bool;
        out.b = node.b;
        break;
    case Kind::Int: {
        std::size_t used = 0;
        long long value = 0;
        try {
            value = std::stoll(node.i, &used, 10);
        } catch (const std::exception &) {
            throw std::runtime_error("NOT-PORTED: event-memory int is not int64");
        }
        if (used != node.i.size()) throw std::runtime_error("NOT-PORTED: event-memory int is not int64");
        out = jsonInt(value);
        break;
    }
    case Kind::Float:
        out = jsonFloat(node.f);
        break;
    case Kind::String:
        out = jStr(node.s);
        break;
    case Kind::Array:
        out.type = Json::Type::Array;
        for (const PyJson &item : node.a) out.a.push_back(pyToEdit(item));
        break;
    case Kind::Object:
        out.type = Json::Type::Object;
        for (const auto &item : node.o) {
            if (item.first.kind != Kind::String) throw std::runtime_error("NOT-PORTED: event-memory key is not a string");
            out.o.emplace_back(item.first.s, pyToEdit(item.second));
        }
        break;
    }
    return out;
}

PyJson editToPy(const Json &node) {
    switch (node.type) {
    case Json::Type::Null:
        return pyNull();
    case Json::Type::Bool:
        return pyBool(node.b);
    case Json::Type::Number:
        if (!node.s.empty()) return pyInt(node.s);
        return pyFloat(node.n);
    case Json::Type::String:
        return pyStr(node.s);
    case Json::Type::Array: {
        std::vector<PyJson> items;
        for (const Json &item : node.a) items.push_back(editToPy(item));
        return pyArr(std::move(items));
    }
    case Json::Type::Object: {
        std::vector<std::pair<std::string, PyJson>> items;
        for (const auto &item : node.o) items.emplace_back(item.first, editToPy(item.second));
        return pyObj(std::move(items));
    }
    }
    return pyNull();
}

std::optional<double> pythonTimestamp(const fpk::img::ShotTime &captured) {
    std::tm when{};
    when.tm_year = captured.year - 1900;
    when.tm_mon = captured.month - 1;
    when.tm_mday = captured.day;
    when.tm_hour = captured.hour;
    when.tm_min = captured.minute;
    when.tm_sec = captured.second;
    when.tm_isdst = -1;
    errno = 0;
    const std::time_t seconds = std::mktime(&when);
    if (seconds == static_cast<std::time_t>(-1) && errno != 0) return std::nullopt;
    return static_cast<double>(seconds) + static_cast<double>(captured.micro) / 1000000.0;
}

std::pair<std::optional<double>, std::optional<double>> shotOf(const std::string &path) {
    fpk::img::ExifFields exif;
    try {
        exif = fpk::img::readExif(path);
    } catch (const std::exception &) {
        return {std::nullopt, std::nullopt};
    }
    std::optional<double> iso;
    if (exif.iso && *exif.iso != 0.0) iso = *exif.iso;
    std::optional<double> stamp;
    if (exif.capturedAt) stamp = pythonTimestamp(*exif.capturedAt);
    return {iso, stamp};
}

cv::Mat skinPixels(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &boxes) {
    if (boxes.empty()) return {};
    const cv::Mat light = channelMean(rgb);
    cv::Mat mask(rgb.rows, rgb.cols, CV_8U, cv::Scalar(0));
    for (const std::array<int, 4> &box : boxes) {
        const int x = box[0], y = box[1], w = box[2], h = box[3];
        if (w < 6 || h < 6) continue;
        cv::Mat region(rgb.rows, rgb.cols, CV_8U, cv::Scalar(0));
        const int cx = pyTrunc(static_cast<double>(x) + static_cast<double>(w) / 2.0);
        const int cy = pyTrunc(static_cast<double>(y) + static_cast<double>(h) * 0.56);
        const int ax = std::max(2, pyTrunc(static_cast<double>(w) * 0.30));
        const int ay = std::max(2, pyTrunc(static_cast<double>(h) * 0.34));
        cv::ellipse(region, cv::Point(cx, cy), cv::Size(ax, ay), 0, 0, 360, cv::Scalar(1), -1, cv::LINE_8);
        if (maskCount(region) < 12) continue;
        const std::vector<float> values = gather(light, region);
        const float low = percentileF32(values.data(), values.size(), 25);
        const float high = percentileF32(values.data(), values.size(), 92);
        for (int row = 0; row < rgb.rows; ++row) {
            const uint8_t *inside = region.ptr<uint8_t>(row);
            const float *tone = light.ptr<float>(row);
            uint8_t *out = mask.ptr<uint8_t>(row);
            for (int col = 0; col < rgb.cols; ++col)
                if (inside[col] && tone[col] >= low && tone[col] <= high) out[col] = 1;
        }
    }
    return maskCount(mask) >= 12 ? mask : cv::Mat();
}

cv::Mat faceMaskOf(const cv::Mat &rgb, const std::vector<std::array<int, 4>> &boxes) {
    if (boxes.empty()) return {};
    cv::Mat mask(rgb.rows, rgb.cols, CV_8U, cv::Scalar(0));
    for (const std::array<int, 4> &box : boxes) {
        const int x = box[0], y = box[1], w = box[2], h = box[3];
        int y0 = y + h / 5;
        int y1 = y + h - h / 5;
        int x0 = x + w / 5;
        int x1 = x + w - w / 5;
        if (y0 < 0) y0 = 0;
        if (x0 < 0) x0 = 0;
        if (y1 > rgb.rows) y1 = rgb.rows;
        if (x1 > rgb.cols) x1 = rgb.cols;
        for (int row = y0; row < y1; ++row) {
            uint8_t *out = mask.ptr<uint8_t>(row);
            for (int col = x0; col < x1; ++col) out[col] = 1;
        }
    }
    return mask;
}

std::optional<SceneMap> readMap(const fpk::img::PilImage &image, const std::vector<std::array<int, 4>> &faces,
                                const std::string &path, const std::string *eventDir) {
    try {
        if (image.width() == 0) throw std::runtime_error("ZeroDivisionError: float division by zero");
        fpk::img::PilImage preview = image.copy();
        preview.thumbnail(512, 512, fpk::img::Filter::Bilinear);
        const double scale = static_cast<double>(preview.width()) / static_cast<double>(image.width());
        std::vector<cv::Rect> scaled;
        scaled.reserve(faces.size());
        for (const std::array<int, 4> &box : faces) {
            const int x = pyTrunc(static_cast<double>(box[0]) * scale);
            const int y = pyTrunc(static_cast<double>(box[1]) * scale);
            const int w = std::max(1, pyTrunc(static_cast<double>(box[2]) * scale));
            const int h = std::max(1, pyTrunc(static_cast<double>(box[3]) * scale));
            scaled.emplace_back(x, y, w, h);
        }
        return read(rgb8Of(preview), &scaled, &path, eventDir, nullptr);
    } catch (const std::exception &ex) {
        if (notPorted(ex)) throw;
        return std::nullopt;
    }
}

const Region *regionNamed(const SceneMap &found, const std::string &name) {
    for (const auto &item : found.regions)
        if (item.first == name) return &item.second;
    throw std::runtime_error("KeyError: " + name);
}

cv::Mat maskAt(const SceneMap &found, const std::string &name, int height, int width) {
    const auto it = found.masks.find(name);
    if (it == found.masks.end()) throw std::runtime_error("KeyError: " + name);
    cv::Mat source = it->second;
    if (source.type() != CV_32F) {
        cv::Mat converted;
        source.convertTo(converted, CV_32F);
        source = converted;
    }
    cv::Mat out;
    cv::resize(source, out, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
    return out;
}

cv::Mat above(const cv::Mat &plane, float limit, bool strictGreater) {
    cv::Mat out(plane.rows, plane.cols, CV_8U);
    for (int y = 0; y < plane.rows; ++y) {
        const float *in = plane.ptr<float>(y);
        uint8_t *row = out.ptr<uint8_t>(y);
        for (int x = 0; x < plane.cols; ++x) row[x] = (strictGreater ? in[x] > limit : in[x] >= limit) ? 1 : 0;
    }
    return out;
}

cv::Mat below(const cv::Mat &plane, float limit, bool strict) {
    cv::Mat out(plane.rows, plane.cols, CV_8U);
    for (int y = 0; y < plane.rows; ++y) {
        const float *in = plane.ptr<float>(y);
        uint8_t *row = out.ptr<uint8_t>(y);
        for (int x = 0; x < plane.cols; ++x) row[x] = (strict ? in[x] < limit : in[x] <= limit) ? 1 : 0;
    }
    return out;
}

cv::Mat combineAnd(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_8U);
    for (int y = 0; y < a.rows; ++y) {
        const uint8_t *ar = a.ptr<uint8_t>(y);
        const uint8_t *br = b.ptr<uint8_t>(y);
        uint8_t *row = out.ptr<uint8_t>(y);
        for (int x = 0; x < a.cols; ++x) row[x] = (ar[x] && br[x]) ? 1 : 0;
    }
    return out;
}

cv::Mat combineOr(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_8U);
    for (int y = 0; y < a.rows; ++y) {
        const uint8_t *ar = a.ptr<uint8_t>(y);
        const uint8_t *br = b.ptr<uint8_t>(y);
        uint8_t *row = out.ptr<uint8_t>(y);
        for (int x = 0; x < a.cols; ++x) row[x] = (ar[x] || br[x]) ? 1 : 0;
    }
    return out;
}

cv::Mat combineNot(const cv::Mat &a, const cv::Mat &b) {
    cv::Mat out(a.rows, a.cols, CV_8U);
    for (int y = 0; y < a.rows; ++y) {
        const uint8_t *ar = a.ptr<uint8_t>(y);
        const uint8_t *br = b.ptr<uint8_t>(y);
        uint8_t *row = out.ptr<uint8_t>(y);
        for (int x = 0; x < a.cols; ++x) row[x] = (ar[x] && !br[x]) ? 1 : 0;
    }
    return out;
}

cv::Mat thresholdMask(const cv::Mat &plane) {
    return above(plane, static_cast<float>(0.45), true);
}

double regionFade(double share) {
    if (share <= 0.02) return 0.0;
    if (share >= 0.08) return 1.0;
    return (share - 0.02) / 0.06;
}

bool inBand(double hue, double start, double end) {
    if (start <= end) return hue >= start && hue < end;
    return hue >= start || hue < end;
}

std::string labBand(double hue) {
    for (int i = 0; i < 8; ++i)
        if (inBand(hue, kBandStart[i], kBandEnd[i])) return kBands[i];
    return "red";
}

void mergeHsl(Hsl &hsl, const std::string &band, int hue, int saturation, int luminance) {
    HslRow *row = nullptr;
    for (auto &item : hsl)
        if (item.first == band) row = &item.second;
    if (row == nullptr) {
        hsl.push_back({band, HslRow{}});
        row = &hsl.back().second;
    }
    auto clamp = [](int value) { return std::max(-100, std::min(100, value)); };
    row->hue = clamp(row->hue + hue);
    row->saturation = clamp(row->saturation + saturation);
    row->luminance = clamp(row->luminance + luminance);
}

Json boundsOf(const cv::Mat &mask) {
    int minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool any = false;
    for (int y = 0; y < mask.rows; ++y) {
        const float *row = mask.ptr<float>(y);
        for (int x = 0; x < mask.cols; ++x) {
            if (!(row[x] > static_cast<float>(0.45))) continue;
            if (!any) {
                minX = maxX = x;
                minY = maxY = y;
                any = true;
            } else {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
            }
        }
    }
    if (!any) return jNull();
    Json box;
    box.type = Json::Type::Object;
    const double width = static_cast<double>(mask.cols);
    const double height = static_cast<double>(mask.rows);
    box.o.emplace_back("left", jsonFloat(fpk::edit::round(static_cast<double>(minX) / width, 4)));
    box.o.emplace_back("top", jsonFloat(fpk::edit::round(static_cast<double>(minY) / height, 4)));
    box.o.emplace_back("right", jsonFloat(fpk::edit::round(static_cast<double>(maxX + 1) / width, 4)));
    box.o.emplace_back("bottom", jsonFloat(fpk::edit::round(static_cast<double>(maxY + 1) / height, 4)));
    box.o.emplace_back("feather", jsonInt(70));
    return box;
}

cv::Mat floatOfMask(const cv::Mat &mask) {
    cv::Mat out(mask.rows, mask.cols, CV_32F);
    for (int y = 0; y < mask.rows; ++y) {
        const uint8_t *in = mask.ptr<uint8_t>(y);
        float *row = out.ptr<float>(y);
        for (int x = 0; x < mask.cols; ++x) row[x] = in[x] ? 1.f : 0.f;
    }
    return out;
}

float clip01(float value) {
    if (value < 0.f) return 0.f;
    if (value > 1.f) return 1.f;
    return value;
}

double stillClipped(const cv::Mat &shown, const cv::Mat &newly, int highlights) {
    const cv::Mat peak = channelMax(shown);
    std::uint64_t hit = 0;
    std::uint64_t total = 0;
    const float scaleHighlight = static_cast<float>(static_cast<double>(highlights) / 100.0);
    const float lobeScale = static_cast<float>(0.35);
    const float gain = static_cast<float>(1.8);
    const float bias = static_cast<float>(0.8);
    const float floor = static_cast<float>(1e-3);
    const float white = static_cast<float>(254.0 / 255.0);
    for (int y = 0; y < shown.rows; ++y) {
        const cv::Vec3f *pixel = shown.ptr<cv::Vec3f>(y);
        const float *hi = peak.ptr<float>(y);
        const uint8_t *keep = newly.ptr<uint8_t>(y);
        for (int x = 0; x < shown.cols; ++x) {
            if (!keep[x]) continue;
            ++total;
            // np.clip(shown, 0, 1).mean(axis=2): clip each channel, then the float32 mean of three.
            const float clipped = mean3(clip01(pixel[x][0]), clip01(pixel[x][1]), clip01(pixel[x][2]));
            float lobe = clipped * gain - bias;
            if (lobe < 0.f) lobe = 0.f;
            if (lobe > 1.f) lobe = 1.f;
            float scaled = clipped + scaleHighlight * lobeScale * lobe;
            if (scaled < 0.f) scaled = 0.f;
            if (scaled > 1.f) scaled = 1.f;
            const float base = std::max(clipped, floor);
            if (hi[x] * (scaled / base) >= white) ++hit;
        }
    }
    const double denom = std::max(1.0, static_cast<double>(total));
    return static_cast<double>(hit) / denom;
}

void foliageHsl(const SceneMap &found, Hsl &hsl, double frameChroma) {
    const Region &region = *regionNamed(found, "foliage");
    const double weight = regionFade(region.share) * region.confidence;
    if (weight <= 0.0 || region.source != "colour") return;
    const double chroma = std::hypot(region.a, region.b);
    if (region.share > 0.0 && chroma >= frameChroma + 15.0) {
        const double xp[2] = {15.0, 30.0};
        const double fp[2] = {8.0, 15.0};
        const int hue = -fpk::edit::roundInt(fpk::npy::interp(chroma - frameChroma, xp, fp));
        mergeHsl(hsl, "green", fpk::edit::roundInt(static_cast<double>(hue) * weight), fpk::edit::roundInt(-10.0 * weight), 0);
        mergeHsl(hsl, "yellow", fpk::edit::roundInt(-5.0 * weight), 0, 0);
    } else if (chroma < 18.0) {
        mergeHsl(hsl, "green", 0, fpk::edit::roundInt(8.0 * weight), 0);
    }
}

void clash(const SceneMap &found, const std::vector<std::array<int, 4>> &boxes, int height, int width, Hsl &hsl) {
    if (boxes.empty()) return;
    cv::Mat near(height, width, CV_8U, cv::Scalar(0));
    for (const std::array<int, 4> &box : boxes) {
        const int pad = box[3];
        cv::rectangle(near, cv::Point(std::max(0, box[0] - pad), std::max(0, box[1] - pad)),
                      cv::Point(std::min(width, box[0] + box[2] + pad), std::min(height, box[1] + box[3] + pad)),
                      cv::Scalar(1), -1, cv::LINE_8);
    }
    const cv::Mat foliage = thresholdMask(maskAt(found, "foliage", height, width));
    const cv::Mat other = thresholdMask(maskAt(found, "other", height, width));
    const cv::Mat foliageNear = combineAnd(foliage, near);
    const Region &leaves = *regionNamed(found, "foliage");
    if (maskAny(foliage) && leaves.confidence > 0.0 && maskAny(foliageNear) && std::hypot(leaves.a, leaves.b) >= 18.0) {
        HslRow *row = nullptr;
        for (auto &item : hsl)
            if (item.first == "green") row = &item.second;
        if (row == nullptr) {
            hsl.push_back({"green", HslRow{}});
            row = &hsl.back().second;
        }
        row->saturation = std::min(row->saturation, -10);
    }
    if (!maskAny(other)) return;
    const Region &rest = *regionNamed(found, "other");
    if (rest.share > 0.02 && rest.hue >= 285.0 && rest.hue <= 345.0 && std::hypot(rest.a, rest.b) >= 18.0 &&
        maskAny(combineAnd(other, near))) {
        HslRow *row = nullptr;
        for (auto &item : hsl)
            if (item.first == "magenta") row = &item.second;
        if (row == nullptr) {
            hsl.push_back({"magenta", HslRow{}});
            row = &hsl.back().second;
        }
        row->saturation = std::min(row->saturation, -10);
    }
}

Json regionMask(const std::string &name, const std::string &kind, Json box, int saturation, int highlights, bool withSaturation) {
    Json row;
    row.type = Json::Type::Object;
    row.o.emplace_back("name", jStr(name));
    row.o.emplace_back("kind", jStr(kind));
    row.o.emplace_back("inverted", jBool(false));
    if (name == "Sky") {
        row.o.emplace_back("zeroX", jsonFloat(0.5));
        row.o.emplace_back("zeroY", jsonFloat(0.62));
        row.o.emplace_back("fullX", jsonFloat(0.5));
        row.o.emplace_back("fullY", jsonFloat(0.0));
        row.o.emplace_back("feather", jsonInt(70));
    } else {
        for (const auto &item : box.o) row.o.push_back(item);
    }
    row.o.emplace_back("exposure", jsonInt(0));
    if (withSaturation) row.o.emplace_back("saturation", jsonInt(saturation));
    row.o.emplace_back("highlights", jsonInt(highlights));
    return row;
}

std::pair<Json, Json> regionMasks(const cv::Mat &shown, const SceneMap &found) {
    Json masks;
    masks.type = Json::Type::Array;
    Json notes;
    notes.type = Json::Type::Object;
    const Region &sky = *regionNamed(found, "sky");
    const double weight = sky.share >= 0.06 ? regionFade(std::max(sky.share, 0.06)) * sky.confidence : 0.0;
    if (sky.source == "colour" && sky.confidence >= 0.45 && weight > 0.0) {
        const double xp[2] = {60.0, 90.0};
        const double fp[2] = {15.0, 30.0};
        long long highlights = -fpk::edit::roundInt(fpk::npy::interp(sky.lightness, xp, fp));
        long long saturation = sky.b < -4.0 ? 10 : 0;
        highlights = fpk::edit::roundInt(static_cast<double>(highlights) * weight);
        saturation = fpk::edit::roundInt(static_cast<double>(saturation) * weight);
        if (highlights && sky.share > 0.0) {
            const double drop = sky.share * (std::fabs(static_cast<double>(highlights)) / 100.0) * 21.0;
            if (drop > 0.35)
                highlights = -std::max<long long>(1, fpk::edit::roundInt(std::fabs(static_cast<double>(highlights)) * 0.35 / drop));
        }
        if (highlights) {
            masks.a.push_back(regionMask("Sky", "region:sky", jNull(), static_cast<int>(saturation), static_cast<int>(highlights), true));
            Json note;
            note.type = Json::Type::Object;
            note.o.emplace_back("highlights", jsonInt(highlights));
            note.o.emplace_back("saturation", jsonInt(saturation));
            notes.o.emplace_back("sky", std::move(note));
        }
    }
    const cv::Mat labImage = lab(shown);
    const cv::Mat chromaPlane(shown.rows, shown.cols, CV_32F);
    for (int y = 0; y < shown.rows; ++y) {
        const cv::Vec3f *in = labImage.ptr<cv::Vec3f>(y);
        float *out = const_cast<cv::Mat &>(chromaPlane).ptr<float>(y);
        for (int x = 0; x < shown.cols; ++x) out[x] = std::hypot(in[x][1], in[x][2]);
    }
    const cv::Mat clothes = thresholdMask(maskAt(found, "clothes", shown.rows, shown.cols));
    const cv::Mat other = thresholdMask(maskAt(found, "other", shown.rows, shown.cols));
    const cv::Mat lightPlane = planeOf(labImage, 0);
    const cv::Mat bright = combineAnd(above(lightPlane, 75.f, true), below(chromaPlane, 12.f, true));
    cv::Mat white = combineAnd(clothes, bright);
    const cv::Mat decor = combineAnd(other, bright);
    if (boolMean(decor) >= 0.04) white = combineOr(white, decor);
    if (boolMean(white) >= 0.01) {
        const cv::Mat peak = channelMax(shown);
        const float blownAt = static_cast<float>(250.0 / 255.0);
        std::uint64_t blown = 0;
        std::uint64_t whites = 0;
        for (int y = 0; y < shown.rows; ++y) {
            const uint8_t *keep = white.ptr<uint8_t>(y);
            const float *hi = peak.ptr<float>(y);
            for (int x = 0; x < shown.cols; ++x) {
                if (!keep[x]) continue;
                ++whites;
                if (hi[x] >= blownAt) ++blown;
            }
        }
        const double clipped = whites ? static_cast<double>(blown) / static_cast<double>(whites) : 0.0;
        const long long highlights =
            clipped > 0.01 ? -fpk::edit::roundInt(std::min(4.0, clipped * 30.0)) : 0;
        const Json box = boundsOf(floatOfMask(white));
        if (highlights && box.type != Json::Type::Null) {
            masks.a.push_back(regionMask("Whites", "region:whites", box, 0, static_cast<int>(highlights), false));
            Json note;
            note.type = Json::Type::Object;
            note.o.emplace_back("highlights", jsonInt(highlights));
            notes.o.emplace_back("whites", std::move(note));
        }
    }
    return {masks, notes};
}

Json clothesRecover(const cv::Mat &before, const cv::Mat &shown, const SceneMap &found) {
    const cv::Mat clothes = thresholdMask(maskAt(found, "clothes", shown.rows, shown.cols));
    const cv::Mat other = thresholdMask(maskAt(found, "other", shown.rows, shown.cols));
    const cv::Mat skin = thresholdMask(maskAt(found, "skin", shown.rows, shown.cols));
    const cv::Mat labImage = lab(shown);
    cv::Mat colourful(shown.rows, shown.cols, CV_8U);
    for (int y = 0; y < shown.rows; ++y) {
        const cv::Vec3f *in = labImage.ptr<cv::Vec3f>(y);
        const uint8_t *rest = other.ptr<uint8_t>(y);
        uint8_t *row = colourful.ptr<uint8_t>(y);
        for (int x = 0; x < shown.cols; ++x) row[x] = (rest[x] && std::hypot(in[x][1], in[x][2]) > 45.f) ? 1 : 0;
    }
    const cv::Mat region = combineNot(combineOr(clothes, colourful), skin);
    const std::uint64_t count = maskCount(region);
    if (count < 30) return jNull();
    const cv::Mat start = channelMax(before);
    const cv::Mat end = channelMax(shown);
    const float startAt = static_cast<float>(250.0 / 255.0);
    const float endAt = static_cast<float>(254.0 / 255.0);
    cv::Mat newly(shown.rows, shown.cols, CV_8U, cv::Scalar(0));
    for (int y = 0; y < shown.rows; ++y) {
        const uint8_t *keep = region.ptr<uint8_t>(y);
        const float *a = start.ptr<float>(y);
        const float *b = end.ptr<float>(y);
        uint8_t *row = newly.ptr<uint8_t>(y);
        for (int x = 0; x < shown.cols; ++x) row[x] = (keep[x] && a[x] < startAt && b[x] >= endAt) ? 1 : 0;
    }
    if (static_cast<double>(maskCount(newly)) / static_cast<double>(count) <= 0.01) return jNull();
    int highlights = -20;
    for (int step : {-4, -8, -12, -16, -20}) {
        if (stillClipped(shown, newly, step) <= 0.5) {
            highlights = step;
            break;
        }
    }
    const int saturation = stillClipped(shown, newly, -20) > 0.5 ? -8 : 0;
    const cv::Mat cover = maskCount(clothes) >= 30 ? clothes : region;
    const Json box = boundsOf(floatOfMask(cover));
    if (box.type == Json::Type::Null) return jNull();
    return regionMask("Clothes", "region:clothes", box, saturation, highlights, true);
}

int subjectPull(const std::vector<std::array<int, 4>> &boxes, int height, int width, const SceneReading &reading) {
    if (boxes.empty() || reading.light == "stage") return 0;
    double area = 0;
    double sumX = 0;
    double sumY = 0;
    for (const std::array<int, 4> &box : boxes) {
        const double w = box[2];
        const double h = box[3];
        const double weight = w * h;
        area += weight;
        sumX += (static_cast<double>(box[0]) + w / 2.0) * weight;
        sumY += (static_cast<double>(box[1]) + h / 2.0) * weight;
    }
    if (area <= 0) return 0;
    const double centreX = sumX / area / static_cast<double>(width);
    const double centreY = sumY / area / static_cast<double>(height);
    if (std::fabs(centreX - 0.5) > 0.2 || std::fabs(centreY - 0.45) > 0.25) return 0;
    return peopleScene(reading.scene) ? -10 : -6;
}

bool personHot(const cv::Mat &shown, const SceneMap *found) {
    if (found == nullptr || regionNamed(*found, "person")->share <= 0.0) return false;
    const cv::Mat person = thresholdMask(maskAt(*found, "person", shown.rows, shown.cols));
    if (maskCount(person) < 20) return false;
    const cv::Mat peak = channelMax(shown);
    std::uint64_t hot = 0;
    std::uint64_t total = 0;
    const float limit = static_cast<float>(0.88);
    for (int y = 0; y < shown.rows; ++y) {
        const uint8_t *keep = person.ptr<uint8_t>(y);
        const float *hi = peak.ptr<float>(y);
        for (int x = 0; x < shown.cols; ++x) {
            if (!keep[x]) continue;
            ++total;
            if (hi[x] > limit) ++hot;
        }
    }
    return total && static_cast<double>(hot) / static_cast<double>(total) >= 0.05;
}

std::string capitalizeWord(std::string text) {
    for (char &ch : text)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') text[0] = static_cast<char>(text[0] - 'a' + 'A');
    return text;
}

std::string whatAutoSaw(const SceneReading &reading, const Json &notes, const SceneMap *found) {
    const std::string light = reading.light;
    std::string place = "This photo";
    if (light == "night") place = "Night";
    else if (light == "warm") place = "Tungsten";
    else if (light == "stage") place = "Stage";
    else if (light == "daylight") place = "Daylight";
    else if (light == "mixed") place = "Mixed light";
    else if (light == "sunset") place = "Sunset";
    else {
        std::string raw = !light.empty() ? light : (!reading.scene.empty() ? reading.scene : "This photo");
        for (char &ch : raw)
            if (ch == '_') ch = ' ';
        place = capitalizeWord(raw);
    }
    if (light == "night") place = "Night, tungsten";
    std::vector<std::string> bits;
    if (reading.faces) bits.push_back(reading.faces == 1 ? "1 person" : std::to_string(reading.faces) + " people");
    auto share = [&](const char *key) {
        if (found == nullptr) return 0.0;
        for (const auto &item : found->regions)
            if (item.first == key) return item.second.share;
        return 0.0;
    };
    if (!reading.faces && share("person") >= 0.02) bits.push_back("people");
    const std::pair<const char *, const char *> words[] = {
        {"clothes", "clothes"}, {"sky", "sky"}, {"foliage", "foliage"}, {"lights", "decor lights"}};
    for (const auto &word : words) {
        if (share(word.first) >= 0.04 || findKey(notes, word.first)) bits.push_back(word.second);
    }
    if (findKey(notes, "whites")) {
        bool have = false;
        for (const std::string &bit : bits)
            if (bit == "whites") have = true;
        if (!have) bits.push_back("whites");
    }
    if (bits.empty()) bits.push_back("no people");
    else if (!reading.faces) {
        bool people = false;
        for (const std::string &bit : bits)
            if (bit == "people") people = true;
        if (!people) bits.insert(bits.begin(), "no people");
    }
    std::string joined;
    for (std::size_t i = 0; i < bits.size(); ++i) {
        if (i) joined += ", ";
        joined += bits[i];
    }
    return place + ". Found: " + joined;
}

struct PlaceStats {
    double c = 0;
    double h = 0;
    double l = 0;
};

std::vector<std::pair<std::string, cv::Mat>> placePicks(const cv::Mat &rgb, const cv::Mat *person) {
    cv::Mat clipped(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *out = clipped.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = in[x][c];
                if (v < 0.f) v = 0.f;
                if (v > 1.f) v = 1.f;
                out[x][c] = v;
            }
    }
    cv::Mat hsv;
    cv::cvtColor(clipped, hsv, cv::COLOR_RGB2HSV);
    cv::Mat nearest(rgb.rows, rgb.cols, CV_32S);
    cv::Mat clear(rgb.rows, rgb.cols, CV_8U);
    const float satFloor = static_cast<float>(0.22);
    const float valLow = static_cast<float>(0.15);
    const float valHigh = static_cast<float>(0.97);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *row = hsv.ptr<cv::Vec3f>(y);
        int *pick = nearest.ptr<int>(y);
        uint8_t *ok = clear.ptr<uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const double hue = static_cast<double>(row[x][0]);
            int best = 0;
            double bestGap = 1e300;
            for (int i = 0; i < 8; ++i) {
                const double gap = std::fabs(pyMod(hue - kPlaceCentres[i] + 180.0, 360.0) - 180.0);
                if (gap < bestGap) {
                    bestGap = gap;
                    best = i;
                }
            }
            pick[x] = best;
            ok[x] = (row[x][1] >= satFloor && row[x][2] > valLow && row[x][2] < valHigh) ? 1 : 0;
        }
    }
    cv::Mat room;
    if (person == nullptr) room = cv::Mat(rgb.rows, rgb.cols, CV_8U, cv::Scalar(1));
    else room = below(*person, static_cast<float>(0.45), true);
    std::vector<std::pair<std::string, cv::Mat>> found;
    for (int index = 0; index < 8; ++index) {
        cv::Mat pick(rgb.rows, rgb.cols, CV_8U);
        for (int y = 0; y < rgb.rows; ++y) {
            const int *which = nearest.ptr<int>(y);
            const uint8_t *ok = clear.ptr<uint8_t>(y);
            const uint8_t *away = room.ptr<uint8_t>(y);
            uint8_t *row = pick.ptr<uint8_t>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                bool on = ok[x] && which[x] == index;
                if (skinBand(kPlaceNames[index])) on = on && away[x];
                row[x] = on ? 1 : 0;
            }
        }
        if (boolMean(pick) >= 0.08) found.emplace_back(kPlaceNames[index], pick);
    }
    return found;
}

PlaceStats placeStats(const cv::Mat &rgb, const cv::Mat &pick) {
    const cv::Mat labImage = lab(rgb);
    const std::vector<float> a = gather(planeOf(labImage, 1), pick);
    const std::vector<float> b = gather(planeOf(labImage, 2), pick);
    const float aMean = fpk::npy::meanF32(a);
    const float bMean = fpk::npy::meanF32(b);
    std::vector<float> chroma;
    chroma.reserve(a.size());
    for (std::size_t i = 0; i < a.size(); ++i) chroma.push_back(std::hypot(a[i], b[i]));
    const float degrees = std::atan2(bMean, aMean) * static_cast<float>(180.0 / 3.14159265358979323846);
    PlaceStats stats;
    stats.c = static_cast<double>(fpk::npy::meanF32(chroma));
    stats.h = static_cast<double>(degrees);
    stats.l = maskedMean(labImage, 0, pick);
    return stats;
}

struct PlaceMiss {
    double chroma;
    double turn;
    bool bad;
};

PlaceMiss placeMiss(const PlaceStats &now, const PlaceStats &ref, double keep, double turn) {
    const double chroma = now.c / std::max(ref.c, 1e-3);
    const double hueTurn = pyMod(now.h - ref.h + 180.0, 360.0) - 180.0;
    const bool pale = now.l - ref.l > 8.0 && chroma < 0.95;
    return {chroma, hueTurn, chroma < keep || std::fabs(hueTurn) > turn || pale};
}

std::optional<std::pair<cv::Mat, double>> whiteB(const cv::Mat &rgb) {
    const cv::Mat labImage = lab(rgb);
    const cv::Mat light = planeOf(labImage, 0);
    cv::Mat chroma(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = labImage.ptr<cv::Vec3f>(y);
        float *row = chroma.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) row[x] = std::hypot(in[x][1], in[x][2]);
    }
    const cv::Mat pick = combineAnd(above(light, 80.f, true), below(chroma, 12.f, true));
    if (boolMean(pick) < 0.02) return std::nullopt;
    return std::make_pair(pick, maskedMean(labImage, 2, pick));
}

bool backgroundReady(Json &panel, const cv::Mat *person) {
    Json masks;
    masks.type = Json::Type::Array;
    const Json *have = findKey(panel, "masks");
    if (have && have->type == Json::Type::Array) masks.a = have->a;
    bool inverted = false;
    for (const Json &mask : masks.a) {
        const Json *flag = findKey(mask, "inverted");
        if (flag && flag->type == Json::Type::Bool && flag->b) inverted = true;
    }
    if (inverted) {
        setKey(panel, "masks", masks);
        setKey(panel, "masksOn", jBool(true));
        if (!findKey(panel, "maskAmount")) setKey(panel, "maskAmount", jsonInt(100));
        return true;
    }
    if (person == nullptr || boolMean(above(*person, static_cast<float>(0.45), true)) < 0.02) return false;
    const cv::Mat hot = above(*person, static_cast<float>(0.45), true);
    if (maskCount(hot) < 10) return false;
    int minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool any = false;
    for (int y = 0; y < hot.rows; ++y) {
        const uint8_t *row = hot.ptr<uint8_t>(y);
        for (int x = 0; x < hot.cols; ++x) {
            if (!row[x]) continue;
            if (!any) {
                minX = maxX = x;
                minY = maxY = y;
                any = true;
            } else {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
            }
        }
    }
    Json mask;
    mask.type = Json::Type::Object;
    mask.o.emplace_back("name", jStr("Background"));
    mask.o.emplace_back("kind", jStr("subject"));
    mask.o.emplace_back("inverted", jBool(true));
    mask.o.emplace_back("left", jsonFloat(fpk::edit::round(static_cast<double>(minX) / hot.cols, 4)));
    mask.o.emplace_back("top", jsonFloat(fpk::edit::round(static_cast<double>(minY) / hot.rows, 4)));
    mask.o.emplace_back("right", jsonFloat(fpk::edit::round(static_cast<double>(maxX + 1) / hot.cols, 4)));
    mask.o.emplace_back("bottom", jsonFloat(fpk::edit::round(static_cast<double>(maxY + 1) / hot.rows, 4)));
    mask.o.emplace_back("feather", jsonInt(70));
    mask.o.emplace_back("exposure", jsonInt(0));
    mask.o.emplace_back("saturation", jsonInt(0));
    mask.o.emplace_back("warmth", jsonInt(0));
    masks.a.push_back(std::move(mask));
    setKey(panel, "masks", masks);
    setKey(panel, "masksOn", jBool(true));
    if (!findKey(panel, "maskAmount")) setKey(panel, "maskAmount", jsonInt(100));
    return true;
}

void addBandSat(Json &panel, const std::string &band, int amount, const cv::Mat *person) {
    amount = std::max(-60, std::min(60, amount));
    if (amount == 0) return;
    if (skinBand(band) && backgroundReady(panel, person)) {
        Json *masks = nullptr;
        for (auto &item : panel.o)
            if (item.first == "masks") masks = &item.second;
        if (masks == nullptr) return;
        for (Json &mask : masks->a) {
            const Json *flag = findKey(mask, "inverted");
            if (!flag || flag->type != Json::Type::Bool || !flag->b) continue;
            const long long next = std::max<long long>(-100, std::min<long long>(100, intOr(mask, "saturation", 0) + amount));
            setKey(mask, "saturation", jsonInt(next));
        }
        return;
    }
    Hsl hsl = hslFromJson(findKey(panel, "hsl") ? *findKey(panel, "hsl") : jNull());
    mergeHsl(hsl, band, 0, amount, 0);
    setKey(panel, "hsl", hslToJson(hsl));
    setKey(panel, "hslOn", jBool(true));
}

std::optional<std::array<double, 3>> skinLabOf(const cv::Mat &rgb, const cv::Mat *mask) {
    if (mask == nullptr || !maskAny(*mask)) return std::nullopt;
    const cv::Mat labImage = lab(rgb);
    const double a = maskedMean(labImage, 1, *mask);
    const double b = maskedMean(labImage, 2, *mask);
    const double chroma = std::hypot(a, b);
    if (chroma < 4.0) return std::nullopt;
    return std::array<double, 3>{maskedMean(labImage, 0, *mask), chroma, pyMod(std::atan2(b, a) * (180.0 / 3.14159265358979323846), 360.0)};
}

bool skinMoved(const cv::Mat &before, const cv::Mat &after, const cv::Mat *skin) {
    if (skin == nullptr || skin->rows != before.rows || skin->cols != before.cols || !maskAny(*skin)) return false;
    const auto was = skinLabOf(before, skin);
    const auto now = skinLabOf(after, skin);
    if (!was || !now) return false;
    const double hue = pyMod((*now)[2] - (*was)[2] + 180.0, 360.0) - 180.0;
    const double chroma = std::fabs((*now)[1] - (*was)[1]) / std::max((*was)[1], 1.0);
    return std::fabs(hue) > 6.0 || chroma > 0.25;
}

std::vector<std::string> bandsNow(const cv::Mat &rgb, const cv::Mat &pick, const std::string &fallback) {
    cv::Mat clipped = rgb.clone();
    for (int y = 0; y < clipped.rows; ++y) {
        cv::Vec3f *row = clipped.ptr<cv::Vec3f>(y);
        for (int x = 0; x < clipped.cols; ++x)
            for (int c = 0; c < 3; ++c) {
                if (row[x][c] < 0.f) row[x][c] = 0.f;
                if (row[x][c] > 1.f) row[x][c] = 1.f;
            }
    }
    cv::Mat hsv;
    cv::cvtColor(clipped, hsv, cv::COLOR_RGB2HSV);
    std::vector<float> satValues, sinTerms, cosTerms;
    for (int y = 0; y < hsv.rows; ++y) {
        const cv::Vec3f *row = hsv.ptr<cv::Vec3f>(y);
        const uint8_t *keep = pick.ptr<uint8_t>(y);
        for (int x = 0; x < hsv.cols; ++x) {
            if (!keep[x]) continue;
            const float rad = row[x][0] * static_cast<float>(3.14159265358979323846 / 180.0);
            satValues.push_back(row[x][1]);
            sinTerms.push_back(std::sin(rad) * row[x][1]);
            cosTerms.push_back(std::cos(rad) * row[x][1]);
        }
    }
    if (satValues.empty() || static_cast<double>(fpk::npy::pairwiseF32(satValues.data(), satValues.size())) <= 1e-6)
        return {fallback};
    const double mean =
        pyMod(std::atan2(static_cast<double>(fpk::npy::pairwiseF32(sinTerms.data(), sinTerms.size())),
                         static_cast<double>(fpk::npy::pairwiseF32(cosTerms.data(), cosTerms.size()))) *
                  (180.0 / 3.14159265358979323846),
              360.0);
    std::vector<std::string> ranked(kPlaceNames, kPlaceNames + 8);
    std::stable_sort(ranked.begin(), ranked.end(), [&](const std::string &a, const std::string &b) {
        auto gap = [&](const std::string &name) {
            double centre = 0;
            for (int i = 0; i < 8; ++i)
                if (name == kPlaceNames[i]) centre = kPlaceCentres[i];
            return std::fabs(pyMod(mean - centre + 180.0, 360.0) - 180.0);
        };
        return gap(a) < gap(b);
    });
    const double nearest = std::fabs(pyMod(mean - [&] {
        for (int i = 0; i < 8; ++i)
            if (ranked[0] == kPlaceNames[i]) return kPlaceCentres[i];
        return 0.0;
    }() + 180.0, 360.0) - 180.0);
    if (nearest > 8.0) return {ranked[0], ranked[1]};
    return {ranked[0]};
}

std::pair<Json, int> keepPlaceColours(const cv::Mat &image, Json natural, const cv::Mat *person, const cv::Mat *skin,
                                      double exposure) {
    int budget = 6;
    auto draw = [&](const Json &panel) -> cv::Mat {
        if (budget <= 0) return {};
        --budget;
        return paint(image, panel);
    };
    cv::Mat reference;
    if (std::fabs(exposure) < 1e-6) reference = unitFromU8(image);
    else {
        Json bare;
        bare.type = Json::Type::Object;
        bare.o.emplace_back("exposure", jsonFloat(fpk::edit::round(exposure, 2)));
        bare.o.emplace_back("whiteBalance", jStr("asShot"));
        reference = draw(bare);
    }
    if (reference.empty()) return {natural, 6 - budget};
    const std::vector<std::pair<std::string, cv::Mat>> picks = placePicks(reference, person);
    if (picks.empty()) return {natural, 6 - budget};
    cv::Mat shown = draw(natural);
    if (shown.empty()) return {natural, 6 - budget};
    const auto whites = whiteB(shown);
    const cv::Mat plain = shown;
    std::map<std::string, PlaceStats> refs;
    for (const auto &pick : picks) refs[pick.first] = placeStats(reference, pick.second);
    Json fixed = natural;
    bool changed = false;
    std::set<std::string> byBand;
    std::map<std::string, double> last;
    for (int round = 0; round < 3; ++round) {
        if (budget <= 0) break;
        bool step = false;
        const Json snapshot = fixed;
        for (const auto &pick : picks) {
            const PlaceMiss miss = placeMiss(placeStats(shown, pick.second), refs[pick.first], kPlaceKeep, kPlaceTurn);
            if (last.count(pick.first) && miss.chroma - last[pick.first] < 0.03 && !byBand.count(pick.first)) byBand.insert(pick.first);
            last[pick.first] = miss.chroma;
            if (!miss.bad || miss.chroma >= kPlaceKeep) continue;
            const int add = pyTrunc(std::min(60.0, std::max(8.0, (0.92 / std::max(miss.chroma, 0.2) - 1.0) * 120.0)));
            bool onRoom = false;
            for (const std::string &target : bandsNow(shown, pick.second, pick.first)) {
                if (skinBand(target) && person != nullptr && !byBand.count(pick.first)) {
                    if (!onRoom) {
                        addBandSat(fixed, target, add, person);
                        onRoom = true;
                    }
                    continue;
                }
                addBandSat(fixed, target, add, nullptr);
            }
            step = true;
        }
        if (!step) break;
        const cv::Mat next = draw(fixed);
        if (next.empty() || skinMoved(plain, next, skin)) {
            fixed = snapshot;
            break;
        }
        if (whites && whites->first.rows == next.rows && whites->first.cols == next.cols) {
            const double nowB = maskedMean(lab(next), 2, whites->first);
            if (std::fabs(nowB - whites->second) > 3.0) {
                fixed = snapshot;
                std::set<std::string> roomed;
                if (person != nullptr) {
                    for (const auto &pick : picks)
                        if (!byBand.count(pick.first)) roomed.insert(pick.first);
                }
                if (roomed.empty()) break;
                byBand.insert(roomed.begin(), roomed.end());
                continue;
            }
        }
        shown = next;
        changed = true;
    }
    return {changed ? fixed : natural, 6 - budget};
}

bool sideEffects(const cv::Mat &rgb, const cv::Mat &baseClip, const cv::Mat &greys, const std::optional<std::pair<double, double>> &greyAb) {
    const cv::Mat peak = channelMax(rgb);
    std::uint64_t fresh = 0;
    const float clipAt = static_cast<float>(0.985);
    for (int y = 0; y < rgb.rows; ++y) {
        const float *hi = peak.ptr<float>(y);
        const uint8_t *was = baseClip.ptr<uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x)
            if (hi[x] >= clipAt && !was[x]) ++fresh;
    }
    if (static_cast<double>(fresh) / static_cast<double>(rgb.total()) > 0.003) return true;
    if (greyAb) {
        const cv::Mat labImage = lab(rgb);
        const double a = maskedMean(labImage, 1, greys);
        const double b = maskedMean(labImage, 2, greys);
        if ((std::fabs(a) > 3.0 && std::fabs(a) > std::fabs(greyAb->first) + 1.0) ||
            (std::fabs(b) > 4.0 && std::fabs(b) > std::fabs(greyAb->second) + 1.0))
            return true;
    }
    return false;
}

void nudge(Json &panel, cv::Mat &shown, const cv::Mat &image, const std::string &key, double step, const cv::Mat &pick, int channel,
           double target, double low, double high, const cv::Mat &baseClip, const cv::Mat &greys,
           const std::optional<std::pair<double, double>> &greyAb) {
    const double start = numberOr(panel, key, 0.0);
    low = std::max(low, start - 12.0);
    high = std::min(high, start + 12.0);
    const double now = maskedMean(lab(shown), channel, pick);
    Json probe = panel;
    setKey(probe, key, jsonInt(fpk::edit::roundInt(start + step)));
    const double got = maskedMean(lab(paint(image, probe)), channel, pick);
    double per = std::fabs(got - now) > 0.05 ? (got - now) / step : (channel == 2 ? 0.4 : 0.3) * (step > 0 ? 1.0 : -1.0);
    double move = per ? (target - now) / per : 0.0;
    double value = std::max(low, std::min(high, start + move));
    cv::Mat tried;
    for (int attempt = 0; attempt < 2; ++attempt) {
        Json trial = panel;
        setKey(trial, key, jsonInt(fpk::edit::roundInt(value)));
        setKey(trial, "whiteBalance", jStr("custom"));
        tried = paint(image, trial);
        if (!sideEffects(tried, baseClip, greys, greyAb) || std::fabs(value - start) < 1.0) break;
        value = start + (value - start) / 2.0;
    }
    if (std::fabs(value - start) < 1.0 || sideEffects(tried, baseClip, greys, greyAb)) return;
    setKey(panel, key, jsonInt(fpk::edit::roundInt(value)));
    setKey(panel, "whiteBalance", jStr("custom"));
    shown = tried;
}

std::pair<double, double> skinHueC(const cv::Mat &rgb, const cv::Mat &face) {
    const cv::Mat labImage = lab(rgb);
    const double a = maskedMean(labImage, 1, face);
    const double b = maskedMean(labImage, 2, face);
    const double degrees = std::atan2(b, a) * (180.0 / 3.14159265358979323846);
    return {pyMod(degrees, 360.0), std::hypot(a, b)};
}

void addHue(Hsl &hsl, const std::string &band, double push) {
    mergeHsl(hsl, band, fpk::edit::roundInt(push), 0, 0);
}

void addSat(Hsl &hsl, const std::string &band, double lift) {
    mergeHsl(hsl, band, 0, fpk::edit::roundInt(lift), 0);
}

std::pair<Json, Json> finishNatural(const cv::Mat &image, Json panel, const cv::Mat *skin, const cv::Mat *person, bool lowKey) {
    const cv::Mat base = unitFromU8(image);
    const cv::Mat baseLab = lab(base);
    cv::Mat chroma(base.rows, base.cols, CV_32F);
    for (int y = 0; y < base.rows; ++y) {
        const cv::Vec3f *in = baseLab.ptr<cv::Vec3f>(y);
        float *row = chroma.ptr<float>(y);
        for (int x = 0; x < base.cols; ++x) row[x] = std::hypot(in[x][1], in[x][2]);
    }
    cv::Mat face(chroma.rows, chroma.cols, CV_8U, cv::Scalar(0));
    if (skin && skin->rows == chroma.rows && skin->cols == chroma.cols) face = *skin;
    cv::Mat room(chroma.rows, chroma.cols, CV_8U);
    if (person == nullptr || person->rows != chroma.rows || person->cols != chroma.cols) {
        for (int y = 0; y < face.rows; ++y) {
            const uint8_t *in = face.ptr<uint8_t>(y);
            uint8_t *row = room.ptr<uint8_t>(y);
            for (int x = 0; x < face.cols; ++x) row[x] = in[x] ? 0 : 1;
        }
    } else {
        room = combineNot(below(*person, static_cast<float>(0.45), true), face);
    }
    const cv::Mat light = planeOf(baseLab, 0);
    const cv::Mat coloured =
        combineNot(combineAnd(combineAnd(above(chroma, 18.f, false), above(light, 20.f, true)), below(light, 95.f, true)), face);
    const cv::Mat soft = combineNot(combineAnd(below(chroma, 22.f, true), above(light, 40.f, true)), face);
    const cv::Mat peak = channelMax(base);
    cv::Mat baseClip(base.rows, base.cols, CV_8U);
    for (int y = 0; y < base.rows; ++y) {
        const float *hi = peak.ptr<float>(y);
        uint8_t *row = baseClip.ptr<uint8_t>(y);
        for (int x = 0; x < base.cols; ++x) row[x] = hi[x] >= static_cast<float>(0.985) ? 1 : 0;
    }
    Json notes;
    notes.type = Json::Type::Object;
    cv::Mat shown = paint(image, panel);
    auto whitesOf = [&](const cv::Mat &rgb) {
        const cv::Mat now = lab(rgb);
        cv::Mat chromaNow(rgb.rows, rgb.cols, CV_32F);
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3f *in = now.ptr<cv::Vec3f>(y);
            float *row = chromaNow.ptr<float>(y);
            for (int x = 0; x < rgb.cols; ++x) row[x] = std::hypot(in[x][1], in[x][2]);
        }
        return combineAnd(combineAnd(above(planeOf(now, 0), 75.f, true), below(chromaNow, 14.f, true)), room);
    };
    const cv::Mat greys = combineNot(combineAnd(combineAnd(above(light, 30.f, true), below(light, 75.f, true)), below(chroma, 10.f, true)), face);
    std::optional<std::pair<double, double>> greyAb;
    if (boolMean(greys) > 0.05) greyAb = std::make_pair(maskedMean(baseLab, 1, greys), maskedMean(baseLab, 2, greys));
    if (boolMean(soft) > 0.15) {
        const double wasA = maskedMean(baseLab, 1, soft);
        const double nowA = maskedMean(lab(shown), 1, soft);
        if (nowA - wasA > 1.5) {
            const double tint = numberOr(panel, "tint", 0.0);
            nudge(panel, shown, image, "tint", -6.0, soft, 1, wasA + 0.5, tint - 20.0, tint, baseClip, greys, greyAb);
            setKey(notes, "tint", findKey(panel, "tint") ? *findKey(panel, "tint") : jNull());
        }
    }
    const cv::Mat whites = whitesOf(shown);
    if (boolMean(whites) > 0.02) {
        const cv::Mat startWhites = combineAnd(combineAnd(above(light, 75.f, true), below(chroma, 14.f, true)), room);
        const double wasB = boolMean(startWhites) > 0.01 ? maskedMean(baseLab, 2, startWhites) : 0.0;
        const double ceiling = wasB > 3.0 ? std::max(1.5, std::min(6.0, wasB * 0.45)) : 3.0;
        const double nowA = maskedMean(lab(shown), 1, whites);
        const double nowB = maskedMean(lab(shown), 2, whites);
        const double warmth = numberOr(panel, "warmth", 0.0);
        if (nowB < -0.5 - 0.5) {
            nudge(panel, shown, image, "warmth", 6.0, whites, 2, -0.3, warmth, warmth + 25.0, baseClip, greys, greyAb);
            setKey(notes, "warmth", findKey(panel, "warmth") ? *findKey(panel, "warmth") : jNull());
        } else if (nowB > 9.0 || (nowB > ceiling + 0.8 && nowB > wasB + 0.5)) {
            nudge(panel, shown, image, "warmth", -6.0, whites, 2, std::max(ceiling, std::min(wasB, 6.0)), warmth - 25.0, warmth, baseClip,
                  greys, greyAb);
            setKey(notes, "warmth", findKey(panel, "warmth") ? *findKey(panel, "warmth") : jNull());
        } else if (wasB > 3.0 && nowB < ceiling - 0.8) {
            nudge(panel, shown, image, "warmth", 6.0, whites, 2, ceiling, warmth, warmth + 15.0, baseClip, greys, greyAb);
            setKey(notes, "warmth", findKey(panel, "warmth") ? *findKey(panel, "warmth") : jNull());
        }
        if (nowA > 2.5) {
            const double tint = numberOr(panel, "tint", 0.0);
            nudge(panel, shown, image, "tint", -6.0, whites, 1, 1.5, tint - 20.0, tint, baseClip, greys, greyAb);
            setKey(notes, "tint", findKey(panel, "tint") ? *findKey(panel, "tint") : jNull());
        } else if (nowA < -2.0) {
            const double tint = numberOr(panel, "tint", 0.0);
            nudge(panel, shown, image, "tint", 6.0, whites, 1, -1.0, tint, tint + 20.0, baseClip, greys, greyAb);
            setKey(notes, "tint", findKey(panel, "tint") ? *findKey(panel, "tint") : jNull());
        }
    }
    if (boolMean(face) > 0.0008) {
        const auto was = skinHueC(base, face);
        const auto now = skinHueC(shown, face);
        const bool naturalLight = was.first >= 38.0 && was.first <= 70.0;
        Hsl hsl = hslFromJson(findKey(panel, "hsl") ? *findKey(panel, "hsl") : jNull());
        bool moved = false;
        if (naturalLight && now.first < 48.0 && now.first < was.first - 2.0) {
            const double push = static_cast<double>(fpk::edit::roundInt(std::min(14.0, (std::min(50.0, was.first) - now.first) * 2.5)));
            addHue(hsl, "orange", push);
            addHue(hsl, "red", push * 0.5);
            notes.o.emplace_back("skinHue", jsonInt(static_cast<long long>(push)));
            moved = true;
        } else if (was.first < 38.0 && now.first < 38.0) {
            const double push = static_cast<double>(fpk::edit::roundInt(std::min(10.0, (38.0 - now.first) * 0.8)));
            addHue(hsl, "red", push);
            addHue(hsl, "magenta", push * 0.6);
            addHue(hsl, "orange", push * 0.4);
            notes.o.emplace_back("skinHue", jsonInt(static_cast<long long>(push)));
            moved = true;
        }
        if (naturalLight && now.second < was.second * 0.85) {
            const double lift =
                static_cast<double>(fpk::edit::roundInt(std::min(25.0, (was.second * 0.92 / std::max(now.second, 1.0) - 1.0) * 100.0)));
            addSat(hsl, "orange", lift);
            addSat(hsl, "red", lift * 0.6);
            notes.o.emplace_back("skinColour", jsonInt(static_cast<long long>(lift)));
            moved = true;
        }
        if (moved) {
            setKey(panel, "hsl", hslToJson(hsl));
            setKey(panel, "hslOn", jBool(true));
            shown = paint(image, panel);
        }
    }
    const double wasL = meanWidened(flattenF32(planeOf(baseLab, 0)));
    const double nowL = meanWidened(flattenF32(planeOf(lab(shown), 0)));
    if (!lowKey && wasL < 72.0 && nowL < wasL - 1.0) {
        const double start = numberOr(panel, "exposure", 0.0);
        Json probe = panel;
        setKey(probe, "exposure", jsonFloat(fpk::edit::round(start + 8.0, 1)));
        const double got = meanWidened(flattenF32(planeOf(lab(paint(image, probe)), 0)));
        const double per = got > nowL + 0.05 ? (got - nowL) / 8.0 : 0.5;
        double lift = std::max(0.0, std::min(20.0, (wasL - nowL) / per));
        cv::Mat lifted;
        for (int attempt = 0; attempt < 2; ++attempt) {
            Json trial = panel;
            setKey(trial, "exposure", jsonFloat(fpk::edit::round(start + lift, 1)));
            lifted = paint(image, trial);
            const cv::Mat hi = channelMax(lifted);
            std::uint64_t fresh = 0;
            for (int y = 0; y < lifted.rows; ++y) {
                const float *row = hi.ptr<float>(y);
                const uint8_t *was = baseClip.ptr<uint8_t>(y);
                for (int x = 0; x < lifted.cols; ++x)
                    if (row[x] >= static_cast<float>(0.985) && !was[x]) ++fresh;
            }
            const double freshClip = static_cast<double>(fresh) / static_cast<double>(lifted.total());
            if (freshClip <= 0.003 || lift < 1.0) break;
            lift *= 0.5;
        }
        if (lift >= 1.0) {
            const double exposure = fpk::edit::round(start + lift, 1);
            setKey(panel, "exposure", jsonFloat(exposure));
            shown = lifted;
            notes.o.emplace_back("exposure", jsonFloat(exposure));
        }
    }
    if (boolMean(coloured) > 0.02) {
        const cv::Mat labNow = lab(shown);
        std::vector<float> nowC, ratio;
        for (int y = 0; y < coloured.rows; ++y) {
            const cv::Vec3f *in = labNow.ptr<cv::Vec3f>(y);
            const uint8_t *keep = coloured.ptr<uint8_t>(y);
            const float *baseC = chroma.ptr<float>(y);
            for (int x = 0; x < coloured.cols; ++x) {
                if (!keep[x]) continue;
                const float c = std::hypot(in[x][1], in[x][2]);
                nowC.push_back(c);
                ratio.push_back(c / std::max(baseC[x], static_cast<float>(1e-3)));
            }
        }
        const double dull = static_cast<double>(fpk::npy::meanF32(nowC));
        const double kept = static_cast<double>(fpk::npy::medianF32(ratio));
        const long long vibrance = intOr(panel, "vibrance", 0);
        if (kept > 1.28 && dull > 28.0) {
            auto ratioOf = [&](const Json &trial) {
                const cv::Mat tried = lab(paint(image, trial));
                std::vector<float> values;
                for (int y = 0; y < coloured.rows; ++y) {
                    const cv::Vec3f *in = tried.ptr<cv::Vec3f>(y);
                    const uint8_t *keep = coloured.ptr<uint8_t>(y);
                    const float *baseC = chroma.ptr<float>(y);
                    for (int x = 0; x < coloured.cols; ++x)
                        if (keep[x]) values.push_back(std::hypot(in[x][1], in[x][2]) / std::max(baseC[x], static_cast<float>(1e-3)));
                }
                return static_cast<double>(fpk::npy::medianF32(values));
            };
            Json trial = panel;
            setKey(trial, "vibrance", jsonInt(vibrance - 20));
            const double got = ratioOf(trial);
            const double per = got < kept - 0.005 ? (kept - got) / 20.0 : 0.01;
            double cut = std::min(40.0, (kept - 1.22) / per);
            double after = got;
            for (int attempt = 0; attempt < 2; ++attempt) {
                trial = panel;
                setKey(trial, "vibrance", jsonInt(std::max<long long>(-100, vibrance - fpk::edit::roundInt(cut))));
                after = ratioOf(trial);
                if (after >= 1.08 || cut < 2.0) break;
                cut /= 2.0;
            }
            if (cut >= 2.0) {
                const long long next = std::max<long long>(-100, vibrance - fpk::edit::roundInt(cut));
                setKey(panel, "vibrance", jsonInt(next));
                notes.o.emplace_back("vibrance", jsonInt(next - vibrance));
                shown = paint(image, panel);
            }
        } else {
            const long long lift = fpk::edit::roundInt(std::max(-6.0, std::min(22.0, (34.0 - dull) * 1.2)));
            if (lift) {
                const long long next = std::max<long long>(-100, std::min<long long>(100, vibrance + lift));
                setKey(panel, "vibrance", jsonInt(next));
                notes.o.emplace_back("vibrance", jsonInt(lift));
            }
        }
    }
    Json masks;
    masks.type = Json::Type::Array;
    if (const Json *have = findKey(panel, "masks")) {
        if (have->type == Json::Type::Array) masks.a = have->a;
    }
    Json *back = nullptr;
    for (Json &mask : masks.a) {
        const Json *kind = findKey(mask, "kind");
        const Json *inverted = findKey(mask, "inverted");
        if (kind && isString(*kind) && kind->s == "subject" && inverted && inverted->type == Json::Type::Bool && inverted->b) back = &mask;
    }
    if (back && numberOr(*back, "exposure", 0.0) < 0.0) {
        const bool colourful = boolMean(combineAnd(coloured, room)) > 0.25;
        const double exposure = std::max(numberOr(*back, "exposure", 0.0), colourful ? -0.18 : -0.10);
        const long long saturation = std::max(intOr(*back, "saturation", 0), colourful ? static_cast<long long>(6) : static_cast<long long>(0));
        setKey(*back, "exposure", jsonFloat(exposure));
        setKey(*back, "saturation", jsonInt(saturation));
        setKey(panel, "masks", masks);
        Json pair;
        pair.type = Json::Type::Array;
        pair.a.push_back(jsonFloat(exposure));
        pair.a.push_back(jsonInt(saturation));
        notes.o.emplace_back("background", std::move(pair));
    }
    return {panel, notes};
}

Json swatchJson(const Swatch &swatch) {
    Json row;
    row.type = Json::Type::Object;
    row.o.emplace_back("lightness", jsonFloat(fpk::edit::round(swatch.lightness, 2)));
    row.o.emplace_back("a", jsonFloat(fpk::edit::round(swatch.a, 2)));
    row.o.emplace_back("b", jsonFloat(fpk::edit::round(swatch.b, 2)));
    row.o.emplace_back("share", jsonFloat(fpk::edit::round(swatch.share, 4)));
    row.o.emplace_back("region", jStr(swatch.region));
    row.o.emplace_back("relation", jStr(swatch.relation));
    return row;
}

void zeroHotSubject(Json &masks) {
    if (masks.type != Json::Type::Array) return;
    for (Json &mask : masks.a) {
        const Json *inverted = findKey(mask, "inverted");
        if (inverted && inverted->type == Json::Type::Bool && inverted->b) continue;
        if (numberOr(mask, "exposure", 0.0) > 0.0) setKey(mask, "exposure", jsonInt(0));
    }
}

}  // namespace

using Json = fpk::editjson::Json;

// event_memory.py. Not included: event_memory.h pulls the missing pending/pyjson_api.h,
// and style_memory.h declares a different load().
PyJson load(const std::optional<std::string> &folder);
void record(const std::optional<std::string> &folder, const std::string &name, const PyJson &row);
Json eventPeers(const Json &store, const std::string &name, const std::string &light, const Json *stamp, const Json *cast);
std::string eventSceneLight(const Json &store, const std::string &name, const std::string &light, const Json *stamp, const Json *cast);
Json eventBalanceAnchor(const Json &rows);
Json eventSkinAnchor(const Json &rows);
Json eventFinishAnchor(const Json &rows);
double cameraExposure(const std::string &path, const Json *profileEdit);
cv::Mat greyPixels(const cv::Mat &rgb, const cv::Mat *exclude);

Json autoValues(const std::string &path, const Json *edit, const std::string &styleIn, const std::string *eventDir,
                const std::string *styleRoot) {
    const std::string style = normalizeStyle(styleIn);
    Json profile;
    profile.type = Json::Type::Object;
    if (edit && isObject(*edit)) {
        for (const char *key : kProfileKeys) {
            if (const Json *node = findKey(*edit, key)) profile.o.emplace_back(key, *node);
        }
    }
    for (auto &item : profile.o) {
        if (item.first == "profile" && isString(item.second) && item.second.s == "monochrome") item.second.s = "color";
    }
    fpk::img::PilImage image = startImage(path, &profile);
    fpk::img::PilImage small = image.copy();
    small.thumbnail(480, 480, fpk::img::Filter::Lanczos);
    const cv::Mat smallU8 = rgb8Of(small);
    const double start = cameraExposure(path, &profile);
    Json opening;
    opening.type = Json::Type::Object;
    PanelValues openingValues;
    cv::Mat rgb;
    if (start != 0.0) {
        opening.o.emplace_back("exposure", jsonFloat(start));
        openingValues.push_back({"exposure", PanelNumber{start, false}});
        rgb = unitFromU8(applyGrade(smallU8, opening, "", "", 0));
    } else {
        rgb = unitFromU8(smallU8);
    }
    const auto shot = shotOf(path);
    if (image.width() == 0) throw std::runtime_error("ZeroDivisionError: float division by zero");
    const double scale = static_cast<double>(small.width()) / static_cast<double>(image.width());
    const std::vector<std::array<int, 4>> fullFaces = facesFor(path, image);
    std::vector<std::array<int, 4>> boxes;
    boxes.reserve(fullFaces.size());
    for (const std::array<int, 4> &box : fullFaces) {
        boxes.push_back({pyTrunc(static_cast<double>(box[0]) * scale), pyTrunc(static_cast<double>(box[1]) * scale),
                         std::max(1, pyTrunc(static_cast<double>(box[2]) * scale)),
                         std::max(1, pyTrunc(static_cast<double>(box[3]) * scale))});
    }
    SceneView view = readSceneOf(rgb, boxes, shot.first.has_value(), shot.first.value_or(0));
    SceneReading reading = readingOf(view);
    const cv::Mat faceMask = faceMaskOf(rgb, boxes);
    const cv::Mat skinMask = skinPixels(rgb, boxes);
    std::optional<SceneMap> found = readMap(image, fullFaces, path, eventDir);
    if (found) remember(smallU8, found->masks);
    const Json grade = engineGrade(profile);
    if (!isObject(grade)) throw std::runtime_error("NOT-PORTED: engine grade is not an object");
    PanelValues bias;
    Json biasJson;
    biasJson.type = Json::Type::Object;
    for (const auto &item : grade.o) {
        if (item.first == "strength") continue;
        if (!isNumber(item.second)) throw std::runtime_error("NOT-PORTED: profile grade value is not a number");
        bias.push_back({item.first, PanelNumber{item.second.n, !item.second.s.empty()}});
        biasJson.o.push_back(item);
    }
    const std::string develop = lookPart(profile);
    WorkCopy work;
    work.image = smallU8;
    work.faceMask = faceMask;
    work.bias = bias;
    work.develop = develop;
    work.skinMask = skinMask;
    work.greyMask = greyPixels(rgb, faceMask.empty() ? nullptr : &faceMask);
    work.whiteNeutral = false;
    const cv::Mat first = render(work, openingValues, nullptr);
    work.clipped = boolMean(above(channelMax(first), static_cast<float>(0.985), true));
    const std::map<std::string, double> asShot = cast(first, work);
    Json castPair;
    if (asShot.count("warm")) {
        castPair.type = Json::Type::Array;
        castPair.a.push_back(jsonFloat(fpk::edit::round(asShot.at("warm"), 3)));
        castPair.a.push_back(jsonFloat(fpk::edit::round(asShot.count("green") ? asShot.at("green") : 0.0, 3)));
    } else {
        castPair.type = Json::Type::Null;
    }
    std::optional<std::string> eventFolder;
    if (eventDir) eventFolder = *eventDir;
    const PyJson storePy = load(eventFolder);
    const Json store = pyToEdit(storePy);
    const std::string ownLight = reading.light;
    const std::string name = fileNameOf(path);
    Json stamp;
    const Json *stampPtr = nullptr;
    if (shot.second) {
        stamp = jsonFloat(*shot.second);
        stampPtr = &stamp;
    }
    const Json *castPtr = castPair.type == Json::Type::Array ? &castPair : nullptr;
    reading.light = eventSceneLight(store, name, ownLight, stampPtr, castPtr);
    view.light = reading.light;
    const Json sceneRows = eventPeers(store, name, reading.light, stampPtr, castPtr);
    std::optional<std::pair<double, double>> balanceAnchor;
    if (eventBalanceAnchor(sceneRows).type == Json::Type::Array && eventBalanceAnchor(sceneRows).a.size() >= 2) {
        const Json anchor = eventBalanceAnchor(sceneRows);
        balanceAnchor = std::make_pair(anchor.a[0].n, anchor.a[1].n);
    }
    const BalanceResult balanced = balance(work, reading, openingValues, balanceAnchor);
    PanelValues values;
    values.push_back({"warmth", PanelNumber{static_cast<double>(balanced.warmth), true}});
    values.push_back({"tint", PanelNumber{static_cast<double>(balanced.tint), true}});
    for (const auto &item : openingValues) values.push_back(item);
    const ToneOut tone = toneSectionOf(smallU8, faceMask, skinMask, work.greyMask, biasJson, develop, work.clipped, false,
                                       slidersToJson(values), view, rgb);
    values = slidersFromJson(tone.values);
    const std::string intent = tone.intent;
    auto coloured = colour(work, values, reading);
    values = std::move(coloured.first);
    Hsl hsl = std::move(coloured.second);
    colourSky(hsl, intent, reading);
    polish(work, values, reading);
    std::optional<std::vector<std::pair<std::string, double>>> finishAnchor;
    const Json finishNode = eventFinishAnchor(sceneRows);
    if (isObject(finishNode)) {
        finishAnchor = std::vector<std::pair<std::string, double>>{};
        for (const auto &item : finishNode.o)
            if (isNumber(item.second)) finishAnchor->push_back({item.first, item.second.n});
    }
    applyFinishAnchor(values, finishAnchor, intent);
    if (reading.faces) {
        std::optional<std::pair<double, double>> skinAnchor;
        const Json skinNode = eventSkinAnchor(sceneRows);
        if (skinNode.type == Json::Type::Array && skinNode.a.size() >= 2) skinAnchor = std::make_pair(skinNode.a[0].n, skinNode.a[1].n);
        hsl = skin(work, values, hsl, reading, skinAnchor);
    }
    clampContrast(values);
    const double openingExposure = openingValues.empty() ? 0.0 : openingValues.front().second.n;
    clampExposure(values, openingExposure);
    Json features;
    features.type = Json::Type::Object;
    const cv::Mat featureLab = lab(rgb);
    const cv::Mat grey = channelMean(rgb);
    const float high = percentileOf(grey, 95);
    const float low = percentileOf(grey, 5);
    double skinLight = 0;
    if (!skinMask.empty()) skinLight = maskedMean(featureLab, 0, skinMask);
    features.o.emplace_back("key", jsonFloat(fpk::edit::round(std::log2(std::max(reading.key, 1e-4)), 3)));
    features.o.emplace_back("warm", jsonFloat(fpk::edit::round(asShot.count("warm") ? asShot.at("warm") : 0.0, 3)));
    features.o.emplace_back("chroma", jsonFloat(fpk::edit::round(hypotMean(featureLab), 2)));
    features.o.emplace_back("spread", jsonFloat(fpk::edit::round(static_cast<double>(high - low), 3)));
    features.o.emplace_back("people", jsonFloat(reading.faces ? 1.0 : 0.0));
    features.o.emplace_back("skinLight", jsonFloat(fpk::edit::round(skinLight, 1)));
    PanelValues baseValues;
    for (const auto &item : values)
        if (sliderTruthy(item.second)) baseValues.push_back(item);
    const Json suggested = styleSuggestOf(styleRoot, features, reading.light, path);
    const Json *moves = findKey(suggested, "moves");
    if (moves && isObject(*moves)) {
        for (const auto &move : moves->o) {
            if (!isNumber(move.second)) throw std::runtime_error("NOT-PORTED: style move is not a number");
            const PanelNumber current = sliderOr(values, move.first, PanelNumber{0, true});
            const bool asInt = current.isInt;
            if (asInt) {
                long long mixed = asInt64(current.n) + asInt64(move.second.n);
                if (mixed > 100) mixed = 100;
                if (mixed < -100) mixed = -100;
                setSlider(values, move.first, PanelNumber{static_cast<double>(mixed), true});
            } else {
                double mixed = current.n + move.second.n;
                if (mixed > 100.0) mixed = 100.0;
                if (mixed < -100.0) mixed = -100.0;
                setSlider(values, move.first, PanelNumber{mixed, false});
            }
        }
    }
    clampContrast(values);
    clampExposure(values, openingExposure);
    Json sliderValues = slidersToJson(values);
    const Json hslJson = hslToJson(hsl);
    const RenderOut checked = naturalRenderCheckOf(smallU8, biasJson, develop, sliderValues, hslJson, nullptr, intent);
    sliderValues = checked.values;
    Json parametric = checked.parametric;
    double faceAfter = -1.0;
    if (reading.faces) faceAfter = measureFaceOf(checked.shown, faceMask, skinMask);
    {
        Json personBox;
        const Json *boxPtr = nullptr;
        if (found && found->mainBox) {
            personBox.type = Json::Type::Object;
            personBox.o.emplace_back("left", jsonFloat(found->mainBox->left));
            personBox.o.emplace_back("top", jsonFloat(found->mainBox->top));
            personBox.o.emplace_back("right", jsonFloat(found->mainBox->right));
            personBox.o.emplace_back("bottom", jsonFloat(found->mainBox->bottom));
            personBox.o.emplace_back("feather", jsonInt(found->mainBox->feather));
            boxPtr = &personBox;
        }
        const bool passFace = faceAfter > 0.0;
        Json masks = subjectMasksOf(boxes, rgb.rows, rgb.cols, view, passFace, passFace ? faceAfter : 0.0, boxPtr);
        if (masks.type != Json::Type::Array || masks.a.empty()) {
            const int pull = subjectPull(boxes, rgb.rows, rgb.cols, reading);
            if (pull && intent != "low") setKey(sliderValues, "vignette", jsonInt(pull));
        } else if (boolMean(above(channelMax(checked.shown), static_cast<float>(0.92), true)) >= 0.02 ||
                   personHot(checked.shown, found ? &*found : nullptr)) {
            zeroHotSubject(masks);
        }
        Json regionNotes;
        regionNotes.type = Json::Type::Object;
        if (found) {
            foliageHsl(*found, hsl, hypotMean(lab(checked.shown)));
            clash(*found, boxes, checked.shown.rows, checked.shown.cols, hsl);
            auto regions = regionMasks(checked.shown, *found);
            Json extra = std::move(regions.first);
            regionNotes = std::move(regions.second);
            const cv::Mat before = unitFromU8(smallU8);
            const Json clothes = clothesRecover(before, checked.shown, *found);
            if (clothes.type != Json::Type::Null) {
                Json withClothes;
                withClothes.type = Json::Type::Array;
                withClothes.a.push_back(clothes);
                for (const Json &item : extra.a) withClothes.a.push_back(item);
                extra = std::move(withClothes);
                Json note;
                note.type = Json::Type::Object;
                note.o.emplace_back("highlights", *findKey(clothes, "highlights"));
                note.o.emplace_back("saturation", *findKey(clothes, "saturation"));
                regionNotes.o.emplace_back("clothes", std::move(note));
            }
            const int room = std::max(0, 5 - static_cast<int>(masks.a.size()));
            if (room > 0 && !extra.a.empty()) {
                const int take = std::min(room, static_cast<int>(extra.a.size()));
                for (int i = 0; i < take; ++i) masks.a.push_back(extra.a[static_cast<std::size_t>(i)]);
            }
        }
        Json panel;
        panel.type = Json::Type::Object;
        for (const auto &item : sliderValues.o)
            if (truthy(&item.second)) panel.o.emplace_back(item.first, item.second);
        const bool custom = truthy(findKey(panel, "warmth")) || truthy(findKey(panel, "tint"));
        setKey(panel, "whiteBalance", jStr(custom ? "custom" : "asShot"));
        if (!hsl.empty()) setKey(panel, "hsl", hslToJson(hsl));
        Json even = evenParametricOf(parametric.type == Json::Type::Null ? nullptr : &parametric);
        bool curve = false;
        if (isObject(even)) {
            for (const char *key : {"shadows", "darks", "lights", "highlights"})
                if (truthy(findKey(even, key))) curve = true;
        }
        if (curve) {
            setKey(panel, "parametric", even);
            setKey(panel, "curvesOn", jBool(true));
        }
        const bool highIso = hasTag(reading.tags, "highIso");
        if (highIso) {
            const double iso = shot.first.value_or(0);
            setKey(panel, "noiseLuma", jsonInt((iso != 0.0 ? iso : 0.0) < 6400.0 ? 25 : 40));
            setKey(panel, "noiseColor", jsonInt(30));
        }
        setKey(panel, "lensCa", jBool(true));
        if (!masks.a.empty()) {
            setKey(panel, "masks", masks);
            setKey(panel, "maskAmount", jsonInt(100));
            setKey(panel, "masksOn", jBool(true));
        }
        if (highIso) setKey(panel, "grain", jsonInt(0));
        fpk::img::PilImage preview = image.copy();
        preview.thumbnail(320, 320, fpk::img::Filter::Bilinear);
        const cv::Mat previewU8 = rgb8Of(preview);
        cv::Mat person;
        const cv::Mat *personPtr = nullptr;
        if (found) {
            const auto it = found->masks.find("person");
            if (it != found->masks.end()) {
                cv::Mat source = it->second;
                if (source.type() != CV_32F) source.convertTo(source, CV_32F);
                cv::resize(source, person, cv::Size(preview.width(), preview.height()), 0, 0, cv::INTER_AREA);
                personPtr = &person;
            }
        }
        cv::Mat skin320;
        const cv::Mat *skinPtr = nullptr;
        if (!skinMask.empty() && maskAny(skinMask)) {
            cv::Mat resized;
            cv::resize(floatOfMask(skinMask), resized, cv::Size(preview.width(), preview.height()), 0, 0, cv::INTER_AREA);
            skin320 = above(resized, 0.5f, false);
            skinPtr = &skin320;
        }
        const auto placeStarted = std::chrono::steady_clock::now();
        auto placed = keepPlaceColours(previewU8, panel, personPtr, skinPtr, numberOr(panel, "exposure", 0.0));
        auto finished = finishNatural(previewU8, placed.first, skinPtr, personPtr, intent == "low");
        const double placeSeconds = fpk::edit::round(
            std::chrono::duration<double>(std::chrono::steady_clock::now() - placeStarted).count(), 3);
        (void)placed.second;
        const std::string seen = whatAutoSaw(reading, regionNotes, found ? &*found : nullptr);
        Json looks;
        looks.type = Json::Type::Object;
        for (int i = 0; i < styleCount; ++i) {
            Json made = applyStyle(finished.first, styles[i], reading.light);
            setKey(made, "autoStyle", jStr(styles[i]));
            if (highIso) setKey(made, "grain", jsonInt(0));
            setKey(made, "autoSeen", jStr(seen));
            looks.o.emplace_back(styles[i], std::move(made));
        }
        const Json *chosen = findKey(looks, style);
        if (chosen == nullptr) throw std::runtime_error("KeyError: " + style);
        PyJson row = pyObj({
            {"t", shot.second ? pyFloat(*shot.second) : pyNull()},
            {"light", pyStr(ownLight)},
            {"sceneLight", pyStr(reading.light)},
            {"scene", pyStr(reading.scene)},
            {"cast", castPair.type == Json::Type::Array ? editToPy(castPair) : pyNull()},
            {"warmth", pyInt(balanced.warmth)},
            {"tint", pyInt(balanced.tint)},
            {"skin", [&] {
                 const auto stats = skinStats(work, slidersFromJson(sliderValues), hsl, &checked.shown);
                 if (!stats) return pyNull();
                 return pyArr({pyFloat((*stats)[0]), pyFloat((*stats)[1]), pyFloat((*stats)[2])});
             }()},
            {"base", editToPy(slidersToJson(baseValues))},
            {"features", editToPy(features)},
            {"finish", [&] {
                 Json finish;
                 finish.type = Json::Type::Object;
                 for (const char *key : {"exposure", "contrast", "blacks", "whites", "vibrance"}) {
                     const Json *node = findKey(sliderValues, key);
                     finish.o.emplace_back(key, node && isNumber(*node) ? *node : jsonInt(0));
                 }
                 return editToPy(finish);
             }()},
            {"palette", [&] {
                 std::vector<PyJson> swatches;
                 if (found)
                     for (const Swatch &swatch : found->palette) swatches.push_back(editToPy(swatchJson(swatch)));
                 return pyArr(std::move(swatches));
             }()},
            {"regions", editToPy(regionNotes)},
        });
        record(eventFolder, name, row);
        const double evidence = suggested.find("evidence") && isNumber(*suggested.find("evidence")) ? suggested.find("evidence")->n : 0.0;
        const int learned = moves && isObject(*moves) ? static_cast<int>(moves->o.size()) : 0;
        Json tags;
        tags.type = Json::Type::Array;
        for (const std::string &tag : reading.tags) tags.a.push_back(jStr(tag));
        Json out;
        out.type = Json::Type::Object;
        out.o.emplace_back("values", *chosen);
        out.o.emplace_back("styles", looks);
        out.o.emplace_back("scene", jStr(reading.scene));
        out.o.emplace_back("light", jStr(reading.light));
        out.o.emplace_back("tags", std::move(tags));
        out.o.emplace_back("faces", jsonInt(reading.faces));
        out.o.emplace_back("style", jStr(style));
        out.o.emplace_back("placeRenders", jsonInt(placed.second));
        out.o.emplace_back("placeSeconds", jsonFloat(placeSeconds));
        out.o.emplace_back("finish", finished.second);
        out.o.emplace_back("seen", jStr(seen));
        out.o.emplace_back("learned", jsonInt(learned));
        out.o.emplace_back("evidence", jsonFloat(fpk::edit::round(evidence, 1)));
        out.o.emplace_back("matched", jsonInt(static_cast<long long>(sceneRows.type == Json::Type::Array ? sceneRows.a.size() : 0)));
        return out;
    }
}

void noteScene(const std::string &photo, const std::string &eventDir) {
    boundEvent() = eventDir;
    boundOn() = true;
    noteScene(photo, &boundEvent());
}

void warmSceneMaps(const std::vector<std::string> &photos, const std::string &eventDir) {
    boundEvent() = eventDir;
    boundOn() = true;
    warmSceneMaps(photos, &boundEvent());
}

void autoValues(const std::string &photo, const std::string &style, const std::string &) {
    const std::string *dir = boundOn() ? &boundEvent() : nullptr;
    (void)autoValues(photo, nullptr, style, dir, nullptr);
}

}  // namespace fpk::edit
