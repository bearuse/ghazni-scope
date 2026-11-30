/* Ghazni Scope recorder for Zephyr (docs/ZEPHYR.md).
 *
 * CONFIG_TRACING_USER calls the sys_trace_*_user() functions below on
 * thread switches, wake-ups, pends, priority changes and interrupts; our
 * tracing_user.h (include/) adds semaphores, mutexes, message queues and
 * sleeps. Each hook puts a 16-byte event into a RAM ring under a spinlock;
 * a low-priority thread "tracer" sends them every few ms as the Scope
 * stream (include/scope_proto.h) on the console UART, with the thread and
 * object names and per-thread statistics.
 *
 * Zephyr's priorities: a lower number is more urgent (negative =
 * cooperative). The stream wants "higher is more urgent", so it carries
 * 127 - priority; the viewer shows Zephyr's own numbers again.
 *
 * MIT License - see LICENSE. */
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/sys_heap.h>
#include <ksched.h>
#include <wait_q.h>
#include "scope_zephyr.h"
#include "scope_proto.h"
#include "scope_encode.h"

#define RING_N      CONFIG_GHAZNI_SCOPE_RING_EVENTS
#define MAX_T       CONFIG_GHAZNI_SCOPE_MAX_THREADS
#define MAX_O       CONFIG_GHAZNI_SCOPE_MAX_OBJECTS
#define MAX_IRQS    8
#define BATCH       64
#define PRIO(p)     ((uint8_t)(127 - (p)))

BUILD_ASSERT((RING_N & (RING_N - 1)) == 0, "CONFIG_GHAZNI_SCOPE_RING_EVENTS: a power of two");

#if CONFIG_MP_MAX_NUM_CPUS > 1
#define CPU()       ((uint8_t)arch_proc_id())
#else
#define CPU()       ((uint8_t)0)
#endif

static struct k_spinlock lock;
static struct scope_ev ring[RING_N];
static uint32_t r_head, r_tail, r_lost;
static uint64_t t_start;
#ifndef CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER
static uint64_t cyc_hi;
static uint32_t cyc_last;
#endif

/* ---- the clock: the hardware cycle counter, made 64 bits if it is not */
static uint64_t now_cycles(void)                /* under the lock, always: a 32-bit counter is
						   widened by its last value */
{
#ifdef CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER
	return k_cycle_get_64();
#else
	uint32_t c = k_cycle_get_32();
	if (c < cyc_last)
		cyc_hi += (uint64_t)1 << 32;
	cyc_last = c;
	return cyc_hi | c;
#endif
}

/* interrupts Zephyr does not report (Cortex-M's SysTick is called straight
 * from the vector table, without the tracing hooks): when one gives or takes
 * something, the recorder opens it itself (irq_mark), and closes it at the
 * time of its last event once anything outside it (or a switch) comes */
static uint8_t synth_open[CONFIG_MP_MAX_NUM_CPUS], synth_task[CONFIG_MP_MAX_NUM_CPUS];
static uint16_t synth_irq[CONFIG_MP_MAX_NUM_CPUS];
static uint64_t synth_last[CONFIG_MP_MAX_NUM_CPUS];

static void put_raw(uint8_t c, uint64_t tick, uint8_t type, uint8_t a, uint8_t b, uint32_t arg)
{
	if (r_head - r_tail >= RING_N) {
#ifdef CONFIG_GHAZNI_SCOPE_SNAPSHOT
		r_tail = r_head - RING_N + 1;       /* flight recorder: the oldest goes */
#else
		r_lost++;
		return;
#endif
	}
	struct scope_ev *e = &ring[r_head % RING_N];
	e->tick = tick;
	e->type = type;
	e->cpu = c;
	e->a = a;
	e->b = b;
	e->arg = arg;
	r_head++;
}

/* nothing is recorded until the system clock runs (scope_start): before
   that the cycle counter may not be there to read (x86's HPET is mapped by
   its driver, in PRE_KERNEL_2: reading it earlier faults) */
static volatile bool ready;

