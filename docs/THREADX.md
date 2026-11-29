# ThreadX에 Ghazni Scope 붙이기

Eclipse ThreadX(예전 이름 Azure RTOS ThreadX)에서 스레드가 언제 돌았는지, 왜 멈췄는지(어느 세마포어·mutex·큐·이벤트 플래그를 기다렸는지, sleep인지, suspend인지), 우선순위 상속, 인터럽트, 바이트 풀(힙)을 Ghazni Scope로 봅니다. C 파일 하나(`targets/threadx/scope_threadx.c`)와 설정 몇 줄이면 됩니다. **ThreadX 소스는 한 줄도 고치지 않습니다.**

![ThreadX: 우선순위 역전과 상속](../screenshots/threadx-trace.png)

위 그림은 이 저장소의 예제(`examples/threadx-mps2`)를 QEMU의 Cortex-M3 보드(mps2-an385)에서 본 것입니다.
- `low`(우선순위 9)가 mutex `bus_lock`을 잡고 30 ms 일합니다. 오른쪽 `mutex bus_lock` 열의 보라색 막대가 잡고 있던 구간입니다.
- `high`(5)가 같은 mutex를 원하다 막힙니다(`lock bus_lock`). mutex를 `TX_INHERIT`로 만들었기 때문에 그 순간 `low`의 우선순위가 9 → 5로 오릅니다(상속).
- 그래서 `mid`(6)가 끼어들지 못하고, `low`가 mutex를 놓은 뒤에야 50 ms 동안 돕니다(주황 막대).
- `SysTick` 열의 짧은 눈금이 1 ms마다 오는 ThreadX의 틱 인터럽트, `timer0` 열이 20 ms마다 오는 예제의 인터럽트입니다.
- 맨 왼쪽 `System Timer Th`는 ThreadX가 스스로 만드는 **타이머 스레드**(`System Timer Thread`, 이름은 15글자로 잘림)입니다. sleep이 끝나거나 응용 타이머가 만료되면 깨어나 일하고, 할 일이 없으면 스스로 `stopped`(suspend)합니다.

화면의 우선순위는 **ThreadX의 숫자 그대로**입니다(0이 가장 급함).

## 1. 붙이는 법

모두 네 단계입니다. 예제 `examples/threadx-mps2`가 이 네 단계를 그대로 한 것이니 같이 보세요.

**(1) 파일 넣기**: 빌드에 `targets/threadx/scope_threadx.c`를 넣고, include 경로에 `targets/threadx`와 `include`(이 저장소의)를 넣습니다.

**(2) 컴파일 옵션 세 개**: C 파일과 **어셈블리 파일 모두**에 줍니다.

```
-DTX_INCLUDE_USER_DEFINE_FILE          # ThreadX가 tx_user.h를 읽게
-DTX_ENABLE_EVENT_TRACE                # ThreadX의 추적 지점을 켬
-DTX_ENABLE_EXECUTION_CHANGE_NOTIFY    # 문맥 전환·인터럽트 때 알려 달라고
```

> 왜 명령줄에? ThreadX 포트의 어셈블리 파일(`tx_thread_schedule.S` 등)은 `tx_user.h`를 읽지 않습니다. 그런데 문맥 전환 알림은 바로 그 어셈블리 안에서 부르므로, `tx_user.h`에만 쓰면 C는 켜지고 어셈블리는 꺼진 채로 빌드됩니다. 이때 화면에 스위치가 하나도 나오지 않습니다.

`TX_ENABLE_EVENT_TRACE`를 켜도 ThreadX의 추적 버퍼는 쓰지 않습니다(`tx_trace_enable`을 부르지 않으므로 RAM을 먹지 않음). 추적 지점이 ThreadX의 버퍼 대신 Scope의 링으로 갑니다.

**(3) `tx_user.h`의 맨 끝에**:

```c
#define TX_TIMER_TICKS_PER_SECOND   1000UL      /* 여러분의 틱 (예제: 1 ms) */

#include "scope_threadx.h"                      /* 맨 끝 */
```

