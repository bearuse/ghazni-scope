# 스크린샷

Ghazni Scope의 대표 화면입니다. 모두 이 저장소의 FreeRTOS 예제(`make demo`: FreeRTOS를 Linux에서 실행)를 실시간으로 받으며 찍었습니다. 화면마다 쓰는 법은 [docs/GUIDE.md](../docs/GUIDE.md)에 있습니다.

예제에서 일어나는 일(자세히는 [docs/FREERTOS.md](../docs/FREERTOS.md) 8절):
- `producer` → 큐 `samples` → `consumer`
- `low`·`mid`·`high`와 mutex `bus_lock`: 매 주기 우선순위 역전과 상속
- `controller` → 이벤트 그룹 `flags` → `worker`
- 20 ms마다 인터럽트 `tick20` → 세마포어 `isr_sem` → `isr_handler`
- 100 ms마다 소프트웨어 타이머 `tick100` → 태스크 알림 → `logger` → 메시지 버퍼 `log_mb` → `printer`
- 인터럽트 → 스트림 버퍼 `rx_sb` → `rx`

## Trace View

### 1. 우선순위 역전과 상속
![Trace View](01-trace-view.png)

- `high`가 `lock bus_lock`으로 막힙니다.
- mutex를 잡고 있던 `low`의 우선순위가 1 → 5로 오릅니다(오른쪽 레이블 "low priority 1 → 5 (inherited)").
- 가운데 `mutex bus_lock` 열에 `low`가 mutex를 잡은 구간이 보라색 막대로 그려집니다.
- `low`가 mutex를 풀고 나서야 `mid`가 실행됩니다.

### 2. 큐와 이벤트 그룹
![큐와 이벤트 그룹](02-trace-view-queue.png)

- `producer`가 큐에 보내면 `recv samples`로 막혀 있던 `consumer`가 깨어납니다(화살표).
- `controller`가 상태 SEND에서 비트를 세우면 `wait flags`로 기다리던 `worker`가 일합니다.

### 2-1. 소프트웨어 타이머, 태스크 알림, 스트림·메시지 버퍼
![타이머, 알림, 버퍼](18-timer-notify-buffers.png)

- `Tmr Svc`(타이머 태스크) 줄의 막대가 타이머 `tick100`의 콜백입니다. 오른쪽 `timer tick100` 열에도 같은 길이(약 1 ms)의 막대가 그려집니다.
- 콜백 끝에 `logger`에게 알림을 보냅니다(레이블 "Tmr Svc notified logger (value 1)", `notify logger` 열). `notify wait`로 기다리던 `logger`가 깨어나 메시지 버퍼 `log_mb`에 보내고, `recv log_mb`로 기다리던 `printer`가 받습니다.
- 위쪽의 "ISR sent to stream buffer rx_sb (4 bytes waiting)": 인터럽트가 스트림 버퍼에 4바이트를 넣었습니다. `stream buffer rx_sb` 열의 숫자가 버퍼에 있는 바이트 수입니다.

### 3. 가로 보기
![가로 보기](03-trace-view-horizontal.png)

1번과 같은 구간을 가로로 본 것입니다. 시간이 왼쪽에서 오른쪽으로 흐르고, 아래쪽에 인터럽트와 객체(mutex, 세마포어, 큐, 이벤트 그룹)의 줄이 있습니다.

### 4. 넓게 보기 (1초)
![1초 구간](04-trace-view-zoomed-out.png)

1초 구간입니다. 500 ms마다 반복되는 역전(`low`의 짙은 막대와 mutex 열), 몰아서 보내는 `producer`, 20 ms마다 오는 인터럽트가 한눈에 보입니다. 휠로 확대·축소, 끌어서 이동합니다.

## 그래프

### 5. Event Log
![Event Log](05-event-log.png)

모든 이벤트를 시간순으로 봅니다. 종류별로 거르고 글로 찾을 수 있고, 줄을 클릭하면 Trace View로 갑니다.

### 6. CPU Load Graph
![CPU Load Graph](06-cpu-load.png)

