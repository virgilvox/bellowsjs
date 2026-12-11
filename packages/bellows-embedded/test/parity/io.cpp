/*
 * Value parity for the file parsers: io/wav.h, midifile.h, sf2.h, sfz.h
 * and soundfont.h against src/io/{wav,midifile,sf2,sfz}.ts and
 * src/engines/soundfont.ts.
 *
 * io.mjs writes the corpus (build/io_corpus.h: the files, their truncations
 * and byte patches, the encoder inputs, the SFZ texts and options) and the
 * TypeScript's dump of every case; this prints the same dump from the C++
 * and io.mjs diffs the two. Integers and stored floats print exactly, real
 * values as the bits of a double, so the comparison is exact unless io.mjs
 * is told the build is float.
 *
 * Every input is parsed from a heap block of exactly its length, so a
 * sanitizer build sees any read past the end of a truncated file.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bellows/io/midifile.h"
#include "bellows/io/sf2.h"
#include "bellows/io/sfz.h"
#include "bellows/io/soundfont.h"
#include "bellows/io/wav.h"

#include "io_corpus.h"

using namespace bellows;

static const uint32_t kNone = 0xffffffffu;

/* Large working arrays come from the heap on first use, not static storage,
 * so the WebAssembly module starts inside its initial memory. */
template <class T>
static T* Big(size_t n) {
  T* p = static_cast<T*>(calloc(n, sizeof(T)));
  if (!p) {
    printf("out of memory\n");
    exit(1);
  }
  return p;
}

/* ------------------------------------------------------------------ */
/* Printing                                                            */
/* ------------------------------------------------------------------ */

static void F(float v) {
  if (v != v) {
    printf(" nan");
    return;
  }
  uint32_t b;
  memcpy(&b, &v, 4);
  printf(" f%08x", b);
}
static void R(real r) {
  const double v = static_cast<double>(r);
  if (v != v) {
    printf(" nan");
    return;
  }
  uint64_t b;
  memcpy(&b, &v, 8);
  printf(" r%016llx", static_cast<unsigned long long>(b));
}
/* a real the TypeScript computes through Math.pow or Math.log10 */
static void M(real r) {
  const double v = static_cast<double>(r);
  if (v != v) {
    printf(" nan");
    return;
  }
  uint64_t b;
  memcpy(&b, &v, 8);
  printf(" m%016llx", static_cast<unsigned long long>(b));
}
static void Hex(const uint8_t* p, uint32_t n) {
  printf(" ");
  if (n == 0) printf("-");
  for (uint32_t i = 0; i < n; ++i) printf("%02x", p[i]);
}
static void HexLines(const char* prefix, const uint8_t* p, uint32_t n) {
  for (uint32_t o = 0; o < n; o += 32) {
    printf("%s %u", prefix, o);
    Hex(p + o, n - o < 32 ? n - o : 32);
    printf("\n");
  }
}

/* FNV-1a over text, which io.mjs computes over its own lines */
struct Fnv {
  uint32_t h = 2166136261u;
  void Add(const char* s) {
    for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
  }
};
static char g_line[1u << 21];
static uint32_t g_len;
static void Lf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void Lf(const char* fmt, ...) {
  if (g_len + 1 >= sizeof g_line) return;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(g_line + g_len, sizeof g_line - g_len, fmt, ap);
  va_end(ap);
  if (n > 0) g_len = g_len + static_cast<uint32_t>(n) < sizeof g_line ? g_len + static_cast<uint32_t>(n) : sizeof g_line - 1;
}
static void LReal(char tag, real r) {
  const double v = static_cast<double>(r);
  if (v != v) {
    Lf(" nan");
    return;
  }
  uint64_t b;
  memcpy(&b, &v, 8);
  Lf(" %c%016llx", tag, static_cast<unsigned long long>(b));
}
static void LR(real r) { LReal('r', r); }
static void LM(real r) { LReal('m', r); }

/* ------------------------------------------------------------------ */
/* Corpus access                                                       */
/* ------------------------------------------------------------------ */

struct Input {
  uint8_t* p;
  uint32_t n;
};

/* blob, truncated and patched, in a heap block of exactly its length */
static Input MakeInput(uint32_t blob, uint32_t trunc, uint32_t patch_off, uint32_t patch_n) {
  const Blob& b = kBlobs[blob];
  uint32_t n = b.n;
  if (trunc != kNone && trunc < n) n = trunc;
  uint8_t* p = static_cast<uint8_t*>(malloc(n ? n : 1));
  if (n) memcpy(p, b.p, n);
  for (uint32_t i = 0; i < patch_n; ++i) {
    const uint32_t off = kArgs[patch_off + 2 * i], val = kArgs[patch_off + 2 * i + 1];
    if (off < n) p[off] = static_cast<uint8_t>(val);
  }
  return Input{p, n};
}

static uint32_t U32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }

/* ------------------------------------------------------------------ */
/* WAV                                                                 */
/* ------------------------------------------------------------------ */