static void put(uint8_t type, uint8_t a, uint8_t b, uint32_t arg)
{
	if (!ready)
		return;
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint8_t c = CPU();
	uint64_t now = now_cycles();
	bool isr = k_is_in_isr();
	if (synth_open[c] && (!isr || type == TEV_SWITCH)) {
		put_raw(c, synth_last[c], TEV_IRQ_END, synth_task[c], 0, synth_irq[c]);
		synth_open[c] = 0;
	}
	put_raw(c, now, type, a, b, arg);
	if (isr && synth_open[c])
		synth_last[c] = now;
	k_spin_unlock(&lock, key);
}

static uint16_t irq_now(void);
static uint8_t out_task[CONFIG_MP_MAX_NUM_CPUS];
static uint8_t irq_depth[CONFIG_MP_MAX_NUM_CPUS];

static void irq_mark(void)
{
	uint8_t c = CPU();
	if (!ready || !k_is_in_isr() || irq_depth[c] || synth_open[c])
		return;
	k_spinlock_key_t key = k_spin_lock(&lock);
	synth_irq[c] = irq_now();
	synth_task[c] = out_task[c];
	synth_last[c] = now_cycles();
	put_raw(c, synth_last[c], TEV_IRQ, synth_task[c], 0, synth_irq[c]);
	synth_open[c] = 1;
	k_spin_unlock(&lock, key);
}

/* ---- threads: found by their address (a short table) */
struct thread_rec {
	struct k_thread *t;
	char name[16];                      /* a copy, for a debugger's snapshot (scope_snap) */
	uint8_t prio, base, state, exited;
	uint8_t put_wait;                   /* blocked in k_msgq_put: the put is done later */
	uint64_t run, from;
};
static struct thread_rec threads[MAX_T];
static uint8_t nthreads;
static volatile uint8_t names_dirty = 1, objs_dirty = 1;

static uint8_t tid(struct k_thread *t)
{
	if (!t)
		return SCOPE_NONE;
	/* the CPUs' idle threads, by address: with SMP Zephyr marks them idle
	   (base.is_idle) only after creating and naming them, which we see first */
	if (t >= &z_idle_threads[0] && t < &z_idle_threads[CONFIG_MP_MAX_NUM_CPUS])
		return SCOPE_IDLE;
	if (t->base.thread_state & _THREAD_DUMMY)
		return SCOPE_NONE;                  /* the kernel's stand-in before the first switch */
	for (uint8_t i = 0; i < nthreads; i++)
		if (threads[i].t == t)
			return i;
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint8_t id = SCOPE_NONE;
	for (uint8_t i = 0; i < nthreads; i++)      /* again: another CPU may have added it */
		if (threads[i].t == t)
			id = i;
	if (id == SCOPE_NONE && nthreads < MAX_T) {
		struct thread_rec *r = &threads[nthreads];
		r->t = t;
		r->prio = r->base = PRIO(t->base.prio);
		r->state = SCOPE_ST_READY;
		const char *nm = k_thread_name_get(t);
		if (nm)
			strncpy(r->name, nm, sizeof r->name - 1);
		id = nthreads++;
		names_dirty = 1;
	}
	k_spin_unlock(&lock, key);
	return id;
}

static uint8_t me(void)
{
	return k_is_in_isr() ? SCOPE_NONE : tid(k_current_get());
}

/* ---- objects: semaphores, mutexes, message queues, by address; named by
 * scope_name_object, or "sem3", "mtx1", "q0" */
static struct { const void *p; char name[16]; uint8_t kind; uint16_t count; } objs[MAX_O];
static uint8_t nobjs;

