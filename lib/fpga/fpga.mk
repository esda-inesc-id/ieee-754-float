# NAME: the top module; PARAMS: its parameters, as name=value pairs. A project that uses
# Float's cores (e.g. posit) sets NAME, VSRC, INCLUDE and the FPGA_* variables, and includes
# this file without Float's config.mk; the sources are relative to the fpga directory
NAME?=$(CORE)
PARAMS?=
ifeq ($(VSRC),)
include $(FPU_DIR)/lib/config.mk
endif

FPGA_OBJ?=$(FPGA_FAMILY)/$(NAME).edif
CONSTRAINTS:=$(wildcard *.xdc)

FPGA_VSRC=$(addprefix ../, $(VSRC) )
FPGA_VHDR=$(addprefix ../, $(VHDR) )
FPGA_INCLUDE=$(addprefix ../, $(INCLUDE) )

run: $(FPGA_OBJ)

$(FPGA_OBJ): $(CONSTRAINTS) $(VSRC) $(VHDR)
	mkdir -p $(FPGA_FAMILY)
	cd $(FPGA_FAMILY); $(abspath $(FPU_DIR)/lib/fpga/build.sh) "$(NAME)" "$(FPGA_PART)" "$(FPGA_VSRC)" "$(FPGA_INCLUDE)" "$(DEFINE)" "$(PARAMS)"

clean:
	 rm -rf $(FPGA_FAMILY) *.v *.vh

.PHONY: run clean
