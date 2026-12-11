/*
 * The last of the TypeScript DSP to come across, exported one call each so test/offline-dsp.mjs
 * can hold the C++ against the TypeScript: the offline phase vocoder (fx/timestretch.h), the STFT
 * halves and custom windows (dsp/stft.h), the wavetable builder and a voice on a built set
 * (dsp/wavetable_build.h, engines/wavetable.h), Adsr::Fill, the Rng helpers, and the sampler's
 * velocity crossfade. Built with the module's own runtime and not linked into the module: none of
 * this is in its ABI. Scalars cross as double whatever BELLOWS_REAL is; audio crosses as float.
 */
#include "bellows/core/prng.h"
#include "bellows/dsp/envelopes.h"
#include "bellows/dsp/stft.h"
#include "bellows/dsp/wavetable.h"
#include "bellows/dsp/wavetable_build.h"
#include "bellows/engines/sampler.h"
#include "bellows/engines/wavetable.h"
#include "bellows/fx/timestretch.h"

extern "C" void* malloc(__SIZE_TYPE__);
extern "C" void free(void*);

#define OG_EXPORT(name) extern "C" __attribute__((export_name(#name)))

using bellows::real;
using bellows::operator""_r;

namespace {

/* One growing scratch block, so a run of calls at many sizes does not leave a block of every size
 * on the runtime's free lists. 16-byte aligned, as the runtime's malloc is. */
void* Scratch(uint32_t bytes) {
  static void* block = nullptr;
  static uint32_t have = 0;
  if (bytes > have) {
    free(block);
    block = malloc(bytes);
    have = block ? bytes : 0u;
  }
  return block;
}

}  // namespace

/* ---------------- time stretch and offline pitch shift ---------------- */

OG_EXPORT(og_stretch_length) int og_stretch_length(int in_len, double ratio) {
  return static_cast<int>(bellows::TimeStretchLength(in_len, static_cast<real>(ratio)));
}

/* hop 0 is the default (fft / 4). Returns 1, or 0 where the TypeScript throws. */
OG_EXPORT(og_time_stretch)
int og_time_stretch(const float* in, int in_len, double sr, double ratio, int fft, int hop, float* out, int out_cap) {
  bellows::TimeStretchOptions o;
  o.fft_size = static_cast<uint32_t>(fft);
  o.hop = static_cast<uint32_t>(hop);
  const uint32_t n = bellows::TimeStretchScratch(in_len, static_cast<real>(ratio), o);
  float* s = static_cast<float*>(Scratch(4u * n));
  return bellows::TimeStretch(in, in_len, static_cast<real>(sr), static_cast<real>(ratio), out, out_cap, s, n, o) ? 1 : 0;
}

OG_EXPORT(og_pitch_length) int og_pitch_length(int in_len, double semitones) {
  return static_cast<int>(bellows::PitchShiftOfflineLength(in_len, static_cast<real>(semitones)));
}

OG_EXPORT(og_pitch_shift)
int og_pitch_shift(const float* in, int in_len, double sr, double semitones, float* out, int out_cap) {
  const uint32_t n = bellows::PitchShiftOfflineScratch(in_len, static_cast<real>(semitones));
  float* s = static_cast<float*>(Scratch(4u * n));
  return bellows::PitchShiftOffline(in, in_len, static_cast<real>(sr), static_cast<real>(semitones), out, out_cap, s, n)
             ? 1
             : 0;
}

/* ---------------- STFT ---------------- */

/*
 * x[0 .. len) pushed in blocks; every frame's bins appended to re and im (max_frames of n/2 + 1).
 * mode 0 takes them through the Push callback, mode 1 queues them and drains after each block.
 * Returns the frame count (and *dropped the queue's drops), or -1 when Init refuses.
 */
