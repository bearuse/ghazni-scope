# Ghazni Scope

실시간 운영체제(RTOS)에서 **지금 무슨 일이 일어나는지 브라우저로 보는 도구**입니다. Percepio Tracealyzer의 실시간 보기처럼, 어느 태스크가 언제 CPU를 썼는지, 왜 멈췄는지(어느 큐·세마포어·mutex·이벤트 그룹·스트림/메시지 버퍼·태스크 알림을 기다렸는지), 소프트웨어 타이머 콜백이 얼마나 걸렸는지, 인터럽트가 얼마나 걸렸는지, 우선순위 상속이 언제 일어났는지를 시점마다 보여 줍니다. 무료(MIT)입니다.

**지원하는 RTOS**

| RTOS | 기록하는 쪽 | 문서 |
|---|---|---|
| **FreeRTOS** (V11) | 이 저장소의 `targets/freertos` (C 파일 하나 + 헤더) | [docs/FREERTOS.md](docs/FREERTOS.md) |
| **ESP32** (CPU 2개), **ESP32-C3** (RISC-V, CPU 1개): ESP-IDF 5.x | 컴포넌트 `targets/esp-idf/ghazni_scope` (프로젝트에 두 줄) | [docs/ESP-IDF.md](docs/ESP-IDF.md) |
| **Zephyr** (v4.0) | 모듈 `targets/zephyr` (`prj.conf`에 세 줄) | [docs/ZEPHYR.md](docs/ZEPHYR.md) |
| **Eclipse ThreadX** (6.5, Cortex-M) | `targets/threadx` (C 파일 하나, ThreadX는 그대로) | [docs/THREADX.md](docs/THREADX.md) |
| **RT-Thread** (5.3, Cortex-M) | `targets/rtthread` (C 파일 하나, RT-Thread의 훅) | [docs/RTTHREAD.md](docs/RTTHREAD.md) |
| **Ghazni** | Ghazni 커널에 내장 (tracer 태스크) | Ghazni 저장소의 `docs/SCOPE.md` |
| 그 밖의 RTOS | 스트림 형식만 맞추면 됨 | [docs/PROTOCOL.md](docs/PROTOCOL.md) |

**처음이라면 [사용 매뉴얼](docs/MANUAL.md)([PDF](docs/pdf/Ghazni-Scope-Manual.pdf))부터 보세요.** 새 버전을 내는 법은 [docs/RELEASE.md](docs/RELEASE.md). 설치, 첫 실행, 보드에 붙이기, 화면 읽기, 문제 찾기를 순서대로 설명합니다.

![FreeRTOS: low가 mutex를 잡은 동안 high가 막히고, low가 우선순위 5를 물려받음](docs/img/freertos-trace.png)

위 그림은 이 저장소의 FreeRTOS 예제입니다. `high`(우선순위 5)가 `lock bus_lock`으로 막히자 mutex를 잡고 있던 `low`의 우선순위가 1 → 5로 오르고(오른쪽 레이블 "low priority 1 → 5 (inherited)"), 가운데 `mutex bus_lock` 열에 low가 잡고 있던 구간이 보라색 막대로 그려집니다. `consumer`는 `recv samples`(큐가 빔), `isr_handler`는 `take isr_sem`, 그 밖의 태스크는 `sleep`(vTaskDelay)으로 멈춰 있습니다.

## PC 도구 설치

PC 쪽 도구(`ghazni-scope` 명령)는 Python 패키지입니다. Python 3.8 이상만 있으면 되고, 다른 라이브러리는 필요 없습니다.

```sh
# 1) pipx 설치 (한 번만): Ubuntu/Debian  sudo apt install pipx   macOS  brew install pipx
#                         Windows  py -m pip install --user pipx
pipx ensurepath                                                     # 새 터미널부터 명령을 찾음

# 2) ghazni-scope 설치
pipx install git+https://github.com/bearuse/ghazni-scope
pipx inject ghazni-scope pyserial                                   # 시리얼 포트로 받을 때만

# 3) 확인과 실행
ghazni-scope --version
ghazni-scope --serial /dev/ttyUSB0 --baud 921600                    # 그리고 http://localhost:8800
```