static const char* WavError(wav::Error e) {
  static const char* const k[] = {"ok", "read", "too-short", "not-riff-wave", "fmt-too-short", "extensible-too-short",
                                  "missing-fmt", "missing-data", "no-channels", "too-many-channels",
                                  "invalid-sample-rate", "pcm-depth", "float-depth", "format", "bit-depth", "range",
                                  "capacity"};
  return k[static_cast<int>(e)];
}

static void WavDecode(int id, const uint32_t* a) {
  Input in = MakeInput(a[0], a[1], a[2], a[3]);
  const uint32_t max_ch = a[4];
  wav::Info info;
  const wav::Memory src{in.p, in.n};
  wav::Error e = wav::ParseHeader(src, &info, max_ch);
  if (e != wav::Error::kOk) {
    printf("wav %d err %s\n", id, WavError(e));
    free(in.p);
    return;
  }
  float** ch = static_cast<float**>(malloc(sizeof(float*) * info.channels));
  for (uint32_t c = 0; c < info.channels; ++c) ch[c] = static_cast<float*>(malloc(sizeof(float) * (info.frames + 1)));
  e = wav::ReadFrames(src, info, 0, info.frames, ch);
  if (e != wav::Error::kOk) {
    printf("wav %d err %s\n", id, WavError(e));
  } else {
    printf("wav %d ok ch=%u rate=%u frames=%u\n", id, info.channels, info.sample_rate, info.frames);
    for (uint32_t c = 0; c < info.channels; ++c) {
      for (uint32_t i = 0; i < info.frames; i += 8) {
        printf("wav %d s %u %u:", id, c, i);
        for (uint32_t k = i; k < info.frames && k < i + 8; ++k) F(ch[c][k]);
        printf("\n");
      }
    }
  }
  for (uint32_t c = 0; c < info.channels; ++c) free(ch[c]);
  free(ch);
  free(in.p);
}

static void WavEncode(int id, const uint32_t* a) {
  const Blob& b = kBlobs[a[0]];
  const int nch = static_cast<int>(a[1]);
  const uint32_t frames = a[2];
  double rate;
  const uint64_t rb = a[3] | (static_cast<uint64_t>(a[4]) << 32);
  memcpy(&rate, &rb, 8);
  const int depth = static_cast<int>(a[5]);
  float** ch = static_cast<float**>(malloc(sizeof(float*) * (nch > 0 ? nch : 1)));
  for (int c = 0; c < nch; ++c) {
    ch[c] = static_cast<float*>(malloc(sizeof(float) * (frames + 1)));
    for (uint32_t i = 0; i < frames; ++i) {
      const uint32_t u = U32(b.p + 4 * (static_cast<uint32_t>(c) * frames + i));
      memcpy(&ch[c][i], &u, 4);
    }
  }
  const uint64_t need = wav::EncodedBytes(nch, frames, depth == 16 || depth == 24 || depth == 32 ? depth : 16);
  uint8_t* out = static_cast<uint8_t*>(malloc(static_cast<size_t>(need) + 64));
  uint32_t written = 0;
  const wav::Error e = wav::Encode(ch, nch, frames, rate, depth, out, static_cast<uint32_t>(need), &written);
  if (e != wav::Error::kOk) {
    printf("wavenc %d err %s\n", id, WavError(e));
  } else {
    printf("wavenc %d ok %u\n", id, written);
    char pre[32];
    snprintf(pre, sizeof pre, "wavenc %d b", id);
    HexLines(pre, out, written);
  }
  free(out);
  for (int c = 0; c < nch; ++c) free(ch[c]);
  free(ch);
}

/* ------------------------------------------------------------------ */
/* MIDI                                                                */
/* ------------------------------------------------------------------ */

static const char* MidiError(midifile::Error e) {
  static const char* const k[] = {"ok", "read", "missing-header", "header-too-short", "unknown-format", "smpte",
                                  "zero-division", "truncated-chunk", "track-count", "max-events", "unexpected-end",
                                  "truncated-vlq", "vlq-too-long", "invalid-data-byte", "no-running-status",
                                  "unexpected-status", "bad-tpq", "no-tracks", "vlq-range", "capacity"};
  return k[static_cast<int>(e)];
}

/* output buffers live for the whole run: the WebAssembly allocator never frees */
static const uint32_t kEventCap = 1u << 16;

