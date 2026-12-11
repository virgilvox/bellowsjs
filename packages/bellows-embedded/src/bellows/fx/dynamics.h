/* Transcription of src/fx/dynamics.ts: Compressor, Limiter, Gate,
 * Transient.
 *
 * All four are stereo in-place effects driven by one mono sidechain,
 * max(|l|, |r|), so the stereo image does not wander when one channel
 * dips. Level detection runs in the dB domain: rectified sample to dB
 * with a -96 dB floor, then asymmetric one-pole smoothing.
 *
 * Each class stands alone with no shared base and no virtuals, so a
 * sketch that only gates never links the limiter's sliding-window code
 * or its lookahead buffers.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/delayline.h"
#include "bellows/dsp/oversample.h"

namespace bellows {

/* Detector floor. Everything quieter than this reads as -96 dB. In double, the value of the
 * TypeScript's Math.pow(10, -96 / 20) to the last bit; in float, the float it always was. */
inline constexpr real kDynFloorDb = -96.0_r;
inline constexpr real kDynFloorLin = kRealIsDouble ? 1.5848931924611141e-5_r : 1.58489319e-5_r;
/* 20 log10 x = 6.0206 log2 x, and log2 is the cheap one in fm::. */
inline constexpr real kDynLog2ToDb = 6.020599913279624_r;
/* The TypeScript's DB_TO_LN, Math.LN10 / 20: its gains are exp(db * DB_TO_LN). */
inline constexpr real kDynDbToLn = 2.302585092994046_r / 20.0_r;

/* Rectified sample to dB with a -96 dB floor. The double build computes the TypeScript's
 * 20 * Math.log10(x); the float build keeps the cheaper log2 form. */
inline real LevelDb(real x) {
  if (!(x > kDynFloorLin)) return kDynFloorDb;
  if constexpr (kRealIsDouble) {
    return 20.0_r * log10(x);
  } else {
    return kDynLog2ToDb * fm::Log2(x);
  }
}

/* A gain in dB to linear, as the detectors apply it: Math.exp(db * DB_TO_LN) in double, as the
 * TypeScript writes it, and the float build's DbToGain. */
inline real DynGain(real db) {
  if constexpr (kRealIsDouble) {
    return fm::Exp(db * kDynDbToLn);
  } else {
    return fm::DbToGain(db);
  }
}

/* One-pole coefficient reaching 63 percent of a step in time_sec. */
inline real OnePoleCoef(real time_sec, real sample_rate) {
  return time_sec <= 0.0_r ? 1.0_r : 1.0_r - fm::Exp(-1.0_r / (time_sec * sample_rate));
}

/*
 * A time in seconds times a sample rate, turned into a sample count.
 *
 * The clamping is done in float, before the cast, and the low test is
 * negated so NaN takes it. Both operands come from the caller: a rate read
 * back from an SDK can be NaN or negative, and every product of one with a
 * clamped time is then NaN too. static_cast<int32_t> of that is undefined,
 * and UBSan says so ("nan is outside the range of representable values of
 * type 'int'", measured at dynamics.h:110 with Init(NAN)). Clamping after
 * the cast, which is what the compressor used to do, is already too late.
 * For a finite in-range product this truncates exactly as the bare cast
 * did, so no parity row moves.
 *
 * The default ceiling is 2^30 rather than INT32_MAX because
 * static_cast<float>(INT32_MAX) rounds UP to 2147483648, so the `>` test
 * would let that exact value through into the undefined cast it exists to
 * prevent. 2^30 is exactly representable in float and is a billion samples,
 * six hours at 48 kHz, so no counter here can reach it.
 */
inline constexpr int32_t kSampleCountMax = 1 << 30;

inline int32_t SampleCount(real samples, int32_t max = kSampleCountMax) {
  if (!(samples >= 0.0_r)) return 0;
  const real m = static_cast<real>(max);
  return samples > m ? max : static_cast<int32_t>(samples);
}

/* ------------------------------------------------------------------ */
/* Compressor                                                          */
/* ------------------------------------------------------------------ */

/* Averaging time of the crest factor trackers, per Giannoulis et al. */
inline constexpr real kCompCrestTc = 0.2_r;

