/* JavaScript's reading of numbers from text: the whitespace trim() and
 * split(/\s+/) use, and Number(), parseFloat() and parseInt() on the
 * forms these parsers accept, correctly rounded to float or double.
 *
 * Shared by theory/scala.h and seq/time.h (test/parity/theory2.mjs gates
 * both).
 *
 * Why not strtod: newlib's allocates (its bigints come from malloc), it is
 * several kilobytes, and its rounding is the C library's, where the point
 * here is the browser's. This is integer arithmetic only. A decimal is
 * read into a big integer of up to 40 significant digits, scaled by an
 * exact power of five, divided exactly when the exponent is negative, and
 * rounded once, ties to even, at the precision of the result (subnormals
 * included). Digits past the fortieth only set a sticky bit, which is
 * exact unless the input sits within 10^-40 of a rounding boundary, as
 * no hand-written or generated tuning or time value does. The big
 * integers are 36 words on the stack; parsing is a setup-time cost. */
#pragma once
#include <stdint.h>

#include "bellows/config.h"

namespace bellows {
namespace jsnum {

/* Byte length of the JavaScript whitespace or line terminator starting at
 * s (UTF-8), or 0: tab, LF, VT, FF, CR, space, U+00A0, U+1680,
 * U+2000..U+200A, U+2028, U+2029, U+202F, U+205F, U+3000, U+FEFF. */
inline int SpaceAt(const char* s, int len) {
  if (len <= 0) return 0;
  const unsigned char c = static_cast<unsigned char>(s[0]);
  if (c == 0x20 || (c >= 0x09 && c <= 0x0d)) return 1;
  if (len >= 2 && c == 0xc2 && static_cast<unsigned char>(s[1]) == 0xa0) return 2;
  if (len < 3) return 0;
  const unsigned char b1 = static_cast<unsigned char>(s[1]);
  const unsigned char b2 = static_cast<unsigned char>(s[2]);
  if (c == 0xe1 && b1 == 0x9a && b2 == 0x80) return 3;
  if (c == 0xe2 && b1 == 0x80 && ((b2 >= 0x80 && b2 <= 0x8a) || b2 == 0xa8 || b2 == 0xa9 || b2 == 0xaf)) return 3;
  if (c == 0xe2 && b1 == 0x81 && b2 == 0x9f) return 3;
  if (c == 0xe3 && b1 == 0x80 && b2 == 0x80) return 3;
  if (c == 0xef && b1 == 0xbb && b2 == 0xbf) return 3;
  return 0;
}

/* The same for whitespace ending at s[len - 1]. A UTF-8 lead byte cannot
 * be a continuation byte, so a match on the last two or three bytes is
 * the whole character. */
inline int SpaceBefore(const char* s, int len) {
  if (len >= 1 && SpaceAt(s + len - 1, 1) == 1) return 1;
  if (len >= 2 && SpaceAt(s + len - 2, 2) == 2) return 2;
  if (len >= 3 && SpaceAt(s + len - 3, 3) == 3) return 3;
  return 0;
}

/* String.prototype.trim, narrowing [*s, *s + *len). */
inline void Trim(const char** s, int* len) {
  int k;
  while ((k = SpaceAt(*s, *len)) > 0) {
    *s += k;
    *len -= k;
  }
  while ((k = SpaceBefore(*s, *len)) > 0) *len -= k;
}

inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }

/* Number.isInteger, without libm: finite, and either too large to have a
 * fraction or equal to its truncation. */
template <class Real>
inline bool IsInteger(Real v) {
  if (!(v - v == static_cast<Real>(0))) return false; /* NaN or infinite */
  const Real big = sizeof(Real) == sizeof(double) ? static_cast<Real>(4503599627370496.0) /* 2^52 */
                                                  : static_cast<Real>(8388608.0);        /* 2^23 */
  if (v >= big || v <= -big) return true;
  return static_cast<Real>(static_cast<int64_t>(v)) == v;
}

/* Unsigned integer of up to 36 32-bit words, little-endian. */
class Big {
 public:
  static constexpr int kWords = 36;

  void Set(uint32_t v) {
    n_ = 0;
    if (v != 0u) w_[n_++] = v;
  }
  bool IsZero() const { return n_ == 0; }