- **pipx**는 명령줄 도구를 자기만의 격리된 Python 환경에 설치해 줍니다. 요즘 Ubuntu·Debian은 시스템 Python에 `pip install`을 막아 두므로(`externally-managed-environment` 오류) 이 방법을 권합니다.
- pipx 대신 가상 환경도 됩니다: `python3 -m venv ~/.venvs/scope && ~/.venvs/scope/bin/pip install "ghazni-scope[serial] @ git+https://github.com/bearuse/ghazni-scope"`, 실행은 `~/.venvs/scope/bin/ghazni-scope`.
- 새 버전으로: `pipx upgrade ghazni-scope`.
- 이 저장소를 받아 둔 상태라면 설치하지 않고 저장소 맨 위에서 `python3 -m ghazni_scope ...`로도 됩니다. 아래 `make demo`가 이 방식입니다.
- 저장소가 비공개라면 이 저장소에 권한이 있는 GitHub 계정으로만 설치됩니다(설치할 때 로그인이나 토큰을 물음).
- Ghazni에서는 이 명령을 `make scope`, `tools/ghazni_scope.py`가 찾아 씁니다.

## 3분 만에 해 보기 (Linux)

준비물: `gcc`, `make`, `python3`. 다른 설치는 필요 없습니다.

```sh
git clone --recursive https://github.com/bearuse/ghazni-scope
cd ghazni-scope
make demo                 # FreeRTOS(Linux에서 실행)를 빌드해 띄우고 http://localhost:8800 을 엶
```

브라우저에서 <http://localhost:8800>을 열면 화면이 실시간으로 움직입니다. 멈추려면 Space, 확대·축소는 마우스 휠, 전체 보기는 F. 끝내려면 터미널에서 Ctrl+C.

Cortex-M3 마이크로컨트롤러(QEMU가 흉내 내는 ARM MPS2 보드)에서 같은 예제를 돌리려면 `clang`, `lld`, `qemu-system-arm`을 설치하고:

```sh
sudo apt install clang lld qemu-system-arm
make demo-m3
```

`--recursive`를 빠뜨렸다면 `git submodule update --init`으로 FreeRTOS 커널과 ThreadX를 받으세요.

## 내 FreeRTOS 프로젝트에 붙이기 (요약)

1. `targets/freertos/scope_freertos.c`와 `include/`, `targets/freertos/`를 빌드에 넣습니다.
2. `FreeRTOSConfig.h` 맨 끝에 `#define configUSE_TRACE_FACILITY 1`을 확인하고 `#include "scope_freertos.h"`를 넣습니다.
3. 보드에 맞는 함수 세 개를 씁니다: 시각(`scope_port_time`), 그 주파수(`scope_port_hz`), 바이트 보내기(`scope_port_write`, 보통 UART).
4. `main()`에서 `vTaskStartScheduler()` 전에 `scope_init()`을 부릅니다.
5. PC에서 `ghazni-scope --serial /dev/ttyUSB0 --baud 921600` (설치는 위 'PC 도구 설치').
   UART 대신 디버그 프로브(J-Link, ST-Link + OpenOCD, pyOCD)로 받을 수도 있습니다: [docs/RTT.md](docs/RTT.md).

자세한 단계, 설정 항목, 인터럽트 기록, 메모리 사용량, 문제 해결은 [docs/FREERTOS.md](docs/FREERTOS.md)에 있습니다.

## 화면

