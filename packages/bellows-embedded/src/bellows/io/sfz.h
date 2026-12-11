/*
 * Transcription of src/io/sfz.ts: the SFZ instrument definition parser.
 *
 * Everything parseSfz does, in its order: lines split on CR, LF or CRLF,
 * // comments, #include through a caller resolver, #define with eager
 * substitution (longest name first, each name replacing in the output of
 * the one before), the control/global/master/group/region hierarchy with
 * its resets, default_path, note names (c4 = 60), every opcode the
 * TypeScript interprets with its defaults, and the rest kept verbatim. The
 * hostile-input bounds are the same six options with the same defaults,
 * counted the same way, and they fail with the same errors.
 *
 * TEXT IN MEMORY, NOTHING ALLOCATED. The SFZ text and every included text
 * stay where the caller has them (flash, or a buffer an SD card was read
 * into) and must outlive the regions, because values are Text spans into
 * them. The only copies are the lines a #define expanded, which have no
 * other home: they go to the caller's arena, and the substitution runs in
 * the caller's scratch. Regions and unknown opcodes go to caller arrays;
 * scopes and the define table are fixed arrays in the Parser, sized by its
 * template arguments. A storage limit reached is its own error (kRegionsFull
 * and the rest), never a TypeScript one.
 *
 * TEXT IS UTF-8, as a browser's file.text() decodes it. Where the
 * TypeScript sees UTF-16, this reads the same thing in bytes: JavaScript's
 * whitespace (trim, \s, \S) includes NBSP, the U+2000 spaces, U+2028/9,
 * U+3000 and the BOM, and is matched here as those UTF-8 sequences; lengths
 * the bounds count are UTF-16 units, so a character outside the BMP counts
 * two; a leading BOM is skipped, as TextDecoder drops it. For valid UTF-8
 * every region is the TypeScript's, its strings re-encoded. Invalid bytes
 * pass through raw where the decoder would have put U+FFFD.
 *
 * NUMBERS are JavaScript's Number() and parseInt(), read by core/jsnum.h:
 * decimal with an exponent, 0x, 0o and 0b integers, Infinity (refused as
 * not finite), no separators, correctly rounded in integer arithmetic, with
 * no strtod (newlib's allocates). Values are rounded to double, the
 * TypeScript's number, then stored as real: in the double build the
 * TypeScript's values exactly, in the float build those values rounded once.
 */
#pragma once
#include <stdint.h>
#include <string.h>

#include "bellows/config.h"
#include "bellows/core/jsnum.h"

