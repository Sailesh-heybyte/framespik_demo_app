#include "pyjson.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace fpk::edit {

namespace {

// Unsigned little-endian base 2^32. An empty vector is zero. No high zero limb.
using Big = std::vector<std::uint32_t>;

[[noreturn]] void fail(const std::string &message) { throw std::runtime_error(message); }

void norm(Big &a) {
    while (!a.empty() && a.back() == 0) a.pop_back();
}

int cmp(const Big &a, const Big &b) {
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    for (int i = static_cast<int>(a.size()) - 1; i >= 0; --i) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

int bitlen(const Big &a) {
    if (a.empty()) return 0;
    std::uint32_t top = a.back();
    int n = 0;
    while (top) {
        top >>= 1;
        ++n;
    }
    return static_cast<int>(a.size() - 1) * 32 + n;
}

Big fromU64(std::uint64_t value) {
    Big a;
    if ((value & 0xffffffffu) != 0 || value == 0) {
        if (value != 0) a.push_back(static_cast<std::uint32_t>(value));
    } else {
        a.push_back(0);
    }
    if (value >> 32) a.push_back(static_cast<std::uint32_t>(value >> 32));
    norm(a);
    return a;
}

void addSmall(Big &a, std::uint32_t value) {
    std::uint64_t carry = value;
    for (std::size_t i = 0; carry && i < a.size(); ++i) {
        const std::uint64_t sum = static_cast<std::uint64_t>(a[i]) + carry;
        a[i] = static_cast<std::uint32_t>(sum);
        carry = sum >> 32;
    }
    if (carry) a.push_back(static_cast<std::uint32_t>(carry));
}

void mulSmall(Big &a, std::uint32_t value) {
    if (a.empty() || value == 1) return;
    if (value == 0) {
        a.clear();
        return;
    }
    std::uint64_t carry = 0;
    for (std::uint32_t &limb : a) {
        const std::uint64_t prod = static_cast<std::uint64_t>(limb) * value + carry;
        limb = static_cast<std::uint32_t>(prod);
        carry = prod >> 32;
    }
    if (carry) a.push_back(static_cast<std::uint32_t>(carry));
}

void shl1(Big &a) {
    if (a.empty()) return;
    std::uint32_t carry = 0;
    for (std::uint32_t &limb : a) {
        const std::uint32_t next = limb >> 31;
        limb = (limb << 1) | carry;
        carry = next;
    }
    if (carry) a.push_back(carry);
}

void shl(Big &a, int bits) {
    if (a.empty() || bits == 0) return;
    if (bits < 0 || bits > 200000) fail("NOT-PORTED: shift out of range");
    const int limbs = bits / 32;
    const int rem = bits % 32;
    if (rem) {
        std::uint32_t carry = 0;
        for (std::uint32_t &limb : a) {
            const std::uint32_t next = limb >> (32 - rem);
            limb = (limb << rem) | carry;
            carry = next;
        }
        if (carry) a.push_back(carry);
    }
    if (limbs) a.insert(a.begin(), static_cast<std::size_t>(limbs), 0);
}

Big shr(Big a, int bits) {
    if (bits < 0 || bits > 200000) fail("NOT-PORTED: shift out of range");
    if (a.empty() || bits == 0) return a;
    const int limbs = bits / 32;
    const int rem = bits % 32;
    if (limbs >= static_cast<int>(a.size())) return Big();
    a.erase(a.begin(), a.begin() + limbs);
    if (rem == 0) {
        norm(a);
        return a;
    }
    std::uint32_t carry = 0;
    for (int i = static_cast<int>(a.size()) - 1; i >= 0; --i) {
        const std::uint32_t cur = a[static_cast<std::size_t>(i)];
        a[static_cast<std::size_t>(i)] = (cur >> rem) | carry;
        carry = cur << (32 - rem);
    }
    norm(a);
    return a;
}

// Exponent if den is 2^k, otherwise -1.
int pow2Exp(const Big &den) {
    if (den.empty()) return -1;
    for (std::size_t i = 0; i + 1 < den.size(); ++i) {
        if (den[i] != 0) return -1;
    }
    std::uint32_t top = den.back();
    if (top == 0 || (top & (top - 1u)) != 0) return -1;
    int bit = 0;
    while ((top >> bit) != 1u) ++bit;
    return static_cast<int>(den.size() - 1) * 32 + bit;
}

void subEq(Big &a, const Big &b) {
    std::uint32_t borrow = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const std::uint64_t bi = i < b.size() ? b[i] : 0;
        const std::uint64_t lhs = a[i];
        const std::uint64_t rhs = bi + borrow;
        if (lhs < rhs) {
            a[i] = static_cast<std::uint32_t>(lhs + (1ull << 32) - rhs);
            borrow = 1;
        } else {
            a[i] = static_cast<std::uint32_t>(lhs - rhs);
            borrow = 0;
        }
    }
    norm(a);
}

bool testBit(const Big &a, int index) {
    const int limb = index / 32;
    if (limb < 0 || limb >= static_cast<int>(a.size())) return false;
    return ((a[static_cast<std::size_t>(limb)] >> (index % 32)) & 1u) != 0;
}

// Quotient of num/den, ties to even. den must be positive.
Big divRoundEven(Big num, Big den) {
    norm(num);
    norm(den);
    if (den.empty()) fail("NOT-PORTED: division by zero");
    const int shift = pow2Exp(den);
    if (shift == 0) return num;
    if (shift > 0) {
        const bool half = shift > 0 && testBit(num, shift - 1);
        bool sticky = false;
        for (int b = 0; b < shift - 1; ++b) {
            if (testBit(num, b)) {
                sticky = true;
                break;
            }
        }
        Big quot = shr(num, shift);
        if ((half && sticky) || (half && !sticky && !quot.empty() && (quot[0] & 1u))) addSmall(quot, 1);
        norm(quot);
        return quot;
    }
    if (cmp(num, den) < 0) {
        Big twice = num;
        shl1(twice);
        if (cmp(twice, den) > 0) return fromU64(1);
        return Big();
    }
    const int nbits = bitlen(num);
    Big quot;
    Big rem;
    for (int i = nbits - 1; i >= 0; --i) {
        shl1(rem);
        if (testBit(num, i)) addSmall(rem, 1);
        shl1(quot);
        if (cmp(rem, den) >= 0) {
            subEq(rem, den);
            addSmall(quot, 1);
        }
    }
    Big twice = rem;
    shl1(twice);
    const int half = cmp(twice, den);
    if (half > 0 || (half == 0 && !quot.empty() && (quot[0] & 1u))) addSmall(quot, 1);
    norm(quot);
    return quot;
}

std::string toDecimal(Big a) {
    norm(a);
    if (a.empty()) return "0";
    std::string digits;
    while (!a.empty()) {
        std::uint32_t rem = 0;
        for (int i = static_cast<int>(a.size()) - 1; i >= 0; --i) {
            const std::uint64_t cur = (static_cast<std::uint64_t>(rem) << 32) | a[static_cast<std::size_t>(i)];
            a[static_cast<std::size_t>(i)] = static_cast<std::uint32_t>(cur / 10);
            rem = static_cast<std::uint32_t>(cur % 10);
        }
        norm(a);
        digits.push_back(static_cast<char>('0' + rem));
    }
    std::reverse(digits.begin(), digits.end());
    return digits;
}

struct Powers {
    std::vector<Big> fives{fromU64(1)};

