/* Transcription of src/theory/scala.ts. Scala tuning files: ParseScl reads
 * .scl scales, ParseKbm reads .kbm keyboard mappings, TuningFromScala
 * combines them into the cents table a bellows::Tuning is built from.
 * Reference: the format descriptions shipped with Scala
 * (huygens-fokker.org/scala/scl_format.html).
 *
 * Text is a pointer and a length (or NUL-terminated), UTF-8, and is read
 * the way the TypeScript reads a JavaScript string: lines split at '\n'
 * with one '\r' before it dropped, JavaScript's whitespace (Unicode spaces
 * included) for trimming and token splitting, and every number read as
 * Number() reads it, '0x1B8' and '4.4e2' and all (core/jsnum.h).
 * The description comes back as a slice of the caller's text, so the text
 * must outlive the SclFile.
 *
 * Sizes are template parameters: SclFile<kMaxNotes>, KbmFile<kMaxKeys>,
 * ScalaTuning<kMaxDegrees>, 128 by default, which holds any keyboard. A
 * file the TypeScript accepts that does not fit is a kCapacity error;
 * every file the TypeScript rejects is rejected with the same ScalaError
 * its throw names, because pitches and entries past the capacity are
 * still read and checked.
 *
 * Values are `real`. In the double build the cents, the period and the
 * anchor are the TypeScript's; the only operations not exact by
 * construction are log2 (ratios) and pow (the anchor), which are the C
 * library's, as Math.log2 and Math.pow are V8's. The float build uses
 * tuning_detail::Log2Ratio, as Tuning::InitJi does, and fm::Exp2.
 * Nothing allocates. */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/theory/tuning.h"

#include "bellows/core/jsnum.h"

namespace bellows {

/* A slice of the caller's text: the description of an .scl file. */
struct TextSpan {
  const char* data = nullptr;
  int size = 0;
};

/* Where the TypeScript throws, these say which throw. The comments quote
 * its messages. The kCapacity codes are the C++ own: a file the
 * TypeScript accepts that does not fit the template sizes chosen. */
enum class ScalaError : uint8_t {
  kNone = 0,
  /* parseScl */
  kSclEofDescription, /* "unexpected end of file, expected description" */
  kSclEofCount,       /* "unexpected end of file, expected note count" */
  kSclBadCount,       /* "scl: invalid note count" */
  kSclShort,          /* "scl: expected N pitches, found M" */
  kSclBadCents,       /* "scl: invalid cents value" */
  kSclBadPitch,       /* "scl: cannot parse pitch" */
  kSclBadRatio,       /* "scl: invalid ratio" */
  kSclCapacity,       /* more pitches than kMaxNotes */
  /* parseKbm: end of file before each header field, in file order */
  kKbmEofMapSize,
  kKbmEofFirstNote,
  kKbmEofLastNote,
  kKbmEofMiddleNote,
  kKbmEofRefNote,
  kKbmEofRefFreq,
  kKbmEofOctaveDegree,
  /* parseKbm: a header field that is not an integer ("kbm: invalid ...") */
  kKbmBadMapSize,
  kKbmBadFirstNote,
  kKbmBadLastNote,
  kKbmBadMiddleNote,
  kKbmBadRefNote,
  kKbmBadOctaveDegree,
  kKbmNegativeMapSize, /* "kbm: map size must not be negative" */
  kKbmBadRefFreq,      /* "kbm: invalid reference frequency" */
  kKbmBadEntry,        /* "kbm: invalid mapping entry" */
  kKbmCapacity,        /* more keys than kMaxKeys, or an integer past int32 */
  /* tuningFromScala, then the Tuning constructor it calls */
  kNoNotes,         /* "scala: scale has no notes" */
  kBadPeriod,       /* "scala: period must be positive" */
  kOctaveNoCents,   /* "scala: formal octave of N degrees spans no cents" */
  kRefUnmapped,     /* "scala: reference note N is not mapped" */
  kTuningPeriod,    /* "Tuning: period must span a positive number of cents" */
  kTuningRefFreq,   /* "Tuning: reference frequency must be positive" */
  kTuningCents,     /* "Tuning: degree cents must be finite or NaN" */
  kTuningCapacity,  /* more degrees than kMaxDegrees */
};

/* An .scl scale. notes[size - 1] is the period. */
template <int kMaxNotes = 128>
struct SclFile {
  static_assert(kMaxNotes >= 1, "SclFile needs room for the period");
  TextSpan description;
  /* Listed pitches in cents, the implicit 1/1 not among them. */
  real notes[kMaxNotes];
  int size = 0;
};

/* A key the .kbm mapping leaves out, the TypeScript's null. */
inline constexpr int32_t kKbmUnmapped = INT32_MIN;

/* A .kbm keyboard mapping. */
template <int kMaxKeys = 128>
struct KbmFile {
  static_assert(kMaxKeys >= 1, "KbmFile needs room for one key");
  /* Keys per mapping repeat; 0 means linear. */
  int map_size = 0;
  int first_note = 0;
  int last_note = 127;
  /* Key mapped to scale degree 0. */
  int middle_note = 60;
  /* Key that sounds ref_freq. */
  int ref_note = 69;
  real ref_freq = 440.0_r;
  /* Scale degrees spanned by one mapping repeat (the formal octave). */
  int octave_degree = 0;
  /* map_size scale degrees, kKbmUnmapped for keys left out. */
  int32_t mapping[kMaxKeys];
};

/* What tuningFromScala hands Tuning.fromCents: a cents table aligned to
 * ref_index (the middle note), its period, and the frequency at ref_index
 * that puts the reference key on the reference frequency. */
template <int kMaxDegrees = 128>
struct ScalaTuning {
  static_assert(kMaxDegrees >= 1, "ScalaTuning needs room for one degree");
  /* NaN marks an unmapped key. */
  real degree_cents[kMaxDegrees];
  int size = 0;
  real period_cents = 1200.0_r;
  real ref_freq = 440.0_r;
  int ref_index = 69;

