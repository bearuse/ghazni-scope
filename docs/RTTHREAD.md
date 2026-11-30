# RT-Thread에 Ghazni Scope 붙이기

RT-Thread에서 스레드가 언제 돌았는지, 왜 멈췄는지(어느 세마포어·mutex·이벤트·메일박스·메시지 큐를 기다렸는지, 쉬는 중인지), 우선순위 상속, 인터럽트, 힙, 메모리 풀, 소프트 타이머를 Ghazni Scope로 봅니다. C 파일 하나(`targets/rtthread/scope_rtthread.c`)와 설정 두 줄이면 됩니다. **RT-Thread 소스는 고치지 않습니다.** RT-Thread가 원래 가진 훅(hook)만 씁니다.

![RT-Thread: 우선순위 역전과 상속](../screenshots/rtthread-trace.png)

위 그림은 이 저장소의 예제(`examples/rtthread-mps2`)를 QEMU의 Cortex-M3 보드(mps2-an385)에서 본 것입니다.
- `low`(우선순위 9)가 mutex `bus_lock`을 잡고 30 ms 일합니다. 오른쪽 `mutex bus_lock` 열의 막대가 잡고 있던 구간입니다.
- `high`(5)가 같은 mutex를 원하다 막힙니다(`lock bus_lock`). RT-Thread의 mutex는 우선순위를 물려주므로 `low`의 우선순위가 9 → 5로 오릅니다(레이블 "low priority 9 → 5 (inherited)").
- `mid`(6)는 `low`가 mutex를 놓은 뒤에야 돕니다(초록 막대).
- `producer`가 몰아서 보내 `queue samples`가 8개까지 차고, `consumer`가 꺼냅니다(객체 열의 숫자).
- `timer`는 RT-Thread의 소프트 타이머 스레드, `main`은 RT-Thread가 `main()`을 돌리는 스레드입니다. 화면 위쪽의 `mutex heap`, `semaphore stimer`는 RT-Thread 자신의 객체(힙을 지키는 mutex, 타이머 스레드가 기다리는 세마포어)입니다.

화면의 우선순위는 **RT-Thread의 숫자 그대로**입니다(0이 가장 급함).

## 1. 붙이는 법

**(1) 파일 넣기**: 빌드에 `targets/rtthread/scope_rtthread.c`를 넣고, include 경로에 `targets/rtthread`와 이 저장소의 `include`를 넣습니다. SCons를 쓰는 BSP라면 `applications/` 아래에 두 디렉터리를 복사하고 그 SConscript에 파일을 더하면 됩니다.

**(2) `rtconfig.h`** (menuconfig: RT-Thread Kernel → Enable system hook, 그리고 hook을 함수 포인터로):

```c
#define RT_USING_HOOK
#define RT_HOOK_USING_FUNC_PTR
```

**(3) 코드**:

```c
#include "scope_rtthread.h"

int main(void)
{
    scope_init();                       /* 맨 먼저: 훅을 걸고 스트림을 보내는 스레드 "tracer"를 만듦 */
    scope_isr_name(16 + 8, "timer0");   /* 인터럽트 이름 (Cortex-M: 예외 번호 = 16 + IRQ 번호) */
    ...
}
```

인터럽트 처리기는 RT-Thread에서 원래 하듯 처음과 끝에 `rt_interrupt_enter()` / `rt_interrupt_leave()`를 부르면 됩니다. 그 두 함수의 훅으로 인터럽트가 기록됩니다.

그리고 보드에 맞는 **포트 함수 세 개**(시각, 시각의 주파수, 바이트 보내기)를 씁니다(`targets/rtthread/scope_port.h`, 예는 `examples/rtthread-mps2/port.c`). ThreadX의 포트와 같습니다([THREADX.md](THREADX.md) 2절).

이름은 따로 줄 필요가 없습니다. 스레드와 객체는 RT-Thread에 만들 때 준 이름(`rt_sem_init(&s, "isr_sem", ...)`)을 그대로 씁니다. 이름 길이는 `RT_NAME_MAX`까지입니다(기본 8글자. 예제는 12). 다른 이름을 보이고 싶으면 `scope_name_object(&obj, "이름")`.

