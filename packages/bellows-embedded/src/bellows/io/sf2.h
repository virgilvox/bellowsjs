/*
 * Transcription of src/io/sf2.ts: the SoundFont 2 (.sf2) parser.
 *
 * The RIFF walk, the INFO name and version, the 16-bit smpl data with the
 * optional sm24 low bytes, and all nine pdta sub-chunks, validated in the
 * order SoundFont.parse validates them so a malformed file fails with the
 * same error. Zone resolution is zonesFor's, SF2.04 section 9.4: spec
 * defaults, under the instrument global zone, under the local zone; preset
 * generators (local over preset global) add to the instrument value; key
 * and velocity ranges filter at both levels; sample offsets, sampleModes,
 * exclusiveClass and overridingRootKey are read from the instrument only;
 * generators after the terminal one are ignored. Units convert at
 * resolution: timecents to seconds, centibels to gain, absolute cents to Hz.
 *
 * NOTHING IS COPIED OUT OF THE FILE. SoundFont.parse builds generator maps
 * for every zone up front; here Parse validates the same indices and keeps
 * only where each chunk starts, and ZonesFor reads the bag and generator
 * records it needs when it is asked, a 136 byte map on the stack per level.
 * The file is read through a Source (`uint32_t Size() const` and `bool
 * Read(uint32_t offset, uint8_t* dst, uint32_t n) const`): a font in flash
 * costs no RAM at all, and one on an SD card costs reads. SoundFont is the
 * memory form; SoundFontT<YourSource> reads anything else.
 *
 * Names are Spans (offset and length into the file) cut at the first NUL,
 * as readFixedString cuts them. ReadSample decodes frames into a caller's
 * float array: int16 / 32768, or with sm24 (int16 * 256 + low) / 2^23, both
 * exact in float, so the values are the TypeScript's Float32Array bit for bit
 * in either profile. The unit conversions are real: in the double build they
 * are the TypeScript's Math.pow calls.
 */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"

