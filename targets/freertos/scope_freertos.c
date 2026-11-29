/* Ghazni Scope recorder for FreeRTOS (docs/FREERTOS.md).
 *
 * The trace hooks (scope_freertos.h) put 16-byte events into a RAM ring
 * with interrupts masked; nothing else happens in the kernel's paths. A
 * low-priority task named "tracer" (the viewer hides it at first, as with
 * Ghazni) drains the ring every SCOPE_PERIOD_MS into compact 'D' frames,
 * sends the task and object names when they change (and once a second),
 * and per-task statistics every 100 ms, all through scope_port_write().
 * When the ring is full, events are dropped and counted; the next frame
 * says how many (the viewer shows "lost").
 *
 * MIT License - see LICENSE. */
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#ifdef ESP_PLATFORM                    /* ESP-IDF: FreeRTOS headers under freertos/ */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "freertos/timers.h"
#include "freertos/stream_buffer.h"
#else
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "event_groups.h"
#include "timers.h"
#include "stream_buffer.h"
#endif
#include "scope_freertos.h"        /* elsewhere FreeRTOSConfig.h brought it already; ESP-IDF: not */
#include "scope_proto.h"
#include "scope_encode.h"
#include "scope_port.h"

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
#define SCOPE_SNAPSHOT      0           /* 1: no tracer task, no stream; the ring keeps the
                                           newest events for a debugger (--snapshot-gdb) */
#endif
#ifndef SCOPE_PERIOD_MS
#define SCOPE_PERIOD_MS     10
#endif
#ifndef SCOPE_TASK_PRIO
#define SCOPE_TASK_PRIO     ( tskIDLE_PRIORITY + 1 )
#endif
#ifndef SCOPE_TASK_STACK
#define SCOPE_TASK_STACK    ( configMINIMAL_STACK_SIZE * 4 )
#endif
#define BATCH 64
#ifndef configIDLE_TASK_NAME
#define configIDLE_TASK_NAME "IDLE"     /* tasks.c's default */
#endif

#ifndef configNUMBER_OF_CORES
#define configNUMBER_OF_CORES 1
#endif
#define SCOPE_CORES configNUMBER_OF_CORES
#if SCOPE_CORES > 1
#ifdef ESP_PLATFORM
#define SCOPE_CPU() ( ( uint8_t ) xPortGetCoreID() )
#else
#define SCOPE_CPU() ( ( uint8_t ) portGET_CORE_ID() )
#endif
#define SCOPE_FENCE() __atomic_thread_fence( __ATOMIC_SEQ_CST )
#else
#define SCOPE_CPU() 0
#define SCOPE_FENCE() __asm__ volatile( "" ::: "memory" )
#endif

/* ---- the rings: one per CPU, written only by that CPU with its interrupts
 * masked (no lock between CPUs); the tracer merges them by time. The
 * timestamp (scope_port_time) must be one clock for all CPUs. */
#define RING_N ( SCOPE_RING_EVENTS / SCOPE_CORES )
/* several CPUs: an event's time is read before it is published, and a CPU
 * can be held up in between (an emulator's CPU thread descheduled), so a
 * round sends only events older than this; a late one from another CPU
 * still sorts into place (in the next round) */
#ifndef SCOPE_HOLD_US
#define SCOPE_HOLD_US ( 2000u * SCOPE_PERIOD_MS )
#endif
static struct scope_ev ring[SCOPE_CORES][RING_N];
static volatile uint32_t r_head[SCOPE_CORES], r_tail[SCOPE_CORES], r_lost[SCOPE_CORES];

static void put(uint8_t type, uint8_t a, uint8_t b, uint32_t arg)
{
    UBaseType_t m = portSET_INTERRUPT_MASK_FROM_ISR();
    uint8_t c = SCOPE_CPU();
    uint32_t h = r_head[c];
    if (h - r_tail[c] >= RING_N) {
#if SCOPE_SNAPSHOT
        r_tail[c] = h - RING_N + 1;     /* flight recorder: the oldest goes */
        goto write;
#endif
        r_lost[c]++;
    } else {
#if SCOPE_SNAPSHOT
    write:;
#endif
        struct scope_ev *e = &ring[c][h % RING_N];
        e->tick = scope_port_time();
        e->type = type;
        e->cpu = c;
        e->a = a;
        e->b = b;
        e->arg = arg;
        SCOPE_FENCE();                  /* the event before the head */
        r_head[c] = h + 1;
    }
    portCLEAR_INTERRUPT_MASK_FROM_ISR(m);
}

