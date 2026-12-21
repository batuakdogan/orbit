# Native worker runtime

These four Phase 6 scenarios use protocol v1 and retain their original behavior.
For supervised retries and protocol v2, see [fault tolerance](fault-tolerance.md).

Run one image task on two supervised workers on a single macOS or Ubuntu host.
The workers execute real code and exchange binary data. Contact windows and
rates are scripted. The [deterministic benchmark](orbital-scheduling.md) runs separately.

## Reproduce

Follow the [native setup](../README.md#native-setup) and run from the repository root.
Each journal needs a new filename. Omit `--journal FILE` for a repeat without logging.

```sh
cmake --preset release
cmake --build --preset release
ctest --test-dir build/release -L native --output-on-failure
build/release/orbit-native demo --scenario local --json --journal build/native-events-local.jsonl
build/release/orbit-native demo --scenario offload --json --journal build/native-events-offload.jsonl
build/release/orbit-native demo --scenario interruption --json --journal build/native-events-gap.jsonl
build/release/orbit-native demo --scenario worker-exit --json --journal build/native-events-exit.jsonl
```

Exit 0 means one verified result. Exit 3 means the requested failure was
detected. Invalid arguments return 2, unexpected errors 1, and controller
interrupts normally 130 (INT) or 143 (TERM). Use `--help` for options.

## Process and payload ownership

```mermaid
flowchart LR
    subgraph Parent["orbit-native"]
        C[Controller] -->|placement and supervision| R[Broker]
        R -->|gated output| G[Ground verifier]
        G -->|acceptance| C
    end
    A["orbit-worker SAT-A"] <-->|private socket| R
    R <-->|private socket| B["orbit-worker SAT-B"]
```

A generates a synthetic 1024×1024 raster of unsigned bytes in row-major order.
For zero-based coordinates the pixel is `(3*x + 7*y + floor(x*y/257)) mod 256`.
Explicit placement selects A for `local` and B for all other cases.
B needs every contiguous input byte and a matching FNV-1a 32-bit checksum
before execution. The controller's reference tile is used only for validation.

The executor sums each nonoverlapping 4×4 block and takes the floor of the
sum divided by 16. It holds the 256×256 output until requested. Ground acceptance
requires all 65,536 bytes to match an independent reference that distributes
source pixels into output bins in a single raster scan. Each run permits one
task and one attempt. Additional work is a protocol error.

## Protocol v1

`posix_spawn` launches sibling `orbit-worker` with role `A`, `B` or `B-exit`.
Each inherits its own nonblocking `AF_UNIX/SOCK_STREAM` socket pair endpoint
on descriptor 3. No ports or socket files are created. The parent checks
identity against the assigned connection. [Wire code](../native/wire.cpp)
encodes a fixed 24-byte header in big-endian order.

| Offset | Field |
| --- | --- |
| 0–3 | ASCII `OR`, version 1, message type (one byte each after the magic) |
| 4–7 | Worker (1=A, 2=B), task, attempt, transfer, each one byte |
| 8–11 | Byte offset, or next contiguous offset for a receipt |
| 12–15 | Body length, checked before allocation |
| 16–23 | Type-specific unsigned value, zero unless specified below |

Task and attempt are 1 for types 4–15 and zero otherwise. Transfer is 1 for
types 7–9, 2 for 13–15 and zero otherwise. Only types 8 and 14 carry binary
bodies. All other messages are local control, including flow-control receipts
and acceptance notification. Workers reject credits above the negotiated
chunk limit on either leg. No reverse radio link is modeled.

| Types in numeric order | Exchange |
| --- | --- |
| 1–3 | hello (workload 1), welcome (chunk limit), ready |
| 4–6 | source, owned (checksum), receive (expected checksum for B) |
| 7–9 | pull_input (byte credit), input, received |
| 10–12 | execute, started (monotonic ns), computed (elapsed ns) |
| 13–15 | pull_result (byte credit), result, accepted |
| 16–18 | stop, stopped, error (code 1) |

## Forwarding and bounds

The broker issues one chunk credit at a time. A retains the input and B
acknowledges each complete chunk. The broker checks contact before granting
credit and again before each nonblocking payload write to B or append to
ground. Short writes resume at the next byte. Already admitted bytes can
drain from the kernel during closure. The timestamp records the decision
immediately before a successful write, with no guarantee about syscall or
receiver timing. An outage preserves the live connection and transfer offset.
The simulator still uses full retries.

Pacing uses absolute deadlines based on cumulative bytes divided by the rate,
rounded up to microseconds of open contact time. `poll` waits for readiness,
deadlines or peer loss. Host scheduling can delay a chunk or cause catch-up
bursts. This model makes no RF throughput prediction.

- `--input-rate` defaults to 4,194,304 B/s or 262,144 for interruption.
  `--ground-rate` defaults to 1,048,576 B/s. Both accept 1–1,000,000,000.
- `--input-open-ms` and `--ground-open-ms` default to zero except local ground
  opens at 100 ms. Interruption closes input during `[1000, 3000)` ms.
  `--close-ms` and `--reopen-ms` override that gap. The demonstration fails
  if the chosen rate and window do not produce an observed mid-transfer pause.
- `--chunk` defaults to 16,384 bytes and must be at least 1,024 and at most
  `--queue-bytes` (default and maximum 65,536). One pending transfer and one
  chunk per connection bound application staging. Kernel buffers are separate.
  `--max-payload` is an admission cap of 1–16 MiB, default 1 MiB. The image
  dimensions are fixed.
- Startup including input preparation has a 5 s deadline. The task has 30 s,
  each worker 45 s and each native CTest case 45 s. A normal stop waits up
  to 1 s for acknowledgement and exit. On errors, timeout or interruption,
  the owner closes the socket, allows 1 s for EOF cleanup and sends TERM
  then KILL after another 250 ms only to an unreaped, owned child.
  `waitpid` collects exit status. No worker restarts or task reassignment occur.

## Measured example

One Release run per scenario on Apple M2, macOS ARM64, with JSON Lines enabled.
All times below are elapsed milliseconds. Input and ground durations include
IPC, pacing and contact waits. The failed input duration ends at exit detection.

| Scenario | A / B PIDs | Pair / ground bytes | Startup | Input | Compute | Ground | Assignment to acceptance | Full runtime |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Local | 16346 / 16347 | 0 / 65,536 | 5.406 | — | 0.042209 | 164.254 | 166.445 | 186.916 |
| Offload | 16350 / 16351 | 1,048,576 / 65,536 | 1.746 | 252.892 | 0.031041 | 63.864 | 319.843 | 336.739 |
| Interruption | 16379 / 16380 | 1,048,576 / 65,536 | 2.255 | 6,002.603 | 0.033458 | 64.608 | 6,069.397 | 6,086.943 |
| Worker exit | 16646 / 16647 | 16,384 / 0 | 1.805 | 10.390 | — | — | — | 21.409 |

The ground timer includes waiting for contact. Local ground opens 100 ms
after assignment. Both scenarios pace 65,536 bytes at 1,048,576 B/s
(62.5 ms of service). In eight further runs per configuration the median
ground durations were 163.971 ms local and 64.388 ms offloaded. Adding
`--ground-open-ms 0` to local reduced its median to 64.356 ms.

The first three runs verified one result each. All reaped two workers.
B exited with code 42 after its first chunk in the failure case. The
controller reported zero accepted results and stopped A.

In the interrupted run, 245,760 / 0 / 802,816 bytes were forwarded before,
during and after closure. Input contact waiting took 2,000.252 ms and pacing
took 3,985.412 ms. B entered execution at 6,002.657 ms after assignment,
following complete reconstruction. Each successful offload used 2,162,688
socket payload bytes (two input hops and one output hop) plus 6,744 header
bytes. `forwarded_bytes` counts each modeled leg once.

JSON Lines `elapsed_us` starts at runtime initialization. `assignment_us`
marks the task origin for `admitted_us`, `start_us` and contact settings.
`startup_us` ends at worker readiness. `compute_ns` times the transformation
inside the executor using the monotonic clock, without measuring CPU time.
It includes output allocation and all block averages. Input validation,
the start notification, IPC and ground verification fall outside this interval.
Divide by 1,000,000 to convert nanoseconds to milliseconds.
`runtime_us` includes setup, preparation and shutdown. Timings vary with
host load. Journals stream at most 8,192 events and omit image data.

See [ADR 004](decisions/004-native-runtime.md) for placement, process isolation
and the portable build boundary.
