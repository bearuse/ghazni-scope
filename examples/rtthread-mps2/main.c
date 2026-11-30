/* RT-Thread on QEMU mps2-an385 (Cortex-M3) with the Ghazni Scope recorder.
 * The same story as the FreeRTOS and ThreadX demos, told with RT-Thread's
 * objects:
 *
 *   producer -> message queue "samples" -> consumer   queue fill, user values, text, heap
 *   low / mid / high + mutex "bus_lock"               priority inversion, bounded by
 *                                                     inheritance (RT-Thread's mutexes inherit)
 *   semaphore "done"                                  low releases, high takes
 *   controller -> event "flags" -> worker             bits, a state machine
 *   interrupt TIMER0 every 20 ms                      releases "isr_sem" -> isr_handler
 *   soft timer "tick100" (100 ms)                     releases "log_sem" (in the timer thread)
 *   logger -> mailbox "log_mb" -> printer             a block of memory pool "blocks"
 *                                                     each time (printer gives it back)
 *
 * RT-Thread's priorities: 0 is the most urgent. main() runs in RT-Thread's
 * "main" thread.
 *   qemu-system-arm -M mps2-an385 -display none -monitor none -serial stdio -kernel build/demo.elf
 * MIT License - see LICENSE. */
#include <stdint.h>
#include <rtthread.h>
#include <rthw.h>
#include "scope_rtthread.h"

#define REG(a)          (*(volatile uint32_t *)(a))
#define TIMER0          0x40000000u             /* CMSDK APB timer, 25 MHz */
#define NVIC_ISER0      REG(0xE000E100u)
#define NVIC_IPR(n)     (*(volatile uint8_t *)(0xE000E400u + (n)))
#define TIMER0_IRQ      8
#define CPU_HZ          25000000u
#define MS(n)           rt_tick_from_millisecond(n)
#define STACK           1024

void uart_init(void);
void uart_putc(char c);

static void say(const char *s)
{
    while (*s)
        uart_putc(*s++);
}

static struct rt_messagequeue samples;
static rt_uint8_t samples_pool[RT_MQ_BUF_SIZE(sizeof(rt_uint32_t), 8)];   /* 8 messages */
static struct rt_mutex bus_lock;
static struct rt_semaphore done, isr_sem, log_sem;
static struct rt_event flags;
static struct rt_mailbox log_mb;
static rt_ubase_t log_mb_pool[4];
static struct rt_mempool blocks;
static rt_uint8_t blocks_area[4 * (16 + sizeof(rt_uint8_t *))];
static struct rt_timer tick100;

static void spin_ms(rt_uint32_t ms)         /* busy: uses the CPU (unlike a delay) */
{
    rt_tick_t end = rt_tick_get() + MS(ms);
    while ((rt_int32_t)(rt_tick_get() - end) < 0) {}
}

static void producer(void *arg)
{
    rt_tick_t wake = rt_tick_get();
    for (rt_uint32_t n = 0;; n++) {
        rt_mq_send_wait(&samples, &n, sizeof n, RT_WAITING_FOREVER);
        if (n % 10 == 0)
            scope_user(1, (n * 37) % 1000);         /* a sensor value */
        rt_thread_delay_until(&wake, MS(n % 40 < 25 ? 5 : 1));   /* bursts fill the queue */
    }
}

static void consumer(void *arg)
{
    for (;;) {
        rt_uint32_t v;
        rt_mq_recv(&samples, &v, sizeof v, RT_WAITING_FOREVER);
        void *buf = rt_malloc(64 + v % 4 * 64);
        if (v % 50 == 0)
            scope_printf(2, "sample %u processed", (unsigned)v);
        rt_thread_mdelay(3);                        /* slower than bursts: the queue fills */
        rt_free(buf);
    }
}

/* priority inversion: low holds the mutex, high wants it, mid hogs the CPU */
static void low(void *arg)
{
    rt_tick_t last = rt_tick_get();
    for (;;) {
        rt_mutex_take(&bus_lock, RT_WAITING_FOREVER);
        spin_ms(30);
        rt_sem_release(&done);
        rt_mutex_release(&bus_lock);
        rt_thread_delay_until(&last, MS(500));
    }
}

static void mid(void *arg)
{
    rt_thread_mdelay(15);                           /* from 15 ms: while low holds the mutex */
    rt_tick_t last = rt_tick_get();
    for (;;) {
        spin_ms(50);
        rt_thread_delay_until(&last, MS(500));
    }
}

static void high(void *arg)
{
    rt_thread_mdelay(10);                           /* from 10 ms: low holds the mutex then */
    rt_tick_t last = rt_tick_get();
    for (;;) {
        rt_tick_t t0 = rt_tick_get();
        rt_mutex_take(&bus_lock, RT_WAITING_FOREVER);    /* waits: low inherits high's priority */
        rt_tick_t waited = rt_tick_get() - t0;
        rt_mutex_release(&bus_lock);
        rt_sem_take(&done, MS(1000));
        scope_printf(3, "high waited %u ms for bus_lock", (unsigned)(waited * 1000 / RT_TICK_PER_SECOND));
        rt_thread_delay_until(&last, MS(500));
    }
}

