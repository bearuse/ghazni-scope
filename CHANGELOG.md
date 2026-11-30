# 변경 이력

## 0.15.1

**Zephyr, CPU 여럿(SMP)** ([docs/ZEPHYR.md](docs/ZEPHYR.md))
- `qemu_x86_64`(CPU 2개)에서 시험: 두 CPU 모두의 스레드, 유실 없음. 시험 `tests/run_freertos.py zephyr-smp`, CI 작업, `make BOARD=qemu_x86_64 run`
- 고친 것(SMP와 x86에서 드러남):
  - x86에서 부팅하자마자 멈추던 것: 시계(HPET)를 드라이버가 연결하기 전에 읽어 페이지 폴트. 시스템 시계가 준비된 뒤(PRE_KERNEL_2 끝)부터 기록
  - CPU마다 있는 idle 스레드가 일반 스레드("idle 00", "idle 01")로 보이던 것: 주소로 알아봄
  - 스레드가 CPU를 옮겨 다니면 힙 할당 하나가 두 번 기록되거나(경고 "double") 빠지던 것: 중복 거르기를 스레드마다
- `k_poll`에서 기다리는 것을 `wait`로(기다리지 않고 돌아오면 지움)

**RT-Thread**
- 가득 찬 큐에 보내려던 스레드가 기다리기 직전에 선점되면 큐 개수가 한도보다 1 많게(8개 큐에 9) 보이던 것, 보내기가 시간 초과로 끝나도 하나 들어간 것으로 보이던 것

## 0.15.0

**RT-Thread 지원** ([docs/RTTHREAD.md](docs/RTTHREAD.md))
- 기록기 `targets/rtthread`(C 파일 하나). RT-Thread의 훅만 씀(`RT_USING_HOOK`): 스케줄러, 인터럽트, IPC 객체(trytake·take·put), 스레드 재개, 타이머, 힙, 메모리 풀. RT-Thread는 고치지 않음
- 무엇을 기다리나: 훅이 알려 주지 않으므로 스레드마다 마지막으로 가져가려 한 객체(또는 가득 찬 큐에 보내려 함)를 기억해, 멈춘 상태로 나갈 때 그것으로. 없으면 쉬기
- 깨어남: RT-Thread의 resume 훅은 `rt_thread_resume()`에서만 불려서, 주기 때 그 객체를 기다리던 첫 스레드와 스레드의 자기 타이머가 끝날 때를 기록기가 스스로 기록
- 메모리 풀은 남은 블록 수, 소프트·하드 타이머의 콜백, 스레드의 자기 타이머는 뺌. 우선순위 127 − p(스트림 OS 번호 4)
- 예제 `examples/rtthread-mps2`(QEMU Cortex-M3, clang, 손으로 쓴 `rtconfig.h`). RT-Thread 커널은 `tools/get-rtthread.sh`가 v5.3.0의 필요한 부분만 받음(Apache-2.0, 저장소에 넣지 않음)
- 시험 `tests/run_freertos.py rtthread`(18가지), CI. 스크린샷 `rtthread-trace.png`

**폰·다른 PC에서 보기** (매뉴얼 4.3절)
- `--bind 0.0.0.0`: 다른 기기에서도 화면을 열 수 있게. 그때는 토큰이 있어야 함(실행마다 새로, `--token`으로 정할 수 있음). 터미널에 토큰이 붙은 주소가 나오고, 브라우저가 처음 한 번 그것을 쿠키로 받음. 토큰 없는 요청은 403

**실시간 화면이 빠뜨리던 이벤트**
- 실시간 갱신을 시각으로 자르던 것을 도착 순서로: 목록마다 넣은 개수를 세고, 지난 갱신 뒤에 들어온 것을 정확히 보냄. CPU가 둘일 때 다른 CPU의 이벤트가 이미 보낸 것보다 늦게 도착하면 실시간 화면에서 빠지던 것을 고침(기록 파일에는 원래 있었음). 화면은 그런 항목을 시각 순서 자리에 넣음

**망가진 프레임**
- 시리얼에는 검사합이 없어 중간에 다른 바이트가 끼면 프레임이 망가져도 풀릴 수 있음(CI의 ESP32에서 "CPU 6" 이벤트로 한 번 봄). 있을 수 없는 CPU 번호나 모르는 이벤트 종류가 든 프레임은 통째로 버리고 셈(`damaged`: `--check` 요약, `--fail-on lost`)

