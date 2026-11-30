# Zephyr에 Ghazni Scope 붙이기

Zephyr RTOS에서 스레드가 언제 돌았는지, 왜 멈췄는지(어느 세마포어·mutex·메시지 큐를 기다렸는지), 우선순위 상속, 인터럽트를 Ghazni Scope로 봅니다. Zephyr **모듈**(`targets/zephyr`) 하나와 설정 몇 줄이면 됩니다.

![Zephyr: 우선순위 역전과 상속](../screenshots/zephyr-trace.png)

위 그림은 이 저장소의 예제(`examples/zephyr`)를 `native_sim`(Zephyr를 Linux 프로그램으로 돌리는 보드)에서 본 것입니다.
- `low`(우선순위 9)가 mutex `bus_lock`을 잡고 30 ms 일합니다. 오른쪽 `mutex bus_lock` 열의 막대가 잡고 있던 구간입니다.
- `high`(5)가 같은 mutex를 원하다 막힙니다(`lock bus_lock`). 그 순간 `low`의 우선순위가 9 → 5로 오릅니다(상속).
- 그래서 `mid`(6)가 끼어들지 못하고, `low`가 mutex를 놓은 뒤에야 돕니다.

화면의 우선순위는 **Zephyr의 숫자 그대로**입니다(작을수록 급함, 음수 = 협조형).

## 1. 붙이는 법

**(1) 모듈 넣기**: 앱의 `CMakeLists.txt`에서 `find_package(Zephyr ...)`보다 위에

```cmake
list(APPEND ZEPHYR_EXTRA_MODULES /path/to/ghazni-scope/targets/zephyr)
```

또는 빌드할 때 `west build ... -- -DZEPHYR_EXTRA_MODULES=/path/to/ghazni-scope/targets/zephyr`.

> **west 작업 공간 없이** CMake를 바로 부를 때(예: `cmake -B build -DBOARD=...`)는 Zephyr가 모듈 목록을 읽지 않아 위 줄이 무시됩니다. 그때는 `-DZEPHYR_MODULES=/path/to/ghazni-scope/targets/zephyr`를 주세요(예제의 Makefile이 알아서 합니다). 작업 공간 안에서는 `ZEPHYR_MODULES`를 주지 마세요. west가 아는 다른 모듈(HAL 등)이 빠집니다.

**(2) `prj.conf`**:

```
CONFIG_TRACING=y
CONFIG_TRACING_USER=y          # Zephyr의 "사용자 정의 추적" 훅
CONFIG_GHAZNI_SCOPE=y
CONFIG_SERIAL=y                # 스트림은 콘솔 UART로
CONFIG_INIT_STACKS=y           # 통계에 스택 사용량 (선택)
CONFIG_THREAD_STACK_INFO=y     # (선택)
```

**(3) 코드** (선택): 스레드 이름과 객체 이름을 주면 화면이 읽기 쉬워집니다.

```c
#include "scope_zephyr.h"

K_MSGQ_DEFINE(samples, sizeof(uint32_t), 8, 4);
K_MUTEX_DEFINE(bus_lock);

int main(void)
{
    k_thread_name_set(t_producer, "producer");    /* 스레드 이름 (CONFIG_THREAD_NAME) */
    scope_name_object(&samples, "samples");       /* k_msgq, k_mutex, k_sem 이름 */
    scope_name_object(&bus_lock, "bus_lock");
    scope_isr_name(15, "sys_clock");              /* 인터럽트 이름 (Cortex-M: 15 = SysTick) */
    ...
}
```

이름을 주지 않으면 `sem2`, `mtx1`, `q0` 같은 기본 이름(종류 + 번호)과 `thread3`이 붙습니다.

`scope_user`, `scope_printf`, `scope_state`는 FreeRTOS와 같습니다(매뉴얼 9장).

**(4) 보기**: 보드를 굽고 PC에서

```sh
ghazni-scope --serial /dev/ttyACM0 --baud 115200
```

프레임은 `zephyr,console`로 고른 UART로 나갑니다. Zephyr의 printk 글도 같은 UART로 나오며 Console 화면에 보입니다. 단, 다른 스레드의 printk가 프레임 **중간에 끼어들 수 있으니** 많이 쓰는 앱은 `scope_printf`를 쓰거나 콘솔을 다른 UART로 옮기세요.

