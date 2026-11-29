/* Ghazni Scope recorder for Eclipse ThreadX (docs/THREADX.md).
 *
 * Include this file at the END of your tx_user.h (ThreadX reads tx_user.h
 * when TX_INCLUDE_USER_DEFINE_FILE is defined). Two ThreadX features feed
 * the recorder, and nothing in ThreadX itself has to change:
 *
 *   TX_ENABLE_EXECUTION_CHANGE_NOTIFY   the port calls _tx_execution_thread_enter /
 *                                       _exit around every context switch and
 *                                       _tx_execution_isr_enter / _exit around
 *                                       interrupts: the switches and the ISRs
 *   TX_ENABLE_EVENT_TRACE               ThreadX's in-line trace points
 *                                       (TX_TRACE_IN_LINE_INSERT, redefined
 *                                       below): wake-ups, semaphores, mutexes,
 *                                       queues, event flags, the byte pool,
 *                                       priorities
 *
 * Both must be defined for the whole build, the port's assembly files too
 * (they do not read tx_user.h): pass them on the compiler's command line,
 * -DTX_ENABLE_EXECUTION_CHANGE_NOTIFY -DTX_ENABLE_EVENT_TRACE
 * -DTX_INCLUDE_USER_DEFINE_FILE. ThreadX's own trace buffer is not used
 * (tx_trace_enable is never called), so it costs no RAM.
 *
 * Why a thread stops (the semaphore, queue, mutex or event flags it waits
 * on, a sleep, a suspend) is read from the thread itself when it is
 * switched out: ThreadX has already written its state and the object.
 *
 * MIT License - see LICENSE. */
#ifndef SCOPE_THREADX_H
#define SCOPE_THREADX_H

#ifndef __ASSEMBLER__
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- public API (your code) */
void scope_init(void);                          /* in tx_application_define: creates the
                                                   streaming thread "tracer" */
void scope_isr_name(uint16_t exception, const char *name);   /* IPSR number: 15 SysTick, 16 + IRQ n */
void scope_name_object(void *object, const char *name);      /* a name other than ThreadX's own */
void scope_user(uint8_t channel, uint32_t value);
void scope_print(uint8_t channel, const char *text);
void scope_printf(uint8_t channel, const char *fmt, ...);
void scope_state(uint8_t machine, const char *state);     /* state machine (0..63) */
uint32_t scope_lost(void);                      /* events dropped: the ring was full */

/* ThreadX's execution change hooks, which the recorder provides. The port
 * calls the thread ones; your interrupt handlers call the ISR ones first
 * and last (the Cortex-M ports' generic handler does it the same way;
 * ports with _tx_thread_context_save / _restore call them there). */
void _tx_execution_thread_enter(void);
void _tx_execution_thread_exit(void);
void _tx_execution_isr_enter(void);
void _tx_execution_isr_exit(void);
void _tx_execution_initialize(void);

/* ---- hooks (called by ThreadX through the macros below; not for your code) */
void scope_tx_trace(unsigned long id, void *a, unsigned long b, unsigned long c, unsigned long d);
void scope_tx_alloc(void *memory, unsigned long size);

#ifdef __cplusplus
}
#endif

/* every ThreadX trace point; the recorder keeps the ones it understands */
#undef TX_TRACE_IN_LINE_INSERT
#define TX_TRACE_IN_LINE_INSERT(i, a, b, c, d, e) \
    scope_tx_trace((unsigned long)(i), (void *)(a), (unsigned long)(b), (unsigned long)(c), (unsigned long)(d));

/* the byte pool: the block found (tx_byte_allocate.c's own variables) */
#ifndef TX_BYTE_ALLOCATE_EXTENSION
#define TX_BYTE_ALLOCATE_EXTENSION \
    if (work_ptr != TX_NULL) scope_tx_alloc((void *)work_ptr, (unsigned long)memory_size);
#endif

#endif /* __ASSEMBLER__ */
#endif