namespace bellows {
namespace sfz {

/* A span of text: a pointer and a length, never NUL terminated. */
struct Text {
  const char* ptr = nullptr;
  uint32_t len = 0;
};

enum class Error : uint8_t {
  kOk = 0,
  kNestingTooDeep,    // 'sfz: #include nesting too deep'
  kTotalInput,        // 'sfz: total input exceeds N characters'
  kNoResolver,        // 'sfz: #include "<value>" but no resolver was provided'
  kTooManyIncludes,   // 'sfz: more than N #include directives'
  kIncludeFailed,     // the resolver had no text for <value> (the TypeScript throws from it)
  kTooManyDefines,    // 'sfz: more than N #define directives'
  kExpansionTooLong,  // 'sfz: #define expansion of <what> exceeds N characters'
  kExpansionTotal,    // 'sfz: #define expansion totals more than N characters'
  kInvalidNote,       // 'sfz: invalid note value "<value>" for <what>'
  kInvalidNumber,     // 'sfz: invalid numeric value "<value>" for <what>'
  kUnknownLoopMode,   // 'sfz: unknown loop_mode "<value>"'
  kRegionsFull,       // storage: the region array
  kOthersFull,        // storage: the unknown opcode array
  kScopeFull,         // storage: one header's opcodes past kScopeCapacity
  kDefineTableFull,   // storage: #defines past kDefineCapacity
  kArenaFull,         // storage: expanded lines past the arena
  kScratchFull,       // storage: one expansion past half the scratch
  kIncludeStackFull,  // storage: #include nesting past kIncludeStack
};

enum class LoopMode : uint8_t { kUnset = 0, kNoLoop, kOneShot, kLoopContinuous, kLoopSustain };

/* Amplitude envelope, times in seconds, sustain in percent. */
struct Envelope {
  real delay = 0.0_r, attack = 0.0_r, hold = 0.0_r, decay = 0.0_r, sustain = 100.0_r, release = 0.0_r;
};

/* An opcode as written: name in its source case (compare with NameIs), value trimmed. */
struct Opcode {
  Text name;
  Text value;
};

/*
 * SfzRegion with every header's opcodes inherited (global < master < group
 * < region). The TypeScript's nullable fields carry a has_ flag. The sample
 * path is two spans, the default_path in force at the <region> header and
 * the sample opcode, which SamplePath joins with backslashes turned to
 * slashes, the string the TypeScript builds.
 */
struct Region {
  Text sample_dir;
  Text sample;
  real lokey = 0.0_r, hikey = 127.0_r, pitch_keycenter = 60.0_r;
  real lovel = 0.0_r, hivel = 127.0_r;
  LoopMode loop_mode = LoopMode::kUnset;
  bool has_loop_start = false, has_loop_end = false;
  real loop_start = 0.0_r, loop_end = 0.0_r;
  real offset = 0.0_r;       // frames
  real tune = 0.0_r;         // cents
  real transpose = 0.0_r;    // semitones
  real volume = 0.0_r;       // dB
  real pan = 0.0_r;          // -100 .. 100
  real amp_veltrack = 100.0_r;
  Envelope ampeg;
  real seq_length = 1.0_r, seq_position = 1.0_r;
  real lorand = 0.0_r, hirand = 1.0_r;
  real group = 0.0_r, off_by = 0.0_r;
  bool has_sw_lokey = false, has_sw_hikey = false, has_sw_last = false;
  bool has_sw_down = false, has_sw_up = false, has_sw_default = false;
  real sw_lokey = 0.0_r, sw_hikey = 0.0_r, sw_last = 0.0_r, sw_down = 0.0_r, sw_up = 0.0_r, sw_default = 0.0_r;
  /* region.other: Storage::other[other_first .. other_first + other_count) */
  uint32_t other_first = 0, other_count = 0;
};

/* SfzParseOptions, with the TypeScript's defaults. */
struct Options {
  uint32_t max_include_depth = 16;
  uint32_t max_expanded_length = 65536;
  uint32_t max_total_expanded = 16u * 1024u * 1024u;
  uint32_t max_defines = 1024;
  uint32_t max_includes = 1024;
  uint32_t max_total_input = 8u * 1024u * 1024u;
  /* resolveInclude: set *text to the file at path and return true, or
   * return false when there is none. The text must outlive the regions. */
  bool (*resolve_include)(void* context, Text path, Text* text) = nullptr;
  void* context = nullptr;
};

/* The caller's memory for one parse. */
struct Storage {
  Region* regions = nullptr;
  uint32_t region_capacity = 0;
  Opcode* other = nullptr;
  uint32_t other_capacity = 0;
  /* expanded lines and #define values, alive as long as the regions */
  char* arena = nullptr;
  uint32_t arena_capacity = 0;
  /* working space for one expansion, used as two halves */
  char* scratch = nullptr;
  uint32_t scratch_capacity = 0;
};

/* What a parse produced, and on failure what it failed on. */
struct Result {
  Error error = Error::kOk;
  Text what;   // the opcode or define name the message names
  Text value;  // the value or include path the message quotes
  uint32_t region_count = 0;
  uint32_t other_count = 0;
  uint32_t include_calls = 0;  // resolver calls made
};

namespace detail {

inline uint8_t U(char c) { return static_cast<uint8_t>(c); }
inline char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

/* Bytes of the JavaScript whitespace character starting at p, 0 if none
 * (jsnum::SpaceAt, which looks at three bytes at most). */
inline uint32_t SpaceAt(const char* p, const char* end) {
  const intptr_t n = end - p;
  return static_cast<uint32_t>(jsnum::SpaceAt(p, n < 3 ? static_cast<int>(n) : 3));
}

/* The same, for a whitespace character ending just before p. */
inline uint32_t SpaceBefore(const char* begin, const char* p) {
  const intptr_t n = p - begin;
  const int k = n < 3 ? static_cast<int>(n) : 3;
  return static_cast<uint32_t>(jsnum::SpaceBefore(p - k, k));
}

/* String.prototype.trim */
inline Text Trim(Text t) {
  const char* a = t.ptr;
  const char* b = t.ptr + t.len;
  for (uint32_t k; a < b && (k = SpaceAt(a, b)) > 0;) a += k;
  for (uint32_t k; b > a && (k = SpaceBefore(a, b)) > 0;) b -= k;
  return Text{a, static_cast<uint32_t>(b - a)};
}

/* text.length of the UTF-16 string this UTF-8 decodes to */
inline uint32_t Utf16Units(const char* p, uint32_t n) {
  uint32_t u = 0;
  for (uint32_t i = 0; i < n; ++i) {
    const uint8_t c = U(p[i]);
    if ((c & 0xc0) != 0x80) ++u;
    if (c >= 0xf0) ++u;
  }
  return u;
}

inline bool Eq(Text t, const char* s) {
  uint32_t i = 0;
  for (; i < t.len; ++i) {
    if (s[i] == 0 || t.ptr[i] != s[i]) return false;
  }
  return s[i] == 0;
}
/* t lowercased (ASCII) equals s, which is lowercase */
inline bool EqLower(Text t, const char* s) {
  uint32_t i = 0;
  for (; i < t.len; ++i) {
    if (s[i] == 0 || Lower(t.ptr[i]) != s[i]) return false;
  }
  return s[i] == 0;
}
inline bool EqLower(Text a, Text b) {
  if (a.len != b.len) return false;
  for (uint32_t i = 0; i < a.len; ++i) {
    if (Lower(a.ptr[i]) != Lower(b.ptr[i])) return false;
  }
  return true;
}
inline bool Same(Text a, Text b) { return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0); }

/* [A-Za-z0-9_$], the opcode and define name class */
inline bool IsNameChar(char ch) {
  const uint8_t c = U(ch);
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$';
}
inline bool IsWordChar(char c) { return c != '$' && IsNameChar(c); }
inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }

/* Number(value) for an opcode value, which line() has trimmed already. */
inline bool JsNumber(Text t, double* out) {
  *out = jsnum::Number<double>(t.ptr, static_cast<int>(t.len));
  return *out == *out;
}

inline constexpr int8_t kNoteSemitones[7] = {9, 11, 0, 2, 4, 5, 7};  // a b c d e f g

/* sfzNoteValue: a MIDI number or a note name like c4, f#3, eb2. */
inline bool NoteValue(Text t, double* out) {
  const char* p = t.ptr;
  const uint32_t n = t.len;
  /* /^-?\d+$/ and parseInt */
  {
    uint32_t i = n > 0 && p[0] == '-' ? 1u : 0u;
    uint32_t d = i;
    while (d < n && IsDigit(p[d])) ++d;
    if (d == n && d > i) {
      *out = jsnum::FromDecimal<double>(i == 1, p + i, static_cast<int>(n - i), nullptr, 0, 0);
      return true;
    }
  }
  /* /^([a-g])(#|b)?(-?\d+)$/ on the lowercased value */
  if (n < 2) return false;
  const char letter = Lower(p[0]);
  if (letter < 'a' || letter > 'g') return false;
  uint32_t i = 1;
  int acc = 0;
  if (p[i] == '#') {
    acc = 1;
    ++i;
  } else if (Lower(p[i]) == 'b') {
    acc = -1;
    ++i;
  }
  const bool minus = i < n && p[i] == '-';
  if (minus) ++i;
  const uint32_t digits = i;
  while (i < n && IsDigit(p[i])) ++i;
  if (i != n || i == digits) return false;
  const double octave = jsnum::FromDecimal<double>(minus, p + digits, static_cast<int>(n - digits), nullptr, 0, 0);
  *out = ((octave + 1.0) * 12.0 + kNoteSemitones[letter - 'a']) + acc;
  return true;
}

/* One '<header>' or one 'name=' on a line: tokenizeLine's tokens. */
struct Token {
  uint32_t start = 0;
  bool header = false;
  Text text;           // the header's inside, or the opcode name
  uint32_t value = 0;  // index just past '='
};

/* tokenizeLine, one token per call, linear in the line as the TypeScript's
 * scanner is: gt is carried so repeated '<' never rescans. */
struct Tokenizer {
  const char* s;
  uint32_t n, i = 0;
  int64_t gt;
  Tokenizer(const char* text, uint32_t len) : s(text), n(len) { gt = Find('>', 0); }
  int64_t Find(char c, uint32_t from) const {
    for (uint32_t k = from; k < n; ++k) {
      if (s[k] == c) return k;
    }
    return -1;
  }
  bool Next(Token* t) {
    while (i < n) {
      const char c = s[i];
      if (c == '<') {
        while (gt != -1 && gt <= static_cast<int64_t>(i)) gt = Find('>', static_cast<uint32_t>(gt) + 1u);
        if (gt != -1) {
          t->start = i;
          t->header = true;
          t->text = Text{s + i + 1, static_cast<uint32_t>(gt) - i - 1u};
          i = static_cast<uint32_t>(gt) + 1u;
          return true;
        }
        ++i;
        continue;
      }
      if (IsNameChar(c)) {
        uint32_t j = i + 1;
        while (j < n && IsNameChar(s[j])) ++j;
        if (j < n && s[j] == '=') {
          t->start = i;
          t->header = false;
          t->text = Text{s + i, j - i};
          t->value = j + 1;
          i = j + 1;
          return true;
        }
        i = j;
        continue;
      }
      ++i;
    }
    return false;
  }
};

}  // namespace detail

