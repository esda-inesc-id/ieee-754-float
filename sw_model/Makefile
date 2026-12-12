# Software model of the IEEE-754 units.
#
# make run CPROG=<example>|all|ieee754_tests   build and run a C++ program
# make run PYPROG=<program> ARGS="..."         run a program in python/
# make test                                    self-checks, raw core ops, header cores and math library
#                                              accuracy, needs no RTL tools
# make check                                   bit-accuracy against TestFloat and the RTL
# make fmac-accuracy                            fmac accuracy study (needs MPFR)
# make fma-formats                              ffma test, FP4 to binary128 (needs MPFR)
# make clean

CC=gcc
CXX=g++
PYTHON=python3

BUILD_DIR?=build
RTL_DIR?=..
ABS_BUILD_DIR:=$(abspath $(BUILD_DIR))

EXAMPLES:=dp newton-raph fft k-means black-scholes pink-noise
CPROG?=all

CFLAGS=-std=c11 -D_GNU_SOURCE -Wall -Wextra -O2 -fPIC -Ic
CXXFLAGS=-std=c++11 -Wall -O2 -Ic -Icpp -Iexamples -Iexamples/common $(addprefix -Iexamples/,$(EXAMPLES))

MODEL_HDR:=c/ieee754_model.h c/ieee754_math.h c/ieee754_mac.inc
MODEL_OBJ:=$(BUILD_DIR)/ieee754_model.o $(BUILD_DIR)/ieee754_math.o
LIB:=$(BUILD_DIR)/libieee754.so
MODEL_RUN:=$(BUILD_DIR)/model_run
TESTS:=$(BUILD_DIR)/ieee754_tests
MATH_ACCURACY:=$(BUILD_DIR)/math_accuracy
BENCH:=$(BUILD_DIR)/bench
GEN_INPUTS:=$(BUILD_DIR)/gen_inputs
# synthetic example inputs, generated from a fixed seed
INPUTS:=$(BUILD_DIR)/in/.done
CXX_HDR:=cpp/ieee754.h $(MODEL_HDR) examples/common/common.h

BENCH_SRC:=examples/benchmark.cpp examples/common/common.cpp $(foreach e,$(EXAMPLES),examples/$(e)/$(e).cpp)
BENCH_OBJ:=$(patsubst %.cpp,$(BUILD_DIR)/%.o,$(BENCH_SRC))
TESTS_OBJ:=$(BUILD_DIR)/tests/ieee754_tests.o $(BUILD_DIR)/examples/common/common.o

ifdef PYPROG
run: $(LIB)
	IEEE754_LIB=$(abspath $(LIB)) $(PYTHON) python/$(PYPROG) $(ARGS)
else ifeq ($(CPROG),ieee754_tests)
run: run-tests
else
run: $(BENCH) $(LIB) $(INPUTS)
	@rm -rf $(BUILD_DIR)/out
	@mkdir -p $(BUILD_DIR)/out
	$(BENCH) -i $(BUILD_DIR)/in -o $(BUILD_DIR)/out -e $(CPROG)
	@echo "outputs in $(BUILD_DIR)/out"
endif

run-tests: $(TESTS)
	$(TESTS)

run-math-accuracy: $(MATH_ACCURACY)
	$(MATH_ACCURACY)

RAW_CHECK:=$(BUILD_DIR)/raw_check

# the raw core operations: FP8 exhaustive against double, and rounded raw results = the ops
run-raw-check: $(RAW_CHECK)
	$(RAW_CHECK)

$(RAW_CHECK): tests/raw_check.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/raw_check.c $(MODEL_OBJ) -lm -o $@

# fma_raw without the pipeline against the fmac model, raw result for raw result
FMA_FAST_CHECK:=$(BUILD_DIR)/fma_fast_check
run-fma-fast-check: $(FMA_FAST_CHECK)
	$(FMA_FAST_CHECK) 200000 | tail -1

$(FMA_FAST_CHECK): tests/fma_fast_check.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/fma_fast_check.c $(MODEL_OBJ) -lm -o $@

# the fmac model without its registers against the clocked one, raw value for raw value
MAC_FAST_CHECK:=$(BUILD_DIR)/mac_fast_check
run-mac-fast-check: $(MAC_FAST_CHECK)
	$(MAC_FAST_CHECK) 2000 | tail -1

$(MAC_FAST_CHECK): tests/mac_fast_check.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/mac_fast_check.c $(MODEL_OBJ) -lm -o $@

# the header cores (cpp/core.h: unpack, core, pack, and the MAC) against the C model's raw
# operations: every FP8 pair, random wider pairs, in the five rounding modes, subnormals on
# and off
CORE_CHECK:=$(BUILD_DIR)/core_check
run-core-check: $(CORE_CHECK)
	@for f in e4m3 e5m2 e3m4 e2m5; do $(CORE_CHECK) $$f 0 64000 1 || exit 1; done
	@for f in b16 bf16 b32 e10m21 b64; do $(CORE_CHECK) $$f 100000 64000 1 || exit 1; done