namespace bellows {
namespace sf2 {

enum class Error : uint8_t {
  kOk = 0,
  kRead,               // the Source failed a read
  kNotRiff,            // 'sf2: not a RIFF file'
  kNotSfbk,            // 'sf2: RIFF form is not sfbk'
  kChunkOverrun,       // 'sf2: chunk <id> overruns its parent'
  kMissingInfo,        // 'sf2: missing INFO list'
  kMissingPdta,        // 'sf2: missing pdta list'
  kBadIfil,            // 'sf2: missing or malformed ifil version chunk'
  kMissingPdtaChunk,   // 'sf2: missing pdta <id> chunk'
  kBadRecordSize,      // 'sf2: <id> chunk size N is not a positive multiple of M'
  kBagRange,           // 'sf2: <preset|instrument> bag indices out of range'
  kGenRange,           // 'sf2: <preset|instrument> generator indices out of range'
  kPresetIndex,        // 'sf2: preset index N out of range'
  kMissingInstrument,  // 'sf2: preset references missing instrument N'
  kMissingSample,      // 'sf2: zone references missing sample N'
  kSampleIndex,        // 'sf2: sample index N out of range'
  kRomSample,          // 'sf2: ROM sample "<name>" carries no data'
  kNoSmpl,             // 'sf2: file has no smpl chunk'
  kSampleOutside,      // 'sf2: sample "<name>" lies outside the smpl chunk'
  kCapacity,           // a caller array too small
};

/* Generator operator numbers, SF2.04 section 8.1.2. */
namespace gen {
inline constexpr uint16_t kStartAddrsOffset = 0;
inline constexpr uint16_t kEndAddrsOffset = 1;
inline constexpr uint16_t kStartloopAddrsOffset = 2;
inline constexpr uint16_t kEndloopAddrsOffset = 3;
inline constexpr uint16_t kStartAddrsCoarseOffset = 4;
inline constexpr uint16_t kInitialFilterFc = 8;
inline constexpr uint16_t kInitialFilterQ = 9;
inline constexpr uint16_t kEndAddrsCoarseOffset = 12;
inline constexpr uint16_t kPan = 17;
inline constexpr uint16_t kDelayVolEnv = 33;
inline constexpr uint16_t kAttackVolEnv = 34;
inline constexpr uint16_t kHoldVolEnv = 35;
inline constexpr uint16_t kDecayVolEnv = 36;
inline constexpr uint16_t kSustainVolEnv = 37;
inline constexpr uint16_t kReleaseVolEnv = 38;
inline constexpr uint16_t kInstrument = 41;
inline constexpr uint16_t kKeyRange = 43;
inline constexpr uint16_t kVelRange = 44;
inline constexpr uint16_t kStartloopAddrsCoarseOffset = 45;
inline constexpr uint16_t kInitialAttenuation = 48;
inline constexpr uint16_t kEndloopAddrsCoarseOffset = 50;
inline constexpr uint16_t kCoarseTune = 51;
inline constexpr uint16_t kFineTune = 52;
inline constexpr uint16_t kSampleID = 53;
inline constexpr uint16_t kSampleModes = 54;
inline constexpr uint16_t kScaleTuning = 56;
inline constexpr uint16_t kExclusiveClass = 57;
inline constexpr uint16_t kOverridingRootKey = 58;
}  // namespace gen

namespace detail {
/* Math.pow(base, x). In double the base is read through a volatile, because
 * clang rewrites pow(2.0, x) as exp2(x) and, where the C library has it,
 * pow(10.0, x) as exp10(x), and both round differently from pow (measured:
 * the filter cutoff one ulp off in 25861 of the parity lines). These run
 * when a zone is resolved, never per sample. */
inline double JsPow(double base, double x) {
  volatile double b = base;
  return pow(b, x);
}
inline float JsPow(float base, float x) { return fm::Pow(base, x); }
}  // namespace detail

/* timecentsToSeconds: 2^(tc/1200), the sentinel -32768 meaning zero. */
inline real TimecentsToSeconds(real tc) {
  if (tc <= -32768.0_r) return 0.0_r;
  return detail::JsPow(2.0_r, tc / 1200.0_r);
}

/* centibelsToGain: 10^(-cb/200). */
inline real CentibelsToGain(real cb) { return detail::JsPow(10.0_r, -cb / 200.0_r); }

/* absoluteCentsToHz: 0 cents is 8.176 Hz, MIDI key 0. */
inline real AbsoluteCentsToHz(real cents) { return 8.176_r * detail::JsPow(2.0_r, cents / 1200.0_r); }

/* Bytes in the file: an offset and a length. */
struct Span {
  uint32_t offset = 0;
  uint32_t length = 0;
};

struct Version {
  uint16_t major = 0, minor = 0;
};

struct PresetInfo {
  int index = 0;  // parse order, the argument to ZonesFor
  Span name;
  uint16_t bank = 0, program = 0;
};

/* One shdr record. Frame positions are absolute indices into smpl. */
struct SampleHeader {
  Span name;
  uint32_t start = 0, end = 0, loop_start = 0, loop_end = 0;
  uint32_t sample_rate = 0;
  uint8_t original_pitch = 0;
  int8_t pitch_correction = 0;  // signed cents
  uint16_t sample_link = 0;
  uint16_t sample_type = 0;  // 1 mono, 2 right, 4 left, 8 linked; 0x8000 ROM
};

/* A raw pmod or imod record, parsed and not interpreted. */
struct Modulator {
  uint16_t src_oper = 0, dest_oper = 0;
  int16_t amount = 0;
  uint16_t amt_src_oper = 0, trans_oper = 0;
};

struct VolEnvelope {
  real delay = 0.0_r, attack = 0.0_r, hold = 0.0_r, decay = 0.0_r;
  real sustain = 0.0_r;  // linear, 0..1
  real release = 0.0_r;
};

/*
 * ResolvedZone: everything a sampler needs for one key and velocity hit.
 * start, end, loop_start and loop_end are frames relative to the sample's
 * own data (what ReadSample(sample_index, 0, ...) returns), with every
 * address offset generator applied; they can be negative or past the end in
 * a hostile file, as in the TypeScript, so they are 64-bit.
 */
struct ResolvedZone {
  uint32_t sample_index = 0;
  SampleHeader sample;
  bool has_linked_sample = false;  // linkedSampleIndex !== null
  uint32_t linked_sample_index = 0;
  int key_lo = 0, key_hi = 127, vel_lo = 0, vel_hi = 127;
  int root_key = 60;
  int coarse_tune = 0;     // semitones
  int fine_tune = 0;       // cents
  int scale_tuning = 100;  // cents per key
  int sample_modes = 0;    // 0 none, 1 loop, 3 loop until release
  int exclusive_class = 0;
  real attenuation = 1.0_r;  // linear gain
  real pan = 0.0_r;          // -1 .. 1
  int64_t start = 0, end = 0, loop_start = 0, loop_end = 0;
  VolEnvelope vol_env;
  real filter_fc = 0.0_r;  // Hz
  real filter_q = 0.0_r;   // dB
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

namespace detail {
inline uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t Le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
inline bool Tag(const uint8_t* p, const char* t) { return p[0] == t[0] && p[1] == t[1] && p[2] == t[2] && p[3] == t[3]; }

/* The TypeScript's GenMap for the operators it reads (all below 64). Later
 * entries for one operator replace earlier ones, as Map.set does. */
struct GenMap {
  uint64_t has = 0;
  uint16_t v[64] = {};
  void Set(uint16_t op, uint16_t amount) {
    if (op >= 64u) return;
    has |= 1ull << op;
    v[op] = amount;
  }
  bool Has(uint16_t op) const { return (has >> op) & 1u; }
  /* sVal: the signed amount, or def when absent */
  int S(uint16_t op, int def) const { return Has(op) ? static_cast<int16_t>(v[op]) : def; }
  int U(uint16_t op, int def) const { return Has(op) ? v[op] : def; }
  /* rangeOf: [lo, hi] from the packed amount, 0..127 when absent */
  void Range(uint16_t op, int* lo, int* hi) const {
    if (!Has(op)) {
      *lo = 0;
      *hi = 127;
      return;
    }
    *lo = v[op] & 0xff;
    *hi = (v[op] >> 8) & 0xff;
  }
  /* mergeLevel: local over global */
  static GenMap Merge(const GenMap& global, const GenMap& local) {
    GenMap out = global;
    for (uint16_t op = 0; op < 64u; ++op) {
      if (local.Has(op)) out.Set(op, local.v[op]);
    }
    return out;
  }
};

inline int ClampI(int v, int lo, int hi) { return v >= lo ? (v <= hi ? v : hi) : lo; }
}  // namespace detail

template <class Src>
class SoundFontT {
 public:
  /* SoundFont.parse. On failure ErrorTag() names the chunk or level the
   * TypeScript message names. */
  Error Parse(const Src& src) {
    using namespace detail;
    src_ = src;
    parsed_ = false;
    tag_[0] = 0;
    tag_len_ = 0;
    const uint64_t len = src_.Size();
    uint8_t h[12];
    if (len < 12u) return Error::kNotRiff;
    if (!src_.Read(0, h, 12)) return Error::kRead;
    if (!Tag(h, "RIFF")) return Error::kNotRiff;
    if (!Tag(h + 8, "sfbk")) return Error::kNotSfbk;
    const uint64_t riff_end = 8u + static_cast<uint64_t>(Le32(h + 4));
    const uint64_t end = riff_end < len ? riff_end : len;

    /* readChunks returns the whole top-level list before any LIST is opened,
     * so an overrun anywhere at the top fails first */
    Error e = Walk(12, end, nullptr);
    if (e != Error::kOk) return e;

    Lists lists;
    uint64_t pos = 12;
    while (pos + 8u <= end) {
      uint8_t c[12];
      if (!src_.Read(static_cast<uint32_t>(pos), c, 8)) return Error::kRead;
      const uint32_t size = Le32(c + 4);
      const uint64_t body = pos + 8u;
      if (Tag(c, "LIST") && size >= 4u) {
        if (!src_.Read(static_cast<uint32_t>(body), c + 8, 4)) return Error::kRead;
        Found found;
        if ((e = Walk(body + 4u, body + size, &found)) != Error::kOk) return e;
        /* a later list of the same type replaces the earlier one */
        if (Tag(c + 8, "INFO")) {
          lists.info = found;
          lists.have_info = true;
        } else if (Tag(c + 8, "sdta")) {
          lists.sdta = found;
          lists.have_sdta = true;
        } else if (Tag(c + 8, "pdta")) {
          lists.pdta = found;
          lists.have_pdta = true;
        }
      }
      pos = body + size + (size & 1u);
    }
    if (!lists.have_info) return Error::kMissingInfo;
    if (!lists.have_pdta) return Error::kMissingPdta;

    const Chunk& ifil = lists.info.c[kIfil];
    if (!ifil.present || ifil.size != 4u) return Error::kBadIfil;
    uint8_t v[4];
    if (!src_.Read(ifil.offset, v, 4)) return Error::kRead;
    version_.major = Le16(v);
    version_.minor = Le16(v + 2);
    const Chunk& inam = lists.info.c[kInam];
    name_ = Span{};
    if (inam.present && (e = FixedString(inam.offset, inam.size, &name_)) != Error::kOk) return e;

    smpl_ = lists.have_sdta ? lists.sdta.c[kSmpl] : Chunk{};
    sm24_ = lists.have_sdta ? lists.sdta.c[kSm24] : Chunk{};

    static const uint32_t kRec[9] = {38, 4, 10, 4, 22, 4, 10, 4, 46};
    for (int i = 0; i < 9; ++i) {
      const Chunk& c = lists.pdta.c[kPhdr + i];
      if (!c.present) return Fail(Error::kMissingPdtaChunk, kIds[kPhdr + i]);
      if (c.size % kRec[i] != 0u || c.size < kRec[i]) return Fail(Error::kBadRecordSize, kIds[kPhdr + i]);
      pdta_[i] = Table{c.offset, c.size / kRec[i]};
    }

    /* buildZones' index checks, instruments first, then presets */
    const Table& inst = pdta_[kInst - kPhdr];
    for (uint32_t i = 0; i + 1 < inst.count; ++i) {
      uint8_t r[2], r2[2];
      if (!src_.Read(inst.offset + i * 22u + 20u, r, 2) || !src_.Read(inst.offset + (i + 1) * 22u + 20u, r2, 2)) {
        return Error::kRead;
      }
      if ((e = CheckZones(pdta_[kIbag - kPhdr], pdta_[kIgen - kPhdr], Le16(r), Le16(r2), "instrument")) != Error::kOk) {
        return e;
      }
    }
    const Table& phdr = pdta_[0];
    for (uint32_t i = 0; i + 1 < phdr.count; ++i) {
      uint8_t r[2], r2[2];
      if (!src_.Read(phdr.offset + i * 38u + 24u, r, 2) || !src_.Read(phdr.offset + (i + 1) * 38u + 24u, r2, 2)) {
        return Error::kRead;
      }
      if ((e = CheckZones(pdta_[kPbag - kPhdr], pdta_[kPgen - kPhdr], Le16(r), Le16(r2), "preset")) != Error::kOk) {
        return e;
      }
    }
    parsed_ = true;
    return Error::kOk;
  }

