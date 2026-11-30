/* Cortex-M3 start-up for QEMU mps2-an385 under RT-Thread: vector table,
 * .data / .bss, then RT-Thread's entry(); the board (rt_hw_board_init:
 * SysTick at 1 kHz, the heap) and the SysTick handler.
 * MIT License - see LICENSE. */
#include <stdarg.h>
#include <stdint.h>
#include <rtthread.h>
#include <rthw.h>

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack, _heap_end;
extern int entry(void);
extern void PendSV_Handler(void), HardFault_Handler(void);
void timer0_isr(void);
void scope_mps2_tick(void);

#define REG(a)          (*(volatile uint32_t *)(a))
#define CPU_HZ          25000000u

void Reset_Handler(void)
{
    uint32_t *s = &_sidata, *d = &_sdata;
    while (d < &_edata)
        *d++ = *s++;
    for (d = &_sbss; d < &_ebss; d++)
        *d = 0;
    entry();                            /* RT-Thread: rtthread_startup(), never returns */
    for (;;) {}
}

static void fault(void)
{
    __asm__ volatile("cpsid i");
    for (;;) {}
}

/* RT-Thread's tick. The wrap of the timestamp's clock first (the hardware
   has cleared SysTick's pending bit already), then the interrupt as RT-Thread
   wants it (its hooks: the recorder's ISR events) */
void SysTick_Handler(void)
{
    scope_mps2_tick();
    rt_interrupt_enter();
    rt_tick_increase();
    rt_interrupt_leave();
}

/* called by rtthread_startup, interrupts off */
void rt_hw_board_init(void)
{
    REG(0xE000E010u) = 0;                               /* SysTick: off */
    REG(0xE000E018u) = 0;
    REG(0xE000E014u) = CPU_HZ / RT_TICK_PER_SECOND - 1;
    REG(0xE000E010u) = 7;                               /* CPU clock, interrupt, on */
    REG(0xE000ED20u) = 0x40FF0000u;                     /* SysTick 0x40, PendSV lowest */
#ifdef RT_USING_HEAP
    rt_system_heap_init((void *)&_ebss, (void *)&_heap_end);
#endif
#ifdef RT_USING_COMPONENTS_INIT
    rt_components_board_init();
#endif
}

__attribute__((section(".vectors"), used))
static void (*const vectors[16 + 32])(void) = {
    (void (*)(void))&_estack, Reset_Handler, fault, HardFault_Handler, fault, fault, fault, 0, 0, 0, 0,
    fault, fault, 0, PendSV_Handler, SysTick_Handler,
    [16 + 8] = timer0_isr,             /* TIMER0 */
};

/* RT-Thread's rt_sscanf: its scanner needs a C library's number parsing
   (strtod, ...), which this demo does not have; nothing here scans */
int rt_vsscanf(const char *buffer, const char *format, va_list ap)
{
    (void)buffer; (void)format; (void)ap;
    return 0;
}