100 ms마다 태스크별 CPU 사용률을 쌓은 그래프입니다. 주기적으로 솟는 것은 `low`(30 ms)와 `mid`(50 ms)가 CPU를 쓰는 때입니다.

### 7. Actor Instances
![Actor Instances](07-actor-instances.png)

태스크가 한 번 깨어나 일하고 멈출 때까지(인스턴스)마다 실행 시간을 점으로 찍습니다(로그 눈금).

- 위쪽 줄: `mid` 약 50 ms, `low` 약 30 ms.
- 가운데: `worker` 약 2 ms.
- 아래쪽: 짧은 일을 반복하는 `producer`·`consumer`.

점을 클릭하면 그 순간의 Trace View로 갑니다.

### 8. User Events
![User Events](08-user-events.png)

- `scope_user(1, …)`로 남긴 센서 값이 그래프로 나옵니다.
- `scope_printf`로 남긴 글("sample … processed", "high waited 20 ms for bus_lock")은 위쪽 띠와 아래 표에 나옵니다.

### 9. State Machines
![State Machines](09-state-machines.png)

`controller`가 `scope_state`로 알린 상태(IDLE → MEASURE → SEND)의 타임라인입니다. 상태마다 머문 시간과 전이 횟수가 함께 나옵니다.

### 10. Memory Heap
![Memory Heap](10-memory-heap.png)

`pvPortMalloc`/`vPortFree` 사용량입니다.

- `consumer`는 수천 번 할당하고 해제했고, 지금 쓰고 있는 블록은 하나입니다(할당 수 = 해제 수 + 1).
- "(태스크 밖)"은 스케줄러 시작 전에 할당된 태스크 스택·큐입니다. 크고 변하지 않아서 그래프에서는 기본으로 뺍니다(체크 상자 '태스크 밖 할당은 그래프에서 빼기'). 표에는 그대로 나옵니다.
- 오른쪽 표는 아직 해제되지 않은 블록입니다(누수 찾기).

## 관계와 통계

### 11. Communication Flow
![Communication Flow](11-communication-flow.png)

누가(왼쪽) 어느 객체(가운데)에 보내거나 주고, 누가(오른쪽) 받아 깨어났는지를 보여 줍니다. 선 굵기와 숫자는 횟수입니다. 인터럽트 처리기가 준 세마포어는 "IRQ 1 tick20"에서 나옵니다.

### 12. Dependency Graph
![Dependency Graph](12-dependency-graph.png)

태스크 사이의 관계만 간추린 그림입니다. 누가 누구를 깨우는지 보여 줍니다.

### 13. Object History
![Object History](13-object-history.png)

mutex `bus_lock` 하나에 일어난 일을 시간순으로 봅니다. 매 주기 low가 잡고 → low가 풀고 → high가 잡고 → high가 풉니다.

### 14. Statistics Report
![Statistics Report](14-statistics.png)

- 태스크마다 인스턴스 수, 실행·응답 시간(최소·평균·최대), 깨어남 지연, CPU %, 스택 사용량이 나옵니다.
- 아래 표는 인터럽트 처리 시간입니다.
- 맨 위에 Scope 자체 부하가 있습니다.

## 그 밖에

### 15. Console
![Console](15-console.png)

타깃의 콘솔 글입니다. 프레임 사이에 섞여 온 printf 출력이 여기에 나옵니다.

### 16. 어두운 화면
![어두운 화면](16-dark-theme.png)

오른쪽 위 ◐ 단추로 바꿉니다. 고른 화면은 브라우저에 저장되어 다음에 열 때도 그대로입니다.

### 19. Compare (두 기록 비교)
![Compare](19-compare.png)

실시간 화면을 "전"으로 고르고 5초 뒤 다시 "후"로 고른 것입니다. 태스크마다 CPU %, 초당 실행, 실행·응답·깨어남 시간을 나란히 보여 주고, `기준`(여기서는 10 %)보다 나빠진 칸은 빨강, 좋아진 칸은 초록입니다. 위쪽의 `이 기록 보기`로 그쪽을 다른 화면에서 봅니다.