OG_EXPORT(og_stft)
int og_stft(int n, int hop, const float* window, const float* x, int len, int block, int mode, int queue, float* re,
            float* im, int max_frames, int* dropped) {
  const uint32_t need = bellows::StftExt::Samples(n, queue);
  float* buf = static_cast<float*>(Scratch(4u * need));
  bellows::StftExt s;
  if (!s.Init(n, hop, buf, need, queue, window)) return -1;
  const int bins = static_cast<int>(s.Bins());
  int count = 0;
  auto take = [&](const float* fr, const float* fi) {
    if (count < max_frames) {
      for (int k = 0; k < bins; ++k) {
        re[count * bins + k] = fr[k];
        im[count * bins + k] = fi[k];
      }
    }
    ++count;
  };
  for (int i = 0; i < len; i += block) {
    const int to = i + block < len ? i + block : len;
    if (mode == 0) {
      s.Push(x, i, to, take);
    } else {
      s.Push(x, i, to);
      const float* fr;
      const float* fi;
      while (s.NextFrame(&fr, &fi)) take(fr, fi);
    }
  }
  *dropped = static_cast<int>(s.Dropped());
  return count;
}

/* frames spectra through an Istft: out receives frames * hop samples. Returns 1, or 0 where the
 * TypeScript throws. */
OG_EXPORT(og_istft)
int og_istft(int n, int hop, const float* window, const float* analysis, const float* re, const float* im, int frames,
             float* out) {
  const uint32_t need = bellows::IstftExt::Samples(n, hop);
  float* buf = static_cast<float*>(Scratch(4u * need));
  bellows::IstftExt s;
  if (!s.Init(n, hop, buf, need, window, analysis)) return 0;
  const int bins = n / 2 + 1;
  for (int f = 0; f < frames; ++f) s.PushFrame(re + f * bins, im + f * bins, out, f * hop);
  return 1;
}

/* len samples through a StftProcessor with a window (null for Hann). mode 0 leaves the bins, 1
 * zeroes the odd ones, 2 rotates bin k by k radians. Returns 1, or 0 where the TypeScript throws. */
OG_EXPORT(og_stft_processor)
int og_stft_processor(int n, int hop, const float* window, const float* in, float* out, int len, int mode) {
  const uint32_t cn = bellows::StftCommon::Samples(n, hop);
  const uint32_t pn = bellows::StftProcessorExt::Samples(n, hop);
  float* buf = static_cast<float*>(Scratch(4u * (cn + pn)));
  bellows::StftCommon c;
  bellows::StftProcessorExt p;
  if (!c.Init(n, hop, buf, cn, window) || !p.Init(&c, buf + cn, pn)) return 0;
  const int bins = n / 2 + 1;
  auto edit = [mode, bins](float* re, float* im) {
    if (mode == 1) {
      for (int k = 1; k < bins; k += 2) re[k] = im[k] = 0.0f;
    } else if (mode == 2) {
      for (int k = 0; k < bins; ++k) {
        const real c = bellows::fm::Cos(static_cast<real>(k));
        const real s = bellows::fm::Sin(static_cast<real>(k));
        const real r = re[k];
        const real i = im[k];
        re[k] = r * c - i * s;
        im[k] = r * s + i * c;
      }
    }
  };
  for (int t = 0; t < len; ++t) out[t] = p.Tick(in[t], edit);
  return 1;
}

/* ---------------- wavetables ---------------- */

OG_EXPORT(og_wt_levels) int og_wt_levels(int length) { return bellows::WavetableLevels(length); }

namespace {
bellows::WavetableSetExt g_set;
float* g_set_data = nullptr;
}  // namespace

/* fromFrames into g_set; data and harm (levels ints) copied out when given. Returns 1, or 0 where
 * the TypeScript throws. */
OG_EXPORT(og_wt_build)
int og_wt_build(const float* frames, int count, int length, double sr, float* data, int* harm) {
  free(g_set_data);
  g_set_data = nullptr;
  const uint32_t need = bellows::WavetableSetExt::Samples(count > 0 ? count : 1, length >= 4 ? length : 4);
  const uint32_t sn = bellows::WavetableSetExt::Scratch(length >= 4 ? length : 4);
  g_set_data = static_cast<float*>(malloc(4u * need));
  real* scratch = static_cast<real*>(Scratch(static_cast<uint32_t>(sizeof(real)) * sn));
  if (!g_set.FromFrames(frames, count, length, static_cast<real>(sr), g_set_data, need, scratch, sn)) return 0;
  const bellows::WavetableMip& m = g_set.Mip();
  if (data) {
    const uint32_t total = static_cast<uint32_t>(m.levels) * m.frames * m.length;
    for (uint32_t i = 0; i < total; ++i) data[i] = m.data[i];
  }
  if (harm) {
    for (int l = 0; l < m.levels; ++l) harm[l] = m.max_harm[l];
  }
  return 1;
}

