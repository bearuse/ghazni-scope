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
void scope_z_unblock(void);                                   /* it did not stop after all */
void scope_z_signal(const void *obj, int kind, unsigned after);
void scope_z_take(const void *obj, int kind, unsigned left);
void scope_z_sem_give(struct k_sem *sem);
void scope_z_mutex_unlock(struct k_mutex *mutex);
void scope_z_msgq_put(struct k_msgq *msgq);
void scope_z_msgq_put_done(struct k_msgq *msgq, int ret);
struct k_mem_slab;
struct k_pipe;
void scope_z_heap_alloc(struct k_heap *heap, void *ret, size_t bytes, int sys);
void scope_z_heap_free(struct k_heap *heap, void *mem, int sys);
void scope_z_heap_realloc(struct k_heap *heap, void *ptr, size_t bytes, void *ret);
void scope_z_slab(struct k_mem_slab *slab, int is_free);
void scope_z_pipe(struct k_pipe *pipe, int is_put, size_t n);
void scope_z_pipe_unput(struct k_pipe *pipe, size_t n);
#define SCOPE_Z_SLAB 8                  /* scope_z_block's kind for a memory slab (a count) */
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

/* heaps. Zephyr's paths differ between versions (4.0: k_malloc goes through
   k_aligned_alloc and k_heap_aligned_alloc, k_free through k_heap_free; 4.5:
   k_malloc and k_free go straight to the heap underneath), so: the system
   heap from its own hooks (k_aligned_alloc, k_malloc, k_free), every other
   heap from the k_heap hooks, the system heap skipped there; an allocation
   seen twice (one call inside the other) is recorded once. The hooks do not
   pass the size or the block: the functions' own variables are used (size,
   bytes, mem: the same names in 4.0 and 4.5) */
#undef sys_port_trace_k_heap_sys_k_aligned_alloc_exit
#define sys_port_trace_k_heap_sys_k_aligned_alloc_exit(heap, ret) scope_z_heap_alloc(heap, ret, size, 1)
#undef sys_port_trace_k_heap_sys_k_malloc_exit
#define sys_port_trace_k_heap_sys_k_malloc_exit(heap, ret) scope_z_heap_alloc(heap, ret, size, 1)
#undef sys_port_trace_k_heap_sys_k_free_enter
#define sys_port_trace_k_heap_sys_k_free_enter(heap, heap_ref) \
	scope_z_heap_free(heap, (char *)(heap_ref) + sizeof(void *), 1)
#undef sys_port_trace_k_heap_aligned_alloc_exit
#define sys_port_trace_k_heap_aligned_alloc_exit(h, timeout, ret) scope_z_heap_alloc(h, ret, bytes, 0)
#undef sys_port_trace_k_heap_alloc_exit
#define sys_port_trace_k_heap_alloc_exit(h, timeout, ret) scope_z_heap_alloc(h, ret, bytes, 0)
#undef sys_port_trace_k_heap_free
#define sys_port_trace_k_heap_free(h)                    scope_z_heap_free(h, mem, 0)
#undef sys_port_trace_k_heap_realloc_exit
#define sys_port_trace_k_heap_realloc_exit(h, ptr, bytes, timeout, ret) scope_z_heap_realloc(h, ptr, bytes, ret)
#undef sys_port_trace_k_heap_aligned_alloc_blocking
#define sys_port_trace_k_heap_aligned_alloc_blocking(h, timeout) scope_z_block(0, 0, 4)

/* k_mem_slab: free blocks as a count */
#undef sys_port_trace_k_mem_slab_alloc_blocking
#define sys_port_trace_k_mem_slab_alloc_blocking(slab, timeout) scope_z_block(slab, SCOPE_Z_SLAB, 4)
#undef sys_port_trace_k_mem_slab_alloc_exit
#define sys_port_trace_k_mem_slab_alloc_exit(slab, timeout, ret) \
	do { if ((ret) == 0) scope_z_slab(slab, 0); } while (0)