static uint32_t lost_total(void)
{
    uint32_t n = 0;
    for (int c = 0; c < SCOPE_CORES; c++)
        n += r_lost[c];
    return n;
}

/* ---- tasks: our numbers live in the TCB (uxTaskGetTaskNumber) */
struct task_rec {
    void *tcb;
    char name[16];
    uint8_t prio, base, state, used;
    uint32_t stack_size;
    uint64_t run_ticks, run_from;
    uint8_t ntf;                    /* its notification's object number + 1 (0: none yet) */
    uint8_t sb_wait;                /* waits inside a stream buffer call (its notification is
                                       the buffer's, not the task's) */
};
static struct task_rec tasks[SCOPE_MAX_TASKS];
static uint8_t ntasks;
static volatile uint8_t names_dirty = 1, objs_dirty = 1;

static uint8_t task_id(void *tcb)
{
    if (!tcb)
        return SCOPE_NONE;
    UBaseType_t n = uxTaskGetTaskNumber((TaskHandle_t)tcb);
    if (n == SCOPE_IDLE)
        return SCOPE_IDLE;
    return n >= 1 && n <= ntasks ? (uint8_t)(n - 1) : SCOPE_NONE;
}

void scope_rtos_task_create(void *tcb, const char *name, unsigned prio, void *stack_lo, void *stack_hi)
{
    if (strncmp(name, configIDLE_TASK_NAME, sizeof configIDLE_TASK_NAME - 1) == 0) {
        vTaskSetTaskNumber((TaskHandle_t)tcb, SCOPE_IDLE);     /* the viewer's idle */
        return;
    }
    if (ntasks >= SCOPE_MAX_TASKS)
        return;
    struct task_rec *t = &tasks[ntasks++];
    t->tcb = tcb;
    strncpy(t->name, name, sizeof t->name);
    t->prio = t->base = (uint8_t)prio;
    t->state = SCOPE_ST_READY;
    t->used = 1;
    if (stack_hi && stack_hi > stack_lo)
        t->stack_size = (uint32_t)((char *)stack_hi - (char *)stack_lo) + sizeof(StackType_t);
    vTaskSetTaskNumber((TaskHandle_t)tcb, ntasks);     /* id + 1: 0 = not ours */
    names_dirty = 1;                /* ready: FreeRTOS adds it to a ready list next (scope_rtos_ready) */
}

void scope_rtos_task_delete(void *tcb)
{
    uint8_t id = task_id(tcb);
    if (id < ntasks)
        tasks[id].state = SCOPE_ST_EXITED;
}

/* why the task that runs now is about to stop: set by the blocking hooks,
 * used when it is switched out (per CPU) */
static struct { uint8_t task, state, kind, obj; } pending[configNUMBER_OF_CORES];
static uint8_t out_task[configNUMBER_OF_CORES];

static uint8_t obj_id(void *obj, int type);

/* who calls: before the scheduler starts nobody (xTaskGetCurrentTaskHandle
   is then just the last task created) */
static uint8_t me(void)
{
    return xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED ? SCOPE_NONE
           : task_id(xTaskGetCurrentTaskHandle());
}

void scope_rtos_block(unsigned state, void *object, int type)
{
    uint8_t c = SCOPE_CPU(), o = object ? obj_id(object, type) : SCOPE_NONE;
    pending[c].task = me();
    pending[c].state = (uint8_t)state;
    pending[c].kind = o == SCOPE_NONE ? SCOPE_BLK_NONE : SCOPE_BLK_OBJECT;
    pending[c].obj = o == SCOPE_NONE ? 0 : o;
}

void scope_rtos_suspend(void *tcb)
{
    uint8_t c = SCOPE_CPU(), id = task_id(tcb);
    if (tcb == (void *)xTaskGetCurrentTaskHandle()) {
        pending[c].task = id;
        pending[c].state = SCOPE_ST_STOPPED;
        pending[c].kind = SCOPE_BLK_NONE;
    } else if (id < ntasks) {
        tasks[id].state = SCOPE_ST_STOPPED;
    }
}

void scope_rtos_switched_out(void *tcb)
{
    out_task[SCOPE_CPU()] = task_id(tcb);
}