static uint8_t oid(const void *p, int kind)
{
	for (uint8_t i = 0; i < nobjs; i++)
		if (objs[i].p == p)
			return i;
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint8_t id = SCOPE_NONE;
	for (uint8_t i = 0; i < nobjs; i++)
		if (objs[i].p == p)
			id = i;
	if (id == SCOPE_NONE && nobjs < MAX_O) {
		/* by kind; a memory slab is a count (as a semaphore), a pipe holds
		   bytes (as a stream buffer) */
		static const char *const pre[] = { "ev", "mtx", "sem", "q", "evt", "tmr", "pipe", "mb", "slab" };
		objs[nobjs].p = p;
		objs[nobjs].kind = (uint8_t)(kind == SCOPE_Z_SLAB ? SCOPE_OBJ_SEMAPHORE : kind);
		snprintk(objs[nobjs].name, sizeof objs[nobjs].name, "%s%u", pre[kind <= 8 ? kind : 0], nobjs);
		id = nobjs++;
		objs_dirty = 1;
	}
	k_spin_unlock(&lock, key);
	return id;
}

void scope_name_object(const void *obj, const char *name)
{
	for (uint8_t i = 0; i < nobjs; i++)
		if (objs[i].p == obj) {
			strncpy(objs[i].name, name, sizeof objs[i].name - 1);
			objs_dirty = 1;
			return;
		}
	/* not used yet: keep the name for when it is (its kind is set then) */
	uint8_t i = oid(obj, 0);
	if (i != SCOPE_NONE) {
		objs[i].kind = 0xFF;                /* unknown until first use */
		strncpy(objs[i].name, name, sizeof objs[i].name - 1);
	}
}

static uint8_t obj(const void *p, int kind)
{
	uint8_t i = oid(p, kind);
	if (i != SCOPE_NONE && objs[i].kind == 0xFF) {
		objs[i].kind = (uint8_t)(kind == SCOPE_Z_SLAB ? SCOPE_OBJ_SEMAPHORE : kind);
		objs_dirty = 1;
	}
	return i;
}

/* ---- why the running thread is about to stop: set by the blocking hooks,
 * used when it is switched out */
static struct { uint8_t task, state, kind, obj; } pending[CONFIG_MP_MAX_NUM_CPUS];

void scope_z_block(const void *o, int kind, int state)
{
	uint8_t c = CPU(), id = o ? obj(o, kind) : SCOPE_NONE;
	pending[c].task = me();
	if (kind == SCOPE_OBJ_QUEUE && state == SCOPE_ST_SEND && pending[c].task < nthreads)
		threads[pending[c].task].put_wait = 1;
	pending[c].state = (uint8_t)state;
	pending[c].kind = id == SCOPE_NONE ? SCOPE_BLK_NONE : SCOPE_BLK_OBJECT;
	pending[c].obj = id == SCOPE_NONE ? 0 : id;
}

void scope_z_unblock(void)
{
	uint8_t c = CPU();
	if (pending[c].task == me())
		pending[c].task = SCOPE_NONE;
}

void scope_z_signal(const void *o, int kind, unsigned after)
{
	uint8_t id = obj(o, kind);
	if (id != SCOPE_NONE) {
		irq_mark();
		put(TEV_SIGNAL, me(), id, after);
	}
}

void scope_z_take(const void *o, int kind, unsigned left)
{
	uint8_t id = obj(o, kind);
	if (id != SCOPE_NONE) {
		irq_mark();
		put(TEV_TAKE, me(), id, left);
	}
}

/* given before the waiter wakes (the viewer sees "signal, then wake"): the
 * count after is the count + 1 (up to the limit), or 0 if someone waits */
void scope_z_sem_give(struct k_sem *sem)
{
	unsigned c = sem->count < sem->limit ? sem->count + 1 : sem->limit;
	if (z_waitq_head(&sem->wait_q))
		c = 0;
	scope_z_signal(sem, SCOPE_OBJ_SEMAPHORE, c);
}

void scope_z_mutex_unlock(struct k_mutex *mutex)
{
	if (mutex->lock_count == 1 && mutex->owner == k_current_get())
		scope_z_signal(mutex, SCOPE_OBJ_MUTEX, 0);      /* the last unlock: it is free */
}

