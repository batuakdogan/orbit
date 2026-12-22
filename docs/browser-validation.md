# Browser validation · Phase 8C

On macOS 27.3 ARM64 (Apple M2), headless Google Chrome 159.0.8154.113 loaded
the generated Emscripten 7.0.5 module inside dedicated module workers. Node
22.21.1 ran the driver and the [separate Node checks](interactive-runtime.md).
Safari 27.3 refused a WebDriver session because remote automation was disabled.
Settings were left unchanged. Safari, Firefox, background tabs, mobile browsers,
production hosting and graphical rendering remain unverified.

## Reproduce

Use the [native prerequisites](../README.md#native-setup), an existing SDK
and installed Chrome. From the repository root run

```sh
source .venv/bin/activate
cmake --preset release
cmake --build --preset release --target orbit orbit-reference
bash scripts/build-wasm.sh
node scripts/browser-smoke.mjs
```

The [driver](../tests/browser/chrome.mjs) uses the standard Mac Chrome
application or `google-chrome` on PATH on Linux. Set `ORBIT_CHROME` to override
the executable. It creates a disposable profile with a private debugging pipe,
closes the browser and removes the profile. No browser or npm packages are
installed. The [static server](../scripts/browser-smoke.mjs) binds an ephemeral
port on 127.0.0.1, serves an allowlist, and closes on exit. Native and direct
WASM references are prepared before listening. No simulation service is needed.

The default check uses tracked inputs. With the original untracked
[24-hour trace](orbital-scheduling.md#observations), run these additional checks.

```sh
node scripts/wasm-parity.mjs --frozen
node scripts/runtime-parity.mjs --frozen
node --expose-gc scripts/wasm-benchmark.mjs
node scripts/runtime-benchmark.mjs
node scripts/browser-smoke.mjs --frozen
```

## Evidence

The [browser tests](../tests/browser/run.mjs) run the normal client and worker
at both `/` and `/nested/`. A [test worker](../tests/browser/probe.mjs) also
checks `DedicatedWorkerGlobalScope`, an exported WASM function via a funcref
table, and non-shared linear memory. It instruments the same runtime for timings
and allocator samples. Chrome reported no unexpected page errors or missing
assets. Two intentional 404s verified `ModuleInitializationFailed` for a missing
binary and a bad `locateFile` URL. Chrome process stderr included macOS display
and GPU diagnostics in headless mode.

The three [analytical cases](scheduling-experiment.md#analytical-reference-and-simulated-results)
and small orbital fixture matched for both policies. The frozen check verifies
trace and workload SHA-256, compares every task field and metric to native
Release and stateless WASM, and compares SHA-256 of the complete UTF-8 event
journals. The [Node harness](../scripts/runtime-parity.mjs) compares journal
bytes directly, including stateful and worker execution.

| 1,000 tasks | Delivered | On time | Pair bytes | Ground bytes | Events |
| --- | ---: | ---: | ---: | ---: | ---: |
| ECF | 972 | 480 | 119,713,250 | 202,725,406 | 12,306 |
| EGD | 997 | 611 | 3,557,957,997 | 207,347,529 | 13,761 |

Checks at hours 0, 1, 6, 12, 18 and 24 compare visible contacts to the trace,
submissions to the workload, and CPU occupancy, busy time, deadline misses and
ground acceptances to task records. The fixture exercises active serialization,
arrival and FIFO reservations. Additional checks cover transferred buffers,
64-bit timestamps, invalid inputs, hidden tasks, stepping, interrupted advances,
stale generations, pause, resume and speed changes at 1, 10, 100, 1000 and 3600×.

Twenty create/load/reset/destroy cycles alternated policies alongside an
independent worker. The frozen benchmark also ran ten measured experiments
after two warm-ups. Live allocator use after deletion was 416 bytes, matching
the benchmark's initial sample. Linear capacity was 8 MiB. The frozen run saw
27 worker targets and zero remaining after destruction. These are bounded
observations. Public destruction rejected pending work immediately. An externally
terminated Chrome worker emitted no exit signal, so rejection took the 30 s
request timeout. Use `destroy()` for lifecycle management.

## Performance

Local warm medians in ms over five runs per policy, ECF / EGD, with audit off.
Each total is the median of whole runs. Inputs were already in memory.

| Path | Prepare or load | Execute or advance | Report | Total |
| --- | ---: | ---: | ---: | ---: |
| Native Release | 11.37 / 11.35 | 17.49 / 20.94 | 4.81 / 4.84 | 33.66 / 37.13 |
| Node stateless WASM | 13.34 / 12.63 | 20.83 / 23.73 | 5.39 / 5.14 | 39.61 / 41.53 |
| Node stateful WASM | 15.67 / 15.60 | 21.55 / 25.48 | 12.78 / 12.66 | 50.01 / 53.63 |
| Node worker | 15.82 / 16.08 | 85.78 / 94.79 | 15.86 / 16.16 | 118.63 / 127.97 |
| Chrome worker | 12.1 / 12.6 | 18.4 / 22.0 | 10.8 / 10.4 | 41.6 / 45.1 |

The first two rows use C++ timers through serialization, including session
construction in execution. The last three measure JS calls through decoded
reports, including construction in load. Workers also include messaging, yields
and structured cloning. Cold Node module initialization took 4.65 ms. Node
worker startup through ready took 38.96 ms. Chrome client creation through
ready took 28.2 ms after page load. Process launch is excluded.

With nested zero-delay timers the first Chrome advances took median 243.4 /
276.3 ms. Using `scheduler.postTask` where available kept the same event and
time bounds while reducing elapsed time in this test. Node used the timer
fallback. A 5 ms main-thread timer fired 42 times during Chrome advances with
a maximum observed gap of 6.4 ms including interval endpoints. The benchmark
observed zero long tasks. These observations exclude rendering.

Midpoint snapshots measured 1,488 / 1,455 compact JSON bytes. Generation through
decode and request round trip both measured 0.3 ms at browser timer precision
(25 samples per policy). A paused round trip was below timer resolution.
Median running pause took 0.1 ms, reset 0.9 ms. Full reports cost substantially
more than snapshots. Reserve task histories and audit journals for explicit
queries outside playback.

## Integration contract

- Use [OrbitEngine](interactive-runtime.md#client) from the future application.
  Await creation, then load original trace, config, optional workload and policy.
  Subscribe to bounded progress, use [controls and queries](interactive-runtime.md#time-and-observations)
  for logical time, contacts, FIFO, assignments, transfers and delivery metrics,
  and discard stale generations. Handle [structured errors](interactive-runtime.md#transport-ownership-and-errors).
  Destroy the owner on teardown. Keep BigInt values lossless in TypeScript.
- A static host such as Vercel can serve the runtime modules from
  `apps/wasm/runtime/` and the matching `build/wasm/orbit.mjs` and `orbit.wasm`
  below one same-origin base. Serve ES modules as `text/javascript` and the
  binary as `application/wasm`. Version the directory by content digest and
  switch all references together. If a bundler renames files, verify the worker
  URL and dynamic import, use a manifest with `locateFile` for the binary, and
  keep generated Node-only branches out of browser dependencies. Bundling,
  caching and deployment still need testing. No shared memory or backend is required.
- Positions need a separate offline asset. Follow [ADR 003](decisions/003-portability.md#separate-geometry-from-state)
  using [models and positions](../orbital/propagation.py) and
  [Station.xyz_m](../orbital/geometry.py). Match catalog IDs, dataset digest,
  UTC start, relative SI microseconds, WGS84 station and ITRS XYZ meters.
  Start with the trace grid plus contact boundaries, test linear interpolation
  at propagated midpoints and refine to an explicit display error tolerance.
  Bound chunk duration and byte size. Display interpolation must never alter
  simulated visibility, transfers or outcomes.
