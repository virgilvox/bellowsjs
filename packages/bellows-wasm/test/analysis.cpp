/*
 * The analysis suite and the Klatt resonators, exported one call each so test/analysis.mjs can
 * hold them against src/analysis and src/dsp/resonator.ts. Built with the module's own
 * runtime. Scalars come back in double arrays whatever BELLOWS_REAL is, so the script reads one
 * layout from either build; audio comes back as float, as the TypeScript stores it.
 */
#include "bellows/analysis/chroma.h"
#include "bellows/analysis/descriptors.h"
#include "bellows/analysis/formants.h"
#include "bellows/analysis/loudness.h"
#include "bellows/analysis/onset.h"
#include "bellows/analysis/pitch.h"
#include "bellows/dsp/resonator.h"

extern "C" void* malloc(__SIZE_TYPE__);
extern "C" void free(void*);

#define AN_EXPORT(name) extern "C" __attribute__((export_name(#name)))

using bellows::real;

template <class T>
static T* Alloc(uint32_t n) {
  return static_cast<T*>(malloc(sizeof(T) * (n > 0u ? n : 1u)));
}

/* ---- pitch ---- */

/* out: freq, probability. Returns 1 when voiced. */
AN_EXPORT(an_yin) int an_yin(const float* x, int n, double sr, double threshold, double* out) {
  const uint32_t len = bellows::YinScratch(n);
  real* s = Alloc<real>(len);
  bellows::PitchResult r;
  const bool ok = bellows::Yin(x, n, sr, threshold, s, len, &r);
  if (ok) out[0] = r.freq, out[1] = r.probability;
  free(s);
  return ok ? 1 : 0;
}

/* out: freq, clarity. Returns 1 when voiced. */
AN_EXPORT(an_mpm) int an_mpm(const float* x, int n, double sr, double* out) {
  const uint32_t len = bellows::MpmScratch(n);
  real* s = Alloc<real>(len);
  bellows::MpmResult r;
  const bool ok = bellows::Mpm(x, n, sr, s, len, &r);
  if (ok) out[0] = r.freq, out[1] = r.clarity;
  free(s);
  return ok ? 1 : 0;
}

/* The streaming analyzers below take reset_at, a block index: Reset() runs before that block is
 * pushed when it is above 0 (a caller that leaves it out passes 0, no reset). */

/* Push x in blocks, poll after each: out holds (voiced, freq, probability) per block. Returns the
 * block count, or -1 when Init refuses. */
AN_EXPORT(an_yin_detector)
int an_yin_detector(double sr, int size, double threshold, const float* x, int n, int block, double* out, int reset_at) {
  const uint32_t len = bellows::YinDetector::Samples(size);
  float* buf = Alloc<float>(len);
  bellows::YinDetector d;
  int polls = -1;
  if (d.Init(sr, buf, len, size, threshold)) {
    polls = 0;
    for (int i = 0; i < n; i += block) {
      if (reset_at > 0 && polls == reset_at) d.Reset();
      d.Push(x, i, i + block < n ? i + block : n);
      bellows::PitchResult r;
      const bool ok = d.Poll(&r);
      out[3 * polls] = ok ? 1.0 : 0.0;
      out[3 * polls + 1] = ok ? r.freq : 0.0;
      out[3 * polls + 2] = ok ? r.probability : 0.0;
      ++polls;
    }
  }
  free(buf);
  return polls;
}

/* ---- onset ---- */

static bellows::OnsetOptions OnsetOpts(const double* o) {
  bellows::OnsetOptions opts;
  opts.frame_size = static_cast<uint32_t>(o[0]);
  opts.hop = static_cast<uint32_t>(o[1]);
  opts.median_window = static_cast<uint32_t>(o[2]);
  opts.multiplier = o[3];
  opts.floor = o[4];
  opts.refractory = o[5];
  return opts;
}

/* opts: frame, hop, median, multiplier, floor, refractory. Pushes in blocks, polls after each.
 * Returns the onsets found, or -1. */
AN_EXPORT(an_onset_detector)
int an_onset_detector(double sr, const double* o, const float* x, int n, int block, double* out, int cap, int reset_at) {
  const bellows::OnsetOptions opts = OnsetOpts(o);
  const uint32_t len = bellows::OnsetDetector::Samples(opts);
  float* buf = Alloc<float>(len);
  bellows::OnsetDetector d;
  int count = -1;
  if (d.Init(sr, buf, len, opts)) {
    count = 0;
    for (int i = 0, b = 0; i < n; i += block, ++b) {
      if (reset_at > 0 && b == reset_at) d.Reset();
      d.Push(x, i, i + block < n ? i + block : n);
      real t[bellows::kOnsetPending];
      const uint32_t got = d.Poll(t, bellows::kOnsetPending);
      for (uint32_t k = 0; k < got; ++k) {
        if (count < cap) out[count] = t[k];
        ++count;
      }
    }
    if (d.Dropped() != 0u) count = -2;
  }
  free(buf);
  return count;
}

