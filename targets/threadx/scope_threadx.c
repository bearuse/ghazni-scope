/* Ghazni Scope recorder for Eclipse ThreadX (docs/THREADX.md).
 *
 * ThreadX calls in here from three places (scope_threadx.h):
 *   - the port, around every context switch (_tx_execution_thread_exit /
 *     _enter) and interrupt (_tx_execution_isr_enter / _exit);
 *   - its in-line trace points (TX_TRACE_IN_LINE_INSERT): a thread made
 *     ready, a semaphore, mutex, queue, event flags or block pool call, a
 *     priority change, a byte pool release, an application timer created
 *     (its callback then goes through the recorder: the expiry);
 *   - the byte pool's allocate extension.
 * Each puts 16-byte events into a RAM ring with interrupts masked; nothing
 * else happens in the kernel's paths. A thread named "tracer" at the
 * lowest priority drains the ring every SCOPE_PERIOD_MS into compact 'D'
 * frames, sends the thread and object names when they change (and once a
 * second) and per-thread statistics every 100 ms, through
 * scope_port_write(). When the ring is full events are dropped and
 * counted; the next frame says how many.
 *
 * Threads and objects are found by their address the first time the
 * recorder sees them (no hook at creation needed; threads created before
 * scope_init are found too); the names are ThreadX's own.
 *
 * Priorities: ThreadX's 0 is the most urgent. The stream carries 127 -
 * priority (higher = more urgent, as for the other systems); the viewer
 * shows ThreadX's own numbers.
 *
 * One CPU (ThreadX SMP is not supported yet).
 *
 * MIT License - see LICENSE. */
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include "tx_api.h"
#include "tx_thread.h"
#include "tx_trace.h"
#include "scope_threadx.h"
#include "scope_proto.h"
#include "scope_encode.h"
#include "scope_port.h"

#if !defined(TX_ENABLE_EVENT_TRACE) || !defined(TX_ENABLE_EXECUTION_CHANGE_NOTIFY)
#error "Ghazni Scope needs TX_ENABLE_EVENT_TRACE and TX_ENABLE_EXECUTION_CHANGE_NOTIFY (docs/THREADX.md)"
#endif

#ifndef SCOPE_RING_EVENTS
#define SCOPE_RING_EVENTS   2048        /* power of two; 32 KiB */
#endif
#ifndef SCOPE_MAX_TASKS
#define SCOPE_MAX_TASKS     32
#endif
#ifndef SCOPE_MAX_OBJECTS
#define SCOPE_MAX_OBJECTS   32
#endif
#ifndef SCOPE_MAX_IRQS
#define SCOPE_MAX_IRQS      8
#endif
#ifndef SCOPE_SNAPSHOT
#define SCOPE_SNAPSHOT      0           /* 1: no tracer thread, no stream; the ring keeps the
                                           newest events for a debugger (--snapshot-gdb) */
#endif
#ifndef SCOPE_PERIOD_MS
#define SCOPE_PERIOD_MS     10
#endif
#ifndef SCOPE_TASK_PRIO
#define SCOPE_TASK_PRIO     ( TX_MAX_PRIORITIES - 1 )
#endif
#ifndef SCOPE_TASK_STACK
#define SCOPE_TASK_STACK    2048
#endif
#define BATCH 64
#define PRIO(p) ( ( uint8_t ) ( 127u - ( p ) ) )     /* the stream's priorities */

/* ---- interrupts masked (PRIMASK) around the ring; nests */
static inline uint32_t irq_save(void)
{
    uint32_t m;
    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m) :: "memory");
    return m;
}

static inline void irq_restore(uint32_t m)
{
    __asm__ volatile("msr primask, %0" :: "r"(m) : "memory");
}

static inline uint32_t ipsr(void)
{
    uint32_t v;
    __asm__ volatile("mrs %0, ipsr" : "=r"(v));
    return v;
}

/* ---- the ring */
static struct scope_ev ring[SCOPE_RING_EVENTS];
static volatile uint32_t r_head, r_tail, r_lost;

static void put(uint8_t type, uint8_t a, uint8_t b, uint32_t arg)
{
    uint32_t m = irq_save();
    uint32_t h = r_head;
    if (h - r_tail >= SCOPE_RING_EVENTS) {
#if SCOPE_SNAPSHOT
        r_tail = h - SCOPE_RING_EVENTS + 1;     /* flight recorder: the oldest goes */
        goto write;
#endif
        r_lost++;
    } else {
#if SCOPE_SNAPSHOT
    write:;
#endif
        struct scope_ev *e = &ring[h % SCOPE_RING_EVENTS];
        e->tick = scope_port_time();
        e->type = type;
        e->cpu = 0;
        e->a = a;
        e->b = b;
        e->arg = arg;
        __asm__ volatile("" ::: "memory");      /* the event before the head */
        r_head = h + 1;
    }
    irq_restore(m);
}

