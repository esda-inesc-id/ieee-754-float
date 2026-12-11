// Ptfloat3's += reads the global op/last_mul state: a product whose result went to a new
// variable (copy-initialized, no operator=) is accumulated in place of the next += operand
#include <stdio.h>
#ifdef USE_REF
#include "ptfloat3.h"
typedef Ptfloat3 F;
#define BITS(x) ((long long)(x).getvalue())
#else
#include "ptfloat3_emu.h"
typedef emu::Num<emu::Ptf<DATA_W, PTF_M> > F;
#define BITS(x) ((long long)(x).v)
#endif
int main() {
  F a = 3.0, b = 5.0, c = 1.0, s = 0.0;
  F t = a * b;  // t = 15
  s += c;       // s should be 1
  char buf[100];
  snprintf(buf, sizeof buf, "t=%g s=%g (s should be 1)", (double)t, (double)s);
  puts(buf);
  return 0;
}