#undef sys_port_trace_k_mem_slab_free_exit
#define sys_port_trace_k_mem_slab_free_exit(slab)        scope_z_slab(slab, 1)

/* k_pipe: bytes in it, as a stream buffer (6); how many moved: the functions'
   own bytes_written / bytes_read (Zephyr v4.0 pipes.c) */
#undef sys_port_trace_k_pipe_put_blocking
#define sys_port_trace_k_pipe_put_blocking(pipe, timeout) scope_z_block(pipe, 6, 3)
#undef sys_port_trace_k_pipe_get_blocking
#define sys_port_trace_k_pipe_get_blocking(pipe, timeout) scope_z_block(pipe, 6, 4)
/* written: said at the start (a waiting reader is woken inside the call, and
   the viewer links a wake-up to the signal just before it); corrected at the
   end by what did not go in */
#undef sys_port_trace_k_pipe_put_enter
#define sys_port_trace_k_pipe_put_enter(pipe, timeout)   scope_z_pipe(pipe, 1, bytes_to_write)
#undef sys_port_trace_k_pipe_put_exit
#define sys_port_trace_k_pipe_put_exit(pipe, timeout, ret) \
	scope_z_pipe_unput(pipe, bytes_to_write - ((ret) == 0 ? *bytes_written : 0))
#undef sys_port_trace_k_pipe_get_exit
#define sys_port_trace_k_pipe_get_exit(pipe, timeout, ret) \
	do { if ((ret) == 0) scope_z_pipe(pipe, 0, *bytes_read); } while (0)

/* the pipe rewritten in Zephyr 4.1: k_pipe_write / k_pipe_read, rc = bytes moved
   (or an error); len is the functions' own argument */
#undef sys_port_trace_k_pipe_write_enter
#define sys_port_trace_k_pipe_write_enter(pipe, data, len, timeout) scope_z_pipe(pipe, 1, len)
#undef sys_port_trace_k_pipe_write_exit
#define sys_port_trace_k_pipe_write_exit(pipe, rc) \
	scope_z_pipe_unput(pipe, len - ((rc) > 0 ? (size_t)(rc) : 0))
#undef sys_port_trace_k_pipe_write_blocking
#define sys_port_trace_k_pipe_write_blocking(pipe, timeout) scope_z_block(pipe, 6, 3)
#undef sys_port_trace_k_pipe_read_blocking
#define sys_port_trace_k_pipe_read_blocking(pipe, timeout)  scope_z_block(pipe, 6, 4)
#undef sys_port_trace_k_pipe_read_exit
#define sys_port_trace_k_pipe_read_exit(pipe, rc) \
	do { if ((rc) > 0) scope_z_pipe(pipe, 0, (size_t)(rc)); } while (0)

/* k_poll: no hook just before it waits: the reason is set on the way in and
   dropped if it returns without having waited */
#undef sys_port_trace_k_poll_api_poll_enter
#define sys_port_trace_k_poll_api_poll_enter(events)    scope_z_block(0, 0, 6)
#undef sys_port_trace_k_poll_api_poll_exit
#define sys_port_trace_k_poll_api_poll_exit(events, ret) scope_z_unblock()

/* k_sleep (4.0: sleep; 4.5: sleep_ticks). If it returns without having
   slept (no wait), the reason is dropped, not left for a later preemption */
#undef sys_port_trace_k_thread_sleep_enter
#define sys_port_trace_k_thread_sleep_enter(timeout)    scope_z_block(0, 0, 7)
#undef sys_port_trace_k_thread_sleep_exit
#define sys_port_trace_k_thread_sleep_exit(timeout, ret) scope_z_unblock()
#undef sys_port_trace_k_thread_sleep_ticks_enter
#define sys_port_trace_k_thread_sleep_ticks_enter(timeout) scope_z_block(0, 0, 7)
#undef sys_port_trace_k_thread_sleep_ticks_exit
#define sys_port_trace_k_thread_sleep_ticks_exit(timeout, ret) scope_z_unblock()

#ifdef __cplusplus
}
#endif
#endif
