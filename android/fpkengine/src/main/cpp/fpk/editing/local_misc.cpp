#include "local_misc.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "np_random.h"
#include "pyjson.h"

#include <opencv2/imgproc.hpp>

#include "edit_blob.h"
#include "json_util.h"
#include "npy.h"
#include "working_space.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fpk::edit {

namespace {

struct FileMissing : std::runtime_error {
    FileMissing() : std::runtime_error("missing") {}
};

std::mutex gMu;
std::string gPath;
OpBook gBook;
bool gReady = false;

std::string hexF64(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    char buf[17];
    std::snprintf(buf, sizeof buf, "%02x%02x%02x%02x%02x%02x%02x%02x", static_cast<unsigned>(bits & 0xffu),
                  static_cast<unsigned>((bits >> 8) & 0xffu), static_cast<unsigned>((bits >> 16) & 0xffu),
                  static_cast<unsigned>((bits >> 24) & 0xffu), static_cast<unsigned>((bits >> 32) & 0xffu),
                  static_cast<unsigned>((bits >> 40) & 0xffu), static_cast<unsigned>((bits >> 48) & 0xffu),
                  static_cast<unsigned>((bits >> 56) & 0xffu));
    return buf;
}

const Param &param(const OpParams &op, const std::string &key) {
    auto it = op.values.find(key);
    if (it == op.values.end()) throw std::runtime_error("local_ops tuning missing " + key);
    return it->second;
}

double num(const OpParams &op, const std::string &key) {
    const Param &p = param(op, key);
    if (p.kind != Param::Kind::Number) throw std::runtime_error("local_ops tuning " + key + " is not a number");
    return p.number;
}

const std::vector<double> &numList(const OpParams &op, const std::string &key) {
    const Param &p = param(op, key);
    if (p.kind != Param::Kind::List) throw std::runtime_error("local_ops tuning " + key + " is not a list");
    return p.list;
}

bool truthy(const Param &p) {
    if (p.kind == Param::Kind::Number) return p.number != 0.0;
    if (p.kind == Param::Kind::Curves) return !p.curves.empty();
    return !p.list.empty();
}

void addNum(OpParams &op, const std::string &key, double value) {
    op.order.push_back(key);
    Param p;
    p.kind = Param::Kind::Number;
    p.number = value;
    op.values.emplace(key, std::move(p));
}

void addList(OpParams &op, const std::string &key, std::initializer_list<double> values) {
    op.order.push_back(key);
    Param p;
    p.kind = Param::Kind::List;
    p.list.assign(values.begin(), values.end());
    op.values.emplace(key, std::move(p));
}

void addEmpty(OpParams &op, const std::string &key) {
    op.order.push_back(key);
    Param p;
    p.kind = Param::Kind::List;
    op.values.emplace(key, std::move(p));
}

OpParams toneOp(double radius, double eps, double saturation, std::initializer_list<double> shift,
                std::initializer_list<double> detail) {
    OpParams op;
    addNum(op, "radius", radius);
    addNum(op, "eps", eps);
    addNum(op, "saturation", saturation);
    addNum(op, "fine_radius", 0.001);
    addNum(op, "fine_keep", 0.0);
    addNum(op, "key_ref", 0.4);
    addNum(op, "key_power", 0.0);
    addNum(op, "hold", 0.0);
    addEmpty(op, "band_detail");
    addList(op, "shift", shift);
    addList(op, "detail", detail);
    return op;
}

OpParams contrastOp(double radius, double eps, double gain, double width, double saturation) {
    OpParams op;
    addNum(op, "radius", radius);
    addNum(op, "eps", eps);
    addNum(op, "gain", gain);
    addNum(op, "width", width);
    addNum(op, "saturation", saturation);
    addNum(op, "centre", 0.5);
    addNum(op, "fine", 0.0);
    addNum(op, "fine_radius", 0.004);
    return op;
}

void addOp(OpBook &book, const std::string &name, OpParams op) {
    book.order.push_back(name);
    book.ops.emplace(name, std::move(op));
}

OpBook defaults() {
    OpBook book;
    OpParams dehazeUp;
    addNum(dehazeUp, "omega", 0.6);
    addNum(dehazeUp, "window", 0.01);
    addNum(dehazeUp, "smooth", 0.03);
    addNum(dehazeUp, "t_min", 0.25);
    addNum(dehazeUp, "saturation", 0.15);
    addNum(dehazeUp, "gamma", 1.0);
    addNum(dehazeUp, "air_top", 0.001);
    addNum(dehazeUp, "air_tint", 1.0);
    addNum(dehazeUp, "air_gain", 1.0);
    addOp(book, "dehaze_up", std::move(dehazeUp));

    OpParams dehazeDown;
    addNum(dehazeDown, "haze", 0.5);
    addNum(dehazeDown, "saturation", 0.3);
    addNum(dehazeDown, "gamma", 1.0);
    addNum(dehazeDown, "air_top", 0.001);
    addNum(dehazeDown, "air_tint", 1.0);
    addNum(dehazeDown, "air_gain", 1.0);
    addOp(book, "dehaze_down", std::move(dehazeDown));

    addOp(book, "clarity_up", contrastOp(0.02, 0.01, 0.6, 0.35, 0.05));
    addOp(book, "clarity_down", contrastOp(0.02, 0.01, 0.6, 0.35, 0.05));
    addOp(book, "texture_up", contrastOp(0.002, 0.002, 0.8, 0.45, 0.0));
    addOp(book, "texture_down", contrastOp(0.002, 0.002, 0.8, 0.45, 0.0));

    addOp(book, "highlights_up",
          toneOp(0.08, 0.0468, 0.479, {0.0, 0.0, 0.0, 0.0, 0.0013, 0.0233, 0.0529, 0.0711, 0.0678, 0.0417, 0.0},
                 {0.0, 0.0, 0.0, 0.0, 0.0032, 0.0466, 0.0882, 0.1016, 0.0848, 0.0463, 0.0}));
    addOp(book, "highlights_down",
          toneOp(0.0222, 0.0169, 0.3864,
                 {0.0, -0.0001, -0.0014, -0.0055, -0.0132, -0.0248, -0.0399, -0.0576, -0.0763, -0.094, 0.0},
                 {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}));
    addOp(book, "shadows_up",
          toneOp(0.0268, 0.0146, 0.023, {0.0, 0.1524, 0.1238, 0.0934, 0.0647, 0.0402, 0.0215, 0.009, 0.0023, 0.0001, 0.0},
                 {0.0, 1.5238, 0.619, 0.3114, 0.1618, 0.0805, 0.0358, 0.0128, 0.0029, 0.0002, 0.0}));
    addOp(book, "shadows_down",
          toneOp(0.041, 0.0214, 0.0278, {0.0, -0.0446, -0.0742, -0.081, -0.0654, -0.0353, -0.0068, 0.0, 0.0, 0.0, 0.0},
                 {0.0, -0.2082, -0.1732, -0.1262, -0.0764, -0.033, -0.0053, 0.0, 0.0, 0.0, 0.0}));

    OpParams sharpen;
    addNum(sharpen, "gain", 1.0);
    addNum(sharpen, "radius_scale", 1.0);
    addNum(sharpen, "limit", 0.02);
    addNum(sharpen, "limit_detail", 0.2);
    addNum(sharpen, "mask_low", 0.002);
    addNum(sharpen, "mask_high", 0.08);
    addNum(sharpen, "radius_power", 1.0);
    addNum(sharpen, "fine_scale", 0.5);
    addNum(sharpen, "detail_fine", 0.0);
    addOp(book, "sharpen", std::move(sharpen));

    OpParams denoise;
    addNum(denoise, "luma_radius", 1.5);
    addNum(denoise, "luma_eps", 0.002);
    addNum(denoise, "luma_mix", 1.0);
    addNum(denoise, "color_sigma", 3.0);
    addNum(denoise, "color_mix", 1.0);
    addOp(book, "denoise", std::move(denoise));

    OpParams grainOp;
    addNum(grainOp, "ratio", 0.25);
    addList(grainOp, "amount_points", {0, 20, 40, 60, 80, 100});
    addList(grainOp, "amount_std", {0.0, 1.6, 3.0, 4.4, 5.8, 7.2});
    addList(grainOp, "size_points", {0, 25, 50, 75, 100});
    addList(grainOp, "size_scale", {0.78, 1.0, 1.46, 1.87, 2.23});
    addList(grainOp, "rough_points", {0, 25, 50, 75, 100});
    addList(grainOp, "rough_scale", {0.62, 0.67, 1.0, 1.42, 1.87});
    addList(grainOp, "size_lag", {0.13, 0.19, 0.22, 0.29, 0.36});
    addList(grainOp, "rough_lag", {-0.25, -0.01, 0.19, 0.24, 0.25});
    addList(grainOp, "tone_points", {0.05, 0.25, 0.5, 0.75, 0.95});
    addList(grainOp, "tone_scale", {0.9, 1.1, 0.96, 0.92, 0.66});
    addList(grainOp, "full_amount_std", {0.0, 8.15, 16.2});
    addList(grainOp, "full_amount_points", {0, 50, 100});
    addList(grainOp, "full_size_points", {25, 37, 75});
    addList(grainOp, "full_size_scale", {1.0, 0.92, 1.37});
    addList(grainOp, "soften_points", {25, 37, 75});
    addList(grainOp, "soften_sigma", {0.0, 0.4, 1.6});
    addList(grainOp, "full_size_sigma", {0.9, 1.1, 1.6});
    addList(grainOp, "full_size_ring", {0.6, 0.5, 0.3});
    addList(grainOp, "full_rough_points", {0, 50, 100});
    addList(grainOp, "full_rough_scale", {1.46, 1.0, 1.36});
    addList(grainOp, "full_rough_sigma", {0.7, 0.9, 1.1});
    addList(grainOp, "full_rough_ring", {0.9, 0.6, 0.4});
    addOp(book, "grain", std::move(grainOp));

    OpParams grading;
    addNum(grading, "balance_up", 0.0);
    addNum(grading, "balance_down", 0.0);
    addNum(grading, "blend_shadow_up", 0.0);
    addNum(grading, "blend_highlight_up", 0.0);
    addNum(grading, "blend_shadow_down", 0.0);
    addNum(grading, "blend_highlight_down", 0.0);
    addNum(grading, "gain_shadow_up", 0.0);
    addNum(grading, "gain_highlight_up", 0.0);
    addNum(grading, "gain_shadow_down", 0.0);
    addNum(grading, "gain_highlight_down", 0.0);
    addOp(book, "grading", std::move(grading));

    OpParams contrast;
    addNum(contrast, "pivot_key", -2.5);
    addNum(contrast, "pivot_shift", 0.0);
    addNum(contrast, "pivot_per_stop", 0.0);
    addOp(book, "contrast", std::move(contrast));

    OpParams regionsOp;
    addNum(regionsOp, "cross_highlights", 0.0);
    addNum(regionsOp, "cross_shadows", 0.0);
    addOp(book, "regions", std::move(regionsOp));

    OpParams whites;
    addNum(whites, "reach_from", 1.0);
    addNum(whites, "reach_per", 0.0);
    addNum(whites, "reach_min", 0.4);
    addOp(book, "whites", std::move(whites));

    OpParams vignetteOp;
    addNum(vignetteOp, "inner", 0.4);
    addNum(vignetteOp, "inner_m", 0.5);
    addNum(vignetteOp, "inner_f", -0.4);
    addNum(vignetteOp, "inner_f2", 0.0);
    addNum(vignetteOp, "outer", 0.9);
    addNum(vignetteOp, "outer_m", 0.5);
    addNum(vignetteOp, "outer_f", 0.4);
    addNum(vignetteOp, "outer_f2", 0.0);
    addNum(vignetteOp, "falloff", 1.0);
    addNum(vignetteOp, "falloff_f", 0.0);
    addNum(vignetteOp, "falloff_m", 0.0);
    addNum(vignetteOp, "falloff_f2", 0.0);
    addNum(vignetteOp, "ease", 1.0);
    addNum(vignetteOp, "ease_f", 0.0);
    addNum(vignetteOp, "square", 8.0);
    addNum(vignetteOp, "square_exp", 3.0);
    addNum(vignetteOp, "reach", 0.0);
    addList(vignetteOp, "amount_points", {0, 20, 40, 60, 80, 100});
    addList(vignetteOp, "amount_strength", {0.0, 0.277, 0.518, 0.701, 0.831, 0.92});
    addNum(vignetteOp, "dark_gamma", 0.4545);
    addNum(vignetteOp, "divide", 0.0);
    addNum(vignetteOp, "span", 1.0);
    addList(vignetteOp, "guard_points", {0.15, 0.4, 0.65, 0.95});
    addList(vignetteOp, "guard_low", {0.0, 0.12, 0.32, 0.51});
    addList(vignetteOp, "guard_high", {0.0, 0.32, 0.73, 0.92});
    addNum(vignetteOp, "light", 0.8);
    addNum(vignetteOp, "gamma", 1.0);
    addNum(vignetteOp, "saturation", 0.0);
    addOp(book, "vignette", std::move(vignetteOp));
    return book;
}

Param paramFromJson(const fpk::editjson::Json &value) {
    Param out;
    if (value.type == fpk::editjson::Json::Type::Array) {
        if (!value.a.empty() && value.a.front().type == fpk::editjson::Json::Type::Array) {
            out.kind = Param::Kind::Curves;
            for (const auto &row : value.a) {
                if (row.type != fpk::editjson::Json::Type::Array)
                    throw std::runtime_error("tuning curve row");
                std::vector<double> curve;
                for (const auto &item : row.a) {
                    if (item.type != fpk::editjson::Json::Type::Number) throw std::runtime_error("tuning curve value");
                    curve.push_back(item.n);
                }
                out.curves.push_back(std::move(curve));
            }
            return out;
        }
        out.kind = Param::Kind::List;
        for (const auto &item : value.a) {
            if (item.type == fpk::editjson::Json::Type::Number) out.list.push_back(item.n);
            else if (item.type == fpk::editjson::Json::Type::Bool) out.list.push_back(item.b ? 1.0 : 0.0);
            else throw std::runtime_error("tuning list value");
        }
        return out;
    }
    out.kind = Param::Kind::Number;
    if (value.type == fpk::editjson::Json::Type::Number) out.number = value.n;
    else if (value.type == fpk::editjson::Json::Type::Bool) out.number = value.b ? 1.0 : 0.0;
    else if (value.type == fpk::editjson::Json::Type::String) {
        char *end = nullptr;
        out.number = std::strtod(value.s.c_str(), &end);
        if (end == value.s.c_str()) throw std::runtime_error("tuning float(string)");
    } else {
        throw std::runtime_error("tuning value");
    }
    return out;
}

void mergeText(OpBook &book, const std::string &text) {
    const auto stored = fpk::editjson::parseJson(text);
    const fpk::editjson::Json *ops = stored.find("operators");
    if (!ops) return;
    if (ops->type != fpk::editjson::Json::Type::Object) throw std::runtime_error("operators");
    for (const auto &item : ops->o) {
        auto dest = book.ops.find(item.first);
        if (dest == book.ops.end()) continue;
        if (item.second.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("operator");
        std::vector<std::pair<std::string, Param>> patch;
        for (const auto &field : item.second.o) {
            if (!dest->second.values.count(field.first)) continue;
            patch.emplace_back(field.first, paramFromJson(field.second));
        }
        for (auto &entry : patch) dest->second.values[entry.first] = std::move(entry.second);
    }
}

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw FileMissing();
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in && !in.eof()) throw std::runtime_error("tuning read");
    return ss.str();
}