## 2. 하드웨어 없이 해 보기 (native_sim, QEMU Cortex-M3)

Zephyr 소스 트리만 있으면 됩니다. `native_sim`은 Zephyr를 Linux 프로그램으로 빌드하므로 크로스 컴파일러가 필요 없습니다(PC의 gcc로 충분).

```sh
# 한 번만: Zephyr v4.0.0 소스와 Python 패키지
git clone --depth 1 --branch v4.0.0 https://github.com/zephyrproject-rtos/zephyr ~/zephyr
python3 -m venv ~/zephyr-venv && . ~/zephyr-venv/bin/activate
pip install -r ~/zephyr/scripts/requirements-base.txt
sudo apt install ninja-build device-tree-compiler

# 빌드하고 보기
export ZEPHYR_BASE=~/zephyr
make -C examples/zephyr run          # http://localhost:8800
```

`west` 작업 공간(west init/update)은 없어도 됩니다. 예제의 Makefile이 CMake를 직접 부릅니다.

`native_sim`의 시간은 **시뮬레이션 시간**입니다.
- 코드는 시간을 쓰지 않습니다(CPU 일이 0초). 시간이 가는 것은 `k_sleep`, `k_busy_wait`, 타이머뿐입니다. 그래서 실행 구간의 길이는 `k_busy_wait`를 쓴 `low`, `mid`에서만 보입니다.
- 기본으로 PC가 할 수 있는 만큼 빨리 돕니다. 사람이 보는 속도로 돌리려면 `--rt`를 붙입니다: `make run` 대신 `ghazni-scope --exec "examples/zephyr/build-native_sim_native_64/zephyr/zephyr.exe --rt"`.
- 실제 보드에서는 코드가 쓰는 시간도 보입니다. 아래 Cortex-M3가 그렇습니다.

**Cortex-M3 (QEMU)**: 실제 칩처럼 코드가 시간을 씁니다(실행 시간, CPU %, SysTick). Zephyr SDK의 ARM 컴파일러와 `cmsis` 모듈이 더 필요합니다.

```sh
# 한 번만: SDK(작은 판) + ARM 컴파일러, cmsis 모듈 (Zephyr v4.0.0의 west.yml에 적힌 판)
cd ~ && curl -sL https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v0.17.0/zephyr-sdk-0.17.0_linux-x86_64_minimal.tar.xz | tar xJ
curl -sL https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v0.17.0/toolchain_linux-x86_64_arm-zephyr-eabi.tar.xz | tar xJ -C zephyr-sdk-0.17.0
zephyr-sdk-0.17.0/setup.sh -c
git init -q ~/cmsis && git -C ~/cmsis fetch -q --depth 1 https://github.com/zephyrproject-rtos/cmsis 4b96cbb174678dcd3ca86e11e1f24bc5f8726da0 && git -C ~/cmsis checkout -q FETCH_HEAD
sudo apt install qemu-system-arm

# 빌드하고 보기
export ZEPHYR_BASE=~/zephyr ZEPHYR_SDK_INSTALL_DIR=~/zephyr-sdk-0.17.0
make -C examples/zephyr BOARD=qemu_cortex_m3 ZMODS=~/cmsis run
```

보드마다 빌드 폴더가 따로입니다(`build-native_sim_native_64/`, `build-qemu_cortex_m3/`). west 작업 공간 안이라면(`west update`로 모듈을 다 받았다면) `ZMODS`는 없어도 됩니다.

## 3. 예제에서 일어나는 일

`examples/zephyr/src/main.c` (FreeRTOS 예제와 같은 이야기를 Zephyr의 객체로):

