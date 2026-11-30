/* Ghazni Scope recorder for RT-Thread (docs/RTTHREAD.md).
 *
 * RT-Thread's own hooks feed it (RT_USING_HOOK; scope_init sets them), and
 * nothing in RT-Thread changes:
 *   rt_scheduler_sethook            every switch (from, to)
 *   rt_interrupt_enter / _leave     interrupts (the number: the CPU's, IPSR on Cortex-M)
 *   rt_object_trytake / take / put  semaphores, mutexes, event sets, mailboxes,
 *                                   message queues: what a thread tries (so why it
 *                                   stops), what it got, what was given
 *   rt_thread_resume                a thread made ready
 *   rt_timer_enter / _exit          a timer's callback (the threads' own timers left out)
 *   rt_malloc / rt_free             the heap
 *   rt_mp_alloc / rt_mp_free        memory pools, as counts of free blocks
 * Each puts 16-byte events into a RAM ring with interrupts masked. A thread
 * named "tracer" at the lowest priority drains it every SCOPE_PERIOD_MS into
 * 'D' frames, sends the names when they change (and once a second) and the
 * statistics every 100 ms, through scope_port_write().
 *
 * Why a thread stopped: RT-Thread's hooks do not say what a thread waits on,
 * so the recorder keeps the last object each thread tried (trytake, or put on
 * a full queue or mailbox) and, when the thread is switched out suspended,
 * that is what it waits on; suspended without one: a sleep.
 *
 * Priorities: RT-Thread's 0 is the most urgent: the stream carries 127 -
 * priority (the viewer shows RT-Thread's numbers). One CPU (RT_USING_SMP not
 * supported yet). RT-Thread keeps one function per hook: if something else
 * (SystemView, your code) sets these hooks too, one of you loses them.
 *
 * MIT License - see LICENSE. */
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <rtthread.h>
#include <rthw.h>
#include "scope_rtthread.h"
#include "scope_proto.h"
#include "scope_encode.h"
#include "scope_port.h"

#ifndef RT_USING_HOOK
#error "Ghazni Scope needs RT_USING_HOOK (and RT_HOOK_USING_FUNC_PTR) in rtconfig.h"
#endif
#ifdef RT_USING_SMP
#error "Ghazni Scope: RT_USING_SMP is not supported yet"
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
#define SCOPE_SNAPSHOT      0
#endif
#ifndef SCOPE_PERIOD_MS
#define SCOPE_PERIOD_MS     10
#endif
#ifndef SCOPE_TASK_PRIO
#define SCOPE_TASK_PRIO     ( RT_THREAD_PRIORITY_MAX - 2 )      /* above only the idle thread */
#endif
#ifndef SCOPE_TASK_STACK
#define SCOPE_TASK_STACK    2048
#endif
#define BATCH 64
#define PRIO(p) ( ( uint8_t ) ( 127u - ( p ) ) )     /* the stream's priorities */

static inline uint32_t irq_save(void) { return (uint32_t)rt_hw_interrupt_disable(); }
static inline void irq_restore(uint32_t m) { rt_hw_interrupt_enable((rt_base_t)m); }

/* the interrupt's number: on Cortex-M the exception number (15 SysTick, 16 + IRQ n) */
static inline uint32_t irq_number(void)
{
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_6M__) || defined(__ARM_ARCH_8M_MAIN__)
    uint32_t v;
    __asm__ volatile("mrs %0, ipsr" : "=r"(v));
    return v;
#else
    return 0;
#endif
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
        __asm__ volatile("" ::: "memory");
        r_head = h + 1;
    }
    irq_restore(m);
}

/* ---- threads: found by address the first time they are seen */
struct task_rec {
    rt_thread_t tcb;
    char name[16];
    uint8_t prio, base, state, used;
    uint32_t stack_size;
    uint64_t run_ticks, run_from;
    struct rt_object *wait_obj;         /* the last object it tried: what it waits on if it stops */
    uint8_t wait_state;                 /* SCOPE_ST_RECV, _SEND or _WAIT */
    uint8_t parked;                     /* switched out suspended (not just preempted) */
};
static struct task_rec tasks[SCOPE_MAX_TASKS];
static uint8_t ntasks;
static volatile uint8_t names_dirty = 1, objs_dirty = 1;