OpBook loadBook() {
    OpBook book = defaults();
    std::string text;
    try {
        if (!gPath.empty()) text = readFile(gPath);
        else if (const BlobArray *blob = blobFind("local_tuning.json")) text = blobUtf8(*blob);
        else return book;
    } catch (const FileMissing &) {
        return book;
    } catch (const std::exception &) {
        return book;
    }
    try {
        mergeText(book, text);
    } catch (const std::exception &) {
    }
    return book;
}

const std::vector<double> &regionKnots() {
    static const std::vector<double> knots = [] {
        std::vector<double> v(11);
        const double step = (1.0 - 0.0) / 10.0;
        for (int i = 0; i < 10; ++i) v[static_cast<size_t>(i)] = static_cast<double>(i) * step;
        v[10] = 1.0;
        return v;
    }();
    return knots;
}

const std::vector<double> &bandKnots() {
    static const std::vector<double> knots = [] {
        std::vector<double> v(6);
        const double step = (1.0 - 0.0) / 5.0;
        for (int i = 0; i < 5; ++i) v[static_cast<size_t>(i)] = static_cast<double>(i) * step;
        v[5] = 1.0;
        return v;
    }();
    return knots;
}

void requireSize(const cv::Mat &m, const char *what) {
    if (m.empty() || m.dims != 2) throw std::runtime_error(std::string(what) + " expects a 2D image");
}

void requireF32C3(const cv::Mat &m, const char *what) {
    requireSize(m, what);
    if (m.type() != CV_32FC3) throw std::runtime_error(std::string(what) + " expects CV_32FC3");
}

float atF(const cv::Mat &m, int y, int x) {
    if (m.depth() == CV_32F) return m.channels() == 1 ? m.ptr<float>(y)[x] : m.ptr<cv::Vec3f>(y)[x][0];
    return static_cast<float>(m.channels() == 1 ? m.ptr<double>(y)[x] : m.ptr<cv::Vec3d>(y)[x][0]);
}

double atD(const cv::Mat &m, int y, int x) {
    if (m.depth() == CV_64F) return m.channels() == 1 ? m.ptr<double>(y)[x] : m.ptr<cv::Vec3d>(y)[x][0];
    return static_cast<double>(atF(m, y, x));
}

double interpAt(double x, const std::vector<double> &knots, const std::vector<double> &values) {
    if (knots.size() != values.size() || knots.empty()) throw std::runtime_error("np.interp knots");
    return fpk::npy::interp(x, knots.data(), values.data(), knots.size());
}

cv::Mat interpPlane(const cv::Mat &x, const std::vector<double> &knots, const std::vector<double> &values, bool keep64) {
    requireSize(x, "interp");
    if (x.channels() != 1) throw std::runtime_error("interp expects one channel");
    const bool out64 = keep64 || x.depth() == CV_64F;
    cv::Mat out(x.size(), out64 ? CV_64F : CV_32F);
    for (int y = 0; y < x.rows; ++y) {
        for (int col = 0; col < x.cols; ++col) {
            const double sample = atD(x, y, col);
            const double v = interpAt(sample, knots, values);
            if (out64) out.ptr<double>(y)[col] = v;
            else out.ptr<float>(y)[col] = static_cast<float>(v);
        }
    }
    return out;
}

template <class Fn>
cv::Mat mapF32(const cv::Mat &src, Fn fn) {
    cv::Mat out(src.size(), CV_32F);
    for (int y = 0; y < src.rows; ++y) {
        const float *in = src.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < src.cols; ++x) o[x] = fn(in[x]);
    }
    return out;
}

cv::Mat binaryF32(const cv::Mat &a, const cv::Mat &b, float (*op)(float, float)) {
    cv::Mat out(a.size(), CV_32F);
    for (int y = 0; y < a.rows; ++y) {
        const float *aa = a.ptr<float>(y);
        const float *bb = b.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < a.cols; ++x) o[x] = op(aa[x], bb[x]);
    }
    return out;
}

float subOp(float a, float b) { return a - b; }
float addOp(float a, float b) { return a + b; }
float mulOp(float a, float b) { return a * b; }

cv::Mat mulPyF32(const cv::Mat &a, double scale) {
    const float s = static_cast<float>(scale);
    cv::Mat out(a.size(), a.type());
    if (a.channels() == 1) {
        for (int y = 0; y < a.rows; ++y) {
            const float *in = a.ptr<float>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < a.cols; ++x) o[x] = in[x] * s;
        }
        return out;
    }
    for (int y = 0; y < a.rows; ++y) {
        const cv::Vec3f *in = a.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < a.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = in[x][c] * s;
    }
    return out;
}

