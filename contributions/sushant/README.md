# Spacecraft Communication System (Team Quarter Killer)
**Part: Sender / Receiver tasks, message types, XOR encryption, logging (FreeRTOS version)**
Language: C | Compiler: GCC | RTOS: FreeRTOS (tested with the FreeRTOS POSIX/Linux simulator port)

---

## 1. Overall project structure

| File | Purpose |
|---|---|
| `sushant_part_freertos.c` | All code for this part: tasks, message types, XOR, logger |
| `FreeRTOSConfig.h` | FreeRTOS settings (1 ms tick, heap size, priorities) |
| `Makefile` | Builds the program with the FreeRTOS kernel |
| `README.md` | This explanation |
| `screenshots/` | 3 progress screenshots of a real run |

### Modules inside `sushant_part_freertos.c`

| # | Module | Type | What it does |
|---|---|---|---|
| 1 | Message types / structures | data | Defines `Message` (id, type, tick, length, payload) and `LogEntry` |
| 2 | XOR encryption | function | `xor_crypt()`: the same function encrypts and decrypts |
| 3 | Logging API | function | `log_event()`: any task calls it; it puts a `LogEntry` into the log queue |
| 4 | Queue wrappers | functions | `queue_send()` / `queue_receive()` around `msg_queue`. **Cho's priority queue and retry/backoff plug in here** |
| 5 | Logger task | FreeRTOS task | Reads `log_queue` and prints each entry with a tick timestamp |
| 6 | Sender task | FreeRTOS task | Creates, encrypts and sends messages |
| 7 | Receiver task | FreeRTOS task | Receives, decrypts and reports messages |
| 8 | `main()` | setup | Creates the two queues and three tasks, starts the scheduler |

### Why a logger task?
Our design lists a separate logger task. Only the logger prints, so output from the sender and receiver never gets mixed up, and no mutex is needed.

---

## 2. Communication workflow (message life cycle)

```
 SENDER TASK                    msg_queue                RECEIVER TASK
 ───────────                    ─────────                ─────────────
 1 CREATE message
 2 ENCRYPT (XOR)  ──► 3 SEND ──►  [ encrypted msg ] ──► 4 RECEIVE
                                                         5 DECRYPT (XOR)
                                                         6 DONE (summary)

   every step calls log_event() ───────────► log_queue ───► LOGGER TASK ──► screen
```

Step by step (each step is one log line):