    Big five(int n) {
        if (n < 0 || n > 2000) fail("NOT-PORTED: power of ten out of range");
        while (static_cast<int>(fives.size()) <= n) {
            Big next = fives.back();
            mulSmall(next, 5);
            fives.push_back(std::move(next));
        }
        return fives[static_cast<std::size_t>(n)];
    }
};

bool hostLittleEndian() {
    const std::uint16_t probe = 1;
    return *reinterpret_cast<const unsigned char *>(&probe) == 1;
}

double bitsToDouble(std::uint64_t bits) {
    unsigned char raw[8];
    if (hostLittleEndian()) {
        for (int i = 0; i < 8; ++i) raw[i] = static_cast<unsigned char>(bits >> (8 * i));
    } else {
        for (int i = 0; i < 8; ++i) raw[i] = static_cast<unsigned char>(bits >> (8 * (7 - i)));
    }
    double value = 0;
    std::memcpy(&value, raw, sizeof value);
    return value;
}

std::uint64_t doubleToBits(double value) {
    unsigned char raw[8];
    std::memcpy(raw, &value, sizeof raw);
    std::uint64_t bits = 0;
    if (hostLittleEndian()) {
        for (int i = 0; i < 8; ++i) bits |= static_cast<std::uint64_t>(raw[i]) << (8 * i);
    } else {
        for (int i = 0; i < 8; ++i) bits |= static_cast<std::uint64_t>(raw[i]) << (8 * (7 - i));
    }
    return bits;
}

struct Decoded {
    int sign = 0;
    std::uint64_t mant = 0;
    int exp = 0;
    bool special = false;
};

Decoded decode(double value) {
    const std::uint64_t bits = doubleToBits(value);
    Decoded out;
    out.sign = static_cast<int>(bits >> 63);
    const int biased = static_cast<int>((bits >> 52) & 0x7ffu);
    const std::uint64_t frac = bits & ((1ull << 52) - 1);
    if (biased == 0) {
        out.mant = frac;
        out.exp = frac ? -1074 : 0;
        return out;
    }
    if (biased == 0x7ff) {
        out.special = true;
        out.mant = frac;
        return out;
    }
    out.mant = frac | (1ull << 52);
    out.exp = biased - 1075;
    return out;
}

int cmpValPow10(std::uint64_t mant, int exp, int k, Powers &powers) {
    Big left;
    Big right;
    if (k >= 0) {
        Big five = powers.five(k);
        const int exp2 = exp - k;
        if (exp2 >= 0) {
            left = fromU64(mant);
            shl(left, exp2);
            right = std::move(five);
        } else {
            left = fromU64(mant);
            right = std::move(five);
            shl(right, -exp2);
        }
    } else {
        const int kk = -k;
        left = fromU64(mant);
        Big five = powers.five(kk);
        Big prod;
        prod.resize(left.size() + five.size());
        for (std::size_t i = 0; i < left.size(); ++i) {
            std::uint64_t c = 0;
            for (std::size_t j = 0; j < five.size(); ++j) {
                const std::uint64_t cur = prod[i + j] + static_cast<std::uint64_t>(left[i]) * five[j] + c;
                prod[i + j] = static_cast<std::uint32_t>(cur);
                c = cur >> 32;
            }
            prod[i + five.size()] = static_cast<std::uint32_t>(c);
        }
        norm(prod);
        left = std::move(prod);
        const int exp2 = exp + kk;
        if (exp2 >= 0) {
            shl(left, exp2);
            right = fromU64(1);
        } else {
            right = fromU64(1);
            shl(right, -exp2);
        }
    }
    return cmp(left, right);
}

int floorLog10(std::uint64_t mant, int exp, Powers &powers) {
    const int log2 = bitlen(fromU64(mant)) - 1 + exp;
    int k = static_cast<int>(std::floor(static_cast<double>(log2) * std::log10(2.0)));
    int steps = 0;
    while (cmpValPow10(mant, exp, k, powers) < 0) {
        --k;
        if (++steps > 8) fail("NOT-PORTED: log10 adjust");
    }
    while (cmpValPow10(mant, exp, k + 1, powers) >= 0) {
        ++k;
        if (++steps > 8) fail("NOT-PORTED: log10 adjust");
    }
    return k;
}

Big roundScaled(std::uint64_t mant, int exp, int q, Powers &powers) {
    if (q >= 0) {
        Big five = powers.five(q);
        const int exp2 = exp - q;
        if (exp2 >= 0) {
            Big num = fromU64(mant);
            shl(num, exp2);
            return divRoundEven(std::move(num), std::move(five));
        }
        shl(five, -exp2);
        return divRoundEven(fromU64(mant), std::move(five));
    }
    const int kk = -q;
    Big num = fromU64(mant);
    Big five = powers.five(kk);
    Big prod;
    prod.resize(num.size() + five.size());
    for (std::size_t i = 0; i < num.size(); ++i) {
        std::uint64_t c = 0;
        for (std::size_t j = 0; j < five.size(); ++j) {
            const std::uint64_t cur = prod[i + j] + static_cast<std::uint64_t>(num[i]) * five[j] + c;
            prod[i + j] = static_cast<std::uint32_t>(cur);
            c = cur >> 32;
        }
        prod[i + five.size()] = static_cast<std::uint32_t>(c);
    }
    norm(prod);
    const int exp2 = exp - q;
    if (exp2 >= 0) {
        shl(prod, exp2);
        return prod;
    }
    Big den = fromU64(1);
    shl(den, -exp2);
    return divRoundEven(std::move(prod), std::move(den));
}

int cmpShift(const Big &num, const Big &den, int p) {
    if (p >= 0) {
        Big right = den;
        shl(right, p);
        return cmp(num, right);
    }
    Big left = num;
    shl(left, -p);
    return cmp(left, den);
}

std::uint64_t ratioToBits(Big num, Big den) {
    norm(num);
    norm(den);
    if (num.empty()) return 0;
    if (den.empty()) fail("NOT-PORTED: division by zero");
    int exp = bitlen(num) - 1 - (bitlen(den) - 1);
    int steps = 0;
    while (cmpShift(num, den, exp) < 0) {
        --exp;
        if (++steps > 4) fail("NOT-PORTED: exponent adjust");
    }
    while (cmpShift(num, den, exp + 1) >= 0) {
        ++exp;
        if (++steps > 4) fail("NOT-PORTED: exponent adjust");
    }
    if (exp > 1023) return 0x7ffull << 52;
    if (exp >= -1022) {
        const int shift = 52 - exp;
        Big mantBig;
        if (shift >= 0) {
            Big scaled = num;
            shl(scaled, shift);
            mantBig = divRoundEven(std::move(scaled), den);
        } else {
            Big scaledDen = den;
            shl(scaledDen, -shift);
            mantBig = divRoundEven(num, std::move(scaledDen));
        }
        int use = exp;
        if (bitlen(mantBig) > 53) {
            // Rounded up to 2^53.
            mantBig = fromU64(1ull << 52);
            ++use;
            if (use > 1023) return 0x7ffull << 52;
        }
        std::uint64_t mant = 0;
        if (!mantBig.empty()) mant = mantBig[0];
        if (mantBig.size() > 1) mant |= static_cast<std::uint64_t>(mantBig[1]) << 32;
        return (static_cast<std::uint64_t>(use + 1023) << 52) | (mant & ((1ull << 52) - 1));
    }
    Big scaled = num;
    shl(scaled, 1074);
    Big mantBig = divRoundEven(std::move(scaled), den);
    if (bitlen(mantBig) >= 53) return 1ull << 52;
    std::uint64_t mant = 0;
    if (!mantBig.empty()) mant = mantBig[0];
    if (mantBig.size() > 1) mant |= static_cast<std::uint64_t>(mantBig[1]) << 32;
    return mant;
}

std::uint64_t pow10ToBits(const Big &digits, int q, Powers &powers) {
    if (digits.empty()) return 0;
    if (q >= 0) {
        Big five = powers.five(q);
        Big prod;
        prod.resize(digits.size() + five.size());
        for (std::size_t i = 0; i < digits.size(); ++i) {
            std::uint64_t c = 0;
            for (std::size_t j = 0; j < five.size(); ++j) {
                const std::uint64_t cur = prod[i + j] + static_cast<std::uint64_t>(digits[i]) * five[j] + c;
                prod[i + j] = static_cast<std::uint32_t>(cur);
                c = cur >> 32;
            }
            prod[i + five.size()] = static_cast<std::uint32_t>(c);
        }
        norm(prod);
        shl(prod, q);
        return ratioToBits(std::move(prod), fromU64(1));
    }
    const int kk = -q;
    Big den = powers.five(kk);
    shl(den, kk);
    return ratioToBits(digits, std::move(den));
}

int decimalLen(const Big &digits) { return static_cast<int>(toDecimal(digits).size()); }

struct Sig {
    Big digits;
    int decpt = 0;
};

Sig significant(std::uint64_t mant, int exp, int p, Powers &powers) {
    const int k = floorLog10(mant, exp, powers);
    Sig out;
    out.decpt = k + 1;
    out.digits = roundScaled(mant, exp, out.decpt - p, powers);
    // 10^p = 2^p * 5^p. A carry here is exact, so dividing by 10 does not round.
    Big ten = powers.five(p);
    shl(ten, p);
    if (cmp(out.digits, ten) >= 0) {
        out.digits = divRoundEven(std::move(out.digits), fromU64(10));
        ++out.decpt;
    }
    return out;
}

Sig shortest(std::uint64_t mant, int exp, std::uint64_t origBits, Powers &powers) {
    for (int p = 1; p <= 17; ++p) {
        Sig sig = significant(mant, exp, p, powers);
        const int width = decimalLen(sig.digits);
        if (pow10ToBits(sig.digits, sig.decpt - width, powers) == origBits) return sig;
        for (int delta : {-1, 1}) {
            Big alt = sig.digits;
            if (delta < 0) {
                if (cmp(alt, fromU64(1)) <= 0) continue;
                subEq(alt, fromU64(1));
            } else {
                addSmall(alt, 1);
            }
            if (decimalLen(alt) != width) continue;
            if (pow10ToBits(alt, sig.decpt - width, powers) == origBits) {
                sig.digits = std::move(alt);
                return sig;
            }
        }
    }
    fail("NOT-PORTED: no shortest float repr");
}

void appendRepeat(std::string &out, char ch, int count) {
    if (count < 0) fail("NOT-PORTED: negative float padding");
    out.append(static_cast<std::size_t>(count), ch);
}

std::string formatRepr(const Big &digits, int decpt, bool neg) {
    const std::string s = toDecimal(digits);
    const int digitsLen = static_cast<int>(s.size());
    const bool useExp = decpt <= -4 || decpt > 16;
    int exp = 0;
    if (useExp) {
        exp = decpt - 1;
        decpt = 1;
    }
    int vEnd = digitsLen;
    const int vStart = decpt <= 0 ? decpt - 1 : 0;
    if (!useExp) vEnd = vEnd > decpt ? vEnd : decpt + 1;
    else vEnd = vEnd > decpt ? vEnd : decpt;
    std::string text;
    if (neg) text.push_back('-');
    if (decpt <= 0) {
        appendRepeat(text, '0', decpt - vStart);
        text.push_back('.');
        appendRepeat(text, '0', -decpt);
    } else {
        appendRepeat(text, '0', -vStart);
    }
    if (0 < decpt && decpt <= digitsLen) {
        text.append(s, 0, static_cast<std::size_t>(decpt));
        text.push_back('.');
        text.append(s, static_cast<std::size_t>(decpt), std::string::npos);
    } else {
        text += s;
    }
    if (digitsLen < decpt) {
        appendRepeat(text, '0', decpt - digitsLen);
        text.push_back('.');
        appendRepeat(text, '0', vEnd - decpt);
    } else {
        appendRepeat(text, '0', vEnd - digitsLen);
    }
    if (!text.empty() && text.back() == '.') text.pop_back();
    if (useExp) {
        text.push_back('e');
        text.push_back(exp >= 0 ? '+' : '-');
        const int mag = exp >= 0 ? exp : -exp;
        if (mag < 10) text.push_back('0');
        text += std::to_string(mag);
    }
    return text;
}

const int kDigitsMax = static_cast<int>((53 - (-1021)) * 0.30103);
const int kDigitsMin = -static_cast<int>((1024 + 1) * 0.30103);

std::string roundIntegerText(double number) {
    if (std::isnan(number)) fail("ValueError: cannot convert float NaN to integer");
    if (std::isinf(number)) fail("OverflowError: cannot convert float infinity to integer");
    const Decoded d = decode(number);
    if (d.mant == 0) return "0";
    std::uint64_t n = 0;
    Big big;
    bool bigUsed = false;
    if (d.exp >= 0) {
        big = fromU64(d.mant);
        shl(big, d.exp);
        bigUsed = true;
    } else {
        const int shift = -d.exp;
        if (shift >= 64) {
            n = 0;
        } else {
            const std::uint64_t q = d.mant >> shift;
            const std::uint64_t r = d.mant & ((1ull << shift) - 1);
            const std::uint64_t half = 1ull << (shift - 1);
            n = q;
            if (r > half || (r == half && (q & 1ull))) ++n;
        }
    }
    if (!bigUsed && n == 0) return "0";
    const std::string body = bigUsed ? toDecimal(big) : toDecimal(fromU64(n));
    if (body == "0") return "0";
    return (d.sign ? "-" : "") + body;
}

double roundFloat(double number, int ndigits) {
    if (std::isnan(number) || std::isinf(number)) return number;
    if (ndigits > kDigitsMax) return number;
    if (ndigits < kDigitsMin) return std::copysign(0.0, number);
    const Decoded d = decode(number);
    if (d.mant == 0) return std::copysign(0.0, number);
    Powers powers;
    const Big scaled = roundScaled(d.mant, d.exp, -ndigits, powers);
    std::uint64_t bits = pow10ToBits(scaled, -ndigits, powers);
    if (bits == (0x7ffull << 52)) fail("OverflowError: rounded value too large to represent");
    if (d.sign) bits |= 0x8000000000000000ull;
    return bitsToDouble(bits);
}

std::string reprFinite(double value) {
    const Decoded d = decode(value);
    if (d.mant == 0) return d.sign ? "-0.0" : "0.0";
    Powers powers;
    const Sig sig = shortest(d.mant, d.exp, doubleToBits(value) & 0x7fffffffffffffffull, powers);
    return formatRepr(sig.digits, sig.decpt, d.sign != 0);
}

void mulBig(Big &acc, const Big &factor) {
    if (acc.empty() || factor.empty()) {
        acc.clear();
        return;
    }
    Big prod(acc.size() + factor.size());
    for (std::size_t i = 0; i < acc.size(); ++i) {
        std::uint64_t c = 0;
        for (std::size_t j = 0; j < factor.size(); ++j) {
            const std::uint64_t cur = prod[i + j] + static_cast<std::uint64_t>(acc[i]) * factor[j] + c;
            prod[i + j] = static_cast<std::uint32_t>(cur);
            c = cur >> 32;
        }
        prod[i + factor.size()] = static_cast<std::uint32_t>(c);
    }
    norm(prod);
    acc = std::move(prod);
}

bool fitsI64(const std::string &decimal, std::int64_t &out) {
    if (decimal.empty() || decimal == "-") return false;
    const bool neg = decimal[0] == '-';
    const std::string body = neg ? decimal.substr(1) : decimal;
    if (body.empty() || body.size() > 19) return false;
    unsigned long long mag = 0;
    for (char ch : body) {
        if (ch < '0' || ch > '9') return false;
        mag = mag * 10ull + static_cast<unsigned>(ch - '0');
    }
    if (!neg) {
        if (mag > static_cast<unsigned long long>(std::numeric_limits<std::int64_t>::max())) return false;
        out = static_cast<std::int64_t>(mag);
        return true;
    }
    if (mag > 9223372036854775808ull) return false;
    if (mag == 9223372036854775808ull) {
        out = std::numeric_limits<std::int64_t>::min();
        return true;
    }
    out = -static_cast<std::int64_t>(mag);
    return true;
}

std::string canonInt(std::string text) {
    if (text.empty()) fail("ValueError: invalid int literal");
    bool neg = false;
    std::size_t i = 0;
    if (text[0] == '-') {
        neg = true;
        i = 1;
    }
    if (i >= text.size()) fail("ValueError: invalid int literal");
    while (i + 1 < text.size() && text[i] == '0') ++i;
    const std::string body = text.substr(i);
    for (char ch : body) {
        if (ch < '0' || ch > '9') fail("ValueError: invalid int literal");
    }
    if (body == "0") return "0";
    return (neg ? "-" : "") + body;
}

void appendUtf8(std::string &out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

void appendHex4(std::string &out, std::uint32_t cp) {
    static const char *hex = "0123456789abcdef";
    out.push_back(hex[(cp >> 12) & 0xf]);
    out.push_back(hex[(cp >> 8) & 0xf]);
    out.push_back(hex[(cp >> 4) & 0xf]);
    out.push_back(hex[cp & 0xf]);
}

void appendEscape(std::string &out, std::uint32_t cp) {
    out.push_back('\\');
    switch (cp) {
    case '\\':
    case '"':
        out.push_back(static_cast<char>(cp));
        return;
    case '\b':
        out.push_back('b');
        return;
    case '\f':
        out.push_back('f');
        return;
    case '\n':
        out.push_back('n');
        return;
    case '\r':
        out.push_back('r');
        return;
    case '\t':
        out.push_back('t');
        return;
    default:
        break;
    }
    if (cp >= 0x10000) {
        const std::uint32_t high = 0xD800u + ((cp - 0x10000u) >> 10);
        out.push_back('u');
        appendHex4(out, high);
        out.push_back('\\');
        cp = 0xDC00u + ((cp - 0x10000u) & 0x3ffu);
    }
    out.push_back('u');
    appendHex4(out, cp);
}

std::vector<std::uint32_t> utf8Codes(const std::string &text) {
    std::vector<std::uint32_t> codes;
    const auto *bytes = reinterpret_cast<const unsigned char *>(text.data());
    const std::size_t n = text.size();
    for (std::size_t i = 0; i < n;) {
        const unsigned char c = bytes[i];
        std::uint32_t cp = 0;
        std::size_t need = 0;
        if (c < 0x80) {
            cp = c;
            need = 1;
        } else if ((c & 0xe0) == 0xc0) {
            cp = c & 0x1f;
            need = 2;
        } else if ((c & 0xf0) == 0xe0) {
            cp = c & 0x0f;
            need = 3;
        } else if ((c & 0xf8) == 0xf0) {
            cp = c & 0x07;
            need = 4;
        } else {
            fail("NOT-PORTED: json string is not UTF-8");
        }
        if (i + need > n) fail("NOT-PORTED: json string is not UTF-8");
        for (std::size_t k = 1; k < need; ++k) {
            if ((bytes[i + k] & 0xc0) != 0x80) fail("NOT-PORTED: json string is not UTF-8");
            cp = (cp << 6) | (bytes[i + k] & 0x3f);
        }
        if ((need == 2 && cp < 0x80) || (need == 3 && cp < 0x800) || (need == 4 && cp < 0x10000) || cp > 0x10ffff)
            fail("NOT-PORTED: json string is not UTF-8");
        codes.push_back(cp);
        i += need;
    }
    return codes;
}

std::string quoteJson(const std::string &text, bool ensureAscii) {
    const std::vector<std::uint32_t> codes = utf8Codes(text);
    std::string out;
    out.push_back('"');
    for (std::uint32_t cp : codes) {
        const bool plain = cp >= 0x20 && cp <= 0x7e && cp != '\\' && cp != '"';
        if (plain) {
            out.push_back(static_cast<char>(cp));
            continue;
        }
        if (!ensureAscii && cp > 0x1f && cp != '\\' && cp != '"') {
            appendUtf8(out, cp);
            continue;
        }
        appendEscape(out, cp);
    }
    out.push_back('"');
    return out;
}

std::string floatToken(double value, bool allowNan) {
    if (std::isnan(value)) {
        if (!allowNan) fail("ValueError: Out of range float values are not JSON compliant: nan");
        return "NaN";
    }
    if (std::isinf(value)) {
        const char *text = std::signbit(value) ? "-Infinity" : "Infinity";
        if (!allowNan) fail(std::string("ValueError: Out of range float values are not JSON compliant: ") + repr(value));
        return text;
    }
    return reprFinite(value);
}

const char *kindName(Kind kind) {
    switch (kind) {
    case Kind::Array:
        return "list";
    case Kind::Object:
        return "dict";
    case Kind::String:
        return "str";
    case Kind::Int:
        return "int";
    case Kind::Float:
        return "float";
    case Kind::Bool:
        return "bool";
    case Kind::Null:
        return "NoneType";
    }
    return "object";
}

std::string keyText(const PyJson &key, bool allowNan) {
    switch (key.kind) {
    case Kind::String:
        return key.s;
    case Kind::Float:
        return floatToken(key.f, allowNan);
    case Kind::Bool:
        return key.b ? "true" : "false";
    case Kind::Null:
        return "null";
    case Kind::Int:
        return key.i;
    default:
        fail(std::string("TypeError: keys must be str, int, float, bool or None, not ") + kindName(key.kind));
    }
}

void encode(const PyJson &value, std::string &out, int level, const Dumps &opt, const std::string &itemSep);

void encodeList(const PyJson &value, std::string &out, int level, const Dumps &opt, const std::string &itemSep) {
    if (value.a.empty()) {
        out += "[]";
        return;
    }
    out.push_back('[');
    std::string sep = itemSep;
    int child = level;
    if (opt.indent >= 0) {
        child = level + 1;
        const std::string nl = "\n" + std::string(static_cast<std::size_t>(opt.indent * child), ' ');
        sep = itemSep + nl;
        out += nl;
    }
    for (std::size_t i = 0; i < value.a.size(); ++i) {
        if (i) out += sep;
        encode(value.a[i], out, child, opt, itemSep);
    }
    if (opt.indent >= 0) out += "\n" + std::string(static_cast<std::size_t>(opt.indent * level), ' ');
    out.push_back(']');
}

void encodeObject(const PyJson &value, std::string &out, int level, const Dumps &opt, const std::string &itemSep) {
    if (value.o.empty()) {
        out += "{}";
        return;
    }
    std::vector<std::pair<PyJson, PyJson>> entries = value.o;
    if (opt.sortKeys) {
        for (const auto &entry : entries) {
            if (entry.first.kind != Kind::String)
                fail("NOT-PORTED: json.dumps sort_keys is implemented for string keys");
        }
        std::stable_sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.first.s < b.first.s; });
    }
    out.push_back('{');
    std::string sep = itemSep;
    int child = level;
    if (opt.indent >= 0) {
        child = level + 1;
        const std::string nl = "\n" + std::string(static_cast<std::size_t>(opt.indent * child), ' ');
        sep = itemSep + nl;
        out += nl;
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i) out += sep;
        out += quoteJson(keyText(entries[i].first, opt.allowNan), opt.ensureAscii);
        out += opt.keySep;
        encode(entries[i].second, out, child, opt, itemSep);
    }
    if (opt.indent >= 0) out += "\n" + std::string(static_cast<std::size_t>(opt.indent * level), ' ');
    out.push_back('}');
}

