# ORBIT development handoff

## Start here

ORBIT studies distributed computation across intermittently connected satellites.
When a satellite generates a task, how does anticipating downlinks affect on-time
ground delivery compared with minimizing compute finish time?

Phase 10 extends the published Phase 9B baseline `cba3fcd`
([passing CI](https://github.com/batuakdogan/orbit/actions/runs/51013918548)).
See [Mission Control](mission-control.md) for setup and source credits and
[interactive experiments](interactive-experiments.md) for local verification,
the paired results and portable failure semantics. Phase 10 is committed at `a08848f`. The [public release](mission-control.md#public-release)
uses a separate synthetic export and a prebuilt Vercel deployment. Keep
the local eight-spacecraft research inputs and their geometry private.

The verified Phase 8A implementation on [main](https://github.com/batuakdogan/orbit)
is [ece6000](https://github.com/batuakdogan/orbit/commit/ece6000e64b8a7e05d3cf3206b49c98381888033).
The Phase 8B baseline was a clean checkout at `5efaa81` on main.
[CI run 50962192622](https://github.com/batuakdogan/orbit/actions/runs/50962192622)
passed macOS Debug and Ubuntu Release (73 CTest and 21 Python tests each),
Ubuntu ASan+UBSan (73 CTest), and the separate WASM build, smoke and fixture parity job.
The full frozen comparison ran locally. Check the current revision before editing.

```sh
git status -sb
git log -1 --oneline
gh run list --branch main --limit 3
```

Read [AGENTS.md](../AGENTS.md), the [architecture and five decision records](architecture.md)
and the relevant component guide. Phase 8B adds the [interactive runtime](interactive-runtime.md).
[Phase 8C](browser-validation.md) verifies headless Chrome execution.
[Phase 8B commit 7694b61](https://github.com/batuakdogan/orbit/commit/7694b6109f9712abd19a1b315f0dd2404a13612f)
passed [CI](https://github.com/batuakdogan/orbit/actions/runs/50965406986) including
native, sanitizer and Node worker checks.

## Completed phases and code map

| Phase | Delivered | Main entry points |
| --- | --- | --- |
| 0 | Research question, model and execution boundaries | [ADR 001](decisions/001-execution.md), [ADR 002](decisions/002-delivery.md) |
| 1 | C++20, CLI, uv, Catch2 and CI | [CMake targets](../CMakeLists.txt), [presets](../CMakePresets.json), [CI](../.github/workflows/ci.yml) |
| 2 | Deterministic events, cancellation, stepping and journals | [Engine](../core/include/orbit/sim/engine.hpp), [time](../core/include/orbit/sim/time.hpp) |
| 3 | Synthetic scenarios and placement policies | [experiment API](../core/include/orbit/experiment.hpp), [scheduler](../core/src/scheduling.cpp) |
| 4 | Frozen GP elements, propagation and geometric contacts | [Python CLI](../orbital/__main__.py), `orbital/{propagation,geometry,search,trace}.py` |
| 5 | Contact import, seeded tasks, incremental sessions and metrics | [orbital API](../core/include/orbit/orbital.hpp), `core/src/{trace,workload,experiment,metrics}.cpp` |
| 6 | Independent local workers and contact-gated IPC | [runtime](../native/runtime.cpp), `native/{child,worker,wire,image,contact}.cpp` |
| 7 | Supervision, bounded retries and idempotent acceptance | [ownership](../native/recovery.hpp), `native/{recovery,recover,supervision}.cpp` |
| 8A | Native and WASM replay, module and Node verification | [adapter](../apps/wasm/run.cpp), [C ABI](../apps/wasm/bindings.cpp), [JS](../apps/wasm/bridge.js) |
| 8B | Stateful WASM, asynchronous client and Node worker parity | [client](../apps/wasm/runtime/client.mjs), [worker runtime](../apps/wasm/runtime/runtime.mjs), [binding](../apps/wasm/interactive.cpp) |
| 8C | Dedicated worker execution in Chrome and parity checks | [driver](../scripts/browser-smoke.mjs), [browser tests](../tests/browser/run.mjs) |
| 9A | Approved Mission Control design | [design document](mission-control-design.md) |
| 9B | Interactive globe, offline ephemeris and bounded event history | [application](../apps/mission/src/main.tsx), [export](../orbital/display.py), [integration checks](../scripts/mission-smoke.mjs) |
| 10 | Paired policy runs, task inspection, guided replay and modeled failures | [workspace](../apps/mission/src/Lab.tsx), [simulation](../core/src/experiment.cpp), [frozen checks](../scripts/experiment-checks.mjs) |

## Public release

The final release covers the [hosted eight-spacecraft experiment](build.md#public-experiment)
and [repository presentation](release-notes.md). The deployment at `f4a1bac`
passed [CI](https://github.com/batuakdogan/orbit/actions/runs/51069943270).
The earlier milestones above document the engineering history.

## Contracts to preserve

- `orbit_sim` owns the event queue. `orbit_experiment` adds shared C++ scenarios,
  policies, trace import, generation, replay and metrics. Both stay single-threaded
  and independent of POSIX, host clocks, filesystem access, Python and UI code.
  [ADR 003](decisions/003-portability.md) defines this boundary.
- The native `orbit` CLI uses `apps/orbit/{cli,orbital_cli}.cpp` for files, checksums,
  timing and presentation. Native worker binaries and IPC are separate targets.
  Node invokes the same seven portable C++ sources through the WASM adapter.
- [Engine](simulation-engine.md) orders signed 64-bit microsecond ticks by time,
  phase and insertion sequence. Completions precede disruptions, recoveries,
  submissions, deadlines, scheduling and observation. No backwards scheduling.
  Use checked durations, stable ties and generation-scoped cancellation handles.
  `step`, `run` and inclusive `run_until` skip cancelled entries.
- `read_scenario` loads synthetic input. `parse_trace` and `parse_configuration`
  load orbital inputs. `prepare` generates tasks or replays supplied workload JSON.
  `Session` owns scenario, jobs and callbacks. A borrowed journal must outlive it.
  `advance` and `process` bound logical time and event count. `now` is the last
  dispatched tick. `inspect`, `metrics`, `finish` and `paired` expose outcomes.
- [Orbital preprocessing](orbital-mechanics.md) uses SGP4 WGS72, TEME through GCRS
  to ITRS and WGS84 station geometry. Only acquisition needs network access.
  Keep GP provenance, epochs, UTC start, model settings and trace hashes.
  Predicted visibility does not establish an operational link. Sampling can miss
  short contacts. Numerical agreement cannot establish tracking accuracy.
- Compute rates, bitrates, station and workloads are synthetic. One optional
  input hop precedes computation and direct delivery to the required station.
  Each CPU and channel uses FIFO. Orbital pairs share one half-duplex channel.
  Downlinks are separate. No station-wide cap or bounded storage model exists.
- Contacts are half-open. A complete transfer may arrive exactly at close.
  Apply separately rounded serialization and light time once, using interpolated
  range at start. Simulated interruptions waste serialized bytes and require
  a full retry. A missed deadline leaves the task eligible for late delivery.
- Compare identical inputs and fresh resources. Hide future submissions and
  unannounced failures. ECF minimizes compute finish then ID. EGD first minimizes
  feasible ground arrival, falling back to ECF ordering. Ground acceptance at
  deadline counts. Report undelivered tasks separately and pair common deliveries
  for latency comparisons. Wall-clock measurements never drive simulation events.

## Verified reference results

[Analytical deliveries](scheduling-experiment.md) in microseconds, ECF / EGD

- Nominal 13,003,003 / 6,003,003.
- Input interruption 13,003,003 / 7,508,007. EGD wasted 524,288 bytes.
- Downlink failure 8,003,003 / undelivered.

[Phase 5 baseline](orbital-scheduling.md#observations) used eight satellites,
32 Istanbul downlinks, 135 pair opportunities and a 24-hour prediction.
Seed 42 generated 1,000 tasks over 18 hours with four-hour deadlines.

| Policy | Delivered | On time | Offloaded | Pair bytes |
| --- | ---: | ---: | ---: | ---: |
| ECF | 972 | 480 | 18 | 119,713,250 |
| EGD | 997 | 611 | 478 | 3,557,957,997 |

EGD gained 183 deadline hits and lost 52. Across 972 matched deliveries, mean
latency fell by 5,150.53 s at 29.72× pair traffic. This is one simulated day.
Native and Node WASM matched workload bytes, individual decisions, task outcomes,
metrics and journal bytes. Keep expected values in tests and documentation.

## Native execution and WebAssembly

[Native workers](native-worker-runtime.md) exchange actual image bytes over
Unix socket pairs. A broker gates application forwarding using monotonic time.
Planned contact gaps preserve transfer offsets. Kernel buffers can still drain.
[Recovery](fault-tolerance.md) separates suspicion from confirmed process exit.
SAT-A retains input and retransmits from zero on reassignment. The surviving
controller verifies pixels, attempt and worker incarnation before committing
at most one result. Duplicate execution is possible. No durable controller failover.
Preserve [ADR 004](decisions/004-native-runtime.md) and [ADR 005](decisions/005-attempt-ownership.md).

[WASM contract and measurements](webassembly.md) cover `build/wasm/orbit.mjs`
and `orbit.wasm`. Await the ES factory for each independent instance. `getInfo`,
`generateWorkload`, `runSyntheticScenario`, `runOrbitalExperiment` and `memoryUsage`
are synchronous after initialization. Each experiment owns a fresh C++ session.
JS copies UTF-8 inputs and JSON responses and frees temporary buffers in `finally`.
C++ catches exceptions. Keep original JSON text and use lossless integer decoding
outside the safe Number range. Reacquire heap views after growth.

Current limits include 2,048 tasks, 1 MiB per trace or workload, 8 MiB initial
and 128 MiB maximum linear memory. Normal calls omit history. Audit mode steps
37 events at a time and caps the journal at 4 MiB. Stable allocator samples
cannot prove leak freedom. FIFO projection can become quadratic under backlog.

## Reproduction from the repository root

See [native prerequisites](build.md#native-setup). CI uses uv 0.11.25.
`.python-version` selects Python 3.13.10. [pyproject.toml](../pyproject.toml)
and `uv.lock` pin CMake 4.5.1, Ninja 1.13.2, NumPy 2.5.5, Skyfield 1.55 and
sgp4 2.27. CMake fetches nlohmann/json 3.12.0 and Catch2 3.16.1.
Use at most two compilation jobs. Keep generated files and SDK under ignored paths.

```sh
uv sync --locked
source .venv/bin/activate
for mode in debug release ubsan; do
  cmake --preset "$mode" && cmake --build --preset "$mode" && ctest --preset "$mode" || break
done
pytest -q
ruff format --check orbital
ruff check orbital
cmake --preset release -B build/sim -DORBIT_BUILD_NATIVE_RUNTIME=OFF
cmake --build build/sim --parallel 2
ctest --test-dir build/sim --output-on-failure --no-tests=error
build/release/orbit compare --scenario scenarios/nominal.json
build/release/orbit benchmark --config tests/fixtures/config.json
build/release/orbit-native demo --scenario crash-recovery --json
```

Use [quality checks](build.md#quality-checks) for formatting and clang-tidy.
On Linux run `cmake --preset sanitize && cmake --build --preset sanitize && ctest --preset sanitize`.
Apple Clang 17 ASan can hang before main. Preserve the Linux sanitizer job.

Use Node.js 22.21.1. **First install only**, run `bash scripts/build-wasm.sh --install-sdk`
to install pinned Emscripten 7.0.5 in `build/emsdk`. Reuse an existing installation.
The script activates it in a subshell. Native builds need no SDK activation.

```sh
cmake --build --preset release --target orbit orbit-reference
bash scripts/build-wasm.sh
node scripts/wasm-smoke.mjs
node scripts/wasm-parity.mjs
node --test --test-timeout=10000 tests/runtime.test.mjs
node scripts/runtime-parity.mjs
```

With the original untracked `traces/demo-24h.json` also run

```sh
node scripts/wasm-parity.mjs --frozen
node scripts/runtime-parity.mjs --frozen
node --expose-gc scripts/wasm-benchmark.mjs
node scripts/runtime-benchmark.mjs
```

[Creating new traces](build.md#orbital-preprocessing) changes the inputs.
Never commit operational data, generated workloads, binaries or run logs.
Licensing and snapshot redistribution remain unresolved.

With installed Chrome run `node scripts/browser-smoke.mjs`. Add `--frozen` for
local orbital verification, lifetime checks and performance measurements.
[Browser evidence](browser-validation.md) covers headless Chrome only.

## Mission Control verification

After the WASM build follow the [local setup](mission-control.md#local-setup).
Regenerate the display bundle when either input changes. Production preview and
development both passed the Chrome application checks on Apple Silicon, including
backward replay, generation replacement and both complete 1,000-task runs.
The Phase 10 [verification commands](interactive-experiments.md#verification)
add workload, decision, recovery and UI regressions. Local checks cover 76 CTest
cases each in Debug, Release and UBSan, 23 Python tests, 23 worker tests and
three frontend tests. The tracked synthetic fixture is for offline setup.
Use only the original pair to reproduce the reported scientific results.

Scaling studies and release review remain future work. Keep the frozen inputs,
display exports, screenshots and generated public bundles out of Git.
