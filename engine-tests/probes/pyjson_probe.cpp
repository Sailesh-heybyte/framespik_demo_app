// fpk_probe edit-pyjson batch <in> <out>
//
// Input records, each ending in '\n' (the newline is not part of a typed string):
//   F <16 little-endian hex bytes of a float64> <ndigits>
//   M <16-hex float64>...          (M alone is the empty median)
//   J <indent> <sortKeys> <ensureAscii> <allowNan> <typed>
// indent < 0 means None. sortKeys, ensureAscii and allowNan are 0 or 1.
// typed:
//   n  t  f
//   d <16 little-endian hex bytes>
//   i <len>:<decimal>   s <len>:<utf-8 bytes>
//   a <len>:<item>...   o <len>:<key><value>...
//
// Output records:
//   <byte length>\n <payload> \n
// F payload fields are separated by 0x1f:
//   repr, str(round), repr(round(ndigits)), json.dumps
// A thrown Python error is ERR:<what()>. M is repr(median) or ERR. J is dumps or ERR.
#include "pyjson.h"
#include "registry.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

[[noreturn]] void fail(const std::string &message) { throw std::runtime_error(message); }

int hexValue(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    fail("bad hex");
}

double leHexToDouble(const std::string &hex) {
    if (hex.size() != 16) fail("float hex wants 16 digits");
    unsigned char raw[8];
    for (int i = 0; i < 8; ++i) raw[i] = static_cast<unsigned char>((hexValue(hex[2 * i]) << 4) | hexValue(hex[2 * i + 1]));
    const std::uint16_t probe = 1;
    double value = 0;
    if (*reinterpret_cast<const unsigned char *>(&probe) == 1) {
        std::memcpy(&value, raw, sizeof value);
    } else {
        unsigned char swapped[8];
        for (int i = 0; i < 8; ++i) swapped[i] = raw[7 - i];
        std::memcpy(&value, swapped, sizeof value);
    }
    return value;
}

struct In {
    const std::string &text;
    std::size_t i;

    In(const std::string &text, std::size_t at) : text(text), i(at) {}

    char peek() const { return i < text.size() ? text[i] : '\0'; }
    char get() {
        if (i >= text.size()) fail("truncated pyjson input");
        return text[i++];
    }
    void skipSpaces() {
        while (peek() == ' ' || peek() == '\t') ++i;
    }
};

long long parseInt(In &in) {
    int sign = 1;
    if (in.peek() == '-') {
        sign = -1;
        in.get();
    }
    if (in.peek() < '0' || in.peek() > '9') fail("expected an integer");
    long long value = 0;
    while (in.peek() >= '0' && in.peek() <= '9') {
        value = value * 10 + (in.get() - '0');
    }
    return sign < 0 ? -value : value;
}

int parseLen(In &in) {
    if (in.peek() < '0' || in.peek() > '9') fail("expected a length");
    long long value = 0;
    while (in.peek() >= '0' && in.peek() <= '9') value = value * 10 + (in.get() - '0');
    if (in.get() != ':') fail("expected ':' after a length");
    if (value < 0 || value > 100000000) fail("length out of range");
    return static_cast<int>(value);
}

std::string parseBytes(In &in, int len) {
    if (in.i + static_cast<std::size_t>(len) > in.text.size()) fail("truncated bytes");
    std::string out = in.text.substr(in.i, static_cast<std::size_t>(len));
    in.i += static_cast<std::size_t>(len);
    return out;
}

fpk::edit::PyJson parseTyped(In &in) {
    const char kind = in.get();
    if (kind == 'n') return fpk::edit::pyNull();
    if (kind == 't') return fpk::edit::pyBool(true);
    if (kind == 'f') return fpk::edit::pyBool(false);
    if (kind == 'd') return fpk::edit::pyFloat(leHexToDouble(parseBytes(in, 16)));
    if (kind == 'i') return fpk::edit::pyInt(parseBytes(in, parseLen(in)));
    if (kind == 's') return fpk::edit::pyStr(parseBytes(in, parseLen(in)));
    if (kind == 'a') {
        const int n = parseLen(in);
        std::vector<fpk::edit::PyJson> items;
        items.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) items.push_back(parseTyped(in));
        return fpk::edit::pyArr(std::move(items));
    }
    if (kind == 'o') {
        const int n = parseLen(in);
        fpk::edit::PyJson obj;
        obj.kind = fpk::edit::Kind::Object;
        obj.o.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            fpk::edit::PyJson key = parseTyped(in);
            fpk::edit::PyJson value = parseTyped(in);
            obj.o.emplace_back(std::move(key), std::move(value));
        }
        return obj;
    }
    fail(std::string("bad typed value ") + kind);
}