  /* Load into a bellows::Tuning. Its scalar type is read from the Tuning
   * itself, so this compiles whether tuning.h keeps float or moves to
   * real. False when the table does not fit. */
  template <class TuningT>
  bool ApplyTo(TuningT* t) const {
    using S = decltype(t->PeriodCents());
    constexpr int kCap = kMaxDegrees;
    S cents[kCap];
    if (t == nullptr || size < 1 || size > kCap) return false;
    for (int i = 0; i < size; ++i) cents[i] = static_cast<S>(degree_cents[i]);
    t->InitCents(cents, size, static_cast<S>(period_cents), static_cast<S>(ref_freq), ref_index);
    return t->Size() == size;
  }
};

namespace scala_detail {

/* The line reader: text.split(/\r?\n/), so every '\n' ends a line, one '\r'
 * before it is dropped, and the text after the last '\n' (possibly empty)
 * is a line too. */
class Lines {
 public:
  Lines(const char* text, int len) : s_(text), len_(text != nullptr && len > 0 ? len : 0) {}

  /* Next line, raw. False past the last. */
  bool Raw(const char** b, int* n) {
    if (done_) return false;
    int e = pos_;
    while (e < len_ && s_[e] != '\n') ++e;
    *b = s_ + pos_;
    if (e < len_) {
      *n = (e > pos_ && s_[e - 1] == '\r') ? e - 1 - pos_ : e - pos_;
      pos_ = e + 1;
    } else {
      *n = e - pos_;
      done_ = true;
    }
    return true;
  }

  /* Next line that is not a comment (first non-space '!'), raw. */
  bool NextRaw(const char** b, int* n) {
    while (Raw(b, n)) {
      if (!IsComment(*b, *n)) return true;
    }
    return false;
  }

  /* Next line that is neither a comment nor blank, trimmed. */
  bool Next(const char** b, int* n) {
    while (Raw(b, n)) {
      if (IsComment(*b, *n)) continue;
      jsnum::Trim(b, n);
      if (*n > 0) return true;
    }
    return false;
  }

 private:
  static bool IsComment(const char* b, int n) {
    int k;
    while ((k = jsnum::SpaceAt(b, n)) > 0) {
      b += k;
      n -= k;
    }
    return n > 0 && b[0] == '!';
  }

