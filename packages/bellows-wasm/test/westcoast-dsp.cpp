/*
 * The west coast voice's low pass gate, exported so test/westcoast-dsp.mjs can hold its cutoff
 * against src/engines/westcoast.ts at every control tick. Built with the module's own runtime, in
 * double.
 */
#define private public
#include "bellows/engines/westcoast.h"
#undef private

#define WC_EXPORT(name) extern "C" __attribute__((export_name(#name)))

extern "C" void* malloc(__SIZE_TYPE__);
extern "C" void free(void*);
void* operator new(__SIZE_TYPE__ n) { return malloc(n); }
void operator delete(void* p) noexcept { free(p); }
void operator delete(void* p, __SIZE_TYPE__) noexcept { free(p); }

/* A note of n control ticks of 16 samples, released halfway; cut[t] is the gate's cutoff in Hz
 * after tick t, amp[t] its level. */
WC_EXPORT(wc_gate)
void wc_gate(double sr, double color, double decay, double freq, int ticks, double* cut, double* amp) {
  auto* v = new bellows::WestCoast;
  bellows::WestCoast::Params p;
  p.lpg_color = color;
  p.lpg_decay = decay;
  v->Init(sr, p);
  v->NoteOn(freq, 0.9);
  float l[16], r[16];
  for (int t = 0; t < ticks; ++t) {
    if (t == ticks / 2) v->NoteOff();
    for (int i = 0; i < 16; ++i) l[i] = r[i] = 0.0f;
    v->Process(l, r, 0, 16);
    cut[t] = v->lpg_.fc_;
    amp[t] = v->amp_;
  }
  delete v;
}
