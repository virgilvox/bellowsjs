/*
 * Transcription of src/engines/soundfont.ts: SF2 presets and SFZ regions
 * to the zones the sampler plays (engines/sampler.h).
 *
 * ZonesFromSf2 is samplerBankFromSf2. It probes ZonesFor over the whole
 * key and velocity grid, stepping velocity to the next range boundary,
 * keeps each distinct zone once (the TypeScript's zoneId, the same twenty
 * fields compared), collapses a left sample and the right sample it links
 * to into one stereo zone, and maps the generators onto SampleZone as the
 * TypeScript does: attenuation to gain_db, the timecent envelope seconds
 * straight through (the delay stage dropped), sampleModes to the loop
 * mode, coarse and fine tune plus the sample's pitch correction into
 * fine_tune, the loop points kept only when they fit the data.
 *
 * ZonesFromSfz is samplerBankFromSfz: each distinct sample path loaded
 * once through the caller's loader, offset applied to the data and the
 * loop points, loop_end made exclusive, the sustain percent made linear,
 * an untouched ampeg left to the engine, and seq_length/seq_position
 * turned into round robin groups numbered in order of first appearance per
 * key and velocity range.
 *
 * SampleZone wants float frames. An SF2 stores 16-bit integers, so its
 * samples are decoded into the caller's float pool, each sample once, and
 * the zones point into it, as the TypeScript's subarrays point into its
 * cached sampleData. A stereo zone's two channels can differ in length when
 * the file says so; SampleZone has one frame count, and it is the shorter,
 * which is the length the TypeScript sampler plays.
 *
 * Once the zones are filled, `bank.Init(zones, count)` makes the
 * SamplerBank; zones, pool and loaded audio must outlive it.
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/engines/sampler.h"
#include "bellows/io/sf2.h"
#include "bellows/io/sfz.h"

namespace bellows {
namespace soundfont {

enum class Error : uint8_t {
  kOk = 0,
  kNoPreset,      // 'soundfont: no preset at bank B program P'
  kSf2,           // the SoundFont failed (zonesFor or sampleData): see sf2_error
  kLoader,        // the sample loader had nothing for a path (the TypeScript's throws)
  kPathTooLong,   // a joined sample path past the caller's buffer
  kCapacity,      // a caller array or the float pool too small
};

namespace detail {
inline float Log10(float x) { return log10f(x); }
inline double Log10(double x) { return log10(x); }
/* gainToDb from src/types.ts */
inline real GainToDb(real g) { return 20.0_r * Log10(g > 1e-10_r ? g : 1e-10_r); }

/* zoneId: the fields the TypeScript joins to deduplicate probed zones */
inline bool SameZone(const sf2::ResolvedZone& a, const sf2::ResolvedZone& b) {
  return a.sample_index == b.sample_index && a.key_lo == b.key_lo && a.key_hi == b.key_hi && a.vel_lo == b.vel_lo &&
         a.vel_hi == b.vel_hi && a.root_key == b.root_key && a.coarse_tune == b.coarse_tune &&
         a.fine_tune == b.fine_tune && a.sample_modes == b.sample_modes && a.attenuation == b.attenuation &&
         a.pan == b.pan && a.start == b.start && a.end == b.end && a.loop_start == b.loop_start &&
         a.loop_end == b.loop_end && a.vol_env.attack == b.vol_env.attack && a.vol_env.hold == b.vol_env.hold &&
         a.vol_env.decay == b.vol_env.decay && a.vol_env.sustain == b.vol_env.sustain &&
         a.vol_env.release == b.vol_env.release;
}

inline LoopMode LoopModeFromSf2(int sample_modes) {
  if (sample_modes == 1) return LoopMode::kLoop;
  if (sample_modes == 3) return LoopMode::kLoopRelease;
  return LoopMode::kNone;
}

inline int64_t Clamp64(int64_t v, int64_t lo, int64_t hi) { return v >= lo ? (v <= hi ? v : hi) : lo; }
}  // namespace detail

/* Where one decoded SF2 sample sits in the pool. */
struct DecodedSample {
  uint32_t index = 0;
  uint32_t offset = 0;
  uint32_t frames = 0;
};

/* The caller's memory for ZonesFromSf2. */
struct Sf2Storage {
  SampleZone* zones = nullptr;  // the result
  int zone_capacity = 0;
  sf2::ResolvedZone* resolved = nullptr;  // distinct zones found by the probe
  int resolved_capacity = 0;
  sf2::ResolvedZone* probe = nullptr;  // one ZonesFor answer
  int probe_capacity = 0;
  float* pool = nullptr;  // decoded sample frames
  uint32_t pool_capacity = 0;
  DecodedSample* decoded = nullptr;  // one per distinct sample decoded
  int decoded_capacity = 0;
};

