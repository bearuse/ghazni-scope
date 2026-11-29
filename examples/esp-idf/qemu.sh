#!/bin/bash
# The demo in Espressif's QEMU, the UART on stdout: the stream for
# ghazni-scope --exec. Runs where ESP-IDF's tools are (after export.sh, or in
# the espressif/idf Docker image; see Makefile).
#   ./qemu.sh [esp32|esp32c3]      (default esp32: two CPUs; esp32c3: RISC-V, one CPU)
cd "$(dirname "$0")"
CHIP=${1:-esp32}
case $CHIP in
    esp32)   ARCH=xtensa ;;
    esp32c3) ARCH=riscv32 ;;
    *) echo "unknown chip $CHIP (esp32 or esp32c3)" >&2; exit 1 ;;
esac
Q=$(command -v qemu-system-$ARCH || ls -d /opt/esp/tools/qemu-$ARCH/*/qemu/bin/qemu-system-$ARCH 2>/dev/null | head -1)
[ -x "$Q" ] || { echo "qemu-system-$ARCH not found: python \$IDF_PATH/tools/idf_tools.py install qemu-$ARCH" >&2; exit 1; }
EXTRA=()
# the C3 model keeps time by counting instructions (-icount; it misbehaves
# without). sleep=off: when the guest is idle its clock jumps to the next
# timer instead of waiting for the host's, so the guest's timing is the same
# on a fast or a slow host (with sleep=on it depended on the host's speed)
[ $CHIP = esp32c3 ] && EXTRA=(-icount shift=3,sleep=off)
exec "$Q" -M $CHIP -m 4M -display none -monitor none -serial file:/dev/stdout "${EXTRA[@]}" \
    -drive file=build-$CHIP/flash.bin,if=mtd,format=raw -nic none
