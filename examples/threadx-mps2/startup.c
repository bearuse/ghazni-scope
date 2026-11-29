/* Cortex-M3 start-up for QEMU mps2-an385 under ThreadX: vector table,
 * .data / .bss, main; ThreadX's low-level initialisation (SysTick at
 * 1 kHz, the exception priorities, the first free RAM). */
#include <stdint.h>
#include "tx_api.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);
extern void __tx_PendSVHandler(void);
extern void _tx_timer_interrupt(void);
extern void _tx_execution_isr_enter(void), _tx_execution_isr_exit(void);
extern VOID *_tx_initialize_unused_memory;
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
    main();
    for (;;) {}
}

static void fault(void)
{
    __asm__ volatile("cpsid i");
    for (;;) {}
}

/* ThreadX's tick. With TX_ENABLE_EXECUTION_CHANGE_NOTIFY an interrupt says
   where it starts and ends (the recorder's ISR events). The timestamp counts
   SysTick's wraps: this one first (the hardware has cleared its pending
   bit already, so scope_port_time cannot tell otherwise) */
void SysTick_Handler(void)
{
    scope_mps2_tick();
    _tx_execution_isr_enter();
    _tx_timer_interrupt();
    _tx_execution_isr_exit();
}

/* called by tx_kernel_enter, interrupts off */
void _tx_initialize_low_level(void)
{
    __asm__ volatile("cpsid i");
    _tx_initialize_unused_memory = (VOID *)&_ebss;
    REG(0xE000E010u) = 0;                               /* SysTick: off */
    REG(0xE000E018u) = 0;
    REG(0xE000E014u) = CPU_HZ / TX_TIMER_TICKS_PER_SECOND - 1;
    REG(0xE000E010u) = 7;                               /* CPU clock, interrupt, on */
    REG(0xE000ED1Cu) = 0xFF000000u;                     /* SVCall: lowest */
    REG(0xE000ED20u) = 0x40FF0000u;                     /* SysTick 0x40, PendSV lowest */
}

__attribute__((section(".vectors"), used))
static void (*const vectors[16 + 32])(void) = {
    (void (*)(void))&_estack, Reset_Handler, fault, fault, fault, fault, fault, 0, 0, 0, 0,
    fault, fault, 0, __tx_PendSVHandler, SysTick_Handler,
    [16 + 8] = timer0_isr,             /* TIMER0 */
};
