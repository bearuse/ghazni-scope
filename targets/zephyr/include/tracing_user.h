/* Ghazni Scope: Zephyr's CONFIG_TRACING_USER header, with the kernel
 * objects added. Zephyr's own tracing_user.h (#include_next: the one after
 * this in the include path) maps the scheduler's hooks to the
 * sys_trace_*_user() functions, which scope_zephyr.c provides; it leaves
 * the semaphore, mutex, message queue and sleep hooks empty. Here they say
 * what a thread is about to wait on and what was given or taken.
 * MIT License - see LICENSE. */
#ifndef SCOPE_TRACING_USER_H
#define SCOPE_TRACING_USER_H

#include_next <tracing_user.h>

#ifdef __cplusplus
extern "C" {
#endif

struct k_sem;
struct k_mutex;
struct k_msgq;
/* kind: 1 mutex, 2 semaphore, 3 queue (the stream's object kinds) */
void scope_z_block(const void *obj, int kind, int state);     /* state: 3 send, 4 recv, 7 sleep */
void scope_z_signal(const void *obj, int kind, unsigned after);
void scope_z_take(const void *obj, int kind, unsigned left);
void scope_z_sem_give(struct k_sem *sem);
void scope_z_mutex_unlock(struct k_mutex *mutex);
void scope_z_msgq_put(struct k_msgq *msgq);
void scope_z_msgq_put_done(struct k_msgq *msgq, int ret);

#undef sys_port_trace_k_sem_give_enter
#define sys_port_trace_k_sem_give_enter(sem)            scope_z_sem_give(sem)
#undef sys_port_trace_k_sem_take_blocking
#define sys_port_trace_k_sem_take_blocking(sem, timeout) scope_z_block(sem, 2, 4)
#undef sys_port_trace_k_sem_take_exit
#define sys_port_trace_k_sem_take_exit(sem, timeout, ret) \
	do { if ((ret) == 0) scope_z_take(sem, 2, (sem)->count); } while (0)

#undef sys_port_trace_k_mutex_lock_blocking
#define sys_port_trace_k_mutex_lock_blocking(mutex, timeout) scope_z_block(mutex, 1, 4)
#undef sys_port_trace_k_mutex_lock_exit
#define sys_port_trace_k_mutex_lock_exit(mutex, timeout, ret) \
	do { if ((ret) == 0 && (mutex)->lock_count == 1) scope_z_take(mutex, 1, 0); } while (0)
#undef sys_port_trace_k_mutex_unlock_enter
#define sys_port_trace_k_mutex_unlock_enter(mutex)      scope_z_mutex_unlock(mutex)

#undef sys_port_trace_k_msgq_put_enter
#define sys_port_trace_k_msgq_put_enter(msgq, timeout)  scope_z_msgq_put(msgq)
#undef sys_port_trace_k_msgq_put_exit
#define sys_port_trace_k_msgq_put_exit(msgq, timeout, ret) scope_z_msgq_put_done(msgq, ret)
#undef sys_port_trace_k_msgq_put_blocking
#define sys_port_trace_k_msgq_put_blocking(msgq, timeout) scope_z_block(msgq, 3, 3)
#undef sys_port_trace_k_msgq_get_blocking
#define sys_port_trace_k_msgq_get_blocking(msgq, timeout) scope_z_block(msgq, 3, 4)
#undef sys_port_trace_k_msgq_get_exit
#define sys_port_trace_k_msgq_get_exit(msgq, timeout, ret) \
	do { if ((ret) == 0) scope_z_take(msgq, 3, (msgq)->used_msgs); } while (0)

#undef sys_port_trace_k_thread_sleep_enter
#define sys_port_trace_k_thread_sleep_enter(timeout)    scope_z_block(0, 0, 7)

#ifdef __cplusplus
}
#endif
#endif
