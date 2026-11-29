# The Ghazni Scope demo on Zephyr (docs/ZEPHYR.md). Needs a Zephyr tree
# (ZEPHYR_BASE) and its Python packages.
#   make                          native_sim/native/64: Zephyr as a Linux program (the host's gcc)
#   make run                      the live view at http://localhost:8800 (10 s of Zephyr's time)
#   make BOARD=qemu_cortex_m3     Cortex-M3 in QEMU: the Zephyr SDK's ARM toolchain
#                                 (ZEPHYR_SDK_INSTALL_DIR) and the cmsis module (ZMODS=/path/to/cmsis)
#   make BOARD=qemu_cortex_m3 run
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
SRC     := CMakeLists.txt prj.conf $(wildcard boards/*) src/main.c ../../targets/zephyr/scope_zephyr.c \
           ../../targets/zephyr/include/tracing_user.h ../../targets/zephyr/Kconfig ../../include/scope_proto.h
OUT     := $(B)/zephyr/$(if $(NATIVE),zephyr.exe,zephyr.elf)
QEMU_M3 := qemu-system-arm -cpu cortex-m3 -machine lm3s6965evb -display none -monitor none -serial stdio

$(OUT): $(SRC)
	@test -n "$(ZEPHYR_BASE)" || { echo "set ZEPHYR_BASE to a Zephyr tree (docs/ZEPHYR.md)"; exit 1; }
	cmake -S . -B $(B) -G Ninja -DBOARD=$(BOARD) $(MODULES) -Wno-dev >/dev/null
	ninja -C $(B) >/dev/null

run: $(OUT)
	$(SCOPE) --exec "$(if $(NATIVE),$(OUT) --stop_at=10,$(QEMU_M3) -kernel $(OUT))"

clean:
	rm -rf build-*
.PHONY: run clean