/* region.sample as the TypeScript builds it: default_path then the sample
 * opcode, backslashes as slashes. Writes up to capacity bytes and returns
 * the full length, so a short buffer can be detected. */
inline uint32_t SamplePath(const Region& r, char* dst, uint32_t capacity) {
  uint32_t o = 0;
  const Text parts[2] = {r.sample_dir, r.sample};
  for (const Text& t : parts) {
    for (uint32_t i = 0; i < t.len; ++i, ++o) {
      if (o < capacity) dst[o] = t.ptr[i] == '\\' ? '/' : t.ptr[i];
    }
  }
  return o;
}

/* true when the opcode's name, lowercased, is s */
inline bool NameIs(const Opcode& op, const char* s) { return detail::EqLower(op.name, s); }

/*
 * The parser. kScopeCapacity opcodes per header level, kDefineCapacity
 * #defines, kIncludeStack texts open at once (the top level and its
 * nested includes): 5.9 KB at the defaults on a 32-bit part.
 */
template <int kScopeCapacity = 64, int kDefineCapacity = 64, int kIncludeStack = 17>
class Parser {
 public:
  /* parseSfz. The result's counts say how much of storage was filled. */
  Result Parse(Text text, const Options& opt, const Storage& st) {
    opt_ = opt;
    st_ = st;
    res_ = Result();
    total_input_ = total_expanded_ = 0;
    include_count_ = 0;
    arena_used_ = 0;
    n_defines_ = 0;
    for (int s = 0; s < kScopes; ++s) n_scope_[s] = 0;
    scope_ = kGlobal;
    pending_ = false;
    default_path_ = Text();
    pending_default_path_ = Text();
    sp_ = 0;
    Error e = Push(text, 0);
    if (e == Error::kOk) e = Run();
    if (e == Error::kOk) e = FinalizeRegion();
    res_.error = e;
    return res_;
  }

