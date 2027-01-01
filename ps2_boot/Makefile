# Needs ps2sdk and python3. Tested in the ghcr.io/ps2homebrew/ps2homebrew:main image.
PS2DEV ?= /usr/local/ps2dev
PS2SDK ?= $(PS2DEV)/ps2sdk
EE_PREFIX  ?= $(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-
IOP_PREFIX ?= $(PS2DEV)/iop/bin/mipsel-none-elf-
export PS2DEV PS2SDK

SRC = ../src/ps2
O   = obj

.PHONY: all clean

all: $(SRC)/opengate_boot_irx.inc $(SRC)/opengate_builtin_data.inc opengate_mc_boot_irx.inc opengate_mc_stage2.inc

$(O):
	mkdir -p $@

# stage1.S and ee_handoff.S contain absolute addresses (%lo, la), so they have to be linked:
# objcopy straight from the .o leaves offsets from zero in them.
$(O)/ee_handoff.bin: boot_irx/src/ee_handoff.S | $(O)
	$(EE_PREFIX)as -march=r5900 -mabi=eabi -EL -G0 $< -o $(O)/ee_handoff.o
	$(EE_PREFIX)ld -m elf32lr5900 -EL -Ttext 0x01EF0000 -e _start $(O)/ee_handoff.o -o $(O)/ee_handoff.elf
	$(EE_PREFIX)objcopy -O binary -j .text $(O)/ee_handoff.elf $@

boot_irx/src/ee_handoff_words.inc: $(O)/ee_handoff.bin gen_inc.py
	python3 gen_inc.py words $< $@ boot_irx/src/ee_handoff_size.h

$(O)/boot.irx $(O)/boot_mc.irx: boot_irx/src/ee_handoff_words.inc $(wildcard boot_irx/src/*.[chS]) boot_irx/Makefile
	$(MAKE) -C boot_irx clean
	$(MAKE) -C boot_irx boot.irx $(if $(findstring _mc,$@),NO_MMCE=1)
	mv boot_irx/boot.irx $@
	$(MAKE) -C boot_irx clean

$(O)/stage1.bin: stage1.S | $(O)
	$(IOP_PREFIX)as -march=r3000 -EL -G0 $< -o $(O)/stage1.o
	$(IOP_PREFIX)ld -EL -Ttext 0x00008FE0 -e _start $(O)/stage1.o -o $(O)/stage1.elf
	$(IOP_PREFIX)objcopy -O binary -j .text $(O)/stage1.elf $@
	python3 gen_inc.py hazards $@

# stage2 runs at an address from AllocSysMemory: relative branches only, no relocations allowed.
$(O)/stage2.bin: $(O)/boot.irx
$(O)/stage2_mc.bin: $(O)/boot_mc.irx
$(O)/stage2.bin $(O)/stage2_mc.bin: stage2_trampoline.S $(O)/ee_handoff.bin gen_inc.py
	$(IOP_PREFIX)as -march=r3000 -EL -G0 $$(python3 gen_inc.py defs $(filter %.irx,$^) $(O)/ee_handoff.bin) $< -o $(@:.bin=.o)
	test -z "$$($(IOP_PREFIX)objdump -r $(@:.bin=.o) | grep R_MIPS)"
	$(IOP_PREFIX)objcopy -O binary -j .text $(@:.bin=.o) $@
	python3 gen_inc.py hazards $@

$(SRC)/opengate_boot_irx.inc: $(O)/boot.irx
	python3 gen_boot_irx_inc.py $< $@

$(SRC)/opengate_builtin_data.inc: gen_builtin_data.py $(O)/stage1.bin $(O)/stage2.bin sysclib_restore.bin $(SRC)/opengate_boot_irx.inc
	python3 gen_builtin_data.py $@

opengate_mc_boot_irx.inc: $(O)/boot_mc.irx
	python3 gen_inc.py array $< $@ og_mc_boot_irx

opengate_mc_stage2.inc: $(O)/stage2_mc.bin
	python3 gen_inc.py array $< $@ og_mc_stage2

clean:
	$(MAKE) -C boot_irx clean
	rm -rf $(O)