/* ---- threads: found by address the first time they are seen */
struct task_rec {
    TX_THREAD *tcb;
    char name[16];
    uint8_t prio, base, state, used;    /* prio, base: the stream's (127 - ThreadX's) */
    uint32_t stack_size;
    uint64_t run_ticks, run_from;
};
static struct task_rec tasks[SCOPE_MAX_TASKS];
static uint8_t ntasks;
static volatile uint8_t names_dirty = 1, objs_dirty = 1;

static void copy_name(char *dst, const char *src)
{
    memset(dst, 0, 16);
    if (src)
        strncpy(dst, src, 15);
}

static uint8_t tid(TX_THREAD *t)
{
    if (!t)
        return SCOPE_IDLE;              /* no thread: ThreadX waits in its scheduler */
    for (uint8_t i = 0; i < ntasks; i++)
        if (tasks[i].tcb == t)
            return i;
    uint32_t m = irq_save();            /* new: the first time we see it */
    uint8_t id = SCOPE_NONE;
    if (ntasks < SCOPE_MAX_TASKS) {
        struct task_rec *r = &tasks[ntasks];
        r->tcb = t;
        copy_name(r->name, t->tx_thread_name);
        r->prio = PRIO(t->tx_thread_priority);
        r->base = PRIO(t->tx_thread_user_priority);
        r->state = SCOPE_ST_READY;
        r->used = 1;
        r->stack_size = (uint32_t)t->tx_thread_stack_size;
        id = ntasks++;
        names_dirty = 1;
    }
    irq_restore(m);
    return id;
}

/* the thread that calls (nobody in an interrupt or before the scheduler) */
static uint8_t me(void)
{
    if (ipsr() || _tx_thread_system_state)
        return SCOPE_NONE;
    TX_THREAD *t = _tx_thread_current_ptr;
    return t ? tid(t) : SCOPE_NONE;
}

/* a priority ThreadX changed without telling (inheritance through a mutex,
   tx_thread_priority_change): seen when the thread switches or wakes */
static void sync_prio(uint8_t id, TX_THREAD *t)
{
    if (id >= ntasks)
        return;
    uint8_t p = PRIO(t->tx_thread_priority), b = PRIO(t->tx_thread_user_priority);
    if (p != tasks[id].prio) {
        put(TEV_PRIO, id, p, tasks[id].prio);
        tasks[id].prio = p;
    }
    tasks[id].base = b;
}

/* ---- objects: semaphores, mutexes, queues, event flags groups */
struct obj_rec {
    void *handle;
    char name[16];
    uint8_t kind;
};
static struct obj_rec objs[SCOPE_MAX_OBJECTS];
static uint8_t nobjs;

#define H_BLOCKPOOL 0x80                /* oid(): a block pool, shown as a count (free blocks) */

static uint8_t oid(void *h, uint8_t kind)
{
    if (!h)
        return SCOPE_NONE;
    for (uint8_t i = 0; i < nobjs; i++)
        if (objs[i].handle == h)
            return i;
    uint32_t m = irq_save();
    uint8_t id = SCOPE_NONE;
    if (nobjs < SCOPE_MAX_OBJECTS) {
        struct obj_rec *o = &objs[nobjs];
        const char *nm = 0;
        switch (kind) {
        case SCOPE_OBJ_SEMAPHORE: nm = ((TX_SEMAPHORE *)h)->tx_semaphore_name; break;
        case SCOPE_OBJ_MUTEX:     nm = ((TX_MUTEX *)h)->tx_mutex_name; break;
        case SCOPE_OBJ_QUEUE:     nm = ((TX_QUEUE *)h)->tx_queue_name; break;
        case SCOPE_OBJ_EVGROUP:   nm = ((TX_EVENT_FLAGS_GROUP *)h)->tx_event_flags_group_name; break;
        case SCOPE_OBJ_TIMER:     nm = ((TX_TIMER *)h)->tx_timer_name; break;
        case H_BLOCKPOOL:         nm = ((TX_BLOCK_POOL *)h)->tx_block_pool_name; break;
        }
        static const char *const pre[] = { "ev", "mtx", "sem", "q", "flags", "tmr" };
        const char *prefix = kind == H_BLOCKPOOL ? "pool" : pre[kind < 6 ? kind : 0];
        if (kind == H_BLOCKPOOL)
            kind = SCOPE_OBJ_SEMAPHORE;
        o->handle = h;
        o->kind = kind;
        copy_name(o->name, nm);
        if (!o->name[0]) {              /* no name: kind and number */
            unsigned n = nobjs, i = 0;
            for (const char *p = prefix; *p; p++)
                o->name[i++] = *p;
            if (n >= 10)
                o->name[i++] = (char)('0' + n / 10);
            o->name[i++] = (char)('0' + n % 10);
        }
        id = nobjs++;
        objs_dirty = 1;
    }
    irq_restore(m);
    return id;
}