void scope_rtos_switched_in(void *tcb)
{
    uint8_t c = SCOPE_CPU(), from = out_task[c], to = task_id(tcb);
    uint32_t arg = SCOPE_ST_READY;      /* preempted, unless it said why it stops */
    if (from < ntasks && tasks[from].state == SCOPE_ST_EXITED)
        arg = SCOPE_ST_EXITED;
    else if (from != SCOPE_NONE && pending[c].task == from)
        arg = pending[c].state | (uint32_t)pending[c].kind << 8 | (uint32_t)pending[c].obj << 16;
    pending[c].task = SCOPE_NONE;
    if (from == to)
        return;                         /* the scheduler kept it */
    uint64_t now = scope_port_time();
    if (from < ntasks) {
        tasks[from].run_ticks += now - tasks[from].run_from;
        if (tasks[from].state != SCOPE_ST_EXITED)
            tasks[from].state = (uint8_t)(arg & 0xFF);
    }
    if (to < ntasks) {
        tasks[to].run_from = now;
        tasks[to].state = SCOPE_ST_RUNNING;
    }
    put(TEV_SWITCH, from, to, arg);
    out_task[c] = to;
}

void scope_rtos_ready(void *tcb)
{
    uint8_t id = task_id(tcb);
    if (id < ntasks && tasks[id].state != SCOPE_ST_RUNNING)
        tasks[id].state = SCOPE_ST_READY;
    put(TEV_WAKE, id, 0, 0);
}

void scope_rtos_prio(void *tcb, unsigned new_prio, unsigned old_prio, int base_too)
{
    uint8_t id = task_id(tcb);
    if (id < ntasks) {
        old_prio = tasks[id].prio;      /* FreeRTOS 11 calls the inherit hook after the change */
        tasks[id].prio = (uint8_t)new_prio;
        if (base_too)
            tasks[id].base = (uint8_t)new_prio;
    }
    if (new_prio != old_prio)
        put(TEV_PRIO, id, (uint8_t)new_prio, old_prio);
}

void scope_rtos_timeout(void)
{
    put(TEV_TIMEOUT, me(), 0, 0);
}

/* ---- objects: queues (and the semaphores and mutexes made of them), event groups */
struct obj_rec {
    void *handle;
    char name[16];
    uint8_t kind;
};
static struct obj_rec objs[SCOPE_MAX_OBJECTS];
static uint8_t nobjs;
#define SCOPE_H_NOTIFY  4               /* a task's notification: no handle of its own */
#if SCOPE_CORES > 1
static volatile char obj_lock;          /* new objects: a notification can be the first one
                                           from an interrupt on either CPU */
#endif

/* a new entry in the object table; for a task's notification only if the
   task has none yet (checked under the lock: two CPUs may race to make it) */
static uint8_t new_obj(void *handle, uint8_t kind, int type)
{
    uint8_t id = SCOPE_NONE;
    UBaseType_t m = portSET_INTERRUPT_MASK_FROM_ISR();
#if SCOPE_CORES > 1
    while (__atomic_test_and_set(&obj_lock, __ATOMIC_ACQUIRE)) {}
#endif
    struct task_rec *t = type == SCOPE_H_NOTIFY ? (struct task_rec *)handle : 0;
    if (t && t->ntf) {
        id = (uint8_t)(t->ntf - 1);
    } else if (nobjs < SCOPE_MAX_OBJECTS) {
        struct obj_rec *o = &objs[nobjs];
        o->handle = handle;
        o->kind = kind;
        memset(o->name, 0, sizeof o->name);
        if (t) {
            memcpy(o->name, t->name, sizeof o->name);      /* named after the task */
        } else {
            static const char *const pre[] = { "ev", "mtx", "sem", "q", "grp", "tmr", "sb", "mb" };
            /* a default name until it is registered: kind and number */
            unsigned n = nobjs, i = 0;
            for (const char *p = pre[kind]; *p && i < 12; p++)
                o->name[i++] = *p;
            if (n >= 10)
                o->name[i++] = (char)('0' + n / 10);
            o->name[i++] = (char)('0' + n % 10);
        }
        id = nobjs++;
#if configUSE_TRACE_FACILITY == 1
        switch (type) {                 /* our number (+ 1) kept in the object itself */
        case SCOPE_H_QUEUE: vQueueSetQueueNumber((QueueHandle_t)handle, nobjs); break;
        case SCOPE_H_GROUP: vEventGroupSetNumber(handle, nobjs); break;
        case SCOPE_H_TIMER: vTimerSetTimerNumber((TimerHandle_t)handle, nobjs); break;
        case SCOPE_H_SBUF:  vStreamBufferSetStreamBufferNumber((StreamBufferHandle_t)handle, nobjs); break;
        default:            t->ntf = nobjs; break;
        }
#endif
        objs_dirty = 1;
    }
#if SCOPE_CORES > 1
    __atomic_clear(&obj_lock, __ATOMIC_RELEASE);
#endif
    portCLEAR_INTERRUPT_MASK_FROM_ISR(m);
    return id;
}

