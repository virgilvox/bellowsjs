/* Transcription of src/seq/time.ts. Musical time to beats.
 *
 * Everything resolves to BEATS, one beat being one quarter note. Meter
 * only matters for measures ('2m') and positions ('bar:beat:sixteenth');
 * plain note values are meter independent. ParseTime accepts what the
 * TypeScript's parseTime accepts and fails where it throws, with a
 * TimeError naming which throw:
 *
 *   number            beats, returned as is (ParseTimeValue)
 *   '2.5'             numeric text, beats
 *   '1n' '4n' '16n'   4 / n beats: '4n' = 1, '8n' = 0.5
 *   '4n.' or '4nd'    dotted, 1.5 times the plain value
 *   '8t'              triplet, two thirds of the plain value
 *   '2m'              measures: 2 * BeatsPerBar(meter), 4/4 by default
 *   '3/8'             a fraction of a whole note: (3 / 8) * 4 = 1.5
 *   '2:1:2'           ZERO-BASED bar:beat:sixteenth, so in 4/4
 *                     2 * 4 + 1 + 2 * 0.25 = 9.5; the last two fields
 *                     may be fractional
 *
 * Beats are `real`: in the double build every value is the TypeScript's
 * to the last bit, because each number in the text is rounded exactly as
 * parseFloat and parseInt round it (core/jsnum.h) and the
 * arithmetic after that is the same operations in the same order. The
 * float build rounds the same way to float.
 *
 * Text is a pointer and a length (or NUL-terminated), UTF-8. Whitespace
 * is trimmed as JavaScript's trim() does, Unicode spaces included. No
 * heap, no libm, no C library. */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"

#include "bellows/core/jsnum.h"