void scope_name_object(void *object, const char *name)
{
    for (uint8_t i = 0; i < nobjs; i++)
        if (objs[i].handle == object) {
            copy_name(objs[i].name, name);
            objs_dirty = 1;
        }
}

/* what a suspended thread waits on, from its own control block: state
   (SCOPE_ST_*) | SCOPE_BLK_* << 8 | object << 16 */
static uint32_t why(TX_THREAD *t)
{
    void *cb = t->tx_thread_suspend_control_block;
    uint8_t o = SCOPE_NONE, st;
    switch (t->tx_thread_state) {
    case TX_READY:
    case TX_PRIORITY_CHANGE: return SCOPE_ST_READY;         /* preempted */
    case TX_COMPLETED:
    case TX_TERMINATED:     return SCOPE_ST_EXITED;
    case TX_SUSPENDED:      return SCOPE_ST_STOPPED;
    case TX_SLEEP:          return SCOPE_ST_SLEEP;
    case TX_SEMAPHORE_SUSP: st = SCOPE_ST_RECV; o = oid(cb, SCOPE_OBJ_SEMAPHORE); break;
    case TX_MUTEX_SUSP:     st = SCOPE_ST_RECV; o = oid(cb, SCOPE_OBJ_MUTEX); break;
    case TX_EVENT_FLAG:     st = SCOPE_ST_WAIT; o = oid(cb, SCOPE_OBJ_EVGROUP); break;
    case TX_QUEUE_SUSP:                 /* empty: a receiver; full: a sender */
        st = cb && ((TX_QUEUE *)cb)->tx_queue_enqueued == 0 ? SCOPE_ST_RECV : SCOPE_ST_SEND;
        o = oid(cb, SCOPE_OBJ_QUEUE);
        break;
    case TX_BLOCK_MEMORY:   st = SCOPE_ST_RECV; o = oid(cb, H_BLOCKPOOL); break;
    default:                st = SCOPE_ST_RECV; break;      /* the byte pool, a driver, ... */
    }
    return o == SCOPE_NONE ? st : st | (uint32_t)SCOPE_BLK_OBJECT << 8 | (uint32_t)o << 16;
}

/* ---- context switches (the port, in PendSV, interrupts masked) */
static uint8_t out_task = SCOPE_NONE;   /* running now (SCOPE_IDLE: the scheduler waits) */
static uint8_t sw_pending;              /* the exit hook saw a thread stop: the enter hook */
static uint32_t sw_arg;                 /* says who comes next */

static void switch_to(uint8_t to, uint32_t arg)
{
    uint8_t from = out_task;
    if (from == to)
        return;                         /* the scheduler kept it */
    uint64_t now = scope_port_time();
    if (from < ntasks) {
        tasks[from].run_ticks += now - tasks[from].run_from;
        tasks[from].state = (uint8_t)(arg & 0xFF);
    }
    if (to < ntasks) {
        tasks[to].run_from = now;
        tasks[to].state = SCOPE_ST_RUNNING;
    }
    put(TEV_SWITCH, from, to, arg);
    out_task = to;
}

void _tx_execution_initialize(void) {}   /* tx_kernel_enter calls it; nothing to do */

void _tx_execution_thread_exit(void)
{
    TX_THREAD *t = _tx_thread_current_ptr;
    if (!t)
        return;                         /* from the scheduler's wait: nothing ran */
    uint8_t id = tid(t);
    sync_prio(id, t);
    sw_arg = why(t);
    sw_pending = 1;
    if (!_tx_thread_execute_ptr) {      /* nothing else is ready: the CPU idles now */
        sw_pending = 0;
        switch_to(SCOPE_IDLE, sw_arg);
    }
}

void _tx_execution_thread_enter(void)
{
    TX_THREAD *t = _tx_thread_current_ptr;
    uint8_t to = tid(t);
    sync_prio(to, t);
    switch_to(to, sw_pending ? sw_arg : SCOPE_ST_READY);
    sw_pending = 0;
}

