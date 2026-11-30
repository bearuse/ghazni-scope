/* Ghazni Scope recorder for RT-Thread (docs/RTTHREAD.md).
 *
 * Needs in rtconfig.h: RT_USING_HOOK and RT_HOOK_USING_FUNC_PTR (RT-Thread's
 * hooks as function pointers). Call scope_init() once, first thing in main()
 * (or from an INIT_APP_EXPORT): it sets the hooks and starts the "tracer"
 * thread. Your board provides scope_port.h's three functions.
 *
 * MIT License - see LICENSE. */
#ifndef SCOPE_RTTHREAD_H
#define SCOPE_RTTHREAD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void scope_init(void);
void scope_isr_name(uint16_t number, const char *name);     /* Cortex-M: 15 SysTick, 16 + IRQ n */
void scope_name_object(void *object, const char *name);     /* a name other than RT-Thread's own */
void scope_user(uint8_t channel, uint32_t value);
void scope_print(uint8_t channel, const char *text);
void scope_printf(uint8_t channel, const char *fmt, ...);
void scope_state(uint8_t machine, const char *state);
uint32_t scope_lost(void);

#ifdef __cplusplus
}
#endif
#endif