struct Sf2Result {
  Error error = Error::kOk;
  sf2::Error sf2_error = sf2::Error::kOk;
  int zone_count = 0;
  int resolved_count = 0;
  int decoded_count = 0;
  uint32_t pool_used = 0;
};

namespace detail {
/* sampleData(i), decoded once into the pool */
template <class Src>
Error Decoded(const sf2::SoundFontT<Src>& sf, uint32_t index, const Sf2Storage& st, Sf2Result* res,
              const float** data, uint32_t* frames) {
  for (int i = 0; i < res->decoded_count; ++i) {
    if (st.decoded[i].index == index) {
      *data = st.pool + st.decoded[i].offset;
      *frames = st.decoded[i].frames;
      return Error::kOk;
    }
  }
  uint32_t n;
  sf2::Error e = sf.SampleFrames(static_cast<int>(index), &n);
  if (e != sf2::Error::kOk) {
    res->sf2_error = e;
    return Error::kSf2;
  }
  if (res->decoded_count >= st.decoded_capacity || n > st.pool_capacity - res->pool_used) return Error::kCapacity;
  float* at = st.pool + res->pool_used;
  if ((e = sf.ReadSample(static_cast<int>(index), 0, n, at)) != sf2::Error::kOk) {
    res->sf2_error = e;
    return Error::kSf2;
  }
  st.decoded[res->decoded_count++] = DecodedSample{index, res->pool_used, n};
  res->pool_used += n;
  *data = at;
  *frames = n;
  return Error::kOk;
}
}  // namespace detail

/*
 * samplerBankFromSf2 for one preset, into st.zones. The probe's distinct
 * zones land in st.resolved, in the order the TypeScript finds them.
 */