/* ---- interrupts: the exception number (IPSR) */
struct irq_rec { uint16_t id; char name[14]; };
static struct irq_rec irqs[SCOPE_MAX_IRQS] = { { 15, "SysTick" } };
static uint8_t nirqs = 1;

void _tx_execution_isr_enter(void) { put(TEV_IRQ, out_task, 0, ipsr()); }
void _tx_execution_isr_exit(void) { put(TEV_IRQ_END, out_task, 0, ipsr()); }

void scope_isr_name(uint16_t exception, const char *name)
{
    uint8_t i = 0;
    while (i < nirqs && irqs[i].id != exception)
        i++;
    if (i == nirqs) {
        if (nirqs >= SCOPE_MAX_IRQS)
            return;
        nirqs++;
    }
    irqs[i].id = exception;
    memset(irqs[i].name, 0, sizeof irqs[i].name);
    strncpy(irqs[i].name, name, sizeof irqs[i].name - 1);
    objs_dirty = 1;
}

/* ---- ThreadX's trace points (TX_TRACE_IN_LINE_INSERT): called at the start
 * of each service, before it acts, so whether a call succeeds at once is
 * worked out from the object as it is; a call that waits is finished by
 * whoever resumes the thread (TX_TRACE_THREAD_RESUME below) */
static void resumed(TX_THREAD *t, unsigned long prev_state)
{
    uint8_t id = tid(t);
    if (prev_state == TX_READY || id == SCOPE_NONE)
        return;                         /* already ready: nothing happens */
    if (prev_state == TX_PRIORITY_CHANGE)
        return;                         /* not a wake-up: ThreadX takes a ready thread off and
                                           puts it back to change its priority (a mutex's
                                           inheritance); the new priority is seen when it runs */
    void *cb = t->tx_thread_suspend_control_block;
    int ok = t->tx_thread_suspend_status == TX_SUCCESS;
    uint8_t o;
    if (id < ntasks && tasks[id].state != SCOPE_ST_RUNNING)
        tasks[id].state = SCOPE_ST_READY;
    put(TEV_WAKE, id, 0, 0);            /* right after the signal that woke it (the viewer's
                                           who-woke-whom); then what it got */
    switch (prev_state) {
    case TX_SEMAPHORE_SUSP:
        if (ok && (o = oid(cb, SCOPE_OBJ_SEMAPHORE)) != SCOPE_NONE)
            put(TEV_TAKE, id, o, (uint32_t)((TX_SEMAPHORE *)cb)->tx_semaphore_count);
        break;
    case TX_MUTEX_SUSP:
        if (ok && (o = oid(cb, SCOPE_OBJ_MUTEX)) != SCOPE_NONE)
            put(TEV_TAKE, id, o, 0);
        break;
    case TX_EVENT_FLAG:
        if (ok && (o = oid(cb, SCOPE_OBJ_EVGROUP)) != SCOPE_NONE)
            put(TEV_TAKE, id, o, (uint32_t)t->tx_thread_suspend_info);
        break;
    case TX_QUEUE_SUSP:
        /* a receiver got a message straight from a sender (the queue stays
           empty); a sender's message went in after a receive (it stays full) */
        if (ok && (o = oid(cb, SCOPE_OBJ_QUEUE)) != SCOPE_NONE) {
            TX_QUEUE *q = (TX_QUEUE *)cb;
            put(q->tx_queue_available_storage == 0 ? TEV_SIGNAL : TEV_TAKE, id, o, (uint32_t)q->tx_queue_enqueued);
        }
        break;
    case TX_BLOCK_MEMORY:               /* a released block went straight to it */
        if (ok && (o = oid(cb, H_BLOCKPOOL)) != SCOPE_NONE)
            put(TEV_TAKE, id, o, (uint32_t)((TX_BLOCK_POOL *)cb)->tx_block_pool_available);
        break;
    default:
        ok = 1;                         /* sleep, suspend: no object */
        break;
    }
    if (!ok)
        put(TEV_TIMEOUT, id, 0, 0);     /* timed out or aborted */
    sync_prio(id, t);
}

/* ---- application timers: ThreadX has no trace point at an expiry, so each
 * timer's callback goes through here (set up when the timer is created, its
 * own function and argument kept): the expiry is a signal of the timer
 * object, and the callback runs right after, in ThreadX's timer thread */
#ifndef SCOPE_MAX_TIMERS
#define SCOPE_MAX_TIMERS 16
#endif
static struct { TX_TIMER *timer; VOID (*fn)(ULONG); ULONG arg; } timers[SCOPE_MAX_TIMERS];

