/* Ghazni Scope recorder for Zephyr: the API for your code (docs/ZEPHYR.md).
 * MIT License - see LICENSE. */
#ifndef SCOPE_ZEPHYR_H
#define SCOPE_ZEPHYR_H
#include <stdint.h>

void scope_isr_name(uint8_t irq, const char *name);       /* an interrupt's name in the view */
void scope_name_object(const void *obj, const char *name); /* a k_sem, k_mutex or k_msgq */
void scope_user(uint8_t channel, uint32_t value);
void scope_print(uint8_t channel, const char *text);
void scope_printf(uint8_t channel, const char *fmt, ...);
void scope_state(uint8_t machine, const char *state);
uint32_t scope_lost(void);
#endif
