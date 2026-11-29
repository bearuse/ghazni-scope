/* ThreadX on QEMU mps2-an385 (Cortex-M3) with the Ghazni Scope recorder.
 * The same story as the FreeRTOS demo (examples/common/demo.c), told with
 * ThreadX's own services:
 *
 *   producer -> queue "samples" -> consumer       queue fill, user values, text, byte pool
 *   low / mid / high + mutex "bus_lock"           priority inversion, bounded by inheritance
 *                                                 (TX_INHERIT)
 *   counting semaphore "done"                     low puts, high gets
 *   controller -> event flags "flags" -> worker   bits, a state machine
 *   interrupt TIMER0 every 20 ms                  puts "isr_sem" from the ISR
 *   application timer "tick100" (100 ms)          puts "log_sem" (in ThreadX's timer thread)
 *   logger -> queue "log_q" -> printer            one message each time, in a block of
 *                                                 block pool "blocks" (printer gives it back)
 *
 * ThreadX priorities: 0 is the most urgent.
 *   qemu-system-arm -M mps2-an385 -display none -monitor none -serial stdio -kernel build/demo.elf
 * MIT License - see LICENSE. */
#include <stdint.h>
#include "tx_api.h"

#define REG(a)          (*(volatile uint32_t *)(a))
#define TIMER0          0x40000000u             /* CMSDK APB timer, 25 MHz */
#define NVIC_ISER0      REG(0xE000E100u)
#define NVIC_IPR(n)     (*(volatile uint8_t *)(0xE000E400u + (n)))
#define TIMER0_IRQ      8
#define CPU_HZ          25000000u
#define MS(n)           ((ULONG)(n) * TX_TIMER_TICKS_PER_SECOND / 1000)
#define STACK           1024

void uart_init(void);
void uart_putc(char c);

static void say(const char *s)
{
    while (*s)
        uart_putc(*s++);
}

static TX_QUEUE samples, log_q;
static TX_MUTEX bus_lock;
static TX_SEMAPHORE done, isr_sem, log_sem;
static TX_EVENT_FLAGS_GROUP flags;
static TX_BYTE_POOL heap;
static TX_BLOCK_POOL blocks;
static ULONG blocks_area[4 * (16 + sizeof(void *)) / sizeof(ULONG)];
static TX_TIMER tick100;
static ULONG samples_buf[8], log_buf[4 * 2];
static UCHAR heap_area[8192];

static void spin_ms(ULONG ms)               /* busy: uses the CPU (unlike a sleep) */
{
    ULONG end = tx_time_get() + MS(ms);
    while ((LONG)(tx_time_get() - end) < 0) {}
}

static void sleep_until(ULONG *last, ULONG period)  /* a fixed rhythm */
{
    *last += period;
    LONG d = (LONG)(*last - tx_time_get());
    if (d > 0)
        tx_thread_sleep((ULONG)d);
    else
        *last = tx_time_get();
}

static void producer(ULONG arg)
{
    (void)arg;
    ULONG wake = tx_time_get();
    for (ULONG n = 0;; n++) {
        tx_queue_send(&samples, &n, TX_WAIT_FOREVER);
        if (n % 10 == 0)
            scope_user(1, (n * 37) % 1000);         /* a sensor value */
        sleep_until(&wake, MS(n % 40 < 25 ? 5 : 1)); /* bursts fill the queue */
    }
}

static void consumer(ULONG arg)
{
    (void)arg;
    for (;;) {
        ULONG v;
        VOID *buf = TX_NULL;
        tx_queue_receive(&samples, &v, TX_WAIT_FOREVER);
        tx_byte_allocate(&heap, &buf, 64 + v % 4 * 64, TX_NO_WAIT);
        if (v % 50 == 0)
            scope_printf(2, "sample %u processed", (unsigned)v);
        tx_thread_sleep(MS(3));                     /* slower than bursts: the queue fills */
        if (buf)
            tx_byte_release(buf);
    }
}

/* priority inversion: low holds the mutex, high wants it, mid hogs the CPU */
static void low(ULONG arg)
{
    (void)arg;
    ULONG last = tx_time_get();
    for (;;) {
        tx_mutex_get(&bus_lock, TX_WAIT_FOREVER);
        spin_ms(30);
        tx_semaphore_put(&done);
        tx_mutex_put(&bus_lock);
        sleep_until(&last, MS(500));
    }
}

static void mid(ULONG arg)
{
    (void)arg;
    tx_thread_sleep(MS(15));                        /* from 15 ms: while low holds the mutex */
    ULONG last = tx_time_get();
    for (;;) {
        spin_ms(50);
        sleep_until(&last, MS(500));
    }
}