static VOID timer_expired(ULONG slot)
{
    if (slot >= SCOPE_MAX_TIMERS || !timers[slot].fn)
        return;
    uint8_t o = oid(timers[slot].timer, SCOPE_OBJ_TIMER);
    if (o != SCOPE_NONE)
        put(TEV_SIGNAL, me(), o, 0);
    timers[slot].fn(timers[slot].arg);
}

static void timer_wrap(TX_TIMER *t)
{
    TX_TIMER_INTERNAL *in = &t->tx_timer_internal;
    if (in->tx_timer_internal_timeout_function == timer_expired)
        return;
    for (ULONG i = 0; i < SCOPE_MAX_TIMERS; i++)
        if (!timers[i].fn) {
            timers[i].timer = t;
            timers[i].fn = in->tx_timer_internal_timeout_function;
            timers[i].arg = in->tx_timer_internal_timeout_param;
            in->tx_timer_internal_timeout_function = timer_expired;
            in->tx_timer_internal_timeout_param = i;
            return;
        }                               /* no slot left: the timer works, unrecorded */
}

static void timer_unwrap(TX_TIMER *t)
{
    for (int i = 0; i < SCOPE_MAX_TIMERS; i++)
        if (timers[i].timer == t)
            timers[i].timer = 0, timers[i].fn = 0;
}

void scope_tx_trace(unsigned long ev, void *a, unsigned long b, unsigned long c, unsigned long d)
{
    uint8_t o;
    switch (ev) {
    case TX_TRACE_THREAD_RESUME:                /* a thread, b its state until now */
        resumed((TX_THREAD *)a, b);
        break;
    case TX_TRACE_THREAD_SUSPEND_API: {         /* tx_thread_suspend of another thread */
        uint8_t id = tid((TX_THREAD *)a);
        if ((TX_THREAD *)a != _tx_thread_current_ptr && id < ntasks)
            tasks[id].state = SCOPE_ST_STOPPED;
        break;
    }
    case TX_TRACE_THREAD_PRIORITY_CHANGE: {     /* b new, c old */
        uint8_t id = tid((TX_THREAD *)a);
        if (id < ntasks && b != c) {
            put(TEV_PRIO, id, PRIO(b), tasks[id].prio);
            tasks[id].prio = tasks[id].base = PRIO(b);
        }
        break;
    }
    case TX_TRACE_SEMAPHORE_GET:                /* b wait option, c count */
        if (c && (o = oid(a, SCOPE_OBJ_SEMAPHORE)) != SCOPE_NONE)
            put(TEV_TAKE, me(), o, (uint32_t)(c - 1));
        break;
    case TX_TRACE_SEMAPHORE_PUT: {              /* b count, c threads waiting */
        if ((o = oid(a, SCOPE_OBJ_SEMAPHORE)) != SCOPE_NONE)
            put(TEV_SIGNAL, me(), o, (uint32_t)(c ? b : b + 1));    /* a waiter gets it */
        break;
    }
    case TX_TRACE_MUTEX_GET:                    /* b wait option, c owner, d times owned */
        if (!c && (o = oid(a, SCOPE_OBJ_MUTEX)) != SCOPE_NONE)
            put(TEV_TAKE, me(), o, 0);          /* free: it is ours (a nested get is not shown) */
        break;
    case TX_TRACE_MUTEX_PUT:                    /* b owner, c times owned */
        if ((TX_THREAD *)b == _tx_thread_current_ptr && c == 1 && (o = oid(a, SCOPE_OBJ_MUTEX)) != SCOPE_NONE)
            put(TEV_SIGNAL, me(), o, 0);
        break;
    case TX_TRACE_QUEUE_SEND:                   /* d messages in it */
    case TX_TRACE_QUEUE_FRONT_SEND: {
        TX_QUEUE *q = (TX_QUEUE *)a;
        if (q->tx_queue_available_storage && (o = oid(a, SCOPE_OBJ_QUEUE)) != SCOPE_NONE)
            /* a receiver waiting: the message goes straight to it */
            put(TEV_SIGNAL, me(), o, (uint32_t)(q->tx_queue_suspended_count && !d ? 0 : d + 1));
        break;
    }
    case TX_TRACE_QUEUE_RECEIVE: {              /* d messages in it */
        TX_QUEUE *q = (TX_QUEUE *)a;
        if (d && (o = oid(a, SCOPE_OBJ_QUEUE)) != SCOPE_NONE)
            /* a sender waiting on a full queue: its message takes the place */
            put(TEV_TAKE, me(), o, (uint32_t)(q->tx_queue_suspended_count && !q->tx_queue_available_storage ? d : d - 1));
        break;
    }
    case TX_TRACE_EVENT_FLAGS_SET:              /* b flags, c TX_OR / TX_AND */
        if ((o = oid(a, SCOPE_OBJ_EVGROUP)) != SCOPE_NONE)
            put(TEV_SIGNAL, me(), o, (uint32_t)(c == TX_AND ? (((TX_EVENT_FLAGS_GROUP *)a)->tx_event_flags_group_current & b) : b));
        break;
    case TX_TRACE_EVENT_FLAGS_GET: {            /* b wanted, c the group's now, d option */
        unsigned long got = b & c;
        if ((d & TX_AND ? got == b : got != 0) && (o = oid(a, SCOPE_OBJ_EVGROUP)) != SCOPE_NONE)
            put(TEV_TAKE, me(), o, (uint32_t)got);
        break;
    }
    case TX_TRACE_BLOCK_ALLOCATE:               /* d blocks free */
        if (d && (o = oid(a, H_BLOCKPOOL)) != SCOPE_NONE)
            put(TEV_TAKE, me(), o, (uint32_t)(d - 1));
        break;
    case TX_TRACE_BLOCK_RELEASE: {              /* c threads waiting: the first gets the block */
        TX_BLOCK_POOL *bp = (TX_BLOCK_POOL *)a;
        if ((o = oid(a, H_BLOCKPOOL)) != SCOPE_NONE)
            put(TEV_SIGNAL, me(), o, (uint32_t)(c ? bp->tx_block_pool_available : bp->tx_block_pool_available + 1));
        break;
    }
    case TX_TRACE_TIMER_CREATE:                 /* the callback goes through timer_expired */
        timer_wrap((TX_TIMER *)a);
        break;
    case TX_TRACE_TIMER_DELETE:
        timer_unwrap((TX_TIMER *)a);
        break;
    case TX_TRACE_BYTE_RELEASE: {               /* b the block */
        uint8_t who = me();
        uint32_t m = irq_save();                /* the two halves back to back */
        put(TEV_HEAP, who, HEAP_FREE, 0);       /* no size here: the viewer knows it */
        put(TEV_HEAP, who, HEAP_FREE | HEAP_ADDR, (uint32_t)b);
        irq_restore(m);
        break;
    }
    default:
        break;
    }
}