namespace bellows {

/* A written meter: num beats of 1/den notes. 6/8 is {6, 8}. Integers, as
 * meters are written; the TypeScript takes any number. */
struct Meter {
  int num = 4;
  int den = 4;
};

inline constexpr Meter kDefaultMeter = {4, 4};

/* Where the TypeScript throws, the C++ returns one of these. */
enum class TimeError : uint8_t {
  kNone = 0,
  kNonFinite,     /* "non-finite time value" */
  kZeroDivision,  /* "invalid note division": '0n' */
  kInvalidMeter,  /* "invalid meter": num or den not positive */
  kZeroDenominator, /* "zero denominator": '1/0' */
  kUnparseable,   /* "unparseable time value" */
};

inline bool ValidMeter(const Meter& m) { return m.num > 0 && m.den > 0; }

/* Quarter-note beats in one bar: 6/8 has 3, 3/4 has 3, 4/4 has 4, 7/8 has
 * 3.5. 0 for an invalid meter, where the TypeScript throws. The scalar is
 * a parameter so the transport can ask in its own time type. */
template <class S = real>
inline S BeatsPerBar(const Meter& m) {
  if (!ValidMeter(m)) return static_cast<S>(0);
  return static_cast<S>(m.num) * static_cast<S>(4) / static_cast<S>(m.den);
}

/* parseTime of a number: beats, as is, when finite. Named apart from the
 * text forms so a literal 0 is not ambiguous between them. */
inline TimeError ParseTimeValue(real value, real* beats) {
  if (!(value - value == 0.0_r)) return TimeError::kNonFinite;
  if (beats != nullptr) *beats = value;
  return TimeError::kNone;
}

namespace time_detail {

/* Scan \d+ from i; returns the end (i when there is none). */
inline int Digits(const char* s, int len, int i) {
  while (i < len && jsnum::IsDigit(s[i])) ++i;
  return i;
}

/* A \d+(?:\.\d+)? numeral at i. On a match, *end is past it and the parts
 * are recorded for jsnum::FromDecimal; the optional fraction is taken only
 * when a digit follows the point, as the regex backtracks. */
struct Numeral {
  int int_begin = 0, int_len = 0, frac_begin = 0, frac_len = 0;
  template <class Real>
  Real Value(const char* s) const {
    return jsnum::FromDecimal<Real>(false, s + int_begin, int_len, s + frac_begin, frac_len, 0);
  }
};

inline bool ScanNumeral(const char* s, int len, int i, Numeral* n, int* end) {
  const int e = Digits(s, len, i);
  if (e == i) return false;
  n->int_begin = i;
  n->int_len = e - i;
  n->frac_begin = e;
  n->frac_len = 0;
  *end = e;
  if (e < len && s[e] == '.') {
    const int f = Digits(s, len, e + 1);
    if (f > e + 1) {
      n->frac_begin = e + 1;
      n->frac_len = f - (e + 1);
      *end = f;
    }
  }
  return true;
}

}  // namespace time_detail

/*
 * parseTime of text: beats (quarter notes) from any form the TypeScript
 * accepts, tried in its order after trimming JavaScript whitespace:
 *
 *   '2.5' '-1'      a number of beats              ^-?\d+(?:\.\d+)?$
 *   '8n' '4t' '4n.' '4nd'  a note value, triplet two thirds, dotted 1.5x
 *   '2m' '0.5m'     measures of the meter
 *   '3/8'           a fraction of a whole note (4 beats)
 *   '2:1:2'         zero-based bar:beat:sixteenth in the meter
 *
 * Every number is read as parseFloat or parseInt reads it (core/jsnum.h),
 * so '0.1' is the browser's 0.1 and the arithmetic after it is the
 * TypeScript's, operation for operation. On failure *beats is untouched.
 */
inline TimeError ParseTime(const char* text, int len, real* beats, const Meter& meter = kDefaultMeter) {
  if (text == nullptr) return TimeError::kUnparseable;
  const char* s = text;
  int n = len;
  jsnum::Trim(&s, &n);
  using time_detail::Digits;
  using time_detail::Numeral;
  using time_detail::ScanNumeral;
  real out = 0.0_r;
  Numeral a, b, c;
  int end = 0;

  /* NUMERIC: ^-?\d+(?:\.\d+)?$, parseFloat. */
  {
    const bool neg = n > 0 && s[0] == '-';
    if (ScanNumeral(s, n, neg ? 1 : 0, &a, &end) && end == n) {
      out = jsnum::FromDecimal<real>(neg, s + a.int_begin, a.int_len, s + a.frac_begin, a.frac_len, 0);
      if (beats != nullptr) *beats = out;
      return TimeError::kNone;
    }
  }
  /* NOTATION: ^(\d+)(n|t)(\.|d)?$. */
  {
    const int e = Digits(s, n, 0);
    if (e > 0 && e < n && (s[e] == 'n' || s[e] == 't') &&
        (e + 1 == n || (e + 2 == n && (s[e + 1] == '.' || s[e + 1] == 'd')))) {
      const real div = jsnum::FromDecimal<real>(false, s, e, s, 0, 0);
      if (div == 0.0_r) return TimeError::kZeroDivision;
      out = 4.0_r / div;
      if (s[e] == 't') out *= 2.0_r / 3.0_r;
      if (e + 2 == n) out *= 1.5_r;
      if (beats != nullptr) *beats = out;
      return TimeError::kNone;
    }
  }
  /* MEASURES: ^(\d+(?:\.\d+)?)m$. */
  if (ScanNumeral(s, n, 0, &a, &end) && end + 1 == n && s[end] == 'm') {
    const real count = a.Value<real>(s);
    if (!ValidMeter(meter)) return TimeError::kInvalidMeter;
    out = count * BeatsPerBar<real>(meter);
    if (beats != nullptr) *beats = out;
    return TimeError::kNone;
  }
  /* FRACTION: ^(\d+)\/(\d+)$. */
  {
    const int e = Digits(s, n, 0);
    if (e > 0 && e < n && s[e] == '/') {
      const int f = Digits(s, n, e + 1);
      if (f > e + 1 && f == n) {
        const real den = jsnum::FromDecimal<real>(false, s + e + 1, f - e - 1, s, 0, 0);
        if (den == 0.0_r) return TimeError::kZeroDenominator;
        const real num = jsnum::FromDecimal<real>(false, s, e, s, 0, 0);
        out = (num / den) * 4.0_r;
        if (beats != nullptr) *beats = out;
        return TimeError::kNone;
      }
    }
  }
  /* POSITION: ^(\d+):(\d+(?:\.\d+)?):(\d+(?:\.\d+)?)$. */
  {
    const int e = Digits(s, n, 0);
    int e2 = 0;
    int e3 = 0;
    if (e > 0 && e < n && s[e] == ':' && ScanNumeral(s, n, e + 1, &b, &e2) && e2 < n && s[e2] == ':' &&
        ScanNumeral(s, n, e2 + 1, &c, &e3) && e3 == n) {
      const real bar = jsnum::FromDecimal<real>(false, s, e, s, 0, 0);
      const real beat = b.Value<real>(s);
      const real sixteenth = c.Value<real>(s);
      if (!ValidMeter(meter)) return TimeError::kInvalidMeter;
      out = bar * BeatsPerBar<real>(meter) + beat + sixteenth * 0.25_r;
      if (beats != nullptr) *beats = out;
      return TimeError::kNone;
    }
  }
  return TimeError::kUnparseable;
}

/* The same for a NUL-terminated string. */
inline TimeError ParseTime(const char* text, real* beats, const Meter& meter = kDefaultMeter) {
  int len = 0;
  if (text != nullptr) {
    while (text[len] != '\0') ++len;
  }
  return ParseTime(text, len, beats, meter);
}

}  // namespace bellows
