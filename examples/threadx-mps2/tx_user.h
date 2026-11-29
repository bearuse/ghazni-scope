/* ThreadX configuration for the Ghazni Scope demo (read by ThreadX because
 * the Makefile defines TX_INCLUDE_USER_DEFINE_FILE). The recorder needs
 * TX_ENABLE_EVENT_TRACE and TX_ENABLE_EXECUTION_CHANGE_NOTIFY, which the
 * Makefile passes on the command line (the port's assembly reads them
 * too). MIT License - see LICENSE. */
#ifndef TX_USER_H
#define TX_USER_H

#define TX_TIMER_TICKS_PER_SECOND   1000UL      /* SysTick every 1 ms */

#include "scope_threadx.h"                      /* last */
#endif
