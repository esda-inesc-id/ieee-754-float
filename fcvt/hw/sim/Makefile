CORE:=fcvt
FPU_DIR:=../../..

include $(FPU_DIR)/lib/sim/sim.mk

# fcvt against the C model, flags included: MODEL_N (200,000) random vectors of each conversion in
# the formats MODEL_CVT_FMTS and each mode (sw_model/tests/cvt_vectors.c)
MODEL_CVT_FMTS?=f32 f64
CVT_VECTORS=$(abspath $(FPU_DIR)/sw_model/build/cvt_vectors)

$(CVT_VECTORS): $(FPU_DIR)/sw_model/tests/cvt_vectors.c $(wildcard $(FPU_DIR)/sw_model/c/*)
	$(MAKE) -C $(FPU_DIR)/sw_model build/cvt_vectors

model-cvt: $(CVT_VECTORS)
	@status=0; for fmt in $(MODEL_CVT_FMTS); do for op in $(TF_OPS); do for m in $(TF_MODES); do \
	  case $$fmt in f32) w="32 8";; f64) w="64 11";; *) echo "unknown format $$fmt"; exit 1;; esac; \
	  case $$op in i32_to) f=0;; ui32_to) f=1;; to_i32) f=2;; to_ui32) f=3;; esac; \
	  case $$m in rne) r=0;; rtz) r=1;; rdn) r=2;; rup) r=3;; rmm) r=4;; *) echo "unknown mode $$m"; exit 1;; esac; \
	  $(CVT_VECTORS) $$w $$f $$r $(MODEL_N) > vectors.tv; \
	  $(MAKE) --no-print-directory clean; \
	  $(MAKE) --no-print-directory run TESTFLOAT=1 TF_FLAGS=1 TF_OP=$$op TF_RND=$$r TF_FMT=$$fmt > model_$${fmt}_$${op}_$$m.rpt 2>&1; \
	  [ -f fails.tv ] && mv fails.tv fails_model_$${fmt}_$${op}_$$m.tv; \
	  echo "fcvt $$fmt model $$op $$m: $$(grep -h 'TESTFLOAT' model_$${fmt}_$${op}_$$m.rpt | tail -1)"; \
	  grep -Eq 'TESTFLOAT vectors=[1-9][0-9]* fails=0$$' model_$${fmt}_$${op}_$$m.rpt || status=1; \
	done; done; done; rm -f vectors.tv; $(MAKE) --no-print-directory clean; exit $$status

.PHONY: model-cvt
