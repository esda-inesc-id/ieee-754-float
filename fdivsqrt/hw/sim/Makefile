CORE:=fdivsqrt
FPU_DIR:=../../..

include $(FPU_DIR)/lib/sim/sim.mk

# fdivsqrt against the C model, flags included: MODEL_N (200,000) random divisions and
# square roots of the formats MODEL_DS_FMTS, and every binary16 square root, in each mode
# (sw_model/tests/divsqrt_vectors.c)
MODEL_DS_FMTS?=f16 f32 f64
DIVSQRT_VECTORS=$(abspath $(FPU_DIR)/sw_model/build/divsqrt_vectors)

$(DIVSQRT_VECTORS): $(FPU_DIR)/sw_model/tests/divsqrt_vectors.c $(wildcard $(FPU_DIR)/sw_model/c/*)
	$(MAKE) -C $(FPU_DIR)/sw_model build/divsqrt_vectors

model-divsqrt: $(DIVSQRT_VECTORS)
	@status=0; for fmt in $(MODEL_DS_FMTS); do for op in div sqrt; do for m in $(TF_MODES); do \
	  case $$fmt in f16) w="16 5";; f32) w="32 8";; f64) w="64 11";; *) echo "unknown format $$fmt"; exit 1;; esac; \
	  case $$m in rne) r=0;; rtz) r=1;; rdn) r=2;; rup) r=3;; rmm) r=4;; *) echo "unknown mode $$m"; exit 1;; esac; \
	  n=$(MODEL_N); [ $$fmt = f16 ] && [ $$op = sqrt ] && n=0; \
	  $(DIVSQRT_VECTORS) $$w $$op $$r $$n > vectors.tv; \
	  $(MAKE) --no-print-directory clean; \
	  $(MAKE) --no-print-directory run TESTFLOAT=1 TF_FLAGS=1 TF_OP=$$op TF_RND=$$r TF_FMT=$$fmt > model_$${fmt}_$${op}_$$m.rpt 2>&1; \
	  [ -f fails.tv ] && mv fails.tv fails_model_$${fmt}_$${op}_$$m.tv; \
	  echo "fdivsqrt $$fmt model $$op $$m: $$(grep -h 'TESTFLOAT' model_$${fmt}_$${op}_$$m.rpt | tail -1)"; \
	  grep -Eq 'TESTFLOAT vectors=[1-9][0-9]* fails=0$$' model_$${fmt}_$${op}_$$m.rpt || status=1; \
	done; done; done; rm -f vectors.tv; $(MAKE) --no-print-directory clean; exit $$status

.PHONY: model-divsqrt
