/* musl's libm, the one every module links, as exports: test/musl.mjs puts these in place of
 * Math's for the TypeScript side of a test, so a difference left over is the transcription's and
 * never V8's last bit against musl's. */
#include <math.h>
#define E(name) extern "C" __attribute__((export_name(#name)))
E(m_sin) double m_sin(double x) { return sin(x); }
E(m_cos) double m_cos(double x) { return cos(x); }
E(m_tan) double m_tan(double x) { return tan(x); }
E(m_tanh) double m_tanh(double x) { return tanh(x); }
E(m_sinh) double m_sinh(double x) { return sinh(x); }
E(m_cosh) double m_cosh(double x) { return cosh(x); }
E(m_exp) double m_exp(double x) { return exp(x); }
E(m_expm1) double m_expm1(double x) { return expm1(x); }
E(m_log) double m_log(double x) { return log(x); }
E(m_log10) double m_log10(double x) { return log10(x); }
E(m_log2) double m_log2(double x) { return log2(x); }
E(m_log1p) double m_log1p(double x) { return log1p(x); }
E(m_pow) double m_pow(double x, double y) { return pow(x, y); }
E(m_atan2) double m_atan2(double y, double x) { return atan2(y, x); }
E(m_atan) double m_atan(double x) { return atan(x); }
E(m_asin) double m_asin(double x) { return asin(x); }
E(m_acos) double m_acos(double x) { return acos(x); }
E(m_cbrt) double m_cbrt(double x) { return cbrt(x); }
E(m_exp2) double m_exp2(double x) { return exp2(x); }
