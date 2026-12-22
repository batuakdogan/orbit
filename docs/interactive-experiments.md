# Interactive experiments and simulated failures

Open [Mission Control](https://orbit-mission-control-taupe.vercel.app/) or use the [local setup](mission-control.md#local-setup). **Run demo**
explains why a later computation can deliver earlier. **Experiment** sets
inputs. **Compare** runs both policies. **Tasks** opens the event and decision
inspectors. **Faults** changes the simulated environment. **Method** summarizes
the assumptions. Opening the workspace pauses ordinary playback.

## Public example

[Open the full globe view](assets/desktop.png). Choose **Compare** to run both
policies against the public baseline. The latency curves include tasks delivered
by both policies. The bars count outcomes across all submissions.

![Paired baseline and deadline outcomes](assets/comparison.png)

In **Tasks**, choose the completed EGD run and search for T921. The predicted
finish and ground times in the decision record describe what the scheduler
could see at submission. Follow the task to compare these with actual events.

![T921 lifecycle and recorded placement decision](assets/inspector.png)

## Inputs and isolation

The builder uses the [C++ generator](../core/src/workload.cpp) and the loaded
24-hour trace. Apply replaces the run at zero and clears injected faults.
Reset form restores baseline settings. Transport reset rewinds the applied
scenario, including its faults. A policy change preserves those inputs.

| Input | Browser choices |
| --- | --- |
| Policy | Earliest Compute Finish (ECF) or Earliest Ground Delivery (EGD) |
| Workload | 1–1,000 tasks, unsigned 32-bit seed, all profiles or image, telemetry or analysis |
| Submission and deadline | Start inclusive, cutoff exclusive, in minutes from epoch. Deadline 1–1,439 minutes from submission. Cutoff plus deadline must fit the day |
| Communication | Separate crosslink and ground rates, 0.01–1,000 Mbit/s |
| CPU | Uniform 50, 100 or 200 work units/s, or repeating 50, 100, 200, 400 in catalog order |

Presets use the [baseline](../experiments/baseline.json), 100 tasks for light
load, analysis tasks for heavy load, 1 and 0.5 Mbit/s for limited links, mixed
processors or a 30-minute deadline. The UI caps task count at the largest
workload validated here. Rates and workloads are synthetic. Propagated geometry
establishes opportunities only. See [contact assumptions](orbital-mechanics.md).

A disposable worker loads the trace and generates one workload. C++ copies
the scenario into two fresh sessions with identical tasks, resources, absolute
faults and horizon. Only the policy changes. A faulted comparison also runs
the same pair without faults for reference metrics. Neither policy sees later
submissions, future outages or scheduled restorations. Both can use predicted
contacts. The live worker stays paused and keeps its own queues.

## Measurements, inspection and replay

- Ground acceptance at or before the deadline counts as on time. Deadline
  success and offloading divide by all submissions. Offloading uses the final
  assignment. Late deliveries still count toward delivery. CPU busy time
  includes interrupted work. Traffic counts serialized bytes, including waste.
- Latency measures submission through acceptance among each policy's deliveries.
  P95 and P99 use nearest ranks. The empirical cumulative chart uses only tasks
  delivered by both and plots EGD minus ECF. Negative means earlier under EGD.
  Differences of rates are percentage points. Relative changes use ECF as the
  denominator. Missing samples and undefined ratios appear as dashes.
- Observed tasks stop at the live cursor. Completed tabs use a separate full
  run. Search and filters operate on that population, with 30 rows per page.
  Select a task to see attempts, completed intervals, timestamps and outcomes.
  The event feed retains 16,384 entries. A separate optional C++ audit records
  each committed decision, up to three placements per task and 20 candidates
  per placement on imported traces. It captures the actual FIFO projections
  at selection time. ECF ranks compute finish. Its ground columns are diagnostic.
  EGD prioritizes feasible ground acceptance, then compute finish. Numeric ID
  resolves ties. Forecasts can differ from outcomes as later tasks arrive.
- **Follow task** replays a private worker at recorded event ticks. Each
  frame includes all events at that tick. The existing viewer and ephemeris
  are reused. Relevant contacts and event ticks appear on the timeline.
  A transfer shown at its start stays paused there. Jumps skip logical time
  without stretching transfer duration. Exit restores the paused live cursor.
- The optional eight-step demo uses the nominal baseline, regardless of edits.
  It advances every ten seconds after each frame is ready, reaching the summary
  in about 70 seconds. Reduced motion starts paused. It prefers T921 if both
  policies delivered, ECF ran locally, and EGD ran remotely, finished computing
  later and delivered earlier. Otherwise it takes the first qualifying task in
  workload order or explains that none qualifies. The separate EGD outage
  replay interrupts that executor one second into computation or halfway
  through shorter work, whichever comes first. This task-triggered illustration
  stays separate from paired results.

## Failure and recovery model

Each definition has a one-based ID in array order, `kind`, `from`, `to`,
`start_us`, nullable `end_us` and `rate` in bit/s (zero except for a cap).
Node faults use the station as the second endpoint. Crosslinks are shared in
both directions. A scenario permits 16 changes. For one kind and target, order
intervals chronologically and leave a tick between them. Injection defaults
to the next logical microsecond or accepts a later absolute tick. Durations are
30, 300, 900 or 3,600 seconds, clipped to the horizon, or until restored.
Restore ends an active change at the next tick. Clear & reset removes all.
The worker replays from zero with these definitions. Compare applies the
same ticks to both policies even if they use different executors.

The [portable engine](../core/src/experiment.cpp) processes completions before
disruptions at the same tick. Recovery and dispatch then see updated resources.

| Modeled change | Consequence |
| --- | --- |
| Satellite offline | Block incident links and CPU, invalidate unfinished assignments on that CPU, preserve source originals and completed outputs. Outputs wait for the executor's radio. A disconnected sole source blocks fresh placement |
| CPU unavailable | Cancel running computation. Keep queued inputs and communication reservations. Hold new starts and exclude that processor from new decisions |
| Link interrupted | Cancel its active arrival, charge bytes serialized so far and discard partial data. Retry the complete leg when the FIFO head fits an available contact |
| Bandwidth reduced | Interrupt an active transmission with the same accounting. New starts use the lower rate. Restoration affects future starts. A transmission already in flight retains its admitted rate |

An invalidated assignment returns to the same policy. A replacement must obtain
input from the original source, using a real contact for a remote placement.
No eligible executor means waiting for recovery. There are at most three
assignments per task and three starts per transfer leg per assignment.
Exhaustion fails the task. The controller cancels old callbacks before releasing
ownership. Only one current downlink can accept a result. Inaccessible data
can stay undelivered through the horizon. No permanent storage loss, speculative
replicas or controller failure is modeled.

Fault comparisons report changes from the same policy's nominal run, including
undelivered, failed, on-time and mean latency differences. Recovery to ground
runs from the first interruption or invalidation through acceptance for those
that recover. Repeated payload bytes include resends after reassignment.
The portable model has immediate centralized detection. It does not kill
processes or model the heartbeats and restart delays of [native recovery](fault-tolerance.md).

## Exports

Save the configuration JSON alongside either CSV. The `orbit.study.v1` JSON
includes the dataset ID, trace SHA-256, epoch, configuration, policies, units,
faults and canonical C++ workload SHA-256. Result JSON adds the studies and
paired metrics. Worker timing is excluded. CSV tables join on workload digest,
with quoted fields and spreadsheet formula protection. Faults also exports a
standalone scenario with the current policy. Supply its configuration and faults
as JSON text to [the worker](interactive-runtime.md#experiment-queries) with the
matching local trace. Exports contain no GP elements or ephemeris. Keep the
original frozen inputs and generated deployment bundle local.

## Frozen observations

The eight-satellite day `gp-f5e5a9a82d544809` starts at 2026-12-21 16:00 UTC.
All rows used seed 42 and the same 1,000 tasks. Workload SHA-256 was
`0e86ce0dc7987d876b6a84274fe634cdbe38a20cd07f878bd7ba2cc84e0458cc`.

| Run | ECF delivered / on time | EGD delivered / on time | EGD crosslink B |
| --- | ---: | ---: | ---: |
| Baseline | 972 / 480 | 997 / 611 | 3,557,957,997 |
| Limited bandwidth | 937 / 474 | 978 / 503 | 2,586,907,478 |
| Mixed hardware | 971 / 480 | 997 / 661 | 3,654,286,974 |
| 30 s crosslink outage | 972 / 480 | 997 / 611 | 3,564,207,997 |
| 300 s executor outage | 972 / 480 | 997 / 606 | 3,581,788,118 |
| Source and executor offline through horizon | 743 / 391 | 775 / 481 | 2,331,244,464 |

ECF used 119,713,250 crosslink bytes at baseline. EGD gained 13.1 percentage
points on time with 29.72 times the crosslink traffic. Of 972 shared deliveries,
EGD was earlier for 534, later for 306 and equal for 132. Only EGD delivered
25 additional tasks. Neither policy delivered the remaining three. This single day
cannot establish a general policy ranking.

T921 originated at 62261 at +5,526.685569 s with a +19,926.685569 s deadline.
ECF computed locally by +5,556.145569 s and delivered at +44,235.102244 s.
EGD sent 21,840,060 B to 41335 from +7,855.739134 to +7,857.494679 s,
finished computing at +7,886.954679 s and downlinked from +13,099.221801
to +13,099.612724 s.

The controlled ticks were chosen from this example and held fixed for both
policies. Interrupting 62261–41335 at +7,856.239134 s discarded 6,250,000 B.
T921 resent its entire input and made the same pass. Taking 41335 offline
at +7,858.494679 s led to seven EGD reassignments. T921 moved to 25544 and
was accepted once at +31,849.151548 s, late. Losing both 62261 and 41335 at
that tick without restoration left T921 undelivered.

## Verification

After the [native and WASM builds](development-handoff.md#reproduction-from-the-repository-root)
run the offline checks from the repository root.

```sh
node --experimental-strip-types --test tests/runtime.test.mjs tests/research.test.mjs
node scripts/runtime-parity.mjs
```

For the original frozen pair follow the [preview instructions](mission-control.md#local-production-verification)
and run these checks separately with installed Chrome.

```sh
node scripts/experiment-checks.mjs
node scripts/experiment-browser.mjs
node scripts/mission-smoke.mjs
node scripts/mission-profile.mjs
```

The frozen script checks native and worker reports and journal bytes for the
controlled outages. Browser automation checks exports, replay isolation, both
policies, failure consequences, restoration, responsive layout, worker cleanup
and recreation. Screenshots stay in ignored `build/experiment-shots/`.

In one local Apple M2 run of the production preview, Chrome 159 at
1440 × 900 and DPR 1 measured 58.6 draws/s rotating, 39.5 zooming, 30
tracking and 17.3 during stationary 100× playback, with zero paused draws.
The page and observed worker resources transferred 5,770,066 bytes.
The 1,000-task nominal comparison took 210 ms in the worker and 327 ms
from the automated button action through detection of the visible result
(including polling). These timings depend on host load and browser.
The worker measurement includes the runs, report decoding and workload
digest. It excludes initialization and transfer to the UI.