void encode(const PyJson &value, std::string &out, int level, const Dumps &opt, const std::string &itemSep) {
    if (level > 900) fail("RecursionError: maximum recursion depth exceeded while encoding a JSON object");
    switch (value.kind) {
    case Kind::Null:
        out += "null";
        return;
    case Kind::Bool:
        out += value.b ? "true" : "false";
        return;
    case Kind::Int:
        out += value.i;
        return;
    case Kind::Float:
        out += floatToken(value.f, opt.allowNan);
        return;
    case Kind::String:
        out += quoteJson(value.s, opt.ensureAscii);
        return;
    case Kind::Array:
        encodeList(value, out, level, opt, itemSep);
        return;
    case Kind::Object:
        encodeObject(value, out, level, opt, itemSep);
        return;
    }
}

PyJson fromEditJson(const fpk::editjson::Json &value) {
    using J = fpk::editjson::Json;
    switch (value.type) {
    case J::Type::Null:
        return pyNull();
    case J::Type::Bool:
        return pyBool(value.b);
    case J::Type::Number:
        if (!value.s.empty()) return pyInt(value.s);
        return pyFloat(value.n);
    case J::Type::String:
        return pyStr(value.s);
    case J::Type::Array: {
        std::vector<PyJson> items;
        items.reserve(value.a.size());
        for (const J &item : value.a) items.push_back(fromEditJson(item));
        return pyArr(std::move(items));
    }
    case J::Type::Object: {
        PyJson obj = pyObj({});
        for (const auto &item : value.o) obj.o.emplace_back(pyStr(item.first), fromEditJson(item.second));
        return obj;
    }
    }
    fail("NOT-PORTED: editjson value");
}

}  // namespace