cv::Mat mulNp(const cv::Mat &a, double scale) {
    cv::Mat out(a.size(), a.channels() == 1 ? CV_64F : CV_64FC3);
    if (a.channels() == 1) {
        for (int y = 0; y < a.rows; ++y) {
            double *o = out.ptr<double>(y);
            for (int x = 0; x < a.cols; ++x) o[x] = static_cast<double>(atF(a, y, x)) * scale;
        }
        return out;
    }
    for (int y = 0; y < a.rows; ++y) {
        const cv::Vec3f *in = a.ptr<cv::Vec3f>(y);
        cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
        for (int x = 0; x < a.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = static_cast<double>(in[x][c]) * scale;
    }
    return out;
}

std::vector<float> flattenF32(const cv::Mat &m) {
    std::vector<float> out;
    out.reserve(static_cast<size_t>(m.rows) * m.cols * m.channels());
    if (m.channels() == 1) {
        for (int y = 0; y < m.rows; ++y) {
            const float *row = m.ptr<float>(y);
            out.insert(out.end(), row, row + m.cols);
        }
        return out;
    }
    for (int y = 0; y < m.rows; ++y) {
        const cv::Vec3f *row = m.ptr<cv::Vec3f>(y);
        for (int x = 0; x < m.cols; ++x)
            for (int c = 0; c < 3; ++c) out.push_back(row[x][c]);
    }
    return out;
}

std::vector<double> flattenF64(const cv::Mat &m) {
    std::vector<double> out;
    out.reserve(static_cast<size_t>(m.rows) * m.cols * m.channels());
    if (m.channels() == 1) {
        for (int y = 0; y < m.rows; ++y) {
            const double *row = m.ptr<double>(y);
            out.insert(out.end(), row, row + m.cols);
        }
        return out;
    }
    for (int y = 0; y < m.rows; ++y) {
        const cv::Vec3d *row = m.ptr<cv::Vec3d>(y);
        for (int x = 0; x < m.cols; ++x)
            for (int c = 0; c < 3; ++c) out.push_back(row[x][c]);
    }
    return out;
}

float stdF32(const std::vector<float> &flat) {
    if (flat.empty()) return 0.f;
    const float mean = fpk::npy::meanF32(flat);
    std::vector<float> sq(flat.size());
    for (size_t i = 0; i < flat.size(); ++i) {
        const float d = flat[i] - mean;
        sq[i] = d * d;
    }
    return std::sqrt(fpk::npy::meanF32(sq));
}

double stdF64(const std::vector<double> &flat) {
    if (flat.empty()) return 0.0;
    const double mean = fpk::npy::meanF64(flat);
    std::vector<double> sq(flat.size());
    for (size_t i = 0; i < flat.size(); ++i) {
        const double d = flat[i] - mean;
        sq[i] = d * d;
    }
    return std::sqrt(fpk::npy::meanF64(sq));
}

double numpyStdPy(const cv::Mat &m) {
    if (m.depth() == CV_32F) return static_cast<double>(stdF32(flattenF32(m)));
    if (m.depth() == CV_64F) return stdF64(flattenF64(m));
    throw std::runtime_error("std dtype");
}

cv::Mat divPyFixed(const cv::Mat &m, double divisor) {
    if (m.depth() == CV_32F) {
        const float d = static_cast<float>(divisor);
        cv::Mat out(m.size(), m.type());
        if (m.channels() == 1) {
            for (int y = 0; y < m.rows; ++y) {
                const float *in = m.ptr<float>(y);
                float *o = out.ptr<float>(y);
                for (int x = 0; x < m.cols; ++x) o[x] = in[x] / d;
            }
            return out;
        }
        for (int y = 0; y < m.rows; ++y) {
            const cv::Vec3f *in = m.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < m.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = in[x][c] / d;
        }
        return out;
    }
    cv::Mat out(m.size(), m.type());
    if (m.channels() == 1) {
        for (int y = 0; y < m.rows; ++y) {
            const double *in = m.ptr<double>(y);
            double *o = out.ptr<double>(y);
            for (int x = 0; x < m.cols; ++x) o[x] = in[x] / divisor;
        }
        return out;
    }
    for (int y = 0; y < m.rows; ++y) {
        const cv::Vec3d *in = m.ptr<cv::Vec3d>(y);
        cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
        for (int x = 0; x < m.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = in[x][c] / divisor;
    }
    return out;
}

cv::Mat clipPlane(const cv::Mat &m, double lo, double hi) {
    if (m.depth() == CV_32F) {
        const float a = static_cast<float>(lo);
        const float b = static_cast<float>(hi);
        return mapF32(m, [&](float v) { return std::min(b, std::max(a, v)); });
    }
    cv::Mat out(m.size(), CV_64F);
    for (int y = 0; y < m.rows; ++y) {
        const double *in = m.ptr<double>(y);
        double *o = out.ptr<double>(y);
        for (int x = 0; x < m.cols; ++x) o[x] = std::min(hi, std::max(lo, in[x]));
    }
    return out;
}

cv::Mat powPlane(const cv::Mat &m, double exponent) {
    if (m.depth() == CV_32F) {
        const float e = static_cast<float>(exponent);
        return mapF32(m, [&](float v) { return std::pow(v, e); });
    }
    cv::Mat out(m.size(), CV_64F);
    for (int y = 0; y < m.rows; ++y) {
        const double *in = m.ptr<double>(y);
        double *o = out.ptr<double>(y);
        for (int x = 0; x < m.cols; ++x) o[x] = std::pow(in[x], exponent);
    }
    return out;
}

cv::Mat maxScalar(const cv::Mat &m, double bound) {
    if (m.depth() == CV_32F) {
        const float b = static_cast<float>(bound);
        return mapF32(m, [&](float v) { return std::max(v, b); });
    }
    cv::Mat out(m.size(), CV_64F);
    for (int y = 0; y < m.rows; ++y) {
        const double *in = m.ptr<double>(y);
        double *o = out.ptr<double>(y);
        for (int x = 0; x < m.cols; ++x) o[x] = std::max(in[x], bound);
    }
    return out;
}

float encodeOne(double v, bool pro) {
    v = std::min(1.0, std::max(0.0, v));
    double y;
    if (pro) y = std::pow(v, 1.0 / 1.8);
    else if (v <= 0.0031308) y = v * 12.92;
    else y = 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    return static_cast<float>(y);
}

cv::Mat encodeDesk(const cv::Mat &linear, const std::string &space) {
    if (linear.depth() == CV_32F) return encodeSpace(linear, space);
    const bool pro = space == PROPHOTO;
    cv::Mat out(linear.size(), linear.channels() == 1 ? CV_32F : CV_32FC3);
    if (linear.channels() == 1) {
        for (int y = 0; y < linear.rows; ++y) {
            const double *in = linear.ptr<double>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < linear.cols; ++x) o[x] = encodeOne(in[x], pro);
        }
        return out;
    }
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3d *in = linear.ptr<cv::Vec3d>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = encodeOne(in[x][c], pro);
    }
    return out;
}

