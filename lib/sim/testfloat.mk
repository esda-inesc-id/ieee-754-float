# Berkeley TestFloat: generates vectors with SoftFloat and checks the unit.
# The tools are fetched at fixed versions and built in lib/sim/testfloat-build.

TF_LEVEL?=1
# rounding modes tested, by name; TF_RND is the rnd_mode value of one run
TF_MODES?=rne rtz rdn rup rmm
TF_RND?=0
# formats tested: f16, f32, f64 and f128
TF_FMTS?=f32
# keep only the first TF_N vectors (smoke test); empty runs the full level
TF_N?=
TF_BUILD=$(abspath $(FPU_DIR)/lib/sim/testfloat-build)
TF_GEN=$(TF_BUILD)/berkeley-testfloat-3/build/Linux-x86_64-GCC/testfloat_gen
SOFTFLOAT_SHA=07ebd29db0cfb55723a79fbbffe99103ef38e305
TESTFLOAT_SHA=a9c849f1b0eb0264b626d9686ffae167d996e3be

# SoftFloat specialized for RISC-V: the results of invalid conversions to integers
# saturate as in RISC-V (x86's are 0x80000000), and the NaN results are canonical
TF_SPECIALIZE=RISCV
# names the build, so that a new version or specialization rebuilds it
TF_STAMP=$(TF_BUILD)/stamp-$(SOFTFLOAT_SHA)-$(TESTFLOAT_SHA)-$(TF_SPECIALIZE)

$(TF_GEN): $(TF_STAMP) ;

$(TF_STAMP):
	mkdir -p $(TF_BUILD)
	[ -d $(TF_BUILD)/berkeley-softfloat-3 ] || git clone -q https://github.com/ucb-bar/berkeley-softfloat-3.git $(TF_BUILD)/berkeley-softfloat-3
	[ -d $(TF_BUILD)/berkeley-testfloat-3 ] || git clone -q https://github.com/ucb-bar/berkeley-testfloat-3.git $(TF_BUILD)/berkeley-testfloat-3
	cd $(TF_BUILD)/berkeley-softfloat-3 && git checkout -q $(SOFTFLOAT_SHA)
	cd $(TF_BUILD)/berkeley-testfloat-3 && git checkout -q $(TESTFLOAT_SHA)
	$(MAKE) -C $(TF_BUILD)/berkeley-softfloat-3/build/Linux-x86_64-GCC clean
	$(MAKE) -C $(TF_BUILD)/berkeley-testfloat-3/build/Linux-x86_64-GCC clean
	$(MAKE) -C $(TF_BUILD)/berkeley-softfloat-3/build/Linux-x86_64-GCC SPECIALIZE_TYPE=$(TF_SPECIALIZE)
	$(MAKE) -C $(TF_BUILD)/berkeley-testfloat-3/build/Linux-x86_64-GCC SPECIALIZE_TYPE=$(TF_SPECIALIZE) testfloat_gen
	touch $@

# builds TestFloat only (the model check uses testfloat_gen)
testfloat-build: $(TF_GEN)

# the formats of TF_FMTS that the unit supports (TF_FMTS_OK in its hw.mk, or every one)
TF_RUN_FMTS=$(if $(TF_FMTS_OK),$(filter $(TF_FMTS_OK),$(TF_FMTS)),$(TF_FMTS))

testfloat: $(TF_GEN)
	@status=0; for fmt in $(TF_RUN_FMTS); do for op in $(TF_OPS); do for m in $(TF_MODES); do \
	  case $$m in rne) r=0 g=-rnear_even;; rtz) r=1 g=-rminMag;; rdn) r=2 g=-rmin;; \
	    rup) r=3 g=-rmax;; rmm) r=4 g=-rnear_maxMag;; *) echo "unknown mode $$m"; exit 1;; esac; \
	  case $$op in *_to) fn=$${op}_$$fmt;; to_*) fn=$${fmt}_$$op;; *) fn=$${fmt}_$$op;; esac; \
	  $(TF_GEN) -level $(TF_LEVEL) -exact $$g $$fn 2>/dev/null $(if $(TF_N),| head -n $(TF_N)) > vectors.tv; \
	  $(MAKE) --no-print-directory clean; \
	  $(MAKE) --no-print-directory run TESTFLOAT=1 TF_FLAGS=1 TF_OP=$$op TF_RND=$$r TF_FMT=$$fmt > testfloat_$${fmt}_$${op}_$$m.rpt 2>&1; \
	  [ -f fails.tv ] && mv fails.tv fails_$${fmt}_$${op}_$$m.tv; \
	  echo "$(CORE) $${fmt}_$$op $$m: $$(grep -h 'TESTFLOAT' testfloat_$${fmt}_$${op}_$$m.rpt | tail -1)"; \
	  grep -q 'TESTFLOAT' testfloat_$${fmt}_$${op}_$$m.rpt || tail -n 20 testfloat_$${fmt}_$${op}_$$m.rpt; \
	  grep -Eq 'TESTFLOAT vectors=[1-9][0-9]* fails=0$$' testfloat_$${fmt}_$${op}_$$m.rpt || status=1; \
	done; done; done; rm -f vectors.tv; $(MAKE) --no-print-directory clean; exit $$status