void scope_tx_alloc(void *memory, unsigned long size)
{
    uint8_t who = me();
    uint32_t m = irq_save();
    put(TEV_HEAP, who, HEAP_ALLOC, (uint32_t)size);
    put(TEV_HEAP, who, HEAP_ALLOC | HEAP_ADDR, (uint32_t)(uintptr_t)memory);
    irq_restore(m);
}

/* ---- user events */
void scope_user(uint8_t channel, uint32_t value) { put(TEV_USER, me(), channel, value); }

static void text(uint8_t flags, const char *s)
{
    uint8_t who = me();
    size_t n = strlen(s);
    for (size_t off = 0; off <= n; off += 4) {      /* the 0 byte too: the end */
        uint32_t w = 0;
        for (size_t k = 0; k < 4 && off + k <= n; k++)
            w |= (uint32_t)(uint8_t)s[off + k] << (8 * k);
        put(TEV_USTR, who, (uint8_t)(flags | (off ? 0 : TSTR_FIRST)), w);
    }
}

void scope_print(uint8_t channel, const char *s) { text(channel & 0x3F, s); }
void scope_state(uint8_t machine, const char *state) { text((machine & 0x3F) | TSTR_STATE, state); }

void scope_printf(uint8_t channel, const char *fmt, ...)
{
    char buf[128];
    unsigned w = 0;
    va_list ap;
    va_start(ap, fmt);
    for (const char *p = fmt; *p && w < sizeof buf - 12; p++) {     /* %d %u %x %s %c %% */
        if (*p != '%' || !p[1]) {
            buf[w++] = *p;
            continue;
        }
        char c = *++p, tmp[12];
        if (c == 's') {
            for (const char *q = va_arg(ap, const char *); q && *q && w < sizeof buf - 1; q++)
                buf[w++] = *q;
        } else if (c == 'c') {
            buf[w++] = (char)va_arg(ap, int);
        } else if (c == 'd' || c == 'u' || c == 'x') {
            long v = c == 'd' ? va_arg(ap, int) : (long)va_arg(ap, unsigned);
            unsigned long u = v < 0 ? (unsigned long)-v : (unsigned long)v;
            int k = 0;
            do {
                unsigned dg = (unsigned)(u % (c == 'x' ? 16 : 10));
                tmp[k++] = (char)(dg < 10 ? '0' + dg : 'a' + dg - 10);
                u /= c == 'x' ? 16 : 10;
            } while (u && k < 11);
            if (v < 0)
                buf[w++] = '-';
            while (k)
                buf[w++] = tmp[--k];
        } else {
            buf[w++] = c;
        }
    }
    va_end(ap);
    buf[w] = 0;
    text(channel & 0x3F, buf);
}