void scope_z_msgq_put(struct k_msgq *q)
{
	if (q->used_msgs < q->max_msgs || z_waitq_head(&q->wait_q))
		scope_z_signal(q, SCOPE_OBJ_QUEUE, z_waitq_head(&q->wait_q) ? 0 : q->used_msgs + 1);
	/* else it blocks (put_blocking), and is put when a reader makes room */
}

void scope_z_msgq_put_done(struct k_msgq *q, int ret)
{
	uint8_t id = me();
	if (id < nthreads && threads[id].put_wait) {
		threads[id].put_wait = 0;
		if (ret == 0)
			scope_z_signal(q, SCOPE_OBJ_QUEUE, q->used_msgs);
	}
}

/* ---- the system heap: two events per operation (size, then address),
 * back to back under the lock; the block's size from the heap itself */
/* k_queue keeps no count: items put minus items taken, as seen here */
void scope_z_queue(const void *q, int is_put)
{
	uint8_t id = obj(q, SCOPE_OBJ_QUEUE);
	if (id == SCOPE_NONE)
		return;
	if (is_put)
		objs[id].count++;
	else if (objs[id].count)
		objs[id].count--;
	irq_mark();
	put(is_put ? TEV_SIGNAL : TEV_TAKE, me(), id, objs[id].count);
}

static void heap_ev(int op, void *addr, size_t size)
{
	if (!ready)
		return;
	uint8_t who = me();
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint8_t c = CPU();
	uint64_t now = now_cycles();
	put_raw(c, now, TEV_HEAP, who, (uint8_t)op, (uint32_t)size);
	put_raw(c, now, TEV_HEAP, who, (uint8_t)op | HEAP_ADDR, (uint32_t)(uintptr_t)addr);
	k_spin_unlock(&lock, key);
}

/* heaps (include/tracing_user.h): the system heap from its own hooks (sys),
   others from the k_heap ones. The system heap: weak, as it exists only with
   CONFIG_HEAP_MEM_POOL_SIZE > 0 */
extern struct k_heap _system_heap __attribute__((weak));
/* one call inside another (k_malloc -> k_aligned_alloc, k_heap_alloc ->
   k_heap_aligned_alloc) reports one block twice: recorded once. Kept per
   thread (it can be preempted between the two and go on on another CPU);
   interrupts and threads not in the table share one per CPU */
static void *last_alloc[MAX_T + CONFIG_MP_MAX_NUM_CPUS];

static void **last_slot(void)
{
	uint8_t id = me();
	return id < MAX_T ? &last_alloc[id] : &last_alloc[MAX_T + CPU()];
}

void scope_z_heap_alloc(struct k_heap *heap, void *ret, size_t bytes, int sys)
{
	if (!ret || (!sys && heap == &_system_heap))
		return;
	void **last = last_slot();
	if (*last == ret)
		return;
	*last = ret;
	heap_ev(HEAP_ALLOC, ret, bytes);
}

void scope_z_heap_free(struct k_heap *heap, void *mem, int sys)
{
	if (!mem || (!sys && heap == &_system_heap))
		return;
	for (unsigned i = 0; i < ARRAY_SIZE(last_alloc); i++)
		if (last_alloc[i] == mem)
			last_alloc[i] = 0;      /* the same block may come back, to anyone */
	heap_ev(HEAP_FREE, mem, 0);         /* the size: the viewer has it from the allocation */
}

void scope_z_heap_realloc(struct k_heap *heap, void *ptr, size_t bytes, void *ret)
{
	if (!ret || heap == &_system_heap)
		return;                         /* failed: the old block stays (k_realloc: not recorded) */
	scope_z_heap_free(heap, ptr, 0);
	scope_z_heap_alloc(heap, ret, bytes, 0);
}

/* k_mem_slab: a count of free blocks */
void scope_z_slab(struct k_mem_slab *slab, int is_free)
{
	uint8_t id = obj(slab, SCOPE_Z_SLAB);
	if (id == SCOPE_NONE)
		return;
	irq_mark();
	put(is_free ? TEV_SIGNAL : TEV_TAKE, me(), id, slab->info.num_blocks - slab->info.num_used);
}