| 스레드 (우선순위) | 하는 일 | 화면에서 볼 것 |
|---|---|---|
| producer (8) | `k_msgq` `samples`에 보냄: 5 ms마다, 40개 중 10개는 1 ms마다(큐가 참). 10개마다 `scope_user` | `send → samples`(가득), 큐에 쌓인 수 |
| consumer (7) | 큐에서 받고 2 ms 쉼(틱 때문에 약 3 ms). 50개마다 `scope_printf` | `recv samples` |
| low (9) / mid (6) / high (5) | 500 ms마다 low가 `k_mutex` `bus_lock`을 잡고 30 ms 바쁨(`k_busy_wait`), high가 원함, mid가 50 ms 바쁨 | `lock bus_lock`, low의 우선순위 9 → 5 → 9 |
| (k_timer `tick20`) | 20 ms마다 타이머 함수(시스템 시계 인터럽트 안)가 `k_sem` `isr_sem`을 줌 | 인터럽트 `sys_clock` → `isr_sem` |
| isr_handler (4) | `isr_sem`을 기다림 | `take isr_sem` |
| consumer (7) | 받을 때마다 `k_malloc`(64~256바이트), 쉰 뒤 `k_free` | Memory Heap |
| controller (8) | 40 ms마다 상태 기계 IDLE → MEASURE → SEND, SEND에서 `k_event` `flags`에 비트 0x3 | State Machines |
| worker (7) | `flags`의 비트를 기다렸다가 2 ms 일하고 `k_fifo` `jobs`에 일감 하나 | `wait flags` |
| worker (7) | 일감은 `k_mem_slab` `job_slab`(블록 4개)에서 받은 블록에 담음 | `job_slab` 열: 남은 블록 4 → 3 → 4 |
| printer (8) | `jobs`에서 받음, 10개마다 `scope_printf`, 블록을 돌려주고 일감 번호 4바이트를 `k_pipe` `log_pipe`에 씀 | `recv jobs`, `log_pipe` 열: 안에 있는 바이트 수 |
| logger (7) | `log_pipe`에서 8바이트씩 읽음(일감 두 개마다 깨어남) | `recv log_pipe` |
| controller (8) | 상태가 바뀔 때마다 자기 힙 `k_heap` `scratch`에서 32~64바이트를 받았다 돌려줌(`k_heap_alloc`/`k_heap_free`) | Memory Heap(시스템 힙이 아닌 힙도) |

## 4. 모듈이 하는 일

Zephyr의 추적 방식 중 `CONFIG_TRACING_USER`는 스레드 전환, 준비됨, 기다림(pend), 우선순위 변경, 인터럽트 들어감·나옴만 앱에 알려 줍니다. **무엇을** 기다리는지는 알려 주지 않습니다. 그래서 모듈은 자기 `tracing_user.h`를 Zephyr의 것보다 앞에 두고(include 경로 맨 앞), 그 안에서 Zephyr의 원래 헤더를 그대로 가져온 뒤(`#include_next`) 아래 훅만 바꿔 끼웁니다. Zephyr의 파일은 고치지 않습니다.

| Zephyr에서 일어난 일 | Scope 이벤트 | 화면 |
|---|---|---|
| 스레드 전환 | switch (+ 나가는 스레드가 멈춘 이유) | 실행 구간, 막힘 선 |
| 스레드가 준비됨 | wake | 준비 대기, 깨어남 지연 |
| `k_sem_take`, `k_mutex_lock`, `k_msgq_get`에서 막힘 | recv + 객체 | `take isr_sem`, `lock bus_lock`, `recv samples` |
| `k_msgq_put`에서 막힘(가득) | send + 객체 | `send → samples` |
| `k_event_wait`에서 막힘 | wait + 객체 | `wait flags` |
| `k_fifo_get`, `k_lifo_get`, `k_queue_get`에서 막힘 | recv + 객체 | `recv jobs` |
| `k_sleep`, `k_msleep` | sleep | `sleep` |
| `k_mem_slab_alloc`에서 막힘(블록 없음) | recv + 객체 | `recv job_slab` |
| `k_pipe_put`/`k_pipe_write`에서 막힘(가득), `k_pipe_get`/`k_pipe_read`에서 막힘 | send / recv + 객체 | `recv log_pipe` |
| `k_poll`에서 기다림 | wait(객체 없음) | `wait` |
| 그 밖의 기다림(`k_heap_alloc`이 빈 힙에서 기다림 등) | recv(객체 없음) | `recv` |
| `k_sem_give`, `k_mutex_unlock`, `k_msgq_put`, `k_event_post`/`set`, `k_fifo_put` 등 (ISR 포함) | signal | 깃발, 객체 열, 화살표 |
| `k_sem_take`, `k_mutex_lock`, `k_msgq_get`, `k_event_wait`, `k_fifo_get` 성공 | take | 객체 열(mutex는 잡은 구간 막대) |
| `k_mem_slab_alloc` / `k_mem_slab_free` | take / signal (남은 블록 수) | 객체 열(세마포어처럼 개수) |
| `k_pipe` 쓰기 / 읽기 | signal / take (안에 있는 바이트 수) | 객체 열(스트림 버퍼처럼) |
| `k_malloc`, `k_calloc`, `k_aligned_alloc`, `k_free` (시스템 힙), `k_heap_alloc`, `k_heap_aligned_alloc`, `k_heap_free`, `k_heap_realloc` (다른 힙) | heap | Memory Heap |
| 우선순위 변경(상속 포함) | prio | "low priority 9 → 5 (inherited)" |
| 인터럽트 | irq, irqend | 인터럽트 열 |