**(4) 코드**:

```c
#include "tx_api.h"

void tx_application_define(void *first_unused_memory)
{
    scope_init();                               /* 맨 먼저: 스트림을 보내는 스레드 "tracer" */
    scope_isr_name(16 + 8, "timer0");           /* 인터럽트 이름 (예외 번호: 16 + IRQ 번호) */
    ... 여러분의 스레드, 큐, 세마포어 ...
}

void my_irq_handler(void)                       /* 여러분의 인터럽트 처리기 */
{
    _tx_execution_isr_enter();                  /* 처음 */
    ...
    _tx_execution_isr_exit();                   /* 끝 */
}
```

그리고 보드에 맞는 **포트 함수 세 개**(시각, 시각의 주파수, 바이트 보내기)를 씁니다. 2절을 보세요.

이름은 따로 줄 필요가 없습니다. 스레드와 객체의 이름은 **ThreadX에 만들 때 준 이름**(`tx_thread_create(&t, "producer", ...)`, `tx_queue_create(&q, "samples", ...)`)을 그대로 씁니다. 다른 이름을 보이고 싶으면 `scope_name_object(&q, "다른 이름")`.

`scope_user`, `scope_printf`, `scope_state`는 FreeRTOS와 같습니다(매뉴얼 9장).

**(5) 보기**: 보드를 굽고 PC에서

```sh
ghazni-scope --serial /dev/ttyUSB0 --baud 115200
```

브라우저에서 http://127.0.0.1:8800 을 엽니다. 디버그 프로브로 스냅숏을 보는 법은 5절.

## 2. 포트: 보드가 해 줄 일

`targets/threadx/scope_port.h`의 세 함수입니다. 예제는 `examples/threadx-mps2/port.c`.

```c
uint64_t scope_port_time(void);     /* 계속 늘어나는 시각. 가능한 한 촘촘하게 */
uint64_t scope_port_hz(void);       /* 그 시각의 주파수 (예: 25000000) */
void scope_port_write(const uint8_t *buf, size_t n);   /* PC로 바이트 보내기 (UART 등) */
```

- **시각**: Cortex-M이라면 SysTick의 현재 값과 "SysTick이 몇 번 한 바퀴 돌았나"를 합쳐 CPU 클록 단위의 시각을 만듭니다(예제). 사이클 카운터(DWT CYCCNT)가 있는 Cortex-M3/M4/M7이라면 그것을 64비트로 늘려 써도 됩니다. 인터럽트를 막은 채로도 불리므로 막히면 안 됩니다.
- **SysTick을 셀 때 주의**: 예제처럼 SysTick 처리기에서 한 바퀴를 셀 때는 **처리기의 맨 처음**, `_tx_execution_isr_enter()`보다 먼저 세세요. 처리기에 들어온 순간 하드웨어가 "한 바퀴 돌았음" 표시를 이미 지워서, 그 전에 시각을 읽으면 한 바퀴(1 ms) 이르게 나옵니다. 예제가 처음에 이 실수를 해서 SysTick이 1 ms씩 걸리는 것처럼 보였습니다.
- **보내기**: "tracer" 스레드만 부릅니다. 기다려도 됩니다(폴링 UART면 충분). 프레임은 `0x01 … 0x00`으로 감싸여 있어, 0x00·0x01이 없는 보통 글(콘솔 출력)과 같은 UART를 나눠 써도 됩니다.

## 3. 무엇이 보이나