  /* After a failure: the chunk id, or "preset" / "instrument", as the
   * TypeScript message carries it, ErrorTagLength() bytes (a chunk id is
   * four bytes and may hold a NUL); empty otherwise. */
  const char* ErrorTag() const { return tag_; }
  int ErrorTagLength() const { return tag_len_; }

  /* Bank name from INAM, empty if absent. */
  Span Name() const { return name_; }
  Version GetVersion() const { return version_; }
  const Src& Source() const { return src_; }

  int PresetCount() const { return Count(0); }
  int InstrumentCount() const { return Count(kInst - kPhdr); }
  int SampleCount() const { return Count(kShdr - kPhdr); }
  int PresetModulatorCount() const { return Count(kPmod - kPhdr); }
  int InstrumentModulatorCount() const { return Count(kImod - kPhdr); }

  Error Preset(int i, PresetInfo* out) const {
    if (i < 0 || i >= PresetCount()) return Error::kPresetIndex;
    const uint32_t o = pdta_[0].offset + static_cast<uint32_t>(i) * 38u;
    uint8_t r[4];
    if (!src_.Read(o + 20u, r, 4)) return Error::kRead;
    out->index = i;
    out->program = detail::Le16(r);
    out->bank = detail::Le16(r + 2);
    return FixedString(o, 20, &out->name);
  }