### 20. 긴 기록
![긴 기록](20-long-recording.png)

10분짜리 기록을 연 화면입니다. 맨 위의 **기록 전체 막대**가 처음부터 끝까지 초마다 CPU 사용을 보여 주고(300~400초에 더 바쁨), 노란 상자가 지금 불러온 2분입니다. 막대를 클릭하면 그 시점 앞뒤 2분을 불러옵니다. 시각(290.5 s …)은 기록 처음부터 센 것입니다.

### 17. 조건 트리거
![조건 트리거](17-trigger.png)

오른쪽에 `resp consumer >5ms`(consumer의 응답 시간이 5 ms를 넘으면)를 걸어 둔 화면입니다.

- 조건이 맞을 때마다 ⚑ 북마크가 생기고, 화면이 그 순간에서 멈춥니다.
- 이 장면은 consumer의 응답이 수십 ms나 걸린 이유를 보여 줍니다. mutex를 잡은 `low`가 상속받은 우선순위 5로 도는 동안, 우선순위 3인 `consumer`는 CPU를 받지 못하고 기다렸습니다(옅은 회색 띠).

## Zephyr

### Zephyr: 우선순위 역전과 상속
![Zephyr](zephyr-trace.png)

`examples/zephyr`를 `native_sim`(Zephyr를 Linux 프로그램으로)에서 받은 화면입니다([docs/ZEPHYR.md](../docs/ZEPHYR.md)).

- `low`(9)가 `k_mutex` `bus_lock`을 잡고 일하는 동안 `high`(5)가 `lock bus_lock`으로 막히고, `low`의 우선순위가 9 → 5로 오릅니다(오른쪽 액터 목록과 레이블의 숫자는 Zephyr의 숫자: 작을수록 급함).
- `mid`(6)는 `low`가 mutex를 놓은 뒤에야 돕니다.
- `sys_clock` 열은 시스템 시계 인터럽트, `semaphore isr_sem` 열은 그 안의 k_timer 함수가 준 세마포어입니다.

### ThreadX: 우선순위 역전과 상속
![ThreadX](threadx-trace.png)

`examples/threadx-mps2`를 QEMU의 Cortex-M3(mps2-an385)에서 받은 화면입니다([docs/THREADX.md](../docs/THREADX.md)).

- `low`(9)가 mutex `bus_lock`(TX_INHERIT)을 잡고 일하는 동안 `high`(5)가 `lock bus_lock`으로 막히고, `low`의 우선순위가 9 → 5로 오릅니다(숫자는 ThreadX의 숫자: 0이 가장 급함).
- `mid`(6, 주황)는 `low`가 mutex를 놓은 뒤에야 50 ms 돕니다.
- `SysTick` 열의 짧은 눈금이 1 ms마다 오는 ThreadX의 틱, `timer0` 열이 20 ms마다 `isr_sem`을 주는 인터럽트입니다.
- 맨 왼쪽 `System Timer Th`는 ThreadX의 타이머 스레드입니다. sleep이 끝날 때마다 깨어나 일하고 스스로 `stopped`(suspend)합니다.

### RT-Thread: 우선순위 역전과 상속
![RT-Thread](rtthread-trace.png)

`examples/rtthread-mps2`를 QEMU의 Cortex-M3(mps2-an385)에서 받은 화면입니다([docs/RTTHREAD.md](../docs/RTTHREAD.md)).

- `low`(9)가 mutex `bus_lock`을 잡은 동안 `high`(5)가 `lock bus_lock`으로 막히고, `low`의 우선순위가 9 → 5로 오릅니다(오른쪽 레이블).
- `producer`가 몰아서 보내 `queue samples`가 8개까지 찹니다(객체 열의 숫자).
- `mutex heap`과 `semaphore stimer`는 RT-Thread 자신의 객체(힙을 지키는 mutex, 소프트 타이머 스레드가 기다리는 세마포어)입니다.
