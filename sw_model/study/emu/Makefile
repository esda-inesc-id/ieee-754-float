#
# Checks of the format emulator (sw_model/cpp/emu.h and the families' wrappers on Float's raw
# core ops); results in results/
#
# make ieee     IEEE ops (pack_raw of the raw cores) against the previous model (OLD_FLOAT_REV):
#               every binary16 and bfloat16 pair (RNE, flags), random binary16/bfloat16/
#               binary32/binary64 pairs in the five rounding modes; FP8 against double
# make fam      PT-Float, posit and takum ops on the raw cores against their libraries: every
#               8- and 16-bit pair (add, sub, mul, div) and root, 10^7 random 32-bit pairs;
#               sqrt and fma against exact results (MPFR)
# make core     the compile-time policies (the formats' codecs on Float's header cores, core.h)
#               against the raw path checked by make fam: every 8- and 16-bit pair (add, sub,
#               mul, div), every root, every 8-bit fma triple, 10^6 random fma triples above 8
#               bits, MAC streams; 10^7 random 32-bit pairs
# make class    the same programs with J. Lopes's Ptfloat3 class (PTF_REF_REV) and
#               emu::Num<emu::Ptf>, bit for bit, for six PT-Float formats; class_hazard
# make speed    ns per add and mul: previous libraries, raw-core ops, emu::Num
# make smoke    emu::Num in every family
#
# The families' repositories (with their emu-cpp wrappers): POSIT_DIR, PTF_DIR, TAKUM_DIR.
# Every job runs at nice 19; JOBS parallel processes.
#

FLOAT_ROOT:=$(abspath ../../..)
POSIT_DIR?=$(FLOAT_ROOT)/../posit
PTF_DIR?=$(FLOAT_ROOT)/../pt-float-3
TAKUM_DIR?=$(FLOAT_ROOT)/../takum
OLD_FLOAT_REV?=29f9aa5
PTF_REF_REV?=code-tables
JOBS?=14
B:=build
R:=results

MODEL:=$(FLOAT_ROOT)/sw_model/c
CPPDIR:=$(FLOAT_ROOT)/sw_model/cpp
PTF_SW:=$(PTF_DIR)/software
POSIT_SW:=$(POSIT_DIR)/software
TAKUM_SW:=$(TAKUM_DIR)/software
# -flto: the cores inlined into the policies at link time (little gain measured; -O3 made the
# PT-Float library slower); the previous IEEE model (symbols renamed with objcopy) without it
CFLAGS:=-std=gnu11 -O2 -flto -Wall -Wno-unused-function
CXXFLAGS:=-std=c++11 -O2 -flto -Wall
OLD_CFLAGS:=-std=gnu11 -O2 -Wall -Wno-unused-function
NICE:=nice -n 19

$(B)/.dir:
	mkdir -p $(B) $(R) && touch $@

# Float's model, and the previous one with its symbols renamed old_*
$(B)/model.o: $(MODEL)/ieee754_model.c $(MODEL)/ieee754_model.h $(MODEL)/ieee754_mac.inc $(B)/.dir
	gcc $(CFLAGS) -c $< -o $@
$(B)/old_model.o: $(B)/.dir
	mkdir -p $(B)/old
	for f in ieee754_model.c ieee754_model.h ieee754_mac.inc; do git -C $(FLOAT_ROOT) show $(OLD_FLOAT_REV):sw_model/c/$$f > $(B)/old/$$f; done
	gcc $(OLD_CFLAGS) -c $(B)/old/ieee754_model.c -o $(B)/old/model.o
	nm $(B)/old/model.o | awk '$$2=="T"{print $$3" old_"$$3}' > $(B)/old/syms.txt
	objcopy --redefine-syms=$(B)/old/syms.txt $(B)/old/model.o $@

# the families' libraries and wrappers
PTF_INC:=-I$(MODEL) -I$(PTF_SW) -I$(PTF_SW)/ieee754 -I$(PTF_SW)/pc
$(B)/ptf.o: $(PTF_SW)/pc/iob_ptfloat3.c $(PTF_SW)/pc/ptfloat3_core.h $(B)/.dir
	gcc $(CFLAGS) $(PTF_INC) -c $< -o $@
POSIT_INC:=-I$(POSIT_SW)/ieee754 -I$(MODEL) -I$(POSIT_SW) -I$(POSIT_SW)/pc
$(B)/positlib.o: $(POSIT_SW)/pc/positlib.c $(B)/.dir
	gcc $(CFLAGS) $(POSIT_INC) -c $< -o $@