static void copy_name(char *dst, const char *src)
{
    memset(dst, 0, 16);
    if (src)
        for (int i = 0; i < 15 && i < RT_NAME_MAX && src[i]; i++)
            dst[i] = src[i];
}

static uint8_t tid(rt_thread_t t)
{
    if (!t)
        return SCOPE_NONE;
    if (t == rt_thread_idle_gethandler())
        return SCOPE_IDLE;              /* the CPU's idle */
    for (uint8_t i = 0; i < ntasks; i++)
        if (tasks[i].tcb == t)
            return i;
    uint32_t m = irq_save();
    uint8_t id = SCOPE_NONE;
    if (ntasks < SCOPE_MAX_TASKS) {
        struct task_rec *r = &tasks[ntasks];
        r->tcb = t;
        copy_name(r->name, t->parent.name);
        r->prio = PRIO(RT_SCHED_PRIV(t).current_priority);
        r->base = PRIO(RT_SCHED_PRIV(t).init_priority);
        r->state = SCOPE_ST_READY;
        r->used = 1;
        r->stack_size = (uint32_t)t->stack_size;
        id = ntasks++;
        names_dirty = 1;
    }
    irq_restore(m);
    return id;
}

static uint8_t me(void)
{
    if (rt_interrupt_get_nest())
        return SCOPE_NONE;              /* an interrupt */
    rt_thread_t t = rt_thread_self();
    return t ? tid(t) : SCOPE_NONE;
}

/* a priority changed without a hook (a mutex's inheritance): seen at switches */
static void sync_prio(uint8_t id, rt_thread_t t)
{
    if (id >= ntasks)
        return;
    uint8_t p = PRIO(RT_SCHED_PRIV(t).current_priority);
    if (p != tasks[id].prio) {
        put(TEV_PRIO, id, p, tasks[id].prio);
        tasks[id].prio = p;
    }
    tasks[id].base = PRIO(RT_SCHED_PRIV(t).init_priority);
}

/* ---- objects */
struct obj_rec {
    void *handle;
    char name[16];
    uint8_t kind;
};
static struct obj_rec objs[SCOPE_MAX_OBJECTS];
static uint8_t nobjs;

static uint8_t kind_of(struct rt_object *o)
{
    switch (rt_object_get_type(o)) {
    case RT_Object_Class_Semaphore:    return SCOPE_OBJ_SEMAPHORE;
    case RT_Object_Class_Mutex:        return SCOPE_OBJ_MUTEX;
    case RT_Object_Class_Event:        return SCOPE_OBJ_EVGROUP;
    case RT_Object_Class_MailBox:
    case RT_Object_Class_MessageQueue: return SCOPE_OBJ_QUEUE;
    case RT_Object_Class_MemPool:      return SCOPE_OBJ_SEMAPHORE;  /* free blocks, a count */
    case RT_Object_Class_Timer:        return SCOPE_OBJ_TIMER;
    default:                           return 0xFF;
    }
}