**ThreadX**
- 응용 타이머의 만료와 콜백 구간(타이머를 만들 때 기록기가 콜백 앞에 끼어듦), 블록 풀(남은 블록 수, 기다림). 시험 21가지

**Zephyr**
- 모든 힙(시스템 힙과 `k_heap_*`로 따로 만든 힙), `k_mem_slab`(남은 블록 수), `k_pipe`(안에 있는 바이트 수, 기록기가 셈)
- Zephyr v4.5 지원: 바뀐 훅 이름(`sleep_ticks`), 힙의 경로, 새 파이프 API(`k_pipe_write`/`read`). 예제는 Zephyr 트리를 보고 설정을 고름(`examples/zephyr/conf/`). CI가 native_sim을 v4.0과 v4.5에서 돌림

**릴리스**
- git 없이: GitHub의 Actions → release → Run workflow(`main`). 버전은 `__init__.py`의 것, 태그는 릴리스가 만듦([docs/RELEASE.md](docs/RELEASE.md))

## 0.14.1

**웹 화면 속도** (ThreadX 예제, 초당 이벤트 약 9,000개, 도구가 20만 개를 들고 있을 때 잼)
- 도구(서버): 실시간 갱신(200 ms마다)을 만들 때 모든 목록을 처음부터 훑던 것을 끝에서 거꾸로 필요한 만큼만 읽도록. 갱신 하나 70 ms → 5 ms, 브라우저를 하나 열었을 때 도구의 CPU 42~55 % → 8~10 %. 그동안 잠금을 쥐고 있어 받는 쪽을 막던 것도 함께 사라짐(갱신이 10초에 24번 → 제때 50번)
- 스트림 압축: 브라우저가 gzip을 받으면 압축해서 보냄. 처음 화면 25 MB → 4 MB(1.2초), 실시간 640 KB/s → 190 KB/s. 다른 컴퓨터에서 Wi-Fi로 볼 때 차이가 큼
- 화면: Trace View를 기록 전체로 넓혔을 때 그리는 시간 150~250 ms → 45~120 ms. 한 픽셀에 수천 개가 겹치는 인터럽트 막대, mutex 막대, 세마포어 개수(글자도), 표시를 실행 구간처럼 한 번만 그림
- 시험: 거꾸로 읽기가 전체를 훑은 것과 같은지(늦게 온 항목 포함), 압축 스트림이 풀리는지

## 0.14.0

**Eclipse ThreadX 지원** ([docs/THREADX.md](docs/THREADX.md))
- 기록기 `targets/threadx`(C 파일 하나). ThreadX 소스는 고치지 않음: ThreadX 자신의 두 기능을 씀
  - `TX_ENABLE_EXECUTION_CHANGE_NOTIFY`: 포트가 문맥 전환(`_tx_execution_thread_enter`/`_exit`)과 인터럽트(`_tx_execution_isr_enter`/`_exit`) 때 부르는 함수를 기록기가 제공
  - `TX_ENABLE_EVENT_TRACE`: 추적 지점 `TX_TRACE_IN_LINE_INSERT`를 기록기로(ThreadX의 추적 버퍼는 안 씀): 깨어남, 세마포어·mutex·큐·이벤트 플래그, 우선순위 변경, 바이트 풀 해제. 할당은 `TX_BYTE_ALLOCATE_EXTENSION`
- 왜 멈췄나는 전환될 때 스레드 자신의 상태(`tx_thread_state`, `tx_thread_suspend_control_block`)로: 큐 받기·보내기, 세마포어, mutex, 이벤트 플래그, sleep, suspend. 기다리던 호출이 끝난 것(받음, 시간 초과)은 깨울 때
- 스레드와 객체는 처음 볼 때 주소로 찾고 이름은 ThreadX의 것 그대로. idle 스레드가 없는 ThreadX의 기다림은 CPU의 idle로
- 우선순위는 127 − ThreadX의 우선순위로 보내고(스트림의 OS 번호 3) 화면은 ThreadX의 숫자로. mutex 상속 때의 `TX_PRIORITY_CHANGE`(준비 목록에서 뺐다 넣기)는 깨어남으로 세지 않음
- 스냅숏(`--snapshot-gdb`)과 비행 기록기(`-DSCOPE_SNAPSHOT=1`)
- 예제 `examples/threadx-mps2`: QEMU의 Cortex-M3(mps2-an385), clang. FreeRTOS 예제와 같은 이야기(큐, 상속, 세마포어, 이벤트 플래그, 인터럽트, 응용 타이머, 바이트 풀)
- ThreadX를 서브모듈 `third_party/threadx`로(v6.5.2.202603b, MIT)
- 시험 `tests/run_freertos.py threadx`(19가지), CI 작업. 스크린샷 `threadx-trace.png`
- 매뉴얼 4.2-2절(한국어·영어), README, PROTOCOL(OS 번호 3)

