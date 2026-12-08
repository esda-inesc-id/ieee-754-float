# Synopsys VCS (remote: see lib/config.mk)
incdir:=+incdir+
defmacro:=+define+

include $(FPU_DIR)/lib/sim/simulation.mk

run: simv
	./simv -q

simv: $(VSRC) $(VHDR)
	vcs -full64 -sverilog -q -timescale=1ns/1ps -top $(TB_TOP) $(INCLUDE) $(DEFINE) $(VSRC) -o simv

clean:
	@rm -rf *~ *.vcd simv simv.daidir csrc ucli.key vc_hdrs.h *.log

.PHONY: run clean
