/*
 * Transcription of src/io/midifile.ts: Standard MIDI File read and write,
 * and toScore.
 *
 * Parsing is parseMidi's: formats 0, 1 and 2, running status, sysex, the
 * tempo, time signature, track name and end of track meta events, every
 * other meta event kept as its raw payload, alien chunks skipped, the event
 * budget counted across the whole file, and every malformed input refused
 * at the point and with the error the TypeScript refuses it. Writing is
 * writeMidi's, byte for byte: explicit status bytes, a stable sort by tick,
 * an end of track appended when missing, and the same masks on every field.
 *
 * NO FILE IN RAM, NO EVENT ARRAY REQUIRED. The parser reads through a
 * Source (any type with `uint32_t Size() const` and `bool Read(uint32_t
 * offset, uint8_t* dst, uint32_t n) const`), and the event stream comes out
 * one event at a time:
 *
 *   midifile::Header h;
 *   uint64_t pos;
 *   midifile::ParseHeader(src, &h, &pos);
 *   uint32_t begin, end;
 *   bool found;
 *   midifile::NextTrack(src, &pos, &found, &begin, &end);
 *   midifile::TrackReader<Src> r;
 *   r.Init(&src, begin, end, true);
 *   midifile::Event ev;
 *   while (!r.AtEnd() && r.Next(&ev) == midifile::Error::kOk) play(ev);
 *
 * which is what a player on a board wants: one reader per track, merged by
 * tick, nothing stored. Parse() is parseMidi in one call, built on the same
 * reader, into a caller's fixed array of events; it walks the whole file and
 * reports the first error the TypeScript would throw.
 *
 * Text, meta and sysex payloads are Spans, an offset and a length into the
 * source, never copied. Ticks are 64-bit: a JavaScript number holds the sum
 * of a million 28-bit deltas exactly, and a uint32 would wrap.
 */
#pragma once
#include <stdint.h>
#include <string.h>

#include "bellows/config.h"

