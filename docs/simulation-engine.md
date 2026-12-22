# Deterministic simulation engine

The `orbit_sim` C++20 library runs one callback at a time on a single thread. The
clock jumps to the next live event. Idle intervals consume no simulation steps.
The engine has no orbital, worker, I/O transport or real-time dependencies.

## Example

Link against `orbit_sim` and include [engine.hpp](../core/include/orbit/sim/engine.hpp).
The labels below exercise ordering only.

```cpp
#include "orbit/sim/engine.hpp"

#include <iostream>

using namespace orbit::sim;

void noop(Engine&) {}

int main() {
    Engine sim{std::cout};
    const auto at = Time::from_us(10);
    sim.schedule_at(Time::from_us(1'000'000'000'000), Phase::completion, "far", noop);
    auto obsolete = sim.schedule_at(Time::from_us(4), Phase::submission, "obsolete", noop);
    sim.schedule_at(at, Phase::deadline, "deadline", noop);
    sim.schedule_at(at, Phase::disruption, "close", noop);
    sim.schedule_at(at, Phase::completion, "finish", [](Engine& current) {
        current.schedule_at(current.now(), Phase::completion, "accept", noop);
    });
    sim.cancel(obsolete);
    sim.run();
    return sim.journal_failed() ? 1 : 0;
}
```

The first record cancels `obsolete` at time zero. The five executed events are
`finish`, `accept`, `close`, `deadline` and `far`. The
[journal test](../tests/determinism.cpp) compares every byte of this history.

## Time and ordering

[Time and Duration](../core/include/orbit/sim/time.hpp) represent an absolute offset
from scenario start and a relative interval, respectively. Both default to zero and
store signed 64-bit integer microseconds. `from_us` takes integers and `us()` returns
the count. Addition checks available range before adding. Negative inputs and negative
differences raise `std::invalid_argument`. Overflow raises `std::overflow_error`.
Use `sim.now() + Duration::from_us(1)` for the next tick. Zero duration is an
instantaneous transition. Callers must round any positive fractional work up to at
least one tick before conversion.

Each event's key is `(time, phase, insertion sequence)` in ascending order.

| Phase | Ordering category |
| --- | --- |
| 0 · completion | Previously valid completions and acceptance |
| 1 · disruption | Closures, failures and interruptions |
| 2 · recovery | Recovery and openings |
| 3 · submission | New work and observations of workload changes |
| 4 · deadline | Deadline evaluation |
| 5 · scheduling | Decisions and activity starts |
| 6 · observation | Invariants and reporting |

At the current time, only the current or later phases are legal. This rule survives
returns from the execution loop. At a future time any phase is allowed. Peers already
waiting in the same phase precede newly inserted peers. These rules order completion
before closure and acceptance before deadline evaluation. Future models must enforce
their own eligibility rules.

## Execution contract

- `schedule_at(when, phase, kind, action)` returns a handle. The engine stores a
  copyable `std::function<void(Engine&)>` by value. Past times, earlier same-time
  phases, invalid phases, empty actions and invalid kinds raise `std::invalid_argument`.
  Rejections consume no ID. ID exhaustion raises `std::overflow_error`.
- `now()` reports the last dispatched timestamp, initially zero. `pending()` counts
  live queued events, excluding the current callback. `cancelled()` counts successful
  cancellations.
- `step()` executes one valid event and returns true, or false when none remain.
  A cancelled-only queue behaves like an empty queue.
- `run()` drains the queue. `run_until(t)` includes new events at `t`, leaves later
  events pending and never advances the clock across an idle gap to the horizon.
  A horizon before `now()` raises `std::invalid_argument`.
- `run(n)` and `run_until(t, n)` bound successful dispatches per call. Zero permits no
  dispatch. Omit the budget for an unbounded run. A time horizon alone cannot stop a
  same-time loop.
- Both runs return `RunResult{reason, executed}`. A handler's `request_pause()`
  takes effect after its transition. Otherwise the first applicable stop reason is
  `empty`, `horizon` or `budget`, in that order. Call any execution method to resume.
  Recursive execution and pause requests outside execution raise `std::logic_error`.
- A throwing action is consumed. The failure is journaled and the original exception
  propagates. The clock, phase and earlier mutations, including child events, remain
  in effect. Resume only if the caller knows the model is consistent.

## Ownership, cancellation and cost

The nonmovable engine owns a binary heap of shared event pointers. Dispatch retains
the top event locally, removes it and detaches its action before calling user code.
Callbacks can safely change the heap. Prefer value captures. Any referenced state
must outlive its callback.

Each successful insertion creates a distinct generation with a never-reused 64-bit
sequence starting at one per engine. The sequence is also the event ID. A handle
holds a weak reference to that generation. `cancel(handle)` returns true once for a
live event owned by this engine. It returns false for default, expired, foreign,
cancelled, running and finished handles. To replace work, cancel the old handle and
schedule a new event. The old handle cannot target its replacement.

Cancellation detaches the action, records the cancellation and releases captures
before returning. This preserves journal order if cleanup triggers another
cancellation. The empty entry stays until it reaches
the heap root. With `N` heap entries, scheduling and removal cost O(log N), root
inspection and cancellation O(1), excluding label processing, capture destruction and
I/O. Skipping `k` cancelled roots and dispatching one event costs O((k + 1) log(N + 1)).
Each entry is removed at most once. Storage is O(N) plus labels and captures.
Caller-retained weak handles can keep control blocks allocated. There is no history
table or heap compaction.

## Journal and reproducibility

`Engine{}` disables logging. `Engine{stream}` borrows a passive output stream for the
engine's lifetime. Use a binary file stream for exact LF bytes. The engine buffers one
JSON Lines record at a time. A failed write sets `journal_failed()` and stops recording
without changing execution or masking exceptions. Check the flag and flush and check
the stream before accepting a run artifact.

```json
{"v":1,"at_us":0,"event_us":4,"phase":3,"id":2,"seq":2,"kind":"obsolete","outcome":"cancelled"}
```

Version 1 uses fixed field order and decimal integers. `at_us` is the recording time.
`event_us` and `phase` describe the scheduled event. Kinds must match
`[A-Za-z0-9_.-]+` so they require no JSON escaping. Outcomes are `executed`, `failed`
and `cancelled`. A successful cancellation is recorded immediately, before the
outcome of any enclosing handler.

Identical inputs and deterministic handlers yield the same journal on the tested
toolchain. Callers control their own randomness and external state. Native ARM64 and
wasm32 produced identical journal bytes for the [Phase 8A comparisons](webassembly.md).
Other platforms remain unverified. This is a transition history. It contains neither
callback code nor application state and cannot restore a simulation.