$(CORE_CHECK): tests/core_check.cpp cpp/core.h $(MODEL_OBJ) $(MODEL_HDR)
	$(CXX) $(CXXFLAGS) tests/core_check.cpp $(MODEL_OBJ) -lm -o $@

test: run-tests run-raw-check run-fma-fast-check run-mac-fast-check run-core-check run-math-accuracy

FMAC_ACCURACY:=$(BUILD_DIR)/fmac_accuracy

fmac-accuracy: $(FMAC_ACCURACY)
	$(FMAC_ACCURACY) | tee $(BUILD_DIR)/fmac_accuracy.txt

$(FMAC_ACCURACY): study/fmac_accuracy.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) -ffp-contract=off study/fmac_accuracy.c $(MODEL_OBJ) -lmpfr -lgmp -lm -o $@

# TestFloat level-1 f*_mulAdd vectors as fmac streams a*b + c*1, with each feedback rounding
# and rounding mode (RTO_FMTS: f16 f32 f64)
RTO_TESTFLOAT:=$(BUILD_DIR)/rto_testfloat
RTO_FMTS?=f16 f32 f64
TF_GEN:=$(abspath ../lib/sim/testfloat-build/berkeley-testfloat-3/build/Linux-x86_64-GCC/testfloat_gen)

$(RTO_TESTFLOAT): study/rto_testfloat.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) study/rto_testfloat.c $(MODEL_OBJ) -lm -o $@

rto-testfloat: $(RTO_TESTFLOAT)
	@for f in $(RTO_FMTS); do case $$f in f16) w="16 5";; f32) w="32 8";; f64) w="64 11";; esac; \
	  for fb in 0 1 2 3 4; do r=0; for m in near_even minMag min max near_maxMag; do \
	    $(TF_GEN) -level 1 -r$$m $${f}_mulAdd | $(RTO_TESTFLOAT) $$w $$r $$fb; r=$$((r + 1)); \
	  done; done; done

FMA_FORMATS:=$(BUILD_DIR)/fma_formats

# ffma/fmac test: FP4, FP6, FP8 exhaustive; bfloat16 to binary128 random (needs MPFR)
fma-formats: $(FMA_FORMATS)
	$(FMA_FORMATS)

$(FMA_FORMATS): tests/fma_formats.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) -ffp-contract=off tests/fma_formats.c $(MODEL_OBJ) -lmpfr -lgmp -lm -o $@

FMA_VECTORS:=$(BUILD_DIR)/fma_vectors

# mulAdd vectors for the RTL testbench: exhaustive of a small format (fmac/hw/sim), or
# random (ffma/hw/sim model-fma)
$(FMA_VECTORS): tests/fma_vectors.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/fma_vectors.c $(MODEL_OBJ) -lm -o $@

DIVSQRT_VECTORS:=$(BUILD_DIR)/divsqrt_vectors

# random division and square root vectors, and every binary16 root, for the RTL testbench
# (fdivsqrt/hw/sim model-divsqrt)
$(DIVSQRT_VECTORS): tests/divsqrt_vectors.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/divsqrt_vectors.c $(MODEL_OBJ) -lm -o $@

CVT_VECTORS:=$(BUILD_DIR)/cvt_vectors

# random integer conversion vectors for the RTL testbench (fcvt/hw/sim model-cvt)
$(CVT_VECTORS): tests/cvt_vectors.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/cvt_vectors.c $(MODEL_OBJ) -lm -o $@

MAC_VECTORS:=$(BUILD_DIR)/mac_vectors

# random fmac streams of a format with the model's results, for the RTL stream testbench
$(MAC_VECTORS): tests/mac_vectors.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/mac_vectors.c $(MODEL_OBJ) -lm -o $@

check: $(MODEL_RUN) $(LIB)
	IEEE754_LIB=$(abspath $(LIB)) $(PYTHON) tests/check.py --rtl $(RTL_DIR) \
	  --work $(ABS_BUILD_DIR)/check --model-run $(MODEL_RUN)

$(BUILD_DIR)/%.o: c/%.c $(MODEL_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIB): $(MODEL_OBJ)
	$(CC) -shared $^ -lm -o $@

$(MATH_ACCURACY): tests/math_accuracy.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/math_accuracy.c $(MODEL_OBJ) -lm -o $@

$(MODEL_RUN): tests/model_run.c $(MODEL_OBJ) $(MODEL_HDR)
	$(CC) $(CFLAGS) tests/model_run.c $(MODEL_OBJ) -lm -o $@

$(BENCH): $(BENCH_OBJ) $(MODEL_OBJ)
	$(CXX) $^ -lm -o $@

$(TESTS): $(TESTS_OBJ) $(MODEL_OBJ)
	$(CXX) $^ -lm -o $@

$(GEN_INPUTS): examples/common/gen_inputs.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $< -o $@

$(INPUTS): $(GEN_INPUTS)
	$(GEN_INPUTS) $(BUILD_DIR)/in
	@touch $@

$(BUILD_DIR)/%.o: %.cpp $(CXX_HDR)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD_DIR) python/__pycache__ tests/__pycache__

.PHONY: run run-tests run-raw-check run-fma-fast-check run-mac-fast-check run-math-accuracy test check fmac-accuracy rto-testfloat clean
