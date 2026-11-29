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
struct k_heap;
struct k_event;
struct k_queue;
/* kind: 1 mutex, 2 semaphore, 3 queue (the stream's object kinds) */
void scope_z_block(const void *obj, int kind, int state);     /* state: 3 send, 4 recv, 7 sleep */
void scope_z_signal(const void *obj, int kind, unsigned after);
void scope_z_take(const void *obj, int kind, unsigned left);
void scope_z_sem_give(struct k_sem *sem);
void scope_z_mutex_unlock(struct k_mutex *mutex);
void scope_z_msgq_put(struct k_msgq *msgq);
void scope_z_msgq_put_done(struct k_msgq *msgq, int ret);
void scope_z_malloc(struct k_heap *heap, void *ret);
void scope_z_free(struct k_heap *heap, void *heap_ref);
void scope_z_queue(const void *queue, int put);           /* k_queue (k_fifo, k_lifo) */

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

/* k_event: bits posted, waited for (4: an event group in the stream) */
#undef sys_port_trace_k_event_post_enter
#define sys_port_trace_k_event_post_enter(event, events, events_mask) \
	scope_z_signal(event, 4, (unsigned)((events) & (events_mask)))
#undef sys_port_trace_k_event_wait_blocking
#define sys_port_trace_k_event_wait_blocking(event, events, options, timeout) scope_z_block(event, 4, 6)
#undef sys_port_trace_k_event_wait_exit
#define sys_port_trace_k_event_wait_exit(event, events, ret) \
	do { if (ret) scope_z_take(event, 4, (unsigned)(ret)); } while (0)

/* k_queue, and k_fifo / k_lifo made of it: every insert goes through
   queue_insert (append and prepend too: one hook, not two) */
#undef sys_port_trace_k_queue_queue_insert_enter
#define sys_port_trace_k_queue_queue_insert_enter(queue, alloc) scope_z_queue(queue, 1)
#undef sys_port_trace_k_queue_get_blocking
#define sys_port_trace_k_queue_get_blocking(queue, timeout)    scope_z_block(queue, 3, 4)
#undef sys_port_trace_k_queue_get_exit
#define sys_port_trace_k_queue_get_exit(queue, timeout, ret) \
	do { if (ret) scope_z_queue(queue, 0); } while (0)

/* the system heap: k_malloc and k_calloc go through k_aligned_alloc (one
   hook for all three), and k_free. Each block starts with a pointer to its
   heap; the caller gets what follows it */
#undef sys_port_trace_k_heap_sys_k_aligned_alloc_exit
#define sys_port_trace_k_heap_sys_k_aligned_alloc_exit(heap, ret) scope_z_malloc(heap, ret)
#undef sys_port_trace_k_heap_sys_k_free_enter
#define sys_port_trace_k_heap_sys_k_free_enter(heap, heap_ref)  scope_z_free(heap, heap_ref)

#undef sys_port_trace_k_thread_sleep_enter
#define sys_port_trace_k_thread_sleep_enter(timeout)    scope_z_block(0, 0, 7)

#ifdef __cplusplus
}
#endif
#endif