cv::Mat clipImage(const cv::Mat &m, double lo, double hi) {
    if (m.depth() == CV_32F && m.channels() == 3) {
        const float a = static_cast<float>(lo);
        const float b = static_cast<float>(hi);
        cv::Mat out(m.size(), CV_32FC3);
        for (int y = 0; y < m.rows; ++y) {
            const cv::Vec3f *in = m.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < m.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = std::min(b, std::max(a, in[x][c]));
        }
        return out;
    }
    if (m.depth() == CV_64F && m.channels() == 3) {
        cv::Mat out(m.size(), CV_64FC3);
        for (int y = 0; y < m.rows; ++y) {
            const cv::Vec3d *in = m.ptr<cv::Vec3d>(y);
            cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
            for (int x = 0; x < m.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = std::min(hi, std::max(lo, in[x][c]));
        }
        return out;
    }
    if (m.channels() == 1) return clipPlane(m, lo, hi);
    throw std::runtime_error("clipImage");
}

cv::Mat normalF32(int height, int width, std::uint64_t seed) {
    const size_t n = static_cast<size_t>(height) * static_cast<size_t>(width);
    std::vector<double> raw(n);
    standardNormal(seed, raw.data(), n);
    cv::Mat out(height, width, CV_32F);
    float *p = out.ptr<float>();
    for (size_t i = 0; i < n; ++i) p[i] = static_cast<float>(raw[i]);
    return out;
}

void appendUtf8(std::string &out, std::uint32_t cp) {
    if (cp < 0x80u) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

PyJson toPyJson(const PyValue &value) {
    switch (value.kind) {
    case PyValue::Kind::Null:
        return pyNull();
    case PyValue::Kind::Bool:
        return pyBool(value.boolean);
    case PyValue::Kind::Int:
        return pyInt(value.integer);
    case PyValue::Kind::Float:
        return pyFloat(value.number);
    case PyValue::Kind::String:
        return pyStr(value.text);
    case PyValue::Kind::Array: {
        std::vector<PyJson> items;
        items.reserve(value.array.size());
        for (const PyValue &item : value.array) items.push_back(toPyJson(item));
        return pyArr(std::move(items));
    }
    case PyValue::Kind::Object: {
        std::vector<std::pair<std::string, PyJson>> items;
        items.reserve(value.object.size());
        for (const auto &item : value.object) items.emplace_back(item.first, toPyJson(item.second));
        return pyObj(std::move(items));
    }
    }
    throw std::runtime_error("py value");
}

class PyParser {
public:
    explicit PyParser(const std::string &text) : text_(text) {}
    PyValue parse() {
        skip();
        PyValue value = parseValue();
        skip();
        if (i_ != text_.size()) throw std::runtime_error("trailing json");
        return value;
    }

private:
    const std::string &text_;
    size_t i_ = 0;

    void skip() {
        while (i_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[i_]))) ++i_;
    }
    char peek() {
        skip();
        return i_ < text_.size() ? text_[i_] : '\0';
    }
    char get() {
        if (i_ >= text_.size()) throw std::runtime_error("truncated json");
        return text_[i_++];
    }
    PyValue parseValue() {
        const char c = peek();
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') {
            PyValue out;
            out.kind = PyValue::Kind::String;
            out.text = parseString();
            return out;
        }
        if (c == 't' || c == 'f') return parseBool();
        if (c == 'n') {
            if (text_.compare(i_, 4, "null") != 0) throw std::runtime_error("null");
            i_ += 4;
            return PyValue{};
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        throw std::runtime_error("json value");
    }
    PyValue parseObject() {
        get();
        PyValue out;
        out.kind = PyValue::Kind::Object;
        if (peek() == '}') {
            get();
            return out;
        }
        while (true) {
            if (peek() != '"') throw std::runtime_error("json key");
            const std::string key = parseString();
            if (get() != ':') throw std::runtime_error("json colon");
            PyValue child = parseValue();
            bool replaced = false;
            for (auto &item : out.object) {
                if (item.first == key) {
                    item.second = std::move(child);
                    replaced = true;
                    break;
                }
            }
            if (!replaced) out.object.emplace_back(key, std::move(child));
            const char next = peek();
            if (next == ',') {
                get();
                continue;
            }
            if (next == '}') {
                get();
                return out;
            }
            throw std::runtime_error("json object");
        }
    }
    PyValue parseArray() {
        get();
        PyValue out;
        out.kind = PyValue::Kind::Array;
        if (peek() == ']') {
            get();
            return out;
        }
        while (true) {
            out.array.push_back(parseValue());
            const char next = peek();
            if (next == ',') {
                get();
                continue;
            }
            if (next == ']') {
                get();
                return out;
            }
            throw std::runtime_error("json array");
        }
    }
    int hex4() {
        int code = 0;
        for (int k = 0; k < 4; ++k) {
            if (i_ >= text_.size()) throw std::runtime_error("json unicode");
            const char h = text_[i_++];
            code <<= 4;
            if (h >= '0' && h <= '9') code += h - '0';
            else if (h >= 'a' && h <= 'f') code += h - 'a' + 10;
            else if (h >= 'A' && h <= 'F') code += h - 'A' + 10;
            else throw std::runtime_error("json unicode");
        }
        return code;
    }
    std::string parseString() {
        if (get() != '"') throw std::runtime_error("json string");
        std::string out;
        while (true) {
            if (i_ >= text_.size()) throw std::runtime_error("json string");
            const char c = get();
            if (c == '"') return out;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            const char e = get();
            if (e == '"' || e == '\\' || e == '/') out.push_back(e);
            else if (e == 'b') out.push_back('\b');
            else if (e == 'f') out.push_back('\f');
            else if (e == 'n') out.push_back('\n');
            else if (e == 'r') out.push_back('\r');
            else if (e == 't') out.push_back('\t');
            else if (e == 'u') {
                std::uint32_t cp = static_cast<std::uint32_t>(hex4());
                if (cp >= 0xD800u && cp <= 0xDBFFu && i_ + 1 < text_.size() && text_[i_] == '\\' && text_[i_ + 1] == 'u') {
                    i_ += 2;
                    const std::uint32_t low = static_cast<std::uint32_t>(hex4());
                    if (low < 0xDC00u || low > 0xDFFFu) throw std::runtime_error("json surrogate");
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                } else if (cp >= 0xD800u && cp <= 0xDFFFu) {
                    throw std::runtime_error("NOT-PORTED: lone JSON surrogate in save_tuning");
                }
                appendUtf8(out, cp);
            } else {
                throw std::runtime_error("json escape");
            }
        }
    }
    PyValue parseBool() {
        PyValue out;
        out.kind = PyValue::Kind::Bool;
        if (text_.compare(i_, 4, "true") == 0) {
            out.boolean = true;
            i_ += 4;
            return out;
        }
        if (text_.compare(i_, 5, "false") == 0) {
            i_ += 5;
            return out;
        }
        throw std::runtime_error("json bool");
    }
    PyValue parseNumber() {
        const size_t start = i_;
        if (peek() == '-') get();
        if (i_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[i_]))) throw std::runtime_error("json number");
        while (i_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i_]))) ++i_;
        const std::string token = text_.substr(start, i_ - start);
        bool floating = false;
        if (i_ < text_.size() && text_[i_] == '.') {
            floating = true;
            ++i_;
            while (i_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i_]))) ++i_;
        }
        if (i_ < text_.size() && (text_[i_] == 'e' || text_[i_] == 'E')) {
            floating = true;
            ++i_;
            if (i_ < text_.size() && (text_[i_] == '+' || text_[i_] == '-')) ++i_;
            while (i_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i_]))) ++i_;
        }
        const std::string full = text_.substr(start, i_ - start);
        PyValue out;
        if (!floating) {
            std::string digits = token[0] == '-' ? token.substr(1) : token;
            if (digits.size() > 1 && digits[0] == '0') throw std::runtime_error("json leading zero");
            out.kind = PyValue::Kind::Int;
            out.integer = (digits == "0") ? "0" : token;
            return out;
        }
        char *end = nullptr;
        out.kind = PyValue::Kind::Float;
        out.number = std::strtod(full.c_str(), &end);
        if (end != full.c_str() + full.size()) throw std::runtime_error("json float");
        return out;
    }
};

std::string hostNewlines(std::string text) {
#if defined(_WIN32)
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        if (c == '\n') out += "\r\n";
        else out.push_back(c);
    }
    return out;
#else
    return text;
#endif
}

void replaceFile(const std::filesystem::path &partial, const std::filesystem::path &dest) {
#if defined(_WIN32)
    if (!MoveFileExW(partial.wstring().c_str(), dest.wstring().c_str(), MOVEFILE_REPLACE_EXISTING))
        throw std::runtime_error("save_tuning replace failed");
#else
    std::filesystem::rename(partial, dest);
#endif
}

cv::Mat mulImageByPlane(const cv::Mat &rgb, const cv::Mat &plane) {
    const bool wide = rgb.depth() == CV_64F || plane.depth() == CV_64F;
    cv::Mat out(rgb.size(), wide ? CV_64FC3 : CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        for (int x = 0; x < rgb.cols; ++x) {
            if (!wide) {
                const float k = plane.ptr<float>(y)[x];
                const cv::Vec3f in = rgb.ptr<cv::Vec3f>(y)[x];
                cv::Vec3f &o = out.ptr<cv::Vec3f>(y)[x];
                for (int c = 0; c < 3; ++c) o[c] = in[c] * k;
            } else {
                const double k = atD(plane, y, x);
                cv::Vec3d &o = out.ptr<cv::Vec3d>(y)[x];
                if (rgb.depth() == CV_32F) {
                    const cv::Vec3f in = rgb.ptr<cv::Vec3f>(y)[x];
                    for (int c = 0; c < 3; ++c) o[c] = static_cast<double>(in[c]) * k;
                } else {
                    const cv::Vec3d in = rgb.ptr<cv::Vec3d>(y)[x];
                    for (int c = 0; c < 3; ++c) o[c] = in[c] * k;
                }
            }
        }
    }
    return out;
}

}  // namespace

void setTuningFile(const std::string &path) {
    std::lock_guard<std::mutex> lock(gMu);
    gPath = path;
    gReady = false;
}

const OpBook &tuning() {
    std::lock_guard<std::mutex> lock(gMu);
    if (!gReady) {
        gBook = loadBook();
        gReady = true;
    }
    return gBook;
}

void localMiscForget() {
    std::lock_guard<std::mutex> lock(gMu);
    gReady = false;
    gBook = OpBook{};
}

std::string tuningReport() {
    const OpBook &book = tuning();
    std::string out;
    for (const std::string &name : book.order) {
        const OpParams &op = book.ops.at(name);
        for (const std::string &key : op.order) {
            const Param &value = op.values.at(key);
            out += name;
            out.push_back('\t');
            out += key;
            out.push_back('\t');
            if (value.kind == Param::Kind::Number) {
                out += "n\t";
                out += hexF64(value.number);
            } else if (value.kind == Param::Kind::List) {
                out += "l\t";
                for (double item : value.list) out += hexF64(item);
            } else {
                out += "c\t";
                out += std::to_string(value.curves.size());
                for (const auto &curve : value.curves) {
                    out.push_back(':');
                    out += std::to_string(curve.size());
                    out.push_back(':');
                    for (double item : curve) out += hexF64(item);
                }
            }
            out.push_back('\n');
        }
    }
    return out;
}

PyValue parseStoredJson(const std::string &text) { return PyParser(text).parse(); }

void saveTuning(const PyValue &stored) {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(gMu);
        path = gPath;
    }
    if (path.empty()) {
        throw std::runtime_error(
            "NOT-PORTED: save_tuning writes photoCulling/data/local_tuning.json; setTuningFile was not called and the edit blob is not a writable file");
    }
    const std::filesystem::path dest(path);
    const std::filesystem::path partial = std::filesystem::path(dest).replace_extension(".json.partial");
    Dumps options;
    options.indent = 1;
    const std::string body = hostNewlines(dumps(toPyJson(stored), options));
    {
        std::ofstream out(partial, std::ios::binary);
        if (!out) throw std::runtime_error("save_tuning partial");
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!out) throw std::runtime_error("save_tuning partial");
    }
    replaceFile(partial, dest);
}

OpParams opParamsFromJson(const std::string &objectText) {
    const auto json = fpk::editjson::parseJson(objectText);
    if (json.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("operator json");
    OpParams op;
    for (const auto &field : json.o) {
        op.order.push_back(field.first);
        op.values.emplace(field.first, paramFromJson(field.second));
    }
    return op;
}

cv::Mat luma(const cv::Mat &linear, const std::string &space) {
    requireSize(linear, "luma");
    if (linear.channels() != 3) throw std::runtime_error("luma expects 3 channels");
    if (space != SRGB && space != PROPHOTO) throw std::runtime_error("luma unknown space");
    if (linear.depth() == CV_32F) return lumaSpace(linear, space);
    if (linear.depth() != CV_64F) throw std::runtime_error("luma dtype");
    const float w0 = space == PROPHOTO ? 0.2880402f : 0.2126729f;
    const float w1 = space == PROPHOTO ? 0.7118741f : 0.7151522f;
    const float w2 = space == PROPHOTO ? 0.0000857f : 0.0721750f;
    cv::Mat out(linear.size(), CV_32F);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3d *in = linear.ptr<cv::Vec3d>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) {
            const double a = in[x][0] * static_cast<double>(w0);
            const double b = in[x][1] * static_cast<double>(w1);
            const double c = in[x][2] * static_cast<double>(w2);
            o[x] = static_cast<float>((a + b) + c);
        }
    }
    return out;
}

int pixels(double fraction, const cv::Mat &rgb) {
    const double edge = static_cast<double>(std::max(rgb.rows, rgb.cols));
    return std::max(1, static_cast<int>(roundInt(fraction * edge)));
}

cv::Mat box(const cv::Mat &x, int size) {
    requireSize(x, "box");
    if (size < 1) throw std::runtime_error("box size");
    cv::Mat out;
    cv::blur(x, out, cv::Size(size, size), cv::Point(-1, -1), cv::BORDER_REFLECT_101);
    return out;
}

