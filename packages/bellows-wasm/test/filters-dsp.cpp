/*
 * The filters under test/filters-dsp.mjs, one call each: a unit run over an input that holds a NaN
 * and an infinity, with its setter handed non-finite values partway. Built with the module's own
 * runtime, in double.
 */
#include "bellows/dsp/filters.h"

#define FD_EXPORT(name) extern "C" __attribute__((export_name(#name)))

static const double kNaN = __builtin_nan("");
static const double kInf = __builtin_inf();

/* unit 0 Svf, 1 LadderFilter, 2 OnePole, 3 DcBlocker; at sample `poison` every setter of the unit
 * is called once with each argument non-finite in turn. */
FD_EXPORT(fd_run) void fd_run(int unit, double sr, const float* in, float* out, int n, int poison) {
  bellows::Svf svf;
  bellows::LadderFilter ladder;
  bellows::OnePole one;
  bellows::DcBlocker dc;
  svf.Init(sr);
  ladder.Init(sr);
  one.Init(sr);
  dc.Init(sr);
  svf.Set(1200.0, 0.7);
  ladder.Set(1200.0, 0.4, 1.5);
  one.SetLowpass(2000.0);
  for (int i = 0; i < n; ++i) {
    if (i == poison) {
      svf.Set(kNaN, 0.7);
      svf.Set(1200.0, kInf);
      svf.Set(1200.0, 0.7, -kInf);
      ladder.Set(kNaN, 0.4, 1.5);
      ladder.Set(1200.0, kNaN, 1.5);
      ladder.Set(1200.0, 0.4, kInf);
      one.SetLowpass(kNaN);
      one.SetHighpass(kInf);
    }
    const double x = in[i];
    double y = 0.0;
    if (unit == 0) y = svf.Process(x);
    else if (unit == 1) y = ladder.Process(x);
    else if (unit == 2) y = one.Process(x);
    else y = dc.Process(x);
    out[i] = static_cast<float>(y);
  }
}