**고친 것**
- 화면의 Memory Heap 설명이 Zephyr에서 "힙은 아직 기록하지 않습니다"라고 나오던 것(0.11.0부터 `k_malloc`/`k_free`를 기록함)

## 0.13.0

**긴 기록** (매뉴얼 8.4절)
- 받은 바이트(`기록 저장`)를 메모리 대신 임시 파일에: 256 MB 한도 → 8 GB, 도구의 메모리가 늘지 않음. 내려받기도 조각조각
- 2분보다 긴 기록을 열면(`기록 열기`, `--replay`) 탐색 막대 위에 기록 전체 막대(초마다 CPU, 불러온 구간). 클릭하면 그 시점 앞뒤 약 2분을 불러옴, 시각은 기록 처음부터
- `ghazni_scope/recfile.py`: 파일을 한 번 훑어 길이·CPU 개요·읽기 시작할 곳(프레임 끝, 5초마다)을 만들고, 원하는 구간만 읽음. 올린 파일도 디스크에. `--replay`는 따로 돌며 목차를 만듦
- 서버: `GET /recinfo`, `POST /recwindow?t=…`
- 시험: 10분짜리 기록(`tests/make_long_recording.py`)으로 목차·구간·HTTP, 화면 시험에 막대 클릭. 스크린샷 `20-long-recording.png`

**고친 것**
- Compare의 "지금 화면"이 실시간 모델을 잠그지 않고 읽어, 가끔 "deque mutated during iteration"으로 응답이 비던 것

## 0.12.2

**릴리스 자동화** ([docs/RELEASE.md](docs/RELEASE.md))
- 태그 `v<버전>`을 올리면 `.github/workflows/release.yml`이: 태그와 패키지 버전이 같은지, 변경 이력에 그 절이 있는지 확인 → wheel·sdist 빌드 → 만든 wheel로 단위 시험 → GitHub Release(설명 = 변경 이력의 그 절, 첨부 = wheel, sdist, 매뉴얼 PDF 두 개)
- PyPI(선택): 저장소 변수 `PYPI_PUBLISH=true`와 PyPI의 신뢰할 수 있는 게시자 설정이 있으면 같이 올림(토큰 없음)
- `tools/release_notes.py`(변경 이력에서 한 버전의 절), 단위 시험
- 패키지 설명·키워드·분류(PyPI용)
- 참고: `pyproject.toml`의 `license = {text = "MIT"}`는 setuptools가 2027년 2월까지 받는 옛 형식. 새 형식은 setuptools 77 이상(Python 3.9 이상)이 필요해 Python 3.8 지원을 끝낼 때 바꿈

## 0.12.1

- 영어 사용 매뉴얼 `docs/MANUAL.en.md`와 PDF `docs/pdf/Ghazni-Scope-Manual.en.pdf`(한국어판과 같은 장 번호). 그림 `docs/img/how-it-works.en.svg`
- `make manual-pdf`가 두 PDF를 만듦(`tools/pdf/manual_html.py --lang en`). 한국어 표지에 Zephyr

## 0.12.0