 private:
  enum : int { kGlobal = 0, kMaster, kGroup, kRegion, kScopes, kDiscard = kScopes };

  struct Define {
    Text name, value;
    uint32_t value_units;
  };
  struct Cursor {
    Text text;
    uint32_t pos;
    uint32_t depth;
  };

  Error Fail(Error e, Text what, Text value) {
    res_.what = what;
    res_.value = value;
    return e;
  }

  /* feed()'s entry checks for one text */
  Error Push(Text t, uint32_t depth) {
    if (depth > opt_.max_include_depth) return Error::kNestingTooDeep;
    if (t.len >= 3 && detail::U(t.ptr[0]) == 0xef && detail::U(t.ptr[1]) == 0xbb && detail::U(t.ptr[2]) == 0xbf) {
      t.ptr += 3;
      t.len -= 3;
    }
    total_input_ += detail::Utf16Units(t.ptr, t.len);
    if (total_input_ > opt_.max_total_input) return Error::kTotalInput;
    if (sp_ >= kIncludeStack) return Error::kIncludeStackFull;
    stack_[sp_++] = Cursor{t, 0, depth};
    return Error::kOk;
  }

  Error Run() {
    while (sp_ > 0) {
      Cursor& c = stack_[sp_ - 1];
      if (c.pos > c.text.len) {
        --sp_;
        continue;
      }
      /* text.split(/\r\n?|\n/) */
      const char* s = c.text.ptr;
      const uint32_t n = c.text.len;
      uint32_t e = c.pos;
      while (e < n && s[e] != '\r' && s[e] != '\n') ++e;
      const Text line{s + c.pos, e - c.pos};
      c.pos = e == n ? n + 1 : (s[e] == '\r' && e + 1 < n && s[e + 1] == '\n' ? e + 2 : e + 1);
      const uint32_t depth = c.depth;
      const Error err = Line(line, depth);
      if (err != Error::kOk) return err;
    }
    return Error::kOk;
  }