| 화면 | ThreadX에서 오는 곳 |
|---|---|
| 스레드 전환 | 포트가 PendSV에서 부르는 `_tx_execution_thread_exit` / `_enter` |
| 왜 멈췄나 (`recv samples`, `send samples`, `lock bus_lock`, `take isr_sem`, `wait flags`, `sleep`, `stopped`) | 전환될 때 나가는 스레드의 `tx_thread_state`와 `tx_thread_suspend_control_block`(ThreadX가 이미 적어 둔 것) |
| 아무 스레드도 준비되지 않음 | ThreadX에는 idle 스레드가 없습니다. 스케줄러가 기다리는 동안을 CPU의 idle로 그립니다 |
| 깨어남, 누가 누구를 깨웠나 | 추적 지점 `TX_TRACE_THREAD_RESUME` |
| 세마포어 주기·가져가기와 남은 수 | `TX_TRACE_SEMAPHORE_PUT` / `GET` |
| mutex 잡기·놓기(잡은 구간 막대) | `TX_TRACE_MUTEX_GET` / `PUT` |
| 큐 보내기·받기와 들어 있는 메시지 수 | `TX_TRACE_QUEUE_SEND` / `FRONT_SEND` / `RECEIVE` |
| 이벤트 플래그 세우기·받기 | `TX_TRACE_EVENT_FLAGS_SET` / `GET` |
| 우선순위 변화(상속, `tx_thread_priority_change`) | 전환·깨어남 때 스레드의 `tx_thread_priority`를 비교, `TX_TRACE_THREAD_PRIORITY_CHANGE` |
| 시간 초과 | 깨어난 스레드의 `tx_thread_suspend_status`가 성공이 아니면 |
| 인터럽트와 처리 시간 | `_tx_execution_isr_enter` / `_exit` (번호 = 예외 번호, IPSR) |
| 힙(Memory Heap) | 바이트 풀: `tx_byte_allocate`(확장 지점 `TX_BYTE_ALLOCATE_EXTENSION`), `tx_byte_release` |
| 블록 풀: 남은 블록 수, 블록을 기다림 | `TX_TRACE_BLOCK_ALLOCATE` / `RELEASE`. 화면에는 개수 객체(세마포어처럼)로: 가져가면 하나 줄고 돌려주면 하나 늚 |
| 응용 타이머(`tx_timer_create`)가 만료되고 콜백이 도는 구간 | 만들 때(`TX_TRACE_TIMER_CREATE`) 기록기가 콜백 앞에 끼어듦(아래) |
| 통계: 스레드별 CPU 시간, 스택 사용량 | 기록기가 잰 실행 시간. 스택은 ThreadX가 새 스택을 0xEF로 채워 두므로 그 흔적이 남은 곳까지 |

**ThreadX의 추적 지점은 서비스의 맨 앞에 있습니다.** 그래서 기록기는 "지금 객체 상태로 보아 이 호출이 바로 성공하나"를 계산합니다. 예를 들어 세마포어 수가 0보다 크면 `tx_semaphore_get`은 바로 가져갑니다. 바로 안 되면 스레드가 기다리게 되고, 나중에 누군가 깨울 때(`TX_TRACE_THREAD_RESUME`) "기다리던 그 객체를 받았다"를 기록합니다. 화면에서는 FreeRTOS와 똑같이 보입니다.

**응용 타이머.** ThreadX에는 타이머가 만료되는 순간의 추적 지점이 없습니다. 그래서 기록기는 타이머를 만들 때(`tx_timer_create` 안의 추적 지점, 인터럽트가 막힌 동안) 그 타이머의 콜백 자리에 자기 함수를 넣고, 원래 콜백과 인자를 표에 적어 둡니다. 만료되면 기록기 함수가 "타이머 만료"를 기록하고 원래 콜백을 그대로 부릅니다. 여러분의 코드는 달라지지 않습니다. 화면에는 `timer tick100` 열에 콜백이 돈 구간이 막대로 나오고, 그 안에서 한 일(세마포어 주기 등)은 ThreadX의 타이머 스레드가 한 일로 보입니다. 기록기 표는 `SCOPE_MAX_TIMERS`(기본 16)개이고, 넘으면 그 타이머는 기록 없이 그대로 동작합니다. 지운 타이머(`tx_timer_delete`)는 표에서 빠집니다.

**mutex의 우선순위 상속은 깨어남이 아닙니다.** ThreadX는 상속할 때 스레드를 준비 목록에서 잠깐 뺐다 다시 넣습니다(상태 `TX_PRIORITY_CHANGE`). 기록기는 이것을 깨어남으로 세지 않습니다.

