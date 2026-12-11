/* Transcription of src/engines/sampler.ts: sample playback over zones of
 * audio the caller owns.
 *
 * A SampleZone points at float frames (flash arrays on a board, module
 * memory in the WebAssembly build) and carries the mapping the TypeScript
 * zone carries. A SamplerBank is a view over an array of them plus the round
 * robin counter; it owns nothing. Sampler is the voice: up to eight zones
 * layered per note, each read with the TypeScript's 4-point Catmull-Rom,
 * looped with its equal power crossfade, and shaped by the zone's AHDSR or
 * the voice's ADSR params.
 *
 * ROUND ROBIN STATE lives in the SamplerBank, not in the voice. The
 * TypeScript keeps one counter per makeSamplerEngine call and every voice
 * that def creates advances it on every note on, so successive notes cycle
 * across pooled voices, and two channels built from the same registered
 * bank share it. Give every voice of every channel playing one bank the same
 * SamplerBank and the cycle is the browser's.
 *
 * PRECISION. The TypeScript read position is a double. A float one loses
 * part of every increment to rounding once the position is in the
 * thousands, and the loss is systematic, so the pitch audibly drifts against
 * the reference over a long note. The position here is 32.32 fixed point in
 * an int64: the increment is exact for the life of the note, and only its
 * rounding to 2^-32 of a frame remains. The playback rate is worked out in
 * double at note on (one log2 per note, one exp2 per layer), because the
 * float version of the same formula is several ulps out, and that error is a
 * fixed pitch offset that accumulates exactly like the one the fixed point
 * removes. Measured on the sampler row of packages/bellows-wasm/test/banks.mjs:
 * 2.1e-3 with the note on in float, 4.8e-5 in double. The two double calls
 * cost 3.9 KB of flash on Cortex-M7 and 4.8 KB on Cortex-M4 over their float
 * forms (arm-none-eabi-g++ 11.3.1, the size report's flags). Nothing per
 * sample is double.
 *
 * VELOCITY CROSSFADE is the bank's, as in the TypeScript (SamplerBankOptions
 * velXfade): a width in velocity units, 0 for the hard switch at each
 * zone's velocity range. Above 0 a zone also sounds within half the width
 * of its range's edges, at the equal power weight VelCrossfadeGain gives,
 * centred on the half step between adjacent layers so the two sum to
 * constant power. The kernel builds registered banks at 0, so a bank
 * played through the kernel never fades; a program that builds its own
 * bank sets it in Init.
 *
 * A zone with no frames matches and takes its layer slot as in the
 * TypeScript but stays silent, where the TypeScript reads an empty array
 * once and emits one NaN sample. */
#pragma once
#include <math.h>
#include <stdint.h>
#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/envelopes.h"

