# Can computing later deliver earlier?

This controlled experiment measures when ground station G accepts a complete result.
All contacts, distances, rates and workloads are synthetic. Times are logical microseconds
from scenario start. There are no orbital measurements or real worker timings.

After the [Debug build](../README.md#build-and-test), run from the checkout root.

```sh
build/debug/orbit compare --scenario scenarios/nominal.json
build/debug/orbit compare --scenario scenarios/input-interruption.json
build/debug/orbit compare --scenario scenarios/downlink-failure.json
build/debug/orbit simulate --scenario scenarios/input-interruption.json --policy egd \
  --json --journal build/interruption.jsonl
```

## Inputs and resources

[The nominal file](../scenarios/nominal.json) defines the version 1 schema. All fields
are required. Use `synthetic: true`, integer quantities, and unique task IDs made of ASCII
letters, digits, underscores or hyphens. Timestamps are nonnegative. Submission must be
within the horizon and no later than the deadline. Each task originates at A and requires G.
The executor can be A or B. B needs the full input from A. A keeps the original throughout.

Each satellite has one nonpreemptive FIFO processor. Each directed link (A→B, A→G, B→G)
has its own FIFO and serves one object through arrival. Different links can operate
simultaneously. There is no shared radio or ground receiver limit. Storage models object
availability without a capacity limit. Large jobs can block smaller jobs behind them.

For positive work `W`, rate `R` in abstract units/s, bytes `N`, bitrate `b` in bits/s
and nonnegative distance `d` in meters, the durations in µs are

```text
compute       = ceil(W × 1,000,000 / R)
serialization = ceil(8 × N × 1,000,000 / b)
propagation   = ceil(d × 1,000,000 / 299,792,458)
transfer      = serialization + propagation
```

Products and sums must fit signed 64-bit integers. The model rounds the two communication
terms separately. Within a predicted contact `[start_us, end_us)`, a transfer can begin
at or after opening and strictly before closing. Arrival including propagation may equal
closing. A transfer must fit in one window. Contacts on a link may touch but cannot overlap.
The same interval rule applies separately to unexpected outages.

## Decisions and outcomes

Each run starts with a fresh [engine](simulation-engine.md) and empty queues.
Simultaneous submissions use file order. The scheduler sees the current task, published
contacts, processing rates, horizon, observed outages and projected release times of
committed FIFO work. An unavailable link has no predicted service until recovery is
observed. Future submissions, future disruptions and their recovery times stay private.

1. A has the input at submission. B is eligible only with a predicted input arrival by
   the horizon. Compute starts at the later of input availability and CPU release.
2. **ECF** minimizes predicted compute finish, then satellite ID (A first).
3. **EGD** minimizes predicted arrival at G by the horizon, then applies the ECF ordering.
   Missing arrivals rank last. Two missing arrivals give the ECF choice.

Placement is fixed. After computation the executor stores the result and waits for
the earliest usable downlink. Interruptions cancel the engine completion handle.
The stored object is sent again from byte zero when a window permits. Each leg allows
two retries after the first attempt. A third interruption fails the task. Lost bytes
count whole bytes serialized by interruption, capped at payload size. Inter-satellite
bytes include wasted A→B bytes. Retries started and retries completed are separate.

The engine orders acceptance before same-tick disruption and deadline checks. Acceptance
is unique and may be late. A miss leaves work eligible to continue. At the inclusive
horizon unfinished tasks retain their lifecycle state. A deadline beyond the horizon is
pending unless already met. Missing times appear as `-` in text and `null` in JSON.
Latency is acceptance minus submission. The JSON includes both predictions and outcomes.

The v1 journal records `task.<id>` events for submission, assignment (policy and executor),
transfer attempts, computation, acceptance, deadline and final state, plus link events.
Reconstruct transitions from executed records only. A cancelled record identifies the
invalidated attempt and its obsolete arrival time. See the [history test](../tests/experiment_io.cpp).

## Analytical reference and simulated results

Six work units at 3 and 2 units/s take 2 and 3 seconds on A and B. The 1 MiB input
needs 1,000,000 µs of serialization plus 5,004 µs of propagation. The 1 KiB result needs
1,000,000 + 3,003 µs. Nominally A waits for 12 s and B for 5 s, giving expected
arrivals of 13,003,003 and 6,003,003 µs. A 10 s deadline and 20 s horizon apply to all
three fixtures. The [regressions](../tests/experiment.cpp) use independent constants.

Observed CLI results in µs and bytes matched the analytical cases.

| Scenario | Policy | Executor | Compute finish | G acceptance | Deadline | A→B bytes |
| --- | --- | --- | ---: | ---: | --- | ---: |
| Nominal | ECF | A | 2,000,000 | 13,003,003 | Missed | 0 |
| Nominal | EGD | B | 4,005,004 | 6,003,003 | Met | 1,048,576 |
| Input interruption | ECF | A | 2,000,000 | 13,003,003 | Missed | 0 |
| Input interruption | EGD | B | 6,505,004 | 7,508,007 | Met | 1,572,864 |
| Downlink failure | ECF | A | 2,000,000 | 8,003,003 | Met | 0 |
| Downlink failure | EGD | B | 4,005,004 | Undelivered | Missed | 1,048,576 |

Nominally EGD gains 7,000,000 µs at a cost of 1,048,576 extra bytes. The hidden
[A→B outage](../scenarios/input-interruption.json) from 0.5 to 2.5 s wastes 524,288
bytes. The full retry arrives at 3,505,004 µs and G accepts one result.

In the [counterexample](../scenarios/downlink-failure.json), A's contact opens at 7 s.
EGD predicts B will still deliver at 6,003,003 µs. A hidden B→G outage from 5.5 to
10 s interrupts transmission after 512 bytes and consumes the rest of B's only window.
ECF succeeds. A favorable prediction can concentrate risk on a single opportunity.
These three cases establish no general ranking.