/* classicWavetables(sr)[shape] (0 saw, 1 square, 2 triangle) into g_set and data. */
OG_EXPORT(og_wt_classic) int og_wt_classic(int shape, double sr, float* data) {
  free(g_set_data);
  const int n = bellows::kClassicWavetableLength;
  const uint32_t need = bellows::WavetableSetExt::Samples(1, n);
  const uint32_t sn = bellows::WavetableSetExt::Scratch(n);
  g_set_data = static_cast<float*>(malloc(4u * need));
  real* scratch = static_cast<real*>(Scratch(static_cast<uint32_t>(sizeof(real)) * sn));
  const auto s = static_cast<bellows::ClassicWave>(shape);
  if (!bellows::ClassicWavetable(s, static_cast<real>(sr), &g_set, g_set_data, need, scratch, sn)) return 0;
  for (uint32_t i = 0; i < need; ++i) data[i] = g_set_data[i];
  return 1;
}

/* levelFor at each hz on the last set built. */
OG_EXPORT(og_wt_level_for) int og_wt_level_for(double hz) { return g_set.LevelFor(static_cast<real>(hz)); }

namespace {

/* The engines' Params in the order the TypeScript lists its ParamSpecs. */
void WtParams(const double* v, bellows::Wavetable::Params* p) {
  p->position = static_cast<real>(v[0]);
  p->scan_rate = static_cast<real>(v[1]);
  p->scan_depth = static_cast<real>(v[2]);
  p->env_to_position = static_cast<real>(v[3]);
  p->attack = static_cast<real>(v[4]);
  p->decay = static_cast<real>(v[5]);
  p->sustain = static_cast<real>(v[6]);
  p->release = static_cast<real>(v[7]);
  p->filter = static_cast<real>(v[8]);
  p->cutoff = static_cast<real>(v[9]);
  p->resonance = static_cast<real>(v[10]);
  p->pan = static_cast<real>(v[11]);
}

}  // namespace

/*
 * A Wavetable voice on the last set built (g_set, with its rate), at sr, through a score of
 * events: rows of (sample, kind, a, b), kind 0 note on (a hz, b velocity), 1 note off, 2 param a
 * set to b. Renders len samples into l and r, splitting blocks of 128 at events, as the kernel
 * does.
 */
OG_EXPORT(og_wt_voice)
int og_wt_voice(double sr, double* params, const double* score, int events, float* l, float* r, int len) {
  if (!g_set.Ready()) return 0;
  bellows::Wavetable v;
  bellows::Wavetable::Params p;
  WtParams(params, &p);
  v.Init(static_cast<real>(sr), g_set.Mip(), g_set.SampleRate(), p);
  int e = 0;
  for (int t = 0; t < len;) {
    while (e < events && static_cast<int>(score[4 * e]) <= t) {
      const double* ev = score + 4 * e;
      const int kind = static_cast<int>(ev[1]);
      if (kind == 0) v.NoteOn(static_cast<real>(ev[2]), static_cast<real>(ev[3]));
      else if (kind == 1) v.NoteOff();
      else {
        params[static_cast<int>(ev[2])] = ev[3];
        WtParams(params, &p);
        v.SetParams(p);
      }
      ++e;
    }
    int to = t + 128 < len ? t + 128 : len;
    if (e < events && static_cast<int>(score[4 * e]) < to) to = static_cast<int>(score[4 * e]);
    v.Process(l, r, t, to);
    t = to;
  }
  return 1;
}

/* ---------------- Adsr::Fill ---------------- */

/* Steps of six: kind (0 trigger, 1 release, 2 set a d s r, 3 reset, 4 none), four args, then a
 * fill of that many samples. out receives every fill in order; returns the sample count. */