namespace bellows {

enum class LoopMode : uint8_t { kNone = 0, kLoop = 1, kLoopRelease = 2 };

/* Zone amplitude envelope, times in seconds, sustain 0..1 linear. */
struct SampleZoneEnv {
  real attack = 0.0_r, hold = 0.0_r, decay = 0.0_r, sustain = 1.0_r, release = 0.0_r;
};

/* One zone: the TypeScript SampleZone with each optional field split into
 * a flag and a value. The defaults are what the TypeScript reads for an
 * absent field. data_r non-null makes the zone stereo, and both channels
 * are `frames` long. Loop points are frames, and a float holds them exactly
 * up to 2^24 (six minutes at 44.1 kHz). */
struct SampleZone {
  const float* data = nullptr;
  const float* data_r = nullptr;
  uint32_t frames = 0;
  real sample_rate = 44100.0_r;
  real root_key = 60.0_r;
  real fine_tune = 0.0_r; /* cents, positive plays sharper */
  real key_lo = 0.0_r, key_hi = 127.0_r;
  real vel_lo = 0.0_r, vel_hi = 127.0_r;
  bool has_loop_start = false, has_loop_end = false;
  real loop_start = 0.0_r; /* inclusive */
  real loop_end = 0.0_r;   /* exclusive */
  LoopMode loop_mode = LoopMode::kNone;
  real gain_db = 0.0_r;
  real pan = 0.0_r;
  bool has_env = false;
  SampleZoneEnv env;
  bool has_round_robin = false;
  real round_robin_group = 0.0_r;
  real seq_position = 1.0_r; /* 1-based slot in the cycle */
};

/*
 * velCrossfadeGain: one zone's equal power weight at a velocity, with the
 * fade `width` velocity units wide and centred on the half step past each
 * edge of the zone's range. Edges at 0 and 127 never fade. A width at or
 * below 0 is the hard switch, 1 inside the range and 0 outside; a NaN width
 * takes the fading path, as in the TypeScript, where it silences a zone
 * whose range starts above 0.
 */
inline real VelCrossfadeGain(const SampleZone& z, real vel, real width) {
  if (width <= 0.0_r) return vel >= z.vel_lo && vel <= z.vel_hi ? 1.0_r : 0.0_r;
  real g = 1.0_r;
  if (z.vel_lo > 0.0_r) {
    const real t = Clamp((vel - (z.vel_lo - 0.5_r - width / 2.0_r)) / width, 0.0_r, 1.0_r);
    g *= fm::Sin((t * kPi) / 2.0_r);
  }
  if (z.vel_hi < 127.0_r) {
    const real t = Clamp((vel - (z.vel_hi + 0.5_r - width / 2.0_r)) / width, 0.0_r, 1.0_r);
    g *= fm::Cos((t * kPi) / 2.0_r);
  }
  return g;
}

/* The zones of one instrument and the round robin counter every voice
 * playing them shares. A view: the zones and their audio stay the
 * caller's, and must outlive every voice given this bank. */
class SamplerBank {
 public:
  /* vel_xfade is SamplerBankOptions.velXfade: the crossfade width in
   * velocity units, 0 (the default) for the hard switch. */
  void Init(const SampleZone* zones, int count, real vel_xfade = 0.0_r) {
    zones_ = zones;
    count_ = zones ? count : 0;
    rr_ = 0;
    vel_xfade_ = vel_xfade;
  }

  int Count() const { return count_; }
  real VelXfade() const { return vel_xfade_; }

  /* velGain: a zone's crossfade weight at a velocity, at this bank's width. */
  real VelGain(const SampleZone& z, real vel) const { return VelCrossfadeGain(z, vel, vel_xfade_); }

  /* The counter value for the next note, advanced as the TypeScript's
   * `this.rr.count++` is: once per note on, whatever it matches. */
  uint32_t NextRoundRobin() { return rr_++; }

  /* zonesFor in the TypeScript, into out[0 .. max): every zone outside a
   * round robin group that matches, in bank order, then for each group in
   * the order its first matching member appears, the member at rr modulo
   * the group's matching size after a stable sort by seq_position. Returns
   * how many it wrote. Note on rate, no allocation. */
  int ZonesFor(int key, int vel, uint32_t rr, const SampleZone** out, int max) const {
    int n = 0;
    for (int j = 0; j < count_ && n < max; ++j) {
      const SampleZone& z = zones_[j];
      if (!Matches(z, key, vel) || z.has_round_robin) continue;
      out[n++] = &z;
    }
    for (int j = 0; j < count_ && n < max; ++j) {
      const SampleZone& z = zones_[j];
      if (!Matches(z, key, vel) || !z.has_round_robin) continue;
      if (SeenGroupBefore(j, key, vel)) continue;
      /* matching members of this group, from its first one on */
      uint32_t size = 0;
      for (int k = j; k < count_; ++k) {
        if (InGroup(zones_[k], z.round_robin_group, key, vel)) ++size;
      }
      const uint32_t want = rr % size;
      for (int k = j; k < count_; ++k) {
        if (!InGroup(zones_[k], z.round_robin_group, key, vel)) continue;
        if (RankInGroup(k, j, key, vel) == want) {
          out[n++] = &zones_[k];
          break;
        }
      }
    }
    return n;
  }