/* k_pipe: the bytes in it (as a stream buffer). Counted here, bytes written
   minus bytes read: a writer copies straight into a waiting reader's buffer,
   which the pipe's own count never sees */
void scope_z_pipe(struct k_pipe *pipe, int is_put, size_t n)
{
	uint8_t id = obj(pipe, SCOPE_OBJ_STREAM);
	if (id == SCOPE_NONE)
		return;
	if (is_put)
		objs[id].count += (uint16_t)n;
	else
		objs[id].count = objs[id].count > n ? (uint16_t)(objs[id].count - n) : 0;
	irq_mark();
	put(is_put ? TEV_SIGNAL : TEV_TAKE, me(), id, objs[id].count);
}

void scope_z_pipe_unput(struct k_pipe *pipe, size_t n)
{
	uint8_t id = n ? obj(pipe, SCOPE_OBJ_STREAM) : SCOPE_NONE;
	if (id != SCOPE_NONE)
		objs[id].count = objs[id].count > n ? (uint16_t)(objs[id].count - n) : 0;
}

/* ---- the scheduler's hooks (CONFIG_TRACING_USER) */
void sys_trace_thread_create_user(struct k_thread *t) { (void)tid(t); }
void sys_trace_thread_name_set_user(struct k_thread *t)
{
	uint8_t id = tid(t);
	const char *nm = k_thread_name_get(t);
	if (id < nthreads && nm) {
		memset(threads[id].name, 0, sizeof threads[id].name);
		strncpy(threads[id].name, nm, sizeof threads[id].name - 1);
	}
	names_dirty = 1;
}

void sys_trace_thread_abort_user(struct k_thread *t)
{
	uint8_t id = tid(t);
	if (id < nthreads)
		threads[id].exited = 1;
}

void sys_trace_thread_suspend_user(struct k_thread *t)
{
	uint8_t c = CPU(), id = tid(t);
	if (t == k_current_get()) {
		pending[c].task = id;
		pending[c].state = SCOPE_ST_STOPPED;
		pending[c].kind = SCOPE_BLK_NONE;
	} else if (id < nthreads) {
		threads[id].state = SCOPE_ST_STOPPED;
	}
}

void sys_trace_thread_switched_out_user(void)
{
	out_task[CPU()] = tid(k_current_get());
}

void sys_trace_thread_switched_in_user(void)
{
	uint8_t c = CPU(), from = out_task[c], to = tid(k_current_get());
	uint32_t arg = SCOPE_ST_READY;              /* preempted, unless it said why it stops */
	if (from < nthreads && threads[from].exited)
		arg = SCOPE_ST_EXITED;
	else if (from != SCOPE_NONE && pending[c].task == from)
		arg = pending[c].state | (uint32_t)pending[c].kind << 8 | (uint32_t)pending[c].obj << 16;
	pending[c].task = SCOPE_NONE;
	if (from == to || !ready)
		return;
	k_spinlock_key_t key = k_spin_lock(&lock);   /* the clock is read under the lock only */
	uint64_t now = now_cycles();
	k_spin_unlock(&lock, key);
	if (from < nthreads) {
		threads[from].run += now - threads[from].from;
		threads[from].state = (uint8_t)(arg & 0xFF);
	}
	if (to < nthreads) {
		threads[to].from = now;
		threads[to].state = SCOPE_ST_RUNNING;
	}
	put(TEV_SWITCH, from, to, arg);
	out_task[c] = to;
}

void sys_trace_thread_sched_ready_user(struct k_thread *t)
{
	uint8_t id = tid(t);
	if (id < nthreads && threads[id].state != SCOPE_ST_RUNNING)
		threads[id].state = SCOPE_ST_READY;
	put(TEV_WAKE, id, 0, 0);
}

void sys_trace_thread_pend_user(struct k_thread *t)
{
	uint8_t c = CPU(), id = tid(t);
	if (pending[c].task != id) {                /* no object hook said what: a wait */
		pending[c].task = id;
		pending[c].state = SCOPE_ST_RECV;
		pending[c].kind = SCOPE_BLK_NONE;
		pending[c].obj = 0;
	}
}

