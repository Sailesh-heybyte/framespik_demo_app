#include "tone.h"

#include "adobe_tables.h"
#include "json_util.h"
#include "npy.h"

#if __has_include("pyjson.h")
#include "pyjson.h"
#else
#include "pending/pyjson_api.h"
// Same contract baseline.cpp uses until pyjson.h (agent 44) is present:
//   jsonInt(n) dumps as a JSON integer
//   jsonFloat(x) dumps as repr(float), so 1.0 stays 1.0
//   jsonDumps(v, indent)  indent < 0 is indent=None (separators ', ' and ': ')
namespace fpk::edit {
fpk::editjson::Json jsonInt(long long value);
fpk::editjson::Json jsonFloat(double value);
std::string jsonDumps(const fpk::editjson::Json &value, int indent);
}  // namespace fpk::edit
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <wchar.h>
#endif

namespace fpk::edit {

namespace {

constexpr int kTable = toneTableSize;

double rintHalfEven(double x) {
    if (!std::isfinite(x)) return x;
    if (std::fabs(x) >= 9007199254740992.0) return x;
    const double whole = std::floor(x);
    const double frac = x - whole;
    if (frac > 0.5) return whole + 1.0;
    if (frac < 0.5) return whole;
    const auto w = static_cast<long long>(whole);
    if ((w & 1LL) == 0) return whole;
    return whole + 1.0;
}

float round6(float value) {
    if (!std::isfinite(value)) return value;
    const float scale = 1000000.f;
    const float scaled = value * scale;
    const float rounded = static_cast<float>(rintHalfEven(static_cast<double>(scaled)));
    return rounded / scale;
}

double round6(double value) {
    if (!std::isfinite(value)) return value;
    const double scale = 1000000.0;
    return rintHalfEven(value * scale) / scale;
}

float clip01f(float v) {
    if (v < 0.f) return 0.f;
    if (v > 1.f) return 1.f;
    return v;
}

double clip01d(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

bool pySpace(std::uint32_t cp) {
    if (cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D) return true;
    if (cp >= 0x1C && cp <= 0x1F) return true;
    if (cp == 0x20 || cp == 0x85 || cp == 0xA0 || cp == 0x1680) return true;
    if (cp >= 0x2000 && cp <= 0x200A) return true;
    return cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

#ifdef _WIN32

std::wstring stripWide(const wchar_t *text) {
    const std::wstring raw(text);
    std::size_t begin = 0;
    std::size_t end = raw.size();
    while (begin < end && pySpace(static_cast<std::uint32_t>(raw[begin]))) ++begin;
    while (end > begin && pySpace(static_cast<std::uint32_t>(raw[end - 1]))) --end;
    return raw.substr(begin, end - begin);
}

std::filesystem::path envPath(const wchar_t *name) {
    const wchar_t *value = _wgetenv(name);
    if (!value) return {};
    const std::wstring stripped = stripWide(value);
    if (stripped.empty()) return {};
    return std::filesystem::path(stripped);
}

std::filesystem::path homeDir() {
    std::filesystem::path profile = envPath(L"USERPROFILE");
    if (!profile.empty()) return profile;
    const wchar_t *drive = _wgetenv(L"HOMEDRIVE");
    const wchar_t *path = _wgetenv(L"HOMEPATH");
    std::wstring joined;
    if (drive) joined += drive;
    if (path) joined += path;
    if (!joined.empty()) return std::filesystem::path(joined);
    throw std::runtime_error("Path.home() is not set");
}

#else

std::string envUtf8(const char *name) {
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

std::string stripUtf8(const std::string &text) {
    std::vector<std::pair<std::size_t, std::size_t>> atoms;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t need = 1;
        std::uint32_t cp = lead;
        if (lead < 0x80) {
            need = 1;
        } else if ((lead & 0xE0) == 0xC0 && i + 1 < text.size()) {
            need = 2;
            cp = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0 && i + 2 < text.size()) {
            need = 3;
            cp = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0 && i + 3 < text.size()) {
            need = 4;
            cp = lead & 0x07;
        } else {
            atoms.emplace_back(i, 1);
            ++i;
            continue;
        }
        bool ok = true;
        for (std::size_t k = 1; k < need; ++k) {
            const auto cont = static_cast<unsigned char>(text[i + k]);
            if ((cont & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (cont & 0x3F);
        }
        if (!ok) {
            atoms.emplace_back(i, 1);
            ++i;
            continue;
        }
        atoms.emplace_back(i, need);
        i += need;
        (void)cp;
    }
    auto at = [&](std::size_t index) {
        const auto item = atoms[index];
        std::uint32_t cp = static_cast<unsigned char>(text[item.first]);
        if (item.second == 1) return cp;
        cp = static_cast<unsigned char>(text[item.first]) & (item.second == 2 ? 0x1Fu : item.second == 3 ? 0x0Fu : 0x07u);
        for (std::size_t k = 1; k < item.second; ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(text[item.first + k]) & 0x3Fu);
        return cp;
    };
    std::size_t begin = 0;
    std::size_t end = atoms.size();
    while (begin < end && pySpace(at(begin))) ++begin;
    while (end > begin && pySpace(at(end - 1))) --end;
    if (begin >= end) return {};
    const std::size_t from = atoms[begin].first;
    const auto last = atoms[end - 1];
    return text.substr(from, last.first + last.second - from);
}

std::filesystem::path envPath(const char *name) {
    const std::string stripped = stripUtf8(envUtf8(name));
    if (stripped.empty()) return {};
    return std::filesystem::path(stripped);
}

std::filesystem::path homeDir() {
    std::filesystem::path home = envPath("HOME");
    if (!home.empty()) return home;
    throw std::runtime_error("Path.home() is not set");
}

#endif

std::filesystem::path framespikOsUserDataDir() {
#ifdef _WIN32
    const std::filesystem::path roaming = envPath(L"APPDATA");
    const std::filesystem::path root =
        roaming.empty() ? homeDir() / "AppData" / "Roaming" / "framespik" : roaming / "framespik";
#elif defined(__APPLE__)
    const std::filesystem::path root = homeDir() / "Library" / "Application Support" / "framespik";
#else
    const std::filesystem::path xdg = envPath("XDG_CONFIG_HOME");
    const std::filesystem::path root = xdg.empty() ? homeDir() / ".config" / "framespik" : xdg / "framespik";
#endif
    return root / "django";
}

std::filesystem::path framespikDurableDataDir() {
#ifdef _WIN32
    const std::filesystem::path raw = envPath(L"FRAMESPIK_WORKSPACE_DATA_DIR");
    if (!raw.empty()) return raw;
    const std::filesystem::path db = envPath(L"DJANGO_DB_PATH");
#else
    const std::filesystem::path raw = envPath("FRAMESPIK_WORKSPACE_DATA_DIR");
    if (!raw.empty()) return raw;
    const std::filesystem::path db = envPath("DJANGO_DB_PATH");
#endif
    if (!db.empty()) {
        throw std::runtime_error(
            "NOT-PORTED: framespik_durable_data_dir DJANGO_DB_PATH branch needs django.conf.settings.BASE_DIR");
    }
    return framespikOsUserDataDir();
}

struct CurveCache {
    std::mutex lock;
    bool loaded = false;
    bool hasMeasured = false;
    cv::Mat measured;
};

CurveCache &curveCache() {
    static CurveCache cache;
    return cache;
}

bool utf8Ok(const std::string &text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t need = 1;
        std::uint32_t cp = lead;
        if (lead < 0x80) {
            need = 1;
            cp = lead;
        } else if ((lead & 0xE0) == 0xC0) {
            need = 2;
            cp = lead & 0x1Fu;
        } else if ((lead & 0xF0) == 0xE0) {
            need = 3;
            cp = lead & 0x0Fu;
        } else if ((lead & 0xF8) == 0xF0) {
            need = 4;
            cp = lead & 0x07u;
        } else {
            return false;
        }
        if (i + need > text.size()) return false;
        for (std::size_t k = 1; k < need; ++k) {
            const auto cont = static_cast<unsigned char>(text[i + k]);
            if ((cont & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cont & 0x3Fu);
        }
        if (need == 2 && cp < 0x80) return false;
        if (need == 3 && cp < 0x800) return false;
        if (need == 4 && cp < 0x10000) return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += need;
    }
    return true;
}

bool versionIsOne(const fpk::editjson::Json &value) {
    if (value.type == fpk::editjson::Json::Type::Bool) return value.b;
    if (value.type == fpk::editjson::Json::Type::Number) return value.n == 1.0;
    return false;
}

bool jsonNumber(const fpk::editjson::Json &value, double &out) {
    if (value.type == fpk::editjson::Json::Type::Number) {
        out = value.n;
        return true;
    }
    if (value.type == fpk::editjson::Json::Type::Bool) {
        out = value.b ? 1.0 : 0.0;
        return true;
    }
    return false;
}

std::optional<cv::Mat> pointsFromJson(const fpk::editjson::Json &points) {
    if (points.type != fpk::editjson::Json::Type::Array) return std::nullopt;
    if (points.a.empty()) return std::nullopt;
    const int rows = static_cast<int>(points.a.size());
    cv::Mat out(rows, 2, CV_64F);
    for (int row = 0; row < rows; ++row) {
        const fpk::editjson::Json &pair = points.a[static_cast<std::size_t>(row)];
        if (pair.type != fpk::editjson::Json::Type::Array || pair.a.size() != 2) return std::nullopt;
        double x = 0;
        double y = 0;
        if (!jsonNumber(pair.a[0], x) || !jsonNumber(pair.a[1], y)) return std::nullopt;
        out.at<double>(row, 0) = x;
        out.at<double>(row, 1) = y;
    }
    return out;
}

std::optional<cv::Mat> loadMeasured(const std::filesystem::path &path) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (ec || !exists) return std::nullopt;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !in.eof()) return std::nullopt;
    if (!utf8Ok(text)) return std::nullopt;
    try {
        const fpk::editjson::Json payload = fpk::editjson::parseJson(text);
        if (payload.type != fpk::editjson::Json::Type::Object) return std::nullopt;
        const fpk::editjson::Json *version = payload.find("version");
        if (!version || !versionIsOne(*version)) return std::nullopt;
        const fpk::editjson::Json *points = payload.find("points");
        if (!points) return std::nullopt;
        return pointsFromJson(*points);
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void readNx2(const cv::Mat &points, std::vector<double> &xs, std::vector<double> &ys) {
    if (points.channels() != 1 || points.cols != 2) throw std::runtime_error("curve points are not (N, 2)");
    if (points.rows < 1) throw std::runtime_error("array of sample points is empty");
    if (points.depth() != CV_32F && points.depth() != CV_64F)
        throw std::runtime_error("NOT-PORTED: curve points dtype is not float32 or float64");
    xs.resize(static_cast<std::size_t>(points.rows));
    ys.resize(xs.size());
    for (int row = 0; row < points.rows; ++row) {
        if (points.depth() == CV_32F) {
            const float *p = points.ptr<float>(row);
            xs[static_cast<std::size_t>(row)] = static_cast<double>(p[0]);
            ys[static_cast<std::size_t>(row)] = static_cast<double>(p[1]);
        } else {
            const double *p = points.ptr<double>(row);
            xs[static_cast<std::size_t>(row)] = p[0];
            ys[static_cast<std::size_t>(row)] = p[1];
        }
    }
}

std::vector<double> roundedPoints(const cv::Mat &points) {
    if (points.channels() != 1 || points.cols != 2) throw std::runtime_error("save_base_curve points are not (N, 2)");
    if (points.depth() != CV_32F && points.depth() != CV_64F)
        throw std::runtime_error("NOT-PORTED: save_base_curve points dtype is not float32 or float64");
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(points.rows) * 2);
    for (int row = 0; row < points.rows; ++row) {
        if (points.depth() == CV_32F) {
            const float *p = points.ptr<float>(row);
            out.push_back(static_cast<double>(round6(p[0])));
            out.push_back(static_cast<double>(round6(p[1])));
        } else {
            const double *p = points.ptr<double>(row);
            out.push_back(round6(p[0]));
            out.push_back(round6(p[1]));
        }
    }
    return out;
}

template <class T, class Fn>
void mapDepth(const cv::Mat &src, cv::Mat &dst, Fn fn) {
    dst.create(src.size(), src.type());
    const int channels = src.channels();
    for (int y = 0; y < src.rows; ++y) {
        const T *in = src.ptr<T>(y);
        T *out = dst.ptr<T>(y);
        const int n = src.cols * channels;
        for (int i = 0; i < n; ++i) out[i] = fn(in[i]);
    }
}

const float *tableFloats(const cv::Mat &table, int &n, std::vector<float> &owned) {
    if (table.dims != 2 || (table.depth() != CV_32F && table.depth() != CV_64F))
        throw std::runtime_error("NOT-PORTED: tone table dtype is not float32 or float64");
    if (table.channels() != 1) throw std::runtime_error("tone table is not 1D");
    if (table.rows == 1) n = table.cols;
    else if (table.cols == 1) n = table.rows;
    else throw std::runtime_error("tone table is not 1D");
    if (n < 2) throw std::runtime_error("tone table needs at least 2 samples");
    owned.resize(static_cast<std::size_t>(n));
    if (table.depth() == CV_32F) {
        if (table.cols == 1) {
            for (int i = 0; i < n; ++i) owned[static_cast<std::size_t>(i)] = table.at<float>(i, 0);
        } else {
            const float *row = table.ptr<float>(0);
            std::copy(row, row + n, owned.begin());
        }
    } else if (table.cols == 1) {
        for (int i = 0; i < n; ++i) owned[static_cast<std::size_t>(i)] = static_cast<float>(table.at<double>(i, 0));
    } else {
        const double *row = table.ptr<double>(0);
        for (int i = 0; i < n; ++i) owned[static_cast<std::size_t>(i)] = static_cast<float>(row[i]);
    }
    return owned.data();
}

// _lookup for a float32 table. `values` stay in their own dtype until frac is cast.
template <class Tin>
float lookup32(const float *table, int n, Tin value) {
    Tin clipped = value;
    if (clipped < static_cast<Tin>(0)) clipped = static_cast<Tin>(0);
    else if (clipped > static_cast<Tin>(1)) clipped = static_cast<Tin>(1);
    const Tin scaled = clipped * static_cast<Tin>(n - 1);
    int low = 0;
    if (std::isfinite(static_cast<double>(scaled)) && !(scaled < static_cast<Tin>(0))) {
        const double trunc = std::trunc(static_cast<double>(scaled));
        low = trunc > 2147483647.0 ? 2147483647 : static_cast<int>(trunc);
    }
    const int cap = n - 2;
    if (low > cap) low = cap;
    if (low < 0) low = 0;
    const float frac = static_cast<float>(static_cast<double>(scaled) - static_cast<double>(low));
    const float a = table[low];
    const float diff = table[low + 1] - a;
    return a + diff * frac;
}

template <class Tin>
void tonePixel32(const Tin *pix, float *out, const float *table, int n) {
    Tin high = pix[0];
    Tin low = pix[0];
    bool bad = !std::isfinite(static_cast<double>(pix[0]));
    for (int c = 1; c < 3; ++c) {
        if (!std::isfinite(static_cast<double>(pix[c]))) bad = true;
        if (pix[c] > high) high = pix[c];
        if (pix[c] < low) low = pix[c];
    }
    if (bad) {
        high = static_cast<Tin>(std::numeric_limits<double>::quiet_NaN());
        low = high;
    }
    const float highOut = lookup32(table, n, high);
    const float lowOut = lookup32(table, n, low);
    const Tin tiny = static_cast<Tin>(1e-7);
    const Tin span = high - low;
    const float diff = highOut - lowOut;
    for (int c = 0; c < 3; ++c) {
        if constexpr (std::is_same_v<Tin, float>) {
            const float place = span > tiny ? (pix[c] - low) / span : 0.f;
            out[c] = lowOut + diff * place;
        } else {
            const double place = span > tiny ? (pix[c] - low) / span : 0.0;
            const double prod = static_cast<double>(diff) * place;
            out[c] = static_cast<float>(static_cast<double>(lowOut) + prod);
        }
    }
}

float encodeSrgb64(double linear) {
    double x = linear;
    if (x < 0.0) x = 0.0;
    else if (x > 1.0) x = 1.0;
    double y;
    if (x <= 0.0031308) {
        y = x * 12.92;
    } else {
        const double powered = std::pow(x, 1.0 / 2.4);
        const double scaled = 1.055 * powered;
        y = scaled - 0.055;
    }
    return static_cast<float>(y);
}

cv::Mat encodeFloat64Srgb(const cv::Mat &linear) {
    const int channels = linear.channels();
    const int type = CV_MAKETYPE(CV_32F, channels);
    cv::Mat out(linear.size(), type);
    for (int y = 0; y < linear.rows; ++y) {
        const double *in = linear.ptr<double>(y);
        float *dst = out.ptr<float>(y);
        const int n = linear.cols * channels;
        for (int i = 0; i < n; ++i) dst[i] = encodeSrgb64(in[i]);
    }
    return out;
}

}  // namespace

cv::Mat exposureGain(const cv::Mat &rgb, double stops) {
    if (stops == 0.0) return rgb;
    if (rgb.depth() != CV_32F && rgb.depth() != CV_64F)
        throw std::runtime_error("NOT-PORTED: exposure_gain dtype is not float32 or float64");
    const float gain32 = static_cast<float>(std::pow(2.0, stops));
    cv::Mat out;
    if (rgb.depth() == CV_32F) {
        mapDepth<float>(rgb, out, [&](float v) { return clip01f(v * gain32); });
    } else {
        const double gain = static_cast<double>(gain32);
        mapDepth<double>(rgb, out, [&](double v) { return clip01d(v * gain); });
    }
    return out;
}

cv::Mat approximateBaseCurve() {
    static const cv::Mat curve = [] {
        std::vector<float> encoded(static_cast<std::size_t>(kTable));
        std::vector<float> shaped(static_cast<std::size_t>(kTable));
        const double step = 1.0 / static_cast<double>(kTable - 1);
        for (int i = 0; i < kTable; ++i) {
            const double e = i == kTable - 1 ? 1.0 : static_cast<double>(i) * step;
            const double t1 = 0.35 * e;
            const double t2 = t1 * (1.0 - e);
            const double t3 = t2 * ((2.0 * e) - 1.0);
            double s = e + t3;
            if (s < 0.0) s = 0.0;
            else if (s > 1.0) s = 1.0;
            encoded[static_cast<std::size_t>(i)] = static_cast<float>(e);
            shaped[static_cast<std::size_t>(i)] = static_cast<float>(s);
        }
        std::vector<float> decodedE(encoded.size());
        std::vector<float> decodedS(shaped.size());
        srgbDecodeInto(encoded.data(), decodedE.data(), encoded.size());
        srgbDecodeInto(shaped.data(), decodedS.data(), shaped.size());
        cv::Mat out(kTable, 2, CV_32F);
        for (int i = 0; i < kTable; ++i) {
            float *row = out.ptr<float>(i);
            row[0] = decodedE[static_cast<std::size_t>(i)];
            row[1] = decodedS[static_cast<std::size_t>(i)];
        }
        return out;
    }();
    return curve;
}

std::filesystem::path curveStorePath() {
    return framespikDurableDataDir() / "camera-raw" / "base-tone-curve.json";
}

std::string saveBaseCurveJson(const cv::Mat &points, const std::string &note) {
    const std::vector<double> rounded = roundedPoints(points);
    fpk::editjson::Json root;
    root.type = fpk::editjson::Json::Type::Object;
    root.o.emplace_back("version", jsonInt(curveStoreVersion));
    fpk::editjson::Json noteJson;
    noteJson.type = fpk::editjson::Json::Type::String;
    noteJson.s = note;
    root.o.emplace_back("note", std::move(noteJson));
    fpk::editjson::Json rows;
    rows.type = fpk::editjson::Json::Type::Array;
    for (std::size_t i = 0; i < rounded.size(); i += 2) {
        fpk::editjson::Json pair;
        pair.type = fpk::editjson::Json::Type::Array;
        pair.a.push_back(jsonFloat(rounded[i]));
        pair.a.push_back(jsonFloat(rounded[i + 1]));
        rows.a.push_back(std::move(pair));
    }
    root.o.emplace_back("points", std::move(rows));
    return jsonDumps(root, -1);
}

std::filesystem::path saveBaseCurve(const cv::Mat &points, const std::string &note) {
    const std::filesystem::path path = curveStorePath();
    std::filesystem::create_directories(path.parent_path());
    const std::string text = saveBaseCurveJson(points, note);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("save_base_curve could not open the store");
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) throw std::runtime_error("save_base_curve could not write the store");
    }
    forgetBaseCurve();
    return path;
}

void forgetBaseCurve() {
    CurveCache &cache = curveCache();
    std::lock_guard<std::mutex> guard(cache.lock);
    cache.loaded = false;
    cache.hasMeasured = false;
    cache.measured.release();
}

cv::Mat baseCurve() {
    CurveCache &cache = curveCache();
    std::lock_guard<std::mutex> guard(cache.lock);
    if (!cache.loaded) {
        cache.hasMeasured = false;
        cache.measured.release();
        try {
            if (std::optional<cv::Mat> loaded = loadMeasured(curveStorePath())) {
                cache.measured = std::move(*loaded);
                cache.hasMeasured = true;
            }
            cache.loaded = true;
        } catch (const std::runtime_error &err) {
            const std::string what = err.what();
            if (what.rfind("NOT-PORTED:", 0) == 0) throw;
            cache.loaded = true;
        } catch (const std::exception &) {
            cache.loaded = true;
        }
    }
    if (cache.hasMeasured) return cache.measured;
    return approximateBaseCurve();
}

cv::Mat curveTable(const cv::Mat &points) {
    std::vector<double> xs;
    std::vector<double> ys;
    readNx2(points, xs, ys);
    std::vector<int> order(xs.size());
    for (int i = 0; i < static_cast<int>(xs.size()); ++i) {
        if (!std::isfinite(xs[static_cast<std::size_t>(i)]) || !std::isfinite(ys[static_cast<std::size_t>(i)]))
            throw std::runtime_error("NOT-PORTED: np.argsort default quicksort when a curve knot is not finite");
        order[static_cast<std::size_t>(i)] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return xs[static_cast<std::size_t>(a)] < xs[static_cast<std::size_t>(b)];
    });
    std::vector<double> sx(xs.size());
    std::vector<double> sy(ys.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        sx[i] = xs[static_cast<std::size_t>(order[i])];
        sy[i] = ys[static_cast<std::size_t>(order[i])];
        if (i > 0 && sx[i] == sx[i - 1] && sy[i] != sy[i - 1])
            throw std::runtime_error("NOT-PORTED: np.argsort default quicksort when curve x values tie");
    }
    std::vector<double> ramp(static_cast<std::size_t>(kTable));
    const double step = 1.0 / static_cast<double>(kTable - 1);
    for (int i = 0; i < kTable - 1; ++i) ramp[static_cast<std::size_t>(i)] = static_cast<double>(i) * step;
    ramp.back() = 1.0;
    cv::Mat out(kTable, 1, CV_32F);
    for (int i = 0; i < kTable; ++i) {
        const double y = fpk::npy::interp(ramp[static_cast<std::size_t>(i)], sx.data(), sy.data(), sx.size());
        out.at<float>(i, 0) = static_cast<float>(y);
    }
    return out;
}

cv::Mat applyRgbTone(const cv::Mat &rgb, const cv::Mat &table) {
    if (rgb.depth() != CV_32F && rgb.depth() != CV_64F)
        throw std::runtime_error("NOT-PORTED: apply_rgb_tone dtype is not float32 or float64");
    const bool packed3 = rgb.channels() == 3;
    const bool rows3 = rgb.channels() == 1 && rgb.cols == 3;
    if (!packed3 && !rows3) throw std::runtime_error("apply_rgb_tone: last axis is not 3");
    if (table.depth() != CV_32F)
        throw std::runtime_error("NOT-PORTED: apply_rgb_tone table is not float32");
    int n = 0;
    std::vector<float> owned;
    const float *samples = tableFloats(table, n, owned);
    const int outType = CV_MAKETYPE(CV_32F, rgb.channels());
    cv::Mat out(rgb.rows, rgb.cols, outType);
    for (int y = 0; y < rgb.rows; ++y) {
        if (rgb.depth() == CV_32F) {
            const float *in = rgb.ptr<float>(y);
            float *dst = out.ptr<float>(y);
            const int pixels = packed3 ? rgb.cols : 1;
            for (int x = 0; x < pixels; ++x) tonePixel32(in + x * 3, dst + x * 3, samples, n);
        } else {
            const double *in = rgb.ptr<double>(y);
            float *dst = out.ptr<float>(y);
            const int pixels = packed3 ? rgb.cols : 1;
            for (int x = 0; x < pixels; ++x) tonePixel32(in + x * 3, dst + x * 3, samples, n);
        }
    }
    return out;
}

cv::Mat baseTone(const cv::Mat &rgb, const cv::Mat *profileCurve) {
    const cv::Mat knots = profileCurve ? *profileCurve : baseCurve();
    return applyRgbTone(rgb, curveTable(knots));
}

cv::Mat pointCurve(const cv::Mat &rgb, const cv::Mat &table) {
    cv::Mat encoded;
    if (rgb.depth() == CV_32F) encoded = srgbEncode(rgb);
    else if (rgb.depth() == CV_64F) encoded = encodeFloat64Srgb(rgb);
    else throw std::runtime_error("NOT-PORTED: point_curve dtype is not float32 or float64");
    return srgbDecode(applyRgbTone(encoded, table));
}

}  // namespace fpk::edit
