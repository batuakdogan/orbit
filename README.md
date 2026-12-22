# ORBIT

[Open Mission Control](https://orbit-mission-control-taupe.vercel.app/) ·
[Reproduce the public experiment](#public-experiment)

Eight fictional spacecraft process tasks and send results to Istanbul.
**Run demo** follows a task that finishes computing later but reaches Earth
earlier. **Compare** runs both schedulers on identical inputs in a browser
worker using the C++20 engine compiled to WebAssembly.

ORBIT is an independent engineering project to study distributed computation in low Earth
orbit. The simulator compares workload placement decisions under intermittent
connectivity and limited compute capacity. Its primary outcome is the time a
required ground station accepts a result.

**Research question.** When a satellite generates a task, how does anticipating future
downlinks affect on-time ground delivery compared with minimizing computation finish time?

**Phase 3 · Synthetic scheduling experiment.** Compare earliest compute finish (ECF)
and earliest ground delivery (EGD) on the [deterministic engine](docs/simulation-engine.md).
In the nominal case EGD computes later and delivers seven seconds earlier. A hidden
downlink failure reverses the ranking. See the [model and results](docs/scheduling-experiment.md).

**Phase 4 · Orbital preprocessing.** The Python CLI predicts positions and geometric
contacts from frozen public GP elements.

**Phase 5 · Trace-driven scheduling.** The C++ simulator compares ECF and EGD on
the same trace and synthetic workload. See the [paired results](docs/orbital-scheduling.md).

**Phase 6 · Native workers.** Two supervised processes on one host exchange binary
image data over Unix-domain sockets. A broker applies scripted communication windows.

**Phase 7 · Worker recovery.** The native controller can reassign a task, restart
a worker and reject obsolete or repeated results.

**Phase 8A · WebAssembly.** The same scheduling libraries run under Node.js.
[Native and WASM parity](docs/webassembly.md) covers decisions, events and metrics.

**Phase 8B · Interactive runtime.** A dedicated module worker owns a stateful C++
session. The [asynchronous client](docs/interactive-runtime.md) supports playback,
stepping and live inspection. Node worker tests cover the shared runtime.

**Phase 8C · Browser validation.** [Headless Chrome checks](docs/browser-validation.md)
exercise the compiled simulator in dedicated workers.

**Phase 9B · Mission Control.** [Explore the experiment](docs/mission-control.md)
on an interactive CesiumJS globe. Inspect predicted passes, step through real
worker events and replay the same workload under either policy. The frontend
is optional for native and headless work.

**Phase 10 · Interactive experiments.** [Compare ECF and EGD](docs/interactive-experiments.md)
on one workload, inspect placement forecasts and replay task events. Model a
satellite or link outage and measure the consequences at the ground station.

## Native setup

CI targets macOS ARM64 and Ubuntu x86-64. Linux ARM64 is a portability goal.
Presets use two build jobs to limit sustained CPU load on fanless laptops.
Development requires no Docker installation or background services.

Prerequisites are Git, a C++20 compiler and standard library, and
[uv](https://docs.astral.sh/uv/getting-started/installation/). Use a native ARM64 shell
on Apple Silicon. Initial setup needs network access for the pinned packages, Python if
missing, and checksum-verified nlohmann/json and Catch2 (tests only) source archives.

### macOS

Install Apple's Command Line Tools if absent, then open a new terminal.

```sh
xcode-select --install
```

### Ubuntu 24.04

```sh
sudo apt-get update
sudo apt-get install -y build-essential git curl ca-certificates libssl-dev
```

### Both platforms

If uv is missing, the following installs the version used by CI in your user account.

```sh
curl -LsSf https://astral.sh/uv/0.11.25/install.sh | sh
export PATH="$HOME/.local/bin:$PATH"
```

From the checkout root, create the isolated environment and activate it.

```sh
uv sync --locked
source .venv/bin/activate
```

[.python-version](.python-version) selects CPython 3.13.10. uv reads
[pyproject.toml](pyproject.toml) and [uv.lock](uv.lock) and supplies CMake, Ninja,
clang-format, Ruff, Pytest and the orbital dependencies. Reactivate the environment in
each new Bash or Zsh session. Re-run the sync after a lockfile change.

## Build and test

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
pytest -q
```

CTest covers the engine, experiments, CLI, worker processes and binary IPC.
Pytest checks orbital preprocessing and published reference vectors offline. Each
runner returns a failure if it collects no tests.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Each preset has its own `build/<preset>/` directory and `compile_commands.json`.
To repeat the build with a fresh directory, select an unused path.

```sh
cmake --preset debug -B build/clean
cmake --build build/clean --parallel 2
ctest --test-dir build/clean --output-on-failure --no-tests=error
```

## Native worker demonstration

After the Release build, run any of these independent commands. Each starts and
reaps both workers automatically. No orbital files or network services are required.

```sh
build/release/orbit-native demo --scenario local
build/release/orbit-native demo --scenario offload
build/release/orbit-native demo --scenario interruption --json
build/release/orbit-native demo --scenario worker-exit
```

The controller verifies every output byte of the worker's 4×4 block averaging.
`interruption` pauses real forwarding during a synthetic two-second outage.
`worker-exit` intentionally returns **3** after detecting an incomplete task.
For a timestamped record, append `--journal build/native-events.jsonl` with an unused path.
See [native execution](docs/native-worker-runtime.md) for measured timings and limits.

To build the deterministic simulator and its tests alone, configure with
`cmake --preset release -B build/sim -DORBIT_BUILD_NATIVE_RUNTIME=OFF`, then
`cmake --build build/sim --parallel 2` and `ctest --test-dir build/sim`.

## Native recovery

Run the following after the Release build. The controller terminates its own
SAT-B worker at a computation checkpoint and reassigns the task to SAT-C.
SAT-A retransmits all input bytes. The controller accepts at most one verified result.

```sh
build/release/orbit-native demo --scenario crash-recovery
build/release/orbit-native demo --scenario planned-outage --json
build/release/orbit-native demo --scenario worker-restart
build/release/orbit-native demo --scenario stale-result
build/release/orbit-native demo --scenario duplicate-result
build/release/orbit-native demo --scenario retry-exhaustion
```

The last command intentionally exits **4** after three failed attempts.
Use `--journal build/recovery-events.jsonl` with a new filename to inspect
the event order. See [fault tolerance](docs/fault-tolerance.md) for timing,
retry controls and the limits of single-controller recovery.

## Synthetic scheduling CLI

```sh
build/debug/orbit --help
build/debug/orbit --version
build/debug/orbit compare --scenario scenarios/nominal.json
build/debug/orbit compare --scenario scenarios/input-interruption.json
build/debug/orbit compare --scenario scenarios/downlink-failure.json
build/debug/orbit simulate --scenario scenarios/input-interruption.json --policy egd \
  --json --journal build/interruption.jsonl
```

Use `simulate` for one policy (`ecf` or `egd`) and `compare` for independent runs of both.
Both accept `--json`. Only `simulate` accepts `--journal FILE`, which replaces the output file.
A completed run returns 0 even when no result arrives. Scenario or I/O failures return 1
and usage errors return 2. Diagnostics go to standard error.

## Orbital preprocessing

From a clean checkout, run the [native setup](#native-setup) through environment
activation. Python preprocessing needs no C++ build. The following commands create
the frozen dataset and both 24-hour traces using the tracked demo configuration.
Choose a UTC start near the printed epochs. Save it for offline repeats.

```sh
python -m orbital fetch --catalog-id 20580 --catalog-id 25544 --catalog-id 41335 \
  --catalog-id 42063 --catalog-id 42969 --catalog-id 43437 --catalog-id 60989 \
  --catalog-id 62261 --output data/selection.json
start=$(date -u +%Y-%m-%dT%H:%M:%SZ)
python -m orbital inspect --dataset data/selection.json
python -m orbital contacts --dataset data/selection.json --config configs/orbital-demo.json \
  --start "$start" --output traces/selection.json
python -m orbital validate traces/selection.json
python -m orbital contacts --dataset data/selection.json --config configs/orbital-demo.json \
  --start "$start" --step-s 7 --output traces/fine7.json
python -m orbital convergence traces/selection.json traces/fine7.json
```

Only `fetch` uses the network. The current query returns evolving elements.
For an offline repeat, omit `fetch` and set `start` to the first trace's `start_utc`.
Public elements feed SGP4 predictions. The Istanbul site, clearance and range limit are
synthetic. Geometric visibility alone cannot establish actual radio or optical links.
See [orbital mechanics](docs/orbital-mechanics.md) for the measured 24-hour example,
offline inputs, accuracy limits and convergence checks.

## Trace-driven scheduling

Run the Release build and orbital preprocessing above. From the repository root
use the same frozen files for all comparisons. No Python process runs during simulation.

```sh
exe=build/release/orbit
$exe trace inspect --trace traces/selection.json --dataset data/selection.json
$exe workload generate --config experiments/baseline.json --trace traces/selection.json \
  --seed 42 --output workloads/baseline.json
$exe benchmark --config experiments/baseline.json --trace traces/selection.json \
  --dataset data/selection.json --seed 42 --json
$exe experiment --config experiments/baseline.json --trace traces/selection.json \
  --seed 42 --policy egd --journal runs/egd.jsonl
```

A benchmark generates the tasks once and gives both policies the same workload.
The reported workload SHA-256 matches the export for the same seed and inputs. Omit `--json` for a summary. Only `experiment` writes an optional
orbital journal. Generated files replace their named outputs. The CLI uses CommonCrypto
on macOS and OpenSSL on Linux for checksums.

For a small offline check with no downloads after building, run
`build/release/orbit benchmark --config tests/fixtures/config.json`.
See [orbital scheduling](docs/orbital-scheduling.md) for all variants, exact replay
requirements and the limitations of the synthetic communication model.

## WebAssembly verification

Use the [activated native setup](#native-setup) and Node.js 22.21.1. The first
build installs only the pinned Emscripten 7.0.5 compiler under `build/emsdk`.
Allow about 2 GiB free for the download and build. Subsequent builds use
`bash scripts/build-wasm.sh` without the install flag.

```sh
cmake --preset release
cmake --build --preset release --target orbit orbit-reference
bash scripts/build-wasm.sh --install-sdk
node scripts/wasm-smoke.mjs
node scripts/wasm-parity.mjs
node --test --test-timeout=10000 tests/runtime.test.mjs
node scripts/runtime-parity.mjs
```

The offline checks load `build/wasm/orbit.mjs` and its sibling `orbit.wasm`.
Add `--frozen` to both parity commands only with the original local 24-hour trace.
See [WebAssembly](docs/webassembly.md) for the input contract and timings.
With Chrome installed, run `node scripts/browser-smoke.mjs` for offline browser
validation. The [frozen checks](docs/browser-validation.md#reproduce) use local data.

## Public experiment

The public build uses [eight original synthetic element sets](experiments/public-elements.json).
Skyfield propagates these with SGP4 for 24 hours from 21 December 2026 at
16:00 UTC. Visibility accounts for Earth rotation, Earth obstruction,
range and the station's elevation mask. The model uses synthetic workloads,
processors and communication rates.

| Scenario · 1,000 tasks, seed 42 | ECF delivered / on time | EGD delivered / on time |
| --- | ---: | ---: |
| Public synthetic orbits | 850 / 530 | 931 / 849 |
| [Local research day](docs/orbital-scheduling.md) | 972 / 480 | 997 / 611 |

On the public day EGD used 13.07 times the crosslink bytes. ECF delivered
earlier on 210 shared deliveries. Under the 30-minute deadline preset ECF
made 10 more deadlines. These observations depend on the scenario.

After [native setup](#native-setup) and [building WASM](#webassembly-verification),
run from the repository root with the locked Python environment activated.

```sh
python -m orbital freeze --input experiments/public-elements.json --source orbit-synthetic --output build/public-gp.json
python -m orbital contacts --dataset build/public-gp.json --start 2026-12-21T16:00:00Z --output build/public-trace.json
python -m orbital display --dataset build/public-gp.json --trace build/public-trace.json --output build/public-display
npm ci --prefix apps/mission --ignore-scripts
npm run build:public --prefix apps/mission
cmake --build --preset release --target orbit orbit-reference
node --experimental-strip-types scripts/public-parity.mjs
npm run preview --prefix apps/mission -- --mode public-demo --port 4173
```

Open [the preview](http://127.0.0.1:4173/). The public output is
`build/mission-dist/`. The [release notes](docs/mission-control.md#public-release)
cover provenance and packaging. The local research export and two-spacecraft
CI fixture use separate inputs.

## Mission Control

After building WASM, prepare the local display data from the original frozen pair.
For a fresh checkout without those inputs use the [synthetic fixture](docs/mission-control.md#offline-fixture)
instead. From the repository root with the Python environment activated, run

```sh
python -m orbital display --dataset data/demo.json --trace traces/demo-24h.json --output build/display
npm ci --prefix apps/mission --ignore-scripts
npm run dev --prefix apps/mission
```

Open [Mission Control](http://127.0.0.1:5173/). Choose **Run demo** for a guided
task replay when the trace contains a suitable example. **Experiment** sets up a
new run. **Compare** measures both policies over the full day without moving
the paused simulation. Use `npm run build --prefix apps/mission`
for a local production build. The [guide](docs/mission-control.md) covers controls,
source attribution, browser checks and redistribution limits. Keep the prepared
data and static build local.

## Quality checks

```sh
clang-format --dry-run --Werror apps/orbit/*.cpp apps/orbit/*.hpp apps/wasm/*.cpp apps/wasm/*.hpp \
  core/include/orbit/*.hpp core/include/orbit/sim/*.hpp \
  core/src/*.hpp core/src/*.cpp native/*.hpp native/*.cpp tests/*.cpp
ruff format --check orbital
ruff check orbital
```

For optional static analysis, use a separate build directory. This invocation analyzes
the CLI, simulation and native runtime without building the test framework.

```sh
uv sync --locked --group analysis
cmake --preset debug -B build/analysis -DORBIT_CLANG_TIDY=ON -DBUILD_TESTING=OFF
cmake --build build/analysis --parallel 2
```

### Sanitizers

Apple Clang 17's AddressSanitizer runtime can hang before `main` on recent macOS versions
([LLVM issue 200447](https://github.com/llvm/llvm-project/issues/200447)).
Use the UndefinedBehaviorSanitizer preset on affected machines.

```sh
cmake --preset ubsan
cmake --build --preset ubsan
ctest --preset ubsan
```

Ubuntu CI uses both AddressSanitizer and UndefinedBehaviorSanitizer. On toolchains
with a working ASan runtime the equivalent local commands are

```sh
cmake --preset sanitize
cmake --build --preset sanitize
ctest --preset sanitize
```

## Roadmap

- **0–1** — Architecture decisions, native build and test foundation.
- **2–3** — Deterministic discrete events and an analytical scheduling comparison.
- **4–5** — Offline orbital preprocessing and trace-driven experiments.
- **6–7** — Local workers and recovery.
- **8A–8B** — Portable WebAssembly and interactive worker execution.
- **8C** — Browser validation in headless Chrome.
- **9A–9B** — Mission Control design and interactive application.
- **10** — Interactive experiments, scheduling comparison, task inspection and simulated fault injection.
- **11** — Production readiness and Vercel deployment.
- **12** — Advanced engineering research.
- **13** — Technical publication and open-source release.

See the [architecture and phase gates](docs/architecture.md) for approved design
decisions and the [CI workflow](.github/workflows/ci.yml) for automated checks.
The source licensing decision is pending.