void sys_trace_thread_priority_set_user(struct k_thread *t, int prio)
{
	uint8_t id = tid(t);
	if (id >= nthreads)
		return;
	uint8_t old = threads[id].prio, p = PRIO(prio);
	threads[id].prio = p;
	if (p != old)
		put(TEV_PRIO, id, p, old);
}

/* interrupts: the number from the CPU where we know how. Cortex-M: the
 * exception number (15 SysTick, 16 + n the IRQ n); native_sim: its IRQ */
static uint16_t irq_now(void)
{
#if defined(CONFIG_CPU_CORTEX_M)
	uint32_t ipsr;
	__asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
	return (uint16_t)(ipsr & 0x1FF);
#elif defined(CONFIG_ARCH_POSIX)
	extern int posix_get_current_irq(void);
	int n = posix_get_current_irq();
	return (uint16_t)(n < 0 ? 0 : n);
#else
	return 0;
#endif
}

static uint16_t irq_stack[CONFIG_MP_MAX_NUM_CPUS][4];

void sys_trace_isr_enter_user(void)
{
	uint8_t c = CPU();
	uint16_t n = irq_now();
	if (irq_depth[c] < 4)
		irq_stack[c][irq_depth[c]] = n;
	irq_depth[c]++;
	put(TEV_IRQ, out_task[c], 0, n);
}

void sys_trace_isr_exit_user(void)
{
	uint8_t c = CPU();
	uint16_t n = irq_depth[c] && irq_depth[c] <= 4 ? irq_stack[c][irq_depth[c] - 1] : irq_now();
	if (irq_depth[c])
		irq_depth[c]--;
	put(TEV_IRQ_END, out_task[c], 0, n);
}

/* ---- user events */
struct irq_rec { uint16_t id; char name[14]; };
static struct irq_rec irqs[MAX_IRQS];
static uint8_t nirqs;

void scope_isr_name(uint8_t irq, const char *name)
{
	if (nirqs >= MAX_IRQS)
		return;
	irqs[nirqs].id = irq;
	strncpy(irqs[nirqs].name, name, sizeof irqs[nirqs].name - 1);
	nirqs++;
	objs_dirty = 1;
}

void scope_user(uint8_t channel, uint32_t value) { put(TEV_USER, me(), channel, value); }

static void text(uint8_t flags, const char *s)
{
	uint8_t who = me();
	size_t n = strlen(s);
	for (size_t off = 0; off <= n; off += 4) {
		uint32_t w = 0;
		for (size_t k = 0; k < 4 && off + k <= n; k++)
			w |= (uint32_t)(uint8_t)s[off + k] << (8 * k);
		put(TEV_USTR, who, (uint8_t)(flags | (off ? 0 : TSTR_FIRST)), w);
	}
}

void scope_print(uint8_t channel, const char *s) { text(channel & 0x3F, s); }
void scope_state(uint8_t machine, const char *s) { text((machine & 0x3F) | TSTR_STATE, s); }

void scope_printf(uint8_t channel, const char *fmt, ...)
{
	char buf[96];
	va_list ap;
	va_start(ap, fmt);
	vsnprintk(buf, sizeof buf, fmt, ap);
	va_end(ap);
	text(channel & 0x3F, buf);
}

uint32_t scope_lost(void) { return r_lost; }

/* ---- the writer thread */
#define SZ_EVENTS   (24 + BATCH * SCOPE_EV_MAX)
#define SZ_HELLO    (16 + 20 * MAX_T)
#define SZ_OBJECTS  (4 + 17 * MAX_O + 16 * MAX_IRQS)
#define SZ_STATS    (16 + (int)sizeof(struct scope_task) * MAX_T)
#define MAX2(a, b)  ((a) > (b) ? (a) : (b))
static uint8_t frame[MAX2(MAX2(SZ_EVENTS, SZ_HELLO), MAX2(SZ_OBJECTS, SZ_STATS)) + 16];
static uint8_t wire[sizeof frame + sizeof frame / 254 + 4];
static struct scope_ev batch[BATCH];
static uint32_t send_us;
static const struct device *const uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static void send(const uint8_t *f, unsigned n)
{
	uint64_t t0 = k_cycle_get_64();
	unsigned w = scope_wire(f, n, wire);
	for (unsigned i = 0; i < w; i++)
		uart_poll_out(uart, wire[i]);
	send_us += (uint32_t)k_cyc_to_us_floor64(k_cycle_get_64() - t0);
}

