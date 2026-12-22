<h1 align="center"><img src="apps/mission/public/orbit.svg" width="34" alt=""> ORBIT</h1>

<p align="center">A simulator for studying how satellites share computing work when they can only reach Earth intermittently.</p>

<p align="center">
  <a href="https://orbit-mission-control-taupe.vercel.app/"><strong>Open Mission Control ↗</strong></a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#documentation">Documentation</a>
</p>

<p align="center">
  <a href="https://github.com/batuakdogan/orbit/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/batuakdogan/orbit/actions/workflows/ci.yml/badge.svg?branch=main"></a>
</p>

[![Mission Control tracks ORBIT-03, seeks to a crosslink and compares scheduling policies](docs/assets/mission.gif)](https://orbit-mission-control-taupe.vercel.app/)

## When does the answer reach Earth?

A satellite finishes processing an image just after it passes over Istanbul.
The result sits onboard until the next pass. A nearby satellite has a slower
processor but will pass over the station sooner. Is it worth sending the image
across a satellite-to-satellite link?

ORBIT makes that decision at task submission. **Earliest Compute Finish (ECF)**
chooses the executor predicted to finish processing first. **Earliest Ground
Delivery (EGD)** also considers when the executor can downlink the result.
Both pay for transferring inputs. A task meets its deadline only if the
required ground station accepts the result in time.

## One day over Istanbul

The [public experiment](docs/build.md#public-experiment) follows eight fictional
spacecraft for 24 hours, starting at 16:00 UTC on 21 December 2026. Both policies
receive the same 1,000 tasks, generated with seed 42. There are 35 ground
contact windows and 231 opportunities for pairs of spacecraft to communicate.

| Policy | Delivered | On time | Mean latency | Crosslink traffic |
| :--- | ---: | ---: | ---: | ---: |
| ECF | 850 | 530 | 12,393 s | 339.26 MB |
| EGD | 931 | 849 | 6,453 s | 4,434.07 MB |

EGD met **319 more deadlines** and sent **13.07 times as many bytes** between
spacecraft. It moved 574 tasks off their originating satellite, compared with
41 for ECF. Each mean covers that policy’s delivered tasks, measured from
submission to acceptance. The two averages therefore describe different sets
of tasks. Traffic uses decimal megabytes.

ECF delivered first on 210 tasks that both policies delivered. Try **Short
deadlines** in the experiment builder. With just 30 minutes per task, ECF
met ten more deadlines than EGD.

**Separate research run.** On the [frozen CelesTrak geometry](docs/orbital-scheduling.md),
ECF delivered 972 tasks, 480 on time. EGD delivered 997, 611 on time.
Redistribution rights for that snapshot and its derived geometry remain
unresolved. The hosted demo uses [original synthetic elements](experiments/public-elements.json)
and can be reproduced offline once dependencies are installed.

### Follow task T921

Choose **Run demo** to replay this decision. ORBIT-08 submits T921 at
01:32:06.686 elapsed. ECF keeps it onboard. EGD waits for a crosslink,
sends the input to ORBIT-06 and queues it there. ORBIT-06 finishes later
but has an earlier pass over Istanbul.

| Elapsed from simulation start | ECF · ORBIT-08 | EGD · ORBIT-06 |
| --- | ---: | ---: |
| Computation complete | 01:32:36.146 | 01:44:10.552 |
| Ground acceptance | 07:11:06.545 | 06:07:39.689 |

EGD delivered **1 h 03 min 26.856 s earlier**. Both missed the four-hour
deadline. [Inspect the recorded decision](docs/assets/inspector.png) or
[compare all tasks](docs/assets/comparison.png).

## How it works

```mermaid
flowchart TD
    A["Python · orbital elements"] --> B["SGP4 · Earth-fixed positions"]
    B --> C["Ground and crosslink windows"]
    C --> D["C++20 event engine · ECF and EGD"]
    E["Workload and resource model"] --> D
    D -->|Native build| F["CLI · results and journals"]
    D -->|Emscripten| G["WebAssembly in a Web Worker"]
    G <-->|Commands and snapshots| H["React and CesiumJS"]
    B -->|Position samples| H
    I["Native controller and broker"] <-->|Unix sockets| J["Worker processes"]
```

Python computes visibility before playback. The simulator advances a logical
clock through submissions, transfers, computation and ground acceptance.
The browser worker owns the WebAssembly session. Cesium interpolates position
samples at the selected simulation time. Seeking or changing playback speed
does not change the scheduling inputs.

### What happens when a worker crashes?

A separate native experiment runs independent processes on one host. A broker
gates payloads over Unix-domain sockets according to scripted contact windows.
The controller monitors heartbeats and process exits. When an executor fails,
it can reassign work within a bounded retry budget. Each assignment identifies
the attempt and worker incarnation so a restarted process cannot claim an old
result.

In [five crash-recovery runs](docs/fault-tolerance.md#measurements) on an Apple M2,
median submission-to-acceptance time was **682.407 ms**, including a second
transfer of the 1 MiB input. Work may execute more than once. The surviving
controller rejects stale and duplicate results and accepts at most one result
per task during its lifetime.

## Quick start

### 1. Explore in the browser

[Launch Mission Control](https://orbit-mission-control-taupe.vercel.app/) in a
WebGL 2 browser. Select **Compare** to run both policies for the whole day
without moving the playback cursor. Open **Tasks** to trace a single result
or export the run as JSON or CSV.

### 2. Run the native simulator

Use macOS or Ubuntu with Git, a C++20 compiler and uv. On Ubuntu install
`libssl-dev` too. The [setup guide](docs/build.md#native-setup) covers
prerequisites. The locked environment provides Python, CMake and Ninja.

```sh
git clone https://github.com/batuakdogan/orbit.git
cd orbit
uv sync --locked
source .venv/bin/activate
cmake --preset release -DBUILD_TESTING=OFF
cmake --build --preset release --target orbit orbit-native
build/release/orbit compare --scenario scenarios/nominal.json
build/release/orbit-native demo --scenario crash-recovery --json
```

The small nominal scenario delivers the result seven seconds earlier with EGD.
It needs no orbital files. For the full test suite use the [test presets](docs/build.md#build-and-test).

### 3. Run Mission Control locally

Start in the checkout root with the uv environment active, Node.js 22.21.1
and npm. You can skip the native build. On first use the script installs
the pinned Emscripten SDK under `build/`. Omit `--install-sdk` on subsequent builds.

```sh
bash scripts/build-wasm.sh --install-sdk
python -m orbital freeze --input experiments/public-elements.json --source orbit-synthetic --output build/public-gp.json
python -m orbital contacts --dataset build/public-gp.json --start 2026-12-21T16:00:00Z --output build/public-trace.json
python -m orbital display --dataset build/public-gp.json --trace build/public-trace.json --output build/public-display
npm ci --prefix apps/mission --ignore-scripts
npm run build:public --prefix apps/mission
npm run preview --prefix apps/mission -- --mode public-demo --port 4173
```

Open `http://127.0.0.1:4173/`. The [parity check](scripts/public-parity.mjs)
compares individual tasks, metrics and event journals against native execution.

## Documentation

| Topic | Guides |
| --- | --- |
| Design | [Architecture](docs/architecture.md) · [Deterministic engine](docs/simulation-engine.md) |
| Geometry | [Orbital mechanics and visibility](docs/orbital-mechanics.md) |
| Scheduling | [Worked scenarios](docs/scheduling-experiment.md) · [Research results](docs/orbital-scheduling.md) |
| Processes | [Native runtime](docs/native-worker-runtime.md) · [Recovery](docs/fault-tolerance.md) |
| Browser | [WebAssembly](docs/webassembly.md) · [Worker API](docs/interactive-runtime.md) · [Validation](docs/browser-validation.md) |
| Experiments | [Mission Control](docs/mission-control.md) · [Replay and faults](docs/interactive-experiments.md) |
| Reproduction | [Build and test](docs/build.md) · [Release notes](docs/release-notes.md) |

## Scope and credits

Geometric visibility gives a communication opportunity. Synthetic rates, CPU
queues and workload profiles simplify actual spacecraft operations. Browser
faults are simulated events. Native recovery assumes a surviving controller
and a single host. Neither experiment establishes flight performance.

The research pipeline uses CelesTrak elements, Skyfield and Python SGP4.
Mission Control uses React, CesiumJS, IBM Plex, NASA Blue Marble and Black
Marble imagery, and an adapted Solar System Scope cloud texture (CC BY 4.0).
[Credits and notices](docs/mission-control.md#imagery-and-redistribution)
also apply to the captures above. ORBIT has no source-code license yet.

Try a different workload in [Mission Control](https://orbit-mission-control-taupe.vercel.app/).
If you find a discrepancy, [report it](https://github.com/batuakdogan/orbit/issues)
with the configuration and task ID.