static void high(ULONG arg)
{
    (void)arg;
    tx_thread_sleep(MS(10));                        /* from 10 ms: low holds the mutex then */
    ULONG last = tx_time_get();
    for (;;) {
        ULONG t0 = tx_time_get();
        tx_mutex_get(&bus_lock, TX_WAIT_FOREVER);   /* waits: low inherits high's priority */
        ULONG waited = tx_time_get() - t0;
        tx_mutex_put(&bus_lock);
        tx_semaphore_get(&done, MS(1000));
        scope_printf(3, "high waited %u ms for bus_lock", (unsigned)(waited * 1000 / TX_TIMER_TICKS_PER_SECOND));
        sleep_until(&last, MS(500));
    }
}

static void controller(ULONG arg)
{
    (void)arg;
    static const char *const st[] = { "IDLE", "MEASURE", "SEND" };
    for (unsigned k = 0;; k++) {
        scope_state(1, st[k % 3]);
        if (k % 3 == 2)
            tx_event_flags_set(&flags, 0x3, TX_OR);
        tx_thread_sleep(MS(40));
    }
}

static void worker(ULONG arg)
{
    (void)arg;
    for (;;) {
        ULONG got;
        tx_event_flags_get(&flags, 0x3, TX_AND_CLEAR, &got, TX_WAIT_FOREVER);
        spin_ms(2);
    }
}

static void isr_handler(ULONG arg)
{
    (void)arg;
    for (;;)
        tx_semaphore_get(&isr_sem, TX_WAIT_FOREVER);
}

/* the application timer (runs in ThreadX's timer thread) */
static void on_tick100(ULONG arg)
{
    (void)arg;
    tx_semaphore_put(&log_sem);
}

static void logger(ULONG arg)
{
    (void)arg;
    for (ULONG n = 0;; n++) {
        tx_semaphore_get(&log_sem, TX_WAIT_FOREVER);
        VOID *blk;
        if (tx_block_allocate(&blocks, &blk, MS(10)) != TX_SUCCESS)
            continue;
        *(ULONG *)blk = tx_time_get();
        ULONG msg[2] = { n, (ULONG)(uintptr_t)blk };
        if (tx_queue_send(&log_q, msg, MS(10)) != TX_SUCCESS)
            tx_block_release(blk);
    }
}

static void printer(ULONG arg)
{
    (void)arg;
    for (;;) {
        ULONG msg[2];
        tx_queue_receive(&log_q, msg, TX_WAIT_FOREVER);
        if (msg[0] % 10 == 0)
            scope_printf(4, "log #%u", (unsigned)msg[0]);
        tx_block_release((VOID *)(uintptr_t)msg[1]);
    }
}

void timer0_isr(void)
{
    _tx_execution_isr_enter();                      /* the recorder: an interrupt starts */
    REG(TIMER0 + 0xC) = 1;                          /* clear */
    tx_semaphore_put(&isr_sem);
    _tx_execution_isr_exit();
}

#ifdef DEMO_CRASH_MS
/* post-mortem demo (make snapshot): a thread that crashes the board after a
   while: an undefined instruction, a HardFault, and fault() loops with every
   interrupt masked. The flight recorder's ring still has the moments before. */
static void crasher(ULONG arg)
{
    (void)arg;
    tx_thread_sleep(MS(DEMO_CRASH_MS));
    scope_printf(4, "about to crash");
    __builtin_trap();
}
#endif

static void thread(const char *name, void (*entry)(ULONG), UINT prio)
{
    static TX_THREAD threads[16];
    static ULONG stacks[16][STACK / sizeof(ULONG)];
    static unsigned n;
    tx_thread_create(&threads[n], (CHAR *)name, entry, 0, stacks[n], STACK, prio, prio,
                     TX_NO_TIME_SLICE, TX_AUTO_START);
    n++;
}

void tx_application_define(void *first_unused_memory)
{
    (void)first_unused_memory;
    scope_init();
    scope_isr_name(16 + TIMER0_IRQ, "timer0");
    tx_byte_pool_create(&heap, "heap", heap_area, sizeof heap_area);
    tx_queue_create(&samples, "samples", 1, samples_buf, sizeof samples_buf);
    tx_queue_create(&log_q, "log_q", 2, log_buf, sizeof log_buf);
    tx_block_pool_create(&blocks, "blocks", 16, blocks_area, sizeof blocks_area);
    tx_mutex_create(&bus_lock, "bus_lock", TX_INHERIT);
    tx_semaphore_create(&done, "done", 0);
    tx_semaphore_create(&isr_sem, "isr_sem", 0);
    tx_semaphore_create(&log_sem, "log_sem", 0);
    tx_event_flags_create(&flags, "flags");
    tx_timer_create(&tick100, "tick100", on_tick100, 0, MS(100), MS(100), TX_AUTO_ACTIVATE);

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
}

int main(void)
{
    uart_init();
    say("[demo] ThreadX demo for Ghazni Scope (Cortex-M3, QEMU mps2-an385)\n");
    tx_kernel_enter();
    return 1;
}
