# ESP32·ESP32-C3 (ESP-IDF)에 Ghazni Scope 붙이기

ESP-IDF는 FreeRTOS를 품고 있지만 일반 FreeRTOS와 몇 가지가 다릅니다. 그래서 따로 준비한 **컴포넌트** `targets/esp-idf/ghazni_scope`를 씁니다. 프로젝트에 두 줄만 더하면 됩니다.

![ESP32: 두 CPU, 우선순위 상속](../screenshots/esp32-trace.png)

같은 컴포넌트가 **ESP32**(Xtensa, CPU 2개)와 **ESP32-C3**(RISC-V, CPU 1개)에서 그대로 돕니다. 칩마다 고칠 것은 없습니다(CPU 수는 기록기가 ESP-IDF 설정에서 알아냄).

위 그림은 이 저장소의 예제(`examples/esp-idf`)를 Espressif의 QEMU(ESP32, CPU 2개)에서 돌린 것입니다. 막대 안의 `C0`, `C1`은 어느 CPU에서 돌았는지입니다. `low`·`mid`·`high`는 CPU 1에 묶었고(같은 CPU여야 우선순위 역전이 생김), 나머지는 두 CPU를 오갑니다.

## 1. 붙이는 법

**(1) 프로젝트의 `CMakeLists.txt`**, `project()` 줄보다 위에:

```cmake
set(EXTRA_COMPONENT_DIRS /path/to/ghazni-scope/targets/esp-idf)
```

**(2) `sdkconfig.defaults`** (또는 `idf.py menuconfig`):

```
CONFIG_FREERTOS_USE_TRACE_FACILITY=y        # 필수: 태스크·큐 번호
CONFIG_FREERTOS_QUEUE_REGISTRY_SIZE=16      # 큐·세마포어·mutex 이름 (0이면 vQueueAddToRegistry가 아무 일도 안 함)
CONFIG_HEAP_USE_HOOKS=y                     # Memory Heap 화면 (선택)
CONFIG_ESP_CONSOLE_UART_BAUDRATE=921600     # UART가 빠를수록 유실이 적음 (선택)
```

**(3) 코드**: 쓰는 컴포넌트의 `REQUIRES`에 `ghazni_scope`를 넣고,

```c
#include "scope_freertos.h"

void app_main(void)
{
    scope_init();                          /* tracer 태스크를 만듦 */
    scope_isr_name(1, "my_timer");         /* 인터럽트 이름 (선택) */
    /* ... 여러분의 태스크 ... */
}
```

이미 스케줄러가 돌고 있는 `app_main`에서 불러도 됩니다. 그보다 먼저 만들어진 ESP-IDF의 태스크(`ipc0`, `ipc1`, `main`, `Tmr Svc` 등)도 이름이 그대로 나옵니다.

**(4) 보기**: 보드를 굽고 PC에서

```sh
idf.py flash
ghazni-scope --serial /dev/ttyUSB0 --baud 921600      # idf.py monitor는 끄고
```

프레임은 콘솔과 같은 UART0으로 나갑니다. ESP-IDF의 로그 줄은 Console 화면에 그대로 나옵니다. 다른 UART로 보내려면 컴포넌트에 `-DSCOPE_UART=UART_NUM_1`을 주세요.

## 2. 컴포넌트가 하는 일 (일반 FreeRTOS와 다른 점)

| 다른 점 | 컴포넌트가 하는 일 |
|---|---|
| ESP-IDF의 `FreeRTOSConfig.h`는 고칠 수 없음(끝에 헤더를 넣을 수 없음) | FreeRTOS 컴포넌트에 `-include scope_freertos.h`를 줌. FreeRTOS는 이미 정의된 trace 매크로를 그대로 두므로 우리 것이 쓰임 |
| 지금 도는 태스크가 `pxCurrentTCBs[CPU]` | 매크로가 그것을 씀 |
| CPU가 2개: 두 CPU가 동시에 이벤트를 씀 | 이벤트 링을 CPU마다 하나씩 두고, 각 CPU는 자기 링에만 씀(인터럽트만 막으면 됨, CPU 사이 잠금 없음). tracer가 시각순으로 합쳐 보냄. 시각은 두 CPU가 같은 시계(`esp_timer`, 1 µs) |
| 세마포어 가져가기, 인터럽트에서 주기에 ESP-IDF만의 매크로 | `traceQUEUE_SEMAPHORE_RECEIVE`, `traceQUEUE_GIVE_FROM_ISR`도 정의 |
| 힙이 FreeRTOS의 `pvPortMalloc`가 아니라 `heap_caps` | `CONFIG_HEAP_USE_HOOKS`의 훅(`esp_heap_trace_alloc_hook`/`_free_hook`)으로 기록. 해제 훅은 크기를 주지 않아 할당 때의 크기를 씀 |
| ESP-IDF가 미리 만드는 mutex·세마포어가 20개쯤, 태스크가 10개쯤 | 객체 96개, 태스크 48개까지 기록 |
| UART 드라이버가 FreeRTOS 큐를 씀(보내기가 이벤트를 만듦) | tracer는 한 번에 그 순간까지 쌓인 것만 보냄(보내며 생긴 이벤트는 다음 차례) |