static void DumpMidi(const char* tag, int id, const uint8_t* p, uint32_t n, bool vel0, uint32_t max_events,
                     bool write) {
  static midifile::Track* g_tracks = Big<midifile::Track>(65536);
  static midifile::Event* g_events = Big<midifile::Event>(kEventCap);
  static midifile::ScoreNote* g_notes = Big<midifile::ScoreNote>(kEventCap);
  static midifile::OpenNote* g_open = Big<midifile::OpenNote>(kEventCap);
  static midifile::TrackEvents* g_te = Big<midifile::TrackEvents>(65536);
  midifile::Header h;
  midifile::Track* tracks = g_tracks;
  midifile::Event* ev = g_events;
  const uint32_t cap = kEventCap;
  uint32_t count = 0;
  midifile::Options opt;
  opt.velocity_zero_is_note_off = vel0;
  opt.max_events = max_events;
  midifile::Error e = midifile::Parse(p, n, &h, tracks, 65536, ev, cap, &count, opt);
  if (e != midifile::Error::kOk) {
    printf("%s %d err %s\n", tag, id, MidiError(e));
    return;
  }
  (void)n;
  printf("%s %d ok fmt=%u tpq=%u tracks=%u events=%u\n", tag, id, h.format, h.ticks_per_quarter, h.track_count,
         count);
  for (uint32_t t = 0; t < h.track_count; ++t) {
    for (uint32_t i = 0; i < tracks[t].count; ++i) {
      const midifile::Event& x = ev[tracks[t].first + i];
      printf("%s %d ev %u %u %llu %d %u %u %u %u %u", tag, id, t, i, static_cast<unsigned long long>(x.tick),
             static_cast<int>(x.type), x.channel, x.data1, x.data2, x.data3, x.value);
      Hex(p + x.bytes.offset, x.bytes.length);
      printf("\n");
    }
  }
  midifile::ScoreNote* notes = g_notes;
  uint32_t nn = 0;
  e = midifile::ToScore(h, tracks, h.track_count, ev, notes, kEventCap, &nn, g_open, kEventCap);
  if (e != midifile::Error::kOk) {
    printf("%s %d score err %s\n", tag, id, MidiError(e));
  } else {
    printf("%s %d score %u\n", tag, id, nn);
    for (uint32_t i = 0; i < nn; ++i) {
      printf("%s %d note %u %u %u %u", tag, id, i, notes[i].midi, notes[i].channel, notes[i].track);
      R(notes[i].velocity);
      R(notes[i].start_beat);
      R(notes[i].dur_beats);
      printf("\n");
    }
  }
  if (write) {
    midifile::TrackEvents* te = g_te;
    for (uint32_t t = 0; t < h.track_count; ++t) te[t] = midifile::TrackEvents{ev + tracks[t].first, tracks[t].count};
    uint32_t len = 0;
    e = midifile::Write(te, h.track_count, h.ticks_per_quarter, p, nullptr, 0, &len);
    if (e != midifile::Error::kOk) {
      printf("%s %d write err %s\n", tag, id, MidiError(e));
    } else {
      uint8_t* out = static_cast<uint8_t*>(malloc(len + 1));
      e = midifile::Write(te, h.track_count, h.ticks_per_quarter, p, out, len, &len);
      printf("%s %d write %s %u\n", tag, id, MidiError(e), len);
      char pre[32];
      snprintf(pre, sizeof pre, "%s %d wb", tag, id);
      HexLines(pre, out, len);
      free(out);
    }
  }
}

static void Midi(int id, const uint32_t* a) {
  Input in = MakeInput(a[0], a[1], a[2], a[3]);
  DumpMidi("midi", id, in.p, in.n, a[4] != 0, a[5], true);
  free(in.p);
}

/* events from the corpus: [tick lo, tick hi, type, channel, d1, d2, d3, value, offset, length] */
static void MidiWrite(int id, const uint32_t* a) {
  const uint32_t* rec = kArgs + a[0];
  const Blob& payload = kBlobs[a[1]];
  const int tpq = static_cast<int>(a[2]);
  const uint32_t ntracks = a[3];
  uint32_t total = 0;
  for (uint32_t t = 0; t < ntracks; ++t) total += a[4 + t];
  midifile::Event* ev = static_cast<midifile::Event*>(malloc(sizeof(midifile::Event) * (total + 1)));
  midifile::TrackEvents* te = static_cast<midifile::TrackEvents*>(malloc(sizeof(midifile::TrackEvents) * (ntracks + 1)));
  uint32_t k = 0;
  for (uint32_t t = 0; t < ntracks; ++t) {
    te[t] = midifile::TrackEvents{ev + k, a[4 + t]};
    for (uint32_t i = 0; i < a[4 + t]; ++i, ++k) {
      const uint32_t* r = rec + 10 * k;
      midifile::Event& e = ev[k];
      e.tick = r[0] | (static_cast<uint64_t>(r[1]) << 32);
      e.type = static_cast<midifile::Type>(r[2]);
      e.channel = static_cast<uint8_t>(r[3]);
      e.data1 = static_cast<uint8_t>(r[4]);
      e.data2 = static_cast<uint8_t>(r[5]);
      e.data3 = static_cast<uint8_t>(r[6]);
      e.value = r[7];
      e.bytes = midifile::Span{r[8], r[9]};
    }
  }
  uint32_t len = 0;
  midifile::Error e = midifile::Write(te, static_cast<int>(ntracks), tpq, payload.p, nullptr, 0, &len);
  if (e != midifile::Error::kOk) {
    printf("midiw %d err %s\n", id, MidiError(e));
  } else {
    uint8_t* out = static_cast<uint8_t*>(malloc(len + 1));
    e = midifile::Write(te, static_cast<int>(ntracks), tpq, payload.p, out, len, &len);
    printf("midiw %d %s %u\n", id, MidiError(e), len);
    char pre[32];
    snprintf(pre, sizeof pre, "midiw %d b", id);
    HexLines(pre, out, len);
    DumpMidi("midiwp", id, out, len, true, 1000000, false);
    free(out);
  }
  free(te);
  free(ev);
}