`scope_user`, `scope_printf`, `scope_state`는 FreeRTOS와 같습니다(매뉴얼 9장).

**(4) 보기**: 보드를 굽고 PC에서

```sh
ghazni-scope --serial /dev/ttyUSB0 --baud 115200
```

브라우저에서 http://127.0.0.1:8800 을 엽니다. 콘솔 UART를 같이 쓴다면 `rt_kprintf` 글이 프레임 중간에 끼어들 수 있으니, 가능하면 Scope에는 다른 UART를 쓰세요.

> **훅은 하나씩만 걸립니다.** RT-Thread의 훅은 함수 포인터 하나입니다(`RT_HOOK_USING_FUNC_PTR`). 다른 도구(SystemView, 여러분의 코드)가 같은 훅을 쓰면 나중에 건 쪽만 불립니다.

## 2. 무엇이 보이나

| 화면 | RT-Thread에서 오는 곳 |
|---|---|
| 스레드 전환 | `rt_scheduler_sethook`: 전환마다 (나가는 스레드, 들어오는 스레드) |
| 왜 멈췄나 | 아래 설명 |
| 아무 스레드도 일이 없음 | RT-Thread의 idle 스레드(`tidle0`)를 CPU의 idle로 그림 |
| 세마포어·mutex·이벤트·메일박스·메시지 큐: 주기, 가져가기, 남은 수 | `rt_object_put_sethook`(주기 시작), `rt_object_take_sethook`(가져감), `rt_object_trytake_sethook`(가져가려 함) |
| 깨어남, 누가 누구를 깨웠나 | 주기에서 그 객체를 기다리던 첫 스레드, 자기 타이머가 끝난 스레드(쉬기·시간 초과의 끝), `rt_thread_resume_sethook` |
| 우선순위 변화(mutex 상속) | 전환 때 스레드의 `current_priority`를 비교 |
| 인터럽트와 처리 시간 | `rt_interrupt_enter_sethook` / `_leave` (번호: Cortex-M의 IPSR) |
| 소프트·하드 타이머의 콜백 | `rt_timer_enter_sethook` (스레드마다 있는 자기 타이머는 빼고) |
| 힙 | `rt_malloc_sethook` / `rt_free_sethook` |
| 메모리 풀: 남은 블록 수 | `rt_mp_alloc_sethook` / `rt_mp_free_sethook`. 개수 객체(세마포어처럼)로 |
| 통계: CPU 시간, 스택 사용량 | 기록기가 잰 실행 시간. 스택은 RT-Thread가 새 스택을 `'#'`으로 채워 두므로 그 흔적이 남은 곳까지 |

**왜 멈췄는지.** RT-Thread의 훅은 스레드가 무엇을 기다리는지 알려 주지 않습니다. 그래서 기록기는 스레드마다 **마지막으로 가져가려 한 객체**(`trytake`, 또는 가득 찬 메일박스·큐에 보내려 함)를 기억해 둡니다. 그 스레드가 멈춘 상태(suspend)로 전환되어 나가면 그 객체를 기다리는 것으로, 기억한 객체가 없으면 쉬는 것(`rt_thread_mdelay`, `rt_thread_delay_until`)으로 그립니다. 스레드가 다시 돌기 시작하면 기억을 지웁니다.

**깨어남.** RT-Thread의 `resume` 훅은 `rt_thread_resume()`을 직접 부를 때만 불립니다. 세마포어를 주어 기다리던 스레드가 깨는 길과 쉬기가 끝나는 길은 그 훅을 거치지 않습니다. 그래서 기록기가 그 두 곳에서 깨어남을 스스로 기록합니다: 주기 직전에 그 객체를 기다리는 첫 스레드, 그리고 스레드의 자기 타이머가 끝날 때. 이벤트를 보내 여러 스레드가 함께 깨는 경우에는 첫 스레드만 깨어남으로 보입니다.

