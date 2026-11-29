# ThreadX on QEMU mps2-an385 (Cortex-M3) with the Ghazni Scope recorder.
#   make            build/demo.elf (clang + ld.lld, no libc)
#   make run        $(SCOPE) --exec "qemu-system-arm ... -serial stdio"
#   make snapshot   build-snap/demo.elf: flight recorder (no stream), crashes after 1.5 s
#   make run-snapshot  run it, then read its last events through QEMU's GDB server (post-mortem)
TX      := ../../third_party/threadx
PORT    := $(TX)/ports/cortex_m3/gnu
# the viewer: this checkout's copy; SCOPE=ghazni-scope to use the installed one
SCOPE   ?= PYTHONPATH=../.. python3 -m ghazni_scope
R       := ../../targets/threadx
LIBC    := ../freertos-mps2
CC      := clang
CFLAGS  ?= -O2 -g
# the recorder's two ThreadX features, for the C and the port's assembly alike
TXDEFS  := -DTX_INCLUDE_USER_DEFINE_FILE -DTX_ENABLE_EVENT_TRACE -DTX_ENABLE_EXECUTION_CHANGE_NOTIFY
override CFLAGS += --target=thumbv7m-none-eabi -mcpu=cortex-m3 -mthumb -ffreestanding -fno-builtin \
           -nostdlib -Wall -Wno-unused-parameter $(TXDEFS) -I. -I$(LIBC)/libc -I$(R) -I../../include \
           -I$(TX)/common/inc -I$(PORT)/inc
TXSRC   := $(wildcard $(TX)/common/src/*.c) $(wildcard $(PORT)/src/*.S)
SRCS    := startup.c main.c port.c $(LIBC)/libc.c $(R)/scope_threadx.c $(TXSRC)
HDRS    := tx_user.h $(R)/scope_threadx.h $(R)/scope_port.h ../../include/scope_encode.h ../../include/scope_proto.h
QEMU    := qemu-system-arm -M mps2-an385 -display none -monitor none -serial stdio -kernel build/demo.elf
GDB_PORT ?= 3333

build/demo.elf: $(SRCS) $(HDRS) mps2.ld
	@mkdir -p build
	@echo "  CC build/demo.elf"; $(CC) $(CFLAGS) $(SRCS) -fuse-ld=lld -Wl,-T,mps2.ld -Wl,--gc-sections -o $@

# flight recorder: no tracer thread, no stream; the ring keeps the newest
# events (8192 here) for a debugger. A thread crashes the board after 1.5 s.
build-snap/demo.elf: $(SRCS) $(HDRS) mps2.ld
	@mkdir -p build-snap
	@echo "  CC build-snap/demo.elf"; $(CC) $(CFLAGS) -DSCOPE_SNAPSHOT=1 -DSCOPE_RING_EVENTS=8192 -DDEMO_CRASH_MS=1500 $(SRCS) \
	    -fuse-ld=lld -Wl,-T,mps2.ld -Wl,--gc-sections -o $@
snapshot: build-snap/demo.elf

run-snapshot: build-snap/demo.elf
	qemu-system-arm -M mps2-an385 -display none -monitor none -serial null \
	    -gdb tcp:127.0.0.1:$(GDB_PORT) -kernel build-snap/demo.elf & \
	sleep 3; $(SCOPE) --snapshot-gdb 127.0.0.1:$(GDB_PORT) --elf build-snap/demo.elf; kill %1

run: build/demo.elf
	$(SCOPE) --exec "$(QEMU)"

clean:
	rm -rf build build-snap
.PHONY: run snapshot run-snapshot clean