### 아직 안 되는 것

- 바이트 풀을 기다리다 받은 할당은 힙에 나오지 않습니다(기다린 이유는 `recv`로 나옴).
- ThreadX SMP(여러 CPU)는 아직 아닙니다.
- 실제 보드로는 아직 해 보지 않았습니다(QEMU의 Cortex-M3에서만 시험). Cortex-M4/M7 포트도 같은 알림 함수를 부르므로 같은 방법으로 될 것입니다.

## 4. 예제: QEMU의 Cortex-M3에서 돌려 보기

보드 없이 PC에서 돌려 볼 수 있습니다. 필요한 것: `clang`, `ld.lld`, `qemu-system-arm`(Ubuntu: `sudo apt install clang lld qemu-system-arm`), 그리고 ThreadX 소스(이 저장소에 서브모듈로 들어 있음).

```sh
git submodule update --init third_party/threadx     # 한 번만
make -C examples/threadx-mps2 run                   # 빌드 → QEMU 실행 → 브라우저로 보기
```

예제에서 일어나는 일(`examples/threadx-mps2/main.c`, FreeRTOS 예제와 같은 이야기):

| 스레드 / 인터럽트 | 우선순위 | 하는 일 |
|---|---|---|
| `producer` → 큐 `samples` → `consumer` | 8, 7 | 몰아서 보내 큐가 가득 참(`send samples`로 막힘), `consumer`가 바이트 풀 `heap`에서 할당·해제 |
| `low` / `mid` / `high` + mutex `bus_lock`(TX_INHERIT) | 9, 6, 5 | 500 ms마다 우선순위 역전과 상속 |
| 세마포어 `done` | | `low`가 주고 `high`가 가져감 |
| `controller` → 이벤트 플래그 `flags` → `worker` | 8, 7 | 비트 두 개, 상태 머신(IDLE → MEASURE → SEND) |
| 인터럽트 `timer0`(20 ms) → 세마포어 `isr_sem` → `isr_handler` | 4 | 인터럽트에서 세마포어 주기 |
| 응용 타이머 `tick100`(100 ms) → 세마포어 `log_sem` → `logger` → 큐 `log_q` → `printer` | 7, 8 | 타이머 콜백은 ThreadX의 타이머 스레드에서. 메시지는 블록 풀 `blocks`의 블록에 담기고 `printer`가 돌려줌 |
| `tracer` | 31 | Scope의 스트림을 보냄(가장 낮은 우선순위) |

예제의 파일:

| 파일 | 내용 |
|---|---|
| `main.c` | 위의 스레드들, `tx_application_define` |
| `startup.c` | 벡터 표, `_tx_initialize_low_level`(SysTick 1 kHz, 예외 우선순위), SysTick 처리기 |
| `port.c` | Scope 포트: SysTick으로 시각, UART0으로 보내기 |
| `tx_user.h` | 틱 1 kHz, `scope_threadx.h` 포함 |
| `Makefile` | ThreadX의 `common/src/*.c`와 Cortex-M3 포트(`ports/cortex_m3/gnu/src/*.S`)를 clang으로 |

## 5. 스냅숏: 스트림 없이, 디버거로 마지막 사건 보기

FreeRTOS와 같습니다(매뉴얼 8.3절). 기록기의 링은 보낸 사건도 덮어쓰기 전까지 갖고 있으므로, 디버거로 RAM을 읽으면 마지막 2048개(기본)를 볼 수 있습니다.

```sh
ghazni-scope --snapshot-gdb 127.0.0.1:3333 --elf build/demo.elf
```

**비행 기록기**(스트림 없이 링만): `-DSCOPE_SNAPSHOT=1`로 빌드하면 tracer 스레드를 만들지 않고, 링이 가득 차면 가장 오래된 것을 버리며 계속 기록합니다. 보드가 멈춘 뒤(HardFault 등) 디버거로 마지막 순간을 봅니다.