$(B)/posit_core.o: $(POSIT_SW)/pc/posit_core.c $(POSIT_SW)/pc/posit_core.h $(B)/.dir
	gcc $(CFLAGS) $(POSIT_INC) -c $< -o $@
TAKUM_INC:=-I$(MODEL) -I$(TAKUM_SW)
$(B)/takumlib.o: $(TAKUM_SW)/takumlib.c $(B)/.dir
	gcc $(CFLAGS) $(TAKUM_INC) -c $< -o $@
$(B)/takum_core.o: $(TAKUM_SW)/takum_core.c $(TAKUM_SW)/takum_core.h $(B)/.dir
	gcc $(CFLAGS) $(TAKUM_INC) -c $< -o $@
LIBS:=$(B)/model.o $(B)/ptf.o $(B)/positlib.o $(B)/posit_core.o $(B)/takumlib.o $(B)/takum_core.o

$(B)/ieee_check: ieee_check.c $(B)/model.o $(B)/old_model.o
	gcc $(CFLAGS) -I$(MODEL) $^ -lm -o $@
$(B)/ptf_check: ptf_check.c exact.h $(B)/ptf.o $(B)/model.o
	gcc $(CFLAGS) $(PTF_INC) $< $(B)/ptf.o $(B)/model.o -lmpfr -lgmp -lm -o $@
$(B)/posit_check: fam_check.c exact.h $(B)/positlib.o $(B)/posit_core.o $(B)/model.o
	gcc $(CFLAGS) -DFAM_POSIT $(POSIT_INC) $< $(B)/positlib.o $(B)/posit_core.o $(B)/model.o -lmpfr -lgmp -lm -o $@
$(B)/takum_check: fam_check.c exact.h $(B)/takumlib.o $(B)/takum_core.o $(B)/model.o
	gcc $(CFLAGS) -DFAM_TAKUM $(TAKUM_INC) $< $(B)/takumlib.o $(B)/takum_core.o $(B)/model.o -lmpfr -lgmp -lm -o $@

EMU_INC:=-I$(POSIT_SW)/ieee754 -I$(MODEL) -I$(CPPDIR) -I$(POSIT_SW) -I$(POSIT_SW)/pc -I$(PTF_SW)/pc -I$(TAKUM_SW)
FAM_EMU_H:=$(CPPDIR)/emu.h $(CPPDIR)/core.h $(POSIT_SW)/pc/posit_emu.h $(PTF_SW)/pc/ptfloat3_emu.h $(TAKUM_SW)/takum_emu.h
$(B)/emu_smoke: emu_smoke.cpp $(FAM_EMU_H) $(CPPDIR)/emu_any.h $(LIBS)
	g++ $(CXXFLAGS) $(EMU_INC) $< $(LIBS) -lm -o $@
$(B)/core_check: core_check.cpp $(FAM_EMU_H) $(LIBS)
	g++ $(CXXFLAGS) $(EMU_INC) $< $(LIBS) -lm -o $@
$(B)/speed: speed.cpp $(FAM_EMU_H) $(CPPDIR)/emu_any.h $(LIBS) $(B)/old_model.o
	g++ $(CXXFLAGS) $(EMU_INC) $< $(LIBS) $(B)/old_model.o -lm -o $@

ieee: $(B)/ieee_check
	{ for f in "16 5" "16 8"; do for i in $$(seq 0 15); do echo "old $$f $$((i*4096)) $$(((i+1)*4096))"; done; done; \
	  for s in 1 2 3 4; do echo "oldrnd 32 8 2000000 $$s"; done; echo "oldrnd 64 11 1000000 9"; \
	  echo "oldrnd 16 5 2000000 5"; echo "oldrnd 16 8 2000000 6"; } | \
	  $(NICE) xargs -P $(JOBS) -L 1 $(B)/ieee_check > $(R)/ieee_old_vs_new.raw 2>&1
	{ for f in "16 5" "16 8" "32 8" "64 11" "8 4" "8 5" "12 5"; do for g in 0 8; do echo "oldmac $$f 20000 3 $$g"; done; done; } | \
	  $(NICE) xargs -P $(JOBS) -L 1 $(B)/ieee_check >> $(R)/ieee_old_vs_new.raw 2>&1
	grep -h RESULT $(R)/ieee_old_vs_new.raw | sort > $(R)/ieee_old_vs_new.txt
	grep -h MISMATCH $(R)/ieee_old_vs_new.raw | head -50 >> $(R)/ieee_old_vs_new.txt
	for a in "ref 8 4 1" "ref 8 5 0" "ref 8 4 0" "oldref 8 4 1" "oldref 8 5 0"; do $(B)/ieee_check $$a; done > $(R)/ieee_fp8_vs_ref.txt
	awk '/^RESULT/{n++; ops+=$$(NF-3); m+=$$(NF-1)} END {print "IEEE old vs new: " n " runs, " ops " ops, " m " mismatches"}' $(R)/ieee_old_vs_new.txt
	grep "^ref\|^oldref" $(R)/ieee_fp8_vs_ref.txt

