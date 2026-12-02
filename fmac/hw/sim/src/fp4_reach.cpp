// Exhaustive reachable-state search of fmac_core1 for fp4 (E2M1), run by make fp4-reach:
// from reset, every state (valid_d1, acc_exp_reg, acc_man_reg) reachable under any sequence
// of fp4 operand pairs and valid_i, and in each state every input; prints the bits of the
// sticky field small_in[8:0] and man_norm[0] ever set, and the largest res_e.
#include <cstdio>
#include <set>
#include <deque>
#include <cstdint>
#include "Vfmac_core1.h"
#include "Vfmac_core1___024root.h"
#include "verilated.h"

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  auto *t = new Vfmac_core1;
  auto *r = t->rootp;
  // reset
  t->clk = 0; t->rst = 1; t->eval(); t->rst = 0; t->eval();
  auto key = [&]() {
    return (uint32_t)r->fmac_core1__DOT__valid_d1 | (uint32_t)r->fmac_core1__DOT__acc_exp_reg << 1 |
           (uint32_t)r->fmac_core1__DOT__acc_man_reg << 8;
  };
  auto set = [&](uint32_t k) {
    r->fmac_core1__DOT__valid_d1 = k & 1;
    r->fmac_core1__DOT__acc_exp_reg = (k >> 1) & 0x7f;
    r->fmac_core1__DOT__acc_man_reg = (k >> 8) & 0x1ff;
  };
  std::set<uint32_t> seen;
  std::deque<uint32_t> q;
  seen.insert(key());
  q.push_back(key());
  unsigned small_hit = 0, man0_hit = 0, res_e_max = 0, res_e6 = 0;
  while (!q.empty()) {
    uint32_t s = q.front();
    q.pop_front();
    for (int v = 0; v < 2; v++)
      for (int a = 0; a < 16; a++)
        for (int b = 0; b < 16; b++) {
          set(s);
          t->clk = 0;
          t->valid_i = v;
          int xs[2] = {a, b};
          for (int i = 0; i < 2; i++) {
            int x = xs[i], e = (x >> 1) & 3, f = x & 1, nsub = e != 0;
            int sg = x >> 3, ex = nsub ? e : 1, mn = nsub << 1 | f, z = !nsub && !f;
            if (i == 0) t->op_a_sign = sg, t->op_a_exp = ex, t->op_a_man = mn, t->op_a_zero = z;
            else t->op_b_sign = sg, t->op_b_exp = ex, t->op_b_man = mn, t->op_b_zero = z;
          }
          t->op_a_nan = t->op_b_nan = t->op_a_inf = t->op_b_inf = 0;
          t->eval();
          small_hit |= r->fmac_core1__DOT__small_in & 0x1ff;
          man0_hit |= r->fmac_core1__DOT__gen_sub_out__DOT__man_norm & 1;
          unsigned e = r->fmac_core1__DOT__res_e & 0x7f;
          res_e6 |= e >> 6;
          if (e > res_e_max) res_e_max = e;
          t->clk = 1;
          t->eval();
          uint32_t n = key();
          if (seen.insert(n).second) q.push_back(n);
        }
  }
  printf("reachable states %zu\nsticky field small_in[8:0] bits ever 1: ", seen.size());
  for (int i = 0; i < 9; i++)
    if (small_hit >> i & 1) printf("%d ", i);
  printf("\nman_norm[0] ever 1: %u\nres_e max %u, res_e[6] ever 1: %u\n", man0_hit, res_e_max, res_e6);
  delete t;
  return 0;
}
