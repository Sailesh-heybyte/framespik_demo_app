#include "curves.h"

#include <algorithm>
#include <cmath>
#include <sstream>

#include "adobe_tables.h"
#include "npy.h"

namespace fpk::edit {

namespace {

const char *kChannels[] = {"luma", "red", "green", "blue"};

float lookup1(const std::vector<float> &table, float value) {
    const int last = static_cast<int>(table.size()) - 1;
    const float scaled = std::min(1.f, std::max(0.f, value)) * last;
    const int low = std::min(static_cast<int>(scaled), last - 1);
    const float frac = scaled - static_cast<float>(low);
    return table[low] + (table[low + 1] - table[low]) * frac;
}

void huePreserving(cv::Mat &rgb, const std::vector<float> &table) {
    const int h = rgb.rows, w = rgb.cols;
    for (int y = 0; y < h; ++y) {
        cv::Vec3f *p = rgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x) {
            const float high = std::max(p[x][0], std::max(p[x][1], p[x][2]));
            const float low = std::min(p[x][0], std::min(p[x][1], p[x][2]));
            const float highOut = lookup1(table, high);
            const float lowOut = lookup1(table, low);
            const float span = high - low;
            for (int c = 0; c < 3; ++c) {
                float place = (p[x][c] - low) / std::max(span, 1e-6f);
                if (!(span > 1e-6f)) place = 0.f;
                p[x][c] = lowOut + (highOut - lowOut) * place;
            }
        }
    }
}

}  // namespace