/*
 * Feedforward stereo-linked compressor. The sidechain level is smoothed
 * in dB with attack/release ballistics, then a quadratic soft knee static
 * curve computes the gain.
 *
 * Program-dependent release: two release constants, the configured time
 * and a quarter of it, blended by the sidechain crest factor. Peak and
 * RMS power are tracked with the same 200 ms one-pole (Giannoulis et al.,
 * "Digital Dynamic Range Compressor Design", JAES 2012). A steady sine
 * has crest^2 = 2 and gets the full release time; percussive material
 * with crest^2 >= 8 gets the quarter time; values between blend linearly.
 *
 * Lookahead delays the audio path while the detector reads the undelayed
 * input, so the gain is already down when a step transient reaches the
 * output. kMaxLookaheadMs sizes those two delay lines and nothing else,
 * which is why it is a template parameter: the JS pays for its 10 ms
 * ceiling whether the user asks for lookahead or not.
 */
template <int kMaxLookaheadMs = 10, int kSampleRate = BELLOWS_SAMPLE_RATE>
class Compressor {
 public:
  static constexpr uint32_t kMaxLookSamples =
      (static_cast<uint32_t>(kMaxLookaheadMs) * kSampleRate) / 1000u;

  struct Params {
    real threshold_db = -18.0_r;
    real ratio = 4.0_r;
    real knee_db = 6.0_r;
    real attack = 0.01_r;
    real release = 0.2_r;
    /* -1 selects auto makeup: half the static reduction of a 0 dBFS
     * signal. Any other value is a literal dB offset. */
    real makeup_db = 0.0_r;
    real lookahead = 0.0_r;
    real mix = 1.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(kSampleRate));
    dl_l_.Init();
    dl_r_.Init();
    crest_a_ = fm::Exp(-1.0_r / (kCompCrestTc * sample_rate));
    env_ = kDynFloorDb;
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.threshold_db = Clamp(p_.threshold_db, -60.0_r, 0.0_r);
    p_.ratio = Clamp(p_.ratio, 1.0_r, 20.0_r);
    p_.knee_db = Clamp(p_.knee_db, 0.0_r, 24.0_r);
    p_.makeup_db = Clamp(p_.makeup_db, -1.0_r, 24.0_r);
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    const real max_look = static_cast<real>(kMaxLookaheadMs) * 0.001_r;
    a_coef_ = OnePoleCoef(Clamp(p_.attack, 0.0001_r, 0.5_r), sr_);
    const real rel = Clamp(p_.release, 0.01_r, 2.0_r);
    r_coef_slow_ = OnePoleCoef(rel, sr_);
    r_coef_fast_ = OnePoleCoef(rel * 0.25_r, sr_);
    look_ = SampleCount(Clamp(p_.lookahead, 0.0_r, max_look) * sr_ + 0.5_r,
                        static_cast<int32_t>(kMaxLookSamples));
    /* Auto makeup compensates half the reduction a 0 dBFS signal gets. */
    auto_makeup_db_ =
        p_.makeup_db <= -0.999_r ? -0.5_r * StaticGainDb(0.0_r) : p_.makeup_db;
  }

  /* Current lookahead delay in samples. */
  int32_t Latency() const { return look_; }

  void Process(float* l, float* r, int from, int to) {
    const real mix = p_.mix;
    const real dry_amt = 1.0_r - mix;
    for (int i = from; i < to; ++i) {
      const real xl = l[i];
      const real xr = r[i];
      const real al = xl < 0.0_r ? -xl : xl;
      const real ar = xr < 0.0_r ? -xr : xr;
      const real s = al > ar ? al : ar;

      /* Crest factor tracking for program-dependent release. */
      const real s2 = s * s;
      rms_sq_ = crest_a_ * rms_sq_ + (1.0_r - crest_a_) * s2;
      const real pk = crest_a_ * peak_sq_ + (1.0_r - crest_a_) * s2;
      peak_sq_ = s2 > pk ? s2 : pk;
      const real crest_sq = peak_sq_ / (rms_sq_ > 1e-12_r ? rms_sq_ : 1e-12_r);
      const real w = Clamp((crest_sq - 2.0_r) / 6.0_r, 0.0_r, 1.0_r);

      const real s_db = LevelDb(s);
      if (s_db > env_) {
        env_ += a_coef_ * (s_db - env_);
      } else {
        const real r_coef = r_coef_slow_ + w * (r_coef_fast_ - r_coef_slow_);
        env_ += r_coef * (s_db - env_);
      }

      const real gain = DynGain(StaticGainDb(env_) + auto_makeup_db_);

      dl_l_.Write(xl);
      dl_r_.Write(xr);
      /* Parallel compression: the dry term is the delayed input, so both
       * paths stay aligned whatever the lookahead. */
      const real g = dry_amt + mix * gain;
      l[i] = dl_l_.ReadInt(look_) * g;
      r[i] = dl_r_.ReadInt(look_) * g;
    }
  }

  void Reset() {
    dl_l_.Clear();
    dl_r_.Clear();
    env_ = kDynFloorDb;
    peak_sq_ = 0.0_r;
    rms_sq_ = 0.0_r;
  }

 private:
  /* Gain in dB the static curve applies at sidechain level lvl. The
   * quadratic soft knee interpolates over [threshold - knee/2, threshold
   * + knee/2]; outside it the curve is the usual two-segment line. */
  real StaticGainDb(real lvl) const {
    const real over = lvl - p_.threshold_db;
    const real knee = p_.knee_db;
    const real mag = over < 0.0_r ? -over : over;
    if (knee > 0.0_r && 2.0_r * mag <= knee) {
      const real t = over + knee * 0.5_r;
      return ((1.0_r / p_.ratio - 1.0_r) * t * t) / (2.0_r * knee);
    }
    return over > 0.0_r ? (1.0_r / p_.ratio - 1.0_r) * over : 0.0_r;
  }

  Params p_;
  DelayLine<kMaxLookSamples> dl_l_, dl_r_;
  real sr_ = 48000.0_r;
  real crest_a_ = 0.0_r;
  real a_coef_ = 1.0_r, r_coef_slow_ = 1.0_r, r_coef_fast_ = 1.0_r;
  real auto_makeup_db_ = 0.0_r;
  int32_t look_ = 0;
  real env_ = kDynFloorDb, peak_sq_ = 0.0_r, rms_sq_ = 0.0_r;
};