fam: $(B)/ptf_check $(B)/posit_check $(B)/takum_check
	{ for f in "8 0x102" "8 0x204"; do echo "$(B)/ptf_check ex $$f 0 256"; done; \
	  for f in "16 0x103" "16 0x202"; do for i in $$(seq 0 15); do echo "$(B)/ptf_check ex $$f $$((i*4096)) $$(((i+1)*4096))"; done; done; \
	  for f in "32 0x104" "32 0x206"; do for s in 1 2 3 4; do echo "$(B)/ptf_check rnd $$f 2500000 $$s"; done; done; \
	  for f in "8 0x102" "8 0x204" "16 0x103" "16 0x202" "32 0x104" "32 0x206"; do echo "$(B)/ptf_check fma $$f 1000000 7"; done; \
	  echo "$(B)/posit_check ex 8 2 0 256"; \
	  for i in $$(seq 0 15); do echo "$(B)/posit_check ex 16 2 $$((i*4096)) $$(((i+1)*4096))"; done; \
	  for s in 1 2 3 4; do echo "$(B)/posit_check rnd 32 2 2500000 $$s"; done; \
	  for d in 8 16 32; do echo "$(B)/posit_check fma $$d 2 1000000 7"; done; \
	  echo "$(B)/takum_check ex 8 0 0 256"; \
	  for i in $$(seq 0 31); do echo "$(B)/takum_check ex 16 0 $$((i*2048)) $$(((i+1)*2048))"; done; \
	  for s in $$(seq 1 20); do echo "$(B)/takum_check rnd 32 0 500000 $$s"; done; \
	  for d in 8 16 32; do echo "$(B)/takum_check fma $$d 0 1000000 7"; done; } | \
	  $(NICE) xargs -P $(JOBS) -I{} sh -c "{}" > $(R)/fam_raw_vs_lib.raw 2>&1
	grep -h RESULT $(R)/fam_raw_vs_lib.raw | sort -k2,4 > $(R)/fam_raw_vs_lib.txt
	grep -h MISMATCH $(R)/fam_raw_vs_lib.raw | sort | uniq | head -200 >> $(R)/fam_raw_vs_lib.txt
	grep -h ^RESULT $(R)/fam_raw_vs_lib.raw | sed 's/[(),:]/ /g' | awk '{fam=($$4 ~ /^m=/)?"ptf "$$4:($$4=="p=2"?"posit":"takum"); \
	  k=fam" "$$2" "$$3; ops[k]+=$$6; mm[k]+=$$7; for(i=8;i<=NF;i++){if($$i=="exact"){ex[k]+=$$(i+1)} if($$i=="double"){db[k]+=$$(i+1)} \
	  if($$i=="lib"){lb[k]+=$$(i+1)}}} END{for(k in ops) printf "%-22s %13d ops  %d mismatches vs lib  sqrt/fma vs exact %d  sqrt vs double %d  fma vs lib %d\n",k,ops[k],mm[k],ex[k],db[k],lb[k]}' | \
	  sort > $(R)/fam_summary.txt
	cat $(R)/fam_summary.txt

core: $(B)/core_check
	{ for f in posit8.0 posit8 takum8 ptf8.2f ptf8.a8 ptf8.t3; do echo "$$f 0 0 7"; done; \
	  for f in posit16 posit16.1 takum16 ptf16.3f ptf16.a16 ptf16.r2; do for i in $$(seq 0 15); do \
	    echo "$$f 0 1000000 7 $$((i*4096)) $$(((i+1)*4096))"; done; done; \
	  for f in posit32 takum32 ptf32.4f ptf32.a32b ptf32.r3; do echo "$$f 10000000 1000000 7"; done; \
	  echo "posit64 1000000 1000000 7"; } | \
	  $(NICE) xargs -P $(JOBS) -L 1 $(B)/core_check > $(R)/core_vs_raw.raw 2>&1
	grep -v MISMATCH $(R)/core_vs_raw.raw | sort -V > $(R)/core_vs_raw.txt
	grep -h MISMATCH $(R)/core_vs_raw.raw | head -50 >> $(R)/core_vs_raw.txt
	awk '/results/{n+=$$(NF-3); m+=$$(NF-1)} END {print "core vs raw path: " n " results, " m " mismatches"}' $(R)/core_vs_raw.txt | tee -a $(R)/core_vs_raw.txt