static uint8_t obj_id(void *obj, int type)
{
    UBaseType_t n;
    switch (type) {
    case SCOPE_H_GROUP: n = uxEventGroupGetNumber(obj); break;
    case SCOPE_H_TIMER: n = uxTimerGetTimerNumber((TimerHandle_t)obj); break;
    case SCOPE_H_SBUF:  n = uxStreamBufferGetStreamBufferNumber((StreamBufferHandle_t)obj); break;
    default:            n = uxQueueGetQueueNumber((QueueHandle_t)obj); break;
    }
    return n >= 1 && n <= nobjs ? (uint8_t)(n - 1) : SCOPE_NONE;
}

void scope_rtos_queue_create(void *queue)
{
    uint8_t kind;
    switch (ucQueueGetQueueType((QueueHandle_t)queue)) {
    case queueQUEUE_TYPE_MUTEX:
    case queueQUEUE_TYPE_RECURSIVE_MUTEX:   kind = SCOPE_OBJ_MUTEX; break;
    case queueQUEUE_TYPE_COUNTING_SEMAPHORE:
    case queueQUEUE_TYPE_BINARY_SEMAPHORE:  kind = SCOPE_OBJ_SEMAPHORE; break;
    default:                                kind = SCOPE_OBJ_QUEUE; break;
    }
    new_obj(queue, kind, 0);
}

static void name_obj(uint8_t id, const char *name)
{
    if (id == SCOPE_NONE || !name)
        return;
    memset(objs[id].name, 0, sizeof objs[id].name);
    strncpy(objs[id].name, name, sizeof objs[id].name);
    objs_dirty = 1;
}

void scope_rtos_queue_name(void *queue, const char *name) { name_obj(obj_id(queue, 0), name); }

void scope_name_object(void *handle, const char *name)
{
    /* by the handle: any kind (a queue's number would be read from the
       wrong place in a stream buffer or an event group) */
    for (uint8_t i = 0; i < nobjs; i++)
        if (objs[i].handle == handle) {
            name_obj(i, name);
            return;
        }
}

void scope_rtos_queue_send(void *queue, unsigned waiting_after, int from_isr)
{
    uint8_t o = obj_id(queue, 0);
    if (o == SCOPE_NONE)
        return;
    uint8_t who = from_isr ? SCOPE_NONE : me();
    put(TEV_SIGNAL, who, o, objs[o].kind == SCOPE_OBJ_MUTEX ? 0 : waiting_after);
}

void scope_rtos_queue_receive(void *queue, unsigned waiting_after, int from_isr)
{
    uint8_t o = obj_id(queue, 0);
    if (o == SCOPE_NONE)
        return;
    uint8_t who = from_isr ? SCOPE_NONE : me();
    put(TEV_TAKE, who, o, objs[o].kind == SCOPE_OBJ_MUTEX ? 0 : waiting_after);
}

void scope_rtos_evgroup_create(void *group) { new_obj(group, SCOPE_OBJ_EVGROUP, 1); }

void scope_rtos_evgroup_set(void *group, uint32_t bits, int from_isr)
{
    uint8_t o = obj_id(group, 1);
    if (o != SCOPE_NONE)
        put(TEV_SIGNAL, from_isr ? SCOPE_NONE : me(), o, bits);
}

void scope_rtos_evgroup_got(void *group, uint32_t bits)
{
    uint8_t o = obj_id(group, 1);
    if (o != SCOPE_NONE)
        put(TEV_TAKE, me(), o, bits);
}

/* ---- software timers: the expiry is a signal from the timer task; the
 * viewer takes the callback to run until the task's next expiry or block */
void scope_rtos_timer_create(void *timer, const char *name)
{
    uint8_t o = new_obj(timer, SCOPE_OBJ_TIMER, SCOPE_H_TIMER);
    if (o != SCOPE_NONE && name && *name)
        name_obj(o, name);
}