/* ------------------------------------------------------------------ */
/* Limiter                                                             */
/* ------------------------------------------------------------------ */

namespace detail {

/* The true-peak detector's oversamplers, present only when asked for.
 * They are by far the largest thing in the limiter (6 KB of scratch at a
 * 128 sample block), so the default build must not carry them. */
template <bool kOn, int kBlock>
struct LimiterTruePeak {
  Oversampler<4, kBlock> os_l, os_r;
  /* The runtime switch the JS truePeak param is. Off, the oversamplers are not fed and keep the
   * state they had, as the JS leaves its own. */
  bool on = true;
  void Init() {
    os_l.Init();
    os_r.Init();
  }
  void Reset() {
    os_l.Reset();
    os_r.Reset();
  }
};

template <int kBlock>
struct LimiterTruePeak<false, kBlock> {
  void Init() {}
  void Reset() {}
};

}  // namespace detail

/*
 * Lookahead brickwall limiter. Per sample the required gain reduction in
 * dB (with exponential release applied) feeds a sliding maximum over the
 * lookahead window, and that maximum is box-averaged over the same window
 * length. Every term of the average covers the sample leaving the delay
 * line, so the averaged reduction is always at least the reduction that
 * sample needs: the output never exceeds the ceiling, and the attack is a
 * smooth ramp instead of a step.
 *
 * The lookahead is 5 ms, rounded up to whole samples at the rate Init was
 * given, which is what the JS computes. The buffers are compile-time
 * constants sized for kSampleRate, so kLatency is the most it can be: at
 * a rate above kSampleRate the lookahead stays at kLatency samples and is
 * shorter than 5 ms. Latency() is the figure in use.
 *
 * kTruePeak raises the detector with a 4x oversampled peak estimate. The
 * raw sample peak is always included as well, so the sample-domain
 * guarantee holds either way. It is a template parameter and not a
 * runtime flag because the two Oversamplers dwarf everything else in the
 * object and a runtime flag would force the linker to keep them.
 *
 * The JS deque holds monotonically increasing absolute sample indices in
 * a Float64Array. Here they are uint32 and the expiry test is written as
 * an unsigned difference, which stays correct across the counter's wrap.
 */
