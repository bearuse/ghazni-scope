/* The Ghazni Scope demo on Zephyr: the same story as the FreeRTOS demo
 * (examples/common/demo.c), with Zephyr's objects.
 *
 *   producer -> k_msgq "samples" -> consumer      queue fill, user values, text, heap (k_malloc)
 *   low / mid / high + k_mutex "bus_lock"         priority inversion, bounded by inheritance
 *   k_sem "done"                                  low gives, high takes
 *   k_timer "tick20" every 20 ms (an interrupt)   gives k_sem "isr_sem" -> isr_handler
 *   controller -> k_event "flags" -> worker       bits, a state machine
 *   worker -> k_fifo "jobs" -> printer            a job each time, in a block of
 *                                                 k_mem_slab "job_slab" (printer frees it)
 *   printer -> k_pipe "log_pipe" -> logger        4 bytes a job, logger reads 8 at a time
 *   controller: k_heap "scratch"                  k_heap_alloc / k_heap_free (not the system heap)
 *
 * Zephyr's priorities: a lower number is more urgent.
 * MIT License - see LICENSE. */
#include <zephyr/kernel.h>
#include <zephyr/version.h>
#include "scope_zephyr.h"

K_MSGQ_DEFINE(samples, sizeof(uint32_t), 8, 4);
K_MUTEX_DEFINE(bus_lock);
K_SEM_DEFINE(done, 0, 4);
K_SEM_DEFINE(isr_sem, 0, 1);
K_EVENT_DEFINE(flags);
K_FIFO_DEFINE(jobs);
struct job { void *fifo_reserved; uint32_t n; };   /* k_fifo items start with a pointer for the kernel */
K_MEM_SLAB_DEFINE(job_slab, sizeof(struct job), 4, 4);
K_PIPE_DEFINE(log_pipe, 32, 4);
K_HEAP_DEFINE(scratch, 512);

static void producer(void *a, void *b, void *c)
{
	int64_t next = k_uptime_get();
	for (uint32_t n = 0;; n++) {
		k_msgq_put(&samples, &n, K_FOREVER);
		if (n % 10 == 0)
			scope_user(1, (n * 37) % 1000);         /* a sensor value */
		next += n % 40 < 30 ? 5 : 1;                /* bursts fill the queue */
		k_sleep(K_TIMEOUT_ABS_MS(next));
	}
}

static void consumer(void *a, void *b, void *c)
{
	for (;;) {
		uint32_t v;
		k_msgq_get(&samples, &v, K_FOREVER);
		void *buf = k_malloc(64 + v % 4 * 64);
		if (v % 50 == 0)
			scope_printf(2, "sample %u processed", v);
		k_sleep(K_MSEC(2));                         /* slower than bursts: the queue fills (Zephyr
		                                               rounds a sleep up a tick: ~3 ms) */
		k_free(buf);
	}
}

/* priority inversion: low holds the mutex, high wants it, mid hogs the CPU */
static void low(void *a, void *b, void *c)
{
	int64_t next = k_uptime_get();
	for (;;) {
		k_mutex_lock(&bus_lock, K_FOREVER);
		k_busy_wait(30000);
		k_sem_give(&done);
		k_mutex_unlock(&bus_lock);
		next += 500;
		k_sleep(K_TIMEOUT_ABS_MS(next));
	}
}

static void mid(void *a, void *b, void *c)
{
	k_sleep(K_MSEC(15));                            /* from 15 ms: while low holds the mutex */
	int64_t next = k_uptime_get();
	for (;;) {
		k_busy_wait(50000);
		next += 500;
		k_sleep(K_TIMEOUT_ABS_MS(next));
	}
}

static void high(void *a, void *b, void *c)
{
	k_sleep(K_MSEC(10));                            /* from 10 ms: low holds the mutex then */
	int64_t next = k_uptime_get();
	for (;;) {
		int64_t t0 = k_uptime_get();
		k_mutex_lock(&bus_lock, K_FOREVER);         /* blocks: low inherits high's priority */
		int64_t waited = k_uptime_get() - t0;
		k_mutex_unlock(&bus_lock);
		k_sem_take(&done, K_MSEC(1000));
		scope_printf(3, "high waited %d ms for bus_lock", (int)waited);
		next += 500;
		k_sleep(K_TIMEOUT_ABS_MS(next));
	}
}

static void controller(void *a, void *b, void *c)
{
	static const char *const st[] = { "IDLE", "MEASURE", "SEND" };
	for (unsigned k = 0;; k++) {
		scope_state(1, st[k % 3]);
		void *note = k_heap_alloc(&scratch, 32 + k % 3 * 16, K_NO_WAIT);    /* a heap of its own */
		if (k % 3 == 2)
			k_event_post(&flags, 0x3);
		k_heap_free(&scratch, note);
		k_sleep(K_MSEC(40));
	}
}