namespace bellows {
namespace midifile {

enum class Error : uint8_t {
  kOk = 0,
  kRead,               // the Source failed a read
  kMissingHeader,      // 'midi: missing MThd header'
  kHeaderTooShort,     // 'midi: MThd too short'
  kUnknownFormat,      // 'midi: unknown format N'
  kSmpte,              // 'midi: SMPTE time division is not supported'
  kZeroDivision,       // 'midi: zero ticks per quarter'
  kTruncatedChunk,     // 'midi: truncated chunk'
  kTrackCount,         // 'midi: expected N tracks, found M'
  kMaxEvents,          // 'midi: event count exceeds maxEvents'
  kUnexpectedEnd,      // 'midi: unexpected end of data'
  kTruncatedVlq,       // 'midi: truncated VLQ'
  kVlqTooLong,         // 'midi: VLQ longer than 4 bytes'
  kInvalidDataByte,    // 'midi: invalid data byte 0x.. in channel message'
  kNoRunningStatus,    // 'midi: data byte with no running status'
  kUnexpectedStatus,   // 'midi: unexpected status byte 0x..'
  kBadTicksPerQuarter, // write: 'midi: invalid ticks per quarter'
  kNoTracks,           // write: 'midi: no tracks'
  kVlqRange,           // write: 'midi: VLQ out of range'
  kCapacity,           // a caller array or buffer too small
};

/* MidiFileEvent's type, in the union's order. */
enum class Type : uint8_t {
  kNoteOn = 0,
  kNoteOff,
  kKeyPressure,
  kControlChange,
  kProgramChange,
  kChannelPressure,
  kPitchBend,
  kTempo,
  kTimeSignature,
  kTrackName,
  kEndOfTrack,
  kMeta,
  kSysex,
};

/* Bytes in the source: an offset and a length. */
struct Span {
  uint32_t offset = 0;
  uint32_t length = 0;
};

/*
 * One MidiFileEvent. Plain fields, read per type as the TypeScript's data
 * object is named:
 *
 *   kNoteOn, kNoteOff   data1 note,        data2 velocity
 *   kKeyPressure        data1 note,        data2 value
 *   kControlChange      data1 controller,  data2 value
 *   kProgramChange      data1 program
 *   kChannelPressure    data1 value
 *   kPitchBend          value, the raw 14-bit bend, centre 8192
 *   kTempo              value, microseconds per quarter
 *   kTimeSignature      data1 numerator, value denominator (2^dd),
 *                       data2 clocksPerClick, data3 thirtySecondsPerQuarter
 *   kTrackName          bytes, the text (one char per byte, as ascii() reads)
 *   kMeta               data1 metaType, bytes the payload
 *   kSysex              bytes the payload
 */
struct Event {
  uint64_t tick = 0;
  Span bytes;
  uint32_t value = 0;
  Type type = Type::kEndOfTrack;
  uint8_t channel = 0;
  uint8_t data1 = 0, data2 = 0, data3 = 0;
};

struct Options {
  /* note on with velocity 0 becomes note off */
  bool velocity_zero_is_note_off = true;
  /* parseMidi's DEFAULT_MAX_EVENTS, across the whole file */
  uint32_t max_events = 1000000;
};

struct Header {
  uint16_t format = 0;
  uint16_t track_count = 0;
  uint16_t ticks_per_quarter = 0;
};

/* One parsed MTrk: events [first, first + count) of Parse's array, from
 * bytes [begin, end) of the source. */
struct Track {
  uint32_t first = 0, count = 0;
  uint32_t begin = 0, end = 0;
};

/* A Source over bytes in memory. */
struct Memory {
  const uint8_t* data = nullptr;
  uint32_t length = 0;
  uint32_t Size() const { return data ? length : 0u; }
  bool Read(uint32_t offset, uint8_t* dst, uint32_t n) const {
    if (!data || offset > length || n > length - offset) return false;
    memcpy(dst, data + offset, n);
    return true;
  }
};

/* ---------------------------------------------------------------- */
/* Variable-length quantities                                        */
/* ---------------------------------------------------------------- */

/* encodeVlq: writes 1 to 4 bytes and returns how many, or 0 for a value
 * past 0x0fffffff (the TypeScript throws 'VLQ out of range'). */
inline int EncodeVlq(uint32_t value, uint8_t out[4]) {
  if (value > 0x0fffffffu) return 0;
  int n = 1;
  for (uint32_t v = value >> 7; v > 0; v >>= 7) ++n;
  for (int i = n - 1, s = 0; i >= 0; --i, s += 7) {
    out[i] = static_cast<uint8_t>(((value >> s) & 0x7fu) | (i == n - 1 ? 0u : 0x80u));
  }
  return n;
}

/* decodeVlq over bytes [0, length) from offset. */
inline Error DecodeVlq(const uint8_t* bytes, uint32_t length, uint32_t offset, uint32_t* value, uint32_t* next) {
  uint32_t v = 0, i = offset;
  for (int n = 0; n < 4; ++n) {
    if (i >= length) return Error::kTruncatedVlq;
    const uint8_t b = bytes[i++];
    v = (v << 7) | (b & 0x7fu);
    if ((b & 0x80u) == 0) {
      *value = v;
      *next = i;
      return Error::kOk;
    }
  }
  return Error::kVlqTooLong;
}

namespace detail {

/* ByteReader over [pos, end) of a Source, through a small read-ahead block
 * so an SD card is not asked for one byte at a time. */
template <class Src>
class Reader {
 public:
  void Init(const Src* src, uint64_t pos, uint64_t end) {
    src_ = src;
    pos_ = pos;
    end_ = end;
    have_ = 0;
  }
  const Src* Source() const { return src_; }
  uint64_t Pos() const { return pos_; }
  uint64_t End() const { return end_; }
  bool AtEnd() const { return pos_ >= end_; }
  void Skip(uint64_t n) { pos_ += n; }