/* ------------------------------------------------------------------ */
/* SF2                                                                 */
/* ------------------------------------------------------------------ */

static const char* Sf2Error(sf2::Error e) {
  static const char* const k[] = {"ok", "read", "not-riff", "not-sfbk", "overrun", "missing-info", "missing-pdta",
                                  "bad-ifil", "missing-pdta-chunk", "record-size", "bag-range", "gen-range",
                                  "preset-index", "missing-instrument", "missing-sample", "sample-index", "rom",
                                  "no-smpl", "outside", "capacity"};
  return k[static_cast<int>(e)];
}

static const int kKeys[] = {0, 1, 20, 21, 40, 59, 60, 61, 62, 80, 100, 126, 127};
static const int kVels[] = {0, 1, 26, 27, 50, 64, 100, 101, 126, 127};

/* one resolved zone: integer part into g_line, real part after '|' */
static void ZoneLine(const sf2::SoundFont& sf, const sf2::ResolvedZone& z) {
  const sf2::SampleHeader& s = z.sample;
  Lf(" %u", z.sample_index);
  const uint8_t* nm = sf.At(s.name);
  Lf(" ");
  if (s.name.length == 0) Lf("-");
  for (uint32_t i = 0; i < s.name.length; ++i) Lf("%02x", nm[i]);
  Lf(" %u %u %u %u %u %u %d %u %u", s.start, s.end, s.loop_start, s.loop_end, s.sample_rate, s.original_pitch,
     s.pitch_correction, s.sample_link, s.sample_type);
  if (z.has_linked_sample) {
    Lf(" L%u", z.linked_sample_index);
  } else {
    Lf(" L-");
  }
  Lf(" %d %d %d %d %d %d %d %d %d %d %lld %lld %lld %lld |", z.key_lo, z.key_hi, z.vel_lo, z.vel_hi, z.root_key,
     z.coarse_tune, z.fine_tune, z.scale_tuning, z.sample_modes, z.exclusive_class, static_cast<long long>(z.start),
     static_cast<long long>(z.end), static_cast<long long>(z.loop_start), static_cast<long long>(z.loop_end));
  LM(z.attenuation);
  LR(z.pan);
  LM(z.vol_env.delay);
  LM(z.vol_env.attack);
  LM(z.vol_env.hold);
  LM(z.vol_env.decay);
  LM(z.vol_env.sustain);
  LM(z.vol_env.release);
  LM(z.filter_fc);
  LR(z.filter_q);
}

static uint32_t FloatHash(const float* p, uint32_t n) {
  uint32_t h = 2166136261u;
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t b;
    memcpy(&b, &p[i], 4);
    for (int k = 0; k < 4; ++k) h = (h ^ ((b >> (8 * k)) & 0xffu)) * 16777619u;
  }
  return h;
}

static const uint32_t kPool = 1u << 20;