ESP-IDF가 만든 mutex(`mtx0`, `mtx19` …: newlib 잠금 등)도 객체 열에 보입니다. 이름이 없는 것은 기본 이름이 붙습니다.

## 3. 하드웨어 없이 해 보기 (QEMU)

```sh
cd examples/esp-idf
make                    # ESP-IDF가 설치돼 있으면 그것으로, 없으면 Docker 이미지 espressif/idf:v5.3.2로 빌드
make run                # Espressif의 QEMU(ESP32, CPU 2개)에서 돌리고 http://localhost:8800

make CHIP=esp32c3       # ESP32-C3 (RISC-V, CPU 1개)
make CHIP=esp32c3 run
```

Docker만 있으면 됩니다(이미지 약 3 GB를 처음에 받음). QEMU는 ESP-IDF에 들어 있는 Espressif판을 씁니다(`examples/esp-idf/qemu.sh esp32` 또는 `qemu.sh esp32c3`: ESP32는 `qemu-system-xtensa`, C3는 `qemu-system-riscv32`).

> **C3의 QEMU 시계**: C3 모델은 실행한 명령 수로 시간을 셉니다(`-icount`, 없으면 제대로 돌지 않음). `qemu.sh`는 여기에 `sleep=off`를 줍니다. 그러면 게스트가 쉬는 동안 PC의 시계를 기다리지 않고 다음 타이머로 바로 건너뛰어서, **PC가 빠르든 느리든 게스트 안의 시간 흐름이 똑같습니다**. 대신 게스트 시간이 실제 시간보다 빨리 갈 수 있습니다(이 PC에서 약 4배). 화면의 시각은 게스트의 시각이라 숫자가 틀리지는 않습니다. 처음에는 `sleep=off` 없이 했더니 느린 CI 서버에서 시간이 뒤틀려 시험이 실패했습니다.

칩마다 빌드 폴더와 설정이 따로입니다: `build-esp32/`, `build-esp32c3/`(각자의 `sdkconfig`가 그 안에). 그래서 두 칩을 번갈아 빌드해도 서로 지우지 않습니다. 설정은 `sdkconfig.defaults`를 같이 쓰고, 한 칩에만 줄 것이 생기면 `sdkconfig.defaults.esp32c3`처럼 칩 이름을 붙인 파일에 넣으면 ESP-IDF가 그 칩에서만 더 읽습니다.

예제에서 `low`·`mid`·`high`를 CPU 1에 묶는 것은 CPU가 2개일 때뿐입니다. C3에서는 모두 하나뿐인 CPU에서 돕니다.

**콘솔과 같은 UART를 쓸 때**: ESP-IDF가 남기는 로그 중 일부(부팅, 경고, 패닉)는 UART 드라이버를 거치지 않고 하드웨어에 바로 씁니다. 그런 글이 프레임을 보내는 도중에 끼어들면 그 프레임이 망가집니다(UART에는 검사합이 없음). 도구는 있을 수 없는 내용(알리지 않은 CPU 번호, 모르는 이벤트 종류)을 보고 그 프레임을 통째로 버리고 셉니다(`--check`의 요약에 "damaged frames dropped", `--fail-on lost`도 실패로 봄). 자주 보이면 Scope를 다른 UART로 보내세요(`SCOPE_UART`).

## 4. 확인한 것과 아직 못 한 것

- **확인함 (ESP32)**: `tests/run_freertos.py esp32`가 QEMU의 ESP32(CPU 2개)에서 다른 예제와 똑같은 15가지(유실 0, 막힘 이유, mutex를 잡은 구간, 매 주기 우선순위 상속, 큐·세마포어 개수, 인터럽트, 통신 흐름, 힙, 스택 …)와, 두 CPU가 모두 태스크를 돌리고 CPU 1에 묶은 태스크는 CPU 1에서만 도는지를 확인합니다.
- **확인함 (ESP32-C3)**: `tests/run_freertos.py esp32c3`가 QEMU의 ESP32-C3(RISC-V, CPU 1개)에서 같은 15가지와, 스트림이 CPU 1개라고 알리고 모든 태스크가 CPU 0에서 도는지를 확인합니다.
- 둘 다 모두 통과했고 CI에서 돕니다. ESP-IDF v5.3.2, ESP-IDF의 기본 FreeRTOS(IDF FreeRTOS)입니다.
- **아직 못 함**: 실제 보드(ESP32, ESP32-C3 모두). QEMU가 없는 다른 칩(ESP32-S3, C6 등): 같은 방식이라 될 것으로 보지만 돌려 보지 않았습니다. menuconfig의 "Amazon SMP FreeRTOS" 선택. QEMU에서 Scope 자체 부하가 9~10 %로 나오는데(UART 드라이버), 실제 보드에서는 재 보지 않았습니다.
