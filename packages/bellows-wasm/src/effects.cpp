/*
 * NewFx: one case per effect unit. The delays, the reverbs and the spectral effects run on storage
 * the module allocates for them, exactly what the rate and their longest setting need.
 */
#include <math.h>

#include "bellows/fx/delay.h"
#include "bellows/fx/dynamics.h"
#include "bellows/fx/eq.h"
#include "bellows/fx/filter.h"
#include "bellows/fx/freqshift.h"
#include "bellows/fx/modfx.h"
#include "bellows/fx/plate.h"
#include "bellows/fx/reverb.h"
#include "bellows/fx/saturator.h"
#include "bellows/fx/spectral.h"
#include "unit.h"

namespace bwasm {

/* A spectral effect on Samples() floats of its own. Its FFT size and hop are fixed by the unit,
 * as in the JS, so nothing about the storage depends on the rate. */
template <class F, class S>
Fx* NewSpectral(real sr, const real* vals) {
  auto* w = new FxStore<F, S>;
  w->Fill(vals);
  w->store = static_cast<float*>(calloc(F::Samples(), sizeof(float)));
  if (!w->store || !w->f.Init(sr, w->store, F::Samples(), w->p)) {
    delete w;
    return nullptr;
  }
  return w;
}

/* Blur and whisper restart their phase stream on every write of the seed param, as the JS
 * setParam('seed') does even when the value is the one it already had (a seed slider moving
 * inside one integer restarts it each time). SetParams sees only a change of value, so the write
 * itself calls Reseed. kSeed is the seed's index in the spec list. */
template <class F, class S, int kSeed>
struct SeededFx final : Fx {
  F f;
  typename F::Params p;
  float* store = nullptr;
  ~SeededFx() override { free(store); }
  void Run(float* l, float* r, int n) override { f.Process(l, r, 0, n); }
  void Set(int i, real x) override {
    S::Set(p, i, x);
    f.SetParams(p);
    if (i == kSeed) f.Reseed();
  }
  void Reset() override { f.Reset(); }
};

template <class F, class S, int kSeed>
Fx* NewSeeded(real sr, const real* vals) {
  static_assert(kSeed < S::kCount, "the seed index is inside the spec list");
  auto* w = new SeededFx<F, S, kSeed>;
  for (int i = 0; i < S::kCount; ++i) S::Set(w->p, i, vals[i]);
  w->store = static_cast<float*>(calloc(F::Samples(), sizeof(float)));
  if (!w->store || !w->f.Init(sr, w->store, F::Samples(), w->p)) {
    delete w;
    return nullptr;
  }
  return w;
}

/* The phaser realigns its Lfos on every spread write in the JS, even an unchanged one. */
struct PhaserFx final : Fx {
  static constexpr int kSpread = 5;
  bellows::Phaser f;
  bellows::Phaser::Params p;
  void Run(float* l, float* r, int n) override { f.Process(l, r, 0, n); }
  void Set(int i, real x) override {
    ParamsPhaser::Set(p, i, x);
    f.SetParams(p);
    if (i == kSpread) f.Resync();
  }
  void Reset() override { f.Reset(); }
};

/* The tremolo realigns its Lfos on every phase write in the JS, even an unchanged one. */
struct TremoloFx final : Fx {
  static constexpr int kPhase = 3;
  bellows::Tremolo f;
  bellows::Tremolo::Params p;
  void Run(float* l, float* r, int n) override { f.Process(l, r, 0, n); }
  void Set(int i, real x) override {
    ParamsTremolo::Set(p, i, x);
    f.SetParams(p);
    if (i == kPhase) f.Resync();
  }
  void Reset() override { f.Reset(); }
};

/* The limiter carries the true-peak detector and switches it at run time, as the JS does with
 * its truePeak param: one delay line, one deque, one release envelope either way. */
struct LimiterFx final : Fx {
  bellows::Limiter<kMaxRate, true, kIoFrames> f;
  bellows::Limiter<kMaxRate, true, kIoFrames>::Params p;
  void Run(float* l, float* r, int n) override { f.Process(l, r, 0, n); }
  void Set(int i, real x) override {
    if (i == 2) {
      f.SetTruePeak(x >= 0.5_r);
      return;
    }
    ParamsLimiter::Set(p, i, x);
    f.SetParams(p);
  }
  void Reset() override { f.Reset(); }
};

/* A create-time capacity option the way the TypeScript reads it (capSeconds, capSize): absent or
 * not finite falls back to the default, any other value is clamped, 0 and negatives included.
 * install.js and kernel.js pass NaN when the record has none. */
static real CapOption(real aux, real fallback, real lo, real hi) {
  if (!isfinite(aux)) return fallback;
  return bellows::Clamp(aux, lo, hi);
}

Fx* NewFx(int unit, real sr, const real* vals, real aux) {
  using namespace bellows;
  switch (unit) {
    case kUnitDelay: {
      auto* w = new FxStore<StereoDelayExt, ParamsDelay>;
      w->Fill(vals);
      const real max_sec = CapOption(aux, 4.0_r, 0.01_r, 60.0_r);
      /* The TypeScript's DelayLine(Math.ceil(maxSeconds * sr) + 8) reads up to that many samples
       * back; DelayLineExt reads up to cap - 4, so the ring is four longer. */
      const uint32_t cap = delay_detail::CeilU(max_sec * sr) + 8u + 4u;
      w->store = static_cast<float*>(calloc(2 * cap, sizeof(float)));
      if (!w->store) {
        delete w;
        return nullptr;
      }
      w->f.Init(sr, w->store, w->store + cap, cap, w->p, max_sec);
      return w;
    }
    case kUnitPlate: {
      auto* w = new FxStore<PlateExt, ParamsPlate>;
      w->Fill(vals);
      constexpr uint32_t kPredelayMs = 250;
      const uint32_t n = plate_detail::TotalSamples(static_cast<uint32_t>(sr + 0.5_r), kPredelayMs);
      w->store = static_cast<float*>(calloc(n, sizeof(float)));
      if (!w->store || !w->f.Init(sr, w->store, n, kPredelayMs, w->p)) {
        delete w;
        return nullptr;
      }
      return w;
    }
    case kUnitCompressor: {
      auto* w = MakeFx<Compressor<10, kMaxRate>, ParamsCompressor>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitLimiter: {
      auto* w = new LimiterFx;
      for (int i = 0; i < ParamsLimiter::kCount; ++i) ParamsLimiter::Set(w->p, i, vals[i]);
      w->f.Init(sr, w->p);
      w->f.SetTruePeak(vals[2] >= 0.5_r);
      return w;
    }
    case kUnitGate: {
      auto* w = MakeFx<Gate, ParamsGate>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitChorus: {
      auto* w = MakeFx<Chorus<kMaxRate>, ParamsChorus>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitFlanger: {
      auto* w = MakeFx<Flanger<kMaxRate>, ParamsFlanger>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitTremolo: {
      auto* w = new TremoloFx;
      static_assert(TremoloFx::kPhase < ParamsTremolo::kCount, "the phase index is inside the spec list");
      for (int i = 0; i < ParamsTremolo::kCount; ++i) ParamsTremolo::Set(w->p, i, vals[i]);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitAutopan: {
      auto* w = MakeFx<AutoPan, ParamsAutopan>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitRingmod: {
      auto* w = MakeFx<RingMod, ParamsRingmod>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitEq: {
      auto* w = MakeFx<Eq6, ParamsEq>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitSaturator: {
      auto* w = MakeFx<Saturator<4, kIoFrames>, ParamsSaturator>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitTransient: {
      auto* w = MakeFx<Transient, ParamsTransient>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitPhaser: {
      auto* w = new PhaserFx;
      for (int i = 0; i < ParamsPhaser::kCount; ++i) ParamsPhaser::Set(w->p, i, vals[i]);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitFreqshift: {
      auto* w = MakeFx<FreqShift, ParamsFreqshift>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    case kUnitTapeDelay: {
      auto* w = new FxStore<TapeDelayExt, ParamsTapeDelay>;
      w->Fill(vals);
      const real max_sec = CapOption(aux, 2.0_r, 0.01_r, 60.0_r);
      const uint32_t cap = TapeDelaySamples(static_cast<uint32_t>(sr + 0.5_r), max_sec);
      w->store = static_cast<float*>(calloc(2 * cap, sizeof(float)));
      if (!w->store) {
        delete w;
        return nullptr;
      }
      w->f.Init(sr, w->store, w->store + cap, cap, w->p, max_sec);
      return w;
    }
    case kUnitMultitap: {
      auto* w = new FxStore<MultitapExt, ParamsMultitap>;
      w->Fill(vals);
      const real max_sec = CapOption(aux, 2.0_r, 0.01_r, 60.0_r);
      const uint32_t cap = MultitapSamples(static_cast<uint32_t>(sr + 0.5_r), max_sec);
      w->store = static_cast<float*>(calloc(2 * cap, sizeof(float)));
      if (!w->store || !w->f.Init(sr, w->store, w->store + cap, cap, w->p, max_sec)) {
        delete w;
        return nullptr;
      }
      return w;
    }
    case kUnitFdn: {
      auto* w = new FxStore<FdnExt, ParamsFdn>;
      w->Fill(vals);
      const real max_size = CapOption(aux, 3.0_r, 0.25_r, 8.0_r);
      /* the lines are carved in hundredths of a size, rounded up to hold max_size */
      uint32_t pct = static_cast<uint32_t>(max_size * 100.0_r);
      if (static_cast<real>(pct) < max_size * 100.0_r) ++pct;
      constexpr uint32_t kPredelayMs = 250;
      const uint32_t n = fdn_detail::TotalSamples(static_cast<uint32_t>(sr + 0.5_r), pct, kPredelayMs);
      w->store = static_cast<float*>(calloc(n, sizeof(float)));
      if (!w->store || !w->f.Init(sr, w->store, n, pct, kPredelayMs, w->p, max_size)) {
        delete w;
        return nullptr;
      }
      return w;
    }
    case kUnitPitchshift:
      return NewSpectral<PitchShiftExt, ParamsPitchshift>(sr, vals);
    case kUnitFreeze:
      return NewSpectral<FreezeExt, ParamsFreeze>(sr, vals);
    case kUnitBlur:
      /* amount, mix, seed */
      return NewSeeded<BlurExt, ParamsBlur, 2>(sr, vals);
    case kUnitRobot:
      return NewSpectral<RobotExt, ParamsRobot>(sr, vals);
    case kUnitWhisper:
      /* mix, seed */
      return NewSeeded<WhisperExt, ParamsWhisper, 1>(sr, vals);
    case kUnitDenoise:
      return NewSpectral<DenoiseExt, ParamsDenoise>(sr, vals);
    case kUnitFilter: {
      auto* w = MakeFx<Filter, ParamsFilter>(vals);
      w->f.Init(sr, w->p);
      return w;
    }
    default:
      return nullptr;
  }
}

}  // namespace bwasm