cv::Mat gaussian(const cv::Mat &x, double sigma) {
    requireSize(x, "gaussian");
    cv::Mat out;
    cv::GaussianBlur(x, out, cv::Size(0, 0), sigma, 0.0, cv::BORDER_REFLECT_101);
    return out;
}

cv::Mat interp(const cv::Mat &x, const std::vector<double> &knots, const std::vector<double> &values) {
    return interpPlane(x, knots, values, false);
}

cv::Mat npInterp(const cv::Mat &x, const std::vector<double> &knots, const std::vector<double> &values) {
    return interpPlane(x, knots, values, true);
}

cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius, double eps) {
    requireSize(guide, "guided");
    requireSize(source, "guided");
    if (guide.type() != CV_32F || source.type() != CV_32F || guide.size() != source.size())
        throw std::runtime_error(
            "NOT-PORTED: guided on a dtype other than float32 single-channel; every caller in local_ops passes float32");
    const int size = 2 * radius + 1;
    cv::Mat product(guide.size(), CV_32F);
    cv::Mat square(guide.size(), CV_32F);
    for (int y = 0; y < guide.rows; ++y) {
        const float *g = guide.ptr<float>(y);
        const float *s = source.ptr<float>(y);
        float *p = product.ptr<float>(y);
        float *q = square.ptr<float>(y);
        for (int x = 0; x < guide.cols; ++x) {
            p[x] = g[x] * s[x];
            q[x] = g[x] * g[x];
        }
    }
    const cv::Mat meanI = box(guide, size);
    const cv::Mat meanP = box(source, size);
    const cv::Mat meanProd = box(product, size);
    const cv::Mat meanSquare = box(square, size);
    const float epsF = static_cast<float>(eps);
    cv::Mat a(guide.size(), CV_32F);
    cv::Mat b(guide.size(), CV_32F);
    for (int y = 0; y < guide.rows; ++y) {
        const float *mi = meanI.ptr<float>(y);
        const float *mp = meanP.ptr<float>(y);
        const float *prod = meanProd.ptr<float>(y);
        const float *sq = meanSquare.ptr<float>(y);
        float *aa = a.ptr<float>(y);
        float *bb = b.ptr<float>(y);
        for (int x = 0; x < guide.cols; ++x) {
            const float cov = prod[x] - mi[x] * mp[x];
            const float var = sq[x] - mi[x] * mi[x];
            aa[x] = cov / (var + epsF);
            bb[x] = mp[x] - aa[x] * mi[x];
        }
    }
    const cv::Mat meanA = box(a, size);
    const cv::Mat meanB = box(b, size);
    cv::Mat out(guide.size(), CV_32F);
    for (int y = 0; y < guide.rows; ++y) {
        const float *ma = meanA.ptr<float>(y);
        const float *mb = meanB.ptr<float>(y);
        const float *g = guide.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < guide.cols; ++x) o[x] = ma[x] * g[x] + mb[x];
    }
    return out;
}

cv::Mat smoothBase(const cv::Mat &picture, double fraction, double eps) {
    const double exact = std::max(1.0, fraction * static_cast<double>(std::max(picture.rows, picture.cols)));
    const int low = static_cast<int>(std::trunc(exact));
    const double share = exact - static_cast<double>(low);
    cv::Mat smooth = guided(picture, picture, low, eps);
    if (share < 1e-3) return smooth;
    const cv::Mat next = guided(picture, picture, low + 1, eps);
    const float shareF = static_cast<float>(share);
    cv::Mat out(picture.size(), CV_32F);
    for (int y = 0; y < picture.rows; ++y) {
        const float *s = smooth.ptr<float>(y);
        const float *n = next.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < picture.cols; ++x) {
            const float delta = n[x] - s[x];
            o[x] = s[x] + delta * shareF;
        }
    }
    return out;
}

cv::Mat withSaturation(const cv::Mat &rgb, double factor, const std::string &space) {
    if (factor == 1.0) return rgb;
    requireSize(rgb, "withSaturation");
    const cv::Mat light = luma(rgb, space);
    const bool wide = rgb.depth() == CV_64F;
    cv::Mat out(rgb.size(), wide ? CV_64FC3 : CV_32FC3);
    const float factorF = static_cast<float>(factor);
    for (int y = 0; y < rgb.rows; ++y) {
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            if (!wide) {
                const cv::Vec3f in = rgb.ptr<cv::Vec3f>(y)[x];
                cv::Vec3f &o = out.ptr<cv::Vec3f>(y)[x];
                for (int c = 0; c < 3; ++c) {
                    const float diff = in[c] - L[x];
                    o[c] = L[x] + diff * factorF;
                }
            } else {
                const cv::Vec3d in = rgb.ptr<cv::Vec3d>(y)[x];
                cv::Vec3d &o = out.ptr<cv::Vec3d>(y)[x];
                for (int c = 0; c < 3; ++c) {
                    const double diff = in[c] - static_cast<double>(L[x]);
                    o[c] = static_cast<double>(L[x]) + diff * factor;
                }
            }
        }
    }
    return out;
}

cv::Mat withSaturation(const cv::Mat &rgb, const cv::Mat &factor, const std::string &space) {
    requireSize(rgb, "withSaturation");
    requireSize(factor, "withSaturation");
    if (factor.rows != rgb.rows || factor.cols != rgb.cols) throw std::runtime_error("withSaturation factor shape");
    cv::Mat factorCast;
    if (factor.depth() == rgb.depth()) factorCast = factor;
    else factor.convertTo(factorCast, rgb.depth());
    const cv::Mat light = luma(rgb, space);
    const bool wide = rgb.depth() == CV_64F;
    cv::Mat out(rgb.size(), wide ? CV_64FC3 : CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            if (!wide) {
                const float k = factorCast.channels() == 1 ? factorCast.ptr<float>(y)[x] : factorCast.ptr<cv::Vec3f>(y)[x][0];
                const cv::Vec3f in = rgb.ptr<cv::Vec3f>(y)[x];
                cv::Vec3f &o = out.ptr<cv::Vec3f>(y)[x];
                for (int c = 0; c < 3; ++c) {
                    const float used = factorCast.channels() == 1 ? k : factorCast.ptr<cv::Vec3f>(y)[x][c];
                    const float diff = in[c] - L[x];
                    o[c] = L[x] + diff * used;
                }
            } else {
                const cv::Vec3d in = rgb.ptr<cv::Vec3d>(y)[x];
                cv::Vec3d &o = out.ptr<cv::Vec3d>(y)[x];
                for (int c = 0; c < 3; ++c) {
                    const double used = factorCast.channels() == 1 ? factorCast.ptr<double>(y)[x]
                                                                   : factorCast.ptr<cv::Vec3d>(y)[x][c];
                    const double diff = in[c] - static_cast<double>(L[x]);
                    o[c] = static_cast<double>(L[x]) + diff * used;
                }
            }
        }
    }
    return out;
}

cv::Mat localMiscSmoothstep(double edge0, double edge1, const cv::Mat &value) {
    requireSize(value, "smoothstep");
    if (value.channels() != 1) throw std::runtime_error("smoothstep expects one channel");
    const double span = std::max(edge1 - edge0, 1e-6);
    if (value.depth() == CV_32F) {
        const float edge = static_cast<float>(edge0);
        const float spanF = static_cast<float>(span);
        return mapF32(value, [&](float v) {
            float t = (v - edge) / spanF;
            t = std::min(1.f, std::max(0.f, t));
            const float tt = t * t;
            const float two = 2.f * t;
            const float three = 3.f - two;
            return tt * three;
        });
    }
    cv::Mat out(value.size(), CV_64F);
    for (int y = 0; y < value.rows; ++y) {
        const double *in = value.ptr<double>(y);
        double *o = out.ptr<double>(y);
        for (int x = 0; x < value.cols; ++x) {
            double t = (in[x] - edge0) / span;
            t = std::min(1.0, std::max(0.0, t));
            const double tt = t * t;
            const double two = 2.0 * t;
            const double three = 3.0 - two;
            o[x] = tt * three;
        }
    }
    return out;
}

namespace {

cv::Mat powImage(const cv::Mat &rgb, double exponent) {
    if (rgb.type() == CV_32FC3) {
        const float e = static_cast<float>(exponent);
        cv::Mat out(rgb.size(), CV_32FC3);
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < rgb.cols; ++x)
                for (int c = 0; c < 3; ++c) o[x][c] = std::pow(in[x][c], e);
        }
        return out;
    }
    cv::Mat out(rgb.size(), CV_64FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3d *in = rgb.ptr<cv::Vec3d>(y);
        cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = std::pow(in[x][c], exponent);
    }
    return out;
}

cv::Mat detailFromGain(const cv::Mat &coarse, const cv::Mat &base, const cv::Mat &gainInterp, double strength,
                       bool strengthNumpy) {
    const bool wide = strengthNumpy;
    cv::Mat out(coarse.size(), wide ? CV_64F : CV_32F);
    for (int y = 0; y < coarse.rows; ++y) {
        const float *c = coarse.ptr<float>(y);
        const float *b = base.ptr<float>(y);
        const float *g = gainInterp.ptr<float>(y);
        for (int x = 0; x < coarse.cols; ++x) {
            const float delta = c[x] - b[x];
            if (!wide) {
                const float scale = static_cast<float>(strength) * g[x];
                const float gain = 1.f + scale;
                out.ptr<float>(y)[x] = delta * gain;
            } else {
                const double scale = strength * static_cast<double>(g[x]);
                const double gain = 1.0 + scale;
                out.ptr<double>(y)[x] = static_cast<double>(delta) * gain;
            }
        }
    }
    return out;
}

cv::Mat sumTone(const cv::Mat &base, const cv::Mat &shift, const cv::Mat &detail, const cv::Mat *kept, double lo,
                double hi) {
    const bool wide = shift.depth() == CV_64F || detail.depth() == CV_64F;
    cv::Mat out(base.size(), wide ? CV_64F : CV_32F);
    const float loF = static_cast<float>(lo);
    const float hiF = static_cast<float>(hi);
    for (int y = 0; y < base.rows; ++y) {
        for (int x = 0; x < base.cols; ++x) {
            if (!wide) {
                float s = base.ptr<float>(y)[x] + shift.ptr<float>(y)[x];
                s = s + detail.ptr<float>(y)[x];
                s = s + (kept ? kept->ptr<float>(y)[x] : 0.f);
                out.ptr<float>(y)[x] = std::min(hiF, std::max(loF, s));
            } else {
                double s = static_cast<double>(base.ptr<float>(y)[x]) + atD(shift, y, x);
                s = s + atD(detail, y, x);
                s = s + (kept ? static_cast<double>(kept->ptr<float>(y)[x]) : 0.0);
                out.ptr<double>(y)[x] = std::min(hi, std::max(lo, s));
            }
        }
    }
    return out;
}