- 시각은 하드웨어 사이클 카운터(`k_cycle_get_64`, 32비트면 넓혀서)입니다.
- 이벤트는 RAM의 링(기본 2048개)에 넣고, 우선순위가 낮은 `tracer` 스레드가 10 ms마다 보냅니다(FreeRTOS 기록기와 같은 방식, 같은 스트림 형식).
- 세마포어를 줄 때의 "준 뒤 개수"는 Zephyr가 기다리던 스레드를 깨우기 전에 기록하므로 계산한 값입니다(기다리는 스레드가 있으면 0, 없으면 개수 + 1).
- `k_fifo`·`k_queue`는 개수를 세지 않으므로, 객체 열의 숫자는 기록기가 본 넣기·꺼내기로 센 것입니다(`k_queue_append_list`처럼 여러 개를 한 번에 넣는 것은 하나로 셉니다).
- 힙: 모든 힙을 기록합니다. Zephyr의 `k_heap_free` 훅은 어느 블록인지 넘겨주지 않고, 할당 훅은 크기를 넘겨주지 않습니다. 그래서 훅이 불리는 함수 자신의 변수(`mem`, `bytes`, `size`: 4.0과 4.5에서 이름이 같음)를 씁니다. 시스템 힙은 `k_malloc`·`k_free` 쪽 훅으로, 다른 힙은 `k_heap` 쪽 훅으로 기록하고, 한 호출이 다른 호출 안에서 불리는 경우(4.0의 `k_malloc` → `k_aligned_alloc`)는 한 번만 셉니다. 시스템 힙의 `k_realloc`은 기록하지 않습니다. 화면의 주소는 블록의 시작입니다(`k_malloc`의 경우 Zephyr가 앞에 두는 힙 포인터 바로 뒤, 호출한 쪽이 받은 주소).
- `k_mem_slab`은 남은 블록 수를 세는 객체로 보입니다. `k_pipe`는 스트림 버퍼처럼 안에 있는 바이트 수로 보이는데, 쓰는 쪽이 기다리던 읽는 쪽 버퍼에 바로 복사하면 파이프 자신의 개수는 0으로 남으므로 기록기가 쓴 바이트에서 읽은 바이트를 빼서 셉니다.
- **Zephyr 버전**: v4.0과 v4.5에서 시험합니다. 그 사이 Zephyr가 훅 이름(`k_sleep`의 `sleep` → `sleep_ticks`), 힙의 경로, 파이프(`k_pipe_put`/`get` → `k_pipe_write`/`read`)를 바꿨는데 기록기는 양쪽 이름을 다 갖고 있습니다. 예제는 Zephyr 트리를 보고 설정을 고릅니다(`examples/zephyr/conf/`: 4.0의 `CONFIG_PIPES`, native_sim의 UART 이름).
- **Cortex-M의 SysTick**: Zephyr는 SysTick 처리기(시스템 시계)를 벡터 표에서 바로 부르므로 인터럽트 들어감·나옴을 알려 주지 않습니다. 그래서 그 안에서 세마포어를 주는 등 무언가를 하면 기록기가 인터럽트를 스스로 엽니다(번호는 CPU에서 읽음: 15 = SysTick). 끝 시각은 그 인터럽트가 한 마지막 일의 시각이라, 처리 시간이 실제보다 조금 짧게 보일 수 있습니다. 다른 인터럽트(IRQ)는 Zephyr가 알려 줍니다.

설정 (`prj.conf`, 모두 선택):

