# 쿼터킬러 | Operating Systems PBL

A FreeRTOS POSIX simulation of spacecraft messages. Three Sender tasks create
Emergency, System and Normal messages. The receiver checks the three queues
in that order. The Sender applies XOR before enqueueing; the Receiver reverses
it after taking the message. A dedicated Logger records the tick, type, ID and
outcome. XOR is a classroom demonstration, not secure encryption.

## Run from the unzipped folder

Use a POSIX terminal on macOS or Linux. On macOS use Command Line Tools for
Xcode; on Linux use GCC and Make. On Windows use WSL, not native PowerShell.

```sh
make                 # on Linux, make CC=gcc if clang is not installed
make test            # unit + FIFO + concurrency tests, then every scenario; exit 0 only if all pass
make unit            # only the unit / FIFO / concurrency tests (build/unit_tests)
make evidence        # regenerate evidence/*.txt from a fresh run
make format          # clang-format the sources (FreeRTOS-Kernel is not touched)
./쿼터킬러 normal
./쿼터킬러 fifo
./쿼터킬러 recovery
./쿼터킬러 overload
./쿼터킬러 late_emergency
```

The required FreeRTOS files are bundled; no clone or internet connection is
needed. Run one case per process. The project is a simulator, not firmware.

## Architecture and integration

```text
  EMERGENCY / SYSTEM / NORMAL Senders
                  |
           XOR on payload
                  v
  Emergency / System / Normal queues ---> Receiver ---> Reverse XOR
                  |
             Queue full
                  v
      Retry inbox ---> Retry task ---> Same queues (no second XOR)

  Sender, Receiver, Retry, Checker ---> timestamped Logger
```

- **Team setup/design:** FreeRTOS POSIX configuration and shared spacecraft
  message types. The early setup and XOR/Logger prototype came from Shushant's
  materials.
- **Cho's part:** three Senders, Receiver, priority-aware dequeue, the
  higher-priority Emergency Sender, the Retry task (10, 20 and 40 tick backoff,
  reserved Emergency slots, and the full-queue callback), and the final checks.
- The callback copies a failed original message without waiting for space.
  The Retry task tries again after 10, 20 and 40 ticks, up to three attempts.
  It checks all waiting entries independently and picks Emergency before
  System and Normal among entries that are already due. A resend preserves
  the original ID, sequence, timestamp and encrypted payload. It does not
  create a new retry slot when a retry fails.
- Two of the 16 Retry slots are reserved for Emergency; Emergency uses those
  first and then shares the other 14. A message with no eligible slot is counted
  as overflow; when a message uses three unsuccessful retry attempts it is counted
  as exhausted. Those outcomes are counted, not dropped silently. In Overload,
  they apply to Normal traffic; Emergency loss stays at zero.

## Verified results

| Case | Generated | Received | Recovered by Retry | Exhausted | Inbox overflow |
| --- | ---: | ---: | ---: | ---: | ---: |
| Normal | 12 | 12 | 0 | 0 | 0 |
| FIFO | 12 | 12 | 0 | 0 | 0 |
| Recovery | 33 | 33 | 6 | 0 | 0 |
| Overload | 45 | 29 | 2 | 14 | 2 |
| Late emergency | 45 | 43 | 16 | 0 | 2 |

- **Normal:** the Receiver starts after all initial sends. This makes the order
  Emergency → System → Normal and FIFO within each queue visible.
- **FIFO:** the same traffic as Normal through one shared queue. Messages come out in
  arrival order, so Emergency is not served first. The run checks this.
- **Recovery:** Emergency and Normal queues fill. The Receiver drains the initial messages before releasing Retry. Two Emergency and four Normal messages are recovered.
- **Overload:** a test gate holds System and Normal receive until Retry finishes,
  but Emergency is still received so retry can use the free Emergency queue space.
  Two Emergency messages are recovered. The run passes because all 45 original
  messages are accounted for: 29 received + 14 exhausted + 2 overflow.
- **Late emergency:** Normal traffic fills all 14 shared retry slots first.
  Two later Emergency messages use the reserved slots and both are recovered.
- The demo ends when all Senders finish and both queues and Retry are drained.
  Expected counts decide pass/fail, not when the run ends.
- Open `evidence/*.txt` for unedited program output and `evidence/*.png` for
  excerpts rendered from the same logs. Simulated timings are in FreeRTOS ticks.