  /* getPreset: the first preset with this bank and program, or -1. */
  int GetPreset(int bank, int program) const {
    for (int i = 0; i < PresetCount(); ++i) {
      uint8_t r[4];
      if (!src_.Read(pdta_[0].offset + static_cast<uint32_t>(i) * 38u + 20u, r, 4)) return -1;
      if (detail::Le16(r + 2) == bank && detail::Le16(r) == program) return i;
    }
    return -1;
  }

  Error Sample(int i, SampleHeader* out) const {
    if (i < 0 || i >= SampleCount()) return Error::kSampleIndex;
    using namespace detail;
    const uint32_t o = pdta_[kShdr - kPhdr].offset + static_cast<uint32_t>(i) * 46u;
    uint8_t r[26];
    if (!src_.Read(o + 20u, r, 26)) return Error::kRead;
    out->start = Le32(r);
    out->end = Le32(r + 4);
    out->loop_start = Le32(r + 8);
    out->loop_end = Le32(r + 12);
    out->sample_rate = Le32(r + 16);
    out->original_pitch = r[20];
    out->pitch_correction = static_cast<int8_t>(r[21]);
    out->sample_link = Le16(r + 22);
    out->sample_type = Le16(r + 24);
    return FixedString(o, 20, &out->name);
  }

