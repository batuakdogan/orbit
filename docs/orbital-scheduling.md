# Scheduling on orbital traces

How does anticipating downlinks change on-time ground delivery? Each comparison
uses one frozen geometric prediction, one generated workload and two fresh
sessions. Public GP data supplies orbital elements only. All compute resources,
radio capabilities, workloads and the ground site are synthetic. Outcomes describe
a simulation. They provide no evidence of operating links or spacecraft performance.

## Replay

Use the [Release build and preprocessing](build.md#trace-driven-scheduling).
For the measured run the local files were `traces/demo-24h.json` and `data/demo.json`.
Substitute the two `selection.json` paths from the build guide for newly acquired data.
A fresh query or changed UTC origin changes the experiment.

```sh
exe=build/release/orbit
trace=traces/demo-24h.json
dataset=data/demo.json
$exe trace inspect --trace "$trace" --dataset "$dataset" --json
compare_orbit() {
  "$exe" benchmark --trace "$trace" --dataset "$dataset" --config experiments/baseline.json --json "$@"
}
compare_orbit --count 100
compare_orbit
$exe benchmark --trace "$trace" --dataset "$dataset" --config experiments/heterogeneous.json --json
for rate in 10000000 100000000 1000000000; do compare_orbit --pair-bps "$rate"; done
for seed in 7 42 123 2026 65537; do compare_orbit --seed "$seed"; done
compare_orbit --advance-us 3600000000
compare_orbit --event-budget 37
```

`orbit.report.v1` records software version, raw configuration and trace SHA-256,
effective parameters including overrides, and SHA-256 of the compact exported
workload including its final LF. `--dataset` verifies the canonical Phase 4 GP
payload, digest and ordered IDs. Otherwise `dataset_verified` is false. Integrity
does not establish authenticity or revalidate propagation. Compare all fields
except `performance` for replay. The `trace` configuration path resolves from
the working directory and `--trace` overrides it.

## Model and implementation

[In-memory APIs](../core/include/orbit/orbital.hpp) parse `orbit.contacts.v1`
and `orbit.experiment.v1`. `prepare` generates a scenario before scheduling.
[Session](../core/include/orbit/experiment.hpp) exposes `now`, `advance`,
`process`, `inspect`, `finished` and `finish`. Construct a fresh session to
restart. Inspection copies submitted task states, predictions, CPU queues, visible
windows, disrupted links and active transfers. `metrics` also works mid-run.
The engine clock is the last dispatched tick, which may precede an idle cutoff.

- Import checks the [Phase 4 contract](orbital-mechanics.md#search-and-trace-contract)
  including frame, units, station, UTC origin, sample times and light delay.
  Numeric IDs remain unchanged. Each unordered pair gets one half-duplex FIFO
  channel shared in both directions. Each satellite has a separate downlink FIFO
  to the named station. One object occupies a channel through arrival. Different
  links may overlap even at a common endpoint. There is no station-wide receiver cap.
- The immutable index groups ordered windows by link. For L links, W total windows
  and S total samples, construction costs O(W log(L+1) + S) time and O(W + S)
  space. A current/next lookup takes O(log(L+1) + log(w+1)) for w windows on the
  link. Finding a fit also examines k candidate windows with O(log(s+1)) range
  lookup per window for at most s samples each. Neighbor queries scan L keys
  and search incident lists. FIFO projection revisits committed jobs at each
  decision, potentially quadratic in task count under sustained backlog.
- At transfer start, interpolate the bracketing samples linearly and round up to
  meters. Add separately rounded serialization and light time as in the
  [synthetic model](scheduling-experiment.md#inputs-and-resources). Never add
  sample delay again. Closing samples only support interpolation. Arrival may
  equal close. A whole transfer fits one window, even across grid ticks. The
  importer bounds approach to 299 m/µs so waiting within a window cannot yield
  earlier arrival. The 20 s example had midpoint discrepancies up to 94.47 km
  for pairs and 5.98 km for downlinks. Geometry during transmission is frozen.
- The planning limit is the observation horizon within the trace. Each executor
  reserves one nonpreemptive CPU in assignment order, even before remote input
  arrives. A slow input can block ready work. Inputs enter the pair FIFO at
  assignment. Outputs enter the downlink FIFO at compute completion. Projections
  include committed queues and visible interruptions. There is no separate
  calendar of booked windows. Later submissions cannot overtake committed work.
  Future arrivals and outages are hidden. Injected outages can invalidate
  predictions and trigger up to two full retries per leg. The orbital runs
  inject none.
- Both policies consider local input plus every one-hop input that can arrive
  by the horizon. ECF minimizes compute finish then numeric ID. EGD first
  minimizes direct delivery to the required station, missing last, then uses
  ECF order. If none can deliver, the ECF ordering still assigns work.

## Synthetic inputs and metrics

[Baseline](../experiments/baseline.json) uses 100 work units/s per satellite.
[Heterogeneous](../experiments/heterogeneous.json) alternates 50 and 150 by
ascending ID to preserve total capacity across eight nodes. Rates are 100 Mbit/s
per pair and 20 Mbit/s per downlink. Seed 42 is the default. Uniform submission
ticks cover [0, 18 h), with four-hour deadlines and observation through 24 h.
The cutoff plus deadline must fit. The generator accepts 1–10,000 tasks.

Six `mt19937_64` streams use seed offsets 0–5 modulo 2⁶⁴ for time, source,
profile, input, output and work. Rejection before modulo gives uniform integers.
Sources are all IDs or an explicit list. Equally probable profiles contrast
large inputs, light aggregation and expensive computation. Sizes are decimal
bytes and bounds inclusive. Stable sorting preserves generation order at ties.

| Profile | Input bytes | Output bytes | Work units |
|---|---:|---:|---:|
| Image | 8–32 million | 128,000–1,000,000 | 1,000–5,000 |
| Telemetry | 4,000–64,000 | 128–1,024 | 50–250 |
| Analysis | 1–4 million | 16,000–128,000 | 10,000–30,000 |

Deadline success is the fraction of submitted tasks accepted on time. Offload rate divides
remote assignments by submissions. A miss never cancels work. At observation end, waiting,
computing, transferring and failed tasks without acceptance all remain undelivered.
State counts preserve this distinction. Latency uses delivered tasks only, including
late arrivals. Empty distributions are null, medians average the central pair and
P95/P99 use nearest rank. Paired deltas are EGD minus ECF for common deliveries.

Local and remote counts use compute starts. CPU waiting runs from input readiness
to start. Utilization divides busy time clipped to observation by elapsed time.
Byte totals include serialized whole bytes on incomplete or interrupted attempts.
Waste counts interrupted bytes. Retries count restarted attempts. Event totals
include observation. Native elapsed seconds cover session construction and execution,
excluding parsing, generation and metric reduction. Throughput divides submissions
by those seconds.

## Observations

Snapshot `gp-f5e5a9a82d544809`, starting 2026-12-21 16:00 UTC, had 32 Istanbul
windows and 135 pair windows across eight satellites. Exact replay requires the
untracked frozen inputs. The trace SHA-256 was
`51f6bc44a2b9d415e3a45ea048e1d95759c6e8801b5c9ab7c681ce244d4fab0e`.

| Variant | Policy | Delivered | On time | Mean (s) | P95 (s) | Offloaded |
|---|---|---:|---:|---:|---:|---:|
| 100 | ECF | 98 | 51% | 17,606 | 50,454 | 0% |
| 100 | EGD | 99 | 71% | 9,930 | 26,747 | 48% |
| 1,000 | ECF | 972 | 48.0% | 17,879 | 45,349 | 1.8% |
| 1,000 | EGD | 997 | 61.1% | 12,511 | 30,549 | 47.8% |
| Heterogeneous 1,000 | ECF | 967 | 48.0% | 17,590 | 43,370 | 9.9% |
| Heterogeneous 1,000 | EGD | 997 | 58.9% | 12,937 | 30,549 | 48.9% |

Both policies computed all 1,000 standard tasks. They delivered 972 in common.
EGD alone delivered 25, ECF alone delivered none and neither delivered three.
All undelivered tasks were waiting for downlink. On the common set, mean latency
was 17,878.72 s for ECF and 12,728.19 s for EGD. The matched reduction was
5,150.53 s. Including EGD's 25 additional deliveries reduces its mean to
12,510.94 s, so subtracting the table means overstates the matched reduction.
EGD arrived earlier on 534, later on 306 and simultaneously on 132.
It gained 183 deadline hits and lost 52. For example,
task T908 ran locally under ECF. Under EGD earlier assignments blocked that CPU
while waiting for inputs. The selected remote path missed its deadline.

All 18 ECF offloads finished computation sooner than waiting for the local CPU.
All 478 EGD offloads predicted earlier delivery than local execution under EGD's
own committed queues, including 408 with later compute finishes. Mean CPU wait
rose from 18.49 to 3,791.28 s. Summing the input sizes of remotely placed tasks
gives 119,713,250 versus 3,557,957,997 bytes of pair traffic (29.72×). Image
tasks alone accounted for 108,546,405 bytes across five ECF offloads and
3,161,855,713 bytes across 163 EGD offloads. There were no interruptions,
retries or wasted bytes.

| Seed | ECF on time | EGD on time | Difference (percentage points) |
|---:|---:|---:|---:|
| 7 | 47.4% | 59.2% | +11.8 |
| 42 | 48.0% | 61.1% | +13.1 |
| 123 | 49.2% | 63.6% | +14.4 |
| 2026 | 48.3% | 62.2% | +13.9 |
| 65537 | 49.0% | 61.8% | +12.8 |

Mean success was 48.38% and 61.58%, respectively. The paired difference averaged
13.20 points with sample standard deviation 1.01 points. With identical seed-42
tasks, raising pair rates from 10 to 100 to 1,000 Mbit/s yielded 481/480/480 ECF
and 609/611/610 EGD hits. At 1,000 versus 100 Mbit/s EGD changed two placements.
T949 moved to a later downlink and missed. Hourly advances, 37-event batches and
direct execution produced identical scientific reports. With the same elements and
origin, the 7 s grid preserved both baseline deadline and offload counts.
These descriptive results
depend on one day, one station, eight objects, synthetic capacity, assignment FIFO,
one-hop routing and a finite horizon. The five seeds vary workload only.