AN_EXPORT(an_detect_onsets)
int an_detect_onsets(const float* x, int n, double sr, const double* o, double* out, int cap) {
  const bellows::OnsetOptions opts = OnsetOpts(o);
  const uint32_t len = bellows::OnsetDetector::Samples(opts);
  float* buf = Alloc<float>(len);
  real* times = Alloc<real>(cap);
  const int32_t count = bellows::DetectOnsets(x, n, sr, times, cap, buf, len, opts);
  for (int32_t i = 0; i < count && i < cap; ++i) out[i] = times[i];
  free(times);
  free(buf);
  return count;
}

/* out: bpm, confidence. */
AN_EXPORT(an_estimate_tempo) void an_estimate_tempo(const double* onsets, int n, double* out) {
  real* t = Alloc<real>(n);
  for (int i = 0; i < n; ++i) t[i] = static_cast<real>(onsets[i]);
  const bellows::TempoEstimate e = bellows::EstimateTempo(t, n);
  out[0] = e.bpm;
  out[1] = e.confidence;
  free(t);
}

/* ---- chroma ---- */

AN_EXPORT(an_chroma_from_spectrum) void an_chroma_from_spectrum(const float* mag, int bins, double sr, float* out) {
  bellows::ChromaFromSpectrum(mag, bins, sr, out);
}

/* chroma: 12 doubles. out: key, mode (0 major, 1 minor), confidence. */
AN_EXPORT(an_key) void an_key(const double* chroma, double* out) {
  real c[12];
  for (int i = 0; i < 12; ++i) c[i] = static_cast<real>(chroma[i]);
  const bellows::KeyResult k = bellows::KeyEstimate(c);
  out[0] = k.key;
  out[1] = k.mode == bellows::KeyMode::kMajor ? 0.0 : 1.0;
  out[2] = k.confidence;
}

/* The same over float chroma, as the analyzers hand it on. */
AN_EXPORT(an_key_f) void an_key_f(const float* chroma, double* out) {
  const bellows::KeyResult k = bellows::KeyEstimate(chroma);
  out[0] = k.key;
  out[1] = k.mode == bellows::KeyMode::kMajor ? 0.0 : 1.0;
  out[2] = k.confidence;
}

/* Push in blocks, poll after each: out holds (got, 12 floats) per block as 13 floats. */
AN_EXPORT(an_chroma_analyzer)
int an_chroma_analyzer(double sr, int frame, int hop, const float* x, int n, int block, float* out, int reset_at) {
  bellows::ChromaOptions opts;
  opts.frame_size = frame;
  opts.hop = hop;
  const uint32_t len = bellows::ChromaAnalyzer::Samples(frame);
  float* buf = Alloc<float>(len);
  bellows::ChromaAnalyzer a;
  int polls = -1;
  if (a.Init(sr, buf, len, opts)) {
    polls = 0;
    for (int i = 0; i < n; i += block) {
      if (reset_at > 0 && polls == reset_at) a.Reset();
      a.Push(x, i, i + block < n ? i + block : n);
      float* o = out + 13 * polls;
      const bool got = a.Poll(o + 1);
      o[0] = got ? 1.0f : 0.0f;
      if (!got) {
        for (int k = 1; k < 13; ++k) o[k] = 0.0f;
      }
      ++polls;
    }
  }
  free(buf);
  return polls;
}

/* ---- descriptors ---- */

/* out: centroid, spread, flatness, rolloff at fraction. */
AN_EXPORT(an_spectral) void an_spectral(const float* mag, int bins, double sr, double fraction, double* out) {
  out[0] = bellows::SpectralCentroid(mag, bins, sr);
  out[1] = bellows::SpectralSpread(mag, bins, sr);
  out[2] = bellows::SpectralFlatness(mag, bins);
  out[3] = bellows::SpectralRolloff(mag, bins, sr, fraction);
}

/* out: rms, zcr. */
AN_EXPORT(an_time) void an_time(const float* x, int n, double* out) {
  out[0] = bellows::Rms(x, n);
  out[1] = bellows::Zcr(x, n);
}

AN_EXPORT(an_mfcc_spectrum)
int an_mfcc_spectrum(const float* mag, int bins, double sr, int coeffs, int filters, float* out) {
  bellows::MfccOptions opts;
  opts.coefficients = coeffs;
  opts.filters = filters;
  const uint32_t len = bellows::MfccSpectrumScratch(opts);
  real* s = Alloc<real>(len);
  const uint32_t got = bellows::MfccFromSpectrum(mag, bins, sr, out, coeffs, s, len, opts);
  free(s);
  return static_cast<int>(got);
}

AN_EXPORT(an_mfcc) int an_mfcc(const float* x, int n, double sr, int coeffs, int filters, float* out) {
  bellows::MfccOptions opts;
  opts.coefficients = coeffs;
  opts.filters = filters;
  const uint32_t len = bellows::MfccScratch(n, opts);
  float* s = Alloc<float>(len);
  const uint32_t got = bellows::Mfcc(x, n, sr, out, coeffs, s, len, opts);
  free(s);
  return static_cast<int>(got);
}