static void send_hello(int repeat)
{
	memset(frame, 0, 16 + MAX_T * 20);
	frame[0] = 'H';
	frame[1] = SCOPE_VERSION;
	frame[2] = CONFIG_MP_MAX_NUM_CPUS;
	frame[3] = nthreads;
	frame[4] = (uint8_t)repeat;
	frame[5] = SCOPE_OS_ZEPHYR;
	scope_put64(frame + 8, sys_clock_hw_cycles_per_sec());
	for (uint8_t i = 0; i < nthreads; i++) {
		uint8_t *t = frame + 16 + i * 20;
		const char *nm = k_thread_name_get(threads[i].t);
		t[0] = i;
		t[1] = threads[i].base = PRIO(threads[i].t->base.prio);
		if (nm && *nm)
			strncpy((char *)t + 4, nm, 16);
		else
			snprintk((char *)t + 4, 16, "thread%u", i);
	}
	send(frame, 16 + nthreads * 20u);
}

static void send_objects(void)
{
	unsigned n = 4 + (nobjs + nirqs) * 16u + nobjs;
	memset(frame, 0, n);
	frame[0] = 'O';
	frame[2] = nobjs;
	frame[3] = nirqs;
	for (uint8_t i = 0; i < nobjs; i++)
		memcpy(frame + 4 + i * 16, objs[i].name, 15);
	for (uint8_t i = 0; i < nirqs; i++) {
		uint8_t *p = frame + 4 + (nobjs + i) * 16;
		scope_put16(p, irqs[i].id);
		memcpy(p + 2, irqs[i].name, 13);
	}
	for (uint8_t i = 0; i < nobjs; i++)
		frame[4 + (nobjs + nirqs) * 16 + i] = objs[i].kind == 0xFF ? 0 : objs[i].kind;
	send(frame, n);
}

static void send_stats(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint64_t now = now_cycles();
	k_spin_unlock(&lock, key);
	memset(frame, 0, 16);
	frame[0] = 'S';
	scope_put64(frame + 1, k_cyc_to_us_floor64(now - t_start));
	frame[9] = nthreads;
	frame[10] = sizeof(struct scope_task);
	scope_put32(frame + 12, send_us);
	for (uint8_t i = 0; i < nthreads; i++) {
		struct thread_rec *t = &threads[i];
		uint64_t run = t->run + (t->state == SCOPE_ST_RUNNING ? now - t->from : 0);
		struct scope_task st = { i, t->exited ? SCOPE_ST_EXITED : t->state, t->prio, t->base, 0,
					 k_cyc_to_us_floor64(run), 0, 0, 0 };
#ifdef CONFIG_THREAD_STACK_INFO
		st.stack_size = (uint32_t)t->t->stack_info.size;
#ifdef CONFIG_INIT_STACKS
		size_t unused;
		if (!t->exited && k_thread_stack_space_get(t->t, &unused) == 0)
			st.stack_used = (uint32_t)(st.stack_size - unused);
#endif
#endif
		memcpy(frame + 16 + i * sizeof st, &st, sizeof st);
	}
	send(frame, 16 + nthreads * (unsigned)sizeof(struct scope_task));
}