 private:
  /* zonesFor's test: the key range, then the velocity range, or with a
   * crossfade a weight above 1e-6. */
  bool Matches(const SampleZone& z, int key, int vel) const {
    const real k = static_cast<real>(key);
    const real v = static_cast<real>(vel);
    if (k < z.key_lo || k > z.key_hi) return false;
    if (vel_xfade_ > 0.0_r) return !(VelCrossfadeGain(z, v, vel_xfade_) <= 1e-6_r);
    return !(v < z.vel_lo || v > z.vel_hi);
  }

  bool InGroup(const SampleZone& z, real group, int key, int vel) const {
    return z.has_round_robin && z.round_robin_group == group && Matches(z, key, vel);
  }

  bool SeenGroupBefore(int j, int key, int vel) const {
    for (int k = 0; k < j; ++k) {
      if (InGroup(zones_[k], zones_[j].round_robin_group, key, vel)) return true;
    }
    return false;
  }

  /* Position of member k in the group's stable sort by seq_position: the
   * members that sort before it, by a smaller position or an equal one
   * earlier in the bank. first is the group's first matching member. */
  uint32_t RankInGroup(int k, int first, int key, int vel) const {
    const real group = zones_[k].round_robin_group;
    const real seq = zones_[k].seq_position;
    uint32_t rank = 0;
    for (int m = first; m < count_; ++m) {
      if (m == k || !InGroup(zones_[m], group, key, vel)) continue;
      const real s = zones_[m].seq_position;
      if (s < seq || (s == seq && m < k)) ++rank;
    }
    return rank;
  }

  const SampleZone* zones_ = nullptr;
  int count_ = 0;
  uint32_t rr_ = 0;
  real vel_xfade_ = 0.0_r;
};

/* Adsr plus a hold stage, HoldAdsr in the TypeScript: once the attack
 * reaches peak the level stays at 1 for the hold time, then the Adsr
 * resumes with its decay. Release cancels any pending hold. */
class HoldAdsr {
 public:
  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    adsr_.Init(sr_);
    hold_samples_ = 0;
    hold_left_ = 0;
    peaked_ = false;
  }

  void Set(real attack, real hold, real decay, real sustain, real release) {
    /* the TypeScript Adsr ignores a call carrying any non-finite argument */
    if (isfinite(attack) && isfinite(decay) && isfinite(sustain) && isfinite(release)) {
      adsr_.Set(attack, decay, sustain, release);
    }
    /* Math.max(0, Math.round(hold * rate)), bounded so the cast is defined */
    const real h = fm::Floor(hold * sr_ + 0.5_r);
    hold_samples_ = h > 0.0_r ? (h < 1.0e9_r ? static_cast<int32_t>(h) : 1000000000) : 0;
  }

  void Trigger() {
    adsr_.Reset();
    adsr_.Trigger();
    hold_left_ = 0;
    peaked_ = false;
  }

  void Release() {
    hold_left_ = 0;
    peaked_ = true;
    adsr_.Release();
  }

  inline real Next() {
    if (hold_left_ > 0) {
      --hold_left_;
      return 1.0_r;
    }
    const real v = adsr_.Process();
    if (!peaked_ && v >= 1.0_r) {
      peaked_ = true;
      hold_left_ = hold_samples_;
    }
    return v;
  }

  bool Active() const { return hold_left_ > 0 || adsr_.Active(); }

 private:
  real sr_ = 48000.0_r;
  Adsr adsr_;
  int32_t hold_samples_ = 0, hold_left_ = 0;
  bool peaked_ = false;
};

namespace sampler_detail {
template <bool kDouble>
struct Pos {
  using T = int64_t;
};
template <>
struct Pos<true> {
  using T = double;
};
}  // namespace sampler_detail

class Sampler {
 public:
  struct Params {
    real attack = 0.002_r;
    real decay = 0.1_r;
    real sustain = 1.0_r;
    real release = 0.25_r;
    real loop_xfade = 8.0_r; /* ms */
    real veltrack = 100.0_r; /* % */
    real gain = 0.0_r;       /* dB */
    real pan = 0.0_r;
  };

  static constexpr int kMaxLayers = 8;

