# ORBIT architecture and phase gates

## Implemented through Phase 10

CMake builds the `orbit` executable and a small static `orbit_cli` library. The executable
passes arguments and streams to the library. Catch2 exercises the same command handler.
A separate CTest check launches the built executable and checks its version against
the CMake project version. The root uv environment supplies native build tools and
the offline preprocessing and verification environment under `orbital/`.

The independent [`orbit_sim` library](simulation-engine.md) orders and executes callbacks
on a checked logical clock. It supports cancellation, stepping, inclusive horizons,
pause requests, event budgets and a streaming event journal. The tests link the library
directly. The [`orbit_experiment` library](scheduling-experiment.md) validates synthetic
JSON scenarios and runs each policy on a fresh engine. Only the experiment runner sees
the outage schedule. The CLI reports task outcomes and can stream a single run's journal.

The separate [Python pipeline](orbital-mechanics.md) freezes small public GP selections,
propagates them offline and exports versioned contact windows with time-tagged ranges.
[Trace-driven scheduling](orbital-scheduling.md) combines these predicted windows
with synthetic resources and workloads in the same experiment library. A session
can advance by timestamp or event count. No runtime network fetch is required.

The [native runtime](native-worker-runtime.md) runs a controller, broker and ground
verifier in one process and starts two or three separate image workers. Its synthetic contact
windows use the host monotonic clock. Worker code lives outside both simulation libraries.

The [WebAssembly module](webassembly.md) links the two portable libraries and
an in-memory adapter. Node.js exercises the compiled module against native Release.
The [interactive client](interactive-runtime.md) sends asynchronous requests to a
dedicated module worker. Its WASM object owns one active session. A Node transport
tests the same worker logic. [Browser validation](browser-validation.md) runs
the client in headless Chrome. The monotonic playback clock sets inclusive targets.
Only C++ dispatches events and measures scientific outcomes.

```text
public GP snapshot → offline Python preprocessing → frozen contact plan
                                                          ↓
frozen workloads + failure schedule → deterministic C++ engine → experiment artifacts

scripted outage + actual payloads → C++ coordinator and broker ↔ local C++ workers
```

- [ADR 001 — Time and execution boundaries](decisions/001-execution.md) separates the
  simulation from real computation, communication and process timing.
- [ADR 002 — Orbital inputs and delivery](decisions/002-delivery.md) sets the scientific
  assumptions, workload path, scheduling comparison and completion criterion.
- [ADR 003 — Portable experiment boundary](decisions/003-portability.md) separates
  native services and worker execution from the shared simulation.
- [ADR 004 — Native workers](decisions/004-native-runtime.md) defines local IPC,
  explicit placement, image downsampling and planned outage handling.
- [ADR 005 — Task ownership](decisions/005-attempt-ownership.md) defines the
  authority of the surviving controller during [worker recovery](fault-tolerance.md).

The simulator can run headlessly or in [Mission Control](mission-control.md).
React issues serialized commands to the worker and reads snapshots and paged events.
Cesium consumes a separate time-tagged ITRS export using the observed cursor.
Display interpolation cannot change contacts, task transitions or metrics.

[Interactive experiments](interactive-experiments.md) copy one C++ scenario
into independent ECF and EGD sessions. A temporary worker runs comparisons
and a separate session handles task replay. Both share the live viewer's
display data. The portable event queue owns simulated outages and retry
budgets. Phase 7 process supervision and its ownership rules stay native.

## Approved sequence

| Phase | Required evidence before advancing |
| --- | --- |
| 0 · Architecture | Reviewed research question, assumptions and design decisions |
| 1 · Foundation | Reproducible native build, CLI tests, Python checks and CI configuration |
| 2 · Deterministic engine | Stable logical time, event ordering, cancellation and repeatable journals |
| 3 · Analytical comparison | Hand-verifiable synthetic contacts, resources, tasks and both placement policies |
| 4 · Orbital preprocessing | Reference vectors, frame checks, contact convergence and offline export |
| 5 · Integrated experiment | Matched policy runs on identical frozen inputs with auditable decisions |
| 6 · Worker execution | Two local processes, gated payloads and independently verified computation |
| 7 · Reliability | Partitions, process exits, bounded retries and rejection of stale results |
| 8A · WebAssembly | Reproducible build, bounded requests and native parity under Node.js |
| 8B · Interactive execution | Worker-owned sessions, stepping, bounded snapshots and Node parity |
| 8C · Browser verification | Dedicated worker execution, controls and scientific parity in Chrome |
| 9 · Mission control | Offline playback and inspection consistent with recorded state |
| 10 · Interactive experiments | Scheduling comparison, task inspection and simulated fault injection |
| 11 · Production readiness and Vercel deployment | Verified production configuration and deployment |
| 12 · Advanced engineering research | Reproducible studies and measured engineering tradeoffs |
| 13 · Technical publication and open-source release | External reproduction, licensing review, attribution and published limitations |

The initial demonstration targets Phases 1–6 and selected disruption handling from
Phase 7. Each phase owns its tests and documentation. Record measurements and events
as the corresponding behavior becomes available.