static void controller(void *arg)
{
    static const char *const st[] = { "IDLE", "MEASURE", "SEND" };
    for (unsigned k = 0;; k++) {
        scope_state(1, st[k % 3]);
        if (k % 3 == 2)
            rt_event_send(&flags, 0x3);
        rt_thread_mdelay(40);
    }
}

static void worker(void *arg)
{
    for (;;) {
        rt_uint32_t got;
        rt_event_recv(&flags, 0x3, RT_EVENT_FLAG_AND | RT_EVENT_FLAG_CLEAR, RT_WAITING_FOREVER, &got);
        spin_ms(2);
    }
}

static void isr_handler(void *arg)
{
    for (;;)
        rt_sem_take(&isr_sem, RT_WAITING_FOREVER);
}

/* the soft timer (runs in RT-Thread's timer thread) */
static void on_tick100(void *arg)
{
    rt_sem_release(&log_sem);
}

static void logger(void *arg)
{
    for (rt_uint32_t n = 0;; n++) {
        rt_sem_take(&log_sem, RT_WAITING_FOREVER);
        rt_uint32_t *blk = rt_mp_alloc(&blocks, MS(10));
        if (!blk)
            continue;
        blk[0] = n;
        blk[1] = rt_tick_get();
        if (rt_mb_send_wait(&log_mb, (rt_ubase_t)blk, MS(10)) != RT_EOK)
            rt_mp_free(blk);
    }
}

static void printer(void *arg)
{
    for (;;) {
        rt_ubase_t v;
        rt_mb_recv(&log_mb, &v, RT_WAITING_FOREVER);
        rt_uint32_t *blk = (rt_uint32_t *)v;
        if (blk[0] % 10 == 0)
            scope_printf(4, "log #%u", (unsigned)blk[0]);
        rt_mp_free(blk);
    }
}

void timer0_isr(void)
{
    rt_interrupt_enter();                           /* RT-Thread (and the recorder): an interrupt */
    REG(TIMER0 + 0xC) = 1;                          /* clear */
    rt_sem_release(&isr_sem);
    rt_interrupt_leave();
}

#ifdef DEMO_CRASH_MS
/* post-mortem demo (make snapshot): a thread that crashes the board after a
   while. The flight recorder's ring still has the moments before. */
static void crasher(void *arg)
{
    rt_thread_mdelay(DEMO_CRASH_MS);
    scope_printf(4, "about to crash");
    __asm__ volatile("cpsid i");                    /* RT-Thread's HardFault handler would print */
    for (;;) {}                                     /* and go on: stop here instead */
}
#endif

static void thread(const char *name, void (*entry)(void *), rt_uint8_t prio)
{
    rt_thread_t t = rt_thread_create(name, entry, RT_NULL, STACK, prio, 10);
    if (t)
        rt_thread_startup(t);
}

int main(void)                                      /* RT-Thread's "main" thread */
{
    uart_init();
    say("[demo] RT-Thread demo for Ghazni Scope (Cortex-M3, QEMU mps2-an385)\n");
    scope_init();
    scope_isr_name(16 + TIMER0_IRQ, "timer0");
    rt_mq_init(&samples, "samples", samples_pool, sizeof(rt_uint32_t), sizeof samples_pool, RT_IPC_FLAG_PRIO);
    rt_mutex_init(&bus_lock, "bus_lock", RT_IPC_FLAG_PRIO);
    rt_sem_init(&done, "done", 0, RT_IPC_FLAG_PRIO);
    rt_sem_init(&isr_sem, "isr_sem", 0, RT_IPC_FLAG_PRIO);
    rt_sem_init(&log_sem, "log_sem", 0, RT_IPC_FLAG_PRIO);
    rt_event_init(&flags, "flags", RT_IPC_FLAG_PRIO);
    rt_mb_init(&log_mb, "log_mb", log_mb_pool, 4, RT_IPC_FLAG_PRIO);
    rt_mp_init(&blocks, "blocks", blocks_area, sizeof blocks_area, 16);
    rt_timer_init(&tick100, "tick100", on_tick100, RT_NULL, MS(100), RT_TIMER_FLAG_PERIODIC | RT_TIMER_FLAG_SOFT_TIMER);
    rt_timer_start(&tick100);

    thread("producer", producer, 8);
    thread("consumer", consumer, 7);
    thread("low", low, 9);
    thread("mid", mid, 6);
    thread("high", high, 5);
    thread("controller", controller, 8);
    thread("worker", worker, 7);
    thread("isr_handler", isr_handler, 4);
    thread("logger", logger, 7);
    thread("printer", printer, 8);
#ifdef DEMO_CRASH_MS
    thread("crasher", crasher, 8);
#endif

    REG(TIMER0 + 0x8) = CPU_HZ / 50;                /* reload: 20 ms */
    REG(TIMER0 + 0x4) = CPU_HZ / 50;
    REG(TIMER0 + 0x0) = (1u << 0) | (1u << 3);      /* enable, interrupt */
    NVIC_IPR(TIMER0_IRQ) = 0x80;
    NVIC_ISER0 = 1u << TIMER0_IRQ;
    /* the main thread stays (suspended): if it ended, the idle thread would
       free its stack, allocated before scope_init (a free the recorder could
       not match) */
    rt_thread_suspend(rt_thread_self());
    rt_schedule();
    return 0;
}