  const char* s_;
  int len_;
  int pos_ = 0;
  bool done_ = false;
};

/* line.split(/\s+/)[0] of a trimmed line: up to the first whitespace. */
inline int FirstToken(const char* b, int n) {
  int i = 0;
  while (i < n && jsnum::SpaceAt(b + i, n - i) == 0) ++i;
  return i;
}

inline double Log2(double x) { return log2(x); }
inline float Log2(float x) { return tuning_detail::Log2Ratio(x); }
/* Math.pow(2, x) is pow, and has to stay pow: clang rewrites pow(2.0, x)
 * as exp2(x), which rounds differently (measured: the anchor of 38 of the
 * parity rows one ulp off). Reading the base through a volatile keeps the
 * call what the TypeScript's is. */
inline double Pow2(double x) {
  volatile double two = 2.0;
  return pow(two, x);
}
inline float Pow2(float x) { return fm::Exp2(x); }

inline bool Finite(real v) { return v - v == 0.0_r; }

/* One .scl pitch line to cents. */
inline ScalaError PitchCents(const char* line, int len, real* cents) {
  const int t = FirstToken(line, len);
  bool point = false;
  for (int i = 0; i < t; ++i) point = point || line[i] == '.';
  if (point) {
    /* ^[+-]?(\d+\.\d*|\.\d+)$, then Number(token). */
    int i = (line[0] == '+' || line[0] == '-') ? 1 : 0;
    const int d0 = i;
    while (i < t && jsnum::IsDigit(line[i])) ++i;
    const int int_len = i - d0;
    if (i >= t || line[i] != '.') return ScalaError::kSclBadCents;
    ++i;
    const int f0 = i;
    while (i < t && jsnum::IsDigit(line[i])) ++i;
    if (i != t || (int_len == 0 && i == f0)) return ScalaError::kSclBadCents;
    *cents = jsnum::Number<real>(line, t);
    return ScalaError::kNone;
  }
  /* ^(\d+)(?:\/(\d+))?$, each side Number(). */
  int i = 0;
  while (i < t && jsnum::IsDigit(line[i])) ++i;
  const int num_len = i;
  if (num_len == 0) return ScalaError::kSclBadPitch;
  real den = 1.0_r;
  if (i < t) {
    if (line[i] != '/') return ScalaError::kSclBadPitch;
    const int d0 = ++i;
    while (i < t && jsnum::IsDigit(line[i])) ++i;
    if (i == d0 || i != t) return ScalaError::kSclBadPitch;
    den = jsnum::FromDecimal<real>(false, line + d0, i - d0, line, 0, 0);
  }
  const real num = jsnum::FromDecimal<real>(false, line, num_len, line, 0, 0);
  if (num <= 0.0_r || den <= 0.0_r) return ScalaError::kSclBadRatio;
  *cents = 1200.0_r * Log2(num / den);
  return ScalaError::kNone;
}

/* Number(firstToken(line)) as an integer field: Number.isInteger, then
 * int32 range (the C++ own limit). */
inline ScalaError IntField(const char* line, int len, ScalaError bad, int* out) {
  const real v = jsnum::Number<real>(line, FirstToken(line, len));
  if (!jsnum::IsInteger(v)) return bad;
  if (v < -2147483648.0_r || v >= 2147483648.0_r) return ScalaError::kKbmCapacity;
  *out = static_cast<int>(v);
  return ScalaError::kNone;
}

/* Cents of scale degree d in the periodic extension of the scale: degree
 * 0 is 1/1, degree size is one period up, negatives go down. */
template <int kMaxNotes>
inline real DegreeCents(const SclFile<kMaxNotes>& scl, int64_t d) {
  const int64_t s = scl.size;
  const real period = scl.notes[s - 1];
  int64_t oct = d / s;
  if (d % s != 0 && d < 0) --oct;
  const int64_t rem = d - oct * s;
  return static_cast<real>(oct) * period + (rem == 0 ? 0.0_r : scl.notes[rem - 1]);
}

}  // namespace scala_detail

/*
 * parseScl. Comment lines start with '!' (after any whitespace). The first
 * other line is the description, which may be blank and is returned
 * trimmed, as a slice of text. Then the note count, then one pitch per
 * non-blank line: a value with a '.' is cents, anything else is a ratio
 * ("3/2") or an integer ("2" is 2/1); text after the value is ignored.
 * Ratios go through log2 (libm's in the double build, so the cents are
 * the TypeScript's wherever the two libms agree; tuning_detail's own in
 * the float build). Cents are read as Number() reads them.
 */
template <int kMaxNotes>
inline ScalaError ParseScl(const char* text, int len, SclFile<kMaxNotes>* out) {
  scala_detail::Lines r(text, len);
  const char* b;
  int n;
  if (!r.NextRaw(&b, &n)) return ScalaError::kSclEofDescription;
  jsnum::Trim(&b, &n);
  out->description.data = b;
  out->description.size = n;
  if (!r.Next(&b, &n)) return ScalaError::kSclEofCount;
  const real count = jsnum::Number<real>(b, scala_detail::FirstToken(b, n));
  if (!jsnum::IsInteger(count) || count < 0.0_r) return ScalaError::kSclBadCount;
  /* The TypeScript reads count pitches before it can run out of lines; so
   * does this, storing what fits, so every file it rejects is rejected
   * here for the same reason. */
  /* A count past int32 runs out of lines long before it is reached. */
  const int64_t size = count >= 2147483648.0_r ? 2147483647 : static_cast<int64_t>(count);
  int64_t i = 0;
  for (; i < size; ++i) {
    if (!r.Next(&b, &n)) return ScalaError::kSclShort;
    real cents = 0.0_r;
    const ScalaError e = scala_detail::PitchCents(b, n, &cents);
    if (e != ScalaError::kNone) return e;
    if (i < kMaxNotes) out->notes[i] = cents;
  }
  if (size > kMaxNotes) return ScalaError::kSclCapacity;
  out->size = static_cast<int>(i);
  return ScalaError::kNone;
}

/*
 * parseKbm. Seven header lines (map size, first note, last note, middle
 * note, reference note, reference frequency, octave degree), then
 * map_size entries, each a scale degree or 'x' for an unmapped key.
 * Missing trailing entries are unmapped, per the format.
 */
template <int kMaxKeys>
inline ScalaError ParseKbm(const char* text, int len, KbmFile<kMaxKeys>* out) {
  using scala_detail::IntField;
  scala_detail::Lines r(text, len);
  const char* b;
  int n;
  ScalaError e;
  int map_size = 0;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofMapSize;
  if ((e = IntField(b, n, ScalaError::kKbmBadMapSize, &map_size)) != ScalaError::kNone) return e;
  if (map_size < 0) return ScalaError::kKbmNegativeMapSize;
  int first = 0, last = 0, middle = 0, ref = 0, octave = 0;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofFirstNote;
  if ((e = IntField(b, n, ScalaError::kKbmBadFirstNote, &first)) != ScalaError::kNone) return e;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofLastNote;
  if ((e = IntField(b, n, ScalaError::kKbmBadLastNote, &last)) != ScalaError::kNone) return e;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofMiddleNote;
  if ((e = IntField(b, n, ScalaError::kKbmBadMiddleNote, &middle)) != ScalaError::kNone) return e;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofRefNote;
  if ((e = IntField(b, n, ScalaError::kKbmBadRefNote, &ref)) != ScalaError::kNone) return e;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofRefFreq;
  const real freq = jsnum::Number<real>(b, scala_detail::FirstToken(b, n));
  if (!scala_detail::Finite(freq) || freq <= 0.0_r) return ScalaError::kKbmBadRefFreq;
  if (!r.Next(&b, &n)) return ScalaError::kKbmEofOctaveDegree;
  if ((e = IntField(b, n, ScalaError::kKbmBadOctaveDegree, &octave)) != ScalaError::kNone) return e;

  /* As in ParseScl: every entry the TypeScript reads is read and checked,
   * the ones that fit are stored. */
  int i = 0;
  for (; i < map_size; ++i) {
    if (!r.Next(&b, &n)) break;
    const int t = scala_detail::FirstToken(b, n);
    int32_t deg = kKbmUnmapped;
    if (!(t == 1 && (b[0] == 'x' || b[0] == 'X'))) {
      int v = 0;
      if ((e = IntField(b, n, ScalaError::kKbmBadEntry, &v)) != ScalaError::kNone) return e;
      if (v == kKbmUnmapped) return ScalaError::kKbmCapacity;
      deg = v;
    }
    if (i < kMaxKeys) out->mapping[i] = deg;
  }
  if (map_size > kMaxKeys) return ScalaError::kKbmCapacity;
  for (; i < map_size; ++i) out->mapping[i] = kKbmUnmapped;
  out->map_size = map_size;
  out->first_note = first;
  out->last_note = last;
  out->middle_note = middle;
  out->ref_note = ref;
  out->ref_freq = freq;
  out->octave_degree = octave;
  return ScalaError::kNone;
}

/* NUL-terminated forms. */
template <int kMaxNotes>
inline ScalaError ParseScl(const char* text, SclFile<kMaxNotes>* out) {
  int len = 0;
  if (text != nullptr) {
    while (text[len] != '\0') ++len;
  }
  return ParseScl(text, len, out);
}

template <int kMaxKeys>
inline ScalaError ParseKbm(const char* text, KbmFile<kMaxKeys>* out) {
  int len = 0;
  if (text != nullptr) {
    while (text[len] != '\0') ++len;
  }
  return ParseKbm(text, len, out);
}

/*
 * tuningFromScala: an .scl scale and an optional .kbm mapping (nullptr for
 * none) to the cents table, period and anchor a Tuning is built from.
 * Without a kbm, or with map size 0, the mapping is linear: successive
 * keys step through successive degrees, degree 0 on the middle note.
 * Defaults match Scala: middle note 60, reference note 69 at 440 Hz.
 * Unmapped keys are NaN. The kbm key range is not enforced.
 *
 * The anchor is ref_freq * 2^(-cents / 1200) through libm's pow in the
 * double build, Math.pow's role in the TypeScript, and fm::Exp2 in the
 * float build. The checks are the TypeScript's, in its order, including
 * the three the Tuning constructor makes.
 */
template <int kMaxNotes, int kMaxKeys, int kMaxDegrees>
inline ScalaError TuningFromScala(const SclFile<kMaxNotes>& scl, const KbmFile<kMaxKeys>* kbm,
                                  ScalaTuning<kMaxDegrees>* out) {
  using scala_detail::DegreeCents;
  if (scl.size < 1) return ScalaError::kNoNotes;
  if (!(scl.notes[scl.size - 1] > 0.0_r)) return ScalaError::kBadPeriod;

  const bool linear = kbm == nullptr || kbm->map_size == 0;
  const int middle = kbm != nullptr ? kbm->middle_note : 60;
  const int ref_note = kbm != nullptr ? kbm->ref_note : 69;
  const real ref_freq = kbm != nullptr ? kbm->ref_freq : 440.0_r;
  const int size = linear ? scl.size : kbm->map_size;
  const int octave_degree = linear ? (kbm != nullptr && kbm->octave_degree > 0 ? kbm->octave_degree : scl.size)
                                   : kbm->octave_degree;

  const real period = DegreeCents(scl, octave_degree);
  if (!(period > 0.0_r)) return ScalaError::kOctaveNoCents;
  if (size > kMaxDegrees) return ScalaError::kTuningCapacity;

  for (int i = 0; i < size; ++i) {
    const int32_t deg = linear ? i : kbm->mapping[i];
    out->degree_cents[i] = deg == kKbmUnmapped ? static_cast<real>(NAN) : DegreeCents(scl, deg);
  }

  /* Anchor so the reference key sounds ref_freq: its cents relative to the
   * middle note, through the periodic extension of the table. */
  const int64_t q = static_cast<int64_t>(ref_note) - middle;
  int64_t oct = q / size;
  if (q % size != 0 && q < 0) --oct;
  const real ref_rel = static_cast<real>(oct) * period + out->degree_cents[q - oct * size];
  if (!scala_detail::Finite(ref_rel)) return ScalaError::kRefUnmapped;
  const real anchor = ref_freq * scala_detail::Pow2(-ref_rel / 1200.0_r);

  /* The Tuning constructor's checks, in its order. */
  if (!scala_detail::Finite(period)) return ScalaError::kTuningPeriod;
  if (!scala_detail::Finite(anchor) || anchor <= 0.0_r) return ScalaError::kTuningRefFreq;
  for (int i = 0; i < size; ++i) {
    const real c = out->degree_cents[i];
    if (c == c && !scala_detail::Finite(c)) return ScalaError::kTuningCents;
  }
  out->size = size;
  out->period_cents = period;
  out->ref_freq = anchor;
  out->ref_index = middle;
  return ScalaError::kNone;
}

/* Without a kbm: the linear mapping, middle note 60, A 440 on key 69. */
template <int kMaxNotes, int kMaxDegrees>
inline ScalaError TuningFromScala(const SclFile<kMaxNotes>& scl, ScalaTuning<kMaxDegrees>* out) {
  return TuningFromScala(scl, static_cast<const KbmFile<1>*>(nullptr), out);
}

/* Straight to a bellows::Tuning, for the usual case. */
template <int kMaxNotes, int kMaxKeys, int kMaxDegrees>
inline ScalaError TuningFromScala(const SclFile<kMaxNotes>& scl, const KbmFile<kMaxKeys>* kbm,
                                  Tuning<kMaxDegrees>* tuning) {
  ScalaTuning<kMaxDegrees> st;
  const ScalaError e = TuningFromScala(scl, kbm, &st);
  if (e != ScalaError::kNone) return e;
  return st.ApplyTo(tuning) ? ScalaError::kNone : ScalaError::kTuningCapacity;
}

template <int kMaxNotes, int kMaxDegrees>
inline ScalaError TuningFromScala(const SclFile<kMaxNotes>& scl, Tuning<kMaxDegrees>* tuning) {
  return TuningFromScala(scl, static_cast<const KbmFile<1>*>(nullptr), tuning);
}

}  // namespace bellows