  Error PresetModulator(int i, Modulator* out) const { return Mod(kPmod - kPhdr, i, out); }
  Error InstrumentModulator(int i, Modulator* out) const { return Mod(kImod - kPhdr, i, out); }

  /*
   * zonesFor: every zone that sounds for one key and velocity on a preset,
   * into out[0 .. capacity), in the TypeScript's order (preset zones, then
   * the instrument zones under each).
   */
  Error ZonesFor(int preset, int key, int vel, ResolvedZone* out, int capacity, int* count) const {
    using namespace detail;
    *count = 0;
    if (!parsed_ || preset < 0 || preset >= PresetCount()) return Error::kPresetIndex;
    uint32_t from, to;
    Error e = Bounds(0, 38u, 24u, static_cast<uint32_t>(preset), &from, &to);
    if (e != Error::kOk) return e;
    GenMap pglobal;
    int n = 0;
    for (uint32_t z = from; z < to; ++z) {
      GenMap m;
      if ((e = LoadZone(kPbag - kPhdr, kPgen - kPhdr, z, gen::kInstrument, &m)) != Error::kOk) return e;
      if (!m.Has(gen::kInstrument)) {
        /* a zone without the terminal generator is the global zone if it
         * comes first, and is ignored otherwise (SF2.04 section 7) */
        if (z == from) pglobal = m;
        continue;
      }
      const GenMap pg = GenMap::Merge(pglobal, m);
      int pk_lo, pk_hi, pv_lo, pv_hi;
      pg.Range(gen::kKeyRange, &pk_lo, &pk_hi);
      if (key < pk_lo || key > pk_hi) continue;
      pg.Range(gen::kVelRange, &pv_lo, &pv_hi);
      if (vel < pv_lo || vel > pv_hi) continue;
      const uint32_t inst = pg.v[gen::kInstrument];
      if (inst >= static_cast<uint32_t>(InstrumentCount())) return Error::kMissingInstrument;
      uint32_t ifrom, ito;
      if ((e = Bounds(kInst - kPhdr, 22u, 20u, inst, &ifrom, &ito)) != Error::kOk) return e;
      GenMap iglobal;
      for (uint32_t iz = ifrom; iz < ito; ++iz) {
        GenMap im;
        if ((e = LoadZone(kIbag - kPhdr, kIgen - kPhdr, iz, gen::kSampleID, &im)) != Error::kOk) return e;
        if (!im.Has(gen::kSampleID)) {
          if (iz == ifrom) iglobal = im;
          continue;
        }
        const GenMap ig = GenMap::Merge(iglobal, im);
        int ik_lo, ik_hi, iv_lo, iv_hi;
        ig.Range(gen::kKeyRange, &ik_lo, &ik_hi);
        if (key < ik_lo || key > ik_hi) continue;
        ig.Range(gen::kVelRange, &iv_lo, &iv_hi);
        if (vel < iv_lo || vel > iv_hi) continue;
        const uint32_t sample_index = ig.v[gen::kSampleID];
        if (sample_index >= static_cast<uint32_t>(SampleCount())) return Error::kMissingSample;
        if (n >= capacity) return Error::kCapacity;
        ResolvedZone& rz = out[n];
        if ((e = Sample(static_cast<int>(sample_index), &rz.sample)) != Error::kOk) return e;
        rz.sample_index = sample_index;
        rz.key_lo = pk_lo > ik_lo ? pk_lo : ik_lo;
        rz.key_hi = pk_hi < ik_hi ? pk_hi : ik_hi;
        rz.vel_lo = pv_lo > iv_lo ? pv_lo : iv_lo;
        rz.vel_hi = pv_hi < iv_hi ? pv_hi : iv_hi;
        Resolve(ig, pg, &rz);
        ++n;
      }
    }
    *count = n;
    return Error::kOk;
  }

