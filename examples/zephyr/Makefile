# The Ghazni Scope demo on Zephyr (docs/ZEPHYR.md). Needs a Zephyr tree
# (ZEPHYR_BASE) and its Python packages.
#   make                          native_sim/native/64: Zephyr as a Linux program (the host's gcc)
#   make run                      the live view at http://localhost:8800 (10 s of Zephyr's time)
#   make BOARD=qemu_cortex_m3     Cortex-M3 in QEMU: the Zephyr SDK's ARM toolchain
#                                 (ZEPHYR_SDK_INSTALL_DIR) and the cmsis module (ZMODS=/path/to/cmsis)
#   make BOARD=qemu_cortex_m3 run
#   make BOARD=qemu_x86_64        two CPUs (SMP) in QEMU: the SDK's x86_64 toolchain, qemu-system-x86_64
#   make BOARD=qemu_x86_64 run
# Each board builds in its own folder: build-<board>/
BOARD   ?= native_sim/native/64
SCOPE   ?= PYTHONPATH=../.. python3 -m ghazni_scope
B       := build-$(subst /,_,$(BOARD))
NATIVE  := $(findstring native_sim,$(BOARD))
export ZEPHYR_TOOLCHAIN_VARIANT ?= $(if $(NATIVE),host,zephyr)
# Zephyr reads modules from a west workspace; a tree without one needs them
# named (ZEPHYR_MODULES; in a workspace that would replace west's list):
# ours, and any the board needs (ZMODS, e.g. cmsis for Cortex-M)
ZMODS   ?=
INWS    := $(shell cd "$(ZEPHYR_BASE)" 2>/dev/null && west topdir 2>/dev/null)
MODULES := $(if $(INWS),$(if $(ZMODS),-DZEPHYR_EXTRA_MODULES="$(subst $() ,;,$(ZMODS))"),\
             -DZEPHYR_MODULES="$(subst $() ,;,$(strip $(ZMODS) $(abspath ../../targets/zephyr)))")
X86     := $(findstring qemu_x86_64,$(BOARD))
SRC     := CMakeLists.txt prj.conf $(wildcard conf/*) src/main.c ../../targets/zephyr/scope_zephyr.c \
           ../../targets/zephyr/include/tracing_user.h ../../targets/zephyr/Kconfig ../../include/scope_proto.h
# qemu_x86_64 boots from two images QEMU loads (Zephyr's qemu_kernel_target makes them)
OUT     := $(B)/zephyr/$(if $(NATIVE),zephyr.exe,$(if $(X86),zephyr-qemu-main.elf,zephyr.elf))
QEMU_M3 := qemu-system-arm -cpu cortex-m3 -machine lm3s6965evb -display none -monitor none -serial stdio
QEMU_X86 := qemu-system-x86_64 -m 32 -cpu qemu64,+x2apic,mmx,mmxext,sse,sse2 -machine q35 -no-reboot \
           -nographic -monitor none -serial stdio -smp cpus=2 -kernel $(B)/zephyr/zephyr-qemu-locore.elf \
           -device loader,file=$(B)/zephyr/zephyr-qemu-main.elf

$(OUT): $(SRC)
	@test -n "$(ZEPHYR_BASE)" || { echo "set ZEPHYR_BASE to a Zephyr tree (docs/ZEPHYR.md)"; exit 1; }
	cmake -S . -B $(B) -G Ninja -DBOARD=$(BOARD) $(MODULES) -Wno-dev >/dev/null
	ninja -C $(B) $(if $(X86),qemu_kernel_target) >/dev/null

run: $(OUT)
	$(SCOPE) --exec "$(if $(NATIVE),$(OUT) --stop_at=10,$(if $(X86),$(QEMU_X86),$(QEMU_M3) -kernel $(OUT)))"

clean:
	rm -rf build-*
.PHONY: run clean