**가득 찬 큐에 보내기.** 보내는 스레드가 가득 찬 큐에서 기다렸다가, 받는 쪽이 자리를 만들어 다시 돌게 되면 그때 "보냄"을 기록합니다(RT-Thread는 그 순간을 알려 주지 않음).

### 아직 안 되는 것

- CPU 여럿(`RT_USING_SMP`): 빌드할 때 오류로 알려 줍니다.
- 이벤트를 보내 여러 스레드가 함께 깨면 첫 스레드만 깨어남으로 보입니다.
- 시간 초과(`-RT_ETIMEOUT`)는 따로 표시하지 않습니다(깨어남만 보임).
- 실제 보드로는 아직 해 보지 않았습니다(QEMU의 Cortex-M3에서만 시험). Cortex-M4/M7, RISC-V 등에서는 인터럽트 번호를 읽는 부분(`irq_number`, 지금은 Cortex-M의 IPSR)만 다릅니다.

## 3. 예제: QEMU의 Cortex-M3에서 돌려 보기

보드 없이 PC에서 돌려 볼 수 있습니다. 필요한 것: `clang`, `ld.lld`, `qemu-system-arm`(Ubuntu: `sudo apt install clang lld qemu-system-arm`).

```sh
tools/get-rtthread.sh                        # RT-Thread 5.3.0의 커널 부분을 third_party/rt-thread로 (한 번만)
make -C examples/rtthread-mps2 run           # 빌드 → QEMU 실행 → 브라우저로 보기
```

RT-Thread의 저장소는 보드 지원 코드 때문에 매우 큽니다. 그래서 서브모듈로 두지 않고, `tools/get-rtthread.sh`가 필요한 부분(커널 `src`, `include`, Cortex-M3 포트)만 받습니다. RT-Thread는 Apache-2.0 라이선스입니다.

예제에서 일어나는 일(`examples/rtthread-mps2/main.c`, FreeRTOS·ThreadX 예제와 같은 이야기):

| 스레드 / 인터럽트 | 우선순위 | 하는 일 |
|---|---|---|
| `producer` → 메시지 큐 `samples`(8개) → `consumer` | 8, 7 | 몰아서 보내 큐가 가득 참, `consumer`가 `rt_malloc`/`rt_free` |
| `low` / `mid` / `high` + mutex `bus_lock` | 9, 6, 5 | 500 ms마다 우선순위 역전과 상속 |
| 세마포어 `done` | | `low`가 주고 `high`가 가져감 |
| `controller` → 이벤트 `flags` → `worker` | 8, 7 | 비트 두 개, 상태 기계 |
| 인터럽트 `timer0`(20 ms) → 세마포어 `isr_sem` → `isr_handler` | 4 | 인터럽트에서 세마포어 주기 |
| 소프트 타이머 `tick100`(100 ms) → 세마포어 `log_sem` → `logger` → 메일박스 `log_mb` → `printer` | 7, 8 | 타이머 콜백은 RT-Thread의 타이머 스레드에서, 메시지는 메모리 풀 `blocks`의 블록에 담기고 `printer`가 돌려줌 |
| `tracer` | 30 | Scope의 스트림을 보냄(idle 바로 위) |

예제의 파일:

| 파일 | 내용 |
|---|---|
| `main.c` | 위의 스레드들. RT-Thread의 `main` 스레드에서 돌고, 다 만든 뒤 스스로 멈춤 |
| `startup.c` | 벡터 표, `rt_hw_board_init`(SysTick 1 kHz, 힙), SysTick 처리기 |
| `port.c` | Scope 포트: SysTick으로 시각, UART0으로 보내기 |
| `rtconfig.h` | 손으로 쓴 RT-Thread 설정(menuconfig 없이): 훅, IPC, 힙, 메모리 풀, 소프트 타이머 |
| `libc/sys/` | C 라이브러리 없이 빌드하려고 RT-Thread가 찾는 헤더 두 개 |
| `Makefile` | RT-Thread 커널과 Cortex-M3 포트를 clang으로 |