  /*
   * The frame count sampleData(i) would return, after its checks in its
   * order: index, ROM, no smpl chunk, outside the smpl chunk.
   */
  Error SampleFrames(int i, uint32_t* frames) const {
    SampleHeader h;
    if (i < 0 || i >= SampleCount()) return Error::kSampleIndex;
    Error e = Sample(i, &h);
    if (e != Error::kOk) return e;
    if (h.sample_type & 0x8000u) return Error::kRomSample;
    if (!smpl_.present) return Error::kNoSmpl;
    if (h.end < h.start || static_cast<uint64_t>(h.end) * 2u > smpl_.size) return Error::kSampleOutside;
    *frames = h.end - h.start;
    return Error::kOk;
  }

  /*
   * sampleData(i) frames [first, first + count) into out. The sm24 low bytes
   * are used when that chunk reaches the sample's end, as the TypeScript
   * decides.
   */
  Error ReadSample(int i, uint32_t first, uint32_t count, float* out) const {
    uint32_t n;
    Error e = SampleFrames(i, &n);
    if (e != Error::kOk) return e;
    if (first > n || count > n - first) return Error::kCapacity;
    SampleHeader h;
    if ((e = Sample(i, &h)) != Error::kOk) return e;
    const bool use24 = sm24_.present && sm24_.size >= h.end;
    uint8_t hi[240], lo[120];
    uint32_t done = 0;
    while (done < count) {
      uint32_t k = count - done;
      if (k > 120u) k = 120u;
      const uint32_t frame = h.start + first + done;
      if (!src_.Read(smpl_.offset + frame * 2u, hi, k * 2u)) return Error::kRead;
      if (use24 && !src_.Read(sm24_.offset + frame, lo, k)) return Error::kRead;
      for (uint32_t j = 0; j < k; ++j) {
        const int32_t s = static_cast<int16_t>(detail::Le16(hi + 2u * j));
        out[done + j] = use24 ? static_cast<float>(s * 256 + lo[j]) / 8388608.0f : static_cast<float>(s) / 32768.0f;
      }
      done += k;
    }
    return Error::kOk;
  }

 private:
  enum : int { kIfil = 0, kInam, kSmpl, kSm24, kPhdr, kPbag, kPmod, kPgen, kInst, kIbag, kImod, kIgen, kShdr, kIdCount };
  static constexpr const char* kIds[kIdCount] = {"ifil", "INAM", "smpl", "sm24", "phdr", "pbag", "pmod",
                                                 "pgen", "inst", "ibag", "imod", "igen", "shdr"};

  struct Chunk {
    bool present = false;
    uint32_t offset = 0, size = 0;
  };
  /* the first chunk of each id inside one LIST, as Array.find picks it */
  struct Found {
    Chunk c[kIdCount];
  };
  struct Lists {
    Found info, sdta, pdta;
    bool have_info = false, have_sdta = false, have_pdta = false;
  };
  struct Table {
    uint32_t offset = 0, count = 0;
  };

  Error Fail(Error e, const char* tag, int len = -1) {
    int i = 0;
    for (; i < 11 && (len < 0 ? tag[i] != 0 : i < len); ++i) tag_[i] = tag[i];
    tag_[i] = 0;
    tag_len_ = i;
    return e;
  }