**화면에서 비교와 스냅숏**
- 새 화면 **Compare**: 전·후를 `지금 화면`(실시간 또는 연 기록) 또는 `파일…`로 골라 태스크·인터럽트·객체별 숫자를 나란히. `기준` %보다 나빠진 칸은 빨강, 좋아진 칸은 초록, `달라진 것만`, `이 기록 보기`, CSV. 숫자는 `--compare`와 같음(도구가 계산)
- 위쪽 `스냅숏` 단추: GDB 서버와 ELF 경로를 넣으면 보드의 마지막 이벤트를 읽어 연 기록처럼 봄(입력은 기억)
- 서버: `POST /compare?side=…`(파일 또는 `&current=1`), `GET /compare?max=…`, `POST /compare/show`, `/compare/clear`, `POST /snapshot-gdb`
- 시험: 화면 시험에 Compare(한국어·영어), `mps2-snapshot`에 화면의 스냅숏 단추 경로. 스크린샷 `19-compare.png`

## 0.11.0

**Zephyr 보강** ([docs/ZEPHYR.md](docs/ZEPHYR.md))
- Cortex-M3(QEMU): `make -C examples/zephyr BOARD=qemu_cortex_m3 ZMODS=…/cmsis run`. 시험 `zephyr-m3`(실제로 쓴 CPU 시간, SysTick, 스냅숏)과 CI 작업(Zephyr SDK의 ARM 컴파일러)
- 힙: `k_malloc`·`k_calloc`·`k_aligned_alloc`·`k_free`(시스템 힙) → Memory Heap
- `k_event`(이벤트 그룹: 비트 보냄·기다림), `k_fifo`·`k_lifo`·`k_queue`(큐: 넣기·꺼내기, 기록기가 센 개수)
- 스냅숏(`--snapshot-gdb`)과 비행 기록기(`CONFIG_GHAZNI_SCOPE_SNAPSHOT=y`). 스레드 이름의 사본을 기록기 표에. 스냅숏 블록에 "CPU 모두가 링 하나" 표시
- SysTick처럼 Zephyr가 알려 주지 않는 인터럽트: 그 안에서 무언가를 주면 기록기가 인터럽트를 스스로 표시
- 예제: worker(`k_event` `flags`를 기다림) → `k_fifo` `jobs` → printer, consumer의 `k_malloc`, 틱 1 ms(모든 보드)

**고친 것**
- Zephyr: 32비트 사이클 카운터를 넓힐 때 잠금 밖에서 읽는 곳이 있어, 인터럽트가 끼면 한 바퀴(Cortex-M3에서 358초) 건너뛴 것으로 보였음
- Zephyr 예제: `-DZEPHYR_EXTRA_MODULES=…`를 주면 우리 모듈이 빠지던 것(명령줄 값이 이기므로 그쪽에도 더함). 보드마다 빌드 폴더

## 0.10.0

**Zephyr** ([docs/ZEPHYR.md](docs/ZEPHYR.md))
- 모듈 `targets/zephyr`: `CONFIG_TRACING_USER`의 훅(스레드 전환, 준비, 기다림, 우선순위, 인터럽트)에 더해, 자기 `tracing_user.h`를 Zephyr의 것 앞에 두고(`#include_next`) `k_sem`·`k_mutex`·`k_msgq`·`k_sleep` 훅을 바꿔 끼워 무엇을 기다리는지, 누가 주고 받았는지를 기록. Zephyr의 파일은 고치지 않음
- 스트림의 OS 번호 2(Zephyr). 우선순위는 127 − Zephyr의 우선순위로 보내고 화면은 Zephyr의 숫자로 보여 줌
- 예제 `examples/zephyr`(FreeRTOS 예제와 같은 이야기): `native_sim`에서 `make -C examples/zephyr run`(west 작업 공간 없이 CMake로, 크로스 컴파일러 없이)
- 시험 `tests/run_freertos.py zephyr`(8가지)와 CI 작업(Zephyr v4.0.0)
- 스크린샷 `zephyr-trace.png`

## 0.9.0

**두 기록 비교** (매뉴얼 8.3절)
- `--compare 전 후`: 태스크·인터럽트·객체를 이름으로 짝지어 CPU %, 초당 실행 횟수, 실행·응답·깨어남 시간(평균, 최대), 힙 최대, 인터럽트 처리 시간, 객체 사용 횟수(초당)를 나란히. CPU %는 실행 구간으로 계산(스냅숏도 비교됨)
- `--changed`: 5 % 넘게 달라진 것만. `--max-regress 퍼센트`: 최대 시간·CPU %가 그보다 나빠지면 `<< worse`, 종료 코드 3(작은 차이는 잡음으로 봄). `--json`
- 시험: 손으로 만든 두 기록(1 ms → 3 ms)으로 숫자, 판정, 종료 코드 0/3/2, 한쪽에만 있는 태스크