  /* one line of feed() */
  Error Line(Text raw, uint32_t depth) {
    using namespace detail;
    Text line = raw;
    for (uint32_t i = 0; i + 1 < raw.len; ++i) {
      if (raw.ptr[i] == '/' && raw.ptr[i + 1] == '/') {
        line.len = i;
        break;
      }
    }
    if (Trim(line).len == 0) return Error::kOk;
    Text path;
    if (MatchInclude(line, &path)) {
      if (!opt_.resolve_include) return Fail(Error::kNoResolver, Text(), path);
      if (++include_count_ > opt_.max_includes) return Error::kTooManyIncludes;
      Text inc;
      ++res_.include_calls;
      if (!opt_.resolve_include(opt_.context, path, &inc)) return Fail(Error::kIncludeFailed, Text(), path);
      return Push(inc, depth + 1);
    }
    Text name, value;
    if (MatchDefine(line, &name, &value)) {
      int found = -1;
      for (int k = 0; k < n_defines_; ++k) {
        if (Same(defines_[k].name, name)) found = k;
      }
      if (found < 0 && static_cast<uint32_t>(n_defines_) >= opt_.max_defines) return Error::kTooManyDefines;
      Text sub;
      uint32_t units;
      Error e = Substitute(value, &sub, &units);
      if (e != Error::kOk) return e;
      if (found >= 0) {
        defines_[found].value = sub;
        defines_[found].value_units = units;
        return Error::kOk;
      }
      if (n_defines_ >= kDefineCapacity) return Error::kDefineTableFull;
      defines_[n_defines_] = Define{name, sub, units};
      /* longest first, a new name after every name as long as it, which is
       * the stable sort of Map insertion order the TypeScript does per line */
      int at = n_defines_;
      while (at > 0 && defines_[order_[at - 1]].name.len < name.len) {
        order_[at] = order_[at - 1];
        --at;
      }
      order_[at] = static_cast<uint16_t>(n_defines_);
      ++n_defines_;
      return Error::kOk;
    }
    Text sub;
    uint32_t units;
    Error e = Substitute(line, &sub, &units);
    if (e != Error::kOk) return e;
    return Tokens(sub);
  }

  /* /^\s*#include\s+"([^"]*)"\s*$/ */
  static bool MatchInclude(Text t, Text* path) {
    using namespace detail;
    const char* p = t.ptr;
    const char* end = p + t.len;
    for (uint32_t k; p < end && (k = SpaceAt(p, end)) > 0;) p += k;
    if (end - p < 8 || memcmp(p, "#include", 8) != 0) return false;
    p += 8;
    if (p >= end || SpaceAt(p, end) == 0) return false;
    for (uint32_t k; p < end && (k = SpaceAt(p, end)) > 0;) p += k;
    if (p >= end || *p != '"') return false;
    const char* q = p + 1;
    while (q < end && *q != '"') ++q;
    if (q >= end) return false;
    *path = Text{p + 1, static_cast<uint32_t>(q - p - 1)};
    for (++q; q < end;) {
      const uint32_t k = SpaceAt(q, end);
      if (k == 0) return false;
      q += k;
    }
    return true;
  }

  /* /^\s*#define\s+(\$\w+)\s+(\S+)\s*$/ */
  static bool MatchDefine(Text t, Text* name, Text* value) {
    using namespace detail;
    const char* p = t.ptr;
    const char* end = p + t.len;
    for (uint32_t k; p < end && (k = SpaceAt(p, end)) > 0;) p += k;
    if (end - p < 7 || memcmp(p, "#define", 7) != 0) return false;
    p += 7;
    if (p >= end || SpaceAt(p, end) == 0) return false;
    for (uint32_t k; p < end && (k = SpaceAt(p, end)) > 0;) p += k;
    if (p >= end || *p != '$') return false;
    const char* n0 = p++;
    while (p < end && IsWordChar(*p)) ++p;
    if (p - n0 < 2) return false;
    *name = Text{n0, static_cast<uint32_t>(p - n0)};
    if (p >= end || SpaceAt(p, end) == 0) return false;
    for (uint32_t k; p < end && (k = SpaceAt(p, end)) > 0;) p += k;
    const char* v0 = p;
    while (p < end && SpaceAt(p, end) == 0) ++p;
    if (p == v0) return false;
    *value = Text{v0, static_cast<uint32_t>(p - v0)};
    for (uint32_t k; p < end;) {
      if ((k = SpaceAt(p, end)) == 0) return false;
      p += k;
    }
    return true;
  }