  void Init(real sample_rate, SamplerBank* bank) {
    Params d;
    Init(sample_rate, bank, d);
  }

  void Init(real sample_rate, SamplerBank* bank, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    bank_ = bank;
    p_ = p;
    for (auto& lay : layers_) {
      lay.zone = nullptr;
      lay.playing = false;
      lay.env.Init(sr_);
    }
  }

  /* Live change, as setParam does in the JS: the four envelope params
   * reshape the layers that play on the voice's envelope (a zone with its
   * own keeps it); the rest are read at the next note on. */
  void SetParams(const Params& p) {
    p_ = p;
    for (auto& lay : layers_) {
      if (lay.playing && lay.zone && !lay.zone->has_env) {
        lay.env.Set(p_.attack, 0.0_r, p_.decay, p_.sustain, p_.release);
      }
    }
  }

  void NoteOn(real freq, real vel) {
    /* ftom, in double: see PRECISION above */
    const double played = 69.0 + 12.0 * log2(static_cast<double>(freq) / 440.0);
    const int key = RoundClampKey(played);
    const real v127 = Clamp(fm::Floor(vel * 127.0_r + 0.5_r), 0.0_r, 127.0_r);
    const int vel127 = static_cast<int>(v127);
    const SampleZone* zones[kMaxLayers];
    const uint32_t rr = bank_ ? bank_->NextRoundRobin() : 0u;
    const int n = bank_ ? bank_->ZonesFor(key, vel127, rr, zones, kMaxLayers) : 0;
    const real vel_gain = 1.0_r - (p_.veltrack / 100.0_r) * (1.0_r - vel * vel);
    const real engine_gain = fm::DbToGain(p_.gain) * vel_gain;
    for (int i = 0; i < kMaxLayers; ++i) {
      Layer& lay = layers_[i];
      lay.zone = i < n ? zones[i] : nullptr;
      if (!lay.zone) {
        lay.playing = false;
        continue;
      }
      StartLayer(lay, *lay.zone, played, engine_gain, static_cast<real>(vel127));
    }
  }

  void NoteOff() {
    for (auto& lay : layers_) {
      if (!lay.playing) continue;
      lay.env.Release();
      if (lay.zone && lay.zone->loop_mode == LoopMode::kLoopRelease) lay.looping = false;
    }
  }

  void Process(float* l, float* r, int from, int to) {
    for (auto& lay : layers_) {
      if (!lay.playing || !lay.zone) continue;
      const SampleZone& zone = *lay.zone;
      const float* data = zone.data;
      const float* data_r = lay.stereo ? zone.data_r : data;
      const uint32_t frames = zone.frames;
      const Pos rate = lay.rate;
      const Pos xf_start = lay.loop_end - lay.xf_fixed;
      Pos pos = lay.pos;
      for (int i = from; i < to; ++i) {
        const real g = lay.env.Next();
        if (!lay.env.Active()) {
          lay.playing = false;
          break;
        }
        real sl, sr;
        if (lay.looping && lay.xf > 0.0_r && pos >= xf_start) {
          const real t = XfAngle(pos - xf_start, lay.xf);
          const real w_out = fm::Cos(t);
          const real w_in = fm::Sin(t);
          const Pos pre = pos - lay.loop_len;
          sl = w_out * ReadCubic(data, frames, pos) + w_in * ReadCubic(data, frames, pre);
          sr = lay.stereo ? w_out * ReadCubic(data_r, frames, pos) + w_in * ReadCubic(data_r, frames, pre) : sl;
        } else {
          sl = ReadCubic(data, frames, pos);
          sr = lay.stereo ? ReadCubic(data_r, frames, pos) : sl;
        }
        l[i] += sl * lay.gain_l * g;
        r[i] += sr * lay.gain_r * g;
        pos += rate;
        if (lay.looping) {
          /* the TypeScript's `while (pos >= loopEnd) pos -= loopLen`, as the
           * remainder it lands on, so an absurd rate cannot spin here */
          if (pos >= lay.loop_end) pos = WrapLoop(pos, lay);
        } else if (pos >= lay.end_pos) {
          lay.playing = false;
          break;
        }
      }
      lay.pos = pos;
    }
  }