uint32_t scope_lost(void) { return r_lost; }

static uint64_t t_start;                /* scope_init: uptime is counted from here */

/* ---- the streaming thread (none in a flight recorder) */
#if !SCOPE_SNAPSHOT
#define SZ_EVENTS   ( 24 + BATCH * SCOPE_EV_MAX )
#define SZ_HELLO    ( 16 + 20 * SCOPE_MAX_TASKS )
#define SZ_OBJECTS  ( 4 + 17 * SCOPE_MAX_OBJECTS + 16 * SCOPE_MAX_IRQS )
#define SZ_STATS    ( 16 + ( int ) sizeof( struct scope_task ) * SCOPE_MAX_TASKS )
#define SZ_MAX2( a, b ) ( ( a ) > ( b ) ? ( a ) : ( b ) )
static uint8_t frame[SZ_MAX2( SZ_MAX2( SZ_EVENTS, SZ_HELLO ), SZ_MAX2( SZ_OBJECTS, SZ_STATS ) ) + 16];
static uint8_t wire[sizeof frame + sizeof frame / 254 + 4];
static struct scope_ev batch[BATCH];
static uint32_t send_us;

/* the tracer's own CPU time so far (not the wall clock: at the lowest
   priority it is preempted while it sends, and that time is not Scope's) */
static uint64_t own_ticks(void)
{
    uint8_t id = me();
    if (id >= ntasks)
        return scope_port_time();
    uint32_t m = irq_save();
    uint64_t t = tasks[id].run_ticks + scope_port_time() - tasks[id].run_from;
    irq_restore(m);
    return t;
}

static void send(const uint8_t *f, unsigned n)
{
    uint64_t t0 = own_ticks();
    scope_port_write(wire, scope_wire(f, n, wire));
    send_us += (uint32_t)((own_ticks() - t0) * 1000000u / scope_port_hz());
}

static void send_hello(int repeat)
{
    uint8_t n = ntasks;
    memset(frame, 0, 16 + n * 20u);
    frame[0] = 'H';
    frame[1] = SCOPE_VERSION;
    frame[2] = 1;
    frame[3] = n;
    frame[4] = (uint8_t)repeat;
    frame[5] = SCOPE_OS_THREADX;
    scope_put64(frame + 8, scope_port_hz());
    for (uint8_t i = 0; i < n; i++) {
        uint8_t *t = frame + 16 + i * 20;
        t[0] = i;
        t[1] = tasks[i].base;
        memcpy(t + 4, tasks[i].name, 16);
    }
    send(frame, 16 + n * 20u);
}

static void send_objects(void)
{
    uint8_t no = nobjs, ni = nirqs;
    unsigned n = 4 + (no + ni) * 16u + no;
    memset(frame, 0, n);
    frame[0] = 'O';
    frame[2] = no;
    frame[3] = ni;
    for (uint8_t i = 0; i < no; i++)
        memcpy(frame + 4 + i * 16, objs[i].name, 16);
    for (uint8_t i = 0; i < ni; i++) {
        uint8_t *p = frame + 4 + (no + i) * 16;
        scope_put16(p, irqs[i].id);
        memcpy(p + 2, irqs[i].name, 14);
    }
    for (uint8_t i = 0; i < no; i++)
        frame[4 + (no + ni) * 16 + i] = objs[i].kind;
    send(frame, n);
}

/* how much of a thread's stack was ever used: ThreadX fills new stacks with
   0xEF (unless TX_DISABLE_STACK_FILLING); the stack grows down */
static uint32_t stack_used(TX_THREAD *t)
{
    const uint8_t *lo = (const uint8_t *)t->tx_thread_stack_start, *hi = (const uint8_t *)t->tx_thread_stack_end;
    const uint8_t *p = lo;
    while (p < hi && *p == 0xEF)
        p++;
    return p == lo ? 0 : (uint32_t)(hi - p + 1);   /* nothing filled: unknown */
}

