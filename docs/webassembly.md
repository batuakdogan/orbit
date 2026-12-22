# WebAssembly verification

Phase 8A runs the existing C++20 simulation in Node.js. This keeps the eventual
browser client on the same scheduling and numerical implementation as native
Release. No browser, UI, deployment or real worker executes in the module.

## Build and replay

Follow [native setup](../README.md#native-setup). Use Node.js 22.21.1 on PATH.
On a fresh checkout add `--install-sdk` to the build script once. It checks out
[emsdk 7.0.5](https://github.com/emscripten-core/emsdk/tree/7.0.5) under
`build/emsdk` and selects the pinned [individual compiler tool](https://emscripten.org/docs/tools_reference/emsdk.html)
for the host, reusing Python and Node. The script activates it in its own shell,
limits parallelism to two and uses `emcmake` with Ninja and `ORBIT_BUILD_WASM=ON`.

```sh
source .venv/bin/activate
cmake --preset release
cmake --build --preset release --target orbit orbit-reference
bash scripts/build-wasm.sh
node scripts/wasm-smoke.mjs
node scripts/wasm-parity.mjs
```

CI uses only the committed synthetic cases and [small trace](../tests/fixtures/contacts.json).
The following additional checks require the original untracked
[Phase 5 trace](orbital-scheduling.md#observations) at `traces/demo-24h.json`.
The harness generates the workload in a temporary directory. A new GP query changes
the trace. To measure another trace, pass its path and the configuration path to
the benchmark script.

```sh
node scripts/wasm-parity.mjs --frozen
node --expose-gc scripts/wasm-benchmark.mjs
```

## Dependency audit

- **Compatible.** `orbit_sim` and `orbit_experiment` compile all seven core sources.
  They use C++20, nlohmann/json 3.12.0, ordered decisions, stable sorting, integer
  range interpolation, checked durations and standardized `mt19937_64` with explicit
  rejection sampling. Pointer keys serve only for lookup. JSON and classic-locale
  journals avoid binary layout, endianness and host pointer assumptions.
- **Configured.** wasm32 uses 32-bit pointers and `size_t`. Limits precede count
  narrowing and keep percentile indices in range. Default RTTI is enabled. The
  [exception setting](https://emscripten.org/docs/porting/exceptions.html)
  `-fwasm-exceptions` applies to both libraries, the adapter and linking.
  The adapter alone uses a steady clock for profiling. No change to event order,
  policy logic or numerical tolerances was required.
- **Native only.** CLI files, checksums, processes, signals, sockets, supervision,
  threads and Catch2 are excluded. `-sFILESYSTEM=0` disables the virtual filesystem.
  Python generates the trace offline. The configuration's trace path is metadata
  here. The module takes the supplied text and cannot authenticate the dataset.

## Module contract

```js
import createOrbit from "./build/wasm/orbit.mjs";
const orbit = await createOrbit();
const info = orbit.getInfo();
const responseText = orbit.runSyntheticScenario(scenarioText, "egd");
```

The [async factory](https://emscripten.org/docs/compiling/Modularized-Output.html)
creates independent instances. Each call below runs synchronously.

- `getInfo()` returns the engine version and supported scenario, trace, configuration
  and workload versions. `memoryUsage()` returns linear capacity and allocator usage in bytes.
- `runSyntheticScenario(scenario, policy, audit=false)` and
  `runOrbitalExperiment(trace, config, workload, policy, audit=false)` return JSON
  text with `ok`, `result.tasks`, `result.metrics` and separate `timing_ms`.
  Audit mode adds a journal capped at 4 MiB and steps 37 events at a time.
  Normal execution retains no journal.
- `generateWorkload(trace, config)` returns JSON text with `ok` and the exact
  `workload` string. Supply it for replay or pass `null` to generate internally.
  Replay checks seed, count, order, IDs, endpoints, deadlines and profile bounds.
  The seed labels the input. Generation is verified separately by byte comparison.
- Validation failures return `ok: false` and `error` with category, location and
  message. Limits are 256 KiB per scenario, 64 KiB per configuration, 1 MiB each
  for trace and workload, 2,048 tasks and 64 bytes per policy. Each document allows
  16,384 literal opening braces, including those in strings, to bound the JSON
  callback parser's repeated parent scans. Use trusted inputs. Large FIFO backlogs
  can still be expensive. A trap or exhausted runtime can require a new instance.

The [C exports](../apps/wasm/bindings.cpp) keep the interface small without Embind
object handles. Use the [included JS adapter](../apps/wasm/bridge.js) for ownership.
It copies Unicode text to temporary NUL-terminated UTF-8 allocations, borrows the
static metadata, copies each allocated response or error into JS and frees all
owned buffers in `finally`. C++ exceptions are caught inside the boundary. Each
session dies on return. The caller owns JS strings and releases the module by
dropping all references. No binary views escape the adapter. Never cache heap views
across calls because [growth detaches old buffers](https://developer.mozilla.org/en-US/docs/WebAssembly/Reference/JavaScript_interface/Memory/grow).

Pass original JSON text. Signed 64-bit microseconds, work and byte counts and
unsigned 64-bit seeds and event IDs stay in C++. Task and reported executor IDs
are strings. Catalog IDs are bounded integers. Only integers within ±(2⁵³−1)
are safe as JS numbers. The [Node decoder](../scripts/wasm-checks.mjs) uses the
original integer token from the JSON reviver to recover larger values as BigInt.
Preserve raw text where that API is unavailable. A prior parse and reserialization
can irreversibly round a token. Derived means and ratios use double precision.

## Local evidence

Release on Apple M2 ARM64 with Apple Clang 17, CMake 4.5.1, Emscripten 7.0.5 and
Node.js 22.21.1. `orbit.wasm` was 362,038 bytes and `orbit.mjs` 11,931 bytes.
Combined size was 373,969 bytes or 140,906 bytes using separate gzip level 9 streams.

The harness compares the unmodified CLI execution path, a native replay executable
and the compiled module. Native and WASM read identical exported task bytes.
The generator output also matched byte for byte. Both policies matched every
[analytical outcome](scheduling-experiment.md#analytical-reference-and-simulated-results),
including the 524,288 wasted bytes and the undelivered EGD result.

On the original 1,000 tasks, all selected executors, predictions, computation
and delivery times, states, deadlines, retries, bytes, utilization and latency
metrics agreed exactly. Journals matched byte for byte. Timing fields are excluded.

| Policy | Delivered | On time | Late | Undelivered | Offloaded | Pair bytes | Events |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| ECF | 972 | 480 | 492 | 28 | 18 | 119,713,250 | 12,306 |
| EGD | 997 | 611 | 386 | 3 | 478 | 3,557,957,997 | 13,761 |

Run the benchmark command in three fresh Node processes. Import plus initialization
took a median 3.65 ms (3.28–3.68). Each batch measured the first run, warmed up once
more and retained five subsequent runs per policy. Values below are milliseconds,
with medians across batches and full warm execution ranges. ECF runs first.
EGD reuses the module. Native starts a fresh reference process per policy.

| Target | First execution | Warm preparation | Warm execution (min–max) | Warm reporting |
| --- | ---: | ---: | ---: | ---: |
| Native ECF | 20.02 | 12.14 | 18.99 (18.00–20.67) | 5.19 |
| WASM ECF | 27.50 | 14.20 | 23.58 (20.97–26.83) | 5.63 |
| Native EGD | 21.61 | 12.43 | 22.99 (21.35–23.35) | 5.16 |
| WASM EGD | 25.87 | 13.90 | 26.47 (24.38–32.01) | 5.59 |

Preparation includes parsing, validation and scenario assembly. Execution covers
session construction and dispatch. Reporting includes inspection, reduction and
result serialization. These internal timings exclude file access, process startup,
the final envelope, JS copies and validation. They describe this host and Node only.

Ordinary runs fit 8 MiB initial linear memory including a 512 KiB stack. The
128 MiB cap allows room for bounded DOMs, response copies and optional auditing.
Audit grew capacity to 14,221,312 bytes. Ten alternating full runs returned to
184 allocator bytes after each call in the parity harness. The smoke test ran
100 cases per instance, recovered after 21 rejected requests and forced growth
to 19,202,048 bytes in one instance while the other stayed at 8 MiB.
`mallinfo().uordblks` measures allocated space including overhead. Freed pages
can stay with the allocator. Benchmark JS heap after requested collection rose
from 4.89 to 5.05 MB. These bounded samples cannot prove leak freedom.

## Proposed Phase 8B boundary

One dedicated module worker would own a C++ `Session` per experiment handle.
Create with trace, workload, configuration and policy. Start or resume bounded
`process(n)` batches, pause between calls, or `advance(until, budget)`. Return a
sequence-tagged snapshot on demand with logical time, active transfers, processor
queues, changed assignments and deliveries. Request metrics separately. Decouple
batch progress from rendering. Reset by creating a fresh session and invalidating
the previous generation. Destroy explicitly. A future failure model could reuse
attempt identity and acceptance rules with logical events. Native process exits,
PIDs and heartbeat timing have no browser equivalent here.

Serve the ES module and binary from the same origin under a versioned asset
directory, with [`application/wasm`](https://developer.mozilla.org/en-US/docs/WebAssembly/Reference/JavaScript_interface/instantiateStreaming_static)
for the binary. Keep them adjacent or use [`locateFile`](https://emscripten.org/docs/api_reference/module.html)
to resolve the hashed binary URL from a build manifest. Invalidate both together.
Single-threaded execution needs no shared memory or cross-origin isolation.
Browser exception support, worker loading and production asset routing remain untested.