/* args: blob, truncation, patch offset, patch count, full grid */
static void Sf2(int id, const uint32_t* a) {
  static sf2::ResolvedZone* g_zones = Big<sf2::ResolvedZone>(4096);
  static SampleZone* g_szones = Big<SampleZone>(1024);
  static sf2::ResolvedZone* g_resolved = Big<sf2::ResolvedZone>(1024);
  static sf2::ResolvedZone* g_probe = Big<sf2::ResolvedZone>(1024);
  static soundfont::DecodedSample* g_decoded = Big<soundfont::DecodedSample>(1024);
  static float* g_pool = Big<float>(kPool);
  static float* g_data = Big<float>(kPool);
  Input in = MakeInput(a[0], a[1], a[2], a[3]);
  const bool grid = a[4] != 0;
  sf2::SoundFont sf;
  sf2::Error e = sf.Parse(in.p, in.n);
  if (e != sf2::Error::kOk) {
    printf("sf2 %d err %s", id, Sf2Error(e));
    Hex(reinterpret_cast<const uint8_t*>(sf.ErrorTag()), static_cast<uint32_t>(sf.ErrorTagLength()));
    printf("\n");
    free(in.p);
    return;
  }
  const sf2::Version v = sf.GetVersion();
  printf("sf2 %d ok %u.%u presets=%d samples=%d pmods=%d imods=%d", id, v.major, v.minor, sf.PresetCount(),
         sf.SampleCount(), sf.PresetModulatorCount(), sf.InstrumentModulatorCount());
  Hex(sf.At(sf.Name()), sf.Name().length);
  printf("\n");
  for (int i = 0; i < sf.PresetCount(); ++i) {
    sf2::PresetInfo p;
    sf.Preset(i, &p);
    printf("sf2 %d preset %d %u %u", id, p.index, p.bank, p.program);
    Hex(sf.At(p.name), p.name.length);
    printf(" get=%d\n", sf.GetPreset(p.bank, p.program));
  }
  for (int i = 0; i < sf.SampleCount(); ++i) {
    sf2::SampleHeader s;
    sf.Sample(i, &s);
    printf("sf2 %d sample %d %u %u %u %u %u %u %d %u %u", id, i, s.start, s.end, s.loop_start, s.loop_end, s.sample_rate,
           s.original_pitch, s.pitch_correction, s.sample_link, s.sample_type);
    Hex(sf.At(s.name), s.name.length);
    printf("\n");
  }
  for (int i = 0; i < sf.PresetModulatorCount(); ++i) {
    sf2::Modulator m;
    sf.PresetModulator(i, &m);
    printf("sf2 %d pmod %d %u %u %d %u %u\n", id, i, m.src_oper, m.dest_oper, m.amount, m.amt_src_oper, m.trans_oper);
  }
  for (int i = 0; i < sf.InstrumentModulatorCount(); ++i) {
    sf2::Modulator m;
    sf.InstrumentModulator(i, &m);
    printf("sf2 %d imod %d %u %u %d %u %u\n", id, i, m.src_oper, m.dest_oper, m.amount, m.amt_src_oper, m.trans_oper);
  }

  /* the probe keys and velocities for up to four presets, then one key of
   * the first index past the end */
  const int presets = sf.PresetCount() < 4 ? sf.PresetCount() : 4;
  for (int p = 0; p <= presets; ++p) {
    const int index = p == presets ? sf.PresetCount() : p;
    const int keys = p == presets ? 1 : 13;
    for (int ki = 0; ki < keys; ++ki) {
      for (int vi = 0; vi < 10; ++vi) {
        int n = 0;
        e = sf.ZonesFor(index, kKeys[ki], kVels[vi], g_zones, 4096, &n);
        if (e != sf2::Error::kOk) {
          printf("sf2 %d zones %d %d %d err %s\n", id, index, kKeys[ki], kVels[vi], Sf2Error(e));
          continue;
        }
        printf("sf2 %d zones %d %d %d n=%d\n", id, index, kKeys[ki], kVels[vi], n);
        for (int z = 0; z < n; ++z) {
          g_len = 0;
          ZoneLine(sf, g_zones[z]);
          printf("sf2 %d z%s\n", id, g_line);
        }
      }
    }
  }
  /* every key and velocity as two digests: the exact fields, then the reals */
  for (int p = 0; grid && p < presets; ++p) {
    Fnv hi, hr;
    for (int key = 0; key < 128; ++key) {
      for (int vel = 0; vel < 128; ++vel) {
        int n = 0;
        e = sf.ZonesFor(p, key, vel, g_zones, 4096, &n);
        char head[64];
        snprintf(head, sizeof head, "%d %d %s %d", key, vel, Sf2Error(e), e == sf2::Error::kOk ? n : 0);
        hi.Add(head);
        if (e != sf2::Error::kOk) continue;
        for (int z = 0; z < n; ++z) {
          g_len = 0;
          ZoneLine(sf, g_zones[z]);
          char* bar = strchr(g_line, '|');
          *bar = 0;
          hi.Add(g_line);
          hr.Add(bar + 1);
        }
      }
    }
    printf("sf2 %d grid %d %08x\n", id, p, hi.h);
    printf("sf2 %d gridm %d %08x\n", id, p, hr.h);
  }

  for (int i = 0; i <= sf.SampleCount(); ++i) {
    uint32_t n = 0;
    e = sf.SampleFrames(i, &n);
    if (e != sf2::Error::kOk) {
      printf("sf2 %d data %d err %s\n", id, i, Sf2Error(e));
      continue;
    }
    e = sf.ReadSample(i, 0, n, g_data);
    printf("sf2 %d data %d n=%u %s\n", id, i, n, Sf2Error(e));
    for (uint32_t k = 0; k < n && k < 4096; k += 8) {
      printf("sf2 %d d %d %u:", id, i, k);
      for (uint32_t j = k; j < n && j < k + 8; ++j) F(g_data[j]);
      printf("\n");
    }
  }

  /* the bridge, for each probed preset's bank and program, and one no file holds */
  for (int i = 0; i <= presets; ++i) {
    int bank = 70000, program = 70000;
    if (i < presets) {
      sf2::PresetInfo p;
      sf.Preset(i, &p);
      bank = p.bank;
      program = p.program;
    }
    soundfont::Sf2Storage st;
    st.zones = g_szones;
    st.zone_capacity = 1024;
    st.resolved = g_resolved;
    st.resolved_capacity = 1024;
    st.probe = g_probe;
    st.probe_capacity = 1024;
    st.pool = g_pool;
    st.pool_capacity = kPool;
    st.decoded = g_decoded;
    st.decoded_capacity = 1024;
    const soundfont::Sf2Result r = soundfont::ZonesFromSf2(sf, bank, program, st);
    if (r.error != soundfont::Error::kOk) {
      printf("sf2 %d bank %d %d err %d %s\n", id, bank, program, static_cast<int>(r.error), Sf2Error(r.sf2_error));
      continue;
    }
    printf("sf2 %d bank %d %d n=%d\n", id, bank, program, r.zone_count);
    for (int k = 0; k < r.zone_count; ++k) {
      const SampleZone& z = g_szones[k];
      printf("sf2 %d bz %d", id, k);
      /* which decoded sample each channel points into, and where */
      const float* chans[2] = {z.data, z.data_r};
      for (const float* ptr : chans) {
        if (!ptr) {
          printf(" -");
          continue;
        }
        if (z.frames == 0) {
          printf(" empty");
          continue;
        }
        const uint32_t at = static_cast<uint32_t>(ptr - g_pool);
        int found = -1;
        for (int d = 0; d < r.decoded_count; ++d) {
          if (at >= g_decoded[d].offset && at < g_decoded[d].offset + g_decoded[d].frames) found = d;
        }
        if (found < 0) {
          printf(" ?");
        } else {
          printf(" %u:%u", g_decoded[found].index, at - g_decoded[found].offset);
        }
      }
      printf(" %u %08x %08x", z.frames, FloatHash(z.data, z.frames), z.data_r ? FloatHash(z.data_r, z.frames) : 0u);
      R(z.sample_rate);
      R(z.root_key);
      R(z.fine_tune);
      R(z.key_lo);
      R(z.key_hi);
      R(z.vel_lo);
      R(z.vel_hi);
      printf(" %d %d", z.has_loop_start ? 1 : 0, z.has_loop_end ? 1 : 0);
      if (z.has_loop_start) R(z.loop_start);
      if (z.has_loop_end) R(z.loop_end);
      printf(" lm%d", static_cast<int>(z.loop_mode));
      M(z.gain_db);
      R(z.pan);
      printf(" e%d", z.has_env ? 1 : 0);
      if (z.has_env) {
        M(z.env.attack);
        M(z.env.hold);
        M(z.env.decay);
        M(z.env.sustain);
        M(z.env.release);
      }
      printf("\n");
    }
  }
  free(in.p);
}