static void worker(void *a, void *b, void *c)
{
	for (uint32_t n = 0;; n++) {
		k_event_wait(&flags, 0x3, true, K_FOREVER);   /* true: clear the bits first, then wait */
		k_busy_wait(2000);
		struct job *j;
		if (k_mem_slab_alloc(&job_slab, (void **)&j, K_MSEC(10)) != 0)
			continue;
		j->n = n;
		k_fifo_put(&jobs, j);
	}
}

static void printer(void *a, void *b, void *c)
{
	for (;;) {
		struct job *j = k_fifo_get(&jobs, K_FOREVER);
		uint32_t n = j->n;
		size_t wrote;
		if (n % 10 == 0)
			scope_printf(4, "job %u printed", n);
		k_mem_slab_free(&job_slab, j);
#if KERNEL_VERSION_NUMBER >= 0x040100           /* the pipe API changed in 4.1 */
		ARG_UNUSED(wrote);
		k_pipe_write(&log_pipe, (const uint8_t *)&n, sizeof n, K_MSEC(10));
#else
		k_pipe_put(&log_pipe, &n, sizeof n, &wrote, sizeof n, K_MSEC(10));
#endif
	}
}

static void logger(void *a, void *b, void *c)
{
	for (;;) {
		uint32_t two[2];
		size_t got;
#if KERNEL_VERSION_NUMBER >= 0x040100
		ARG_UNUSED(got);
		k_pipe_read(&log_pipe, (uint8_t *)two, sizeof two, K_FOREVER);
#else
		k_pipe_get(&log_pipe, two, sizeof two, &got, sizeof two, K_FOREVER);   /* waits for 8 bytes */
#endif
	}
}

static void isr_handler(void *a, void *b, void *c)
{
	for (;;)
		k_sem_take(&isr_sem, K_FOREVER);
}

/* a k_timer's function runs in the system clock's interrupt */
static void tick20(struct k_timer *t)
{
	k_sem_give(&isr_sem);
}
K_TIMER_DEFINE(tick20_timer, tick20, NULL);

K_THREAD_DEFINE(t_producer, 1024, producer, NULL, NULL, NULL, 8, 0, 0);
K_THREAD_DEFINE(t_consumer, 1024, consumer, NULL, NULL, NULL, 7, 0, 0);
K_THREAD_DEFINE(t_low, 1024, low, NULL, NULL, NULL, 9, 0, 0);
K_THREAD_DEFINE(t_mid, 1024, mid, NULL, NULL, NULL, 6, 0, 0);
K_THREAD_DEFINE(t_high, 1024, high, NULL, NULL, NULL, 5, 0, 0);
K_THREAD_DEFINE(t_controller, 1024, controller, NULL, NULL, NULL, 8, 0, 0);
K_THREAD_DEFINE(t_isr_handler, 1024, isr_handler, NULL, NULL, NULL, 4, 0, 0);
K_THREAD_DEFINE(t_worker, 1024, worker, NULL, NULL, NULL, 7, 0, 0);
K_THREAD_DEFINE(t_printer, 1024, printer, NULL, NULL, NULL, 8, 0, 0);
K_THREAD_DEFINE(t_logger, 1024, logger, NULL, NULL, NULL, 7, 0, 0);

int main(void)
{
	static const struct { k_tid_t t; const char *n; } names[] = {
		{ t_producer, "producer" }, { t_consumer, "consumer" }, { t_low, "low" }, { t_mid, "mid" },
		{ t_high, "high" }, { t_controller, "controller" }, { t_isr_handler, "isr_handler" },
		{ t_worker, "worker" }, { t_printer, "printer" }, { t_logger, "logger" },
	};
	for (unsigned i = 0; i < ARRAY_SIZE(names); i++)
		k_thread_name_set(names[i].t, names[i].n);
	scope_name_object(&samples, "samples");
	scope_name_object(&bus_lock, "bus_lock");
	scope_name_object(&done, "done");
	scope_name_object(&isr_sem, "isr_sem");
	scope_name_object(&flags, "flags");
	scope_name_object(&jobs, "jobs");
	scope_name_object(&job_slab, "job_slab");
	scope_name_object(&log_pipe, "log_pipe");
#if defined(CONFIG_ARCH_POSIX)
	scope_isr_name(0, "sys_clock");             /* native_sim's timer interrupt */
#elif defined(CONFIG_CPU_CORTEX_M)
	scope_isr_name(15, "sys_clock");            /* SysTick */
#elif defined(CONFIG_X86)
	scope_isr_name(0, "sys_clock");             /* x86: the recorder cannot tell interrupts apart
	                                               (all are 0); here the only one is the system clock */
#endif
	k_timer_start(&tick20_timer, K_MSEC(20), K_MSEC(20));
	return 0;
}