template <int kSampleRate = BELLOWS_SAMPLE_RATE, bool kTruePeak = false,
          int kMaxBlock = BELLOWS_BLOCK_SIZE>
class Limiter {
 public:
  /* 5 ms rounded up, in samples at kSampleRate: the most the buffers hold. */
  static constexpr int32_t kLatency = (5 * kSampleRate + 999) / 1000;
  static constexpr int32_t kWin = kLatency + 1;
  static constexpr int32_t kDqCap = kWin + 1;

  struct Params {
    real ceiling_db = -0.3_r;
    real release = 0.05_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(kSampleRate));
    const uint32_t rate = static_cast<uint32_t>(sr_ + 0.5_r);
    const int32_t lat = static_cast<int32_t>((5u * rate + 999u) / 1000u);
    lat_ = lat < kLatency ? lat : kLatency;
    win_ = lat_ + 1;
    dl_l_.Init();
    dl_r_.Init();
    tp_.Init();
    Reset();
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.ceiling_db = Clamp(p_.ceiling_db, -24.0_r, 0.0_r);
    ceil_lin_ = fm::DbToGain(p_.ceiling_db);
    rel_mul_ = fm::Exp(-1.0_r / (Clamp(p_.release, 0.001_r, 1.0_r) * sr_));
  }

  /* The lookahead delay in samples at the rate Init was given. */
  int32_t Latency() const { return lat_; }

  /* The JS truePeak param, for an instance built with kTruePeak: whether the oversampled
   * detector runs. Without kTruePeak there is no detector to switch and this does nothing. */
  void SetTruePeak(bool on) {
    if constexpr (kTruePeak) tp_.on = on;
    else (void)on;
  }

  void Process(float* l, float* r, int from, int to) {
    if constexpr (kTruePeak) {
      /* The oversampler works a bounded block at a time, so split. */
      for (int start = from; start < to; start += kMaxBlock) {
        int end = start + kMaxBlock;
        if (end > to) end = to;
        Chunk(l, r, start, end);
      }
    } else {
      Chunk(l, r, from, to);
    }
  }

  void Reset() {
    dl_l_.Clear();
    dl_r_.Clear();
    tp_.Reset();
    head_ = 0;
    tail_ = 0;
    size_ = 0;
    for (int32_t i = 0; i < kWin; ++i) avg_ring_[i] = 0.0_r;
    avg_sum_ = 0.0_r;
    avg_pos_ = 0;
    n_ = 0;
    renv_ = 0.0_r;
  }

 private:
  void Chunk(float* l, float* r, int from, int to) {
    const float* up_l = nullptr;
    const float* up_r = nullptr;
    if constexpr (kTruePeak) {
      if (tp_.on) {
        up_l = tp_.os_l.Up(l, from, to);
        up_r = tp_.os_r.Up(r, from, to);
      }
    }
    for (int i = from; i < to; ++i) {
      const real xl = l[i];
      const real xr = r[i];
      const real al = xl < 0.0_r ? -xl : xl;
      const real ar = xr < 0.0_r ? -xr : xr;
      real det = al > ar ? al : ar;
      if constexpr (kTruePeak) {
        if (up_l != nullptr) {
          const int b = (i - from) * 4;
          for (int k = 0; k < 4; ++k) {
            const real ul = up_l[b + k] < 0.0_r ? -up_l[b + k] : up_l[b + k];
            if (ul > det) det = ul;
            const real ur = up_r[b + k] < 0.0_r ? -up_r[b + k] : up_r[b + k];
            if (ur > det) det = ur;
          }
        }
      }
      dl_l_.Write(xl);
      dl_r_.Write(xr);

      /* Required reduction in dB with exponential release toward zero. */
      const real need = det > ceil_lin_ ? LevelDb(det) - p_.ceiling_db : 0.0_r;
      real renv = renv_ * rel_mul_;
      if (need > renv) renv = need;
      renv_ = renv;

      /* Sliding maximum over the last kWin reduction values. */
      while (size_ > 0 && dq_val_[Prev(tail_)] <= renv) {
        tail_ = Prev(tail_);
        --size_;
      }
      dq_val_[tail_] = renv;
      dq_idx_[tail_] = n_;
      tail_ = Next(tail_);
      ++size_;
      if (static_cast<uint32_t>(n_ - dq_idx_[head_]) >= static_cast<uint32_t>(win_)) {
        head_ = Next(head_);
        --size_;
      }
      const real m = dq_val_[head_];

      /* Box average of that maximum over the same window length. */
      avg_sum_ += m - avg_ring_[avg_pos_];
      avg_ring_[avg_pos_] = m;
      ++avg_pos_;
      if (avg_pos_ == win_) {
        avg_pos_ = 0;
        /* The incremental add-and-subtract drifts in float32 over minutes
         * of audio, so the float build rebuilds the sum once per window:
         * one extra add per sample amortized, and the error pinned at
         * zero. The double build keeps the TypeScript's running sum, which
         * rounds differently from a fresh one. */
        if constexpr (!kRealIsDouble) {
          real s = 0.0_r;
          for (int32_t k = 0; k < win_; ++k) s += avg_ring_[k];
          avg_sum_ = s;
        }
      }
      real red = avg_sum_ / static_cast<real>(win_);
      if (red < 0.0_r) red = 0.0_r;

      const real g = DynGain(-red);
      l[i] = dl_l_.ReadInt(lat_) * g;
      r[i] = dl_r_.ReadInt(lat_) * g;
      ++n_;
    }
  }

  static constexpr int32_t Next(int32_t i) { return i + 1 == kDqCap ? 0 : i + 1; }
  static constexpr int32_t Prev(int32_t i) { return i == 0 ? kDqCap - 1 : i - 1; }

  Params p_;
  DelayLine<static_cast<uint32_t>(kLatency)> dl_l_, dl_r_;
  detail::LimiterTruePeak<kTruePeak, kMaxBlock> tp_;
  real dq_val_[kDqCap] = {};
  uint32_t dq_idx_[kDqCap] = {};
  real avg_ring_[kWin] = {};
  int32_t head_ = 0, tail_ = 0, size_ = 0, avg_pos_ = 0;
  real avg_sum_ = 0.0_r;
  uint32_t n_ = 0;
  int32_t lat_ = kLatency, win_ = kWin;
  real sr_ = 48000.0_r, ceil_lin_ = 1.0_r, rel_mul_ = 0.0_r, renv_ = 0.0_r;
};