void scope_rtos_timer_expired(void *timer)
{
    uint8_t o = obj_id(timer, SCOPE_H_TIMER);
    if (o != SCOPE_NONE)
        put(TEV_SIGNAL, me(), o, 0);
}

/* ---- stream and message buffers */
void scope_rtos_sbuf_create(void *sbuf, int is_message_buffer)
{
    new_obj(sbuf, is_message_buffer ? SCOPE_OBJ_MESSAGE : SCOPE_OBJ_STREAM, SCOPE_H_SBUF);
}

void scope_rtos_sbuf_io(void *sbuf, int receive, int from_isr)
{
    uint8_t o = obj_id(sbuf, SCOPE_H_SBUF);
    if (o == SCOPE_NONE)
        return;
    uint8_t who = from_isr ? SCOPE_NONE : me();
    put(receive ? TEV_TAKE : TEV_SIGNAL, who, o,
        (uint32_t)xStreamBufferBytesAvailable((StreamBufferHandle_t)sbuf));
}

void scope_rtos_sbuf_block(void *sbuf, unsigned state)
{
    scope_rtos_block(state, sbuf, SCOPE_H_SBUF);
    uint8_t id = me();
    if (id < ntasks)
        tasks[id].sb_wait = 1;
}

/* ---- task notifications: one object per notified task */
static uint8_t notify_obj(uint8_t task)
{
    if (task >= ntasks)
        return SCOPE_NONE;
    if (tasks[task].ntf)
        return (uint8_t)(tasks[task].ntf - 1);
    return new_obj(&tasks[task], SCOPE_OBJ_EVENT, SCOPE_H_NOTIFY);
}

void scope_rtos_notify(void *tcb, uint32_t value_after, int no_action, int from_isr)
{
    uint8_t id = task_id(tcb);
    /* a stream buffer waking the task that waits inside it (a notification
       without a value): the buffer's signal says it already, not shown. By the
       waiter, not by order: from an interrupt it comes before the buffer's hook */
    if (no_action && id < ntasks && tasks[id].sb_wait)
        return;
    uint8_t o = notify_obj(id);
    if (o != SCOPE_NONE)
        put(TEV_SIGNAL, from_isr ? SCOPE_NONE : me(), o, value_after);
}

void scope_rtos_notify_block(void)
{
    uint8_t c = SCOPE_CPU(), id = me();
    if (pending[c].task == id && pending[c].kind == SCOPE_BLK_OBJECT)
        return;                         /* a stream buffer said what it waits on */
    uint8_t o = notify_obj(id);
    scope_rtos_block(SCOPE_ST_WAIT, 0, 0);
    if (o != SCOPE_NONE) {
        pending[c].kind = SCOPE_BLK_OBJECT;
        pending[c].obj = o;
    }
}

void scope_rtos_notify_got(int received, uint32_t value)
{
    uint8_t id = me();
    if (id >= ntasks)
        return;
    if (tasks[id].sb_wait) {            /* the end of a stream buffer's wait */
        tasks[id].sb_wait = 0;
        return;
    }
    if (received) {
        uint8_t o = notify_obj(id);
        if (o != SCOPE_NONE)
            put(TEV_TAKE, id, o, value);
    }
}

void scope_rtos_heap(int op, void *addr, unsigned size)
{
    if (!addr)
        return;
    uint8_t who = me();
    UBaseType_t m = portSET_INTERRUPT_MASK_FROM_ISR();   /* the two halves back to back */
    put(TEV_HEAP, who, (uint8_t)op, size);
    put(TEV_HEAP, who, (uint8_t)op | HEAP_ADDR, (uint32_t)(uintptr_t)addr);
    portCLEAR_INTERRUPT_MASK_FROM_ISR(m);
}

/* ---- interrupts and user events */
struct irq_rec { uint16_t id; char name[14]; };
static struct irq_rec irqs[SCOPE_MAX_IRQS];
static uint8_t nirqs;

static uint8_t running_task(void)
{
    return out_task[SCOPE_CPU()];
}

void scope_isr_begin(uint8_t isr) { put(TEV_IRQ, running_task(), 0, isr); }
void scope_isr_end(uint8_t isr) { put(TEV_IRQ_END, running_task(), 0, isr); }

