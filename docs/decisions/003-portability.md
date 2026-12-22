# ADR 003 — Keep experiment execution portable

**Phase 5 decision.** The native simulator and a future browser client need
identical placement, event ordering, integer arithmetic and resource accounting.

## Decision

Keep the single-threaded `orbit_sim` and `orbit_experiment` libraries independent
of files, terminal output, system clocks, processes and platform APIs. They use
standard C++20 and nlohmann/json. A session owns an immutable scenario, stable
jobs and one engine. A caller may lend a passive journal stream for that lifetime.
[Native CLI](../../apps/orbit/orbital_cli.cpp) code handles paths, SHA-256,
wall-clock measurements and presentation. Library-only builds set
`ORBIT_BUILD_CLI=OFF` and `BUILD_TESTING=OFF`. The native regression suite tests
the CLI too. Keep native workers and IPC outside these libraries.

## WebAssembly and worker ownership

[Phase 8A](../webassembly.md) verifies modular Emscripten output under Node.js.
A narrow value-based C interface returns JSON. The adapter owns temporary buffers
and converts exceptions into errors. The CLI and module share task reporting.
A supplied workload can be replayed independently of generation.

[Phase 8B](../interactive-runtime.md) adds one owning Embind object per dedicated
module worker. Explicit deletion releases its session and borrowed journal in order.
The original stateless C ABI remains available. Reset reconstructs the session from
the immutable scenario. Successful replacement changes the protocol generation.
C++ tracks the observed cutoff separately from the last event so that inspection
can account for idle intervals. The worker supplies bounded targets and event
budgets. Node exercises the common runtime. [Phase 8C](../browser-validation.md) verifies
loading and execution in headless Chrome.

The core uses fixed-width time and IDs, checked durations, ordered containers and
integer decisions. It needs C++ exceptions, calendar types, 64-bit arithmetic and
a compatible standard library. Translate exceptions at the module boundary.
Keep signed 64-bit microseconds in C++. Only convert verified safe integers within
±(2⁵³−1) to JavaScript Number. Use decimal strings or BigInt for larger counts,
seeds, IDs or times before JSON parsing can round them. Check 32-bit allocation
limits, DOM and contact copies, journal backpressure, and replay equivalence across
toolchains. Release the session between runs. Cancelled events may persist until
heap cleanup. Native timing and checksum adapters stay outside the module.

## Separate geometry from state

Range samples alone cannot recover positions. Retain the frozen GP manifest,
software versions, station settings and UTC origin. [Mission Control](../mission-control.md) uses the same offline
`models` and `positions` functions to export bounded batches of ITRS XYZ meters
keyed by catalog ID and relative microseconds, with the matching dataset digest,
frame, time model and WGS84 station coordinates. Include contact boundaries, test
interpolation against propagated midpoints and refine spacing to an explicit error
budget. Keep this ephemeris separate from the contact plan. Use engine state for
contacts, transfers and outcomes, regardless of display interpolation.

The optional event feed consumes journal deltas inside the worker. It can
observe transfers shorter than a progress interval without changing the C++
event queue. An explicit audit still owns its full bounded journal. Use each
snapshot's event count as an inclusive limit within its generation.