  /*
   * substitute(): each define name, longest first, replaced in the output of
   * the last, priced before it is built. A text that expands is copied into
   * the arena, the only place it can live as long as the regions.
   */
  Error Substitute(Text in, Text* out, uint32_t* units) {
    using namespace detail;
    *out = in;
    bool dollar = false;
    for (uint32_t i = 0; i < in.len && !dollar; ++i) dollar = in.ptr[i] == '$';
    if (n_defines_ == 0 || !dollar) {
      *units = Utf16Units(in.ptr, in.len);
      return Error::kOk;
    }
    Text cur = in;
    int64_t cur_units = Utf16Units(in.ptr, in.len);
    const uint32_t half = st_.scratch_capacity / 2u;
    int which = 0;
    bool expanded = false;
    for (int k = 0; k < n_defines_; ++k) {
      const Define& d = defines_[order_[k]];
      uint32_t hits = 0;
      for (uint32_t i = 0; i + d.name.len <= cur.len;) {
        if (memcmp(cur.ptr + i, d.name.ptr, d.name.len) == 0) {
          ++hits;
          i += d.name.len;
        } else {
          ++i;
        }
      }
      if (hits == 0) continue;
      const int64_t grown = cur_units + static_cast<int64_t>(hits) * (static_cast<int64_t>(d.value_units) - d.name.len);
      if (grown > static_cast<int64_t>(opt_.max_expanded_length)) return Fail(Error::kExpansionTooLong, d.name, Text());
      char* dst = st_.scratch ? st_.scratch + (which ? half : 0u) : nullptr;
      which ^= 1;
      uint32_t o = 0;
      for (uint32_t i = 0; i < cur.len;) {
        if (i + d.name.len <= cur.len && memcmp(cur.ptr + i, d.name.ptr, d.name.len) == 0) {
          if (!dst || d.value.len > half - o) return Error::kScratchFull;
          memcpy(dst + o, d.value.ptr, d.value.len);
          o += d.value.len;
          i += d.name.len;
        } else {
          if (!dst || o >= half) return Error::kScratchFull;
          dst[o++] = cur.ptr[i++];
        }
      }
      cur = Text{dst, o};
      cur_units = grown;
      expanded = true;
    }
    *units = static_cast<uint32_t>(cur_units);
    if (!expanded) return Error::kOk;
    total_expanded_ += static_cast<uint64_t>(cur_units);
    if (total_expanded_ > opt_.max_total_expanded) return Error::kExpansionTotal;
    if (!st_.arena || cur.len > st_.arena_capacity - arena_used_) return Error::kArenaFull;
    char* a = st_.arena + arena_used_;
    memcpy(a, cur.ptr, cur.len);
    arena_used_ += cur.len;
    *out = Text{a, cur.len};
    return Error::kOk;
  }

  /* line(): a value runs from its '=' to the start of the next token */
  Error Tokens(Text text) {
    using namespace detail;
    Tokenizer tz(text.ptr, text.len);
    Token cur, next;
    bool have = tz.Next(&cur);
    while (have) {
      const bool more = tz.Next(&next);
      Error e;
      if (cur.header) {
        e = Header(Trim(cur.text));
      } else {
        const uint32_t to = more ? next.start : text.len;
        e = SetOpcode(cur.text, Trim(Text{text.ptr + cur.value, to - cur.value}));
      }
      if (e != Error::kOk) return e;
      cur = next;
      have = more;
    }
    return Error::kOk;
  }

  Error Header(Text name) {
    using detail::EqLower;
    Error e = FinalizeRegion();
    if (e != Error::kOk) return e;
    if (EqLower(name, "control")) {
      /* the control scope is written and never read */
      scope_ = kDiscard;
    } else if (EqLower(name, "global")) {
      n_scope_[kGlobal] = n_scope_[kMaster] = n_scope_[kGroup] = 0;
      scope_ = kGlobal;
    } else if (EqLower(name, "master")) {
      n_scope_[kMaster] = n_scope_[kGroup] = 0;
      scope_ = kMaster;
    } else if (EqLower(name, "group")) {
      n_scope_[kGroup] = 0;
      scope_ = kGroup;
    } else if (EqLower(name, "region")) {
      n_scope_[kRegion] = 0;
      pending_ = true;
      pending_default_path_ = default_path_;
      scope_ = kRegion;
    } else {
      /* curve, effect and unknown headers: parsed, contents discarded */
      scope_ = kDiscard;
    }
    return Error::kOk;
  }

