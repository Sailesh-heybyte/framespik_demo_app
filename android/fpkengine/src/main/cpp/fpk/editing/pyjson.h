// Python 3.12.10 builtins the editor uses for text and medians.
//
// repr(float), round, json.dumps and statistics.median. The float text is
// CPython's shortest round-trip (format code 'r' in pystrtod.c). round is
// float.__round__. json.dumps uses the default separators (", ", ": "),
// insertion order, ensure_ascii, and allow_nan. An int is decimal; a float
// is repr, except NaN / Infinity / -Infinity.
#pragma once

// event_memory.cpp calls dumps(const PyJson &) only when this is set.
#define FPK_HAS_PY_DUMPS 1

#include "json_util.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fpk::edit {

// Python repr(float). nan and -nan are "nan". inf is "inf" / "-inf".
// -0.0 is "-0.0". Every finite value round-trips through this text.
std::string repr(double value);

// Python round(number) -> int, written in decimal (str of that int).
// nan throws "ValueError: cannot convert float NaN to integer".
// inf throws "OverflowError: cannot convert float infinity to integer".
std::string round(double number);

// Python round(number, ndigits) -> float. Same bits as CPython, including
// a signed zero and a NaN payload when the value is returned unchanged.
// A finite value that overflows throws
// "OverflowError: rounded value too large to represent".
double round(double number, int ndigits);

// Python int(round(number)) when that int fits in int64.
std::int64_t roundInt(double number);

// Python statistics.median on floats. An odd count returns that element
// (a -0.0 stays -0.0). An even count is (a + b) / 2 in double.
// Empty input throws "StatisticsError: no median for empty data".
// A NaN throws "NOT-PORTED: statistics.median with NaN" because CPython's
// sort does not order NaN.
double median(const std::vector<double> &data);

// One JSON value. Int and Float are different: dumps(1) is "1", dumps(1.0)
// is "1.0". Object pairs keep insertion order. A key is str, int, float,
// bool or null, the same set json.dumps accepts.
enum class Kind { Null, Bool, Int, Float, String, Array, Object };

struct PyJson {
    using Kind = fpk::edit::Kind;
    Kind kind = Kind::Null;
    bool b = false;
    std::string i;
    double f = 0;
    std::string s;
    std::vector<PyJson> a;
    // Keys are JSON values. A string key is Kind::String, so event_memory can
    // emplace a std::string and compare it with ==.
    std::vector<std::pair<PyJson, PyJson>> o;

    PyJson() = default;
    explicit PyJson(std::string text) : kind(Kind::String), s(std::move(text)) {}

    bool operator==(const std::string &text) const { return kind == Kind::String && s == text; }
    bool operator==(const char *text) const { return text != nullptr && kind == Kind::String && s == text; }

    static PyJson jsonNull();
    static PyJson jsonBool(bool value);
    static PyJson jsonInt(std::int64_t value);
    static PyJson jsonInt(std::string decimal);
    static PyJson jsonFloat(double value);
    static PyJson jsonString(std::string value);
    static PyJson jsonArray();
    static PyJson jsonObject();
};

// json.dumps keywords. indent < 0 means None. hasSeparators false means the
// default, which is (", ", ": ") when indent is None and (",", ": ") when
// indent is set.
struct Dumps {
    bool sortKeys = false;
    bool ensureAscii = true;
    bool allowNan = true;
    int indent = -1;
    bool hasSeparators = false;
    std::string itemSep = ", ";
    std::string keySep = ": ";
};

PyJson pyNull();
PyJson pyBool(bool value);
PyJson pyInt(std::int64_t value);
PyJson pyInt(std::string decimal);
PyJson pyFloat(double value);
PyJson pyStr(std::string value);
PyJson pyArr(std::vector<PyJson> values);
PyJson pyObj(std::vector<std::pair<std::string, PyJson>> entries);

// Python json.dumps(value) with the default arguments.
std::string dumps(const PyJson &value);

// Python json.dumps(value, **options). sort_keys is implemented for string
// keys. A dict with another key type and sort_keys set throws NOT-PORTED.
std::string dumps(const PyJson &value, const Dumps &options);

// Names other editing units call. Same functions as round / repr.
// pyRound(number) and pyRoundInt(number) are round(number) -> int.
// pyRound(number, ndigits) is round(number, ndigits) -> float.
double pyRound(double number, int ndigits);
std::int64_t pyRound(double number);
long long pyRoundInt(double number);
std::string pyRepr(double value);

// editjson::Json bridge for baseline.py and tone.py.
// jsonInt stores the canonical decimal in Json::s and the double in Json::n.
// jsonFloat leaves Json::s empty. jsonDumps prints s when a Number has it,
// and repr(n) when s is empty. indent < 0 is indent=None.
fpk::editjson::Json jsonInt(long long value);
fpk::editjson::Json jsonFloat(double value);
std::string jsonDumps(const fpk::editjson::Json &value, int indent);

inline PyJson PyJson::jsonNull() { return pyNull(); }
inline PyJson PyJson::jsonBool(bool value) { return pyBool(value); }
inline PyJson PyJson::jsonInt(std::int64_t value) { return pyInt(value); }
inline PyJson PyJson::jsonInt(std::string decimal) { return pyInt(std::move(decimal)); }
inline PyJson PyJson::jsonFloat(double value) { return pyFloat(value); }
inline PyJson PyJson::jsonString(std::string value) { return pyStr(std::move(value)); }
inline PyJson PyJson::jsonArray() { return pyArr({}); }
inline PyJson PyJson::jsonObject() { return pyObj({}); }

}  // namespace fpk::edit
