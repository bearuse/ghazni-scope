# The Ghazni Scope demo on Zephyr (docs/ZEPHYR.md). Needs a Zephyr tree
# (ZEPHYR_BASE) and its Python packages; for native_sim only the host's gcc.
#   make            build/zephyr/zephyr.exe (native_sim/native/64: Zephyr as a Linux program)
#   make run        the live view at http://localhost:8800 (10 s of Zephyr's time)
#   make BOARD=...  another board (the stream on its console UART; its toolchain needed)
BOARD   ?= native_sim/native/64
SCOPE   ?= PYTHONPATH=../.. python3 -m ghazni_scope
export ZEPHYR_TOOLCHAIN_VARIANT ?= $(if $(findstring native_sim,$(BOARD)),host,zephyr)
# Zephyr reads modules from a west workspace; a tree without one needs them
# named (ZEPHYR_MODULES; in a workspace that would replace west's list)
MODULES := $(if $(shell cd "$(ZEPHYR_BASE)" 2>/dev/null && west topdir 2>/dev/null),,-DZEPHYR_MODULES=$(abspath ../../targets/zephyr))
SRC     := CMakeLists.txt prj.conf $(wildcard boards/*) src/main.c ../../targets/zephyr/scope_zephyr.c \
           ../../targets/zephyr/include/tracing_user.h ../../targets/zephyr/Kconfig ../../include/scope_proto.h

build/zephyr/zephyr.exe build/zephyr/zephyr.elf: $(SRC)
	@test -n "$(ZEPHYR_BASE)" || { echo "set ZEPHYR_BASE to a Zephyr tree (docs/ZEPHYR.md)"; exit 1; }
	cmake -S . -B build -G Ninja -DBOARD=$(BOARD) $(MODULES) -Wno-dev >/dev/null
	ninja -C build >/dev/null

run: build/zephyr/zephyr.exe
	$(SCOPE) --exec "build/zephyr/zephyr.exe --stop_at=10"

clean:
	rm -rf build
.PHONY: run clean