template <class Src>
Sf2Result ZonesFromSf2(const sf2::SoundFontT<Src>& sf, int bank, int program, const Sf2Storage& st) {
  Sf2Result res;
  const int preset = sf.GetPreset(bank, program);
  if (preset < 0) {
    res.error = Error::kNoPreset;
    return res;
  }
  for (int key = 0; key < 128; ++key) {
    int vel = 0;
    while (vel < 128) {
      int n;
      const sf2::Error e = sf.ZonesFor(preset, key, vel, st.probe, st.probe_capacity, &n);
      if (e != sf2::Error::kOk) {
        res.sf2_error = e;
        res.error = e == sf2::Error::kCapacity ? Error::kCapacity : Error::kSf2;
        return res;
      }
      if (n == 0) {
        ++vel;
        continue;
      }
      /* jump to the earliest range end so every velocity split is hit */
      int min_hi = 127;
      for (int i = 0; i < n; ++i) {
        const sf2::ResolvedZone& z = st.probe[i];
        bool seen = false;
        for (int j = 0; j < res.resolved_count && !seen; ++j) seen = detail::SameZone(st.resolved[j], z);
        if (!seen) {
          if (res.resolved_count >= st.resolved_capacity) {
            res.error = Error::kCapacity;
            return res;
          }
          st.resolved[res.resolved_count++] = z;
        }
        if (z.vel_hi < min_hi) min_hi = z.vel_hi;
      }
      vel = min_hi + 1 > vel + 1 ? min_hi + 1 : vel + 1;
    }
  }

  for (int i = 0; i < res.resolved_count; ++i) {
    const sf2::ResolvedZone& z = st.resolved[i];
    const uint32_t type = z.sample.sample_type & 0x7fffu;
    /* a right sample a left zone has paired with is skipped */
    if (type == 2u) {
      bool consumed = false;
      for (int j = 0; j < res.resolved_count && !consumed; ++j) {
        const sf2::ResolvedZone& l = st.resolved[j];
        consumed = (l.sample.sample_type & 0x7fffu) == 4u && l.has_linked_sample && l.linked_sample_index == z.sample_index;
      }
      if (consumed) continue;
    }
    if (res.zone_count >= st.zone_capacity) {
      res.error = Error::kCapacity;
      return res;
    }

    /* sampleZoneFromResolved */
    const float* full;
    uint32_t full_len;
    Error e = detail::Decoded(sf, z.sample_index, st, &res, &full, &full_len);
    if (e != Error::kOk) {
      res.error = e;
      return res;
    }
    const int64_t start = detail::Clamp64(z.start, 0, full_len);
    const int64_t end = detail::Clamp64(z.end, start, full_len);
    const uint32_t data_len = static_cast<uint32_t>(end - start);
    SampleZone out;
    out.data = full + start;
    out.frames = data_len;
    if (type == 4u && z.has_linked_sample) {
      const float* full_r;
      uint32_t len_r;
      if ((e = detail::Decoded(sf, z.linked_sample_index, st, &res, &full_r, &len_r)) != Error::kOk) {
        res.error = e;
        return res;
      }
      const int64_t r0 = start < len_r ? start : len_r;
      const int64_t r1 = end < len_r ? end : len_r;
      out.data_r = full_r + r0;
      if (static_cast<uint32_t>(r1 - r0) < out.frames) out.frames = static_cast<uint32_t>(r1 - r0);
    }
    const LoopMode mode = detail::LoopModeFromSf2(z.sample_modes);
    const int64_t loop_start = z.loop_start - start;
    const int64_t loop_end = z.loop_end - start;
    const bool loop_valid = mode != LoopMode::kNone && loop_start >= 0 && loop_end > loop_start + 1 &&
                            loop_end <= static_cast<int64_t>(data_len);
    out.sample_rate = static_cast<real>(z.sample.sample_rate);
    out.root_key = static_cast<real>(z.root_key);
    out.fine_tune = static_cast<real>(z.fine_tune + z.coarse_tune * 100 + z.sample.pitch_correction);
    out.key_lo = static_cast<real>(z.key_lo);
    out.key_hi = static_cast<real>(z.key_hi);
    out.vel_lo = static_cast<real>(z.vel_lo);
    out.vel_hi = static_cast<real>(z.vel_hi);
    out.has_loop_start = out.has_loop_end = loop_valid;
    out.loop_start = loop_valid ? static_cast<real>(loop_start) : 0.0_r;
    out.loop_end = loop_valid ? static_cast<real>(loop_end) : 0.0_r;
    out.loop_mode = loop_valid ? mode : LoopMode::kNone;
    out.gain_db = detail::GainToDb(z.attenuation);
    out.pan = z.pan;
    out.has_env = true;
    out.env.attack = z.vol_env.attack;
    out.env.hold = z.vol_env.hold;
    out.env.decay = z.vol_env.decay;
    out.env.sustain = z.vol_env.sustain;
    out.env.release = z.vol_env.release;
    st.zones[res.zone_count++] = out;
  }
  return res;
}

/* LoadedSample: what a loader returns for a path. */
struct LoadedSample {
  const float* data = nullptr;
  uint32_t frames = 0;
  real sample_rate = 44100.0_r;
};

/* The caller's sample loader. path is NUL terminated; the audio must
 * outlive the bank. Return false when there is nothing at the path. */
using SampleLoader = bool (*)(void* context, const char* path, uint32_t length, LoadedSample* out);

/* The caller's memory for ZonesFromSfz. */
struct SfzStorage {
  SampleZone* zones = nullptr;  // one per region
  uint32_t zone_capacity = 0;
  LoadedSample* loaded = nullptr;  // one per region: the cache by path
  char* path = nullptr;            // one joined sample path at a time
  uint32_t path_capacity = 0;
};

struct SfzResult {
  Error error = Error::kOk;
  uint32_t zone_count = 0;
  uint32_t loads = 0;      // loader calls, one per distinct path
  uint32_t failed_at = 0;  // the region a loader or path failed on
};

namespace detail {
/* the two regions' joined, normalized sample paths are equal */
inline bool SamePath(const sfz::Region& a, const sfz::Region& b) {
  const sfz::Text pa[2] = {a.sample_dir, a.sample}, pb[2] = {b.sample_dir, b.sample};
  if (pa[0].len + pa[1].len != pb[0].len + pb[1].len) return false;
  uint32_t ia = 0, ja = 0, ib = 0, jb = 0;
  for (;;) {
    while (ia < 2 && ja >= pa[ia].len) ++ia, ja = 0;
    while (ib < 2 && jb >= pb[ib].len) ++ib, jb = 0;
    if (ia == 2 || ib == 2) return ia == 2 && ib == 2;
    char ca = pa[ia].ptr[ja++], cb = pb[ib].ptr[jb++];
    if (ca == '\\') ca = '/';
    if (cb == '\\') cb = '/';
    if (ca != cb) return false;
  }
}

inline LoopMode LoopModeFromSfz(sfz::LoopMode m, bool has_loop_points) {
  switch (m) {
    case sfz::LoopMode::kLoopContinuous:
      return LoopMode::kLoop;
    case sfz::LoopMode::kLoopSustain:
      return LoopMode::kLoopRelease;
    case sfz::LoopMode::kNoLoop:
    case sfz::LoopMode::kOneShot:
      return LoopMode::kNone;
    default:
      return has_loop_points ? LoopMode::kLoop : LoopMode::kNone;
  }
}

inline bool SameRange(const sfz::Region& a, const sfz::Region& b) {
  return a.lokey == b.lokey && a.hikey == b.hikey && a.lovel == b.lovel && a.hivel == b.hivel &&
         a.seq_length == b.seq_length;
}
}  // namespace detail