cv::Mat ratioPower(const cv::Mat &target, const cv::Mat &light) {
    const bool wide = target.depth() == CV_64F;
    cv::Mat out(target.size(), wide ? CV_64F : CV_32F);
    const float expF = static_cast<float>(2.2);
    for (int y = 0; y < target.rows; ++y) {
        const float *L = light.ptr<float>(y);
        for (int x = 0; x < target.cols; ++x) {
            if (!wide) {
                const float q = target.ptr<float>(y)[x] / L[x];
                out.ptr<float>(y)[x] = std::pow(q, expF);
            } else {
                const double q = target.ptr<double>(y)[x] / static_cast<double>(L[x]);
                out.ptr<double>(y)[x] = std::pow(q, 2.2);
            }
        }
    }
    return out;
}

cv::Mat saturationFactor(const cv::Mat &ratio, double saturation) {
    const bool wide = ratio.depth() == CV_64F;
    cv::Mat out(ratio.size(), wide ? CV_64F : CV_32F);
    const float satF = static_cast<float>(saturation);
    for (int y = 0; y < ratio.rows; ++y) {
        for (int x = 0; x < ratio.cols; ++x) {
            if (!wide) {
                const float gap = 1.f - ratio.ptr<float>(y)[x];
                const float scaled = satF * gap;
                const float v = 1.f + scaled;
                out.ptr<float>(y)[x] = std::min(3.f, std::max(0.f, v));
            } else {
                const double gap = 1.0 - ratio.ptr<double>(y)[x];
                const double scaled = saturation * gap;
                const double v = 1.0 + scaled;
                out.ptr<double>(y)[x] = std::min(3.0, std::max(0.0, v));
            }
        }
    }
    return out;
}

}  // namespace

cv::Mat regionTone(const cv::Mat &rgb, double amount, const OpParams &p, const std::string &space) {
    requireF32C3(rgb, "regionTone");
    const cv::Mat linear = decodeSpace(rgb, space);
    cv::Mat yPlane = maxScalar(luma(linear, space), 1e-6);
    const float lightExp = static_cast<float>(1.0 / 2.2);
    cv::Mat light = mapF32(yPlane, [&](float v) { return std::pow(v, lightExp); });
    const double sigma = num(p, "fine_radius") * static_cast<double>(std::max(rgb.rows, rgb.cols));
    cv::Mat kept;
    const cv::Mat *keptPtr = nullptr;
    cv::Mat coarse = light;
    if (truthy(param(p, "fine_keep")) && sigma > 0.1) {
        const cv::Mat blurred = gaussian(light, sigma);
        const cv::Mat delta = binaryF32(light, blurred, subOp);
        kept = mulPyF32(delta, num(p, "fine_keep"));
        coarse = binaryF32(light, kept, subOp);
        keptPtr = &kept;
    }
    const cv::Mat base = clipPlane(smoothBase(coarse, num(p, "radius"), num(p, "eps")), 0.0, 1.0);
    bool strengthNumpy = false;
    double strength = std::fabs(amount);
    if (truthy(param(p, "key_power"))) {
        const double key = photoKey(yPlane);
        const double clipped = std::min(0.95, std::max(0.05, key));
        strength = std::fabs(amount) * std::pow(clipped / num(p, "key_ref"), num(p, "key_power"));
        strengthNumpy = true;
    }
    const cv::Mat shiftInterp = interp(base, regionKnots(), numList(p, "shift"));
    cv::Mat shift = strengthNumpy ? mulNp(shiftInterp, strength) : mulPyF32(shiftInterp, strength);
    if (truthy(param(p, "hold"))) {
        const float holdF = static_cast<float>(num(p, "hold"));
        const float floor = static_cast<float>(1e-4);
        cv::Mat factor(base.size(), CV_32F);
        for (int y = 0; y < base.rows; ++y) {
            const float *c = coarse.ptr<float>(y);
            const float *b = base.ptr<float>(y);
            float *o = factor.ptr<float>(y);
            for (int x = 0; x < base.cols; ++x) {
                const float denom = std::max(b[x], floor);
                float ratio = c[x] / denom;
                ratio = std::min(1.f, std::max(0.f, ratio));
                o[x] = std::pow(ratio, holdF);
            }
        }
        if (shift.depth() == CV_64F) {
            cv::Mat next(shift.size(), CV_64F);
            for (int y = 0; y < shift.rows; ++y) {
                const double *s = shift.ptr<double>(y);
                const float *f = factor.ptr<float>(y);
                double *o = next.ptr<double>(y);
                for (int x = 0; x < shift.cols; ++x) o[x] = s[x] * static_cast<double>(f[x]);
            }
            shift = next;
        } else {
            shift = binaryF32(shift, factor, mulOp);
        }
    }
    cv::Mat detail;
    if (truthy(param(p, "band_detail"))) {
        const Param &bands = param(p, "band_detail");
        if (bands.kind != Param::Kind::Curves)
            throw std::runtime_error("NOT-PORTED: band_detail is not a list of curves");
        const int count = static_cast<int>(bands.curves.size());
        cv::Mat finer = coarse;
        const bool wide = strengthNumpy;
        detail = cv::Mat(coarse.size(), wide ? CV_64F : CV_32F);
        for (int index = 0; index < count; ++index) {
            cv::Mat smoother;
            if (index == count - 1) smoother = base;
            else {
                const double frac = num(p, "radius") / std::pow(3.0, static_cast<double>(count - 1 - index));
                smoother = smoothBase(coarse, frac, num(p, "eps"));
            }
            const cv::Mat gainInterp = interp(base, bandKnots(), bands.curves[static_cast<size_t>(index)]);
            const cv::Mat piece = detailFromGain(finer, smoother, gainInterp, strength, strengthNumpy);
            if (index == 0) detail = piece;
            else if (!wide) detail = binaryF32(detail, piece, addOp);
            else {
                for (int y = 0; y < detail.rows; ++y) {
                    double *d = detail.ptr<double>(y);
                    const double *q = piece.ptr<double>(y);
                    for (int x = 0; x < detail.cols; ++x) d[x] = d[x] + q[x];
                }
            }
            finer = smoother;
        }
    } else {
        const cv::Mat gainInterp = interp(base, regionKnots(), numList(p, "detail"));
        detail = detailFromGain(coarse, base, gainInterp, strength, strengthNumpy);
    }
    const cv::Mat target = sumTone(base, shift, detail, keptPtr, 1e-4, 1.0);
    const cv::Mat ratio = ratioPower(target, light);
    cv::Mat out = mulImageByPlane(linear, ratio);
    if (truthy(param(p, "saturation"))) {
        const cv::Mat factor = saturationFactor(ratio, num(p, "saturation"));
        out = withSaturation(out, factor, space);
    }
    out = clipImage(out, 0.0, 1.0);
    return encodeDesk(out, space);
}

cv::Mat highlights(const cv::Mat &rgb, double amount, const OpParams *params, const std::string &space) {
    if (amount == 0.0) return rgb;
    const OpParams owned = params ? *params : tuning().at(amount > 0.0 ? "highlights_up" : "highlights_down");
    return regionTone(rgb, amount, owned, space);
}

cv::Mat shadows(const cv::Mat &rgb, double amount, const OpParams *params, const std::string &space) {
    if (amount == 0.0) return rgb;
    const OpParams owned = params ? *params : tuning().at(amount > 0.0 ? "shadows_up" : "shadows_down");
    return regionTone(rgb, amount, owned, space);
}

cv::Mat regions(const cv::Mat &rgb, double highlightAmount, double shadowAmount, const std::string &space) {
    const OpParams cross = tuning().at("regions");
    const double highlight =
        highlightAmount * std::max(0.0, 1.0 - num(cross, "cross_highlights") * std::fabs(shadowAmount));
    const cv::Mat mid = highlights(rgb, highlight, nullptr, space);
    const double shadow = shadowAmount * std::max(0.0, 1.0 - num(cross, "cross_shadows") * std::fabs(highlightAmount));
    return shadows(mid, shadow, nullptr, space);
}

double photoKey(const cv::Mat &plane) {
    requireSize(plane, "photoKey");
    if (plane.channels() != 1) throw std::runtime_error("photoKey expects one channel");
    if (plane.depth() != CV_32F && plane.depth() != CV_64F) throw std::runtime_error("photoKey dtype");
    const int step = std::max(1, std::max(plane.rows, plane.cols) / 256);
    std::vector<float> logs;
    const float add = static_cast<float>(1e-4);
    for (int y = 0; y < plane.rows; y += step) {
        for (int x = 0; x < plane.cols; x += step) {
            float sample = plane.depth() == CV_32F ? plane.ptr<float>(y)[x] : static_cast<float>(plane.ptr<double>(y)[x]);
            sample = sample + add;
            logs.push_back(std::log(sample));
        }
    }
    if (logs.empty()) throw std::runtime_error("photoKey empty");
    const float mean = fpk::npy::meanF32(logs);
    const float exposed = std::exp(mean);
    const float power = std::pow(exposed, static_cast<float>(1.0 / 2.2));
    return static_cast<double>(power);
}

