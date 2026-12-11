/*
 * The dynamics detectors' state, exported so test/dynamics-dsp.mjs can hold it against
 * src/fx/dynamics.ts sample by sample: the compressor's level envelope in dB, the limiter's
 * required reduction and its running window sum, and the conversions under them. These are
 * doubles that the float output rounds away almost always, so the audio rows cannot see a last
 * bit here; the state can. Built with the module's own runtime, in double.
 */
#define private public
#include "bellows/fx/dynamics.h"
#undef private

#define DD_EXPORT(name) extern "C" __attribute__((export_name(#name)))

using bellows::real;

extern "C" void* malloc(__SIZE_TYPE__);
extern "C" void free(void*);
void* operator new(__SIZE_TYPE__ n) { return malloc(n); }
void operator delete(void* p) noexcept { free(p); }
void operator delete(void* p, __SIZE_TYPE__) noexcept { free(p); }

extern "C" void __wasm_call_ctors(void);
DD_EXPORT(dd_init) void dd_init() { __wasm_call_ctors(); }

DD_EXPORT(dd_floor_lin) double dd_floor_lin() { return bellows::kDynFloorLin; }
DD_EXPORT(dd_level_db) double dd_level_db(double x) { return bellows::LevelDb(x); }
DD_EXPORT(dd_gain) double dd_gain(double db) { return bellows::DynGain(db); }

/* n samples of l and r through a compressor, one at a time; env[i] is its envelope after sample i. */
DD_EXPORT(dd_compressor)
void dd_compressor(double sr, double threshold, double ratio, double knee, double attack, double release, double makeup,
                   float* l, float* r, int n, double* env) {
  auto& c = *new bellows::Compressor<10, 192000>;
  bellows::Compressor<10, 192000>::Params p;
  p.threshold_db = threshold;
  p.ratio = ratio;
  p.knee_db = knee;
  p.attack = attack;
  p.release = release;
  p.makeup_db = makeup;
  c.Init(sr, p);
  for (int i = 0; i < n; ++i) {
    c.Process(l, r, i, i + 1);
    env[i] = c.env_;
  }
  delete &c;
}

/* The same through a limiter: renv[i] its required reduction, sum[i] its window sum. */
DD_EXPORT(dd_limiter)
void dd_limiter(double sr, double ceiling, double release, float* l, float* r, int n, double* renv, double* sum) {
  auto& lim = *new bellows::Limiter<192000>;
  bellows::Limiter<192000>::Params p;
  p.ceiling_db = ceiling;
  p.release = release;
  lim.Init(sr, p);
  for (int i = 0; i < n; ++i) {
    lim.Process(l, r, i, i + 1);
    renv[i] = lim.renv_;
    sum[i] = lim.avg_sum_;
  }
  delete &lim;
}