# the class programs: Ptfloat3 (PTF_REF_REV's sources, the previous Float model) and emu
class: $(B)/old_model.o $(B)/model.o $(B)/ptf.o
	mkdir -p $(B)/ref/pc $(B)/ref/ieee754
	for f in pc/iob_ptfloat3.c pc/ptfloat3.h pc/ptfloat3.cpp iob_ptfloat3.h ieee754/ieee754.c ieee754/ieee754.h; do \
	  git -C $(PTF_DIR) show $(PTF_REF_REV):software/$$f > $(B)/ref/$$f; done
	gcc -std=c11 -D_GNU_SOURCE -O2 -c $(B)/old/ieee754_model.c -I$(B)/old -o $(B)/ref/old_model.o
	@OREF="-I$(B)/old -I$(B)/ref -I$(B)/ref/ieee754 -I$(B)/ref/pc"; NEW="-I$(MODEL) -I$(CPPDIR) -I$(PTF_SW)/pc"; \
	{ for f in "8 0x102" "8 0x204" "16 0x103" "16 0x202" "32 0x104" "32 0x206"; do \
	  set -- $$f; D="-DDATA_W=$$1 -DPTF_M=$$2"; t=$(B)/ref/$${1}_$$2; \
	  g++ -O2 -w $$D $$OREF -c $(B)/ref/pc/iob_ptfloat3.c -o $$t.lib.o; \
	  g++ -O2 -w $$D $$OREF -c $(B)/ref/pc/ptfloat3.cpp -o $$t.cls.o; \
	  g++ -O2 -w $$D $$OREF -c $(B)/ref/ieee754/ieee754.c -o $$t.ieee.o; \
	  g++ -O2 -w -DUSE_REF $$D $$OREF class_prog.cpp $$t.lib.o $$t.cls.o $$t.ieee.o $(B)/ref/old_model.o -lm -o $$t.ref; \
	  g++ $(CXXFLAGS) $$D $$NEW class_prog.cpp $(B)/ptf.o $(B)/model.o -lm -o $$t.emu; \
	  g++ $(CXXFLAGS) -DEMU_RG=0 $$D $$NEW class_prog.cpp $(B)/ptf.o $(B)/model.o -lm -o $$t.emu0; \
	  $$t.ref > $$t.ref.txt; $$t.emu > $$t.emu.txt; $$t.emu0 > $$t.emu0.txt; \
	  n=$$(tail -n +2 $$t.ref.txt | wc -l); n0=$$(tail -n +2 $$t.ref.txt | awk '$$2==0' | wc -l); \
	  dk() { paste -d' ' <(tail -n +2 $$t.ref.txt) <(tail -n +2 $$1) | awk -v k=$$2 '($$2==k || k<0) && $$3!=$$6' | wc -l; }; \
	  echo "PT-Float<$$1,$$2>: $$n results ($$n0 kind 0); Ptfloat3 vs emu::Num<emu::Ptf> with RG 0: $$(dk $$t.emu0.txt 0) of kind 0 differ, $$(dk $$t.emu0.txt 1) of kind 1 (after x -= y); with RG 8 (default): $$(dk $$t.emu.txt -1) differ"; \
	  if [ $$1 = 16 ] && [ $$2 = 0x103 ]; then \
	    g++ -O2 -w -DUSE_REF $$D $$OREF class_hazard.cpp $$t.lib.o $$t.cls.o $$t.ieee.o $(B)/ref/old_model.o -lm -o $$t.hz_ref; \
	    g++ $(CXXFLAGS) $$D $$NEW class_hazard.cpp $(B)/ptf.o $(B)/model.o -lm -o $$t.hz_emu; \
	    { echo "class_hazard Ptfloat3: $$($$t.hz_ref)"; echo "class_hazard emu: $$($$t.hz_emu)"; } > $(R)/class_hazard.txt; fi; \
	done; } | tee $(R)/class_vs_ptfloat3.txt

speed: $(B)/speed
	$(B)/speed | tee $(R)/speed.txt

smoke: $(B)/emu_smoke
	$(B)/emu_smoke | tee $(R)/emu_smoke.txt

clean:
	rm -rf $(B)

.PHONY: ieee fam core class speed smoke clean
SHELL:=/bin/bash