  Error U8(uint8_t* b) {
    Error e = Peek(b);
    if (e == Error::kOk) ++pos_;
    return e;
  }
  Error Peek(uint8_t* b) {
    if (pos_ >= end_) return Error::kUnexpectedEnd;
    if (!(pos_ >= base_ && pos_ < base_ + have_)) {
      const uint64_t left = end_ - pos_;
      have_ = static_cast<uint32_t>(left < sizeof buf_ ? left : sizeof buf_);
      base_ = pos_;
      if (!src_->Read(static_cast<uint32_t>(pos_), buf_, have_)) {
        have_ = 0;
        return Error::kRead;
      }
    }
    *b = buf_[pos_ - base_];
    return Error::kOk;
  }
  /* channel message data byte: the high bit must be clear */
  Error U7(uint8_t* b) {
    Error e = U8(b);
    if (e != Error::kOk) return e;
    return *b > 0x7f ? Error::kInvalidDataByte : Error::kOk;
  }
  /* decodeVlq on the reader's bytes, so it stops at end with 'truncated VLQ' */
  Error Vlq(uint32_t* value) {
    uint32_t v = 0;
    for (int n = 0; n < 4; ++n) {
      if (pos_ >= end_) return Error::kTruncatedVlq;
      uint8_t b;
      Error e = U8(&b);
      if (e != Error::kOk) return e;
      v = (v << 7) | (b & 0x7fu);
      if ((b & 0x80u) == 0) {
        *value = v;
        return Error::kOk;
      }
    }
    return Error::kVlqTooLong;
  }
  /* bytes(n): the span, checked against end, then skipped */
  Error Bytes(uint32_t n, Span* out) {
    if (pos_ + n > end_) return Error::kUnexpectedEnd;
    out->offset = static_cast<uint32_t>(pos_);
    out->length = n;
    pos_ += n;
    return Error::kOk;
  }

 private:
  const Src* src_ = nullptr;
  uint64_t pos_ = 0, end_ = 0, base_ = 0;
  uint32_t have_ = 0;
  uint8_t buf_[32] = {};
};

inline bool Tag(const uint8_t* p, const char* t) { return p[0] == t[0] && p[1] == t[1] && p[2] == t[2] && p[3] == t[3]; }
inline uint32_t Be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

/*
 * A stable sort in place, no allocation: Go's sort.Stable (insertion sort
 * over blocks of 20, then SymMerge with rotations). O(n log n) compares,
 * linear for input already in order, recursion depth O(log n). writeMidi
 * and toScore both rely on Array.prototype.sort being stable.
 */
template <class T>
inline void Swap(T* d, uint32_t i, uint32_t j) {
  T t = d[i];
  d[i] = d[j];
  d[j] = t;
}
template <class T, class Less>
inline void InsertionSort(T* d, uint32_t a, uint32_t b, Less& less) {
  for (uint32_t i = a + 1; i < b; ++i) {
    for (uint32_t j = i; j > a && less(d[j], d[j - 1]); --j) Swap(d, j, j - 1);
  }
}
template <class T>
inline void SwapRange(T* d, uint32_t a, uint32_t b, uint32_t n) {
  for (uint32_t i = 0; i < n; ++i) Swap(d, a + i, b + i);
}
template <class T>
inline void Rotate(T* d, uint32_t a, uint32_t m, uint32_t b) {
  uint32_t i = m - a, j = b - m;
  while (i != j) {
    if (i > j) {
      SwapRange(d, m - i, m, j);
      i -= j;
    } else {
      SwapRange(d, m - i, m + j - i, i);
      j -= i;
    }
  }
  SwapRange(d, m - i, m, i);
}
template <class T, class Less>
inline void SymMerge(T* d, uint32_t a, uint32_t m, uint32_t b, Less& less) {
  if (m - a == 1) {
    uint32_t i = m, j = b;
    while (i < j) {
      const uint32_t h = i + (j - i) / 2;
      if (less(d[h], d[a])) i = h + 1;
      else j = h;
    }
    for (uint32_t k = a; k + 1 < i; ++k) Swap(d, k, k + 1);
    return;
  }
  if (b - m == 1) {
    uint32_t i = a, j = m;
    while (i < j) {
      const uint32_t h = i + (j - i) / 2;
      if (!less(d[m], d[h])) i = h + 1;
      else j = h;
    }
    for (uint32_t k = m; k > i; --k) Swap(d, k, k - 1);
    return;
  }
  const uint32_t mid = a + (b - a) / 2;
  const uint32_t n = mid + m;
  uint32_t start, r;
  if (m > mid) {
    start = n - b;
    r = mid;
  } else {
    start = a;
    r = m;
  }
  const uint32_t p = n - 1;
  while (start < r) {
    const uint32_t c = start + (r - start) / 2;
    if (!less(d[p - c], d[c])) start = c + 1;
    else r = c;
  }
  const uint32_t end = n - start;
  if (start < m && m < end) Rotate(d, start, m, end);
  if (a < start && start < mid) SymMerge(d, a, start, mid, less);
  if (mid < end && end < b) SymMerge(d, mid, end, b, less);
}
template <class T, class Less>
inline void StableSort(T* d, uint32_t n, Less less) {
  const uint32_t block = 20;
  uint32_t a = 0;
  for (; n - a >= block; a += block) InsertionSort(d, a, a + block, less);
  InsertionSort(d, a, n, less);
  for (uint32_t bs = block; bs < n; bs *= 2) {
    a = 0;
    for (; n - a >= 2 * bs; a += 2 * bs) SymMerge(d, a, a + bs, a + 2 * bs, less);
    if (n - a > bs) SymMerge(d, a, a + bs, n, less);
    if (bs > n / 2) break;
  }
}

/* Output bytes that count past the end of the buffer instead of writing,
 * so one pass both writes and measures. */
struct Sink {
  uint8_t* out;
  uint32_t cap;
  uint64_t pos;
  void Put(uint32_t b) {
    if (out && pos < cap) out[pos] = static_cast<uint8_t>(b);
    ++pos;
  }
};

}  // namespace detail

/* ---------------------------------------------------------------- */
/* Parsing                                                           */
/* ---------------------------------------------------------------- */

/*
 * One track's events, one at a time: parseTrack's loop body. The event
 * budget is the caller's, as Parse keeps it across tracks.
 */
template <class Src>
class TrackReader {
 public:
  void Init(const Src* src, uint32_t begin, uint32_t end, bool velocity_zero_is_note_off = true) {
    r_.Init(src, begin, end);
    tick_ = 0;
    running_ = 0;
    vel0_off_ = velocity_zero_is_note_off;
  }