## 0.8.0

**스냅숏: 멈춘 보드 보기** (매뉴얼 8.2절)
- `--snapshot-gdb 호스트:포트 --elf 앱.elf`: GDB 서버(OpenOCD, J-Link, pyOCD, QEMU)로 보드를 잠깐 멈추고, 기록기의 링에 남은 마지막 이벤트(보낸 뒤에도 덮어쓸 때까지 남음)와 태스크·객체·인터럽트 이름을 읽어, 스트림으로 바꿔 보여 줌. 화면, `--check`, 트리거, `--fail-on`, `--record`가 그대로. 읽은 뒤 보드는 계속 돎
- 기록기에 `scope_snap`: 링·표의 주소와 배치를 적은 작은 표(디버그 정보 없이 읽기 위해). 32·64비트, CPU 여럿
- 비행 기록기 모드 `SCOPE_SNAPSHOT=1`: tracer 없음, 보내지 않음, 링이 차면 오래된 것을 덮어씀
- 예제 `make -C examples/freertos-mps2 run-snapshot`: 비행 기록기로 빌드한 데모가 1.5초 뒤 HardFault로 멈추고, 그 직전까지를 봄
- 시험: `tests/run_freertos.py mps2-snapshot`(도는 보드, 멈춘 보드), 단위 시험(CPU 2개, 64비트, 한 바퀴 돈 링)

## 0.7.0

**FreeRTOS: 소프트웨어 타이머, 스트림·메시지 버퍼, 태스크 알림** ([docs/FREERTOS.md](docs/FREERTOS.md) 4절)
- 소프트웨어 타이머가 객체(종류 5): 만료될 때 타이머 태스크가 신호. 화면의 타이머 열에 콜백이 돈 구간이 막대로(콜백 끝 = 타이머 태스크가 다음 타이머를 부르거나 기다리러 갈 때)
- 스트림 버퍼(6), 메시지 버퍼(7): 쓰기·읽기와 그 뒤 버퍼의 바이트 수, 막힌 이유(`recv rx_sb`, `send → rx_sb`), 누가 누구를 깨웠나. 버퍼가 안에서 쓰는 태스크 알림은 따로 보이지 않음
- 태스크 알림: 알림을 받는 태스크마다 객체(종류 0, 이름 = 태스크 이름, 화면에 `notify logger`). 보냄·받음과 값, `notify wait`로 막힘, 통신 흐름
- 데모에 타이머 `tick100`, `logger`·`printer`(메시지 버퍼 `log_mb`), `rx`(인터럽트 → 스트림 버퍼 `rx_sb`). POSIX·Cortex-M3 예제는 `configUSE_TIMERS 1`, `stream_buffer.c`
- 시험: 모든 타깃(POSIX, Cortex-M3 UART·RTT, ESP32, ESP32-C3)에서 콜백 주기·길이, 흐름 일곱 가지, 막힌 이유, 버퍼 바이트 수. 화면 시험에 레이블
- 스크린샷 `18-timer-notify-buffers.png`
- 문서: 매뉴얼 1.1절의 "어떻게 동작하나"와 RTT.md의 RTT 그림을 글자 그림(PDF에서 줄이 어긋났음) 대신 SVG 그림으로(`docs/img/how-it-works.svg`, `rtt.svg`)

**고친 것**
- 스케줄러 시작 전에 부른 큐·세마포어 등은 "태스크 밖"으로(전에는 마지막에 만든 태스크로 잘못 보임)
- CPU 2개: 깨운 신호를 같은 CPU의 바로 앞 이벤트에서 찾음(전에는 두 CPU의 이벤트가 섞인 목록에서 찾아 가끔 놓침)
- `scope_name_object`가 핸들로만 찾음(큐가 아닌 객체에서 큐 번호를 읽지 않음)
- 인터럽트에서 준 것의 레이블이 "-" 대신 "ISR"
- `scope_freertos.c`가 자기 헤더를 직접 포함(ESP-IDF에서는 다른 길로 들어오지 않음)

## 0.6.1

