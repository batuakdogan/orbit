# Native worker recovery

One surviving controller owns one in-memory task. The local broker and workers
are trusted. A worker can crash, disconnect, stall or send a delayed or repeated
result. A planned link outage only suspends modeled payload forwarding.
Controller, broker and host failures, malicious workers, durable recovery,
multiple controllers, consensus and remote hosts are outside the model.

## Run locally

Use the [native setup](../README.md#native-setup). From the repository root run

```sh
cmake --preset release
cmake --build --preset release
build/release/orbit-native demo --scenario crash-recovery --json
build/release/orbit-native demo --scenario planned-outage --json
build/release/orbit-native demo --scenario worker-restart --json
build/release/orbit-native demo --scenario stale-result --json
build/release/orbit-native demo --scenario duplicate-result --json
build/release/orbit-native demo --scenario retry-exhaustion --json
```

Exit 0 indicates verified acceptance. A terminal task failure returns 4,
including the expected exhaustion case. Usage errors return 2, runtime errors
1, INT and TERM normally 130 and 143. The [original four scenarios](native-worker-runtime.md)
retain protocol v1 and their exit codes, including 3 for `worker-exit`.
Append `--journal build/recovery-events.jsonl` with a new path for up to
32,768 timestamped events. No image bytes are logged.

## Ownership and transfer

```mermaid
stateDiagram-v2
    [*] --> Submitted
    Submitted --> Assigned
    Assigned --> Input
    Input --> Ready: full length and checksum
    Ready --> Computing
    Computing --> ResultPending
    ResultPending --> Output
    Output --> Delivered: current owner and verified bytes
    Assigned --> Recovery: owner lost
    Input --> Recovery: owner lost
    Ready --> Recovery: owner lost
    Computing --> Recovery: owner lost
    ResultPending --> Recovery: owner lost
    Output --> Recovery: owner lost or delayed submission
    Recovery --> Retrying: budget and source available
    Retrying --> Assigned: ready executor
    Recovery --> Failed: source or budget lost
    Retrying --> Failed: no eligible executor
```

Cancellation and deadline expiry can also terminate any active task.
SAT-A keeps its 1 MiB tile until shutdown. Losing this sole authoritative
source during recovery is terminal. The controller reference is only for
validation. Each replacement starts at byte zero. The same one-credit
broker, pacing, pause offsets and independent pixel check apply to every
attempt. Contact times for these six scenarios use runtime initialization
as their common monotonic origin, including across retries.

```mermaid
sequenceDiagram
    participant A as SAT-A
    participant R as Controller and broker
    participant B as SAT-B
    participant C as SAT-C
    A->>R: Input chunks for attempt 1
    R->>B: Gated input
    B->>R: Checksum of transformed top half
    R->>B: Controlled SIGKILL
    R->>R: Observe exit, revoke attempt 1, back off
    R->>C: Check health and bind attempt 2
    A->>R: Entire input again
    R->>C: Gated input
    C->>R: Computed output over ground contact
    R->>R: Verify every byte and accept once
```

Sessions start with `posix_spawn` and a fresh socket pair. The worker receives
its role and incarnation as arguments. Registration checks connection identity,
protocol, workload 1 and readiness. The v2 header retains the [24-byte layout](native-worker-runtime.md#protocol-v1)
with byte 1 used for the nonzero incarnation, byte 2 set to 2 and byte 6
carrying the attempt for task traffic. IDs 1–3 denote A, B and C. Control
types 19–24 are ping, pong, assign, bound, checkpoint and replay. Assign
carries the next attempt in its value. Bound and subsequent data must match
that attempt. The fixed workload implies 1024² input and 256² output.
Other versions, identities, invalid lengths and out-of-sequence data fail closed.

Only registered executors are candidates. Initial preference is B. For a retry
the controller probes the alternate C when present, otherwise it can restart B.
Both routes have identical scripted capabilities. Restart requires reaping the
previous process, incrementing its incarnation and completing registration.
In `worker-restart` B dies just after registration, before assignment. A new
B takes the first attempt. `retry-exhaustion` uses only A and B, with a real
mid-computation exit on every attempt. These choices are independent of ECF/EGD.

## Liveness and limits

The single controller thread polls local sockets during pacing, contact waits
and backoff. It checks cancellation and deadlines, observes exits, then services
ready peers in A/B/C order. Queued replies take precedence over idle suspicion.
At most one heartbeat is outstanding per worker. Incoming frames demonstrate
progress. A partially written frame cannot be interleaved with a probe.
A blocked request, including computation, uses its own silence timer. Poll
slices are at most 50 ms. A missed response creates suspicion. Progress restores
health. Continued silence revokes ownership and the controller can terminate
the unresponsive child. Only observed process status confirms exit.

The local control plane remains available during modeled contact loss, giving
stronger observability than a disconnected spacecraft. During the default
`planned-outage`, input pauses over [400, 1200) ms. Previously admitted socket
bytes can drain. No fresh payload write is admitted while closed. Closing a
contact alone never revokes ownership. The overall deadline still applies.

| CLI control | Default | Meaning |
| --- | ---: | --- |
| `--heartbeat-ms` / `--suspect-ms` / `--timeout-ms` | 250 / 1500 / 3000 | Idle probe, suspicion, progress expiry |
| `--attempts` / `--restarts` | 3 / 2 | Total attempts and separate restart budget, each capped at 8 |
| `--backoff-ms` / `--multiplier` / `--max-backoff-ms` | 100 / 2 / 1000 | Capped exponential retry delay |
| `--restart-ms` | 100 | Additional delay before each restart |
| `--startup-ms` / `--shutdown-ms` | 5000 / 1000 | Registration and stop handshake limits |
| `--deadline-ms` | 30000 | Overall deadline from submission, maximum 60000 |

A failed restart consumes a restart token. Invalid input or result, no eligible
worker, source loss and exhausted budgets end the task. Workers have a 75 s
outer bound. Retiring a session releases its connection and partial state.
Cancellation unwinds ownership and reaps launched children.

## Acceptance and delayed data

```mermaid
flowchart TD
    A[Complete submission] --> B{Current task, attempt, worker and incarnation?}
    B -->|No| C[Reject stale]
    B -->|Yes| D{All expected pixels correct?}
    D -->|No| E[Reject invalid]
    D -->|Yes| F{Already delivered?}
    F -->|Yes| G[Count duplicate and acknowledge]
    F -->|No| H[Check output state and deadline, commit delivered]
```

The serialized transition to delivered is the acceptance point. Cancellation
observed after verification but before this transition prevents delivery.
Later cancellation or worker exit cannot revoke it. A worker ignores repeated
matching acknowledgements until shutdown. Terminal
states cannot be reopened. `stale-result` withholds a complete broker-held
submission for a controlled 100 ms delivery timeout, revokes ownership and
releases the original tagged bytes after replacement acceptance. Tests also
release them before the replacement result. `duplicate-result` suppresses
the first acknowledgement and requests a second real downlink before acknowledging.

An eligible task can start one or more executions. There is no exactly-once
execution or guaranteed delivery. At most one result can be accepted during
the controller lifetime. The bounded history ends with this run. See
[ADR 005](decisions/005-attempt-ownership.md). A future browser could replay
equivalent logical events using task, attempt, state and cause fields while
keeping native clocks, PIDs, signals and descriptors outside the portable core.

## Measurements

Five Release runs per scenario on Apple M2, macOS ARM64, with JSON Lines enabled.
Medians in milliseconds. Each input retransmission is 1,048,576 bytes.

| Scenario | Attempts | Restarts | Retransmissions | Accepted | Submission to acceptance |
| --- | ---: | ---: | ---: | ---: | ---: |
| Crash recovery | 2 | 0 | 1 | 1 | 682.407 |
| Planned outage | 1 | 0 | 0 | 1 | 1877.715 |
| Worker restart | 1 | 1 | 0 | 1 | 431.997 |
| Stale result | 2 | 0 | 1 | 1 | 853.469 |
| Duplicate result | 1 | 0 | 0 | 1 | 327.450 |
| Retry exhaustion | 3 | 2 | 2 | 0 | No delivery |

Crash detection took 1.176 ms from the controlled SIGKILL request to observed
exit. The injection path checks nonblocking waitpid with 1 ms poll sleeps.
This includes polling and host scheduling delay. It measures neither heartbeat
expiry nor satellite network latency. Unscripted exits are observed through
socket events and process checks. A disconnect alone does not prove death.
Reassignment took 101.333 ms from detection to new assignment. Verified
delivery took 421.199 ms from the first injection. Restart scheduling to
readiness took 103.200 ms in the restart scenario. Unknown injection times
and unavailable deliveries are null. `runtime_us` includes cleanup.

The journal recorded one stale rejection and one duplicate rejection in their
respective scenarios. All 85 children were reaped. `payload_bytes` sums modeled
input and ground forwarding once per leg, excluding headers. `wasted_bytes`
counts invalidated or unsuccessful transfers and the duplicate downlink.
Retransmitted input counts actual forwarding on attempts after the first.
These are host measurements with synthetic contacts and variable OS timing.