OG_EXPORT(og_adsr_fill) int og_adsr_fill(double sr, const double* steps, int count, float* out) {
  bellows::Adsr a;
  a.Init(static_cast<real>(sr));
  int at = 0;
  for (int s = 0; s < count; ++s) {
    const double* st = steps + 6 * s;
    const int kind = static_cast<int>(st[0]);
    if (kind == 0) a.Trigger();
    else if (kind == 1) a.Release();
    else if (kind == 2) a.Set(static_cast<real>(st[1]), static_cast<real>(st[2]), static_cast<real>(st[3]), static_cast<real>(st[4]));
    else if (kind == 3) a.Reset();
    const int n = static_cast<int>(st[5]);
    a.Fill(out, at, at + n);
    at += n;
  }
  return at;
}

/* ---------------- Rng helpers ---------------- */

/*
 * One stream, a script of ops of three: kind, a, b. 0 int(a), 1 pick from values[a .. a + b),
 * 2 range(a, b), 3 chance(a), 4 gauss, 5 weighted(values[a .. a + b)), 6 shuffle of the integers
 * 0 .. a - 1 (a values out), 7 next(). Results appended to out as doubles; a pick from nothing is
 * NaN. Returns the count.
 */
OG_EXPORT(og_rng) int og_rng(const char* label, const double* ops, int count, const double* values, double* out) {
  bellows::Rng r;
  r.Init(label);
  int k = 0;
  for (int i = 0; i < count; ++i) {
    const int kind = static_cast<int>(ops[3 * i]);
    const double a = ops[3 * i + 1];
    const double b = ops[3 * i + 2];
    switch (kind) {
      case 0:
        out[k++] = r.Int(static_cast<int32_t>(a));
        break;
      case 1: {
        const double* p = r.Pick(values + static_cast<int>(a), static_cast<int32_t>(b));
        out[k++] = p ? *p : __builtin_nan("");
        break;
      }
      case 2:
        out[k++] = r.Range(static_cast<real>(a), static_cast<real>(b));
        break;
      case 3:
        out[k++] = r.Chance(static_cast<real>(a)) ? 1.0 : 0.0;
        break;
      case 4:
        out[k++] = r.Gauss();
        break;
      case 5:
        out[k++] = r.Weighted(values + static_cast<int>(a), static_cast<int32_t>(b));
        break;
      case 6: {
        const int n = static_cast<int>(a);
        int32_t* v = static_cast<int32_t*>(Scratch(4u * static_cast<uint32_t>(n > 0 ? n : 1)));
        for (int j = 0; j < n; ++j) v[j] = j;
        r.Shuffle(v, n);
        for (int j = 0; j < n; ++j) out[k++] = v[j];
        break;
      }
      default:
        out[k++] = r.Next();
        break;
    }
  }
  return k;
}

/* ---------------- sampler with a velocity crossfade ---------------- */