std::map<std::string, CurvePoints> parseCurve(const std::string &text) {
    std::map<std::string, CurvePoints> found;
    if (text.empty()) return found;
    std::string body = text;
    for (char &c : body)
        if (c == '|') c = ';';
    std::stringstream stream(body);
    std::string part;
    while (std::getline(stream, part, ';')) {
        const auto colon = part.find(':');
        if (colon == std::string::npos) continue;
        std::string name = part.substr(0, colon);
        while (!name.empty() && name.front() == ' ') name.erase(name.begin());
        while (!name.empty() && name.back() == ' ') name.pop_back();
        bool known = false;
        for (const char *channel : kChannels)
            if (name == channel) known = true;
        if (!known) continue;
        const std::string nums = part.substr(colon + 1);
        std::vector<double> values;
        std::stringstream pieces(nums);
        std::string piece;
        while (std::getline(pieces, piece, ',')) {
            try {
                size_t used = 0;
                const double v = std::stod(piece, &used);
                if (used) values.push_back(v);
            } catch (...) {
            }
        }
        CurvePoints points;
        for (size_t i = 0; i + 1 < values.size(); i += 2)
            points.emplace_back(std::min(1.0, std::max(0.0, values[i])), std::min(1.0, std::max(0.0, values[i + 1])));
        if (points.size() >= 2) {
            std::sort(points.begin(), points.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            found[name] = std::move(points);
        }
    }
    return found;
}

bool curveIsIdentity(const CurvePoints &points) {
    if (points.empty()) return true;
    for (const auto &point : points)
        if (std::fabs(point.second - point.first) >= 0.004) return false;
    return true;
}

std::vector<double> splineSlopes(const std::vector<double> &xs, const std::vector<double> &ys) {
    const int count = static_cast<int>(xs.size());
    double gap = xs[1] - xs[0];
    double rise = (ys[1] - ys[0]) / gap;
    std::vector<double> slopes(count, 0.0);
    slopes[0] = rise;
    for (int index = 2; index < count; ++index) {
        const double nextGap = xs[index] - xs[index - 1];
        const double nextRise = (ys[index] - ys[index - 1]) / nextGap;
        slopes[index - 1] = (rise * nextGap + nextRise * gap) / (gap + nextGap);
        gap = nextGap;
        rise = nextRise;
    }
    slopes[count - 1] = 2.0 * rise - slopes[count - 2];
    slopes[0] = 2.0 * slopes[0] - slopes[1];
    if (count > 2) {
        std::vector<double> lower(count, 0.0), upper(count, 0.0), target(count, 0.0);
        upper[0] = 0.5;
        lower[count - 1] = 0.5;
        target[0] = 0.75 * (slopes[0] + slopes[1]);
        target[count - 1] = 0.75 * (slopes[count - 2] + slopes[count - 1]);
        for (int index = 1; index < count - 1; ++index) {
            const double span = (xs[index + 1] - xs[index - 1]) * 2.0;
            lower[index] = (xs[index + 1] - xs[index]) / span;
            upper[index] = (xs[index] - xs[index - 1]) / span;
            target[index] = 1.5 * slopes[index];
        }
        for (int index = 1; index < count; ++index) {
            const double pivot = 1.0 - upper[index - 1] * lower[index];
            if (index != count - 1) upper[index] /= pivot;
            target[index] = (target[index] - target[index - 1] * lower[index]) / pivot;
        }
        for (int index = count - 2; index >= 0; --index) target[index] = target[index] - upper[index] * target[index + 1];
        slopes = target;
    }
    return slopes;
}

namespace {

// np.linspace(0, 1, size): start + i*step, and the last sample is exactly 1.
std::vector<double> linspace01(int size) {
    std::vector<double> ramp(static_cast<size_t>(std::max(size, 0)));
    if (size <= 1) {
        if (size == 1) ramp[0] = 0.0;
        return ramp;
    }
    const double step = 1.0 / static_cast<double>(size - 1);
    for (int i = 0; i < size; ++i) ramp[static_cast<size_t>(i)] = static_cast<double>(i) * step;
    ramp.back() = 1.0;
    return ramp;
}

}  // namespace

std::vector<float> splineTable(const CurvePoints &points, int size) {
    std::vector<std::pair<double, double>> ordered(points.begin(), points.end());
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<double> xs, ys;
    for (const auto &point : ordered) {
        const double x = point.first, y = point.second;
        if (!xs.empty() && x - xs.back() <= 1e-6) {
            ys.back() = y;
            continue;
        }
        xs.push_back(x);
        ys.push_back(y);
    }
    const std::vector<double> ramp = linspace01(size);
    std::vector<float> table(ramp.size());
    if (xs.size() < 2) {
        for (size_t i = 0; i < ramp.size(); ++i) table[i] = static_cast<float>(ramp[i]);
        return table;
    }
    const std::vector<double> slopes = splineSlopes(xs, ys);
    const int count = static_cast<int>(xs.size());
    for (size_t i = 0; i < ramp.size(); ++i) {
        const double t = ramp[i];
        int segment = 1;
        while (segment < count && xs[static_cast<size_t>(segment)] < t) ++segment;
        if (segment >= count) segment = count - 1;
        if (segment < 1) segment = 1;
        const double x0 = xs[static_cast<size_t>(segment - 1)], x1 = xs[static_cast<size_t>(segment)];
        const double y0 = ys[static_cast<size_t>(segment - 1)], y1 = ys[static_cast<size_t>(segment)];
        const double s0 = slopes[static_cast<size_t>(segment - 1)], s1 = slopes[static_cast<size_t>(segment)];
        const double width = x1 - x0;
        const double after = (t - x0) / width;
        const double before = (x1 - t) / width;
        double value = (y0 * (2.0 - before + after) + s0 * width * after) * (before * before) +
                       (y1 * (2.0 - after + before) - s1 * width * before) * (after * after);
        if (t >= xs.back()) value = ys.back();
        if (t <= xs.front()) value = ys.front();
        table[i] = static_cast<float>(std::min(1.0, std::max(0.0, value)));
    }
    return table;
}

CurvePoints parametricPoints(const std::vector<int> &values) {
    if (values.size() != 7) return {};
    bool any = false;
    for (int i = 0; i < 4; ++i)
        if (values[i]) any = true;
    if (!any) return {};
    std::vector<double> splits;
    for (int i = 4; i < 7; ++i) splits.push_back(std::max(5, std::min(95, values[i])) / 100.0);
    std::sort(splits.begin(), splits.end());
    const double edges[5] = {0.0, splits[0], splits[1], splits[2], 1.0};
    const int amounts[4] = {values[0], values[1], values[2], values[3]};
    CurvePoints points;
    points.emplace_back(0.0, 0.0);
    for (int index = 0; index < 4; ++index) {
        const double center = (edges[index] + edges[index + 1]) / 2.0;
        const double room = std::min(center, 1.0 - center);
        const double reach = std::min(0.1, room * 0.6);
        const int amount = std::max(-100, std::min(100, amounts[index]));
        points.emplace_back(center, center + amount / 100.0 * reach);
    }
    points.emplace_back(1.0, 1.0);
    return points;
}

std::vector<float> composeTables(const std::vector<float> &first, const std::vector<float> &second) {
    if (first.empty()) return second;
    if (second.empty()) return first;
    std::vector<float> out(first.size());
    for (size_t i = 0; i < first.size(); ++i) out[i] = lookup1(second, first[i]);
    return out;
}

std::map<std::string, std::vector<float>> curveTables(const std::map<std::string, CurvePoints> &curves,
                                                      const std::vector<int> *parametric) {
    std::map<std::string, std::vector<float>> tables;
    std::vector<float> composite;
    if (parametric) {
        const CurvePoints para = parametricPoints(*parametric);
        if (!para.empty()) composite = splineTable(para);
    }
    auto luma = curves.find("luma");
    if (luma != curves.end() && !curveIsIdentity(luma->second)) composite = composeTables(composite, splineTable(luma->second));
    if (!composite.empty()) tables["luma"] = composite;
    for (const char *name : {"red", "green", "blue"}) {
        auto it = curves.find(name);
        if (it != curves.end() && !curveIsIdentity(it->second)) tables[name] = splineTable(it->second);
    }
    return tables;
}

namespace {

cv::Mat throughTables(cv::Mat wide, const std::map<std::string, std::vector<float>> &tables) {
    auto luma = tables.find("luma");
    if (luma != tables.end()) huePreserving(wide, luma->second);
    const char *names[] = {"red", "green", "blue"};
    for (int channel = 0; channel < 3; ++channel) {
        auto it = tables.find(names[channel]);
        if (it == tables.end()) continue;
        for (int y = 0; y < wide.rows; ++y) {
            cv::Vec3f *p = wide.ptr<cv::Vec3f>(y);
            for (int x = 0; x < wide.cols; ++x) p[x][channel] = lookup1(it->second, p[x][channel]);
        }
    }
    return wide;
}

}  // namespace

cv::Mat applyCurves(const cv::Mat &rgb, const std::map<std::string, std::vector<float>> &tables) {
    if (tables.empty()) return rgb;
    const Mat3 &toPro = fromSrgbMatrix("prophoto");
    const Mat3 &toS = toSrgbMatrix("prophoto");
    cv::Mat wide = srgbEncode(convertRgb(srgbDecode(rgb), toPro));
    wide = throughTables(wide, tables);
    return srgbEncode(convertRgb(srgbDecode(wide), toS));
}

cv::Mat applyCurvesProphoto(const cv::Mat &linear, const std::map<std::string, std::vector<float>> &tables) {
    if (tables.empty()) return linear;
    return srgbDecode(throughTables(srgbEncode(linear), tables));
}

}  // namespace fpk::edit