1. **CREATED**: the sender builds a `Message`: id, type and plain-text payload.
2. **ENCRYPTED**: the payload is XOR-encrypted, so the queue only holds unreadable data.
3. **SENT**: the sender puts the message into `msg_queue`. (Cho's priority and retry logic apply here.)
4. **RECEIVED**: the receiver takes the encrypted message out of the queue.
5. **DECRYPTED**: the receiver applies the same XOR key to get the original text back.
6. **DONE**: after all messages are received, the receiver logs a summary and the program stops.

Every log line has a timestamp (`T+ms` since the scheduler started), the message id and the message type.

---

## 3. Message types

| Type | Purpose | Example |
|---|---|---|
| `MSG_NORMAL` | Routine data from the spacecraft. Not time-critical | "Telemetry: battery 87%" |
| `MSG_EMERGENCY` | Urgent alerts that must be delivered **first** (the priority queue serves these before others) | "ALERT: oxygen pressure low" |
| `MSG_SYSTEM` | Internal housekeeping between system parts | "SYSTEM: clock sync request" |

The sender creates about 60% NORMAL, 20% EMERGENCY and 20% SYSTEM messages to simulate realistic traffic.

---

## 4. Changes from the pthread version to FreeRTOS

| Concept | pthread version | FreeRTOS version |
|---|---|---|
| Create a task | `pthread_create()` | `xTaskCreate()` with a priority |
| Message queue | hand-written ring buffer + mutex + condition variables | `xQueueCreate()`, `xQueueSend()`, `xQueueReceive()` |
| Logging safety | mutex around `fprintf` | separate **logger task** + `log_queue` |
| Delay | `usleep()` | `vTaskDelay(pdMS_TO_TICKS(200))` |
| End of a task | `return` + `pthread_join()` | `vTaskDelete(NULL)` |
| Timestamp | wall clock (`time()`) | tick count (`xTaskGetTickCount()`) |
| Log file | written to `spacecraft_log.txt` | printed only (embedded targets have no file system) |

Task priorities: Sender = 2, Receiver = 2, Logger = 1.

---

## 5. How to build and run (Linux / WSL)

```bash
git clone https://github.com/FreeRTOS/FreeRTOS-Kernel.git
make FREERTOS=./FreeRTOS-Kernel
./spacecraft_rtos
```

---

## 6. Work completed

- [x] Message types `NORMAL`, `EMERGENCY`, `SYSTEM` and the `Message` structure
- [x] Sender task: creates, encrypts and sends 10 messages
- [x] Receiver task: receives, decrypts and reports messages
- [x] XOR encryption and decryption (`xor_crypt()`)
- [x] Logging: separate logger task, timestamp (tick), message id, type and event on every line
- [x] Converted from pthread to FreeRTOS (tasks, queues, `vTaskDelay`)
- [x] Built and tested with the FreeRTOS Linux simulator: all 10 messages sent, received and decrypted
- [x] Random message order now changes on every run (`srand()` added, see 7.1)

---

## 7. Known problems and limitations

### 7.1 Fixed
| Problem | Fix |
|---|---|
| `srand()` was never called, so the message types and order were the same on every run | `srand(time(NULL))` added in `main()`. Verified: two runs now give different orders |

### 7.2 Still open
| # | Problem | Impact | Owner / next step |
|---|---|---|---|
| 1 | The queue is plain FIFO. `EMERGENCY` messages are **not yet served first** | Priority behavior is not demonstrated yet | Cho: priority queue goes into `queue_send()` / `queue_receive()` |
| 2 | No message loss, retry or backoff is simulated | Messages never fail in this version | Cho: retry and backoff |
| 3 | The receiver waits for exactly `TOTAL_MSGS` messages with `portMAX_DELAY`. If one message were lost, it would wait forever | Possible hang once loss simulation is added | Add a timeout to `queue_receive()` when retry is integrated |
| 4 | One fixed XOR key (`0x5A`) is written in the code | XOR is not real security. It is a simulation only | Acceptable for this project (stated in the constraints) |
| 5 | Payload is limited to 63 characters; longer text is cut off | Long messages are truncated | Increase `PAYLOAD_SIZE` if needed |
| 6 | The logger uses `exit(0)` to stop the program | Works on the PC simulator only | On real hardware use `vTaskEndScheduler()` or halt |
| 7 | `srand(time(NULL))` needs a clock. Many microcontrollers have no real-time clock | Order could repeat on hardware | Seed from a hardware timer or sensor value |
| 8 | Timestamps are tick counts since start (`T+ms`), not calendar time | Not wall-clock time | Fine for the simulator. Add an RTC if needed |
| 9 | Log is printed only; no log file | No saved log | Redirect output: `./spacecraft_rtos > log.txt` |
| 10 | Tested only on the Linux simulator, not on real hardware | Stack sizes and heap size not tuned | Test on the target board; use `heap_4.c` instead of `heap_3.c` |

---

## 8. Progress screenshots

Screenshots taken from a real run of `./spacecraft_rtos` (FreeRTOS Linux simulator).

**Build and start of the run**
![Build and start](screenshots/01_build_and_start.png)

**Run finished (`DONE`, total received = 10)**
![Run finished](screenshots/02_run_finished.png)

**All three message types after decryption (EMERGENCY lines in orange)**
![Message types](screenshots/03_three_message_types.png)

---

## 9. Testing done

| Check | Result |
|---|---|
| Clean build following section 5 exactly | Passed |
| Compiler warnings (`-Wall -Wextra -Wformat-truncation=2`) | None in our file |
| AddressSanitizer + UndefinedBehaviorSanitizer run | No errors |
| 20 repeated runs | 20 / 20 passed: exit code 0, 10 messages sent and received |
| Event order for every message | CREATED, ENCRYPTED, SENT, RECEIVED, DECRYPTED, always in this order |
| Decrypted text equals the original text | Identical for all messages in all runs |
| Message order changes between runs | Yes (after the `srand()` fix) |