  bool Active() const {
    for (const auto& lay : layers_) if (lay.playing) return true;
    return false;
  }

 private:
  static constexpr real kHalfPi = 1.5707963267948966_r;
  static constexpr double kFixedOne = 4294967296.0; /* 2^32 */

  /* A position in frames: 32.32 fixed point in the float build, the JS's own double in the
   * double build, which then computes what the JS does. */
  using Pos = sampler_detail::Pos<kRealIsDouble>::T;

  /* One playing zone. */
  struct Layer {
    const SampleZone* zone = nullptr;
    HoldAdsr env;
    bool playing = false, stereo = false, looping = false;
    Pos pos = 0, rate = 0;
    Pos loop_start = 0, loop_end = 0, loop_len = 0, end_pos = 0;
    /* crossfade window in source frames, 0 disables the fade */
    real xf = 0.0_r;
    Pos xf_fixed = 0;
    real gain_l = 0.0_r, gain_r = 0.0_r;
  };

  /* Frames to 32.32. NaN (a NaN or negative note frequency) lands on 0 and
   * magnitudes on 2^30 frames, so the conversion is always defined and a
   * position plus a rate cannot overflow. 2^30 frames is more float audio
   * than a 32-bit address space holds. */
  static int64_t ToFixed(double frames) {
    if (!(frames == frames)) return 0;
    const double lim = 1073741824.0;
    const double f = frames > lim ? lim : (frames < -lim ? -lim : frames);
    return static_cast<int64_t>(floor(f * kFixedOne + 0.5));
  }

  /* past the loop end: the remainder in 32.32 (an absurd rate cannot spin), the JS while loop
   * in double, which a rate bounded by the pitch range ends in a step or two */
  static int64_t WrapLoop(int64_t pos, const Layer& lay) {
    const int64_t start = static_cast<int64_t>(lay.loop_start);
    return start + (pos - start) % static_cast<int64_t>(lay.loop_len);
  }
  static double WrapLoop(double pos, const Layer& lay) {
    int guard = 0;
    while (pos >= lay.loop_end && guard++ < 1024) pos -= lay.loop_len;
    return pos;
  }

  static int64_t ToPosImpl(double frames, int64_t) { return ToFixed(frames); }
  static double ToPosImpl(double frames, double) { return frames; }
  static Pos ToPos(double frames) { return ToPosImpl(frames, Pos{}); }

  /* the crossfade's angle, (pos - start) / xf * pi/2, at either position type */
  static real XfAngle(int64_t d, real xf) { return (static_cast<real>(d) * kPhaseToUnit / xf) * kHalfPi; }
  static real XfAngle(double d, real xf) { return static_cast<real>((d / xf) * kHalfPi); }

  /* clamp(Math.round(x), 0, 127), with NaN landing on 0 as clamp() sends it */
  static int RoundClampKey(double x) {
    const double r = floor(x + 0.5);
    if (!(r >= 0.0)) return 0;
    return r > 127.0 ? 127 : static_cast<int>(r);
  }

  /* readCubic: Catmull-Rom at a fixed point position, indices clamped at
   * the edges. The TypeScript clamps y0 only below and y2, y3 only above,
   * because the positions it reaches cannot leave the data any other way;
   * both ends are clamped here so a bad zone cannot read out of bounds. */
  static real ReadCubic(const float* d, uint32_t frames, int64_t pos) {
    const int64_t i = pos >> 32;
    const real t = static_cast<real>(static_cast<uint32_t>(pos)) * kPhaseToUnit;
    const int64_t last = static_cast<int64_t>(frames) - 1;
    const real y0 = d[Edge(i - 1, last)];
    const real y1 = d[Edge(i, last)];
    const real y2 = d[Edge(i + 1, last)];
    const real y3 = d[Edge(i + 2, last)];
    return y1 + 0.5_r * t * (y2 - y0 + t * (2.0_r * y0 - 5.0_r * y1 + 4.0_r * y2 - y3 + t * (3.0_r * (y1 - y2) + y3 - y0)));
  }