/* ---- loudness ---- */

/* out: shelf b0 b1 b2 a1 a2, then the high-pass's. */
AN_EXPORT(an_kweighting) void an_kweighting(double sr, double* out) {
  const bellows::KWeighting w = bellows::KWeightingCoeffs(sr);
  const bellows::BiquadCoeffs* c[2] = {&w.shelf, &w.highpass};
  for (int i = 0; i < 2; ++i) {
    out[5 * i] = c[i]->b0;
    out[5 * i + 1] = c[i]->b1;
    out[5 * i + 2] = c[i]->b2;
    out[5 * i + 3] = c[i]->a1;
    out[5 * i + 4] = c[i]->a2;
  }
}

/* Push in blocks; after each, out gets momentary, short-term, integrated, range, true peak. right
 * is null for a mono meter. Returns the block count, or -1. */
AN_EXPORT(an_loudness)
int an_loudness(double sr, int channels, const float* left, const float* right, int n, int block, double* out, int reset_at) {
  const uint32_t blocks = static_cast<uint32_t>(n / (sr * 0.1) + 4);
  const uint32_t shorts = static_cast<uint32_t>(n / (sr * 0.75) + 4);
  const uint32_t len = bellows::LoudnessMeter::Samples(blocks, shorts);
  real* buf = Alloc<real>(len);
  bellows::LoudnessMeter meter;
  bellows::LoudnessMeter* m = &meter;
  int polls = -1;
  if (m->Init(sr, channels, buf, len, blocks, shorts)) {
    polls = 0;
    for (int i = 0; i < n; i += block) {
      if (reset_at > 0 && polls == reset_at) m->Reset();
      m->Push(left, right, i, i + block < n ? i + block : n);
      double* o = out + 5 * polls;
      o[0] = m->Momentary();
      o[1] = m->ShortTerm();
      o[2] = m->Integrated();
      o[3] = m->Range();
      o[4] = m->TruePeak();
      ++polls;
    }
    if (m->Dropped() != 0u) polls = -2;
  }
  free(buf);
  return polls;
}

/* ---- formants ---- */

/* out: f, bw pairs. Returns the count found (which may exceed cap), or -1. */
AN_EXPORT(an_formants)
int an_formants(const float* x, int len, double sr, int center, double win_sec, int decim, int order, double* out,
                int cap) {
  const uint32_t slen = bellows::FormantScratch(sr, win_sec, decim, order, static_cast<uint32_t>(len));
  real* s = Alloc<real>(slen);
  bellows::FormantEstimate* f = Alloc<bellows::FormantEstimate>(cap);
  const int32_t count = bellows::EstimateFormants(x, len, sr, center, f, cap, s, slen, win_sec, decim, order);
  for (int32_t i = 0; i < count && i < cap; ++i) {
    out[2 * i] = f[i].f;
    out[2 * i + 1] = f[i].bw;
  }
  free(f);
  free(s);
  return count;
}

/* Math.hypot as the double build computes it, for the script to check against V8. */
AN_EXPORT(an_hypot) double an_hypot(double a, double b) {
  return bellows::formants_detail::Hypot(static_cast<real>(a), static_cast<real>(b));
}

/* ---- resonator ---- */

/*
 * kind 0 Resonator, 1 AntiResonator. sets holds (freq, bw) per block, applied before the block;
 * x is filtered in place block by block. Resonator blocks end with Flush when flush is set.
 * Reset() runs before block reset_at when it is above 0.
 */
AN_EXPORT(an_resonator)
void an_resonator(int kind, double sr, const double* sets, float* x, int n, int block, int flush, int reset_at) {
  bellows::Resonator r;
  bellows::AntiResonator a;
  r.Init(sr);
  a.Init(sr);
  for (int i = 0, b = 0; i < n; i += block, ++b) {
    const int end = i + block < n ? i + block : n;
    if (reset_at > 0 && b == reset_at) {
      r.Reset();
      a.Reset();
    }
    if (kind == 0) {
      r.Set(sets[2 * b], sets[2 * b + 1]);
      r.Process(x, i, end);
      if (flush) r.Flush();
    } else {
      a.Set(sets[2 * b], sets[2 * b + 1]);
      a.Process(x, i, end);
    }
  }
}

/* Next() over a double input sequence, as a caller outside a buffer drives it. */
AN_EXPORT(an_resonator_next) void an_resonator_next(int kind, double sr, double f, double bw, const double* x, int n,
                                                    double* out) {
  bellows::Resonator r;
  bellows::AntiResonator a;
  r.Init(sr);
  a.Init(sr);
  r.Set(f, bw);
  a.Set(f, bw);
  for (int i = 0; i < n; ++i) out[i] = kind == 0 ? r.Next(x[i]) : a.Next(x[i]);
}

/* out: stages, hz, bw. */
AN_EXPORT(an_hpc) void an_hpc(double sr, double* out) {
  const bellows::HigherPoleCorrection c = bellows::HigherPoleCorrectionFor(sr);
  out[0] = c.stages;
  out[1] = c.hz;
  out[2] = c.bw;
}
