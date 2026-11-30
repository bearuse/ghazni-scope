# Ghazni Scope User Manual

For printing or keeping: the PDF, [Ghazni-Scope-Manual.en.pdf](pdf/Ghazni-Scope-Manual.en.pdf) (rebuilt with `make manual-pdf`). The same manual in Korean: [MANUAL.md](MANUAL.md).

This manual takes you, step by step, from **installing → the first run → attaching your board → reading the views → finding problems**. Read it from the start, or jump to the chapter you need.

| If you want to | Start here |
|---|---|
| just have a look | [2 Installation](#2-installation), [3 Try it in five minutes](#3-try-it-in-five-minutes) |
| attach your FreeRTOS board | [4 Attaching a target](#4-attaching-a-target) |
| know what the views mean | [5 A tour of the page](#5-a-tour-of-the-page), [6 The views one by one](#6-the-views-one-by-one) |
| find a problem | [7 Finding problems: worked examples](#7-finding-problems-worked-examples) |
| fix something that does not work | [11 Troubleshooting](#11-troubleshooting) |

More documents: every view in detail in [GUIDE.md](GUIDE.md) (Korean), captures of every view in [screenshots/](../screenshots/README.md), connecting a target in [FREERTOS.md](FREERTOS.md) · [ESP-IDF.md](ESP-IDF.md) · [ZEPHYR.md](ZEPHYR.md) · [RTT.md](RTT.md), the stream format in [PROTOCOL.md](PROTOCOL.md). Those documents are in Korean; this manual covers what you need from them.

Most captures in this manual show the page in Korean (its labels are the same words as the English page's: Trace View, Statistics Report …). The page itself is in English for an English browser.

---

## Contents

1. [What Ghazni Scope is](#1-what-ghazni-scope-is)
2. [Installation](#2-installation)
3. [Try it in five minutes](#3-try-it-in-five-minutes)
4. [Attaching a target](#4-attaching-a-target)
5. [A tour of the page](#5-a-tour-of-the-page)
6. [The views one by one](#6-the-views-one-by-one)
7. [Finding problems: worked examples](#7-finding-problems-worked-examples)
8. [Recording and sharing](#8-recording-and-sharing)
9. [User events: your code's values and states](#9-user-events-your-codes-values-and-states)
10. [How far to trust the numbers](#10-how-far-to-trust-the-numbers)
11. [Troubleshooting](#11-troubleshooting)
12. [All command line options](#12-all-command-line-options)
13. [Glossary](#13-glossary)

---

## 1. What Ghazni Scope is

**A tool that shows in a browser what is happening in a real-time operating system (RTOS), live.** It does what the live view of the commercial Percepio Tracealyzer does, and it is free (MIT).

It answers questions like these:
- Which task used the CPU, and when? With two CPUs, on which one?
- If a task was stopped, **why**? Which queue, semaphore, mutex, event group, stream or message buffer or task notification was it waiting for?
- Why did a high priority task run late? (priority inversion, inheritance)
- How long do interrupt handlers take?
- How many messages are in a queue? What is a semaphore's count?
- Who uses how much memory, and which blocks were never freed?
- When, and why, does that rare delay happen?

### 1.1 How it works

![The target records; the PC analyses and shows it in the browser](img/how-it-works.en.svg)

1. On the target, the **recorder** puts events (16 bytes: time, type, task, object, value) into a ring buffer in RAM from the RTOS's hooks. It does not send them, so the hooks are very short.
2. A low priority task, `tracer`, empties the buffer every 10 ms, compresses it (3–5 bytes per event on average) and sends it out on a UART or through a debug probe.
3. On the PC, `ghazni-scope` receives it, works out run segments, blocked segments, instances and statistics, and shows them in the browser.

### 1.2 What it supports

| Target | Recorder | Link | Document |
|---|---|---|---|
| FreeRTOS V11 (Cortex-M and others) | `targets/freertos` (one C file) | UART, a debug probe (RTT), any other way to send bytes | [FREERTOS.md](FREERTOS.md) |
| ESP32 (two CPUs), ESP32-C3 (RISC-V, one CPU): ESP-IDF 5.x | the component `targets/esp-idf/ghazni_scope` | UART | [ESP-IDF.md](ESP-IDF.md) |
| Zephyr (v4.0) | the module `targets/zephyr` | the console UART | [ZEPHYR.md](ZEPHYR.md) |
| Eclipse ThreadX (6.5, Cortex-M) | `targets/threadx` (one C file; ThreadX itself unchanged) | UART, or any other way to send bytes | [THREADX.md](THREADX.md) (Korean) |
| RT-Thread (5.3, Cortex-M) | `targets/rtthread` (one C file; RT-Thread's hooks) | UART, or any other way to send bytes | [RTTHREAD.md](RTTHREAD.md) (Korean) |
| Ghazni | built into the kernel | UART, UDP (network) | `docs/SCOPE.md` in the Ghazni repository |
| any other RTOS | send the stream format | | [PROTOCOL.md](PROTOCOL.md) |

---

## 2. Installation

The PC side is a Python package. All it needs is **Python 3.8 or later**, no other libraries (only `pyserial` for serial ports).

### 2.1 With pipx (recommended)

pipx installs command line tools apart from your other Python programs.

```sh
# 1) pipx, once
sudo apt install pipx          # Ubuntu / Debian
brew install pipx              # macOS
py -m pip install --user pipx  # Windows
pipx ensurepath                # then open a new terminal

# 2) ghazni-scope
pipx install git+https://github.com/bearuse/ghazni-scope

# 3) for a serial port (a real board)
pipx inject ghazni-scope pyserial

# 4) check
ghazni-scope --version
```

- A new version: `pipx upgrade ghazni-scope`
- Remove it: `pipx uninstall ghazni-scope`
- Recent Ubuntu and Debian refuse `pip install` into the system Python (`externally-managed-environment`). That is why pipx is recommended.

### 2.2 In a virtual environment

```sh
python3 -m venv ~/.venvs/scope
~/.venvs/scope/bin/pip install "ghazni-scope[serial] @ git+https://github.com/bearuse/ghazni-scope"
~/.venvs/scope/bin/ghazni-scope --version
```

### 2.3 Without installing

From the top folder of a checkout of the repository:

```sh
git clone --recursive https://github.com/bearuse/ghazni-scope
cd ghazni-scope
python3 -m ghazni_scope --version
```

Everywhere in this manual, `ghazni-scope ...` can be written `python3 -m ghazni_scope ...`.

---

## 3. Try it in five minutes

FreeRTOS on a Linux PC, no hardware. You need `gcc`, `make` and `python3`.

```sh
git clone --recursive https://github.com/bearuse/ghazni-scope
cd ghazni-scope
make demo
```

When the terminal says `ghazni scope: open http://localhost:8800`, open that address in a browser. Ctrl+C in the terminal ends it.

![Trace View](../screenshots/en-trace-view.png)

### 3.1 What the demo does

The demo (`examples/common/demo.c`) is a set of tasks made so that each feature of the page shows up.

| Task (priority) | What it does |
|---|---|
| producer (2) | sends values to the queue `samples`; now and then in bursts 1 ms apart, so the queue fills |
| consumer (3) | takes them from the queue, allocates memory for a moment and frees it |
| low (1), mid (4), high (5) | every 500 ms a priority inversion: low holds the mutex `bus_lock` and works 30 ms while high wants the same mutex |
| controller (2), worker (3) | controller runs a state machine and wakes worker through the event group `flags` |
| isr_handler (6) | waits for the semaphore `isr_sem`, given by the interrupt `tick20` every 20 ms |
| timer `tick100` (Tmr Svc) | every 100 ms a software timer's callback works ~1 ms and sends `logger` a task notification |
| logger (3), printer (2) | on a notification logger sends a line to the message buffer `log_mb`; printer receives it |
| rx (4) | the interrupt puts 4 bytes at a time into the stream buffer `rx_sb`; rx wakes when 8 are there |

### 3.2 Things to try first

1. Press **Space** to pause the view.
2. Zoom in with the mouse **wheel** until single bars show.
3. Find a long bar (30 ms) in the `low` column. If the thin line next to it in the `high` column says `lock bus_lock`, high is waiting for the mutex.
4. In the label column on the right, find `low priority 1 → 5 (inherited)`: the moment low inherits high's priority.
5. Click **Statistics Report** on the left for the numbers per task.

How to read this scene in detail: [7.1](#71-a-high-priority-task-is-late-priority-inversion).

### 3.3 Other demos

| Command | What | Needs |
|---|---|---|
| `make demo` | FreeRTOS as a Linux process | gcc |
| `make demo-m3` | Cortex-M3 (QEMU's ARM MPS2 board), UART | clang, lld, qemu-system-arm |
| `make -C examples/freertos-mps2 run-rtt` | the same through a debug probe (RTT) | the same |
| `make -C examples/freertos-mps2 run-snapshot` | a board that crashes, seen afterwards ([8.2](#82-a-stopped-board-snapshots-post-mortem)) | the same |
| `make -C examples/esp-idf run` | ESP32, two CPUs (Espressif's QEMU) | ESP-IDF or Docker |
| `make -C examples/esp-idf CHIP=esp32c3 run` | ESP32-C3, RISC-V, one CPU (Espressif's QEMU) | the same |
| `make -C examples/zephyr run` | Zephyr as a Linux program (native_sim) | a Zephyr tree (`ZEPHYR_BASE`), gcc, ninja |
| `make -C examples/zephyr BOARD=qemu_cortex_m3 ZMODS=~/cmsis run` | Zephyr on Cortex-M3 (QEMU) | the above, the Zephyr SDK's ARM toolchain, the cmsis module ([ZEPHYR.md](ZEPHYR.md) section 2) |
| `make -C examples/threadx-mps2 run` | ThreadX on Cortex-M3 (QEMU's ARM MPS2 board) | clang, lld, qemu-system-arm, `git submodule update --init third_party/threadx` |
| `make -C examples/rtthread-mps2 run` | RT-Thread on Cortex-M3 (QEMU's ARM MPS2 board) | clang, lld, qemu-system-arm, `tools/get-rtthread.sh` (fetches RT-Thread's kernel) |

---

## 4. Attaching a target

### 4.1 FreeRTOS

The steps in detail are in [FREERTOS.md](FREERTOS.md); in short there are four.

1. Add `targets/freertos/scope_freertos.c` to the build, and `include/` and `targets/freertos/` to the include path.
2. At the **very end** of `FreeRTOSConfig.h`:
   ```c
   #define configUSE_TRACE_FACILITY            1
   #define configRECORD_STACK_HIGH_ADDRESS     1
   #define INCLUDE_xTaskGetCurrentTaskHandle   1
   #define INCLUDE_xTaskGetSchedulerState      1
   #define INCLUDE_xTaskDelayUntil             1
   #define INCLUDE_uxTaskGetStackHighWaterMark 1
   #define configQUEUE_REGISTRY_SIZE           16
   #include "scope_freertos.h"
   ```
3. Three functions for your board (`scope_port.h`):
   ```c
   uint64_t scope_port_time(void);                       /* a time that keeps counting up (e.g. the DWT cycle counter) */
   uint64_t scope_port_hz(void);                         /* its frequency */
   void scope_port_write(const uint8_t *buf, size_t n);  /* send to the PC (UART, RTT ...) */
   ```
4. `scope_init()` before `vTaskStartScheduler()`.

Names make the page much easier to read:

```c
vQueueAddToRegistry(rx_queue, "rx_queue");   /* queues, semaphores, mutexes */
scope_name_object(events, "events");          /* event groups, stream and message buffers */
scope_isr_name(1, "uart_rx");                 /* interrupts */

void USART2_IRQHandler(void)
{
    scope_isr_begin(1);                       /* first and last, to time the handler */
    /* ... */
    scope_isr_end(1);
}
```

Software timers take the name given to `xTimerCreate`, and a task that receives notifications gets an object named after it (`notify logger`), with nothing to do.

### 4.2 ESP32 and ESP32-C3 (ESP-IDF)

The same component works on both chips: one line in the project's `CMakeLists.txt`, a few in `sdkconfig.defaults`. See [ESP-IDF.md](ESP-IDF.md).

![ESP32: two CPUs, priority inheritance](../screenshots/en-esp32-trace.png)

### 4.2-1 Zephyr

Add the module (`targets/zephyr` in `ZEPHYR_EXTRA_MODULES`) and to `prj.conf` `CONFIG_TRACING=y`, `CONFIG_TRACING_USER=y`, `CONFIG_GHAZNI_SCOPE=y`. The page shows Zephyr's own priority numbers (lower is more urgent). See [ZEPHYR.md](ZEPHYR.md).

### 4.2-2 ThreadX

Add one C file (`targets/threadx/scope_threadx.c`) to the build, pass three compiler options (`-DTX_INCLUDE_USER_DEFINE_FILE -DTX_ENABLE_EVENT_TRACE -DTX_ENABLE_EXECUTION_CHANGE_NOTIFY`, to the assembly files too), put `#include "scope_threadx.h"` at the end of `tx_user.h` and call `scope_init()` first thing in `tx_application_define`. ThreadX's sources stay as they are. Threads and objects keep the names given to ThreadX when they were created; priorities are shown as ThreadX's own (0 is the most urgent). Interrupt handlers call `_tx_execution_isr_enter()` / `_tx_execution_isr_exit()` first and last. See [THREADX.md](THREADX.md).

### 4.2-3 RT-Thread

Add one C file (`targets/rtthread/scope_rtthread.c`) to the build, turn on `RT_USING_HOOK` and `RT_HOOK_USING_FUNC_PTR` in `rtconfig.h` and call `scope_init()` first thing in `main()`. The recorder sets RT-Thread's hooks itself (scheduler, interrupts, IPC objects, timers, heap, memory pools). Threads and objects keep the names given to RT-Thread; priorities are shown as RT-Thread's own (0 is the most urgent). If another tool (SystemView, ...) uses the same hooks, only one of the two works. See [RTTHREAD.md](RTTHREAD.md).

### 4.3 Receiving on the PC

| Where the target sends the bytes | Command |
|---|---|
| a UART (a USB serial adapter) | `ghazni-scope --serial /dev/ttyUSB0 --baud 921600` (Windows: `COM5`) |
| a debug probe: J-Link's RTT server | `ghazni-scope --tcp localhost:19021` |
| a debug probe: OpenOCD's RTT server | `ghazni-scope --tcp localhost:9090` ([RTT.md](RTT.md)) |
| a debug probe: any GDB server | `ghazni-scope --rtt-gdb localhost:3333 --elf app.elf` |
| a program writing to standard output | `ghazni-scope --exec "program arguments"` |
| anything giving the bytes over TCP | `ghazni-scope --tcp host:port` |
| a saved recording | `ghazni-scope --replay file` |

Then open <http://localhost:8800> in a browser. Another port: `--port 8900`.

**From a phone or another PC**: by default the tool serves the page to this computer only (127.0.0.1). To view it from other devices too, give `--bind 0.0.0.0`:

```sh
ghazni-scope --serial /dev/ttyUSB0 --bind 0.0.0.0
#  ghazni scope: open http://192.168.0.12:8800/?token=Xb3…
```

Open the printed address, **token included**, in the other device's browser. The first visit turns the token into a cookie and drops it from the address bar; any request without it is refused (403). A new token is made at every start; `--token mytoken` keeps one. Whoever has the address sees the target and can type to its console: treat it like a password. The page's data is compressed, so Wi-Fi is fine (about 190 KB/s at 9,000 events a second).

> **Can the UART carry printf too?** Yes. Frames are wrapped in `0x01 … 0x00`, so the tool tells them apart from console text, which shows in the Console view and in the terminal. But do not let another task's printf **cut into the middle of a frame**: share the UART with a mutex.

---

## 5. A tour of the page

![The page](../screenshots/en-statistics.png)

### 5.1 Its parts

| Part | What is there |
|---|---|
| top bar | the OS's name next to the title (`· FreeRTOS`), pause/live, zoom in, out, whole, vertical/horizontal, columns = tasks/CPUs; on the right **window** (the length shown), **events**, **lost**, switches per second, CPUs, **Scope load** |
| second row | bookmark, save and open a recording, snapshot, export (Perfetto), fold the menu and the right panel, light/dark (◐), language (EN/한국어) |
| overview | the CPU use of the whole recording; click or drag to go there; the yellow box = what is shown now |
| left | the list of views |
| centre | the view chosen |
| right | **Selection** (details of what you clicked), **Triggers**, **Bookmarks**, **Actors** (click a name to hide or show that task) |

### 5.2 Controls

| To | Do |
|---|---|
| pause / live | **Space**, or `❚❚` / `● Live` |
| zoom in / out | mouse **wheel**, **+** / **−** |
| move along the time | **drag**, or **Shift + wheel** |
| see the whole recording | **F**, or `⤢` |
| details | **hover** over a bar, line or flag (a tooltip); **click** (details under Selection on the right) |
| bookmark | **B** (at the selected time, or the middle of the window) |
| hide a task | click its name in the actor list on the right |
| go to the Trace View from another view | click a table row or a point in a graph |

### 5.3 Language, theme, saved settings

- **Language**: at first the browser's (Korean for a Korean browser, otherwise English). The `EN` / `한국어` button at the top right switches. Event labels ("producer sent to samples") are English in both.
- **Theme**: `◐` for light or dark.
- Check boxes, hidden tasks, vertical/horizontal, theme, language and bookmarks are kept in the browser for the next time.

---

## 6. The views one by one

Each view: what it shows, how to read it, when to use it.

### 6.1 Trace View — what happened, moment by moment

![Trace View](../screenshots/en-trace-view.png)

**What**: one vertical column per task. Time runs from top to bottom.

**How to read it**

| What you see | Meaning |
|---|---|
| coloured bar (`C0`, `C1` inside) | the task ran, on that CPU |
| pale grey band | ready, but waiting for the CPU (something more urgent runs) |
| a thin line in the middle with vertical text | stopped, and what it waited for: `recv samples` (queue empty), `send → samples` (queue full), `lock bus_lock` (mutex), `take isr_sem` (semaphore), `wait flags` (event group), `recv rx_sb` (stream or message buffer empty), `notify wait` (task notification), `sleep` (vTaskDelay) |
| small triangle | who woke whom |
| interrupt column (`tick20`) | the interrupt handler's time |
| object column (`mutex bus_lock` …) | a mutex: a bar in the colour of the task holding it; queues and semaphores: the count at each give and take; stream and message buffers: bytes; a software timer (`timer tick100`): a bar **while its callback ran**; a task notification (`notify logger`): the moments sent and taken |
| event labels on the right | what happened, in words |

**Check boxes**: idle (when the CPU rested), ready wait, arrows, event labels, fold empty columns (tasks with nothing in the window), blocking reasons, object columns.

**Other layouts**: `Horizontal` (time left to right), `CPU` (columns = CPUs: which CPU ran what).

**When**: nearly always. When another view shows something odd, click it to come here and see that moment.

### 6.2 Event Log — every event in a table

![Event Log](../screenshots/05-event-log.png)

All events in time order. **Filter by kind** at the top (e.g. only signals), **search** for text (e.g. `bus_lock`), click a row to go to that moment in the Trace View. With "window only" off, the whole recording. **CSV** to download.

### 6.3 CPU Load Graph — who used the CPU

![CPU Load Graph](../screenshots/06-cpu-load.png)

Every 100 ms, the CPU use per task, stacked. Height = CPU use (up to 200 % with two CPUs). **When**: to find when the system is busy, and who makes it so.

### 6.4 Actor Instances — how long one round of work takes

![Actor Instances](../screenshots/07-actor-instances.png)

An **instance** = one round of a task: woken (ready), working, stopped again. One dot per instance.
- **Execution time**: the CPU time it used in it.
- **Response time**: from being woken to stopping (waits included).

Switch between them at the top. A **log scale** is the default. **Dots high above the others** are the "now and then it takes long" cases; click one to see that moment in the Trace View.

### 6.5 User Events — values and text your code left

![User Events](../screenshots/08-user-events.png)

The values of `scope_user(channel, value)` as one graph per channel; the text of `scope_printf` in a band at the top and a table below. See [chapter 9](#9-user-events-your-codes-values-and-states).

### 6.6 State Machines — when the state changed

![State Machines](../screenshots/09-state-machines.png)

The timeline of the states given with `scope_state(machine, "STATE")`, how long each state lasted (count, average, maximum), and the transitions. Drag to zoom; double-click switches between the whole recording and the last activity.

### 6.7 Memory Heap — who uses how much memory

![Memory Heap](../screenshots/10-memory-heap.png)

- The graph: heap use per task over time.
- Left table: per task, now, peak, allocations, frees, the largest block.
- Right table: **blocks not freed yet** (address, size, when allocated, how long ago). Look here for leaks.
- Warnings: an allocation at an address not freed yet, a free of an unknown block.
- "(outside tasks)": allocations before the scheduler started or in an interrupt (mostly task stacks and queues). Large and constant, so left out of the graph by default (a check box).

### 6.8 Communication Flow — who talks to whom

![Communication Flow](../screenshots/11-communication-flow.png)

Left = senders (tasks, interrupts), middle = objects (queues, semaphores, mutexes, event groups, buffers, task notifications, timers), right = the tasks that were woken waiting on them. Line width and number = how often (whole recording). For a picture of the system's structure at a glance.

### 6.9 Dependency Graph — just the tasks

![Dependency Graph](../screenshots/12-dependency-graph.png)

The same without the objects: only "who wakes whom".

### 6.10 Object History — one object's life

![Object History](../screenshots/13-object-history.png)

Choose a queue, semaphore or mutex and see, in time order, what happened to it (sent or given, received or taken, the count then). For "who holds this mutex too long?".

### 6.11 Statistics Report — the numbers

![Statistics Report](../screenshots/en-statistics.png)

Per task:

| Column | Meaning |
|---|---|
| instances | how many rounds of work |
| execution min, avg, max | the CPU time of one round |
| response min, avg, max | from being woken to finishing |
| max wake-up latency | the longest wait between ready and getting the CPU |
| CPU time, CPU avg% / window% / now% | since the start / in the window / in the last 0.1 s (one CPU = 100 %) |
| PI | how often its priority was inherited |
| stack | used / size (%) |

Below, per **interrupt**: count, average, maximum, total, CPU %; at the top, the **Scope load** itself.

**Window comparison**: look at one window in the Trace View and press `window → A`, another and `→ B`: the two side by side.

### 6.12-1 Compare — two recordings side by side

![Compare](../screenshots/19-compare.png)

Two recordings (or what is shown now) side by side, per task, interrupt and object. The numbers are the same as the command line's `--compare` ([8.3](#83-comparing-two-recordings-before-and-after)).

1. **Before**: press `What's shown` (what you are looking at: live, or an opened recording) or `File…` (a saved recording).
2. **After**: the same way. Live: choose "before", wait a little, then "after" to see what changed in between.
3. The table: per task CPU %, runs per second, execution, response and wake-up times (average and maximum), heap peak; per interrupt its rate and handling time; per object sends and receives per second.

- **Red**: a task's worst execution, response or wake-up time, its CPU % or an interrupt's worst handling time grew by more than the `Limit` (20 % by default). **Green**: shrank by as much. Tiny changes are noise and stay plain.
- `Changed only`: only rows that changed by 5 % or more.
- `Show this one`: that recording in every other view (Trace View …). Look up the red tasks in the Trace View or Actor Instances.
- `CSV`: the table for a spreadsheet.

**When**: after changing the firmware, to see "what got slower". Record on the same board, under the same conditions, for the same time.

### 6.12 Console — the target's console

![Console](../screenshots/15-console.png)

The target's text between the frames (printf, logs). What you type below is sent to the target (the UART, or the standard input of the `--exec` program).

---

## 7. Finding problems: worked examples

Scenes you can see in the demo (`make demo`), showing how to track common problems down.

### 7.1 A high priority task is late (priority inversion)

**Symptom**: high (priority 5) sometimes takes more than 20 ms to start its work. In the demo high says so itself: `high waited 20 ms for bus_lock` (User Events).

**How to find it**
1. Follow high's column in the Trace View: a long thin line says `lock bus_lock`. That is high blocked, waiting for the mutex; hover over the line for its length.
2. The object column `mutex bus_lock` shows that low held it meanwhile (a bar in low's colour).
3. The label `low priority 1 → 5 (inherited)`: FreeRTOS raised low by priority inheritance. So mid (4), woken in between, cannot push low aside, and low finishes quickly and lets go of the mutex.
4. In Object History, choose `mutex bus_lock`: who took and gave it, and when.

> **Actor Instances and the response times in Statistics do not show this wait.** An instance ends when the task blocks, so high is split into "woken → blocks on the mutex" (short) and "gets the mutex → works → sleeps" (short). The time blocked shows as the blocking line in the Trace View, in Object History, and in values you leave yourself (`scope_printf`, `scope_user`). Time waiting for the CPU (the pale grey band), on the other hand, is part of the response time (7.3).

![Priority inheritance](../screenshots/en-trace-view.png)

**Reading it**: the time high waited = the length of what low did holding the mutex (30 ms). Thanks to inheritance it did not grow by mid's 50 ms too. To shorten it, do less while holding the mutex.

### 7.2 A queue is full and the sender stops

**How to find it**: choose the queue in Object History: "(n waiting)" grows. In the Trace View's `queue samples` column the count piles up, and the sender shows a `send → samples` line: the queue is full and it stopped.

![Queue](../screenshots/02-trace-view-queue.png)

**Reading it**: the receiver (consumer) is slower than the sender. Look at the receiver's statistics (execution time, wake-up latency), and raise its priority, give it less to do or make the queue bigger.

### 7.3 Catching a rare delay (triggers)

A delay that comes once every few minutes is hard to catch by watching. A **trigger** has the tool check every event; when the condition holds it bookmarks the moment and stops the view there.

1. Type `resp consumer >5ms` in the Triggers box on the right and press `Add`.
2. Keep "On a hit, pause and go there" on.
3. Wait. On a hit a ⚑ bookmark appears and the view goes to that moment.

![Trigger](../screenshots/17-trigger.png)

The picture shows why consumer's response took tens of milliseconds: while low ran with its inherited priority (5), consumer (3) sat in a pale grey band (waiting for the CPU).

| Condition | Meaning |
|---|---|
| `resp task >5ms` | response time over 5 ms (`*` = any task) |
| `exec * >1ms` | execution time over 1 ms |
| `lat high >200us` | from woken to getting the CPU, over 200 µs |
| `isr tick20 >50us` | interrupt handling time (name or number) |
| `user 1 >900`, `user 1 <10` | the value of user event channel 1 |
| `state 1 SEND` | state machine 1 enters SEND |
| `heap` | a heap warning |

Times need a unit (`s`, `ms`, `us`). On the command line too: `--trigger "resp consumer >5ms"` (as often as you like).

### 7.4 An interrupt takes long

Look at the **maximum** in the interrupt table at the bottom of the Statistics Report. In the Trace View, hover over a bar in the interrupt's column for its handling time. The trigger `isr name >50us` catches only the long ones. Move long work out of the handler into a task (give a semaphore, let the task do it).

### 7.5 Memory leaks slowly

Sort Memory Heap's **blocks not freed yet** table by "age". Blocks that stay long, and a task whose "now" keeps growing, are the suspects. Click a block to see the moment it was allocated in the Trace View.

### 7.6 The system is too busy

Find the high parts in the CPU Load Graph, look at one in the Trace View, then at "CPU window%" in the Statistics Report to find who does it. A **window comparison** of a normal window (A) and a busy one (B) shows at once what changed.

---

## 8. Recording and sharing

| To | Do |
|---|---|
| keep what came so far in a file | the `Save recording` button (`.gzscope`, up to 8 GB, kept on disk) or `--record raw.bin` |
| look at it again | the `Open recording` button, or `ghazni-scope --replay file` |
| a table in a spreadsheet | each view's `CSV` button (with a BOM, so non-ASCII text survives) |
| another tool | `Export` (Perfetto JSON) → open in <https://ui.perfetto.dev>; or `--perfetto out.json` |
| mark an important moment | **B** for a bookmark; double-click it in the list on the right to name it |

Send a recording to a colleague and they see the same views without the board. When a recording is opened, the triggers set at the time are checked over the whole file again.

### 8.1 Timing tests in CI

Each time the firmware changes, check automatically that "high's response stays under 5 ms" or "interrupt handling stays under 50 µs". `--check` receives for a set time without a browser; if a `--fail-on` condition is met even once, it ends with **exit code 3**.

```sh
ghazni-scope --serial /dev/ttyUSB0 --baud 921600 --check 30 \
    --fail-on "resp high >5ms" --fail-on "isr * >50us" --fail-on lost \
    --junit scope-results.xml --json scope-summary.json
```

- Conditions are written like triggers ([7.3](#73-catching-a-rare-delay-triggers)). Also `lost`: fail if a single event was lost (the measurement cannot be trusted then).
- The output has `pass` or `FAIL` per condition, how often, and the first time and what:
  ```
    FAIL: resp consumer >5ms: 2 hits, first at 0.581759 s: consumer response time 76.009 ms
    pass: isr * >1s: 0 hits
    pass: lost: nothing lost
  ```
- Exit codes: **0** all passed, **1** no stream came, **2** a condition is written wrong, **3** a condition was met.
- `--junit file`: JUnit XML, shown as test results by GitHub Actions, GitLab and Jenkins (one condition = one test).
- `--json file`: the whole summary (per task statistics, interrupts, triggers …) as JSON.
- Recordings too: `ghazni-scope --replay rec.bin --check 0 --fail-on "resp high >5ms"`. Record once on the real board, then try conditions on it.

A GitHub Actions step (firmware run in QEMU):

```yaml
- name: timing checks
  run: |
    pipx install git+https://github.com/bearuse/ghazni-scope
    ghazni-scope --exec "qemu-system-arm -M mps2-an385 -display none -monitor none -serial stdio -kernel build/app.elf" \
      --check 20 --fail-on "resp high >5ms" --fail-on lost --junit scope.xml
```

> An emulator's (QEMU's) time is not a real chip's, and it wobbles more on a busy CI server. In QEMU use generous limits ("not exceeded even when it takes a few times longer"); check the exact limits on the real board.

### 8.2 A stopped board: snapshots (post-mortem)

Even when the board has stopped (HardFault, an endless loop) or there is no way to receive the stream (no UART), **as long as a debugger can attach** you can see what happened just before.

**Why it works**: the recorder puts events into a ring in RAM and does not clear them after sending; they stay until the ring comes round and overwrites them. So the ring always holds **the latest N events** (2048 by default, per CPU). `ghazni-scope` stops the board for a moment through a GDB server, reads the ring and the task and object names, and turns them into the stream the board would have sent. The views, `--check`, triggers and `--fail-on` work as for an opened recording.

```sh
# a debug probe on the board and its GDB server running (OpenOCD :3333, J-Link GDB Server :2331)
ghazni-scope --snapshot-gdb localhost:3333 --elf build/app.elf
#  snapshot: 2048 events over the last 0.502 s (up to 12.345 s on the target's clock), 13 tasks, ...
#  → look at http://localhost:8800
ghazni-scope --snapshot-gdb localhost:3333 --elf build/app.elf --record crash.gzscope   # keep it in a file
```

**From the page**: with the tool already running, press `Snapshot` at the top and give the GDB server's address and the ELF file's path (on this PC; remembered for next time). It shows in every view like an opened recording; `Back to live` returns.

- `--elf` must be the very ELF running on the board: the tool takes the address of `scope_snap` from it (a small table where the recorder describes its RAM). Without the ELF, give that address: `--snapshot-addr 0x2000…`.
- After reading, the tool detaches and the board runs on (GDB's detach). To keep it stopped, stop it again with the debugger.
- While reading, the board stops for a moment (tens of ms).
- No statistics (CPU %, stack): those come only in the stream's 'S' frames. What is worked out from run segments is there (runs, longest run, wake-up latency).

**Flight recorder mode** (`SCOPE_SNAPSHOT=1`), for boards with no UART at all. Compiled with `-DSCOPE_SNAPSHOT=1`:

- there is no `tracer` task and nothing is sent (saving that CPU time and the UART);
- when the ring is full, **the oldest event is overwritten** (in streaming mode the new one is dropped and counted as lost);
- a bigger ring reaches further back: `-DSCOPE_RING_EVENTS=8192` (16 bytes an event, 8192 = 128 KB). The demo makes about 4000 a second, so 8192 is about 2 seconds.

**Try it** (QEMU's GDB server plays the probe):

```sh
make -C examples/freertos-mps2 run-snapshot
```

This runs the Cortex-M3 demo built as a flight recorder in QEMU. After 1.5 s the task `crasher` leaves "about to crash" and executes an invalid instruction: a HardFault, and the board stops. The snapshot taken at 3 s shows, at the very end, the switch to `crasher` and its last words, and nothing after (even the interrupts are blocked). On a real board this is how you see "what ran last".

`tests/run_freertos.py mps2-snapshot` checks both (a running board's snapshot, a crashed board post-mortem). ESP32 (two CPUs) was tried once by hand through Espressif QEMU's GDB server (both CPUs' rings read and merged; not an automated test). Zephyr works with the same command (flight recorder: `CONFIG_GHAZNI_SCOPE_SNAPSHOT=y`; `tests/run_freertos.py zephyr-m3` checks a running board's snapshot). So does ThreadX (`-DSCOPE_SNAPSHOT=1`; `tests/run_freertos.py threadx` checks a running board's snapshot and a crashed board's flight recorder). Not tried yet with real probes (J-Link, ST-Link, ESP32's OpenOCD).

### 8.3 Comparing two recordings (before and after)

After changing the firmware, see in numbers "is it faster, what got slower". On the page with the **Compare** view ([6.12-1](#612-1-compare--two-recordings-side-by-side)), on the command line as below. Record the same length before and after (`--record`, the page's `Save recording`, or a snapshot):

```sh
ghazni-scope --compare before.gzscope after.gzscope
ghazni-scope --compare before.gzscope after.gzscope --changed            # only what changed by 5 % or more
ghazni-scope --compare before.gzscope after.gzscope --max-regress 20     # CI: exit code 3 when worse by more than 20 %
```

The output looks like this (first number = before, second = after):

```
                                  before.gzscope  after.gzscope  change
recording                                 3.387s         3.380s
task consumer
  exec max ms                              2.646          0.869  -67 %
task producer
  exec max ms                              0.260          1.359  +423 %  << worse
isr tick20
  handler max us                           4.000          6.000  +50 %
worse by more than 20 %: 1
  task producer: exec_max_ms 0.260 -> 1.359 (+423 %)
```

| Compared | Meaning |
|---|---|
| CPU % | the share of the recording the task ran (from the run segments, so snapshots compare too) |
| runs/s | runs per second (per second, so recordings of different lengths compare) |
| exec avg/max ms | the CPU time from being woken to stopping again (Actor Instances' execution time) |
| resp avg/max ms | from when it should wake to finishing and stopping (response time) |
| wake lat avg/max ms | from ready to actually getting the CPU (wake-up latency) |
| heap peak B | the most heap the task held at a time |
| interrupts: per s, handler avg/max us | rate, handling time |
| objects: sent/given per s, received/taken per s | sends and gives, receives and takes per second |

- Tasks, interrupts and objects are matched **by name**. One only in one recording shows as `only in before/after`.
- `--max-regress 20` marks a line `<< worse` and ends with exit code 3 when a task's worst response, execution or wake-up time, its CPU % or an interrupt's worst handling time got worse by more than 20 %. Tiny changes (0.05 ms, 0.5 CPU points, 2 µs or less) are noise and not counted.
- `--json file` keeps every number.
- Exit codes: 0 alike or better, 3 worse (`--max-regress`), 2 a file could not be read.

> **Note**: a maximum changes with a single spike. FreeRTOS on Linux (the POSIX demo) can differ a lot between two runs of the same program, as above, because of Linux's scheduler. Compare on a real board or in QEMU, over a long enough time (tens of seconds). Averages are steadier.

### 8.4 Long recordings (minutes, hours)

To save memory the page holds **the last 2 minutes**. Longer recordings can still be looked at.

![A long recording](../screenshots/20-long-recording.png)

- **Saving**: the bytes received are kept in a temporary file on disk, not in memory. `Save recording` downloads all of it, from the start until now (up to 8 GB). The tool's memory does not grow however long it runs.
- **Opening**: a recording longer than 2 minutes (`Open recording` or `--replay`) gets one more strip above the overview: **the whole recording**, its CPU use second by second, with the part loaded now (about 2 minutes) in a yellow box. **Click the strip to load the 2 minutes around that time.** Every view shows that part, with times counted from the start of the recording.
- At first the last 2 minutes are shown.
- When opening, the tool reads the file once to index it (about 250,000 events a second: a little over 5 s for 10 minutes, 20 MB); loading a part then takes about a second.
- `--check`, `--fail-on` and `--compare` look at the **whole** file, as before (whatever part is shown).

---

## 9. User events: your code's values and states

What the RTOS's events cannot tell (sensor values, how many items were processed, your program's state) you can leave yourself.

```c
scope_user(1, adc_value);                            /* User Events: a graph for channel 1 */
scope_printf(2, "packet %u: %d bytes", id, len);     /* User Events: text (%d %u %x %s %c, up to 127 characters) */
scope_print(2, "calibration done");                  /* text without formatting */
scope_state(1, "MEASURE");                           /* State Machines: state machine 1 goes to MEASURE */
```

- Channels are 0–255, state machines 0–63.
- Call them from tasks. They work in interrupts too, but text takes one event per 4 bytes: keep it short.
- To catch a value leaving a range: the trigger `user 1 >900`.

---

## 10. How far to trust the numbers

- **0 lost** means every event the target recorded arrived. Otherwise run bars and blocking information near the loss may be wrong. Fewer losses: a faster UART, a bigger ring (`-DSCOPE_RING_EVENTS`), a higher tracer priority (`-DSCOPE_TASK_PRIO`), or RTT.
- **Times** are measured with the target's timer (`scope_port_time`), not when the PC received them. Their resolution is that timer's (DWT: the CPU clock; ESP32: 1 µs).
- **Scope load** is the CPU the target spends because of Scope (the tracer task and sending). Other tasks' numbers can look that much worse. Usually around 1 %; more on ESP32, which sends through the UART driver.
- **Times from emulators** (QEMU, FreeRTOS on Linux) are only indicative. QEMU does not imitate a chip's speed, and FreeRTOS on Linux jumps now and then because of Linux's scheduler. Look at performance numbers on the real board.
- **Event order**: with several CPUs each records on its own and the tracer merges them by time, so the last 20 ms arrive one round later.

---

## 11. Troubleshooting

| Symptom | Check |
|---|---|
| `ghazni-scope: command not found` | `pipx ensurepath`, then a new terminal |
| `--serial needs pyserial` | `pipx inject ghazni-scope pyserial` |
| the page stays at "waiting for the stream…" | the link (port, baud); `scope_init()` called on the target; the tracer task gets the CPU (it cannot run if a higher priority task never lets go) |
| garbage in the terminal | the same baud on both sides |
| "lost" keeps growing | bandwidth, ring size, priority: [chapter 10](#10-how-far-to-trust-the-numbers) |
| queues and semaphores named `q0`, `sem3` | `vQueueAddToRegistry` and `configQUEUE_REGISTRY_SIZE` > 0 (ESP-IDF: `CONFIG_FREERTOS_QUEUE_REGISTRY_SIZE`) |
| event groups or stream buffers named `grp4`, `sb7` | `scope_name_object(handle, "name")` |
| no interrupt column | `scope_isr_begin/end` in the handler |
| Memory Heap is empty | FreeRTOS's `pvPortMalloc` in use (heap_1–5); ESP-IDF: `CONFIG_HEAP_USE_HOOKS=y`; Zephyr: `k_malloc` (the system heap) |
| the stack column is 0 | `configRECORD_STACK_HIGH_ADDRESS 1`, `INCLUDE_uxTaskGetStackHighWaterMark 1` |
| build error `needs configUSE_TRACE_FACILITY 1` | that line in FreeRTOSConfig.h, and `#include "scope_freertos.h"` at its very end |
| `traceXXX redefined` warnings | another tracer (Tracealyzer, SystemView) or trace macros of your own; use one |
| port 8800 is taken | `--port 8900` |
| the page is slow | zoom in to a shorter window (labels are hidden above 30000 events in the window); reload the page after a long time |

---

## 12. All command line options

```
ghazni-scope [one link] [options ...]
```

**Link** (choose one)

| Option | Meaning |
|---|---|
| `--serial device [--baud rate]` | a serial port (default 1500000 baud, Ghazni's; the FreeRTOS demos use 921600) |
| `--tcp host:port` | bytes over TCP (QEMU, ser2net, J-Link's or OpenOCD's RTT server) |
| `--rtt-gdb host:port` | read an RTT buffer through a GDB server: `--elf app.elf` or `--rtt-addr 0x20000008`, `--rtt-channel name|number` (default Scope), `--rtt-poll ms` (default 10) |
| `--exec "command"` | that program's standard output |
| `--replay file` | a saved recording |
| `--compare before after` | compare two recordings per task, interrupt and object ([8.3](#83-comparing-two-recordings-before-and-after)): `--changed` (only what changed by 5 % or more), `--max-regress percent` (exit code 3 when worse), `--json file` |
| `--snapshot-gdb host:port` | no stream: stop the board for a moment through a GDB server and show the ring's last events ([8.2](#82-a-stopped-board-snapshots-post-mortem)): `--elf app.elf` or `--snapshot-addr address`; with `--record file`, also to a file |
| `--qemu ELF [--smp N]`, `--net address` … | Ghazni only (see Ghazni's documents) |

**Others**

| Option | Meaning |
|---|---|
| `--port 8800` | the web page's port |
| `--bind 0.0.0.0` | let other devices (a phone, another PC) open the page; default `127.0.0.1` (this computer only) |
| `--token TEXT` | the key other devices need with `--bind` (default: a new one at every start) |
| `--record file` | save the bytes received, as they are |
| `--perfetto file.json` | save in Perfetto's format at the end |
| `--trigger "condition"` | a trigger (as often as you like) |
| `--check seconds` | without a browser: receive that long, print a summary, end; for automated tests (with `--replay`, `--check 0`: to the end of the file) |
| `--fail-on "condition"` | with `--check`: exit code 3 if this happens (trigger syntax, or `lost`); as often as you like ([8.1](#81-timing-tests-in-ci)) |
| `--junit file` | with `--check`: the `--fail-on` results as JUnit XML |
| `--json file` | with `--check`: the summary as JSON |
| `--quiet` | no console text in the terminal |
| `--version` | the version |

What `--check` prints:
```
scope: 10657 events, 0 lost, 326 frames, 3488 run segments, 1 CPU(s), 10 tasks
  producer    runs    862  cpu   1.3 %  max slice    2.489 ms  max wake latency   77.420 ms  throttles 0
  ...
```

---

## 13. Glossary

| Term | Meaning |
|---|---|
| task (actor) | a unit of execution the RTOS runs; also called an "actor" on the page |
| run segment | an unbroken time a task held the CPU |
| ready wait | ready to run but waiting for a CPU (the pale grey band) |
| blocked | stopped of its own accord, waiting for something (a queue, semaphore, mutex, event group, buffer, notification, time) |
| instance | one round: woken, working, blocked again |
| execution time / response time | the CPU time used in an instance / its whole length |
| wake-up latency | from the moment of being ready to getting the CPU |
| priority inversion | a high priority task waits for a resource a low priority task holds |
| priority inheritance (PI) | raising, for a while, the priority of the low task holding the resource |
| ISR | an interrupt handler |
| object | a queue, semaphore, mutex, event group, stream or message buffer, software timer, a task's notification |
| task notification | in FreeRTOS, a light signal sent straight to a task (`xTaskNotifyGive` …); Scope makes one object per task notified and shows it as `notify name` |
| software timer | a callback the timer task (`Tmr Svc`) calls when the time comes (`xTimerCreate`) |
| trigger | catching and bookmarking the moment a condition holds |
| lost | events dropped because the target's buffer was full |
| Scope load | the CPU Scope itself uses on the target |
| tracer | the task on the target that collects and sends the events (hidden on the page at first) |
| RTT | a debug probe reading the target's RAM directly to receive data ([RTT.md](RTT.md)) |
| frame | the stream's unit, starting with `0x01` and ending with `0x00` ([PROTOCOL.md](PROTOCOL.md)) |