cv::Mat vignetteMask(Hw shape, double midpoint, double roundness, double feather, const CropBox *frame,
                     const OpParams *params) {
    const OpParams owned = params ? *params : tuning().at("vignette");
    const int height = shape.height;
    const int width = shape.width;
    if (height < 1 || width < 1) throw std::runtime_error("vignetteMask shape");
    const int left = frame ? frame->left : 0;
    const int top = frame ? frame->top : 0;
    const int right = frame ? frame->right : width;
    const int bottom = frame ? frame->bottom : height;
    const double halfX = static_cast<double>(std::max(right - left, 1)) / 2.0;
    const double halfY = static_cast<double>(std::max(bottom - top, 1)) / 2.0;
    const double circle = std::max(roundness, 0.0);
    const double shortv = 1.0 - circle + (circle * std::min(halfX, halfY) / std::max(halfX, halfY));
    const bool scaleV = halfX >= halfY;
    const double boxness = std::max(-roundness, 0.0);
    const double power = 2.0 + num(owned, "square") * std::pow(boxness, num(owned, "square_exp"));
    const double corner = std::sqrt(2.0) / std::sqrt(1.0 + shortv * shortv);
    const double reach = num(owned, "reach");
    const double inner = num(owned, "inner") + num(owned, "inner_m") * midpoint + num(owned, "inner_f") * feather +
                         num(owned, "inner_f2") * feather * feather;
    const double outer = num(owned, "outer") + num(owned, "outer_m") * midpoint + num(owned, "outer_f") * feather +
                         num(owned, "outer_f2") * feather * feather;
    const double ease = std::min(std::max(num(owned, "ease") + num(owned, "ease_f") * feather, 0.0), 1.0);
    const double bend = num(owned, "falloff") + num(owned, "falloff_m") * midpoint + num(owned, "falloff_f") * feather +
                        num(owned, "falloff_f2") * feather * feather;
    const double bendExp = std::max(bend, 0.05);
    const float powerF = static_cast<float>(power);
    const float invF = static_cast<float>(1.0 / power);
    const float shortF = static_cast<float>(shortv);
    const float halfXF = static_cast<float>(halfX);
    const float halfYF = static_cast<float>(halfY);
    const float centerX = static_cast<float>(static_cast<double>(left) + halfX);
    const float centerY = static_cast<float>(static_cast<double>(top) + halfY);
    const double denomDist = 1.0 + reach * boxness;
    const double span = std::max(outer - inner, 1e-3);
    cv::Mat mask(height, width, CV_64F);
    for (int y = 0; y < height; ++y) {
        float v = std::fabs((static_cast<float>(y) + 0.5f - centerY) / halfYF);
        if (scaleV) v = v * shortF;
        double *row = mask.ptr<double>(y);
        for (int x = 0; x < width; ++x) {
            float u = std::fabs((static_cast<float>(x) + 0.5f - centerX) / halfXF);
            if (!scaleV) u = u * shortF;
            const float up = std::pow(u, powerF);
            const float vp = std::pow(v, powerF);
            const float sum = up + vp;
            const float raised = std::pow(sum, invF);
            const double distance = static_cast<double>(raised) * corner / denomDist;
            double t = (distance - inner) / span;
            t = std::min(1.0, std::max(0.0, t));
            const double tt = t * t;
            const double two = 2.0 * t;
            const double three = 3.0 - two;
            const double smooth = tt * three;
            const double ramp = t + ease * (smooth - t);
            row[x] = std::pow(ramp, bendExp);
        }
    }
    return mask;
}

cv::Mat vignetteFactor(const cv::Mat &mask, const cv::Mat &bright, double amount, double highlights,
                       const OpParams *params) {
    requireSize(mask, "vignetteFactor");
    requireSize(bright, "vignetteFactor");
    if (mask.size() != bright.size() || mask.channels() != 1 || bright.channels() != 1)
        throw std::runtime_error("vignetteFactor shape");
    const OpParams owned = params ? *params : tuning().at("vignette");
    const double strength =
        interpAt(-amount * 100.0, numList(owned, "amount_points"), numList(owned, "amount_strength"));
    const double divide = num(owned, "divide");
    const double span = num(owned, "span");
    const double darkGamma = num(owned, "dark_gamma");
    const double invGamma = 1.0 / darkGamma;
    const cv::Mat low = interp(bright, numList(owned, "guard_points"), numList(owned, "guard_low"));
    const cv::Mat high = interp(bright, numList(owned, "guard_points"), numList(owned, "guard_high"));
    const bool maskWide = mask.depth() == CV_64F;
    cv::Mat factor(mask.size(), maskWide ? CV_64F : CV_32F);
    const float highlightF = static_cast<float>(highlights);
    for (int y = 0; y < mask.rows; ++y) {
        for (int x = 0; x < mask.cols; ++x) {
            double guard;
            if (low.depth() == CV_32F) {
                const float g = (1.f - highlightF) * low.ptr<float>(y)[x] + highlightF * high.ptr<float>(y)[x];
                float clipped = g;
                clipped = std::min(1.f, std::max(0.f, clipped));
                guard = static_cast<double>(clipped);
                if (!maskWide) {
                    const float m = mask.ptr<float>(y)[x];
                    const float strengthF = static_cast<float>(strength);
                    const float divideF = static_cast<float>(divide);
                    const float spanF = static_cast<float>(span);
                    const float left = (1.f - divideF) * (1.f - strengthF * m);
                    const float right = divideF / (1.f + strengthF * spanF * m);
                    float kept = left + right;
                    kept = std::min(1.f, std::max(static_cast<float>(1e-6), kept));
                    const float base = std::pow(kept, static_cast<float>(invGamma));
                    const float exponent = 1.f - clipped;
                    factor.ptr<float>(y)[x] = std::pow(base, exponent);
                    continue;
                }
            } else {
                const double g = (1.0 - highlights) * low.ptr<double>(y)[x] + highlights * high.ptr<double>(y)[x];
                guard = std::min(1.0, std::max(0.0, g));
            }
            const double m = atD(mask, y, x);
            const double left = (1.0 - divide) * (1.0 - strength * m);
            const double right = divide / (1.0 + strength * span * m);
            double kept = left + right;
            kept = std::min(1.0, std::max(1e-6, kept));
            const double base = std::pow(kept, invGamma);
            factor.ptr<double>(y)[x] = std::pow(base, 1.0 - guard);
        }
    }
    return factor;
}

cv::Mat vignette(const cv::Mat &rgb, double amount, double midpoint, double roundness, double feather, double highlights,
                 const CropBox *frame, const OpParams *params) {
    if (amount == 0.0) return rgb;
    requireF32C3(rgb, "vignette");
    const OpParams owned = params ? *params : tuning().at("vignette");
    const cv::Mat mask = vignetteMask(Hw{rgb.rows, rgb.cols}, midpoint, roundness, feather, frame, &owned);
    const cv::Mat linear = decodeSpace(rgb, SRGB);
    cv::Mat out;
    if (amount < 0.0) {
        const cv::Mat bright = clipPlane(luma(linear, SRGB), 0.0, 1.0);
        const cv::Mat factor = vignetteFactor(mask, bright, amount, highlights, &owned);
        out = mulImageByPlane(linear, factor);
        if (truthy(param(owned, "saturation"))) {
            const double coef = num(owned, "saturation") * (-amount);
            cv::Mat sat(mask.size(), CV_64F);
            for (int y = 0; y < mask.rows; ++y) {
                const double *m = mask.ptr<double>(y);
                double *o = sat.ptr<double>(y);
                for (int x = 0; x < mask.cols; ++x) o[x] = 1.0 + coef * m[x];
            }
            out = withSaturation(out, sat, SRGB);
        }
    } else {
        const double gamma = num(owned, "gamma");
        const float gammaF = static_cast<float>(gamma);
        const float amountF = static_cast<float>(amount);
        const float lightF = static_cast<float>(num(owned, "light"));
        const double inv = 1.0 / gamma;
        out.create(rgb.size(), CV_64FC3);
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
            const double *m = mask.ptr<double>(y);
            cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                for (int c = 0; c < 3; ++c) {
                    const float lifted = std::pow(in[x][c], gammaF);
                    const float scaled = (1.f - lifted) * amountF;
                    const float mixed = scaled * lightF;
                    const double sum = static_cast<double>(lifted) + static_cast<double>(mixed) * m[x];
                    o[x][c] = std::pow(sum, inv);
                }
            }
        }
    }
    out = clipImage(out, 0.0, 1.0);
    return encodeDesk(out, SRGB);
}

cv::Mat sharpen(const cv::Mat &rgb, double amount, double radius, double detail, double masking, double ratio,
                const OpParams *params) {
    if (amount <= 0.0) return rgb;
    requireF32C3(rgb, "sharpen");
    const OpParams owned = params ? *params : tuning().at("sharpen");
    const cv::Mat light = luma(rgb, SRGB);
    const double sigma = std::pow(std::max(radius, 0.1), num(owned, "radius_power")) * num(owned, "radius_scale") * ratio;
    if (sigma < 0.05) return rgb;
    cv::Mat edge = binaryF32(light, gaussian(light, sigma), subOp);
    if (truthy(param(owned, "detail_fine")) && detail > 0.0) {
        const double fineSigma = std::max(sigma * num(owned, "fine_scale"), 0.3);
        const cv::Mat fine = binaryF32(light, gaussian(light, fineSigma), subOp);
        const double coef = num(owned, "detail_fine") * detail / 100.0;
        edge = binaryF32(edge, mulPyF32(fine, coef), addOp);
    }
    const double limit = num(owned, "limit") + num(owned, "limit_detail") * detail / 100.0;
    const float limitF = static_cast<float>(limit);
    const float denom = static_cast<float>(std::max(limit, 1e-6));
    for (int y = 0; y < edge.rows; ++y) {
        float *e = edge.ptr<float>(y);
        for (int x = 0; x < edge.cols; ++x) {
            const float t = std::tanh(e[x] / denom);
            e[x] = limitF * t;
        }
    }
    if (masking > 0.0) {
        const cv::Mat wide = gaussian(light, std::max(sigma, 0.5));
        const cv::Mat wider = gaussian(light, std::max(2.0 * sigma, 1.0));
        cv::Mat strength(light.size(), CV_32F);
        for (int y = 0; y < light.rows; ++y) {
            const float *a = wide.ptr<float>(y);
            const float *b = wider.ptr<float>(y);
            float *o = strength.ptr<float>(y);
            for (int x = 0; x < light.cols; ++x) o[x] = std::fabs(a[x] - b[x]);
        }
        const double threshold =
            num(owned, "mask_low") + (num(owned, "mask_high") - num(owned, "mask_low")) * masking / 100.0;
        const cv::Mat gate = localMiscSmoothstep(threshold * 0.5, threshold, strength);
        edge = binaryF32(edge, gate, mulOp);
    }
    const float amountF = static_cast<float>(amount);
    const float gainF = static_cast<float>(num(owned, "gain"));
    cv::Mat sharpened(light.size(), CV_32F);
    for (int y = 0; y < light.rows; ++y) {
        const float *L = light.ptr<float>(y);
        const float *e = edge.ptr<float>(y);
        float *o = sharpened.ptr<float>(y);
        for (int x = 0; x < light.cols; ++x) {
            const float a = e[x] * amountF;
            const float b = a / 100.f;
            const float c = b * gainF;
            o[x] = L[x] + c;
        }
    }
    const float floor = static_cast<float>(1e-4);
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        const float *s = sharpened.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float clipped = std::min(1.f, std::max(0.f, s[x]));
            const float denomL = std::max(L[x], floor);
            const float k = clipped / denomL;
            for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, in[x][c] * k));
        }
    }
    return out;
}