```sh
make -C examples/threadx-mps2 run-snapshot   # 1.5초 뒤 일부러 죽는 예제를 QEMU에서 돌리고, 3초 뒤 읽음
```

화면 맨 끝에 `crasher` 스레드로 전환되고, 그 스레드의 마지막 글 "about to crash"가 보입니다.

## 6. 설정 (컴파일 옵션)

| 매크로 | 기본값 | 뜻 |
|---|---|---|
| `SCOPE_RING_EVENTS` | 2048 | 링에 담는 사건 수(2의 거듭제곱, 하나에 16바이트) |
| `SCOPE_MAX_TASKS` / `SCOPE_MAX_OBJECTS` / `SCOPE_MAX_IRQS` | 32 / 32 / 8 | 표 크기 |
| `SCOPE_MAX_TIMERS` | 16 | 만료를 기록하는 응용 타이머 수 |
| `SCOPE_PERIOD_MS` | 10 | tracer가 링을 비우는 주기 |
| `SCOPE_TASK_PRIO` | `TX_MAX_PRIORITIES - 1` | tracer의 우선순위(가장 낮음) |
| `SCOPE_TASK_STACK` | 2048 | tracer의 스택(바이트) |
| `SCOPE_SNAPSHOT` | 0 | 1이면 비행 기록기 |

RAM: 링 32 KiB(2048개) + 표 약 3 KiB + 프레임 버퍼 약 3 KiB + tracer 스택 2 KiB.

## 7. 문제가 생기면

| 증상 | 원인과 해결 |
|---|---|
| 빌드 오류 "Ghazni Scope needs TX_ENABLE_EVENT_TRACE and TX_ENABLE_EXECUTION_CHANGE_NOTIFY" | 1절 (2)의 옵션을 컴파일러 명령줄에 |
| 링크 오류 `_tx_execution_thread_enter`가 두 번 정의됨 | ThreadX의 실행 프로파일 키트(`tx_execution_profile.c`)를 같이 빌드했습니다. 둘 중 하나만 |
| 화면에 스레드는 나오는데 전환이 없음 | 어셈블리 파일에 `-DTX_ENABLE_EXECUTION_CHANGE_NOTIFY`가 빠졌습니다 |
| 인터럽트가 안 보임 | 처리기에서 `_tx_execution_isr_enter()` / `_exit()`를 부르세요. SysTick 처리기도 |
| 인터럽트가 틱 한 주기만큼 길게 보임 | 2절의 "SysTick을 셀 때 주의" |
| 스택 사용량이 0 | `TX_DISABLE_STACK_FILLING`을 켰습니다(스택을 0xEF로 채우지 않음) |
| 객체가 `sem3`, `q1`처럼 보임 | 만들 때 이름을 주지 않았습니다(`TX_NULL`). `scope_name_object`로 |
| 사건 유실(lost) | 링을 키우거나(`SCOPE_RING_EVENTS`), UART를 빠르게, `SCOPE_PERIOD_MS`를 줄이기 |

## 8. 시험

```sh
python3 tests/run_freertos.py threadx
```

예제를 빌드해 QEMU에서 돌리고 도구로 읽어 21가지를 확인합니다: 스트림과 유실 없음, 스레드 이름(타이머 스레드 포함), 우선순위 변환, 객체 이름과 종류, 막힌 이유 일곱 가지(큐 받기·보내기, mutex, 이벤트 플래그, 세마포어 둘, log_q), sleep, mutex 잡은 구간, 매 주기 상속(9 → 5 → 9), 큐가 0에서 8(가득)까지, 세마포어 수, 누가 누구를 깨웠나(열두 갈래, 상속은 깨어남 아님), 인터럽트 번호와 처리 시간(SysTick 수 μs), printf·상태 머신·사용자 값, 바이트 풀, 응용 타이머의 만료와 콜백, 블록 풀의 남은 수, 통계(CPU·스택, tracer 10 % 미만), 전환과 idle, 도는 보드의 스냅숏, 죽은 보드의 비행 기록기. CI에서도 매번 돕니다.