void scope_isr_name(uint8_t isr, const char *name)
{
    if (nirqs >= SCOPE_MAX_IRQS)
        return;
    irqs[nirqs].id = isr;
    strncpy(irqs[nirqs].name, name, sizeof irqs[nirqs].name);
    nirqs++;
    objs_dirty = 1;
}

void scope_user(uint8_t channel, uint32_t value)
{
    put(TEV_USER, me(), channel, value);
}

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
                unsigned d = (unsigned)(u % (c == 'x' ? 16 : 10));
                tmp[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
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

uint32_t scope_lost(void) { return lost_total(); }

/* ---- the streaming task */
/* the largest frame: events, the hello (20 bytes a task), the objects (16 + 1
 * a name and kind, 16 an interrupt) or the statistics (32 a task) */
#define SZ_EVENTS   ( 24 + BATCH * SCOPE_EV_MAX )
#define SZ_HELLO    ( 16 + 20 * SCOPE_MAX_TASKS )
#define SZ_OBJECTS  ( 4 + 17 * SCOPE_MAX_OBJECTS + 16 * SCOPE_MAX_IRQS )
#define SZ_STATS    ( 16 + ( int ) sizeof( struct scope_task ) * SCOPE_MAX_TASKS )
#define SZ_MAX2( a, b ) ( ( a ) > ( b ) ? ( a ) : ( b ) )
static uint8_t frame[SZ_MAX2( SZ_MAX2( SZ_EVENTS, SZ_HELLO ), SZ_MAX2( SZ_OBJECTS, SZ_STATS ) ) + 16];
static uint8_t wire[sizeof frame + sizeof frame / 254 + 4];
static struct scope_ev batch[BATCH];
static uint32_t send_us;                /* time spent writing (the 'S' frames report it) */
static uint64_t t_start;                /* scope_init: uptime is counted from here */

static void send(const uint8_t *f, unsigned n)
{
    uint64_t t0 = scope_port_time();
    scope_port_write(wire, scope_wire(f, n, wire));
    send_us += (uint32_t)((scope_port_time() - t0) * 1000000u / scope_port_hz());
}

static void send_hello(int repeat)
{
    memset(frame, 0, 16 + SCOPE_MAX_TASKS * 20);
    frame[0] = 'H';
    frame[1] = SCOPE_VERSION;
    frame[2] = configNUMBER_OF_CORES;
    frame[3] = ntasks;
    frame[4] = (uint8_t)repeat;
    frame[5] = SCOPE_OS_FREERTOS;
    scope_put64(frame + 8, scope_port_hz());
    for (uint8_t i = 0; i < ntasks; i++) {
        uint8_t *t = frame + 16 + i * 20;
        t[0] = i;
        t[1] = tasks[i].base;
        memcpy(t + 4, tasks[i].name, 16);
    }
    send(frame, 16 + ntasks * 20u);
}

static void send_objects(void)
{
    unsigned n = 4 + (nobjs + nirqs) * 16u + nobjs;
    memset(frame, 0, n);
    frame[0] = 'O';
    frame[1] = 0;                       /* no endpoints in FreeRTOS */
    frame[2] = nobjs;
    frame[3] = nirqs;
    for (uint8_t i = 0; i < nobjs; i++)
        memcpy(frame + 4 + i * 16, objs[i].name, 16);
    for (uint8_t i = 0; i < nirqs; i++) {
        uint8_t *p = frame + 4 + (nobjs + i) * 16;
        scope_put16(p, irqs[i].id);
        memcpy(p + 2, irqs[i].name, 14);
    }
    for (uint8_t i = 0; i < nobjs; i++)
        frame[4 + (nobjs + nirqs) * 16 + i] = objs[i].kind;
    send(frame, n);
}

static void send_stats(void)
{
    uint64_t now = scope_port_time(), hz = scope_port_hz();
    memset(frame, 0, 16);
    frame[0] = 'S';
    scope_put64(frame + 1, (now - t_start) * 1000000u / hz);
    frame[9] = ntasks;
    frame[10] = sizeof(struct scope_task);
    scope_put32(frame + 12, send_us);
    for (uint8_t i = 0; i < ntasks; i++) {
        struct task_rec *t = &tasks[i];
        uint64_t run = t->run_ticks + (t->state == SCOPE_ST_RUNNING ? now - t->run_from : 0);
        struct scope_task st = { i, t->state, t->prio, t->base, 0, run * 1000000u / hz, 0, t->stack_size, 0 };
#if INCLUDE_uxTaskGetStackHighWaterMark == 1
        if (t->stack_size && t->state != SCOPE_ST_EXITED) {
            uint32_t free_b = (uint32_t)uxTaskGetStackHighWaterMark((TaskHandle_t)t->tcb) * sizeof(StackType_t);
            st.stack_used = free_b < t->stack_size ? t->stack_size - free_b : 0;
        }
#endif
        memcpy(frame + 16 + i * sizeof st, &st, sizeof st);
    }
    send(frame, 16 + ntasks * (unsigned)sizeof(struct scope_task));
}

__attribute__((unused)) static void scope_task(void *arg)     /* unused in a flight recorder */
{
    (void)arg;
    uint64_t seq = 0;
    uint32_t lost_sent = 0;
    unsigned tick = 0;
    TickType_t wake = xTaskGetTickCount();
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
        /* only what is there now: sending can itself make events (a UART
           driver's queue, ESP-IDF), which wait for the next round */
        uint32_t upto[SCOPE_CORES];
        for (int c = 0; c < SCOPE_CORES; c++)
            upto[c] = r_head[c];
#if SCOPE_CORES > 1
        uint64_t hold = SCOPE_HOLD_US * scope_port_hz() / 1000000u, now = scope_port_time();
        uint64_t mark = now > hold ? now - hold : 0;
#endif
        for (;;) {
            uint32_t n = 0, h[SCOPE_CORES], t[SCOPE_CORES];
            for (int c = 0; c < SCOPE_CORES; c++) {
                h[c] = upto[c];
                t[c] = r_tail[c];
            }
            SCOPE_FENCE();              /* the heads before the events */
            while (n < BATCH) {         /* the oldest head of all rings next */
                int best = -1;
                for (int c = 0; c < SCOPE_CORES; c++)
                    if (t[c] != h[c] && (best < 0 || ring[c][t[c] % RING_N].tick < ring[best][t[best] % RING_N].tick))
                        best = c;
                if (best < 0)
                    break;
#if SCOPE_CORES > 1
                if (ring[best][t[best] % RING_N].tick > mark)
                    break;              /* the rest next round */
#endif
                batch[n++] = ring[best][t[best]++ % RING_N];
            }
            if (!n)
                break;
            SCOPE_FENCE();
            for (int c = 0; c < SCOPE_CORES; c++)
                r_tail[c] = t[c];       /* the consumer's only write */
            uint32_t lost = lost_total();
            send(frame, scope_frame_events(frame, seq + (lost - lost_sent), batch, n, lost - lost_sent));
            seq += n + (lost - lost_sent);
            lost_sent = lost;
        }
        if (++tick % (100 / SCOPE_PERIOD_MS) == 0)
            send_stats();
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(SCOPE_PERIOD_MS));
    }
}