/* ------------------------------------------------------------------ */
/* SFZ                                                                 */
/* ------------------------------------------------------------------ */

static const char* SfzError(sfz::Error e) {
  static const char* const k[] = {"ok", "nesting", "total-input", "no-resolver", "includes", "include-failed",
                                  "defines", "expansion", "expansion-total", "note", "number", "loop-mode",
                                  "regions-full", "others-full", "scope-full", "define-table-full", "arena-full",
                                  "scratch-full", "stack-full"};
  return k[static_cast<int>(e)];
}

/* a text spec: [segments, (blob, repeat)...], assembled on the heap */
static sfz::Text MakeText(const uint32_t* a, uint32_t* used) {
  const uint32_t nseg = a[0];
  uint64_t n = 0;
  for (uint32_t s = 0; s < nseg; ++s) n += static_cast<uint64_t>(kBlobs[a[1 + 2 * s]].n) * a[2 + 2 * s];
  char* p = static_cast<char*>(malloc(n ? n : 1));
  uint64_t o = 0;
  for (uint32_t s = 0; s < nseg; ++s) {
    const Blob& b = kBlobs[a[1 + 2 * s]];
    for (uint32_t r = 0; r < a[2 + 2 * s]; ++r, o += b.n) memcpy(p + o, b.p, b.n);
  }
  *used = 1 + 2 * nseg;
  return sfz::Text{p, static_cast<uint32_t>(n)};
}

struct IncludeFile {
  sfz::Text path, text;
};
struct IncludeTable {
  IncludeFile files[64];
  int n = 0;
};
static bool Resolve(void* ctx, sfz::Text path, sfz::Text* text) {
  const IncludeTable* t = static_cast<const IncludeTable*>(ctx);
  for (int i = 0; i < t->n; ++i) {
    if (t->files[i].path.len == path.len && memcmp(t->files[i].path.ptr, path.ptr, path.len) == 0) {
      *text = t->files[i].text;
      return true;
    }
  }
  return false;
}

static uint32_t TextHash(const char* p, uint32_t n) {
  uint32_t h = 2166136261u;
  for (uint32_t i = 0; i < n; ++i) h = (h ^ static_cast<uint8_t>(p[i])) * 16777619u;
  return h;
}

/* the synthetic sample loader io.mjs mirrors: frames and rate from the path */
struct Loads {
  float* pool;
  uint32_t used;
  float* base[4096];
  uint32_t frames[4096];
  int n;
};
static bool Load(void* ctx, const char* path, uint32_t len, soundfont::LoadedSample* out) {
  Loads* l = static_cast<Loads*>(ctx);
  const uint32_t h = TextHash(path, len);
  if (path[0] == '!' || l->n >= 4096) return false;
  const uint32_t frames = 40 + h % 64;
  float* d = l->pool + l->used;
  for (uint32_t i = 0; i < frames; ++i) d[i] = static_cast<float>(i) * 0.001f;
  l->base[l->n] = d;
  l->frames[l->n++] = frames;
  l->used += frames + 1;
  out->data = d;
  out->frames = frames;
  out->sample_rate = (h & 1u) ? 44100.0_r : 48000.0_r;
  return true;
}