  Error SetOpcode(Text name, Text value) {
    if (detail::EqLower(name, "default_path")) {
      default_path_ = value;
      return Error::kOk;
    }
    if (scope_ == kDiscard) return Error::kOk;
    sfz::Opcode* s = scope_ops_[scope_];
    int& n = n_scope_[scope_];
    for (int i = 0; i < n; ++i) {
      if (detail::EqLower(s[i].name, name)) {
        s[i].value = value;
        return Error::kOk;
      }
    }
    if (n >= kScopeCapacity) return Error::kScopeFull;
    s[n++] = sfz::Opcode{name, value};
    return Error::kOk;
  }

  /* the merged map's value for a name: the most specific scope's */
  const sfz::Opcode* Lookup(const char* lower) const {
    for (int s = kRegion; s >= kGlobal; --s) {
      for (int i = 0; i < n_scope_[s]; ++i) {
        if (detail::EqLower(scope_ops_[s][i].name, lower)) return &scope_ops_[s][i];
      }
    }
    return nullptr;
  }

  /* finalizeRegion and buildRegion */
  Error FinalizeRegion() {
    using namespace detail;
    if (!pending_) return Error::kOk;
    pending_ = false;
    const sfz::Opcode* sample = Lookup("sample");
    /* a region with no sample cannot play: dropped, its opcodes unread */
    if (!sample || sample->value.len == 0) return Error::kOk;
    Region r;
    r.sample_dir = pending_default_path_;
    r.sample = sample->value;
    r.other_first = res_.other_count;
    Error e;
    /* key applies first so lokey, hikey and pitch_keycenter can override it */
    if (const sfz::Opcode* key = Lookup("key")) {
      real k;
      if ((e = Note(*key, &k)) != Error::kOk) return e;
      r.lokey = r.hikey = r.pitch_keycenter = k;
    }
    /* new Map([...global, ...master, ...group, ...pending]): a name sits where
     * it first appears and carries the most specific value */
    for (int s = kGlobal; s <= kRegion; ++s) {
      for (int i = 0; i < n_scope_[s]; ++i) {
        const Text name = scope_ops_[s][i].name;
        bool earlier = false;
        for (int t = kGlobal; t < s && !earlier; ++t) {
          for (int j = 0; j < n_scope_[t] && !earlier; ++j) earlier = EqLower(scope_ops_[t][j].name, name);
        }
        if (earlier) continue;
        sfz::Opcode op = scope_ops_[s][i];
        for (int t = kRegion; t > s; --t) {
          bool hit = false;
          for (int j = 0; j < n_scope_[t]; ++j) {
            if (EqLower(scope_ops_[t][j].name, name)) {
              op.value = scope_ops_[t][j].value;
              hit = true;
              break;
            }
          }
          if (hit) break;
        }
        if ((e = Apply(op, &r)) != Error::kOk) return e;
      }
    }
    r.other_count = res_.other_count - r.other_first;
    if (res_.region_count >= st_.region_capacity) return Error::kRegionsFull;
    st_.regions[res_.region_count++] = r;
    return Error::kOk;
  }

  Error Note(const sfz::Opcode& op, real* out) {
    double v;
    if (!detail::NoteValue(op.value, &v)) return Fail(Error::kInvalidNote, op.name, op.value);
    *out = static_cast<real>(v);
    return Error::kOk;
  }

  Error Num(const sfz::Opcode& op, real* out) {
    double v;
    if (op.value.len == 0 || !detail::JsNumber(op.value, &v) || !(v - v == 0.0)) {
      return Fail(Error::kInvalidNumber, op.name, op.value);
    }
    *out = static_cast<real>(v);
    return Error::kOk;
  }