/* samplerBankFromSfz over parsed regions, into st.zones. */
inline SfzResult ZonesFromSfz(const sfz::Region* regions, uint32_t count, SampleLoader loader, void* context,
                              const SfzStorage& st) {
  SfzResult res;
  if (count > st.zone_capacity) {
    res.error = Error::kCapacity;
    return res;
  }
  real next_group = 1.0_r;
  for (uint32_t i = 0; i < count; ++i) {
    const sfz::Region& r = regions[i];
    int cached = -1;
    for (uint32_t j = 0; j < i && cached < 0; ++j) {
      if (detail::SamePath(regions[j], r)) cached = static_cast<int>(j);
    }
    if (cached >= 0) {
      st.loaded[i] = st.loaded[cached];
    } else {
      const uint32_t len = sfz::SamplePath(r, st.path, st.path_capacity);
      if (len >= st.path_capacity) {
        res.error = Error::kPathTooLong;
        res.failed_at = i;
        return res;
      }
      st.path[len] = 0;
      ++res.loads;
      if (!loader(context, st.path, len, &st.loaded[i])) {
        res.error = Error::kLoader;
        res.failed_at = i;
        return res;
      }
    }
    const LoadedSample& loaded = st.loaded[i];

    SampleZone z;
    const real fl = floor(r.offset);
    const real offset = fl > 0.0_r ? fl : 0.0_r;
    const uint32_t skip = offset < static_cast<real>(loaded.frames) ? static_cast<uint32_t>(offset) : loaded.frames;
    z.data = loaded.data ? loaded.data + skip : nullptr;
    z.frames = loaded.frames - skip;

    const bool has_points = r.has_loop_start && r.has_loop_end;
    z.loop_mode = detail::LoopModeFromSfz(r.loop_mode, has_points);
    if (z.loop_mode != LoopMode::kNone && has_points) {
      z.has_loop_start = z.has_loop_end = true;
      z.loop_start = r.loop_start - offset;
      z.loop_end = r.loop_end + 1.0_r - offset;
    }
    if (r.seq_length > 1.0_r) {
      real g = 0.0_r;
      for (uint32_t j = 0; j < i; ++j) {
        if (regions[j].seq_length > 1.0_r && detail::SameRange(regions[j], r)) {
          g = st.zones[j].round_robin_group;
          break;
        }
      }
      if (g == 0.0_r) {
        g = next_group;
        next_group += 1.0_r;
      }
      z.has_round_robin = true;
      z.round_robin_group = g;
      z.seq_position = r.seq_position;
    }
    z.sample_rate = loaded.sample_rate;
    z.root_key = r.pitch_keycenter;
    z.fine_tune = r.tune + r.transpose * 100.0_r;
    z.key_lo = r.lokey;
    z.key_hi = r.hikey;
    z.vel_lo = r.lovel;
    z.vel_hi = r.hivel;
    z.gain_db = r.volume;
    z.pan = Clamp(r.pan / 100.0_r, -1.0_r, 1.0_r);
    const sfz::Envelope& e = r.ampeg;
    const bool default_ampeg = e.delay == 0.0_r && e.attack == 0.0_r && e.hold == 0.0_r && e.decay == 0.0_r &&
                               e.sustain == 100.0_r && e.release == 0.0_r;
    if (!default_ampeg) {
      z.has_env = true;
      z.env.attack = e.attack;
      z.env.hold = e.hold;
      z.env.decay = e.decay;
      z.env.sustain = Clamp(e.sustain / 100.0_r, 0.0_r, 1.0_r);
      z.env.release = e.release;
    }
    st.zones[res.zone_count++] = z;
  }
  return res;
}

}  // namespace soundfont
}  // namespace bellows
