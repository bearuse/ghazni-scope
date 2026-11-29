# The FreeRTOS demo on ESP32 / ESP32-C3 (ESP-IDF) with Ghazni Scope.
#   make                     build-esp32/flash.bin (ESP-IDF if installed, else the espressif/idf Docker image)
#   make CHIP=esp32c3        the same for ESP32-C3 (RISC-V, one CPU): build-esp32c3/flash.bin
#   make run [CHIP=...]      in Espressif's QEMU, live view at http://localhost:8800
#   make flash [CHIP=...]    to a real board: idf.py flash, then: ghazni-scope --serial /dev/ttyUSB0 --baud 921600
CHIP      ?= esp32
IDF_IMAGE ?= espressif/idf:v5.3.2
SCOPE     ?= PYTHONPATH=../.. python3 -m ghazni_scope
ROOT      := $(abspath ../..)
B         := build-$(CHIP)
# one build folder and one sdkconfig per chip (sdkconfig.defaults, then sdkconfig.defaults.$(CHIP))
IDFPY     := idf.py -B $(B) -D SDKCONFIG=$(B)/sdkconfig
ifeq ($(shell command -v idf.py),)
IDF = docker run --rm -i -v $(ROOT):/project -w /project/examples/esp-idf -e HOME=/tmp $(IDF_IMAGE)
else
IDF =
endif

$(B)/flash.bin: main/main.c ../common/demo.c ../../targets/freertos/scope_freertos.c ../../targets/freertos/scope_freertos.h \
                ../../targets/esp-idf/ghazni_scope/scope_port_esp.c ../../targets/esp-idf/ghazni_scope/CMakeLists.txt \
                $(wildcard sdkconfig.defaults*)
	@for d in $(wildcard sdkconfig.defaults*); do [ $(B)/sdkconfig -ot $$d ] && rm -f $(B)/sdkconfig; done; true   # new defaults: a new sdkconfig
	$(IDF) bash -c '$(IDFPY) set-target $(CHIP) >/dev/null && $(IDFPY) build && \
	    cd $(B) && esptool.py --chip $(CHIP) merge_bin --fill-flash-size 4MB -o flash.bin @flash_args'

run: $(B)/flash.bin
	$(SCOPE) --exec "$(if $(IDF),$(subst -i ,-i --entrypoint bash ,$(IDF)) qemu.sh $(CHIP),./qemu.sh $(CHIP))"

flash: $(B)/flash.bin
	$(IDF) $(IDFPY) flash

clean:
	rm -rf build-esp32 build-esp32c3 build sdkconfig sdkconfig.old
.PHONY: run flash clean