| 화면 | 보여 주는 것 |
|---|---|
| Trace View | 태스크마다 열 하나. 실행 구간(색 막대), 준비됐지만 CPU를 기다린 시간(옅은 띠), 막힌 이유(가는 선과 글: `recv samples`, `lock bus_lock`, `wait flags`, `sleep`), 인터럽트마다 열, 객체(큐·세마포어·mutex·이벤트 그룹·버퍼·타이머·태스크 알림)마다 열 |
| Event Log | 모든 이벤트를 시간순 표로, 거르기·찾기 |
| CPU Load Graph | 태스크별 CPU 사용률 |
| Actor Instances | 태스크가 한 번 깨어나 다시 멈출 때까지(인스턴스)의 실행·응답 시간 분포 |
| User Events | `scope_user`(값 그래프), `scope_printf`(글) |
| State Machines | `scope_state`로 알린 상태 변화와 머문 시간 |
| Memory Heap | `pvPortMalloc`/`vPortFree` 사용량, 해제되지 않은 블록 |
| Communication Flow, Dependency Graph | 누가 어느 큐·세마포어에 보내고 누가 받아 깨어났는지 |
| Object History | 객체 하나에 일어난 일을 시간순으로 |
| Statistics Report | 태스크별 실행·응답 시간, CPU %, 스택 사용량, 인터럽트 처리 시간, Scope 자체 부하 |
| Compare | 두 기록(또는 지금 화면)을 태스크·인터럽트·객체별 숫자로 나란히, 나빠진 곳은 빨강 |

화면마다 쓰는 법은 [docs/GUIDE.md](docs/GUIDE.md)에, 모든 화면의 캡처와 설명은 [screenshots/](screenshots/README.md)에 있습니다.

**고치기 전과 후 비교**: `ghazni-scope --compare before.gzscope after.gzscope --max-regress 20`이 태스크·인터럽트·객체별로 숫자를 나란히 보여 주고, 20 %보다 나빠진 것이 있으면 종료 코드 3으로 끝납니다(CI용). [docs/MANUAL.md](docs/MANUAL.md) 8.3절.

**보드가 멈췄을 때**: 스트림이 없어도 디버거(GDB 서버)만 붙이면 기록기의 RAM에 남은 마지막 이벤트를 읽어 같은 화면으로 봅니다(`ghazni-scope --snapshot-gdb localhost:3333 --elf app.elf`). UART가 없는 보드는 아무것도 보내지 않는 비행 기록기 모드(`-DSCOPE_SNAPSHOT=1`)로 쓸 수 있습니다. [docs/MANUAL.md](docs/MANUAL.md) 8.2절.

## 저장소 구성

```
ghazni_scope/         PC 쪽 도구 = Python 패키지 (표준 라이브러리만, pyproject.toml로 설치)
  cli.py              ghazni-scope 명령: 스트림을 받아 웹 화면을 띄움
  protocol.py         프레임 해석
  model.py            분석 (실행 구간, 막힘, 인스턴스, 힙, 트리거 ...)
  web/index.html      브라우저 화면
include/              스트림 형식(scope_proto.h)과 인코더(scope_encode.h): RTOS와 무관, 헤더만
targets/freertos/     FreeRTOS 기록기 (scope_freertos.c/.h, scope_port.h)
targets/threadx/      ThreadX 기록기 (scope_threadx.c/.h, scope_port.h)
targets/rtthread/     RT-Thread 기록기 (scope_rtthread.c/.h, scope_port.h)
examples/
  common/             두 예제가 같이 쓰는 데모 태스크 (큐, mutex, 세마포어, 이벤트 그룹, 버퍼, 타이머, 태스크 알림, 인터럽트)
  freertos-posix/     FreeRTOS를 Linux 프로세스로 (POSIX 포트)
  freertos-mps2/      FreeRTOS를 Cortex-M3에서 (QEMU mps2-an385, UART 출력)
  threadx-mps2/       ThreadX를 Cortex-M3에서 (QEMU mps2-an385, UART 출력)
  rtthread-mps2/      RT-Thread를 Cortex-M3에서 (QEMU mps2-an385, UART 출력; tools/get-rtthread.sh)
tests/                시험 (make test)
docs/                 문서
third_party/          FreeRTOS-Kernel (서브모듈, V11.3.3, MIT), threadx (서브모듈, Eclipse ThreadX 6.5.2, MIT)
```

## 시험

```sh
make test-host        # PC 도구만: 프레임 해석, 분석 모델, C 인코더와 Python 해석기가 맞는지
make test             # + FreeRTOS를 Linux와 Cortex-M3(QEMU)에서 실제로 돌려 확인
make test-ui          # 브라우저로 화면 12개를 열어 오류 없이 그려지는지 (node, playwright 필요)
```