/* ------------------------------------------------------------------ */
/* Gate                                                                */
/* ------------------------------------------------------------------ */

namespace detail {

/* The EnvelopeFollower from src/dsp/envelopes.ts. It lives here rather
 * than in dsp/envelopes.h because the gate and the transient shaper are
 * the only things in the embedded port that want one, and a header should
 * not hand every includer code it does not use. */
class EnvFollow {
 public:
  void Init(real sample_rate, real attack_sec, real release_sec) {
    a_ = OnePoleCoef(attack_sec, sample_rate);
    r_ = OnePoleCoef(release_sec, sample_rate);
    y_ = 0.0_r;
  }
  inline real Process(real x) {
    const real v = x < 0.0_r ? -x : x;
    y_ += (v > y_ ? a_ : r_) * (v - y_);
    return y_;
  }
  void Reset() { y_ = 0.0_r; }

 private:
  real a_ = 1.0_r, r_ = 1.0_r, y_ = 0.0_r;
};

}  // namespace detail

/* Open threshold sits at the threshold param, close 3 dB below it. */
inline constexpr real kGateHysteresisDb = 3.0_r;

/*
 * Noise gate with hysteresis. The detector is a fast fixed envelope
 * follower; the gate opens when its level crosses the threshold and only
 * closes once it has stayed below threshold - 3 dB for the hold time.
 * Levels inside the band keep the current state and top the hold timer
 * up. Gain moves between the range floor and unity with separate attack
 * and release one-poles.
 *
 * No delay lines and no template parameters: this one is the same size at
 * every sample rate.
 */