/* ---- snapshot: what a debugger reads to see the last events without the
 * stream (ghazni-scope --snapshot-gdb, docs/FREERTOS.md "snapshot"). The
 * ring keeps what it sent until it wraps, so it holds the last RING_N
 * events of each CPU; this block says where everything is and how it is
 * laid out, so the tool needs no debug information. */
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
    { 'G', 'Z', 'S', 'N', 'A', 'P', 0, 1 }, 1, sizeof(void *), SCOPE_CORES, SCOPE_OS_FREERTOS,
    RING_N, 0,
    sizeof(struct task_rec), offsetof(struct task_rec, name), offsetof(struct task_rec, prio),
    offsetof(struct task_rec, base), sizeof(struct obj_rec), offsetof(struct obj_rec, name),
    offsetof(struct obj_rec, kind), sizeof(struct irq_rec), offsetof(struct irq_rec, name),
    SCOPE_SNAPSHOT, 0, 0,
    P_(ring), P_(r_head), P_(r_tail), P_(r_lost), P_(tasks), P_(&ntasks), P_(objs), P_(&nobjs),
    P_(irqs), P_(&nirqs),
};

void scope_init(void)
{
    t_start = scope_port_time();
    scope_snap.hz = scope_port_hz();
    for (int c = 0; c < configNUMBER_OF_CORES; c++) {
        pending[c].task = SCOPE_NONE;
        out_task[c] = SCOPE_NONE;
    }
#if !SCOPE_SNAPSHOT                     /* flight recorder only: nothing is sent */
    xTaskCreate(scope_task, "tracer", SCOPE_TASK_STACK, NULL, SCOPE_TASK_PRIO, NULL);
#endif
}