`tests/run_freertos.py`는 예제를 실제로 돌려 받은 스트림에서 다음을 확인합니다: 유실 0, 모든 태스크 이름, 객체 이름과 종류(큐 1, mutex 1, 세마포어 2, 이벤트 그룹 1), 막힌 이유(consumer는 큐, high는 mutex, worker는 이벤트 그룹, isr_handler는 세마포어), mutex를 잡은 태스크와 시간, 매 주기 우선순위 상속(1 → 5 → 1), 큐에 쌓인 개수, 세마포어 개수, 20 ms마다 들어오는 인터럽트와 처리 시간, printf 글·상태 기계·사용자 값, 힙, 스택 사용량, 소프트웨어 타이머 콜백(100 ms마다, 약 1 ms), 태스크 알림·메시지 버퍼·스트림 버퍼의 흐름과 막힌 이유. GitHub Actions가 푸시마다 돌리며, 저장소에서 바로 돌린 것과 `pip install`로 설치한 것 둘 다 시험합니다.

## English summary

**The full user manual in English: [docs/MANUAL.en.md](docs/MANUAL.en.md) ([PDF](docs/pdf/Ghazni-Scope-Manual.en.pdf)).**

Ghazni Scope is a free (MIT) live trace viewer for RTOSes, similar in spirit to Percepio Tracealyzer's live view. A small recorder on the target streams compact, COBS-framed events over any byte channel (UART, stdout, TCP); the `ghazni-scope` host tool (a Python package: `pipx install git+https://github.com/bearuse/ghazni-scope`) decodes them and serves a browser UI with a trace view (per task, per interrupt and per kernel object columns, blocking reasons, priority inheritance), event log, CPU load, instance graphs, user events, state machines, heap tracking, communication flow and statistics.

- ESP32 (dual core) and ESP32-C3 (RISC-V, single core) / ESP-IDF 5.x: the component `targets/esp-idf/ghazni_scope`; add it with `EXTRA_COMPONENT_DIRS` and set `CONFIG_FREERTOS_USE_TRACE_FACILITY=y`. Tested on both in Espressif's QEMU (`make -C examples/esp-idf run`, add `CHIP=esp32c3` for the C3; Docker is enough). See `docs/ESP-IDF.md`.
- FreeRTOS V11: `targets/freertos` hooks FreeRTOS's trace macros (include `scope_freertos.h` at the end of `FreeRTOSConfig.h`, provide three port functions, call `scope_init()`). See `docs/FREERTOS.md`.
- Zephyr v4.0: the module `targets/zephyr` (`ZEPHYR_EXTRA_MODULES`; `CONFIG_TRACING=y`, `CONFIG_TRACING_USER=y`, `CONFIG_GHAZNI_SCOPE=y`): thread switches with what a thread waits on (k_sem, k_mutex, k_msgq), priority inheritance, interrupts; priorities shown as Zephyr's own. Also the system heap, k_event and k_fifo, and snapshots (`--snapshot-gdb`, flight recorder with `CONFIG_GHAZNI_SCOPE_SNAPSHOT=y`). Tested on `native_sim` (`make -C examples/zephyr run` with `ZEPHYR_BASE` set; no cross toolchain) and on Cortex-M3 in QEMU (`BOARD=qemu_cortex_m3`, with the Zephyr SDK's ARM toolchain). See `docs/ZEPHYR.md`.
- Eclipse ThreadX 6.5 (Cortex-M): one C file, `targets/threadx`, fed by ThreadX's own execution change notifications (`TX_ENABLE_EXECUTION_CHANGE_NOTIFY`: switches, interrupts) and trace points (`TX_ENABLE_EVENT_TRACE`: wake-ups, semaphores, mutexes, queues, event flags, the byte pool), with no change to ThreadX: what a thread waits on, priority inheritance, interrupts, the byte pool as the heap, snapshots and the flight recorder; priorities shown as ThreadX's own. Tested on Cortex-M3 in QEMU (`make -C examples/threadx-mps2 run`). See `docs/THREADX.md`.
- RT-Thread 5.3 (Cortex-M): one C file, `targets/rtthread`, fed by RT-Thread's own hooks (`RT_USING_HOOK`: scheduler, interrupts, IPC objects, timers, heap, memory pools), with no change to RT-Thread: what a thread waits on (the last object it tried), priority inheritance, interrupts, soft timers, memory pools as counts, snapshots and the flight recorder. Tested on Cortex-M3 in QEMU (`tools/get-rtthread.sh`, then `make -C examples/rtthread-mps2 run`). See `docs/RTTHREAD.md`.
- Ghazni: the kernel has the recorder built in.
- Other RTOSes: implement the stream format in `docs/PROTOCOL.md` (`include/scope_encode.h` does the encoding).

