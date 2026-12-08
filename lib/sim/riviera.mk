# Aldec Riviera-PRO, the fastest simulator (remote: see lib/config.mk)
incdir:=+incdir+
defmacro:=+define+

include $(FPU_DIR)/lib/sim/simulation.mk

run: comp
	vsim -c -do "run -all; quit -force" $(TB_TOP)

comp: $(VSRC) $(VHDR)
	@[ -d work ] || vlib work > /dev/null
	vlog -sv2k12 -quiet $(INCLUDE) $(DEFINE) $(VSRC)

clean:
	@rm -rf *~ *.vcd work library.cfg dataset.asdb *.log compile

.PHONY: run comp clean