std::string guardMessage(const std::exception &error) { return std::string("ERR:") + error.what(); }

std::string fieldRepr(double value) {
    try {
        return fpk::edit::repr(value);
    } catch (const std::exception &error) {
        return guardMessage(error);
    }
}

std::string fieldRound(double value) {
    try {
        return fpk::edit::round(value);
    } catch (const std::exception &error) {
        return guardMessage(error);
    }
}

std::string fieldRoundN(double value, int ndigits) {
    try {
        return fpk::edit::repr(fpk::edit::round(value, ndigits));
    } catch (const std::exception &error) {
        return guardMessage(error);
    }
}

std::string fieldDumpsFloat(double value) {
    try {
        return fpk::edit::dumps(fpk::edit::pyFloat(value));
    } catch (const std::exception &error) {
        return guardMessage(error);
    }
}

void writeRecord(std::ostream &out, const std::string &payload) {
    out << payload.size() << '\n';
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    out << '\n';
}

std::string readHexToken(In &in) {
    in.skipSpaces();
    std::string hex;
    while (std::isxdigit(static_cast<unsigned char>(in.peek()))) hex.push_back(in.get());
    if (hex.size() != 16) fail("median/float hex wants 16 digits");
    return hex;
}

void runBatch(const std::string &inPath, const std::string &outPath) {
    std::ifstream inFile(inPath, std::ios::binary);
    if (!inFile) fail("could not read " + inPath);
    std::ostringstream buffered;
    buffered << inFile.rdbuf();
    const std::string text = buffered.str();
    In in{text, 0};
    std::ofstream out(outPath, std::ios::binary);
    if (!out) fail("could not write " + outPath);
    while (in.i < text.size()) {
        if (in.peek() == '\n' || in.peek() == '\r') {
            in.get();
            continue;
        }
        const char tag = in.get();
        if (tag == 'F') {
            in.skipSpaces();
            const double value = leHexToDouble(readHexToken(in));
            in.skipSpaces();
            const long long ndWide = parseInt(in);
            int ndigits = 0;
            if (ndWide > 2147483647ll) ndigits = 2147483647;
            else if (ndWide < -2147483647ll - 1) ndigits = -2147483647 - 1;
            else ndigits = static_cast<int>(ndWide);
            in.skipSpaces();
            if (in.peek() != '\n' && in.peek() != '\0' && in.peek() != '\r') fail("trailing data on F");
            const char sep = '\x1f';
            writeRecord(out, fieldRepr(value) + sep + fieldRound(value) + sep + fieldRoundN(value, ndigits) + sep +
                                  fieldDumpsFloat(value));
        } else if (tag == 'M') {
            std::vector<double> values;
            while (true) {
                in.skipSpaces();
                if (in.peek() == '\n' || in.peek() == '\r' || in.peek() == '\0') break;
                values.push_back(leHexToDouble(readHexToken(in)));
            }
            std::string payload;
            try {
                payload = fpk::edit::repr(fpk::edit::median(values));
            } catch (const std::exception &error) {
                payload = guardMessage(error);
            }
            writeRecord(out, payload);
        } else if (tag == 'J') {
            in.skipSpaces();
            fpk::edit::Dumps opt;
            opt.indent = static_cast<int>(parseInt(in));
            in.skipSpaces();
            opt.sortKeys = parseInt(in) != 0;
            in.skipSpaces();
            opt.ensureAscii = parseInt(in) != 0;
            in.skipSpaces();
            opt.allowNan = parseInt(in) != 0;
            in.skipSpaces();
            const fpk::edit::PyJson value = parseTyped(in);
            if (in.peek() != '\n' && in.peek() != '\r' && in.peek() != '\0') fail("trailing data on J");
            std::string payload;
            try {
                payload = fpk::edit::dumps(value, opt);
            } catch (const std::exception &error) {
                payload = guardMessage(error);
            }
            writeRecord(out, payload);
        } else {
            fail(std::string("bad record ") + tag);
        }
    }
}

}  // namespace

int editPyjson(int argc, char **argv) {
    if (argc < 5 || argv[2] == nullptr || std::strcmp(argv[2], "batch") != 0) {
        std::fprintf(stderr, "usage: fpk_probe edit-pyjson batch <in> <out>\n");
        return 2;
    }
    try {
        runBatch(argv[3], argv[4]);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}

FPK_PROBE("edit-pyjson", editPyjson);