- **Limits:** sustained Emergency traffic can delay lower-priority traffic;
  resends do not guarantee global creation order. If the 14 shared Retry slots are
  already full, later Normal messages are counted as overflow. That slot shortage
  is a Normal-path outcome, not the reason Emergency would be discarded.
  This is not a production transport or a measurement of physical hardware.

## XOR is not encryption

The Sender applies a one-byte XOR (key `0x5A`) to the payload and the Receiver
reverses it. This only shows where a transform sits in the pipeline. It gives
**no confidentiality, integrity or authentication**: one known plaintext byte
reveals the key, equal plaintext bytes give equal ciphertext bytes, and nothing
detects tampering. The unit tests prove these weaknesses on purpose. A real link
would use an authenticated cipher such as AES-GCM.

## Queue modes

| Mode | Queues | Dequeue order | Capacity |
| --- | --- | --- | --- |
| `MQ_MODE_PRIORITY` | 3 (Emergency 8, System 8, Normal 16) | Emergency, System, Normal; FIFO within a type | per type |
| `MQ_MODE_SINGLE_FIFO` | 1 shared | arrival order, any type | 32 shared |

- `mq_init()` returns `MQ_ERR_PARAM` for any other mode value and leaves the
  module untouched; a second `mq_init()` without `mq_deinit()` returns `MQ_ERR_NOT_INIT`.
- In FIFO mode a flood of Normal messages can fill all 32 slots and block
  Emergency; that is the behaviour the priority mode exists to avoid.
- In FIFO mode `mq_try_receive_type()` only takes the head message, and only if
  it has the requested type, so it never skips ahead of older messages.
- Fixed: `mq_try_receive_type()` used to take the queue message before the
  counting semaphore, so a second receiver could make `mq_receive()` hit its
  assertion. It now takes the semaphore first (restoring it on a miss).

## Tests

`make test` runs `tests/test_main.c` (124 checks) and then every scenario.

- **XOR:** known answer, round trip for all 256 byte values, no double XOR,
  untouched header and bytes beyond `payload_len`, NULL and oversize length ignored.
- **Parameters and state:** every error code (`PARAM`, `NOT_INIT`, `EMPTY`, `FULL`),
  invalid mode and type, double init and deinit, re-init in the other mode, statistics reset.
- **Priority mode:** reordering, FIFO within a type, per-queue capacity, full callback
  and unregistering it, statistics, `mq_try_receive_type()`, timeout.
- **FIFO mode:** arrival order, no priority, shared capacity of 32, 33rd message rejected
  whatever its type, head-only typed receive. The `fifo` scenario repeats this end to end.
- **Concurrency:** 3 producers and 2 consumers send 1200 messages through each mode, once
  with plain `mq_receive()` and once with one consumer using `mq_try_receive_type()`.
  Checked: no loss, no duplicate, payload intact, per-type order, statistics in == out.
  Also: 800 IDs stamped by 4 tasks are unique, and a blocked sender wakes when space frees.

Results are repeatable: 30/30 unit runs and 10/10 runs of each scenario passed.
Evidence is in `evidence/` (`unit_tests.txt`, `<scenario>.txt`, `<scenario>.png`,
`build.txt`, `verification.txt`). Evidence was produced on Linux with gcc; the
original author's macOS/clang run was not repeated here.

The original FreeRTOS license is in `FreeRTOS-Kernel/LICENSE.md`.

## Credits

Team Quarter Killer, Operating Systems PBL (Task 1, OrbitLink spacecraft communication system). Names and roles as written in the team's own documents (proposal, speech notes, revised-deadlines plan); spellings differ slightly between those documents.

| Member | Role |
| --- | --- |
| Emu | Team leader; presentation preparation |
| Ramita | Presentation preparation |
| Sushant | Sender and Receiver tasks, message types, XOR step, Logger (original code in `contributions/sushant/`) |
| Cho (Choo Gyeong-yeon, repo owner) | Queue & Priority: priority queues, priority-aware dequeue, Retry task with backoff, full-queue callback, final checks |
| Wonseok | Coding; the task plan assigned him the integration of the members' work |

The final integrated version in this repository was assembled and verified from these parts. Each member's contribution is described in the project documents; the git history of this repository was written by Cho only.
