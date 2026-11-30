/* QEMU mps2-an385: 4 MiB code memory at 0, 4 MiB SRAM at 0x20000000.
   RT-Thread's automatic initialisation (INIT_*_EXPORT) keeps a table in
   sections .rti_fn.<level>, sorted by name */
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 4M
}
ENTRY(Reset_Handler)
SECTIONS
{
    .text : {
        KEEP(*(.vectors))
        *(.text*) *(.rodata*)
        . = ALIGN(4);
        KEEP(*(SORT(.rti_fn*)))
        . = ALIGN(4);
    } > FLASH
    .ARM.exidx : { *(.ARM.exidx*) } > FLASH
    _sidata = LOADADDR(.data);
    .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
    .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(8); _ebss = .; } > RAM
    _estack = ORIGIN(RAM) + LENGTH(RAM);
    _heap_end = _estack - 0x2000;       /* the heap: from _ebss to 8 KiB below the stack top */
}