# every a*b + c of the small formats (EX_FMTS: fp4 fp6 e4m3 e5m2) in each mode, the
# expected results from the bit-accurate C model (sw_model/tests/fma_vectors.c)
EX_FMTS?=fp4 fp6 e4m3 e5m2
FMA_VECTORS=$(abspath $(FPU_DIR)/sw_model/build/fma_vectors)

$(FMA_VECTORS): $(FPU_DIR)/sw_model/tests/fma_vectors.c $(wildcard $(FPU_DIR)/sw_model/c/*)
	$(MAKE) -C $(FPU_DIR)/sw_model build/fma_vectors

exhaustive: $(FMA_VECTORS)
	@status=0; for fmt in $(EX_FMTS); do for m in $(TF_MODES); do \
	  case $$fmt in fp4) w="4 2";; fp6) w="6 3";; e4m3) w="8 4";; e5m2) w="8 5";; *) echo "unknown format $$fmt"; exit 1;; esac; \
	  case $$m in rne) r=0;; rtz) r=1;; rdn) r=2;; rup) r=3;; rmm) r=4;; *) echo "unknown mode $$m"; exit 1;; esac; \
	  $(FMA_VECTORS) $$w $$r > vectors.tv; \
	  $(MAKE) --no-print-directory clean; \
	  $(MAKE) --no-print-directory run TESTFLOAT=1 TF_OP=mulAdd TF_RND=$$r TF_FMT=$$fmt > exhaustive_$${fmt}_$$m.rpt 2>&1; \
	  [ -f fails.tv ] && mv fails.tv fails_$${fmt}_$$m.tv; \
	  echo "$(CORE) $$fmt mulAdd $$m: $$(grep -h 'TESTFLOAT' exhaustive_$${fmt}_$$m.rpt | tail -1)"; \
	  grep -Eq 'TESTFLOAT vectors=[1-9][0-9]* fails=0$$' exhaustive_$${fmt}_$$m.rpt || status=1; \
	done; done; rm -f vectors.tv; $(MAKE) --no-print-directory clean; exit $$status

testfloat-clean:
	@rm -f vectors.tv fails.tv fails_*.tv testfloat_*.rpt exhaustive_*.rpt sim_config.vh

.PHONY: testfloat testfloat-build testfloat-clean exhaustive model-fma

# ffma against the C model, exception flags included: MODEL_N random a*b + c of the
# formats MODEL_FMA_FMTS in each mode, drawn so that every exception is frequent
# (sw_model/tests/fma_vectors.c)
MODEL_FMA_FMTS?=f16 f32 f64
MODEL_N?=200000

model-fma: $(FMA_VECTORS)
	@status=0; for fmt in $(MODEL_FMA_FMTS); do for m in $(TF_MODES); do \
	  case $$fmt in f16) w="16 5";; f32) w="32 8";; f64) w="64 11";; *) echo "unknown format $$fmt"; exit 1;; esac; \
	  case $$m in rne) r=0;; rtz) r=1;; rdn) r=2;; rup) r=3;; rmm) r=4;; *) echo "unknown mode $$m"; exit 1;; esac; \
	  IEEE754_SUBNORMALS=$(if $(filter 1,$(AMD)),0,1) $(FMA_VECTORS) $$w $$r $(MODEL_N) > vectors.tv; \
	  $(MAKE) --no-print-directory clean; \
	  $(MAKE) --no-print-directory run TESTFLOAT=1 TF_FLAGS=1 TF_OP=mulAdd TF_RND=$$r TF_FMT=$$fmt > model_$${fmt}_$$m.rpt 2>&1; \
	  [ -f fails.tv ] && mv fails.tv fails_model_$${fmt}_$$m.tv; \
	  echo "$(CORE) $$fmt model mulAdd $$m: $$(grep -h 'TESTFLOAT' model_$${fmt}_$$m.rpt | tail -1)"; \
	  grep -Eq 'TESTFLOAT vectors=[1-9][0-9]* fails=0$$' model_$${fmt}_$$m.rpt || status=1; \
	done; done; rm -f vectors.tv; $(MAKE) --no-print-directory clean; exit $$status