  bool AtEnd() const { return r_.AtEnd(); }

  Error Next(Event* ev) {
    uint32_t delta;
    Error e = r_.Vlq(&delta);
    if (e != Error::kOk) return e;
    tick_ += delta;
    uint8_t status;
    if ((e = r_.Peek(&status)) != Error::kOk) return e;
    if (status < 0x80) {
      if (running_ == 0) return Error::kNoRunningStatus;
      status = running_;
    } else {
      r_.Skip(1);
    }
    Event out;
    out.tick = tick_;

    if (status == 0xff) {
      running_ = 0;
      uint8_t meta;
      uint32_t len;
      Span body;
      if ((e = r_.U8(&meta)) != Error::kOk) return e;
      if ((e = r_.Vlq(&len)) != Error::kOk) return e;
      if ((e = r_.Bytes(len, &body)) != Error::kOk) return e;
      uint8_t b[4] = {0, 0, 0, 0};
      if ((meta == 0x51 && len == 3) || (meta == 0x58 && len == 4)) {
        if (!r_.Source()->Read(body.offset, b, len)) return Error::kRead;
      }
      if (meta == 0x51 && len == 3) {
        out.type = Type::kTempo;
        out.value = (static_cast<uint32_t>(b[0]) << 16) | (static_cast<uint32_t>(b[1]) << 8) | b[2];
      } else if (meta == 0x58 && len == 4 && b[0] >= 1 && b[1] <= 15) {
        /* dd above 15 or a numerator of 0 falls through to the raw meta event
         * below, as the TypeScript's Math.pow guard does */
        out.type = Type::kTimeSignature;
        out.data1 = b[0];
        out.value = 1u << b[1];
        out.data2 = b[2];
        out.data3 = b[3];
      } else if (meta == 0x03) {
        out.type = Type::kTrackName;
        out.bytes = body;
      } else if (meta == 0x2f) {
        out.type = Type::kEndOfTrack;
      } else {
        out.type = Type::kMeta;
        out.data1 = meta;
        out.bytes = body;
      }
    } else if (status == 0xf0 || status == 0xf7) {
      running_ = 0;
      uint32_t len;
      if ((e = r_.Vlq(&len)) != Error::kOk) return e;
      if ((e = r_.Bytes(len, &out.bytes)) != Error::kOk) return e;
      out.type = Type::kSysex;
    } else {
      /* running status is set before the kind is checked, and the first data
       * byte is read before an unknown status is refused, as the TypeScript
       * does: that order decides which error a malformed byte reports */
      running_ = status;
      const uint8_t kind = status & 0xf0;
      out.channel = status & 0x0f;
      uint8_t d1, d2 = 0;
      if ((e = r_.U7(&d1)) != Error::kOk) return e;
      out.data1 = d1;
      switch (kind) {
        case 0x90:
          if ((e = r_.U7(&d2)) != Error::kOk) return e;
          out.type = (d2 == 0 && vel0_off_) ? Type::kNoteOff : Type::kNoteOn;
          out.data2 = d2;
          break;
        case 0x80:
        case 0xa0:
        case 0xb0:
          if ((e = r_.U7(&d2)) != Error::kOk) return e;
          out.type = kind == 0x80 ? Type::kNoteOff : (kind == 0xa0 ? Type::kKeyPressure : Type::kControlChange);
          out.data2 = d2;
          break;
        case 0xc0:
          out.type = Type::kProgramChange;
          break;
        case 0xd0:
          out.type = Type::kChannelPressure;
          break;
        case 0xe0:
          if ((e = r_.U7(&d2)) != Error::kOk) return e;
          out.type = Type::kPitchBend;
          out.value = d1 | (static_cast<uint32_t>(d2) << 7);
          break;
        default:
          return Error::kUnexpectedStatus;
      }
    }
    *ev = out;
    return Error::kOk;
  }