class Gate {
 public:
  struct Params {
    real threshold_db = -40.0_r;
    real attack = 0.001_r;
    real hold = 0.05_r;
    real release = 0.1_r;
    /* Attenuation floor when closed. */
    real range_db = -60.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    det_.Init(sample_rate, 0.0002_r, 0.002_r);
    SetParams(p);
    g_ = floor_lin_;
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.threshold_db = Clamp(p_.threshold_db, -80.0_r, 0.0_r);
    open_db_ = p_.threshold_db;
    close_db_ = open_db_ - kGateHysteresisDb;
    a_coef_ = OnePoleCoef(Clamp(p_.attack, 0.0001_r, 0.1_r), sr_);
    r_coef_ = OnePoleCoef(Clamp(p_.release, 0.001_r, 2.0_r), sr_);
    hold_samples_ = SampleCount(Clamp(p_.hold, 0.0_r, 1.0_r) * sr_ + 0.5_r);
    floor_lin_ = fm::DbToGain(Clamp(p_.range_db, -80.0_r, 0.0_r));
  }

  void Process(float* l, float* r, int from, int to) {
    for (int i = from; i < to; ++i) {
      const real al = l[i] < 0.0_r ? -l[i] : l[i];
      const real ar = r[i] < 0.0_r ? -r[i] : r[i];
      const real det_db = LevelDb(det_.Process(al > ar ? al : ar));
      if (det_db >= open_db_) {
        open_ = true;
        hold_left_ = hold_samples_;
      } else if (open_) {
        if (det_db >= close_db_) {
          /* Hysteresis band: stay open, keep the hold timer topped up. */
          hold_left_ = hold_samples_;
        } else if (hold_left_ > 0) {
          --hold_left_;
        } else {
          open_ = false;
        }
      }
      const real target = open_ ? 1.0_r : floor_lin_;
      g_ += (open_ ? a_coef_ : r_coef_) * (target - g_);
      l[i] *= g_;
      r[i] *= g_;
    }
  }

  void Reset() {
    det_.Reset();
    open_ = false;
    hold_left_ = 0;
    g_ = floor_lin_;
  }

 private:
  Params p_;
  detail::EnvFollow det_;
  real sr_ = 48000.0_r;
  real open_db_ = -40.0_r, close_db_ = -43.0_r;
  real a_coef_ = 1.0_r, r_coef_ = 1.0_r, floor_lin_ = 0.001_r, g_ = 0.0_r;
  int32_t hold_samples_ = 0, hold_left_ = 0;
  bool open_ = false;
};

/* ------------------------------------------------------------------ */
/* Transient shaper                                                    */
/* ------------------------------------------------------------------ */

/* The shaper never boosts or cuts by more than this. */
inline constexpr real kTransientMaxDb = 24.0_r;

/*
 * A fast and a slow envelope follower track the same sidechain. Their dB
 * difference is positive during onsets (the fast one gets there first) and
 * negative through tails (the fast one falls away first). The positive
 * part scaled by attack and the negative part scaled by sustain drive the
 * gain, so at 0/0 the unit passes audio through untouched.
 *
 * Like the gate, no delay lines and the same size at every sample rate.
 */
class Transient {
 public:
  struct Params {
    real attack = 0.0_r;
    real sustain = 0.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    const real sr = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    fast_.Init(sr, 0.0005_r, 0.02_r);
    slow_.Init(sr, 0.02_r, 0.1_r);
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.attack = Clamp(p_.attack, -1.0_r, 1.0_r);
    p_.sustain = Clamp(p_.sustain, -1.0_r, 1.0_r);
  }

  void Process(float* l, float* r, int from, int to) {
    const real atk = p_.attack;
    const real sus = p_.sustain;
    for (int i = from; i < to; ++i) {
      const real al = l[i] < 0.0_r ? -l[i] : l[i];
      const real ar = r[i] < 0.0_r ? -r[i] : r[i];
      const real s = al > ar ? al : ar;
      const real d = LevelDb(fast_.Process(s)) - LevelDb(slow_.Process(s));
      const real g_db = Clamp(d > 0.0_r ? atk * d : -sus * d, -kTransientMaxDb, kTransientMaxDb);
      const real g = DynGain(g_db);
      l[i] *= g;
      r[i] *= g;
    }
  }

  void Reset() {
    fast_.Reset();
    slow_.Reset();
  }

 private:
  Params p_;
  detail::EnvFollow fast_, slow_;
};

}  // namespace bellows
