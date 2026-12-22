# Interactive runtime · Phase 8B

The [ES client](../apps/wasm/runtime/client.mjs) starts a dedicated
[module worker](../apps/wasm/runtime/worker.mjs). Its [runtime](../apps/wasm/runtime/runtime.mjs)
loads the generated `build/wasm/orbit.mjs` and adjacent binary. An
[Embind object](../apps/wasm/interactive.cpp) owns a single C++ session.
[Node worker_threads](../scripts/orbit-node.mjs) tests the same client and
runtime using a different transport. No simulation runs on the client thread.
The [stateless module](webassembly.md) and [native IPC workers](native-worker-runtime.md)
remain separate execution paths.

## Client

After the [WASM build](../README.md#webassembly-verification), run this as a
Node ES module saved at the checkout root.

```js
import { readFileSync } from "node:fs";
import { createNodeEngine } from "./scripts/orbit-node.mjs";

const orbit = await createNodeEngine();
try {
  const trace = readFileSync("tests/fixtures/contacts.json", "utf8");
  const config = readFileSync("tests/fixtures/config.json", "utf8");
  await orbit.loadExperiment({ trace, config, policy: "egd" });
  await orbit.step();
  await orbit.advanceUntil(6_003_003);
  console.log((await orbit.getMetrics()).delivered); // 1
  await orbit.reset();
} finally {
  await orbit.destroy();
}
```

The browser entry is `OrbitEngine.create({ snapshotHz, onEvent })` from
`apps/wasm/runtime/client.mjs`. Both options are optional. It calls
`initialize()` once. Alternatively call `new OrbitEngine(options)` then `initialize()` to allow
destruction during startup. Read `state` and `generation` on the client. Operations return
promises. Await a load or reset before issuing commands for the new generation.

| State | Legal operations |
| --- | --- |
| Uninitialized | Initialize once |
| LoadingModule | Destroy. Other requests fail until ready |
| Ready | `loadExperiment({trace, config, workload?, policy, audit?})` or `loadExperiment({scenario, policy, audit?})` |
| LoadingExperiment | Synchronous construction in the worker. Later messages wait and undergo generation checks |
| Paused | `start()` or `resume()`, idempotent `pause()`, `step(count=1)`, `advanceUntil(us)` |
| Running | `pause()` stops at the last completed batch |
| Advancing | Wait for the inclusive cutoff. Pause, reset or replacement interrupts the promise with `Interrupted` |
| Completed | `getReport()` returns final tasks and metrics. Reset or reload to run again |
| Error | Destroy and create a fresh engine |
| Destroyed | Repeated `destroy()` returns the same promise. Other calls reject |

With a loaded experiment, inspection, `setPlaybackSpeed(x)`, `reset()` and
replacement are available even during playback. Reset recreates the session from
its immutable scenario and retains playback speed. To change policy, load the
inputs again with `"ecf"` or `"egd"`. Failed validation preserves the active run.
A successful swap stops old timers, increments generation and enters Paused.
Destroy from any state rejects pending promises, requests explicit C++ deletion
and terminates the worker, with a one-second fallback if shutdown stalls.

## Time and observations

`step` dispatches 1–256 live events, stopping at completion. It can split
same-tick phases. `advanceUntil` accepts a safe integer or BigInt from the
current cursor through the horizon, including all events at the cutoff. The
[engine](simulation-engine.md) supplies ordering and cancellation semantics.

The [clock](../apps/wasm/runtime/clock.mjs) targets the lesser of the horizon
and `origin_us + floor((performance.now() - origin_ms) * 1000 * speed)`.
Speed can be 1, 10, 60, 100, 600, 1000 or 3600. A change reanchors at the old
target. Resume anchors at the observed cursor, discarding paused time and
unprocessed playback lag. Delayed timers catch up without skipping events.
Each automatic or inclusive turn runs at most eight 32-event calls, checking a
4 ms budget between calls. Backlogged work yields to another task via
`scheduler.postTask` when available or a zero-delay timer otherwise. A caught-up
worker waits 16 ms. Pause and reset invalidate queued callbacks. The budget
cannot preempt a callback or bound host scheduling delays. `lag_us` is target minus
observed cursor during playback.

- `getSnapshot()` returns detached values. `now_us` is the last event tick.
  `cursor_us` includes proven idle time up to the requested cutoff. A budget
  stop cannot move it ahead of pending events. Snapshots include horizon, policy,
  state, speed, events, task counts, satellite summaries, visible contacts,
  active transfers and ground acceptances. Half-open geometry can coexist
  with an observed disruption. No positions or future failures are inferred.
- `getSatellite("11")` adds the assignment FIFO including any active head
  and incident contacts. `queued` excludes a computing head and includes
  reservations waiting for input. Utilization is elapsed busy time divided
  by observed time, null at zero. `active_task` indicates instantaneous use.
- `getTask("T1")` returns only a submitted task, including source, deadline,
  assignment, predictions, actual timestamps, bytes, retries and acceptance.
  `getActiveTransfers()` reports endpoints, leg, start, expected arrival,
  bitrate, payload and serialized whole bytes. All bytes can be serialized
  while propagation continues. Interruption discards progress for that attempt.
- `getMetrics()` uses the [Phase 5 definitions](orbital-scheduling.md#synthetic-inputs-and-metrics).
  Metric `now_us` is the observation cutoff. Partial reports add unsubmitted,
  pending, failed and missed-deadline counts. Undelivered includes pending and
  failed. A miss can still lead to late delivery. Deadline success and offload
  rate divide by submissions. Latencies include only ground-accepted tasks,
  with null statistics for an empty sample. Final metrics match stateless output.

## Optional event feed for Mission Control

Set `feed: true` in `loadExperiment`. The snapshot adds `event_count`, the number
of observed activity records through this cursor. Call `getEvents(after = 0, limit = 128)`
with a nonnegative exclusive index and a limit of 1–256. The response contains
`rows`, `next`, `total` and `dropped` (records skipped since the requested index).
Pass `next` back to continue. Reading ahead of the current total fails. A disabled
feed rejects reads. Discard pages and restart at zero on a generation change.

The adapter passes task metadata to the worker on successful replacement.
Each bounded advance provides just its journal delta. With audit off, the adapter
clears those bytes immediately. The worker keeps 16,384 executed transitions
in dispatch order. Entries carry a 1-based index, stable journal ID, logical
`at_us`, task, type and applicable endpoints. Transfer bytes describe the full
payload, even for an interrupted attempt. Cancelled arrivals are excluded.
Assignment, submission, compute, transfer, missed deadline and acceptance events
are observations. Only the snapshot describes what remains active. A concurrent
reader must cap displayed rows at its snapshot's `event_count`.

## Experiment queries

`loadExperiment` also accepts `faults`, a JSON string containing up to 16
[modeled changes](interactive-experiments.md#failure-and-recovery-model).
Reset preserves this scenario. With `feed: true`, `getStudy()` returns observed
tasks, milestones, decision records and cursor metrics. A stopped or completed
run can request `getComparison()` to finish independent copies under both
policies. This result includes both studies, paired statistics, the canonical
workload digest and separate elapsed worker milliseconds. With faults present,
it includes nominal metrics for each policy. Neither query advances the live
session. The UI runs the full comparison in a disposable worker.

## Transport, ownership and errors

Protocol v1 requests carry `{v, id, generation, op, payload}`. Positive safe
integer IDs strictly increase. The worker handles messages in arrival order,
with asynchronous initialization and advancement completing separately.
Responses carry `{v, type:"response", id, generation, state, ok, result|error}`.
Destroy applies to the whole runtime. Other operations require the current
generation. The client rejects stale replies and ignores stale notifications.
`onEvent` receives state, progress, completed and error messages. Progress
includes a snapshot at up to `snapshotHz` (default 10, maximum 20). Zero sends
only clock and event progress at up to 10 Hz. One sequence may await a one-way
`ack` at a time. Intermediate updates coalesce. The client caps pending calls
at 32 and allows one each of load, snapshot, study, comparison and final report at a time.

Supply original JSON text or dedicated UTF-8 ArrayBuffers. Posting transfers and
detaches those buffers even if later validation fails. Absent or null workload
selects C++ generation. [Phase 8A limits](webassembly.md#module-contract) apply,
with interactive IDs capped at 128 bytes. Audit is opt-in and only the final
report includes the bounded 4 MiB journal. The worker retains no input views.
Embind copies values. The C++ owner releases the session before its journal.
The JS wrapper calls `.delete()` once and guards reuse. Unsafe integer tokens
decode to BigInt via JSON reviver source access. Timings stay outside reports.

Rejections use `OrbitError` with `code`, `message` and `location`. Invalid
inputs, unknown IDs, invalid transitions, stale generations and busy requests
are recoverable. Module failure, precision failure, a simulation exception,
transport failure or a 30 s request timeout require a new engine. Browser
worker termination can be silent, so the timeout also bounds pending requests.

## Evidence

Use the [reproduction commands](development-handoff.md#reproduction-from-the-repository-root).
The WASM CI job uses only tracked fixtures. Local Node 22.21.1 tests also used the
[original frozen trace](orbital-scheduling.md#observations). Native Release,
stateless WASM, direct stateful WASM and the worker agreed on every task,
decision, metric and journal byte for nominal, input interruption, downlink
failure, orbital fixture and both 1,000-task runs. Strategies included single
events, 37-event batches, hourly and irregular cutoffs, resets and paused then
resumed 3600× playback. A controlled clock also reproduced the complete input
interruption report at all seven speeds. ECF delivered 972 with 480 on time and 12,306 events.
EGD delivered 997 with 611 on time and 13,761 events.

[Local benchmark](../scripts/runtime-benchmark.mjs) on Apple M2 ARM64,
Emscripten 7.0.5. The binary was 459,948 bytes and JS glue 47,175 bytes.
One cold import and module initialization took 4.81 ms. Worker startup to
Node's online signal took 15.73 ms and remaining initialization 7.05 ms.
Medians in milliseconds after one warm-up per policy, five full runs and
25 midpoint snapshot and paused round-trip samples per policy, audit off.

| Operation | ECF | EGD |
| --- | ---: | ---: |
| Stateless C++ session setup and execution | 24.29 | 40.31 |
| Stateful load, direct / worker | 20.55 / 24.97 | 23.18 / 22.64 |
| Direct dispatch in batches of 32 | 31.74 | 42.35 |
| Worker advance through horizon including yields | 105.15 | 103.98 |
| Load through decoded report, direct / worker | 76.55 / 152.58 | 83.66 / 150.02 |
| Snapshot generation, serialization and decode, direct / worker | 0.415 / 0.471 | 0.444 / 0.473 |
| Snapshot compact JSON bytes, excluding envelope | 1,488 | 1,455 |
| Already paused round trip | 0.035 | 0.038 |
| Worker reset | 1.92 | 1.57 |

One worker shutdown took 3.30 ms. Direct allocator use returned to 464 bytes
after each of 12 releases with 8 MiB linear capacity. Stable samples cannot
prove leak freedom. Compact JSON size approximates payload size. Structured
clone overhead and browser timing can differ.

## Browser verification

[Phase 8C](browser-validation.md) exercises the production client and worker
in headless Chrome. See the [integration contract](browser-validation.md#integration-contract)
for asset paths, portability gaps and the separate display ephemeris.