  Error Apply(const sfz::Opcode& op, Region* r) {
    using detail::EqLower;
    const Text n = op.name;
    if (EqLower(n, "sample") || EqLower(n, "key")) return Error::kOk;
    if (EqLower(n, "lokey")) return Note(op, &r->lokey);
    if (EqLower(n, "hikey")) return Note(op, &r->hikey);
    if (EqLower(n, "pitch_keycenter")) return Note(op, &r->pitch_keycenter);
    if (EqLower(n, "lovel")) return Num(op, &r->lovel);
    if (EqLower(n, "hivel")) return Num(op, &r->hivel);
    if (EqLower(n, "loop_mode") || EqLower(n, "loopmode")) {
      static const char* const kModes[4] = {"no_loop", "one_shot", "loop_continuous", "loop_sustain"};
      for (int m = 0; m < 4; ++m) {
        if (detail::Eq(op.value, kModes[m])) {
          r->loop_mode = static_cast<LoopMode>(m + 1);
          return Error::kOk;
        }
      }
      return Fail(Error::kUnknownLoopMode, Text(), op.value);
    }
    if (EqLower(n, "loop_start") || EqLower(n, "loopstart")) {
      r->has_loop_start = true;
      return Num(op, &r->loop_start);
    }
    if (EqLower(n, "loop_end") || EqLower(n, "loopend")) {
      r->has_loop_end = true;
      return Num(op, &r->loop_end);
    }
    if (EqLower(n, "offset")) return Num(op, &r->offset);
    if (EqLower(n, "tune")) return Num(op, &r->tune);
    if (EqLower(n, "transpose")) return Num(op, &r->transpose);
    if (EqLower(n, "volume")) return Num(op, &r->volume);
    if (EqLower(n, "pan")) return Num(op, &r->pan);
    if (EqLower(n, "amp_veltrack")) return Num(op, &r->amp_veltrack);
    if (EqLower(n, "ampeg_delay")) return Num(op, &r->ampeg.delay);
    if (EqLower(n, "ampeg_attack")) return Num(op, &r->ampeg.attack);
    if (EqLower(n, "ampeg_hold")) return Num(op, &r->ampeg.hold);
    if (EqLower(n, "ampeg_decay")) return Num(op, &r->ampeg.decay);
    if (EqLower(n, "ampeg_sustain")) return Num(op, &r->ampeg.sustain);
    if (EqLower(n, "ampeg_release")) return Num(op, &r->ampeg.release);
    if (EqLower(n, "seq_length")) return Num(op, &r->seq_length);
    if (EqLower(n, "seq_position")) return Num(op, &r->seq_position);
    if (EqLower(n, "lorand")) return Num(op, &r->lorand);
    if (EqLower(n, "hirand")) return Num(op, &r->hirand);
    if (EqLower(n, "group")) return Num(op, &r->group);
    if (EqLower(n, "off_by")) return Num(op, &r->off_by);
    if (EqLower(n, "sw_lokey")) return (r->has_sw_lokey = true, Note(op, &r->sw_lokey));
    if (EqLower(n, "sw_hikey")) return (r->has_sw_hikey = true, Note(op, &r->sw_hikey));
    if (EqLower(n, "sw_last")) return (r->has_sw_last = true, Note(op, &r->sw_last));
    if (EqLower(n, "sw_down")) return (r->has_sw_down = true, Note(op, &r->sw_down));
    if (EqLower(n, "sw_up")) return (r->has_sw_up = true, Note(op, &r->sw_up));
    if (EqLower(n, "sw_default")) return (r->has_sw_default = true, Note(op, &r->sw_default));
    /* r.other[name] = value on a plain object: '__proto__' is the prototype
     * setter, which ignores a string, so the TypeScript keeps nothing */
    if (EqLower(n, "__proto__")) return Error::kOk;
    if (res_.other_count >= st_.other_capacity) return Error::kOthersFull;
    st_.other[res_.other_count++] = op;
    return Error::kOk;
  }

  Options opt_;
  Storage st_;
  Result res_;
  uint64_t total_input_ = 0, total_expanded_ = 0;
  uint32_t include_count_ = 0, arena_used_ = 0;
  sfz::Opcode scope_ops_[kScopes][kScopeCapacity];
  int n_scope_[kScopes] = {};
  int scope_ = kGlobal;
  bool pending_ = false;
  Text default_path_, pending_default_path_;
  Define defines_[kDefineCapacity];
  uint16_t order_[kDefineCapacity] = {};
  int n_defines_ = 0;
  Cursor stack_[kIncludeStack];
  int sp_ = 0;
};

}  // namespace sfz
}  // namespace bellows