 private:
  detail::Reader<Src> r_;
  uint64_t tick_ = 0;
  uint8_t running_ = 0;
  bool vel0_off_ = true;
};

/*
 * The MThd chunk. *pos is left where the first chunk after the header
 * starts (it may lie past the end, as the TypeScript's r.pos may).
 */
template <class Src>
Error ParseHeader(const Src& src, Header* out, uint64_t* pos) {
  const uint32_t len = src.Size();
  uint8_t h[14];
  if (len < 14u) return Error::kMissingHeader;
  if (!src.Read(0, h, 14)) return Error::kRead;
  if (!detail::Tag(h, "MThd")) return Error::kMissingHeader;
  const uint32_t header_len = detail::Be32(h + 4);
  if (header_len < 6u) return Error::kHeaderTooShort;
  const uint16_t format = static_cast<uint16_t>((h[8] << 8) | h[9]);
  if (format > 2u) return Error::kUnknownFormat;
  const uint16_t tracks = static_cast<uint16_t>((h[10] << 8) | h[11]);
  const uint16_t division = static_cast<uint16_t>((h[12] << 8) | h[13]);
  if (division & 0x8000u) return Error::kSmpte;
  if (division == 0u) return Error::kZeroDivision;
  out->format = format;
  out->track_count = tracks;
  out->ticks_per_quarter = division;
  *pos = 14u + static_cast<uint64_t>(header_len - 6u);
  return Error::kOk;
}

/*
 * The next MTrk from *pos, skipping alien chunks as the spec requires.
 * *found is false when fewer than 8 bytes remain, which is where the
 * TypeScript's track loop stops.
 */
template <class Src>
Error NextTrack(const Src& src, uint64_t* pos, bool* found, uint32_t* begin, uint32_t* end) {
  const uint64_t len = src.Size();
  *found = false;
  while (*pos + 8u <= len) {
    uint8_t h[8];
    if (!src.Read(static_cast<uint32_t>(*pos), h, 8)) return Error::kRead;
    const uint32_t size = detail::Be32(h + 4);
    *pos += 8u;
    if (len - *pos < size) return Error::kTruncatedChunk;
    const uint64_t body = *pos;
    *pos += size;
    if (detail::Tag(h, "MTrk")) {
      *begin = static_cast<uint32_t>(body);
      *end = static_cast<uint32_t>(body + size);
      *found = true;
      return Error::kOk;
    }
  }
  return Error::kOk;
}

/*
 * parseMidi into tracks[0 .. header.track_count) and events[0 .. event_cap).
 * Every track is parsed in order and the first failure is returned, so the
 * error is the one parseMidi throws.
 */
template <class Src>
Error Parse(const Src& src, Header* header, Track* tracks, uint32_t track_cap, Event* events, uint32_t event_cap,
            uint32_t* event_count, const Options& opt = Options()) {
  *event_count = 0;
  uint64_t pos;
  Error e = ParseHeader(src, header, &pos);
  if (e != Error::kOk) return e;
  uint64_t left = opt.max_events;
  uint32_t n_tracks = 0, n_events = 0;
  while (n_tracks < header->track_count) {
    bool found;
    uint32_t begin, end;
    if ((e = NextTrack(src, &pos, &found, &begin, &end)) != Error::kOk) return e;
    if (!found) break;
    if (n_tracks >= track_cap) return Error::kCapacity;
    TrackReader<Src> r;
    r.Init(&src, begin, end, opt.velocity_zero_is_note_off);
    Track& t = tracks[n_tracks];
    t.first = n_events;
    t.begin = begin;
    t.end = end;
    while (!r.AtEnd()) {
      if (left == 0) return Error::kMaxEvents;
      --left;
      Event ev;
      if ((e = r.Next(&ev)) != Error::kOk) return e;
      if (n_events >= event_cap) return Error::kCapacity;
      events[n_events++] = ev;
    }
    t.count = n_events - t.first;
    ++n_tracks;
    *event_count = n_events;
  }
  if (n_tracks != header->track_count) return Error::kTrackCount;
  return Error::kOk;
}

inline Error Parse(const uint8_t* bytes, uint32_t length, Header* header, Track* tracks, uint32_t track_cap,
                   Event* events, uint32_t event_cap, uint32_t* event_count, const Options& opt = Options()) {
  return Parse(Memory{bytes, length}, header, tracks, track_cap, events, event_cap, event_count, opt);
}

/* ---------------------------------------------------------------- */
/* Writing                                                           */
/* ---------------------------------------------------------------- */

/* One track for Write: its events, which Write sorts in place by tick
 * (stable, as writeMidi's sort of its copy is). */
struct TrackEvents {
  Event* events = nullptr;
  uint32_t count = 0;
};

namespace detail {
inline bool PutVlq(Sink& s, uint64_t v) {
  uint8_t b[4];
  const int n = v > 0x0fffffffu ? 0 : EncodeVlq(static_cast<uint32_t>(v), b);
  if (n == 0) return false;
  for (int i = 0; i < n; ++i) s.Put(b[i]);
  return true;
}

/* Math.round(Math.log2(d)) & 0xff, in integers: log2(d) rounds up exactly
 * when d >= 2^k * sqrt(2), that is d^2 >= 2^(2k + 1). log2(0) is -Infinity,
 * which & 0xff makes 0. */
inline uint32_t RoundLog2(uint32_t d) {
  if (d == 0u) return 0u;
  uint32_t k = 0;
  while ((d >> k) > 1u) ++k;
  const uint64_t sq = static_cast<uint64_t>(d) * d;
  return (sq >= (1ull << (2u * k + 1u)) ? k + 1u : k) & 0xffu;
}

inline bool WriteEvent(Sink& s, const Event& ev, const uint8_t* payload) {
  const uint32_t ch = ev.channel & 0x0fu;
  switch (ev.type) {
    case Type::kNoteOn:
    case Type::kNoteOff:
    case Type::kKeyPressure:
    case Type::kControlChange: {
      static const uint8_t kStatus[] = {0x90, 0x80, 0xa0, 0xb0};
      s.Put(kStatus[static_cast<int>(ev.type)] | ch);
      s.Put(ev.data1 & 0x7fu);
      s.Put(ev.data2 & 0x7fu);
      break;
    }
    case Type::kProgramChange:
      s.Put(0xc0u | ch);
      s.Put(ev.data1 & 0x7fu);
      break;
    case Type::kChannelPressure:
      s.Put(0xd0u | ch);
      s.Put(ev.data1 & 0x7fu);
      break;
    case Type::kPitchBend: {
      const uint32_t v = ev.value & 0x3fffu;
      s.Put(0xe0u | ch);
      s.Put(v & 0x7fu);
      s.Put(v >> 7);
      break;
    }
    case Type::kTempo: {
      const uint32_t t = ev.value & 0xffffffu;
      s.Put(0xff);
      s.Put(0x51);
      s.Put(3);
      s.Put((t >> 16) & 0xffu);
      s.Put((t >> 8) & 0xffu);
      s.Put(t & 0xffu);
      break;
    }
    case Type::kTimeSignature:
      s.Put(0xff);
      s.Put(0x58);
      s.Put(4);
      s.Put(ev.data1);
      s.Put(RoundLog2(ev.value));
      s.Put(ev.data2);
      s.Put(ev.data3);
      break;
    case Type::kEndOfTrack:
      s.Put(0xff);
      s.Put(0x2f);
      s.Put(0);
      break;
    case Type::kTrackName:
    case Type::kMeta:
    case Type::kSysex:
      if (ev.type == Type::kSysex) {
        s.Put(0xf0);
      } else {
        s.Put(0xff);
        s.Put(ev.type == Type::kTrackName ? 0x03u : (ev.data1 & 0x7fu));
      }
      if (!PutVlq(s, ev.bytes.length)) return false;
      for (uint32_t i = 0; i < ev.bytes.length; ++i) s.Put(payload ? payload[ev.bytes.offset + i] : 0u);
      break;
  }
  return true;
}
}  // namespace detail

/*
 * writeMidi into out[0 .. capacity). Payloads are read at payload +
 * bytes.offset (for a round trip, the parsed file's own bytes). With out
 * null nothing is written and *written is the size the file needs; with a
 * buffer too small the result is kCapacity and *written is that size too.
 */
inline Error Write(TrackEvents* tracks, int track_count, int ticks_per_quarter, const uint8_t* payload, uint8_t* out,
                   uint32_t capacity, uint32_t* written) {
  if (ticks_per_quarter < 1 || ticks_per_quarter > 0x7fff) return Error::kBadTicksPerQuarter;
  if (track_count <= 0) return Error::kNoTracks;
  detail::Sink s{out, capacity, 0};
  const uint32_t n = static_cast<uint32_t>(track_count);
  const uint8_t head[] = {0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6};
  for (uint8_t b : head) s.Put(b);
  s.Put(0);
  s.Put(n > 1 ? 1u : 0u);
  s.Put((n >> 8) & 0xffu);
  s.Put(n & 0xffu);
  s.Put((static_cast<uint32_t>(ticks_per_quarter) >> 8) & 0xffu);
  s.Put(static_cast<uint32_t>(ticks_per_quarter) & 0xffu);

  for (uint32_t t = 0; t < n; ++t) {
    TrackEvents& tr = tracks[t];
    detail::StableSort(tr.events, tr.count, [](const Event& a, const Event& b) { return a.tick < b.tick; });
    const uint64_t at = s.pos;
    for (int i = 0; i < 8; ++i) s.Put(0);
    const uint64_t body = s.pos;
    uint64_t last = 0;
    for (uint32_t i = 0; i < tr.count; ++i) {
      const Event& ev = tr.events[i];
      if (!detail::PutVlq(s, ev.tick - last)) return Error::kVlqRange;
      last = ev.tick;
      if (!detail::WriteEvent(s, ev, payload)) return Error::kVlqRange;
    }
    if (tr.count == 0 || tr.events[tr.count - 1].type != Type::kEndOfTrack) {
      s.Put(0);
      s.Put(0xff);
      s.Put(0x2f);
      s.Put(0);
    }
    const uint32_t len = static_cast<uint32_t>(s.pos - body);
    const uint8_t mtrk[] = {0x4d, 0x54, 0x72, 0x6b, static_cast<uint8_t>(len >> 24), static_cast<uint8_t>(len >> 16),
                            static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len)};
    for (int i = 0; i < 8; ++i) {
      if (out && at + i < capacity) out[at + i] = mtrk[i];
    }
  }
  *written = static_cast<uint32_t>(s.pos);
  return out && s.pos > capacity ? Error::kCapacity : Error::kOk;
}

/* ---------------------------------------------------------------- */
/* Score flattening                                                  */
/* ---------------------------------------------------------------- */

/* toScore's ScoreNote, plus the start and end tick it came from. */
struct ScoreNote {
  uint64_t start_tick = 0, end_tick = 0;
  real velocity = 0.0_r;   // 0..1, MIDI velocity / 127
  real start_beat = 0.0_r; // ticks / ticksPerQuarter
  real dur_beats = 0.0_r;
  uint16_t track = 0;
  uint8_t midi = 0;
  uint8_t channel = 0;
};

/* A note on still waiting for its note off: ToScore's scratch. */
struct OpenNote {
  uint64_t tick = 0;
  uint16_t key = 0;  // channel * 128 + note
  uint8_t velocity = 0;
};

/*
 * toScore over Parse's output: note on/off pairs to notes in beats, first
 * on paired with first off per channel and key, notes left open closed at
 * the track's last tick in the order the TypeScript's Map holds their keys,
 * then a stable sort by start, track and MIDI note. open is scratch for the
 * note ons sounding at once.
 *
 * The sort compares start ticks, which orders exactly as the TypeScript's
 * startBeat doubles for any tick below 2^52 and keeps the float build's
 * order the same as the double build's.
 */
inline Error ToScore(const Header& header, const Track* tracks, uint32_t track_count, const Event* events,
                     ScoreNote* out, uint32_t capacity, uint32_t* count, OpenNote* open, uint32_t open_capacity) {
  const real tpq = static_cast<real>(header.ticks_per_quarter);
  uint32_t n = 0;
  *count = 0;
  auto emit = [&](const OpenNote& o, uint64_t end, uint32_t t) -> bool {
    if (n >= capacity) return false;
    ScoreNote& s = out[n++];
    s.start_tick = o.tick;
    s.end_tick = end;
    s.midi = static_cast<uint8_t>(o.key % 128u);
    s.channel = static_cast<uint8_t>(o.key / 128u);
    s.track = static_cast<uint16_t>(t);
    s.velocity = static_cast<real>(o.velocity) / 127.0_r;
    s.start_beat = static_cast<real>(o.tick) / tpq;
    s.dur_beats = static_cast<real>(end - o.tick) / tpq;
    return true;
  };
  for (uint32_t t = 0; t < track_count; ++t) {
    const Event* ev = events + tracks[t].first;
    const uint32_t m = tracks[t].count;
    uint32_t n_open = 0;
    uint64_t end_tick = 0;
    for (uint32_t i = 0; i < m; ++i) {
      const Event& e = ev[i];
      if (e.tick > end_tick) end_tick = e.tick;
      const bool on = e.type == Type::kNoteOn && e.data2 > 0;
      const bool off = e.type == Type::kNoteOff || (e.type == Type::kNoteOn && e.data2 == 0);
      if (!on && !off) continue;
      /* Parse never makes these, but Event is public: a hand-built one past channel 15 or note
       * 127 would index past pending and done below */
      if (e.channel > 15 || e.data1 > 127) continue;
      const uint16_t key = static_cast<uint16_t>(e.channel * 128u + e.data1);
      if (on) {
        if (n_open >= open_capacity) return Error::kCapacity;
        open[n_open++] = OpenNote{e.tick, key, e.data2};
        continue;
      }
      /* stack.shift(): the earliest note on still open at this key */
      for (uint32_t k = 0; k < n_open; ++k) {
        if (open[k].key != key) continue;
        if (!emit(open[k], e.tick, t)) return Error::kCapacity;
        for (uint32_t j = k + 1; j < n_open; ++j) open[j - 1] = open[j];
        --n_open;
        break;
      }
    }
    if (n_open == 0) continue;
    /* The Map iterates keys in the order each was first opened in this track,
     * so walk the track again and flush a key at its first note on. */
    uint8_t pending[256] = {}, done[256] = {};
    for (uint32_t k = 0; k < n_open; ++k) pending[open[k].key >> 3] |= static_cast<uint8_t>(1u << (open[k].key & 7u));
    for (uint32_t i = 0; i < m; ++i) {
      const Event& e = ev[i];
      if (!(e.type == Type::kNoteOn && e.data2 > 0)) continue;
      if (e.channel > 15 || e.data1 > 127) continue;
      const uint16_t key = static_cast<uint16_t>(e.channel * 128u + e.data1);
      const uint8_t bit = static_cast<uint8_t>(1u << (key & 7u));
      if (!(pending[key >> 3] & bit) || (done[key >> 3] & bit)) continue;
      done[key >> 3] |= bit;
      for (uint32_t k = 0; k < n_open; ++k) {
        if (open[k].key == key && !emit(open[k], end_tick, t)) return Error::kCapacity;
      }
    }
  }
  detail::StableSort(out, n, [](const ScoreNote& a, const ScoreNote& b) {
    if (a.start_tick != b.start_tick) return a.start_tick < b.start_tick;
    if (a.track != b.track) return a.track < b.track;
    return a.midi < b.midi;
  });
  *count = n;
  return Error::kOk;
}

}  // namespace midifile
}  // namespace bellows