  /* readChunks over [start, end): fails on a chunk that overruns, records
   * the first of each id when found is given */
  Error Walk(uint64_t start, uint64_t end, Found* found) {
    uint64_t pos = start;
    while (pos + 8u <= end) {
      uint8_t c[8];
      if (!src_.Read(static_cast<uint32_t>(pos), c, 8)) return Error::kRead;
      const uint32_t size = detail::Le32(c + 4);
      if (pos + 8u + size > end) {
        const char id[4] = {static_cast<char>(c[0]), static_cast<char>(c[1]), static_cast<char>(c[2]),
                            static_cast<char>(c[3])};
        return Fail(Error::kChunkOverrun, id, 4);
      }
      if (found) {
        for (int i = 0; i < kIdCount; ++i) {
          if (!found->c[i].present && detail::Tag(c, kIds[i])) {
            found->c[i] = Chunk{true, static_cast<uint32_t>(pos + 8u), size};
          }
        }
      }
      pos += 8u + size + (size & 1u);
    }
    return Error::kOk;
  }

  /* readFixedString: up to len bytes, cut at the first NUL */
  Error FixedString(uint32_t offset, uint32_t len, Span* out) const {
    uint32_t n = 0;
    uint8_t b[32];
    while (n < len) {
      uint32_t k = len - n < 32u ? len - n : 32u;
      if (!src_.Read(offset + n, b, k)) return Error::kRead;
      for (uint32_t j = 0; j < k; ++j) {
        if (b[j] == 0) {
          *out = Span{offset, n + j};
          return Error::kOk;
        }
      }
      n += k;
    }
    *out = Span{offset, len};
    return Error::kOk;
  }

  /* records minus the terminal one */
  int Count(int table) const { return parsed_ && pdta_[table].count ? static_cast<int>(pdta_[table].count - 1u) : 0; }

  Error Mod(int table, int i, Modulator* out) const {
    if (i < 0 || i >= Count(table)) return Error::kCapacity;
    uint8_t r[10];
    if (!src_.Read(pdta_[table].offset + static_cast<uint32_t>(i) * 10u, r, 10)) return Error::kRead;
    out->src_oper = detail::Le16(r);
    out->dest_oper = detail::Le16(r + 2);
    out->amount = static_cast<int16_t>(detail::Le16(r + 4));
    out->amt_src_oper = detail::Le16(r + 6);
    out->trans_oper = detail::Le16(r + 8);
    return Error::kOk;
  }

  /* bag index of record i and of record i + 1, from a phdr or inst table */
  Error Bounds(int table, uint32_t rec, uint32_t at, uint32_t i, uint32_t* from, uint32_t* to) const {
    uint8_t a[2], b[2];
    const uint32_t o = pdta_[table].offset + i * rec + at;
    if (!src_.Read(o, a, 2) || !src_.Read(o + rec, b, 2)) return Error::kRead;
    *from = detail::Le16(a);
    *to = detail::Le16(b);
    return Error::kOk;
  }

  Error GenNdx(int bags, uint32_t z, uint32_t* ndx) const {
    uint8_t r[2];
    if (!src_.Read(pdta_[bags].offset + z * 4u, r, 2)) return Error::kRead;
    *ndx = detail::Le16(r);
    return Error::kOk;
  }

  /* buildZones' range checks for one preset or instrument */
  Error CheckZones(const Table& bags, const Table& gens, uint32_t from, uint32_t to, const char* what) {
    if (from > to || to >= bags.count) return Fail(Error::kBagRange, what);
    for (uint32_t z = from; z < to; ++z) {
      uint8_t a[2], b[2];
      if (!src_.Read(bags.offset + z * 4u, a, 2) || !src_.Read(bags.offset + (z + 1u) * 4u, b, 2)) return Error::kRead;
      const uint32_t g0 = detail::Le16(a), g1 = detail::Le16(b);
      if (g0 > g1 || g1 > gens.count) return Fail(Error::kGenRange, what);
    }
    return Error::kOk;
  }

  /* one zone's generator list, stopping after the terminal generator */
  Error LoadZone(int bags, int gens, uint32_t z, uint16_t terminal, detail::GenMap* m) const {
    uint32_t g0, g1;
    Error e = GenNdx(bags, z, &g0);
    if (e != Error::kOk || (e = GenNdx(bags, z + 1u, &g1)) != Error::kOk) return e;
    for (uint32_t g = g0; g < g1; ++g) {
      uint8_t r[4];
      if (!src_.Read(pdta_[gens].offset + g * 4u, r, 4)) return Error::kRead;
      const uint16_t op = detail::Le16(r);
      m->Set(op, detail::Le16(r + 2));
      if (op == terminal) break;
    }
    return Error::kOk;
  }