  /* this = this * m + a; false when it would not fit. */
  bool MulAdd(uint32_t m, uint32_t a) {
    uint64_t carry = a;
    for (int i = 0; i < n_; ++i) {
      const uint64_t t = static_cast<uint64_t>(w_[i]) * m + carry;
      w_[i] = static_cast<uint32_t>(t);
      carry = t >> 32;
    }
    if (carry != 0u) {
      if (n_ == kWords) return false;
      w_[n_++] = static_cast<uint32_t>(carry);
    }
    return true;
  }

  /* this <<= bits; false when it would not fit. */
  bool Shl(int bits) {
    if (n_ == 0 || bits <= 0) return true;
    const int words = bits >> 5;
    const int b = bits & 31;
    const int top = n_ + words + (b != 0 ? 1 : 0);
    if (top > kWords) return false;
    if (b == 0) {
      for (int i = n_ - 1; i >= 0; --i) w_[i + words] = w_[i];
    } else {
      w_[n_ + words] = 0u;
      for (int i = n_ - 1; i >= 0; --i) {
        w_[i + words + 1] |= w_[i] >> (32 - b);
        w_[i + words] = w_[i] << b;
      }
    }
    for (int i = 0; i < words; ++i) w_[i] = 0u;
    n_ = top;
    Normalize();
    return true;
  }

  void Shr1() {
    for (int i = 0; i < n_; ++i) {
      w_[i] >>= 1;
      if (i + 1 < n_) w_[i] |= w_[i + 1] << 31;
    }
    Normalize();
  }

  int BitLen() const {
    if (n_ == 0) return 0;
    int b = 0;
    for (uint32_t t = w_[n_ - 1]; t != 0u; t >>= 1) ++b;
    return (n_ - 1) * 32 + b;
  }

  /* Bits [lo, lo + count) as an integer, count <= 64. */
  uint64_t Bits(int lo, int count) const {
    uint64_t r = 0u;
    for (int i = 0; i < count; ++i) {
      const int pos = lo + i;
      const int wi = pos >> 5;
      if (pos >= 0 && wi < n_ && ((w_[wi] >> (pos & 31)) & 1u) != 0u) r |= static_cast<uint64_t>(1) << i;
    }
    return r;
  }

  /* Whether any bit below pos is set. */
  bool AnyBelow(int pos) const {
    for (int i = 0; i < n_ && i * 32 < pos; ++i) {
      const int keep = pos - i * 32;
      const uint32_t mask = keep >= 32 ? 0xffffffffu : ((1u << keep) - 1u);
      if ((w_[i] & mask) != 0u) return true;
    }
    return false;
  }

  static int Cmp(const Big& a, const Big& b) {
    if (a.n_ != b.n_) return a.n_ < b.n_ ? -1 : 1;
    for (int i = a.n_ - 1; i >= 0; --i) {
      if (a.w_[i] != b.w_[i]) return a.w_[i] < b.w_[i] ? -1 : 1;
    }
    return 0;
  }

  /* this -= b, for this >= b. */
  void Sub(const Big& b) {
    int64_t borrow = 0;
    for (int i = 0; i < n_; ++i) {
      int64_t t = static_cast<int64_t>(w_[i]) - borrow - (i < b.n_ ? static_cast<int64_t>(b.w_[i]) : 0);
      borrow = t < 0 ? 1 : 0;
      if (t < 0) t += static_cast<int64_t>(1) << 32;
      w_[i] = static_cast<uint32_t>(t);
    }
    Normalize();
  }

 private:
  void Normalize() {
    while (n_ > 0 && w_[n_ - 1] == 0u) --n_;
  }