std::string repr(double value) {
    if (std::isnan(value)) return "nan";
    if (std::isinf(value)) return std::signbit(value) ? "-inf" : "inf";
    return reprFinite(value);
}

std::string round(double number) { return roundIntegerText(number); }

double round(double number, int ndigits) { return roundFloat(number, ndigits); }

std::int64_t roundInt(double number) {
    const std::string text = roundIntegerText(number);
    std::int64_t out = 0;
    if (!fitsI64(text, out)) fail("OverflowError: Python int does not fit in int64");
    return out;
}

double median(const std::vector<double> &data) {
    if (data.empty()) fail("StatisticsError: no median for empty data");
    for (double value : data) {
        if (std::isnan(value)) fail("NOT-PORTED: statistics.median with NaN");
    }
    std::vector<double> ordered = data;
    std::stable_sort(ordered.begin(), ordered.end());
    const std::size_t n = ordered.size();
    if (n % 2 == 1) return ordered[n / 2];
    const double left = ordered[n / 2 - 1];
    const double right = ordered[n / 2];
    const double sum = left + right;
    return sum / 2.0;
}

PyJson pyNull() { return PyJson(); }

PyJson pyBool(bool value) {
    PyJson j;
    j.kind = Kind::Bool;
    j.b = value;
    return j;
}

