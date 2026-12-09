// grade.py develop parse: _ints, parse_develop, and the constants those read.
#pragma once

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace fpk::edit {

// Python int produced by int(round(float)).
// Fits in int64: big is false and small is the value.
// Larger: big is true and asFloat is that integer (every finite double at or
// above 2^63 is an integer). parseDevelopJson prints the full decimal.
struct PyInt {
    bool big = false;
    long long small = 0;
    double asFloat = 0;
};

// A JSON value limited to what parse_develop returns: ints, strings, true,
// lists, and objects. Object key order is the Python dict's insertion order.
struct DevelopValue {
    enum class Kind { Int, Bool, String, List, Object };
    Kind kind = Kind::Object;
    PyInt integer;
    bool boolean = false;
    std::string text;
    std::vector<DevelopValue> list;
    std::vector<std::pair<std::string, DevelopValue>> object;

    const DevelopValue *find(const std::string &key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto &item : object)
            if (item.first == key) return &item.second;
        return nullptr;
    }

    bool contains(const std::string &key) const { return find(key) != nullptr; }
};

// grade.py:833 _ints. Fewer comma-separated pieces than count returns empty.
// A piece Python's float/round rejects with ValueError becomes 0.
// round(+/-inf) is OverflowError in Python and throws std::overflow_error here.
std::vector<PyInt> ints(const std::string &text, int count);

// grade.py:845 parse_develop. Empty text is an empty object.
DevelopValue parseDevelop(const std::string &text);

// json.dumps of this value: default separators (", ", ": "), ensure_ascii,
// true/false, and full decimal integers.
std::string parseDevelopJson(const DevelopValue &value);

// grade.py:821 _HSL_CENTER. False when color is not one of the eight bands.
bool hslCenter(const std::string &color, double &center);

// grade.py:1003 _PROFILE_ID.fullmatch, [A-Za-z0-9-]{1,40}.
bool profileIdFullmatch(const std::string &key);

// grade.py:1126 GRAY_BANDS. parse_develop uses the length for mono=.
inline constexpr std::array<const char *, 8> grayBands = {
    "red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};

}  // namespace fpk::edit