**ESP32-C3** (RISC-V, CPU 1개)
- 같은 컴포넌트로 돎(고친 곳 없음). 예제: `make -C examples/esp-idf CHIP=esp32c3 run`(Espressif의 `qemu-system-riscv32`)
- 예제는 칩마다 빌드 폴더와 sdkconfig가 따로(`build-esp32/`, `build-esp32c3/`). 예전 `build/`, `sdkconfig`는 쓰지 않음
- 데모는 CPU가 2개일 때만 `low`·`mid`·`high`를 CPU 1에 묶음
- 시험 `tests/run_freertos.py esp32c3`(15가지 + CPU 1개) 와 CI 작업
- C3의 QEMU는 `-icount shift=3,sleep=off`: 게스트 시간이 PC 속도와 무관(`sleep=on`이면 느린 CI 서버에서 시간이 뒤틀려 큐 깨우기·인터럽트 확인이 실패했음)
- 시험: 통신 흐름 확인이 실패하면 네 횟수, 태스크별 CPU, consumer가 막힌 이유를 보여 줌

## 0.6.0

**CI에서 타이밍 시험** (매뉴얼 8.1절)
- `--fail-on "조건"`(여러 번): `--check` 동안 조건(트리거 문법, 또는 `lost`)이 한 번이라도 걸리면 종료 코드 3. 조건마다 pass/FAIL, 횟수, 처음 걸린 시각과 내용을 출력
- `--junit 파일`(JUnit XML, 조건 하나 = 시험 하나), `--json 파일`(요약)
- 저장한 기록에도: `--replay 파일 --check 0 --fail-on ...`
- 트리거마다 처음 걸린 때를 기억(화면·요약)
- 종료 코드: 0 통과, 1 스트림 없음, 2 잘못된 조건, 3 조건이 걸림

## 0.5.1

- 힙: 할당·해제 하나는 이벤트 두 개(크기, 주소)이고 도구가 태스크별로 짝을 지었는데, CPU가 둘이면 두 CPU의 idle 태스크(그리고 스케줄러 시작 전의 코드)가 같은 번호라 두 CPU의 반쪽이 엇갈려 짝이 틀렸음 → 할당 하나가 사라지고 그 해제가 '모르는 블록 해제' 경고로. 이제 태스크와 CPU로 짝을 지음. 기록기는 두 반쪽을 인터럽트를 막은 채 붙여 씀. ESP32 CI에서 가끔 실패하던 원인(0.5.0의 '최근 20 ms 미루기'는 이것을 고치지 못했음)
- 사용 매뉴얼 PDF(`docs/pdf/Ghazni-Scope-Manual.pdf`, `make manual-pdf`)

## 0.5.0

**ESP32 (ESP-IDF)** ([docs/ESP-IDF.md](docs/ESP-IDF.md))
- 컴포넌트 `targets/esp-idf/ghazni_scope`: 프로젝트에 `EXTRA_COMPONENT_DIRS` 한 줄과 `CONFIG_FREERTOS_USE_TRACE_FACILITY=y`. trace 매크로를 ESP-IDF의 FreeRTOS에 `-include`로 넣음(그쪽 FreeRTOSConfig.h는 고칠 수 없음), `esp_timer` 시계, UART0, 힙 훅(`CONFIG_HEAP_USE_HOOKS`)
- 기록기: CPU마다 이벤트 링(각 CPU는 자기 링에만, CPU 사이 잠금 없음), tracer가 시각순으로 합침. `pxCurrentTCBs[CPU]`. ESP-IDF만의 `traceQUEUE_SEMAPHORE_RECEIVE`, `traceQUEUE_GIVE_FROM_ISR`. 한 차례에 그 순간까지 쌓인 것만 보냄(보내기가 이벤트를 만드는 UART 드라이버에서 끝없이 돌던 것). 프레임 버퍼 크기를 태스크·객체 수에서 계산(늘리면 넘치던 것)
- 도구: 크기 없는 해제(ESP-IDF의 훅)는 할당 때의 크기로
- 예제 `examples/esp-idf`(CPU 2개, 하드웨어 타이머 인터럽트): `make`(ESP-IDF 또는 Docker), `make run`(Espressif의 QEMU)
- 시험: `run_freertos.py esp32`(15가지 + 두 CPU, CPU 1에 묶은 태스크), CI에 ESP-IDF 이미지로
- 화면: Trace View의 레이블 두 개가 NaN으로 나오던 것(0.3.0의 영어 화면에서 생김) 고침, 브라우저 시험이 NaN·undefined를 잡음