  uint32_t w_[kWords];
  int n_ = 0;
};

/* IEEE layout of the two result types. */
template <int kBytes>
struct Format;
template <>
struct Format<4> {
  static constexpr int kP = 24, kEmin = -126, kEmax = 127, kBias = 127;
  static float Make(uint64_t bits) {
    union {
      uint32_t u;
      float f;
    } x;
    x.u = static_cast<uint32_t>(bits);
    return x.f;
  }
};
template <>
struct Format<8> {
  static constexpr int kP = 53, kEmin = -1022, kEmax = 1023, kBias = 1023;
  static double Make(uint64_t bits) {
    union {
      uint64_t u;
      double f;
    } x;
    x.u = bits;
    return x.f;
  }
};

/* q holds kP + 3 significant bits of the value, leading bit at binary
 * exponent binexp, and sticky says whether anything nonzero lies below
 * them. Round once to the result's grid (coarser in the subnormal range),
 * ties to even, and assemble. */
template <class Real>
inline Real Finish(bool negative, uint64_t q, int binexp, bool sticky) {
  using F = Format<sizeof(Real)>;
  const int drop = 3 + (binexp < F::kEmin ? F::kEmin - binexp : 0);
  uint64_t mant = 0u;
  if (drop < 64) {
    mant = q >> drop;
    const uint64_t rem = q & ((static_cast<uint64_t>(1) << drop) - 1u);
    const uint64_t half = static_cast<uint64_t>(1) << (drop - 1);
    if (rem > half || (rem == half && (sticky || (mant & 1u) != 0u))) ++mant;
  }
  uint64_t bits;
  if (binexp >= F::kEmin) {
    if (mant == (static_cast<uint64_t>(1) << F::kP)) {
      mant >>= 1;
      ++binexp;
    }
    if (binexp > F::kEmax) {
      bits = static_cast<uint64_t>(2 * F::kEmax + 1) << (F::kP - 1); /* all-ones exponent: infinity */
    } else {
      bits = (static_cast<uint64_t>(binexp + F::kBias) << (F::kP - 1)) |
             (mant & ((static_cast<uint64_t>(1) << (F::kP - 1)) - 1u));
    }
  } else {
    bits = mant; /* subnormal, or the smallest normal when rounding carried into it */
  }
  if (negative) bits |= static_cast<uint64_t>(1) << (sizeof(Real) * 8 - 1);
  return F::Make(bits);
}

template <class Real>
inline Real Signed(bool negative, Real v) {
  return negative ? -v : v;
}

/* m * 10^e10 (plus a sliver when sticky), m holding `digits` digits. */
template <class Real>
inline Real Scale(bool negative, const Big& m, int digits, int e10, bool sticky) {
  using F = Format<sizeof(Real)>;
  constexpr int kW = F::kP + 3;
  if (m.IsZero()) return Signed(negative, static_cast<Real>(0));
  const int lead = digits + e10 - 1; /* the value is in [10^lead, 10^(lead + 1)) */
  if (lead > 310) return Signed(negative, static_cast<Real>(INFINITY));
  if (lead < -330) return Signed(negative, static_cast<Real>(0));
  uint64_t q;
  int binexp;
  if (e10 >= 0) {
    Big n = m;
    for (int i = 0; i < e10; ++i) n.MulAdd(5u, 0u);
    const int len = n.BitLen();
    binexp = len - 1 + e10;
    if (len > kW) {
      q = n.Bits(len - kW, kW);
      if (n.AnyBelow(len - kW)) sticky = true;
    } else {
      q = n.Bits(0, len) << (kW - len);
    }
  } else {
    const int k = -e10;
    Big den;
    den.Set(1u);
    for (int i = 0; i < k; ++i) den.MulAdd(5u, 0u);
    Big num = m;
    const int s = kW - (num.BitLen() - den.BitLen());
    if (s >= 0) {
      num.Shl(s);
    } else {
      den.Shl(-s);
    }
    /* num / den lies in (2^(kW - 1), 2^(kW + 1)): restoring division for
     * kW + 1 quotient bits, the remainder only as a sticky bit. */
    Big t = den;
    t.Shl(kW);
    q = 0u;
    for (int j = kW; j >= 0; --j) {
      if (Big::Cmp(num, t) >= 0) {
        num.Sub(t);
        q |= static_cast<uint64_t>(1) << j;
      }
      t.Shr1();
    }
    if (!num.IsZero()) sticky = true;
    int len = 0;
    for (uint64_t x = q; x != 0u; x >>= 1) ++len;
    binexp = len - 1 - s - k;
    if (len > kW) {
      if ((q & 1u) != 0u) sticky = true;
      q >>= 1;
    }
  }
  return Finish<Real>(negative, q, binexp, sticky);
}

/* The value of an unsigned decimal numeral, int_len integer digits then
 * frac_len fraction digits (either may be 0), times 10^exp10, as Number()
 * and parseFloat() round it. */
template <class Real>
inline Real FromDecimal(bool negative, const char* int_digits, int int_len, const char* frac_digits,
                        int frac_len, int exp10) {
  constexpr int kMaxDigits = 40;
  Big m;
  m.Set(0u);
  int kept = 0;
  int e10 = exp10;
  bool sticky = false;
  for (int i = 0; i < int_len; ++i) {
    const uint32_t d = static_cast<uint32_t>(int_digits[i] - '0');
    if (kept == 0 && d == 0u) continue;
    if (kept < kMaxDigits) {
      m.MulAdd(10u, d);
      ++kept;
    } else {
      if (d != 0u) sticky = true;
      ++e10;
    }
  }
  for (int i = 0; i < frac_len; ++i) {
    const uint32_t d = static_cast<uint32_t>(frac_digits[i] - '0');
    if (kept == 0 && d == 0u) {
      --e10;
      continue;
    }
    if (kept < kMaxDigits) {
      m.MulAdd(10u, d);
      ++kept;
      --e10;
    } else if (d != 0u) {
      sticky = true;
    }
  }
  return Scale<Real>(negative, m, kept, e10, sticky);
}

/* A 0x, 0o or 0b literal's digits, log2_radix bits each. */
template <class Real>
inline Real FromRadix(const char* digits, int len, int log2_radix) {
  using F = Format<sizeof(Real)>;
  constexpr int kW = F::kP + 3;
  Big n;
  n.Set(0u);
  for (int i = 0; i < len; ++i) {
    const char c = digits[i];
    const uint32_t d = static_cast<uint32_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    if (!n.MulAdd(1u << log2_radix, d)) return static_cast<Real>(INFINITY); /* past 2^1152 */
  }
  if (n.IsZero()) return static_cast<Real>(0);
  const int bitlen = n.BitLen();
  uint64_t q;
  bool sticky = false;
  if (bitlen > kW) {
    q = n.Bits(bitlen - kW, kW);
    sticky = n.AnyBelow(bitlen - kW);
  } else {
    q = n.Bits(0, bitlen) << (kW - bitlen);
  }
  return Finish<Real>(false, q, bitlen - 1, sticky);
}

/* Number(text): StringToNumber over the StringNumericLiteral grammar.
 * Surrounding whitespace is ignored and the empty string is 0; then an
 * optionally signed decimal (digits, a point, an exponent, or Infinity),
 * or an unsigned 0x, 0o or 0b integer. Anything else is NaN. */
template <class Real>
inline Real Number(const char* s, int len) {
  Trim(&s, &len);
  if (len == 0) return static_cast<Real>(0);
  if (len >= 2 && s[0] == '0') {
    const char p = static_cast<char>(s[1] | 0x20);
    const int log2_radix = p == 'x' ? 4 : p == 'o' ? 3 : p == 'b' ? 1 : 0;
    if (log2_radix != 0) {
      if (len == 2) return static_cast<Real>(NAN);
      for (int i = 2; i < len; ++i) {
        const char c = s[i];
        const char lc = static_cast<char>(c | 0x20);
        const bool ok = log2_radix == 4 ? (IsDigit(c) || (lc >= 'a' && lc <= 'f'))
                        : log2_radix == 3 ? (c >= '0' && c <= '7')
                                          : (c == '0' || c == '1');
        if (!ok) return static_cast<Real>(NAN);
      }
      return FromRadix<Real>(s + 2, len - 2, log2_radix);
    }
  }
  int i = 0;
  bool negative = false;
  if (s[0] == '+' || s[0] == '-') {
    negative = s[0] == '-';
    ++i;
  }
  static const char kInfinity[] = "Infinity";
  if (len - i == 8) {
    bool inf = true;
    for (int k = 0; k < 8; ++k) inf = inf && s[i + k] == kInfinity[k];
    if (inf) return Signed(negative, static_cast<Real>(INFINITY));
  }
  const int int_begin = i;
  while (i < len && IsDigit(s[i])) ++i;
  const int int_len = i - int_begin;
  int frac_begin = i;
  int frac_len = 0;
  if (i < len && s[i] == '.') {
    frac_begin = ++i;
    while (i < len && IsDigit(s[i])) ++i;
    frac_len = i - frac_begin;
  }
  if (int_len == 0 && frac_len == 0) return static_cast<Real>(NAN);
  int exp10 = 0;
  if (i < len && (s[i] == 'e' || s[i] == 'E')) {
    ++i;
    bool eneg = false;
    if (i < len && (s[i] == '+' || s[i] == '-')) {
      eneg = s[i] == '-';
      ++i;
    }
    const int e_begin = i;
    while (i < len && IsDigit(s[i])) {
      if (exp10 < 100000) exp10 = exp10 * 10 + (s[i] - '0'); /* past any finite value either way */
      ++i;
    }
    if (i == e_begin) return static_cast<Real>(NAN);
    if (eneg) exp10 = -exp10;
  }
  if (i != len) return static_cast<Real>(NAN);
  return FromDecimal<Real>(negative, s + int_begin, int_len, s + frac_begin, frac_len, exp10);
}

}  // namespace jsnum
}  // namespace bellows
