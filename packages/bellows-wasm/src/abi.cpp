/*
 * The C ABI the JavaScript side drives: bellows-embedded's engines and effects behind handles.
 *
 * A voice or an effect is created by unit number (units.gen.h) with every param value in the
 * TypeScript spec order, and from then on is touched only through these calls. Audio crosses in
 * one buffer the module owns, bw_io(): kIoFrames of left followed by kIoFrames of right. A voice
 * renders into it from silence and the caller adds it into its own output, which is the voice
 * contract (voices add); an effect processes it in place, which is the effect contract.
 */
#include "unit.h"

#include "bellows/dsp/wavetable.h"

void* operator new(__SIZE_TYPE__ n) { return malloc(n); }
void operator delete(void* p) noexcept { free(p); }
void operator delete(void* p, __SIZE_TYPE__) noexcept { free(p); }

namespace bwasm {
float g_io[2 * kIoFrames];
}  // namespace bwasm

/* ---------------- exports ---------------- */

#define BW_EXPORT(name) extern "C" __attribute__((export_name(#name)))

extern "C" void __wasm_call_ctors(void);

using bellows::real;
using bellows::operator""_r;

/* Bytes in the compute type (4 or 8): the JavaScript side writes param arrays (vals, zone fields)
 * at this width. Every scalar crosses as an f64 or f32 export argument by itself. */
BW_EXPORT(bw_real_bytes) int bw_real_bytes() { return static_cast<int>(sizeof(real)); }

BW_EXPORT(bw_init) void bw_init() { __wasm_call_ctors(); }
BW_EXPORT(bw_io) float* bw_io() { return bwasm::g_io; }
/* The wavetable engine's default morph table, [level][frame][sample], for test/wavetable-table.mjs
 * to compare with the TypeScript's: built on first call in the shipped double build
 * (BELLOWS_WT_RUNTIME), the generated constant in the float build. */
BW_EXPORT(bw_wt_morph) const float* bw_wt_morph() { return bellows::WtMorph().data; }
BW_EXPORT(bw_wt_morph_floats) int bw_wt_morph_floats() {
  const bellows::WavetableMip& m = bellows::WtMorph();
  return m.levels * m.frames * m.length;
}
BW_EXPORT(bw_io_frames) int bw_io_frames() { return bwasm::kIoFrames; }
BW_EXPORT(bw_unit_count) int bw_unit_count() { return bwasm::kUnitCount; }
/* What the JavaScript half checks before it drives a module it did not ship with (bellowsjs's
 * built-in module path): the hash of src/manifest.gen.json, which numbers the units and their
 * params, and the version of these calls, raised whenever an export's arguments or meaning change. */
BW_EXPORT(bw_manifest_hash) unsigned bw_manifest_hash() { return bwasm::kManifestHash; }
BW_EXPORT(bw_abi_version) int bw_abi_version() { return 2; }
/* The highest rate the module serves (RateServed): above it every constructor returns null. */
BW_EXPORT(bw_max_rate) double bw_max_rate() { return bwasm::kMaxRate; }

BW_EXPORT(bw_voice_new)
bwasm::Voice* bw_voice_new(int unit, real sr, const char* label, const real* vals, int variant) {
  if (!bwasm::RateServed(sr)) return nullptr;
  return bwasm::NewVoice(unit, sr, label, vals, variant);
}
BW_EXPORT(bw_voice_on) void bw_voice_on(bwasm::Voice* v, real hz, real vel) { v->On(hz, vel); }
BW_EXPORT(bw_voice_off) void bw_voice_off(bwasm::Voice* v) { v->Off(); }
BW_EXPORT(bw_voice_set) void bw_voice_set(bwasm::Voice* v, int i, real x) { v->Set(i, x); }
BW_EXPORT(bw_voice_active) int bw_voice_active(bwasm::Voice* v) { return v->Active() ? 1 : 0; }
/* Renders n frames (at most kIoFrames) from silence into bw_io(); returns Active() after. */
BW_EXPORT(bw_voice_run) int bw_voice_run(bwasm::Voice* v, int n) {
  float* l = bwasm::g_io;
  float* r = bwasm::g_io + bwasm::kIoFrames;
  for (int i = 0; i < n; ++i) l[i] = r[i] = 0.0_r;
  v->Run(l, r, n);
  return v->Active() ? 1 : 0;
}
/* Renders n frames (at most kIoFrames) ADDING into bw_io() as it stands: the caller loads its own
 * output there first and reads the sum back, so each sample is rounded to float once, as the
 * TypeScript's out[i] += y is. bw_voice_run, rendering from silence, rounds twice. */
BW_EXPORT(bw_voice_mix) int bw_voice_mix(bwasm::Voice* v, int n) {
  if (n > bwasm::kIoFrames) n = bwasm::kIoFrames;
  if (n > 0) v->Run(bwasm::g_io, bwasm::g_io + bwasm::kIoFrames, n);
  return v->Active() ? 1 : 0;
}
BW_EXPORT(bw_voice_free) void bw_voice_free(bwasm::Voice* v) { delete v; }

BW_EXPORT(bw_fx_new) bwasm::Fx* bw_fx_new(int unit, real sr, const real* vals, real aux) {
  if (!bwasm::RateServed(sr)) return nullptr;
  return bwasm::NewFx(unit, sr, vals, aux);
}
BW_EXPORT(bw_fx_set) void bw_fx_set(bwasm::Fx* f, int i, real x) { f->Set(i, x); }
BW_EXPORT(bw_fx_reset) void bw_fx_reset(bwasm::Fx* f) { f->Reset(); }
/* Processes n frames (at most kIoFrames) of bw_io() in place. */
BW_EXPORT(bw_fx_run) void bw_fx_run(bwasm::Fx* f, int n) {
  f->Run(bwasm::g_io, bwasm::g_io + bwasm::kIoFrames, n);
}
BW_EXPORT(bw_fx_free) void bw_fx_free(bwasm::Fx* f) { delete f; }