cv::Mat denoise(const cv::Mat &rgb, double lumaAmount, double colorAmount, double ratio, const OpParams *params) {
    requireF32C3(rgb, "denoise");
    const OpParams owned = params ? *params : tuning().at("denoise");
    cv::Mat out = rgb.clone();
    if (colorAmount > 0.0) {
        const double sigma = num(owned, "color_sigma") * colorAmount / 100.0 * ratio;
        if (sigma >= 0.3) {
            const cv::Mat light = luma(out, SRGB);
            cv::Mat delta(out.size(), CV_32FC3);
            for (int y = 0; y < out.rows; ++y) {
                const cv::Vec3f *in = out.ptr<cv::Vec3f>(y);
                const float *L = light.ptr<float>(y);
                cv::Vec3f *o = delta.ptr<cv::Vec3f>(y);
                for (int x = 0; x < out.cols; ++x)
                    for (int c = 0; c < 3; ++c) o[x][c] = in[x][c] - L[x];
            }
            const cv::Mat colour = gaussian(delta, sigma);
            const float mix = static_cast<float>(num(owned, "color_mix"));
            for (int y = 0; y < out.rows; ++y) {
                const float *L = light.ptr<float>(y);
                const cv::Vec3f *d = delta.ptr<cv::Vec3f>(y);
                const cv::Vec3f *col = colour.ptr<cv::Vec3f>(y);
                cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
                for (int x = 0; x < out.cols; ++x) {
                    for (int c = 0; c < 3; ++c) {
                        const float left = L[x] + d[x][c];
                        const float diff = col[x][c] - d[x][c];
                        const float right = diff * mix;
                        const float sum = left + right;
                        o[x][c] = std::min(1.f, std::max(0.f, sum));
                    }
                }
            }
        }
    }
    if (lumaAmount > 0.0) {
        const double radiusArg = num(owned, "luma_radius") * ratio * (1.0 + lumaAmount / 50.0);
        const int radius = static_cast<int>(roundInt(radiusArg));
        if (radius >= 1) {
            const cv::Mat light = luma(out, SRGB);
            const double frac = lumaAmount / 100.0;
            const double eps = num(owned, "luma_eps") * (frac * frac) + 1e-6;
            const cv::Mat smooth = guided(light, light, radius, eps);
            const double mix = std::min(1.0, num(owned, "luma_mix") * lumaAmount / 100.0);
            const float mixF = static_cast<float>(mix);
            const float floor = static_cast<float>(1e-4);
            cv::Mat target(light.size(), CV_32F);
            for (int y = 0; y < light.rows; ++y) {
                const float *L = light.ptr<float>(y);
                const float *s = smooth.ptr<float>(y);
                float *t = target.ptr<float>(y);
                for (int x = 0; x < light.cols; ++x) {
                    const float delta = s[x] - L[x];
                    t[x] = L[x] + delta * mixF;
                }
            }
            for (int y = 0; y < out.rows; ++y) {
                cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
                const float *L = light.ptr<float>(y);
                const float *t = target.ptr<float>(y);
                for (int x = 0; x < out.cols; ++x) {
                    const float k = t[x] / std::max(L[x], floor);
                    for (int c = 0; c < 3; ++c) o[x][c] = std::min(1.f, std::max(0.f, o[x][c] * k));
                }
            }
        }
    }
    if (out.type() != CV_32FC3) out.convertTo(out, CV_32FC3);
    return out;
}

cv::Mat mixedNoise(Hw shape, double lag, std::uint64_t seed) {
    cv::Mat white = normalF32(shape.height, shape.width, seed);
    if (std::fabs(lag) < 0.01) return white;
    const cv::Mat soft = gaussian(white, 0.8);
    cv::Mat other = lag > 0.0 ? soft : binaryF32(white, soft, subOp);
    other = divPyFixed(other, std::max(numpyStdPy(other), 1e-6));
    const double weight = lag > 0.0 ? std::min(1.0, lag / 0.75) : std::min(1.0, -lag / 0.45);
    cv::Mat mixed(white.size(), CV_64F);
    for (int y = 0; y < white.rows; ++y) {
        const float *w = white.ptr<float>(y);
        const float *o = other.ptr<float>(y);
        double *m = mixed.ptr<double>(y);
        for (int x = 0; x < white.cols; ++x) {
            const double left = static_cast<double>(w[x]) * (1.0 - weight);
            const double right = static_cast<double>(o[x]) * weight;
            m[x] = left + right;
        }
    }
    return divPyFixed(mixed, std::max(numpyStdPy(mixed), 1e-6));
}

cv::Mat particleNoise(Hw shape, double sigma, double ring, std::uint64_t seed) {
    const cv::Mat white = normalF32(shape.height, shape.width, seed);
    const cv::Mat soft = gaussian(white, std::max(sigma, 0.3));
    const cv::Mat wide = gaussian(white, std::max(2.0 * sigma, 0.6));
    const cv::Mat scaled = mulPyF32(wide, ring);
    const cv::Mat noise = binaryF32(soft, scaled, subOp);
    return divPyFixed(noise, std::max(numpyStdPy(noise), 1e-6));
}

std::pair<cv::Mat, double> fullGrain(Hw shape, double amount, double size, double roughness, const OpParams &params,
                                    std::uint64_t seed) {
    auto along = [&](const std::string &axis, double value, const std::string &key) {
        return interpAt(value, numList(params, "full_" + axis + "_points"), numList(params, "full_" + axis + "_" + key));
    };
    const double sigma = (along("size", size, "sigma") + along("rough", roughness, "sigma")) - along("rough", 50.0, "sigma");
    double ring = (along("size", size, "ring") + along("rough", roughness, "ring")) - along("rough", 50.0, "ring");
    ring = std::min(0.95, std::max(0.0, ring));
    double strength = interpAt(amount, numList(params, "full_amount_points"), numList(params, "full_amount_std"));
    strength = strength * (along("size", size, "scale") * along("rough", roughness, "scale"));
    return {particleNoise(shape, sigma, ring, seed), strength};
}

// local_detail.h declares grainSoften. That header includes local_ops.h, whose
// tuning() cannot overload this file's tuning(). The struct matches local_ops.h
// so this call links to agent 19's definition.
struct TuneValue {
    double number = 0;
    std::vector<double> list;
    bool isList = false;
};
using Tune = std::map<std::string, TuneValue>;
cv::Mat grainSoften(const cv::Mat &rgb, double amount, double size, double ratio, const Tune *params);

cv::Mat grain(const cv::Mat &rgb, double amount, double size, double roughness, double ratio, const OpParams *params,
              bool soften) {
    if (amount <= 0.0) return rgb;
    requireF32C3(rgb, "grain");
    const OpParams owned = params ? *params : tuning().at("grain");
    cv::Mat base = rgb;
    if (soften) {
        Tune softenTune;
        for (const std::string &key : owned.order) {
            const Param &value = owned.values.at(key);
            TuneValue item;
            if (value.kind == Param::Kind::Number) {
                item.number = value.number;
            } else if (value.kind == Param::Kind::List) {
                item.list = value.list;
                item.isList = true;
            } else {
                item.isList = true;
            }
            softenTune.emplace(key, std::move(item));
        }
        base = grainSoften(rgb, amount, size, ratio, &softenTune);
    }
    if (base.type() != CV_32FC3) throw std::runtime_error("grain_soften must return CV_32FC3");
    double strength = interpAt(amount, numList(owned, "amount_points"), numList(owned, "amount_std"));
    strength = strength * (interpAt(size, numList(owned, "size_points"), numList(owned, "size_scale")) *
                           interpAt(roughness, numList(owned, "rough_points"), numList(owned, "rough_scale")));
    const double lag = (interpAt(size, numList(owned, "size_points"), numList(owned, "size_lag")) +
                        interpAt(roughness, numList(owned, "rough_points"), numList(owned, "rough_lag"))) -
                       interpAt(50.0, numList(owned, "rough_points"), numList(owned, "rough_lag"));
    const double scale = ratio / num(owned, "ratio");
    cv::Mat noise;
    if (scale > 1.0) {
        const int fullH = std::max(2, static_cast<int>(roundInt(static_cast<double>(base.rows) / ratio)));
        const int fullW = std::max(2, static_cast<int>(roundInt(static_cast<double>(base.cols) / ratio)));
        const auto full = fullGrain(Hw{fullH, fullW}, amount, size, roughness, owned, grainSeed);
        noise = full.first;
        strength = full.second;
        if (fullH != base.rows || fullW != base.cols) {
            cv::Mat resized;
            cv::resize(noise, resized, cv::Size(base.cols, base.rows), 0, 0, cv::INTER_AREA);
            noise = resized;
            strength = strength * numpyStdPy(noise);
            noise = divPyFixed(noise, std::max(numpyStdPy(noise), 1e-6));
        }
    } else {
        noise = mixedNoise(Hw{base.rows, base.cols}, lag, grainSeed);
        strength = strength * scale;
    }
    const cv::Mat light = clipPlane(luma(base, SRGB), 0.0, 1.0);
    const cv::Mat weight = npInterp(light, numList(owned, "tone_points"), numList(owned, "tone_scale"));
    cv::Mat out(base.size(), CV_32FC3);
    for (int y = 0; y < base.rows; ++y) {
        const cv::Vec3f *in = base.ptr<cv::Vec3f>(y);
        const double *w = weight.ptr<double>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < base.cols; ++x) {
            const double n = atD(noise, y, x);
            double add = n * w[x];
            add = add * strength;
            add = add / 255.0;
            for (int c = 0; c < 3; ++c) {
                double sum = static_cast<double>(in[x][c]) + add;
                sum = std::min(1.0, std::max(0.0, sum));
                o[x][c] = static_cast<float>(sum);
            }
        }
    }
    return out;
}

}  // namespace fpk::edit