  /* resolveZone */
  void Resolve(const detail::GenMap& ig, const detail::GenMap& pg, ResolvedZone* z) const {
    using detail::ClampI;
    /* instrument value (or default) plus the relative preset value */
    auto add = [&](uint16_t op, int def) { return ig.S(op, def) + pg.S(op, 0); };
    const SampleHeader& s = z->sample;
    const int root_override = ig.S(gen::kOverridingRootKey, -1);
    const int orig_pitch = s.original_pitch > 127 ? 60 : s.original_pitch;
    z->root_key = root_override >= 0 ? root_override : orig_pitch;

    const int64_t length = static_cast<int64_t>(s.end) - s.start;
    z->start = ig.S(gen::kStartAddrsOffset, 0) + 32768 * static_cast<int64_t>(ig.S(gen::kStartAddrsCoarseOffset, 0));
    z->end = length + ig.S(gen::kEndAddrsOffset, 0) + 32768 * static_cast<int64_t>(ig.S(gen::kEndAddrsCoarseOffset, 0));
    z->loop_start = static_cast<int64_t>(s.loop_start) - s.start + ig.S(gen::kStartloopAddrsOffset, 0) +
                    32768 * static_cast<int64_t>(ig.S(gen::kStartloopAddrsCoarseOffset, 0));
    z->loop_end = static_cast<int64_t>(s.loop_end) - s.start + ig.S(gen::kEndloopAddrsOffset, 0) +
                  32768 * static_cast<int64_t>(ig.S(gen::kEndloopAddrsCoarseOffset, 0));

    const uint32_t link_type = s.sample_type & 0x7fffu;
    z->has_linked_sample = (link_type == 2u || link_type == 4u || link_type == 8u) &&
                           s.sample_link < static_cast<uint32_t>(SampleCount());
    z->linked_sample_index = z->has_linked_sample ? s.sample_link : 0u;

    z->coarse_tune = ClampI(add(gen::kCoarseTune, 0), -120, 120);
    z->fine_tune = ClampI(add(gen::kFineTune, 0), -99, 99);
    z->scale_tuning = add(gen::kScaleTuning, 100);
    z->sample_modes = ig.U(gen::kSampleModes, 0) & 3;
    z->exclusive_class = ig.U(gen::kExclusiveClass, 0);
    z->attenuation = CentibelsToGain(static_cast<real>(ClampI(add(gen::kInitialAttenuation, 0), 0, 1440)));
    z->pan = static_cast<real>(ClampI(add(gen::kPan, 0), -500, 500)) / 500.0_r;
    z->vol_env.delay = TimecentsToSeconds(static_cast<real>(add(gen::kDelayVolEnv, -12000)));
    z->vol_env.attack = TimecentsToSeconds(static_cast<real>(add(gen::kAttackVolEnv, -12000)));
    z->vol_env.hold = TimecentsToSeconds(static_cast<real>(add(gen::kHoldVolEnv, -12000)));
    z->vol_env.decay = TimecentsToSeconds(static_cast<real>(add(gen::kDecayVolEnv, -12000)));
    z->vol_env.sustain = CentibelsToGain(static_cast<real>(ClampI(add(gen::kSustainVolEnv, 0), 0, 1440)));
    z->vol_env.release = TimecentsToSeconds(static_cast<real>(add(gen::kReleaseVolEnv, -12000)));
    z->filter_fc = AbsoluteCentsToHz(static_cast<real>(ClampI(add(gen::kInitialFilterFc, 13500), 1500, 13500)));
    z->filter_q = static_cast<real>(ClampI(add(gen::kInitialFilterQ, 0), 0, 960)) / 10.0_r;
  }

  Src src_{};
  bool parsed_ = false;
  char tag_[12] = {};
  int tag_len_ = 0;
  Span name_;
  Version version_;
  Chunk smpl_, sm24_;
  Table pdta_[9];
};

/* The memory form: a font in flash or RAM. */
class SoundFont : public SoundFontT<Memory> {
 public:
  using SoundFontT<Memory>::Parse;
  Error Parse(const uint8_t* bytes, uint32_t length) { return SoundFontT<Memory>::Parse(Memory{bytes, length}); }
  /* a name or other Span as a pointer into the font */
  const uint8_t* At(const Span& s) const { return Source().data + s.offset; }
};

}  // namespace sf2
}  // namespace bellows
