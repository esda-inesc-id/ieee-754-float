// TestFloat f*_mulAdd vectors (testfloat_gen output on stdin: a b c result flags, in hex)
// as fmac streams a*b + c*1 through the C model (LGUARD_W = RGUARD_W = 0), with the
// feedback rounding FB (ieee754_mac_set_feedback: 0 odd, 1 truncate, 2 last kept bit ORed
// with the first dropped bit, 3 nearest ties up, 4 nearest ties to even, the RTL), in
// rounding mode RND (0 rne, 1 rtz, 2 rdn, 3 rup, 4 rmm). Prints the mismatches.
// usage: testfloat_gen -level 1 -r<mode> f16_mulAdd | rto_testfloat 16 5 RND FB
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ieee754_model.h"

int main(int argc, char **argv) {
  if (argc != 5) {
    fprintf(stderr, "usage: rto_testfloat <data_w> <exp_w> <rnd 0..4> <feedback 0..4> < vectors\n");
    return 2;
  }
  int dw = atoi(argv[1]), ew = atoi(argv[2]), rnd = atoi(argv[3]), fb = atoi(argv[4]);
  if (dw < 4 || dw > 64) {
    fprintf(stderr, "rto_testfloat: data_w 4..64\n");
    return 2;
  }
  ieee754_set_special(ieee754_special_of(dw, ew));
  ieee754_set_rounding(rnd);
  ieee754_mac *mac = ieee754_mac_new(dw, ew, 0, 0);
  if (!mac) {
    fprintf(stderr, "rto_testfloat: unsupported format\n");
    return 2;
  }
  ieee754_mac_set_feedback(mac, fb);
  uint64_t one = (uint64_t)((1u << (ew - 1)) - 1) << (dw - ew - 1);  // 1.0
  uint64_t emask = ((1ull << ew) - 1) << (dw - ew - 1), fmask = (1ull << (dw - ew - 1)) - 1;
  unsigned long long a, b, c, r;
  unsigned flags;
  long vectors = 0, mismatches = 0;
  while (scanf("%llx %llx %llx %llx %x", &a, &b, &c, &r, &flags) == 5) {
    ieee754_mac_push(mac, a, b);
    ieee754_mac_push(mac, c, one);
    uint64_t res = ieee754_mac_result(mac);
    vectors++;
    // any NaN matches any NaN
    int nan_res = (res & emask) == emask && (res & fmask), nan_r = (r & emask) == emask && (r & fmask);
    if (res != r && !(nan_res && nan_r)) mismatches++;
  }
  printf("f%d rnd=%d fb=%d vectors=%ld mismatches=%ld\n", dw, rnd, fb, vectors, mismatches);
  ieee754_mac_free(mac);
  return mismatches != 0;
}