__attribute__((unused)) static void writer(void *p1, void *p2, void *p3)   /* none in a flight recorder */
{
	uint64_t seq = 0;
	uint32_t lost_sent = 0;
	k_thread_name_set(k_current_get(), "tracer");
	for (unsigned tick = 0;; tick++) {
		if (names_dirty || tick % (1000 / CONFIG_GHAZNI_SCOPE_PERIOD_MS) == 0) {
			int repeat = !names_dirty || seq;
			names_dirty = 0;
			send_hello(repeat);
		}
		if (objs_dirty || tick % (1000 / CONFIG_GHAZNI_SCOPE_PERIOD_MS) == 0) {
			objs_dirty = 0;
			send_objects();
		}
		uint32_t upto = r_head;                 /* what is there now (sending makes more) */
		for (;;) {
			uint32_t n = 0;
			k_spinlock_key_t key = k_spin_lock(&lock);
			while (n < BATCH && r_tail != upto)
				batch[n++] = ring[r_tail++ % RING_N];
			uint32_t lost = r_lost;
			k_spin_unlock(&lock, key);
			if (!n)
				break;
			send(frame, scope_frame_events(frame, seq + (lost - lost_sent), batch, n, lost - lost_sent));
			seq += n + (lost - lost_sent);
			lost_sent = lost;
		}
		if (tick % (100 / CONFIG_GHAZNI_SCOPE_PERIOD_MS) == 0)
			send_stats();
		k_sleep(K_MSEC(CONFIG_GHAZNI_SCOPE_PERIOD_MS));
	}
}

#ifndef CONFIG_GHAZNI_SCOPE_SNAPSHOT            /* flight recorder: nothing is sent */
K_THREAD_DEFINE(scope_tracer, 2048, writer, NULL, NULL, NULL, CONFIG_GHAZNI_SCOPE_PRIORITY, 0, 0);
#endif

/* ---- snapshot: what a debugger reads to see the last events without the
 * stream (ghazni-scope --snapshot-gdb; the same block as the FreeRTOS
 * recorder's). The ring keeps what it sent until it wraps. One ring for
 * all CPUs: flags bit 1, and the CPU count in r1. */
#define P_(x) ((uintptr_t)(x))
struct scope_snap_desc {
	char magic[8];
	uint8_t ver, ptr_size, ncores, os;
	uint32_t ring_n;
	uint64_t hz;
	uint16_t task_size, task_name, task_prio, task_base, obj_size, obj_name, obj_kind,
		 irq_size, irq_name, flags, r1, r2;
	uintptr_t ring, head, tail, lost, tasks, ntasks, objs, nobjs, irqs, nirqs;
};
__attribute__((used)) struct scope_snap_desc scope_snap = {
	{ 'G', 'Z', 'S', 'N', 'A', 'P', 0, 1 }, 1, sizeof(void *), 1, SCOPE_OS_ZEPHYR,
	RING_N, 0,
	sizeof(struct thread_rec), offsetof(struct thread_rec, name), offsetof(struct thread_rec, prio),
	offsetof(struct thread_rec, base), sizeof(objs[0]), offsetof(__typeof__(objs[0]), name),
	offsetof(__typeof__(objs[0]), kind), sizeof(struct irq_rec), offsetof(struct irq_rec, name),
	2 | (IS_ENABLED(CONFIG_GHAZNI_SCOPE_SNAPSHOT) ? 1 : 0), CONFIG_MP_MAX_NUM_CPUS, 0,
	P_(ring), P_(&r_head), P_(&r_tail), P_(&r_lost), P_(threads), P_(&nthreads), P_(objs), P_(&nobjs),
	P_(irqs), P_(&nirqs),
};

static int scope_start(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	t_start = now_cycles();
	k_spin_unlock(&lock, key);
	scope_snap.hz = sys_clock_hw_cycles_per_sec();
	for (int c = 0; c < CONFIG_MP_MAX_NUM_CPUS; c++) {
		pending[c].task = SCOPE_NONE;
		out_task[c] = SCOPE_NONE;
	}
	ready = true;
	return 0;
}
/* after the system clock driver (PRE_KERNEL_2, CONFIG_SYSTEM_CLOCK_INIT_PRIORITY) */
SYS_INIT(scope_start, PRE_KERNEL_2, 99);