| 설정 | 기본 | 뜻 |
|---|---|---|
| `CONFIG_GHAZNI_SCOPE_RING_EVENTS` | 2048 | 링 크기(2의 거듭제곱, 하나에 16바이트) |
| `CONFIG_GHAZNI_SCOPE_MAX_THREADS` | 32 | 기록할 스레드 수 |
| `CONFIG_GHAZNI_SCOPE_MAX_OBJECTS` | 32 | 세마포어·mutex·메시지 큐·이벤트·큐·메모리 슬랩·파이프 수 |
| `CONFIG_GHAZNI_SCOPE_PERIOD_MS` | 10 | tracer가 보내는 간격 |
| `CONFIG_GHAZNI_SCOPE_PRIORITY` | 14 | tracer의 우선순위 |
| `CONFIG_GHAZNI_SCOPE_SNAPSHOT` | n | 비행 기록기: tracer 없음, 보내지 않음, 링이 차면 오래된 것을 덮어씀(아래 5절) |

## 5. 멈춘 보드 보기 (스냅숏)

FreeRTOS와 똑같이, 디버거(GDB 서버)만 붙이면 기록기의 링에 남은 마지막 이벤트를 읽어 봅니다([MANUAL.md](MANUAL.md) 8.2절).

```sh
ghazni-scope --snapshot-gdb localhost:3333 --elf build/zephyr/zephyr.elf
```

UART를 쓰지 않는 보드는 `prj.conf`에 `CONFIG_GHAZNI_SCOPE_SNAPSHOT=y`(비행 기록기)를 넣으세요. 기록기는 스레드 이름의 사본을 자기 표에 두므로 디버거가 Zephyr의 스레드 구조를 몰라도 됩니다.

## 6. 확인한 것과 아직 못 한 것

- **확인함 (native_sim)**: `tests/run_freertos.py zephyr`가 Zephyr v4.0.0과 v4.5.0의 `native_sim/native/64`에서 확인합니다: 유실 0, 스레드 이름(idle과 부팅용 임시 스레드는 빠짐), 우선순위, 객체 이름과 종류, 막힌 이유(consumer는 큐, producer는 가득 찬 큐, high는 mutex, isr_handler는 세마포어), mutex를 잡은 구간, 매 주기 우선순위 상속 9 → 5 → 9, 큐가 차고 비는 것, 통신 흐름, 인터럽트(20 ms마다), `k_event`·`k_fifo`의 흐름과 막힌 이유, 시스템 힙과 따로 만든 힙, `k_mem_slab`의 남은 블록, `k_pipe`의 바이트 수와 깨움, 글·상태 기계·사용자 값, 통계.
- **확인함 (Cortex-M3, QEMU)**: `tests/run_freertos.py zephyr-m3`가 같은 것과, 스레드가 실제로 쓴 CPU 시간, SysTick 인터럽트, 도는 보드의 스냅숏(QEMU의 GDB 서버)을 확인합니다. 비행 기록기 모드는 손으로 한 번 해 봤습니다.
- **확인함 (CPU 2개, SMP)**: `tests/run_freertos.py zephyr-smp`가 `qemu_x86_64`(QEMU, CPU 2개)에서 같은 것과, 두 CPU 모두에서 데모 스레드가 도는지, 유실·망가진 프레임이 없는지를 확인합니다. Zephyr SDK의 x86_64 도구와 `qemu-system-x86_64`가 필요합니다(`make BOARD=qemu_x86_64 run`).
- 넷 다(4.0과 4.5의 native_sim, 4.0의 Cortex-M3, 4.0의 x86_64 SMP) CI에서 돕니다.
- **x86**: 기록기가 인터럽트 번호를 읽지 못해 모든 인터럽트가 0번으로 보입니다(예제에서는 시스템 시계 하나뿐이라 `sys_clock`으로 이름 붙임). 부팅 맨 처음(시스템 시계가 준비되기 전, PRE_KERNEL_2까지)은 기록하지 않습니다. x86의 HPET처럼 드라이버가 연결하기 전에는 시계를 읽을 수 없는 보드가 있기 때문입니다.
- **아직 못 함**: 실제 보드, `k_poll`이 무엇을 기다리는지(훅이 알려 주지 않아 객체 없이 `wait`로만), 시스템 힙의 `k_realloc`, Cortex-M3 예제는 v4.0에서만(v4.5는 Zephyr SDK 1.0이 필요해 아직 안 돌려 봄), v4.0과 v4.5 사이의 버전(같은 훅을 쓰므로 될 것으로 봄).