static void Sfz(int id, const uint32_t* a) {
  uint32_t k = 0, used;
  const sfz::Text main = MakeText(a, &used);
  k += used;
  IncludeTable inc;
  const uint32_t nfiles = a[k++];
  for (uint32_t f = 0; f < nfiles; ++f) {
    const Blob& pb = kBlobs[a[k++]];
    inc.files[inc.n].path = sfz::Text{reinterpret_cast<const char*>(pb.p), pb.n};
    inc.files[inc.n].text = MakeText(a + k, &used);
    k += used;
    ++inc.n;
  }
  sfz::Options opt;
  uint32_t* fields[6] = {&opt.max_include_depth, &opt.max_expanded_length, &opt.max_total_expanded,
                         &opt.max_defines, &opt.max_includes, &opt.max_total_input};
  for (int i = 0; i < 6; ++i, ++k) {
    if (a[k] != kNone) *fields[i] = a[k];
  }
  const bool resolver = a[k++] != 0;
  const bool bridge = a[k++] != 0;
  if (resolver) {
    opt.resolve_include = Resolve;
    opt.context = &inc;
  }

  static sfz::Parser<64, 2048, 80>* parser = Big<sfz::Parser<64, 2048, 80>>(1);
  static sfz::Region* regions = Big<sfz::Region>(25000);
  static sfz::Opcode* other = Big<sfz::Opcode>(100000);
  static const uint32_t kArena = 4u << 20, kScratch = 1u << 20;
  static char* arena = Big<char>(kArena);
  static char* scratch = Big<char>(kScratch);
  sfz::Storage st;
  st.regions = regions;
  st.region_capacity = 25000;
  st.other = other;
  st.other_capacity = 100000;
  st.arena = arena;
  st.arena_capacity = kArena;
  st.scratch = scratch;
  st.scratch_capacity = kScratch;
  const sfz::Result r = parser->Parse(main, opt, st);
  if (r.error != sfz::Error::kOk) {
    printf("sfz %d err %s ", id, SfzError(r.error));
    /* an opcode name is lowercased in the message, a define name is not */
    const bool keep = r.error == sfz::Error::kExpansionTooLong;
    if (r.what.len == 0) printf("-");
    for (uint32_t i = 0; i < r.what.len; ++i) {
      const char c = r.what.ptr[i];
      printf("%02x", static_cast<uint8_t>(!keep && c >= 'A' && c <= 'Z' ? c + 32 : c));
    }
    Hex(reinterpret_cast<const uint8_t*>(r.value.ptr), r.value.len);
    printf(" calls=%u\n", r.include_calls);
  } else {
    printf("sfz %d ok regions=%u calls=%u\n", id, r.region_count, r.include_calls);
    static const uint32_t kPath = 1u << 17;
    static char* path = Big<char>(kPath);
    const uint32_t shown = r.region_count < 300 ? r.region_count : 300;
    Fnv all;
    for (uint32_t i = 0; i < r.region_count; ++i) {
      const sfz::Region& g = regions[i];
      g_len = 0;
      const uint32_t plen = sfz::SamplePath(g, path, kPath);
      Lf(" %08x %u", TextHash(path, plen < kPath ? plen : 0), plen);
      LR(g.lokey);
      LR(g.hikey);
      LR(g.pitch_keycenter);
      LR(g.lovel);
      LR(g.hivel);
      Lf(" lm%d %d %d", static_cast<int>(g.loop_mode), g.has_loop_start ? 1 : 0, g.has_loop_end ? 1 : 0);
      if (g.has_loop_start) LR(g.loop_start);
      if (g.has_loop_end) LR(g.loop_end);
      LR(g.offset);
      LR(g.tune);
      LR(g.transpose);
      LR(g.volume);
      LR(g.pan);
      LR(g.amp_veltrack);
      LR(g.ampeg.delay);
      LR(g.ampeg.attack);
      LR(g.ampeg.hold);
      LR(g.ampeg.decay);
      LR(g.ampeg.sustain);
      LR(g.ampeg.release);
      LR(g.seq_length);
      LR(g.seq_position);
      LR(g.lorand);
      LR(g.hirand);
      LR(g.group);
      LR(g.off_by);
      const bool has[6] = {g.has_sw_lokey, g.has_sw_hikey, g.has_sw_last, g.has_sw_down, g.has_sw_up, g.has_sw_default};
      const real sw[6] = {g.sw_lokey, g.sw_hikey, g.sw_last, g.sw_down, g.sw_up, g.sw_default};
      for (int s = 0; s < 6; ++s) {
        if (has[s]) LR(sw[s]);
        else Lf(" -");
      }
      /* other, sorted by lowercased name: JavaScript object keys come back
       * integer-like first, so the order is compared as a set */
      const uint32_t no = g.other_count;
      Lf(" o%u", no);
      static uint32_t order[1024];
      if (no > 1024) {
        Lf(" big");
      } else {
        for (uint32_t j = 0; j < no; ++j) order[j] = j;
        auto lower = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
        auto less = [&](uint32_t x, uint32_t y) {
          const sfz::Text& p = other[g.other_first + x].name;
          const sfz::Text& q = other[g.other_first + y].name;
          for (uint32_t c = 0; c < p.len && c < q.len; ++c) {
            const uint8_t u = static_cast<uint8_t>(lower(p.ptr[c])), v = static_cast<uint8_t>(lower(q.ptr[c]));
            if (u != v) return u < v;
          }
          return p.len < q.len;
        };
        for (uint32_t j = 1; j < no; ++j) {
          for (uint32_t q = j; q > 0 && less(order[q], order[q - 1]); --q) {
            const uint32_t t = order[q];
            order[q] = order[q - 1];
            order[q - 1] = t;
          }
        }
        for (uint32_t j = 0; j < no; ++j) {
          const sfz::Opcode& op = other[g.other_first + order[j]];
          Lf(" ");
          for (uint32_t c = 0; c < op.name.len; ++c) Lf("%02x", static_cast<uint8_t>(lower(op.name.ptr[c])));
          Lf("=");
          if (op.value.len == 0) Lf("-");
          for (uint32_t c = 0; c < op.value.len && c < 512; ++c) Lf("%02x", static_cast<uint8_t>(op.value.ptr[c]));
        }
      }
      if (i < shown) printf("sfz %d r %u%s\n", id, i, g_line);
      all.Add(g_line);
    }
    printf("sfz %d all %08x\n", id, all.h);

    if (bridge) {
      static float* load_pool = Big<float>(1u << 20);
      static Loads* loads_p = Big<Loads>(1);
      Loads& loads = *loads_p;
      loads.pool = load_pool;
      loads.used = 0;
      loads.n = 0;
      static SampleZone* zones = Big<SampleZone>(25000);
      static soundfont::LoadedSample* loaded = Big<soundfont::LoadedSample>(25000);
      soundfont::SfzStorage bs;
      bs.zones = zones;
      bs.zone_capacity = 25000;
      bs.loaded = loaded;
      bs.path = path;
      bs.path_capacity = kPath;
      const soundfont::SfzResult br = soundfont::ZonesFromSfz(regions, r.region_count, Load, &loads, bs);
      if (br.error != soundfont::Error::kOk) {
        printf("sfz %d bank err %d at=%u loads=%u\n", id, static_cast<int>(br.error), br.failed_at, br.loads);
      } else {
        printf("sfz %d bank n=%u loads=%u\n", id, br.zone_count, br.loads);
        for (uint32_t i = 0; i < br.zone_count && i < 300; ++i) {
          const SampleZone& z = zones[i];
          int which = -1;
          for (int l = 0; l < loads.n; ++l) {
            if (z.data >= loads.base[l] && z.data <= loads.base[l] + loads.frames[l]) which = l;
          }
          printf("sfz %d bz %u %d:%u %u", id, i, which, which >= 0 ? static_cast<uint32_t>(z.data - loads.base[which]) : 0u,
                 z.frames);
          R(z.sample_rate);
          R(z.root_key);
          R(z.fine_tune);
          R(z.key_lo);
          R(z.key_hi);
          R(z.vel_lo);
          R(z.vel_hi);
          printf(" %d %d", z.has_loop_start ? 1 : 0, z.has_loop_end ? 1 : 0);
          if (z.has_loop_start) R(z.loop_start);
          if (z.has_loop_end) R(z.loop_end);
          printf(" lm%d", static_cast<int>(z.loop_mode));
          R(z.gain_db);
          R(z.pan);
          printf(" e%d", z.has_env ? 1 : 0);
          if (z.has_env) {
            R(z.env.attack);
            R(z.env.hold);
            R(z.env.decay);
            R(z.env.sustain);
            R(z.env.release);
          }
          printf(" rr%d", z.has_round_robin ? 1 : 0);
          if (z.has_round_robin) {
            R(z.round_robin_group);
            R(z.seq_position);
          }
          printf("\n");
        }
      }
    }
  }
  free(const_cast<char*>(main.ptr));
  for (int i = 0; i < inc.n; ++i) free(const_cast<char*>(inc.files[i].text.ptr));
}

/* ------------------------------------------------------------------ */

/* io [from [to]]: the cases in [from, to), all by default */
int main(int argc, char** argv) {
  const uint32_t total = sizeof kCases / sizeof kCases[0];
  const uint32_t from = argc > 1 ? static_cast<uint32_t>(atoi(argv[1])) : 0u;
  const uint32_t to = argc > 2 ? static_cast<uint32_t>(atoi(argv[2])) : total;
  for (uint32_t i = from; i < to && i < total; ++i) {
    const Case& c = kCases[i];
    const uint32_t* a = kArgs + c.args;
    switch (c.kind) {
      case 1: WavDecode(static_cast<int>(i), a); break;
      case 2: WavEncode(static_cast<int>(i), a); break;
      case 3: Midi(static_cast<int>(i), a); break;
      case 4: MidiWrite(static_cast<int>(i), a); break;
      case 5: Sf2(static_cast<int>(i), a); break;
      case 6: Sfz(static_cast<int>(i), a); break;
      default: break;
    }
  }
  return 0;
}