  /* the double build's readCubic: the JS floor and fraction of a double position */
  static real ReadCubic(const float* d, uint32_t frames, double pos) {
    const double fi = floor(pos);
    const real t = static_cast<real>(pos - fi);
    const int64_t i = fi >= -1.0e9 && fi <= 1.0e9 ? static_cast<int64_t>(fi) : 0;
    const int64_t last = static_cast<int64_t>(frames) - 1;
    const real y0 = d[Edge(i - 1, last)];
    const real y1 = d[Edge(i, last)];
    const real y2 = d[Edge(i + 1, last)];
    const real y3 = d[Edge(i + 2, last)];
    return y1 + 0.5_r * t * (y2 - y0 + t * (2.0_r * y0 - 5.0_r * y1 + 4.0_r * y2 - y3 + t * (3.0_r * (y1 - y2) + y3 - y0)));
  }

  static int64_t Edge(int64_t i, int64_t last) { return i < 0 ? 0 : (i > last ? last : i); }

  void StartLayer(Layer& lay, const SampleZone& zone, double played, real engine_gain, real vel127) {
    if (!zone.data || zone.frames == 0) {
      lay.playing = false;
      return;
    }
    const double semis = played - zone.root_key + zone.fine_tune / 100.0;
    lay.rate = ToPos((kRealIsDouble ? pow(2.0, semis / 12.0) : exp2(semis / 12.0)) *
                     (static_cast<double>(zone.sample_rate) / sr_));
    lay.pos = 0;
    lay.stereo = zone.data_r != nullptr;
    const double data_len = static_cast<double>(zone.frames);
    lay.end_pos = ToPos(data_len - 1.0);

    const real total = fm::DbToGain(zone.gain_db) * engine_gain * bank_->VelGain(zone, vel127);
    const real pan = Clamp(zone.pan + p_.pan, -1.0_r, 1.0_r);
    if (lay.stereo) {
      /* stereo zones keep unity per channel at center; pan is a balance */
      lay.gain_l = total * (1.0_r - pan < 1.0_r ? 1.0_r - pan : 1.0_r);
      lay.gain_r = total * (1.0_r + pan < 1.0_r ? 1.0_r + pan : 1.0_r);
    } else {
      const real angle = ((pan + 1.0_r) * kPi) / 4.0_r;
      lay.gain_l = total * fm::Cos(angle);
      lay.gain_r = total * fm::Sin(angle);
    }

    const double ls = zone.has_loop_start ? zone.loop_start : 0.0;
    const double le = zone.has_loop_end ? zone.loop_end : data_len;
    lay.looping = zone.loop_mode != LoopMode::kNone && le > ls + 1.0 && le <= data_len && ls >= 0.0;
    lay.xf = 0.0_r;
    lay.xf_fixed = 0;
    if (lay.looping) {
      lay.loop_start = ToPos(ls);
      lay.loop_end = ToPos(le);
      lay.loop_len = lay.loop_end - lay.loop_start;
      /* the pre-loop read needs xf frames before the loop start */
      double xf = (static_cast<double>(p_.loop_xfade) / 1000.0) * zone.sample_rate;
      const double len = le - ls;
      if (len - 1.0 < xf) xf = len - 1.0;
      if (ls < xf) xf = ls;
      if (xf >= 1.0) {
        lay.xf = static_cast<real>(xf);
        lay.xf_fixed = ToPos(xf);
      }
    }

    if (zone.has_env) {
      lay.env.Set(zone.env.attack, zone.env.hold, zone.env.decay, zone.env.sustain, zone.env.release);
    } else {
      lay.env.Set(p_.attack, 0.0_r, p_.decay, p_.sustain, p_.release);
    }
    lay.env.Trigger();
    lay.playing = true;
  }

  real sr_ = 48000.0_r;
  SamplerBank* bank_ = nullptr;
  Params p_;
  Layer layers_[kMaxLayers];
};

}  // namespace bellows