`main` 스레드의 우선순위를 가장 높게(1) 두었습니다. 그래야 데모 스레드가 모두 만들어진 뒤 함께 시작합니다(낮으면 새로 만든 스레드가 바로 끼어들어 순서가 흐트러짐).

## 4. 스냅숏: 스트림 없이, 디버거로 마지막 사건 보기

FreeRTOS·ThreadX와 같습니다(매뉴얼 8.2절).

```sh
ghazni-scope --snapshot-gdb 127.0.0.1:3333 --elf rtthread.elf
make -C examples/rtthread-mps2 run-snapshot   # 1.5초 뒤 멈추는 예제를 QEMU에서 돌리고, 3초 뒤 읽음
```

비행 기록기(`-DSCOPE_SNAPSHOT=1`)는 tracer 스레드를 만들지 않고 링에 마지막 사건만 남깁니다. 예제의 `crasher` 스레드는 1.5초 뒤 인터럽트를 막고 멈춥니다(RT-Thread의 HardFault 처리기는 내용을 출력한 뒤 계속 돌기 때문에, 예제는 일부러 그 자리에서 멈춥니다).

## 5. 설정 (컴파일 옵션)

| 매크로 | 기본값 | 뜻 |
|---|---|---|
| `SCOPE_RING_EVENTS` | 2048 | 링에 담는 사건 수(2의 거듭제곱, 하나에 16바이트) |
| `SCOPE_MAX_TASKS` / `SCOPE_MAX_OBJECTS` / `SCOPE_MAX_IRQS` | 32 / 32 / 8 | 표 크기 |
| `SCOPE_PERIOD_MS` | 10 | tracer가 링을 비우는 주기 |
| `SCOPE_TASK_PRIO` | `RT_THREAD_PRIORITY_MAX - 2` | tracer의 우선순위(idle 바로 위) |
| `SCOPE_TASK_STACK` | 2048 | tracer의 스택(바이트) |
| `SCOPE_SNAPSHOT` | 0 | 1이면 비행 기록기 |

## 6. 문제가 생기면

| 증상 | 원인과 해결 |
|---|---|
| 빌드 오류 "Ghazni Scope needs RT_USING_HOOK" | `rtconfig.h`에 `RT_USING_HOOK`, `RT_HOOK_USING_FUNC_PTR` |
| 전환이 하나도 안 보임 | `scope_init()`을 부르지 않았거나, 다른 코드가 나중에 `rt_scheduler_sethook`을 다시 걸었습니다 |
| 인터럽트가 안 보임 | 처리기에서 `rt_interrupt_enter()` / `rt_interrupt_leave()`를 부르세요 |
| 객체가 `o12`처럼 보임 | 이름 없이 만들었습니다. `scope_name_object`로 |
| 이름이 잘림 | `RT_NAME_MAX`(기본 8)를 늘리세요 |
| 힙 경고("unknown") | `scope_init()` 전에 할당한 블록을 해제했습니다(예: 끝난 스레드의 스택). 화면에서는 경고로만 보이고 나머지는 정상 |

## 7. 시험

```sh
tools/get-rtthread.sh
python3 tests/run_freertos.py rtthread
```

예제를 빌드해 QEMU에서 돌리고 도구로 읽어 18가지를 확인합니다: 스트림과 유실 없음, 스레드 이름(RT-Thread의 main·timer 스레드 포함), 우선순위 변환, 객체 이름과 종류(스레드의 자기 타이머는 빠짐), 막힌 이유 일곱 가지(큐 받기·보내기, mutex, 이벤트, 세마포어 둘, 메일박스), 쉬기, mutex 잡은 구간과 매 주기 상속(9 → 5 → 9), 큐가 0에서 8까지, 누가 누구를 깨웠나(열한 갈래), 소프트 타이머와 메모리 풀, 인터럽트 번호와 처리 시간, printf·상태 기계·사용자 값, 힙(경고 없음), 통계(CPU·스택, tracer 10 % 미만), 도는 보드의 스냅숏, 멈춘 보드의 비행 기록기. CI에서도 매번 돕니다.