static uint8_t oid(struct rt_object *h)
{
    if (!h)
        return SCOPE_NONE;
    for (uint8_t i = 0; i < nobjs; i++)
        if (objs[i].handle == h)
            return i;
    uint8_t kind = kind_of(h);
    if (kind == 0xFF)
        return SCOPE_NONE;
    uint32_t m = irq_save();
    uint8_t id = SCOPE_NONE;
    if (nobjs < SCOPE_MAX_OBJECTS) {
        struct obj_rec *o = &objs[nobjs];
        o->handle = h;
        o->kind = kind;
        copy_name(o->name, h->name);
        if (!o->name[0]) {
            o->name[0] = 'o';
            o->name[1] = (char)('0' + nobjs / 10);
            o->name[2] = (char)('0' + nobjs % 10);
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
            memset(objs[i].name, 0, 16);
            strncpy(objs[i].name, name, 15);
            objs_dirty = 1;
        }
}

/* what an object holds now (its count, messages, free blocks) */
static uint32_t level(struct rt_object *o)
{
    switch (rt_object_get_type(o)) {
    case RT_Object_Class_Semaphore:    return ((struct rt_semaphore *)o)->value;
    case RT_Object_Class_MailBox:      return ((struct rt_mailbox *)o)->entry;
    case RT_Object_Class_MessageQueue: return ((struct rt_messagequeue *)o)->entry;
    case RT_Object_Class_MemPool:      return (uint32_t)((struct rt_mempool *)o)->block_free_count;
    default:                           return 0;
    }
}

/* waiters on an IPC object (its suspend list): the next given goes to one */
static int has_waiters(struct rt_object *o)
{
    switch (rt_object_get_type(o)) {
    case RT_Object_Class_Semaphore:
    case RT_Object_Class_Mutex:
    case RT_Object_Class_Event:
    case RT_Object_Class_MailBox:
    case RT_Object_Class_MessageQueue:
        return !rt_list_isempty(&((struct rt_ipc_object *)o)->suspend_thread);
    default:
        return 0;
    }
}

/* the thread a give wakes: the first on the object's suspend list */
static rt_thread_t first_waiter(struct rt_object *o)
{
    if (!has_waiters(o))
        return RT_NULL;
    return RT_THREAD_LIST_NODE_ENTRY(((struct rt_ipc_object *)o)->suspend_thread.next);
}

static int is_full(struct rt_object *o)
{
    switch (rt_object_get_type(o)) {
    case RT_Object_Class_MailBox: {
        struct rt_mailbox *mb = (struct rt_mailbox *)o;
        return mb->entry >= mb->size;
    }
    case RT_Object_Class_MessageQueue:
        return ((struct rt_messagequeue *)o)->msg_queue_free == RT_NULL;
    default:
        return 0;
    }
}

/* ---- the hooks */
static uint8_t out_task = SCOPE_NONE;

static uint32_t why(rt_thread_t t, uint8_t id)
{
    uint8_t stat = RT_SCHED_CTX(t).stat & RT_THREAD_STAT_MASK;
    if (stat == RT_THREAD_CLOSE)
        return SCOPE_ST_EXITED;
    if (!(stat & RT_THREAD_SUSPEND_MASK))
        return SCOPE_ST_READY;          /* preempted */
    if (id >= ntasks || !tasks[id].wait_obj)
        return SCOPE_ST_SLEEP;          /* rt_thread_delay / mdelay, or suspended */
    uint8_t o = oid(tasks[id].wait_obj);
    uint32_t st = tasks[id].wait_state;
    return o == SCOPE_NONE ? st : st | (uint32_t)SCOPE_BLK_OBJECT << 8 | (uint32_t)o << 16;
}

static void on_switch(rt_thread_t from, rt_thread_t to)
{
    uint8_t f = tid(from), t = tid(to);
    uint32_t arg = f == SCOPE_IDLE || f == SCOPE_NONE ? SCOPE_ST_READY : why(from, f);
    if (f < ntasks)
        sync_prio(f, from);
    if (t < ntasks)
        sync_prio(t, to);
    if (f == t)
        return;
    uint64_t now = scope_port_time();
    if (f < ntasks) {
        tasks[f].run_ticks += now - tasks[f].run_from;
        tasks[f].state = (uint8_t)(arg & 0xFF);
        tasks[f].parked = (arg & 0xFF) != SCOPE_ST_READY;
    }
    if (t < ntasks) {
        tasks[t].run_from = now;
        tasks[t].state = SCOPE_ST_RUNNING;
    }
    put(TEV_SWITCH, f, t, arg);
    out_task = t;
    /* it runs again after a wait: whatever it waited for is over. Preempted
       before it could wait (between the give hook and suspending), it has
       not waited yet: kept */
    if (t < ntasks && tasks[t].wait_obj && tasks[t].parked) {
        if (tasks[t].wait_state == SCOPE_ST_SEND) {
            /* a sender that waited on a full queue or mailbox: a receiver made room,
               its message goes in now (RT-Thread has no hook there) */
            uint8_t o = oid(tasks[t].wait_obj);
            if (o != SCOPE_NONE && !is_full(tasks[t].wait_obj))    /* still full: it timed out */
                put(TEV_SIGNAL, t, o, level(tasks[t].wait_obj) + 1);
        }
        tasks[t].wait_obj = 0;
    }
}

/* a thread made ready. RT-Thread's resume hook is called only by
   rt_thread_resume(): a give that wakes a waiter and the end of a sleep go
   another way, so the recorder says so itself there (on_put, on_timer_enter) */
static void on_resume(rt_thread_t thread)
{
    uint8_t id = tid(thread);
    if (id == SCOPE_NONE || id == SCOPE_IDLE)
        return;
    if (id < ntasks && tasks[id].state != SCOPE_ST_RUNNING)
        tasks[id].state = SCOPE_ST_READY;
    put(TEV_WAKE, id, 0, 0);
}

/* the IPC hooks also see timers (started, stopped): not a wait, not a give */
static int ipc(struct rt_object *o)
{
    return rt_object_get_type(o) != RT_Object_Class_Timer;
}

static void on_trytake(struct rt_object *o)
{
    if (!ipc(o))
        return;
    uint8_t id = me();
    if (id >= ntasks)
        return;
    tasks[id].wait_obj = o;
    tasks[id].wait_state = rt_object_get_type(o) == RT_Object_Class_Event ? SCOPE_ST_WAIT : SCOPE_ST_RECV;
}

static void on_take(struct rt_object *o)
{
    if (!ipc(o))
        return;
    uint8_t who = me(), id = oid(o);
    if (who < ntasks)
        tasks[who].wait_obj = 0;
    if (id == SCOPE_NONE)
        return;
    uint32_t v = level(o);
    if (rt_object_get_type(o) == RT_Object_Class_Event && who < ntasks)
        v = tasks[who].tcb->event_set;  /* the bits it got */
    put(TEV_TAKE, who, id, v);
}

/* called at the start of a give (release, send): the level after is worked out */
static void on_put(struct rt_object *o)
{
    if (!ipc(o))
        return;
    uint8_t who = me(), id = oid(o);
    if (id == SCOPE_NONE)
        return;
    uint8_t type = rt_object_get_type(o);
    if ((type == RT_Object_Class_MailBox || type == RT_Object_Class_MessageQueue) && is_full(o)) {
        if (who < ntasks) {             /* it will wait: the message goes in when it is resumed */
            tasks[who].wait_obj = o;
            tasks[who].wait_state = SCOPE_ST_SEND;
        }
        return;
    }
    uint32_t v;
    switch (type) {
    case RT_Object_Class_Mutex:  v = 0; break;
    case RT_Object_Class_Event:  v = 0; break;
    default:                     v = has_waiters(o) && type != RT_Object_Class_MailBox
                                         && type != RT_Object_Class_MessageQueue ? level(o) : level(o) + 1;
    }
    rt_thread_t w = first_waiter(o);
    put(TEV_SIGNAL, who, id, v);
    if (w && (type != RT_Object_Class_Mutex || ((struct rt_mutex *)o)->hold == 1))
        on_resume(w);                   /* right after the signal: the viewer's who-woke-whom
                                           (a mutex wakes one only on its last release) */
}

static void on_irq_enter(void) { put(TEV_IRQ, out_task, 0, irq_number()); }
static void on_irq_leave(void) { put(TEV_IRQ_END, out_task, 0, irq_number()); }

/* timers: a thread's own (its sleep, its timeouts) is left out */
static int own_timer(struct rt_timer *t)
{
    rt_thread_t th = rt_container_of(t, struct rt_thread, thread_timer);
    return rt_object_get_type(&th->parent) == RT_Object_Class_Thread;
}

static void on_timer_enter(struct rt_timer *t)
{
    if (own_timer(t)) {                 /* a thread's sleep or timeout ends: it wakes */
        on_resume(rt_container_of(t, struct rt_thread, thread_timer));
        return;
    }
    uint8_t id = oid(&t->parent);
    if (id != SCOPE_NONE)
        put(TEV_SIGNAL, me(), id, 0);
}

static void on_malloc(void **ptr, rt_size_t size)
{
    if (!*ptr)
        return;
    uint8_t who = me();
    uint32_t m = irq_save();
    put(TEV_HEAP, who, HEAP_ALLOC, (uint32_t)size);
    put(TEV_HEAP, who, HEAP_ALLOC | HEAP_ADDR, (uint32_t)(uintptr_t)*ptr);
    irq_restore(m);
}

static void on_free(void **ptr)
{
    if (!*ptr)
        return;
    uint8_t who = me();
    uint32_t m = irq_save();
    put(TEV_HEAP, who, HEAP_FREE, 0);
    put(TEV_HEAP, who, HEAP_FREE | HEAP_ADDR, (uint32_t)(uintptr_t)*ptr);
    irq_restore(m);
}

static void on_mp_alloc(struct rt_mempool *mp, void *block)
{
    uint8_t id = oid(&mp->parent);
    if (id != SCOPE_NONE)
        put(TEV_TAKE, me(), id, (uint32_t)mp->block_free_count);
}

static void on_mp_free(struct rt_mempool *mp, void *block)     /* called before it counts the block back */
{
    uint8_t id = oid(&mp->parent);
    if (id != SCOPE_NONE)
        put(TEV_SIGNAL, me(), id, (uint32_t)mp->block_free_count + 1);
}

/* ---- interrupt names */
struct irq_rec { uint16_t id; char name[14]; };
static struct irq_rec irqs[SCOPE_MAX_IRQS] = { { 15, "SysTick" } };
static uint8_t nirqs = 1;

void scope_isr_name(uint16_t number, const char *name)
{
    uint8_t i = 0;
    while (i < nirqs && irqs[i].id != number)
        i++;
    if (i == nirqs) {
        if (nirqs >= SCOPE_MAX_IRQS)
            return;
        nirqs++;
    }
    irqs[i].id = number;
    memset(irqs[i].name, 0, sizeof irqs[i].name);
    strncpy(irqs[i].name, name, sizeof irqs[i].name - 1);
    objs_dirty = 1;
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

static uint64_t t_start;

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
    frame[5] = SCOPE_OS_RTTHREAD;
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

/* how much of a thread's stack was ever used: RT-Thread fills new stacks with
   '#'; the stack grows down */
static uint32_t stack_used(rt_thread_t t)
{
    const uint8_t *lo = (const uint8_t *)t->stack_addr, *hi = lo + t->stack_size;
    const uint8_t *p = lo;
    while (p < hi && *p == '#')
        p++;
    return p == lo ? 0 : (uint32_t)(hi - p);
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

static void scope_thread(void *arg)
{
    (void)arg;
    uint64_t seq = 0;
    uint32_t lost_sent = 0;
    unsigned tick = 0;
    rt_tick_t wake = rt_tick_get();
    rt_tick_t period = rt_tick_from_millisecond(SCOPE_PERIOD_MS);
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
        uint32_t upto = r_head;
        for (;;) {
            uint32_t n = 0, t = r_tail;
            __asm__ volatile("" ::: "memory");
            while (n < BATCH && t != upto)
                batch[n++] = ring[t++ % SCOPE_RING_EVENTS];
            if (!n)
                break;
            __asm__ volatile("" ::: "memory");
            r_tail = t;
            uint32_t lost = r_lost;
            send(frame, scope_frame_events(frame, seq + (lost - lost_sent), batch, n, lost - lost_sent));
            seq += n + (lost - lost_sent);
            lost_sent = lost;
        }
        if (++tick % (100 / SCOPE_PERIOD_MS) == 0)
            send_stats();
        rt_thread_delay_until(&wake, period ? period : 1);
    }
}
#endif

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
    { 'G', 'Z', 'S', 'N', 'A', 'P', 0, 1 }, 1, sizeof(void *), 1, SCOPE_OS_RTTHREAD,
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
    rt_scheduler_sethook(on_switch);
    rt_thread_resume_sethook(on_resume);
    rt_object_trytake_sethook(on_trytake);
    rt_object_take_sethook(on_take);
    rt_object_put_sethook(on_put);
    rt_interrupt_enter_sethook(on_irq_enter);
    rt_interrupt_leave_sethook(on_irq_leave);
    rt_timer_enter_sethook(on_timer_enter);
#ifdef RT_USING_HEAP
    rt_malloc_sethook(on_malloc);
    rt_free_sethook(on_free);
#endif
#ifdef RT_USING_MEMPOOL
    rt_mp_alloc_sethook(on_mp_alloc);
    rt_mp_free_sethook(on_mp_free);
#endif
    out_task = me();
#if !SCOPE_SNAPSHOT
    static struct rt_thread tracer;
    static rt_uint8_t tracer_stack[SCOPE_TASK_STACK] __attribute__((aligned(8)));
    rt_thread_init(&tracer, "tracer", scope_thread, RT_NULL, tracer_stack, sizeof tracer_stack,
                   SCOPE_TASK_PRIO, 10);
    rt_thread_startup(&tracer);
#endif
}