PyJson pyInt(std::int64_t value) {
    PyJson j;
    j.kind = Kind::Int;
    if (value == 0) {
        j.i = "0";
        return j;
    }
    const bool neg = value < 0;
    unsigned long long mag;
    if (value == std::numeric_limits<std::int64_t>::min()) mag = 9223372036854775808ull;
    else mag = static_cast<unsigned long long>(neg ? -value : value);
    j.i = (neg ? "-" : "") + std::to_string(mag);
    return j;
}

PyJson pyInt(std::string decimal) {
    PyJson j;
    j.kind = Kind::Int;
    j.i = canonInt(std::move(decimal));
    return j;
}

PyJson pyFloat(double value) {
    PyJson j;
    j.kind = Kind::Float;
    j.f = value;
    return j;
}

PyJson pyStr(std::string value) {
    PyJson j;
    j.kind = Kind::String;
    j.s = std::move(value);
    return j;
}

PyJson pyArr(std::vector<PyJson> values) {
    PyJson j;
    j.kind = Kind::Array;
    j.a = std::move(values);
    return j;
}

PyJson pyObj(std::vector<std::pair<std::string, PyJson>> entries) {
    PyJson j;
    j.kind = Kind::Object;
    j.o.reserve(entries.size());
    for (auto &entry : entries) j.o.emplace_back(pyStr(std::move(entry.first)), std::move(entry.second));
    return j;
}

std::string dumps(const PyJson &value) { return dumps(value, Dumps()); }

std::string dumps(const PyJson &value, const Dumps &options) {
    Dumps opt = options;
    std::string item = opt.itemSep;
    if (!opt.hasSeparators && opt.indent >= 0) item = ",";
    if (opt.indent < -1) fail("ValueError: indent must be a non-negative int or None");
    std::string out;
    encode(value, out, 0, opt, item);
    return out;
}

double pyRound(double number, int ndigits) { return round(number, ndigits); }

std::int64_t pyRound(double number) { return roundInt(number); }

long long pyRoundInt(double number) { return roundInt(number); }

std::string pyRepr(double value) { return repr(value); }

fpk::editjson::Json jsonInt(long long value) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Number;
    out.n = static_cast<double>(value);
    out.s = pyInt(value).i;
    return out;
}

fpk::editjson::Json jsonFloat(double value) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Number;
    out.n = value;
    return out;
}

std::string jsonDumps(const fpk::editjson::Json &value, int indent) {
    Dumps opt;
    opt.indent = indent;
    return dumps(fromEditJson(value), opt);
}

}  // namespace fpk::edit