namespace {

constexpr int kMaxVoices = 32;
bellows::SamplerBank g_bank;
bellows::SampleZone* g_zones = nullptr;
int g_zone_count = 0;
bellows::Sampler g_voices[kMaxVoices];
int g_voice_count = 0;

/* Fields in the order offline-dsp.mjs writes them; NaN is an absent optional. */
void ZoneFrom(const double* f, bellows::SampleZone* z) {
  auto has = [](double v) { return v == v; };
  z->sample_rate = static_cast<real>(f[0]);
  z->root_key = static_cast<real>(f[1]);
  z->fine_tune = has(f[2]) ? static_cast<real>(f[2]) : 0.0_r;
  z->key_lo = static_cast<real>(f[3]);
  z->key_hi = static_cast<real>(f[4]);
  z->vel_lo = static_cast<real>(f[5]);
  z->vel_hi = static_cast<real>(f[6]);
  z->has_loop_start = has(f[7]);
  z->loop_start = has(f[7]) ? static_cast<real>(f[7]) : 0.0_r;
  z->has_loop_end = has(f[8]);
  z->loop_end = has(f[8]) ? static_cast<real>(f[8]) : 0.0_r;
  z->loop_mode = static_cast<bellows::LoopMode>(static_cast<int>(f[9]));
  z->gain_db = has(f[10]) ? static_cast<real>(f[10]) : 0.0_r;
  z->pan = has(f[11]) ? static_cast<real>(f[11]) : 0.0_r;
  z->has_env = has(f[12]);
  if (z->has_env) {
    z->env.attack = static_cast<real>(f[12]);
    z->env.hold = static_cast<real>(f[13]);
    z->env.decay = static_cast<real>(f[14]);
    z->env.sustain = static_cast<real>(f[15]);
    z->env.release = static_cast<real>(f[16]);
  }
  z->has_round_robin = has(f[17]);
  z->round_robin_group = has(f[17]) ? static_cast<real>(f[17]) : 0.0_r;
  z->seq_position = has(f[18]) ? static_cast<real>(f[18]) : 1.0_r;
}

void SamplerParams(const double* v, bellows::Sampler::Params* p) {
  p->attack = static_cast<real>(v[0]);
  p->decay = static_cast<real>(v[1]);
  p->sustain = static_cast<real>(v[2]);
  p->release = static_cast<real>(v[3]);
  p->loop_xfade = static_cast<real>(v[4]);
  p->veltrack = static_cast<real>(v[5]);
  p->gain = static_cast<real>(v[6]);
  p->pan = static_cast<real>(v[7]);
}

}  // namespace

/* velCrossfadeGain for one zone's fields. */
OG_EXPORT(og_vel_gain) double og_vel_gain(const double* fields, double vel, double width) {
  bellows::SampleZone z;
  ZoneFrom(fields, &z);
  return bellows::VelCrossfadeGain(z, static_cast<real>(vel), static_cast<real>(width));
}

/* A new bank of count zones at a crossfade width; every voice made before is dropped. */
OG_EXPORT(og_sampler_bank) void og_sampler_bank(int count, double vel_xfade) {
  free(g_zones);
  g_zones = static_cast<bellows::SampleZone*>(malloc(sizeof(bellows::SampleZone) * (count > 0 ? count : 1)));
  for (int i = 0; i < count; ++i) g_zones[i] = bellows::SampleZone();
  g_zone_count = count;
  g_bank.Init(g_zones, count, static_cast<real>(vel_xfade));
  g_voice_count = 0;
}

OG_EXPORT(og_sampler_zone) void og_sampler_zone(int i, const double* fields, const float* l, const float* r, int frames) {
  bellows::SampleZone& z = g_zones[i];
  ZoneFrom(fields, &z);
  z.data = l;
  z.data_r = r;
  z.frames = static_cast<uint32_t>(frames);
}

/* zonesFor(key, vel, rr): zone indices into out, returns the count. */
OG_EXPORT(og_sampler_zones_for) int og_sampler_zones_for(int key, int vel, int rr, int* out) {
  const bellows::SampleZone* z[8];
  const int n = g_bank.ZonesFor(key, vel, static_cast<uint32_t>(rr), z, 8);
  for (int i = 0; i < n; ++i) out[i] = static_cast<int>(z[i] - g_zones);
  return n;
}

OG_EXPORT(og_sampler_voice) int og_sampler_voice(double sr, const double* params) {
  if (g_voice_count == kMaxVoices) return -1;
  bellows::Sampler::Params p;
  SamplerParams(params, &p);
  g_voices[g_voice_count].Init(static_cast<real>(sr), &g_bank, p);
  return g_voice_count++;
}

OG_EXPORT(og_sampler_on) void og_sampler_on(int v, double hz, double vel) {
  g_voices[v].NoteOn(static_cast<real>(hz), static_cast<real>(vel));
}
OG_EXPORT(og_sampler_off) void og_sampler_off(int v) { g_voices[v].NoteOff(); }
OG_EXPORT(og_sampler_set) void og_sampler_set(int v, const double* params) {
  bellows::Sampler::Params p;
  SamplerParams(params, &p);
  g_voices[v].SetParams(p);
}
/* Adds the voice into l and r over [from, to). */
OG_EXPORT(og_sampler_mix) void og_sampler_mix(int v, float* l, float* r, int from, int to) {
  g_voices[v].Process(l, r, from, to);
}