## 0.4.0

**디버그 프로브로 받기 (RTT)** ([docs/RTT.md](docs/RTT.md))
- 타깃: `targets/rtt/scope_rtt.c` — SEGGER RTT와 같은 배치의 제어 블록과 버퍼 "Scope"(4 KB). J-Link, OpenOCD, pyOCD가 모두 읽음. `scope_port_write`를 이것으로
- PC: J-Link·OpenOCD의 RTT 서버는 `--tcp`로. `--rtt-gdb HOST:PORT --elf app.elf`는 아무 GDB 서버(OpenOCD, J-Link GDB Server, pyOCD, QEMU)로 버퍼를 직접 읽음(ELF에서 `_SEGGER_RTT`, 채널 이름·번호, 읽는 간격)
- 예제: `examples/freertos-mps2`의 `make rtt`, `make run-rtt`(QEMU의 GDB 서버가 프로브 역할)
- 시험: `run_freertos.py mps2-rtt`(RTT로 받은 스트림을 UART와 같은 15가지로, CI), 단위 시험(가짜 GDB 서버로 고리 버퍼가 한 바퀴 돈 경우)
- 실제 프로브와 보드에서는 아직 시험하지 않음

## 0.3.0

**영어 화면**
- 화면 전체를 영어로도 (브라우저 언어가 한국어가 아니면 영어). 오른쪽 위 `EN` / `한국어` 단추로 바꾸고 기억함
- 도구(서버)가 보내는 글은 영어로: 트리거 거부 이유, 기록 파일 오류. 트리거 적중 북마크는 화면이 자기 언어로 이름을 붙임(서버가 종류·이름·값을 따로 보냄)
- 시험: 영어 화면에서 화면 12개, 가로 보기, 선택, 구간 비교를 열어 한글이 하나도 없는지(캔버스에 그린 글 포함), 거부 이유·북마크가 영어인지, 단추로 한국어로 바뀌는지. 한국어 브라우저에서는 한국어
- README에 영어 안내(설치, 해 보기, FreeRTOS에 붙이기)와 영어 화면 캡처

## 0.2.1

- Trace View: 비스듬히 쓴 열 이름(태스크, 인터럽트, 객체)이 잘리지 않게 머리 부분 높이를 가장 긴 이름에 맞춤
- Memory Heap: 태스크 밖 할당(스케줄러 시작 전의 스택·큐)은 그래프에서 기본으로 뺌(체크 상자, 표에는 그대로). 태스크의 작은 할당이 보임
- Dependency Graph 설명을 보고 있는 OS에 맞게
- 시험: 브라우저 시험 `tests/test_ui.js`(Playwright, CI): 화면 12개가 오류 없이 그려지는지, 가로·CPU 열·어두운 화면·전체 보기, 열 이름이 머리에 들어가는지, 트리거, FreeRTOS 스트림에 Ghazni 전용 글이 없는지. 저장소 그대로와 설치한 패키지 둘 다

## 0.2.0

**독립 설치 패키지**
- PC 도구를 Python 패키지 `ghazni_scope`로 (`host/` → `ghazni_scope/`). `pipx install git+https://github.com/bearuse/ghazni-scope`로 설치하면 `ghazni-scope` 명령이 생김. 설치하지 않고 저장소에서 `python3 -m ghazni_scope`로도 실행. 시리얼은 `[serial]` 추가 설치(pyserial)
- `ghazni-scope --version`
- 예제 `make run`은 저장소의 패키지를 씀(`SCOPE=ghazni-scope`로 설치된 것)
- CI: 저장소에서 바로 돌린 시험에 더해, pipx로 설치한 패키지로 같은 시험(웹 페이지가 패키지에 들어 있는지 포함)
- 스크린샷 17장(`screenshots/`), 실시간 화면 중복 항목 수정, FreeRTOS 기록기·화면 문구 수정 (PR #1)

## 0.1.0

- 첫 판: Ghazni 저장소에서 분리한 PC 도구와 화면, RTOS와 무관한 스트림 형식 헤더, FreeRTOS V11 기록기, Linux(POSIX)·Cortex-M3(QEMU) 예제와 시험, 문서