static void send_stats(void)
{
    uint64_t now = scope_port_time(), hz = scope_port_hz();
    uint8_t n = ntasks;
    memset(frame, 0, 16);
    frame[0] = 'S';
    scope_put64(frame + 1, (now - t_start) * 1000000u / hz);
    frame[9] = n;
    frame[10] = sizeof(struct scope_task);
    scope_put32(frame + 12, send_us);
    for (uint8_t i = 0; i < n; i++) {
        struct task_rec *t = &tasks[i];
        uint32_t m = irq_save();
        uint64_t run = t->run_ticks + (t->state == SCOPE_ST_RUNNING ? now - t->run_from : 0);
        irq_restore(m);
        struct scope_task st = { i, t->state, t->prio, t->base, 0, run * 1000000u / hz, 0, t->stack_size, 0 };
        if (t->state != SCOPE_ST_EXITED)
            st.stack_used = stack_used(t->tcb);
        memcpy(frame + 16 + i * sizeof st, &st, sizeof st);
    }
    send(frame, 16 + n * (unsigned)sizeof(struct scope_task));
}

static TX_THREAD tracer;
static ULONG tracer_stack[SCOPE_TASK_STACK / sizeof(ULONG)];

static void scope_thread(ULONG arg)
{
    (void)arg;
    uint64_t seq = 0;
    uint32_t lost_sent = 0;
    unsigned tick = 0;
    ULONG period = (ULONG)(SCOPE_PERIOD_MS * TX_TIMER_TICKS_PER_SECOND / 1000);
    ULONG wake = tx_time_get();
    for (;;) {
        if (names_dirty || tick % (1000 / SCOPE_PERIOD_MS) == 0) {
            int repeat = !names_dirty || seq;
            names_dirty = 0;
            send_hello(repeat);
        }
        if (objs_dirty || tick % (1000 / SCOPE_PERIOD_MS) == 0) {
            objs_dirty = 0;
            send_objects();
        }
        uint32_t upto = r_head;         /* only what is there now */
        for (;;) {
            uint32_t n = 0, t = r_tail;
            __asm__ volatile("" ::: "memory");
            while (n < BATCH && t != upto)
                batch[n++] = ring[t++ % SCOPE_RING_EVENTS];
            if (!n)
                break;
            __asm__ volatile("" ::: "memory");
            r_tail = t;                 /* the consumer's only write */
            uint32_t lost = r_lost;
            send(frame, scope_frame_events(frame, seq + (lost - lost_sent), batch, n, lost - lost_sent));
            seq += n + (lost - lost_sent);
            lost_sent = lost;
        }
        if (++tick % (100 / SCOPE_PERIOD_MS) == 0)
            send_stats();
        wake += period ? period : 1;    /* a fixed rhythm, as vTaskDelayUntil */
        ULONG now = tx_time_get();
        tx_thread_sleep((LONG)(wake - now) > 0 ? wake - now : 1);
        if ((LONG)(wake - now) <= 0)
            wake = tx_time_get();
    }
}
#endif

/* ---- snapshot: what a debugger reads to see the last events without the
 * stream (ghazni-scope --snapshot-gdb), as in the FreeRTOS recorder */
#define P_( x ) ( ( uintptr_t ) ( x ) )
struct scope_snap_desc {
    char magic[8];                      /* "GZSNAP" 0 1: version 1 */
    uint8_t ver, ptr_size, ncores, os;
    uint32_t ring_n;
    uint64_t hz;                        /* set by scope_init */
    uint16_t task_size, task_name, task_prio, task_base, obj_size, obj_name, obj_kind,
             irq_size, irq_name, flags, r1, r2;
    uintptr_t ring, head, tail, lost, tasks, ntasks, objs, nobjs, irqs, nirqs;
};
__attribute__((used)) struct scope_snap_desc scope_snap = {
    { 'G', 'Z', 'S', 'N', 'A', 'P', 0, 1 }, 1, sizeof(void *), 1, SCOPE_OS_THREADX,
    SCOPE_RING_EVENTS, 0,
    sizeof(struct task_rec), offsetof(struct task_rec, name), offsetof(struct task_rec, prio),
    offsetof(struct task_rec, base), sizeof(struct obj_rec), offsetof(struct obj_rec, name),
    offsetof(struct obj_rec, kind), sizeof(struct irq_rec), offsetof(struct irq_rec, name),
    SCOPE_SNAPSHOT, 0, 0,
    P_(ring), P_(&r_head), P_(&r_tail), P_(&r_lost), P_(tasks), P_(&ntasks), P_(objs), P_(&nobjs),
    P_(irqs), P_(&nirqs),
};

void scope_init(void)
{
    t_start = scope_port_time();
    scope_snap.hz = scope_port_hz();
#if !SCOPE_SNAPSHOT                     /* flight recorder only: nothing is sent */
    tx_thread_create(&tracer, "tracer", scope_thread, 0, tracer_stack, sizeof tracer_stack,
                     SCOPE_TASK_PRIO, SCOPE_TASK_PRIO, TX_NO_TIME_SLICE, TX_AUTO_START);
#endif
}
