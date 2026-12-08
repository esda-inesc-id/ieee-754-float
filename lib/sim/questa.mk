# Siemens Questa (remote: see lib/config.mk)
incdir:=+incdir+
defmacro:=+define+

include $(FPU_DIR)/lib/sim/simulation.mk

run: comp
	vsim -c -quiet -do "run -all; quit -f" work.$(TB_TOP)

comp: $(VSRC) $(VHDR)
	@[ -d work ] || vlib work > /dev/null
	vlog -sv -quiet $(INCLUDE) $(DEFINE) $(VSRC)

clean:
	@rm -rf *~ *.vcd work transcript modelsim.ini *.wlf

.PHONY: run comp clean