The page is in English or Korean (from the browser's language; the button at the top right switches and remembers).

![Trace View in English: priority inheritance on FreeRTOS](screenshots/en-trace-view.png)

**Install the host tool** (Python 3.8+, no other dependencies):

```sh
pipx install git+https://github.com/bearuse/ghazni-scope     # Ubuntu/Debian: sudo apt install pipx
pipx inject ghazni-scope pyserial                            # only for --serial
ghazni-scope --serial /dev/ttyUSB0 --baud 921600             # then open http://localhost:8800
```

**Try it without hardware**: `git clone --recursive https://github.com/bearuse/ghazni-scope && cd ghazni-scope && make demo` runs FreeRTOS on Linux (POSIX port) and opens the live view; `make demo-m3` does the same on a Cortex-M3 under QEMU.

**Add it to your FreeRTOS project**:
1. Build `targets/freertos/scope_freertos.c`; add `include/` and `targets/freertos/` to the include path.
2. At the end of `FreeRTOSConfig.h`: `configUSE_TRACE_FACILITY 1`, then `#include "scope_freertos.h"`.
3. Write three port functions: `scope_port_time()` (a free-running timestamp, e.g. the DWT cycle counter), `scope_port_hz()`, `scope_port_write()` (a UART, or an RTT buffer read by a debug probe: `targets/rtt`, then `ghazni-scope --tcp localhost:19021` with J-Link, `--tcp` to OpenOCD's RTT server, or `--rtt-gdb HOST:PORT --elf app.elf` through any GDB server).
4. Call `scope_init()` before `vTaskStartScheduler()`; name interrupts with `scope_isr_name()` and wrap handlers in `scope_isr_begin()`/`scope_isr_end()`; name queues with `vQueueAddToRegistry()`.

The user manual is [docs/MANUAL.md](docs/MANUAL.md) (Korean).

Costs on a Cortex-M3: about 8.7 KB of code and 39 KB of RAM (32 KB of it the event ring, `-DSCOPE_RING_EVENTS=512` makes it 8 KB). The detailed documents (`docs/`) are in Korean.

Before/after: `ghazni-scope --compare before.gzscope after.gzscope --max-regress 20` lists per task, interrupt and object (matched by name) CPU %, rates, worst and average execution, response and wake-up times, handler times, and exits with 3 if any got worse by more than 20 % (manual, 8.3).

Post-mortem: `ghazni-scope --snapshot-gdb localhost:3333 --elf app.elf` stops the target through a GDB server, reads the recorder's last events (its RAM ring keeps them until it wraps) and the names, lets it run on, and shows them like a recording. `-DSCOPE_SNAPSHOT=1` makes a flight recorder: no tracer task, nothing sent, the ring overwrites the oldest (manual, 8.2).

In CI, `ghazni-scope ... --check 30 --fail-on "resp high >5ms" --fail-on lost --junit results.xml` exits with 3 when a timing condition is broken (see the manual, 8.1).

`make test` runs the host unit tests and end-to-end checks on Linux and on a Cortex-M3 under QEMU; `make test-ui` opens every view in a browser (both languages).

## 라이선스

MIT ([LICENSE](LICENSE)). FreeRTOS-Kernel과 Eclipse ThreadX도 MIT입니다. RT-Thread(예제가 받아 쓰는 것, 저장소에는 없음)는 Apache-2.0입니다.
