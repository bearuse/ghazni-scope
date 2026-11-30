# RT-Thread on QEMU mps2-an385 (Cortex-M3) with the Ghazni Scope recorder.
#   ../../tools/get-rtthread.sh   RT-Thread's kernel into third_party/rt-thread (once)
#   make            build/demo.elf (clang + ld.lld, no libc)
#   make run        $(SCOPE) --exec "qemu-system-arm ... -serial stdio"
#   make snapshot   build-snap/demo.elf: flight recorder (no stream), stops after 1.5 s
#   make run-snapshot  run it, then read its last events through QEMU's GDB server
RTT     ?= ../../third_party/rt-thread
SCOPE   ?= PYTHONPATH=../.. python3 -m ghazni_scope
R       := ../../targets/rtthread
CC      := clang
CFLAGS  ?= -O2 -g
override CFLAGS += --target=thumbv7m-none-eabi -mcpu=cortex-m3 -mthumb -ffreestanding -fno-builtin \
           -nostdlib -Wall -Wno-unused-parameter -I. -Ilibc -I../freertos-mps2/libc -I$(R) -I../../include \
           -I$(RTT)/include
# the kernel's own files (one CPU, no signals or other allocators)
KSRC    := $(filter-out %/scheduler_mp.c %/cpu_mp.c %/signal.c %/slab.c %/memheap.c, $(wildcard $(RTT)/src/*.c)) \
           $(RTT)/src/klibc/kerrno.c $(RTT)/src/klibc/kstdio.c $(RTT)/src/klibc/kstring.c \
           $(RTT)/src/klibc/rt_vsnprintf_tiny.c \
           $(RTT)/libcpu/arm/cortex-m3/cpuport.c $(RTT)/libcpu/arm/cortex-m3/context_gcc.S
SRCS    := startup.c main.c port.c ../freertos-mps2/libc.c $(R)/scope_rtthread.c
HDRS    := rtconfig.h $(R)/scope_rtthread.h $(R)/scope_port.h ../../include/scope_encode.h ../../include/scope_proto.h
QEMU    := qemu-system-arm -M mps2-an385 -display none -monitor none -serial stdio -kernel build/demo.elf
GDB_PORT ?= 3333

check:
	@test -f $(RTT)/include/rtthread.h || { echo "RT-Thread not found in $(RTT): run tools/get-rtthread.sh"; exit 1; }

build/demo.elf: $(SRCS) $(HDRS) mps2.ld | check
	@mkdir -p build
	@echo "  CC build/demo.elf"; $(CC) $(CFLAGS) $(SRCS) -D__RT_KERNEL_SOURCE__ $(KSRC) \
	    -fuse-ld=lld -Wl,-T,mps2.ld -Wl,--gc-sections -o $@

build-snap/demo.elf: $(SRCS) $(HDRS) mps2.ld | check
	@mkdir -p build-snap
	@echo "  CC build-snap/demo.elf"; $(CC) $(CFLAGS) -DSCOPE_SNAPSHOT=1 -DSCOPE_RING_EVENTS=8192 -DDEMO_CRASH_MS=1500 \
	    $(SRCS) -D__RT_KERNEL_SOURCE__ $(KSRC) -fuse-ld=lld -Wl,-T,mps2.ld -Wl,--gc-sections -o $@
snapshot: build-snap/demo.elf

run-snapshot: build-snap/demo.elf
	qemu-system-arm -M mps2-an385 -display none -monitor none -serial null \
	    -gdb tcp:127.0.0.1:$(GDB_PORT) -kernel build-snap/demo.elf & \
	sleep 3; $(SCOPE) --snapshot-gdb 127.0.0.1:$(GDB_PORT) --elf build-snap/demo.elf; kill %1

run: build/demo.elf
	$(SCOPE) --exec "$(QEMU)"

clean:
	rm -rf build build-snap
.DEFAULT_GOAL := build/demo.elf
.PHONY: check run snapshot run-snapshot clean
