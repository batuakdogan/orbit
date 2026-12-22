# ORBIT Mission Control · Phase 9A

**Proposal for review · 22 December 2026.** Open `/` on a paused experiment
with a full-height Earth, persistent timeline and contextual inspector.
**Why is a finished result still in orbit?** Select a satellite to see its
queue beside the next Istanbul window. Keep ground acceptance visible.

[Design](#three-directions-one-application) · [Geometry](#display-ephemeris) ·
[Playback](#runtime-and-time) · [Field support](#inspector-contract) ·
[Experiments](#phase-10-interactions) · [Delivery](#delivery-and-review)

## Evidence and limits

At `4e7d49d`, [8B](interactive-runtime.md#evidence) matched tasks, metrics and
journal bytes across native, stateless and stateful WASM and Node workers.
[8C](browser-validation.md#evidence) matched tasks, metrics and journal hashes
in headless Chrome, including local frozen runs. [CI](https://github.com/batuakdogan/orbit/actions/runs/50966671384)
uses tracked fixtures. Start with Chrome. Safari automation was disabled.
Firefox, mobile, hidden tabs, graphics and production hosting remain unverified.
The design below is proposed unless identified as evidence.

## Visual research

The references below inform interaction and hierarchy only. Use original artwork.

| Reference and evidence | What to carry over | Where to diverge |
|---|---|---|
| [NASA Eyes and Eyes on the Earth](https://www.jpl.nasa.gov/edu/resources/lesson-plan/presenting-with-nasas-eyes/) · JPL screenshot and [interaction guide](https://www.jpl.nasa.gov/news/nasas-eyes-on-the-earth-puts-the-world-at-your-fingertips/) | Solar System couples object zoom with date and speed. Earth fills the height between small sans navigation and a bottom layer strip. Pick a spacecraft for detail. | Pale labels disappear over clouds and crowded tracks. Give selected labels an opaque backing and time its own row. |
| [ESA EOMER and ESOV NG](https://eop-cfi.esa.int/Repo/PUBLIC/DOCUMENTATION/APPLICATIONS/SoftwareToolsEOSatellitesVisualisation_ESOVNG_EOMER_SAMI_Overview_v3.pdf) · illustrated overview | UTC and coordinates at upper left, time above a swath-covered globe, locator inset. Relate a selected pass to its station. | Stacked footprints obscure routes. Show the mask only in station view. |
| [Ansys STK](https://help.agi.com/stk/Content/training/L1_AccessReports.htm) · access tutorial | Object pair → access intervals → report → saved 3D view. Link each interval to the same selection and camera target. | Many tool panels fragment inspection. Keep one inspector and a common ruler. |
| [Sedaro](https://cesium.com/blog/2022/08/11/sedaro-satellite-visualizes-spacecraft-digital-twins-cesiumjs/) and [Cognitive Space](https://cesium.com/blog/2022/09/28/cognitive-space-satellite-mission-management-cesiumjs/) · Cesium case studies | Dark globe with synchronized state charts, station pointing and constellation overlays. Keep the active route leg adjacent to its timing. | Dense charts and crossing lines compete with each other. Expand analytics on demand. |
| [Sandcastle CZML Path](https://sandcastle.cesium.com/?id=czml-path) · tried in browser | A tracked flight path, upper-right camera tools and bottom clock. Pausing at 10× then clicking the ruler moved UTC and the view together. | Reverse and direct clock edits would bypass ORBIT. Replace the dial and timeline. |
| [Esri Satellite Map](https://www.esri.com/content/dam/esrisites/en-us/media/pdf/teach-with-gis/satellite-map.pdf#page=2) · illustrated exercise and [SatelliteMap.space](https://satellitemap.space/info) · release notes | Rotate and zoom, filter from the left, click for a path. Hover labels and a bare globe mode reduce clutter. | Dense point fields need keyboard search. Make hide-panels discoverable without a long press. |
| [Stuff in Space](https://ajmas.github.io/StuffInSpace/) · community fork | The published controls describe drag rotation, groups, search, type legend and click selection with orbital values. | The live page stayed at loading. Picking and camera response were unverified. Keep the object list usable during globe failure. |
| [SpaceX CRS-8 broadcast](https://www.pmi.org/-/media/pmi/microsites/pmo-symposium/2017-presentations/pmo17br304-eric-rebentisch.pdf#page=6) and [NASA Hawthorne photo](https://www.nasa.gov/wp-content/uploads/2016/08/sp-2014-617.pdf#page=66) | Short uppercase stage and time readouts at upper right, ordered milestones below the image. Use compact event names and units. | Broadcast gauges consume space. The room photo cannot establish internal console behavior. |
| [Yamcs archive](https://docs.yamcs.org/yamcs-server-manual/web-interface/archive/) · operations manual | Grab to pan packet bands, jump to a time, keep a vertical mission locator. | Aggregate bands can hide gaps. Label counts and expose exact records on zoom. |
| [NASA Worldview](https://earthdata.nasa.gov/s3fs-public/2025-03/worldview-booklet.pdf?VersionId=vkMI8sbfY1WdDGqFKFSUus_orr4xsYnv#page=3) and [ParaView](https://docs.paraview.org/en/v5.10.0/UsersGuide/animation.html) · user guides | Worldview pairs layers with a lower-left date and A/B swipe. ParaView separates data time from animation tracks. | Independent dates risk false comparisons. Lock policy inputs and label replay. |

## Three directions, one application

Coverage estimates refer to unobstructed scene area at 1440 × 900.

| Concept | Layout and primary interaction | Demonstration value and cost |
|---|---|---|
| A · Mission Control, 60–80% | Compact command strip, full Earth, persistent transport and interval lanes. Pick an object to open detail, then inspect events. | Strong for explaining waits and interruptions. More simultaneous labels and panels. Moderate complexity, bounded scene and log updates. |
| B · Immersive Orbital Explorer, 85–92% | Edge controls, expansive limb, gentle focus transition and one pull-out detail sheet. Explore by camera and selection. | Strongest spatial introduction. Timing and queues become harder to find. Fewer components, more pixels and continuous camera cost. |
| C · Engineering Research Workbench, 40–55% | Docked setup, globe and aligned policy plots. Brush a distribution to inspect tasks and CPUs. | Strongest for research review, weak for first orientation. Highest complexity, paired runs and chart processing, smaller render surface. |

**Choose A with B's uncluttered opening view.** The clock, delivery counts
and ruler survive every selection. A single command folds the docks for
exploration. Bring C's linked plots into the same workspace in Phase 10.

### Desktop composition

Use a full-viewport grid. At 1440 × 900, a 48 px command bar and 124 px
timeline leave 728 px for Earth. The initial 44 px rail leaves 1396 × 728
clear. Fit the visible constellation envelope with Earth about 540 px across.

| Region | Content and behavior |
|---|---|
| Command bar | Small ORBIT mark, experiment name, Paused/Running state, UTC date and time, play/pause, active policy and settings for motion, labels and resolution. |
| Left rail | Expand to 248 px for frozen scenario, policy, workload summary, searchable satellite list, visibility layers and reset. Add editable workloads and Compare in Phase 10. |
| Scene | Earth, station and satellites, with Home, Istanbul, Track and fullscreen at upper right. Keep attribution clear at lower right. A narrow key identifies visible line types. |
| Inspector | Closed initially. Picking opens 312 px on the right and folds setup, leaving 1084 × 728. Preserve framing relative to the clear area. Pin only on wide displays. Escape restores focus. |
| Timeline | 36 px transport row with step, skip, speed, elapsed/horizon, submitted, computed, accepted and on-time counts. UTC ticks above aligned pair, ground and activity lanes. Repeat play/pause here only when the top control collapses. |
| Event console | Collapsed. Expand above the ruler by 176 px. Search IDs and filter by time, object, task and kind. Select a row to mark its lane and inspect time, endpoints and outcome. Freeze scroll while reading. |

Use 4 px increments, 8 px gaps, 12 px insets, 32 px rows and 2 px corner radii.
Give the wordmark a single thin, inclined arc through the O. Use a quiet
graphite field, solid surfaces, hairlines and no decorative animation.

**Type.** Geist Sans/Mono is compact but visually close to a developer console.
Inter with Plex Mono separates prose and numbers well but adds a second family.
Prefer [IBM Plex Sans and Mono](https://github.com/IBM/plex) for consistent
metrics and distinctive identifiers. Self-host Latin WOFF2 with OFL notices and
system fallbacks. Use 14 px Sans for controls, 16 px medium for headings,
12–13 px Mono for NORAD IDs, UTC, coordinates, measurements and log columns.
Align numeric columns on the decimal and keep units in headers.

**Color.** Use `#090E13` behind `#141B22` panels, `#2B3741` separators,
`#ECF1F5` text and `#A5B1BD` secondary text. Selection gets `#7DDAF6`
and an outline. Reserve `#79D6A2` with a check for ground acceptance,
`#F4BB69` with a break mark for disruption or lateness, and `#FF8581`
with a cross for failure. Label late acceptance “Delivered late”. Text on
graphite measures 15.3:1 primary and 8.0:1 secondary. Test visible focus,
text alternatives and [contrast](https://www.w3.org/TR/WCAG22/) over ice and night.

### Camera and smaller displays

Start north-up, Earth-fixed, with Istanbul on the near side. Keep far-side
objects occluded and reachable in the roster. Drag to turn, wheel or pinch to
zoom. Limit zoom between the constellation overview and useful regional detail.
Selection highlights in place. Focus frames a target in 350 ms. Track follows
at a stable offset with local context. Drag, Escape or Home cancels flight
and follow. Reduced motion cuts directly. Never auto-spin. Istanbul view
shows the station, incident passes and a local 10° elevation cone for the demo.
Task follow later switches focus only at recorded handoffs, with manual override.

At 1920 × 1080 allow both docks. At 1366 × 768 and 1280 × 800 cap the ruler
at 100 px and open one dock. Tablets use one overlay and 44 px touch targets.
Phones keep UTC, play, speed, next contact and a single lane over the globe.
Tap a point or list row for a bottom sheet. Offer fullscreen and a textual
event list. Defer multi-plot analysis to wider screens.

## Rendering and data flow

Use TypeScript, React, React DOM, Vite, CSS Modules and direct CesiumJS.
Keep disclosure state local. A small typed store with
[`useSyncExternalStore`](https://react.dev/reference/react/useSyncExternalStore)
feeds selected slices to the UI. Keep the engine independent of React.
Use hand-drawn SVG controls and accessible SVG plots with tabular equivalents.
No wrapper, chart library, global state framework or backend is needed initially.

```mermaid
flowchart LR
  F[Frozen experiment] -->|original documents| W[OrbitEngine and dedicated WASM worker]
  F -->|matched display samples| G[Scene adapter]
  W -->|snapshots and proposed event batches| S[Run store]
  S -->|generation and display time| G
  G --> C[CesiumWidget]
  S --> R[MissionControl]
  R --> B[CommandBar and Setup]
  R --> I[GlobeViewport and Inspector]
  R --> T[Timeline and EventConsole]
  R -->|user commands| W
  C -->|pick ID| S
```

Prefer [CesiumWidget](https://cesium.com/learn/cesiumjs/ref-doc/CesiumWidget.html)
over [Viewer](https://cesium.com/learn/cesiumjs/ref-doc/Viewer.html). Viewer adds
ready-made pickers and playback controls we would replace. Three.js would
require separate geodetic, tile and time integration. Mount one widget behind
a ref. Dispose input handlers, subscriptions, flights, widget and worker on
teardown, including interrupted initialization and React remounts.

Use entities for the station and tracked target. A
[fixed sampled property](https://cesium.com/learn/cesiumjs/ref-doc/SampledPositionProperty.html)
provides linear positions for `trackedEntity`. Keep other positions in
typed arrays. Batch [point primitives](https://cesium.com/learn/cesiumjs/ref-doc/PointPrimitiveCollection.html),
billboards and labels by update frequency. Pool link lines. Use straight XYZ segments
([`ArcType.NONE`](https://cesium.com/learn/cesiumjs/ref-doc/PolylineGraphics.html))
for links and sampled trajectories. Rebuild path buffers only on selection
or chunk changes. Let Cesium render continuously during playback and tracking,
then enable request-render mode while idle. Invalidate on camera, data,
resize and layer changes. Keep frame callbacks outside React.

### Display ephemeris

The [trace writer](../orbital/trace.py) discards XYZ after finding windows.
Range samples alone cannot locate either endpoint. Follow
[ADR 003](decisions/003-portability.md#separate-geometry-from-state) with a
separate offline export from [models and positions](../orbital/propagation.py).
Use the identical GP snapshot, epoch, age checks and SGP4 WGS72 → TEME →
GCRS → ITRS pipeline. No browser propagation or live element fetch.

* **Manifest** — propose `orbit.display.v1` with dataset ID and SHA-256,
  trace SHA-256, software and time model, UTC start, horizon in µs, ordered
  catalog IDs, optional names and element epochs, WGS84 station settings and
  [station XYZ](../orbital/geometry.py), frame, units and per-chunk spans,
  counts, byte lengths and hashes. Check IDs, station, epoch, digests and
  coverage of the experiment horizon before showing positions.
* **Payload** — one-hour little-endian blocks sharing endpoints. Each row
  stores one signed 64-bit elapsed SI µs tick then float64 ITRS XYZ meters
  for each ID. Include zero, horizon and all exact contact boundaries.
  Require strictly increasing ticks within blocks, matching seams and finite
  vectors. Cap at 20 objects, 48 h, 1 MiB per block and 32 MiB total. Cache
  adjacent blocks. Pause and retry on a missing block. Never extrapolate.
* **Clock** — use [JulianDate](https://cesium.com/learn/cesiumjs/ref-doc/JulianDate.html)
  from the UTC epoch plus elapsed seconds, preserving the fractional part.
  Keep integer µs authoritative and split known leap crossings offline.
  Set `shouldAnimate=false`. ITRS maps to `ReferenceFrame.FIXED` directly.
  Earth rotation is already in the vectors. An inertial view would need a
  single consistent time-dependent frame transform. Avoid a second rotation.

**Local design check.** On the [original eight-object day](orbital-scheduling.md#observations)
starting 2026-12-21 16:00 UTC, compare the mean of neighboring XYZ vectors
with direct propagation at every midpoint. Sizes use 200 bytes per shared
tick including both ends, before extra boundaries, headers or compression.

| Spacing | Ticks | Raw bytes | P95 / max vector difference |
|---|---:|---:|---:|
| 5 s | 17,281 | 3,456,200 | 25.5 / 25.6 m |
| 10 s | 8,641 | 1,728,200 | 102.1 / 102.4 m |
| 15 s | 5,761 | 1,152,200 | 229.8 / 230.4 m |
| 30 s | 2,881 | 576,200 | 919.2 / 921.7 m |

Choose **5 s linear**. Adding 333 distinct off-grid boundaries and 23 repeated
hour seams gives 3,527,400 bytes. At quarter, half and three-quarter ticks
(floor to µs) across the refined grid, 422,712 comparisons peaked at 25.6 m.
Test against 30 m. Bisect failing spans within budget or reject the export.
Test endpoints, seams, poles, antimeridian and random held-out times too.
This measures display approximation only. Velocity would add 192 bytes per
row for eight objects. Consider cubic Hermite only with matching rotating-frame
m/s and equivalent validation. Interpolation never determines a contact or result.

### Earth and assets

**A keyless static globe is feasible.** [CesiumJS](https://cesium.com/platform/cesiumjs)
is Apache-2.0. Set `baseLayer: false`, use ellipsoid terrain and
[geographic tiles](https://cesium.com/learn/cesiumjs/ref-doc/GeographicTilingScheme.html)
from the same origin. Preserve credits. Start with a small global level,
stream 256 px tiles through the source resolution and test both poles and
the date-line seam. Use a restrained ocean baked into the map. At regional,
tracking and station scales add coastlines, the station reticle and optional
graticule. Cap zoom before blurred imagery suggests site-level precision.

Drive [lighting and atmosphere](https://cesium.com/learn/cesiumjs/ref-doc/Globe.html)
from the scene Sun at experiment UTC with `enableLighting` and dynamic
atmosphere lighting enabled. Check noon, midnight, terminator,
limb and close-range lighting fade. Keep scattering subtle, exposure fixed
and silhouettes legible. Optional [night-only imagery](https://cesium.com/learn/cesiumjs/ref-doc/ImageryLayer.html)
uses zero day alpha. Verify it remains legible under night shading. Composites give context,
with no weather, eclipse, power or RF inference. Omit clouds, wave shaders
and stars initially to save texture memory and preserve point visibility.

| Candidate | Rights, access and practical cost |
|---|---|
| [NASA Blue Marble](https://science.nasa.gov/svs/blue-marble-next-generation-2/) · preferred day | [December 2004](https://svs.gsfc.nasa.gov/vis/a010000/a012500/a012564/frames/5400x2700_2x1_60p/) Terra/MODIS, 5400 × 2700 PNG, 9 MB listed. Credit NASA SVS, Reto Stockli and Matthew Radcliff per record. Tile offline for global color. |
| [NASA Black Marble](https://science.nasa.gov/earth/earth-observatory/earth-at-night/maps/) · optional | 2016 color, 3600 × 1800 JPEG. Allow 1–3 MB estimated, byte size unpublished on listing. Credit NASA Earth Observatory and [VIIRS contributors](https://science.nasa.gov/earth/earth-observatory/night-light-maps-open-up-new-applications-90008/) after verifying the exact file. Load on demand. |
| [Natural Earth II](https://www.naturalearthdata.com/downloads/50m-raster-data/50m-natural-earth-2/) · fallback | 1:50m relief with water, 84.78 MB source. Stylized low-detail tiles. [Public domain](https://www.naturalearthdata.com/about/terms-of-use/), commercial use permitted, credit voluntary. |
| [ESA WorldCover 2021](https://esa-worldcover.org/en/data-access) · regional option | CC BY 4.0 land cover. Include prescribed Copernicus/consortium attribution, citation, license and changes for commercial or other use. Public unsigned S3, ~117 GB globally. Clip only Istanbul offline. Categorical detail, no street imagery. |
| [Cesium ion Sentinel-2](https://cesium.com/platform/cesium-ion/content/sentinel-2-imagery/) · defer | Streamed to 10 m, variable bytes and latency. Requires an [access token](https://cesium.com/learn/ion/cesium-ion-access-tokens/), provider credits and [eligible plan](https://cesium.com/platform/cesium-ion/pricing/). Check commercial terms. No assumed rehosting rights. |

The first four support keyless static derivatives subject to rights review.
Keep originals out of the build. For each NASA file apply the
[media guidelines](https://www.nasa.gov/nasa-brand-center/images-and-media/),
verify third-party contributions, attribution and intended commercial use
separately, and avoid endorsement or logos. Record sources, hashes, dates,
edits and licenses. Public tile endpoints add availability, quota and CORS
risks. Separately resolve [GP and derivative redistribution](orbital-mechanics.md)
before publishing any experiment. Load a local, ignored scenario bundle in
development. If absent, open the import panel and explain which files are missing.

## Reading the scene

Use outlined 5–8 px points with larger pick targets, a diamond station
billboard and a hollow selection ring. Symbols represent locations, with no
physical scale implied. Hide colliding or occluded labels, prioritize selection
and hover, then admit nearby names as camera altitude falls. Cap at six labels.
Display a selected ±45 minute Earth-fixed trajectory clipped to available time,
solid past and dotted future. Offer a separate ellipsoid ground track. Defer
licensed close-up models until dimensions and orientation can be explained.

| Meaning | Draw only with this evidence |
|---|---|
| Geometric opportunity | Thin gray dash, no arrow, for a visible half-open window. Default to selected neighbors and Istanbul. |
| Modeled channel occupied | Solid neutral spine while a snapshot transfer owns the link through arrival. No independent connected or handshake state exists. |
| Input | Single open arrow from source to executor during an input attempt. One shared half-duplex pair. |
| Downlink | Double stroke ending in a station-facing triangle for a result attempt. Full serialization can precede acceptance. |
| Interrupted | Amber gap and interruption tick for an observed disruption. Remove flow immediately. An ordinary window end is a separate event. |
| Selected route | Numbered legs on the time lanes. In historical replay draw the relevant leg at its recorded time with a hollow arrow and Replay label. Never connect past endpoints at current positions. |

### Runtime and time

Use the [existing client](../apps/wasm/runtime/client.mjs) with 10 Hz progress
(20 Hz maximum). Load original trace, config, optional workload and policy.
Retain immutable text for replay, since transferred buffers detach. Keep
unsafe integer tokens lossless through BigInt. Scope every response to
engine instance, generation and current selection. Coalesce detail requests.
Refresh `getSnapshot()` after load, step, pause, advance, reset and completion.
Use snapshot counts live, query `getMetrics()` on demand with its own cutoff,
and reserve `getReport()` for Completed. Keep the prior run on rejected input.
On fatal error or timeout stop playback, explain the failure and recreate.

* **Time** — the [worker](../apps/wasm/runtime/runtime.mjs) uses elapsed
  monotonic time to request progress. `now_us` is the last event, `cursor_us`
  the observed cutoff. Buffer one confirmed interval. Interpolate globe and
  ruler together within it, applying recorded transitions at their ordered
  ticks and trace windows at `[start,end)`. Show only metrics and byte
  samples at or before display time, with their UTC. If transitions are
  missing, hold the last coherent frame, then update all layers together.
  On pause or step show the exact returned state. Pause on hide and resync
  before explicit resume.
* **Transport** — Space calls start/pause/resume outside editable controls.
  Set speed with `setPlaybackSpeed`. While paused, Step calls
  `step(1)` and may split a timestamp, so display event ordinal too.
  Skip +60 s or Next contact calls inclusive `advanceUntil` capped at horizon.
  Reset preserves speed. Policy change reloads the same inputs from zero.
  Show progress as cursor/horizon, lag separately. Accept a completion exactly
  at close. A new transfer cannot start there.
* **Seek** — drag previews UTC and predicted windows. On release, pause if
  running. Reset for an earlier target, then advance to the target in bounded
  worker turns. Pause cancels a superseded advance. Cache read-only previews,
  never restore from them. Defer versioned C++ checkpoints until replay misses
  targets. Jump to recorded transfers in history. A filtered live jump needs
  a worker stop condition.
* **Speed** — at 1× inspect attempts, 10× follow computation, 100× emphasize
  windows, 1,000× aggregate activity by pixel, 3,600× summarize a day in
  24 seconds of ideal playback. At 10 Hz that last step spans 360 simulated
  seconds. Show counts, exact ticks on zoom and optional 1× historical replay.
  Keep brief “completed since last update” marks on the ruler only. Never
  stretch active lines or animate surrogate packets.

**Why snapshots miss activity.** Matching start and acceptance by task and
attempt in the frozen EGD journal showed 712 of 997 downlinks lasted under
100 ms. Even at 1× they can fall between updates. [Progress](interactive-runtime.md#transport-ownership-and-errors)
coalesces and audit returns a capped journal only at completion.

**9B requirement.** Add an opt-in, read-only event feed at the WASM adapter.
Copy journal records in order with `at_us`, phase, kind, outcome and ID.
Join observed assignments and attempt endpoints to submitted task data in the
worker. Separate cancellations from execution. Page by generation and record
offset independently of progress acknowledgments, including manual advances
and completion. Bound pages to 128 records and history to 4 MiB. Mark any
gap, resync from a snapshot and offer deterministic replay. Never block or
fail the simulation on display overflow. Test identical reports and audit bytes
with the feed on and off. Test the console against all 997 acceptances.

### Inspector contract

Keep **Predicted orbit**, **Synthetic resources** and **Simulated activity**
separate. Use [binding fields](../apps/wasm/interactive.cpp) and
[task reports](../core/src/metrics.cpp). Show unavailable values as unknown.

| Support | Fields and source |
|---|---|
| Available now | Snapshots give ID, active task, queued reservations, transfer count, busy µs and utilization (null at zero). `getSatellite(id)` includes incident windows, disruption flags and assignment FIFO. Only a computing head is excluded from `queued`. |
| Available now | `transfers` or `getActiveTransfers()` gives task, endpoints, type, rate, payload, serialized bytes, start and expected arrival. Station accepted and on-time totals are global. |
| Available now | For submitted IDs, `getTask` gives source, destination, submission, deadline, status, chosen executor, predicted input readiness, compute finish and delivery, actual input readiness, compute start/finish, acceptance time, bytes, retries and deadline outcome. Output is ready at compute finish. |
| Derivable | Name from matching GP metadata if present. Next window and remaining duration from trace and cursor. Synthetic CPU rates from config. Input/output sizes and assigned work from matching workload by ID. Expose only submitted tasks. |
| Derivable after completion | Join final tasks with workload to count completed work by executor, offloads by source and deliveries by executor. Distinguish cumulative traffic from object sizes. |
| Requires work | XYZ and geodetic latitude, longitude and ellipsoidal altitude need the display asset. Speed needs a labeled frame and velocity export. Live node history, per-node traffic, utilization series and exact attempted transfer times need event indexing or additional counters. |
| Omit | Battery, temperature, signal strength, physical connectivity and unobserved spacecraft health. |

## Phase 10 interactions

**Task selection.** Open a task from the queue, console or a comparison point.
Align predicted and observed rows through submission, input, CPU, waiting,
downlink and acceptance. Leave the transfer leg empty for local execution.
Show deadline and late acceptance independently. Offer Focus executor and
Replay leg. Today only the winning projections survive. Instrument
[`choose`](../core/src/scheduling.cpp) in a bounded deterministic replay to
capture each candidate's input feasibility, FIFO release, finish, feasible
ground arrival and exclusion reason at decision time. Show the actual ordering.
Earliest Compute Finish (ECF) minimizes finish then numeric ID. Earliest
Ground Delivery (EGD) minimizes feasible ground arrival, breaking ties by
ECF and falling back to ECF when none can deliver. Never reconstruct
alternatives from later queues or generate explanatory prose.

**Compare.** Select a frozen dataset, 1–2,048 tasks, uint64 seed and synthetic
pair/downlink rates within [module limits](webassembly.md#module-contract).
Expose the existing C++ workload generator through the worker, generate once
and replay exact bytes in two fresh sequential sessions. Check trace, config,
workload, outage and horizon identity. Expose or verify against C++
[`paired`](../core/src/metrics.cpp). Use one shared plot cursor and tables.

* Show accepted, on-time, late and undelivered counts. Divide on-time and
  offloaded counts by submissions. Show deadline gains and losses separately.
* Compare mean and nearest-rank P95 on accepted tasks. Plot the cumulative
  distribution of EGD minus ECF latency for common deliveries and report
  unmatched counts.
* Pair per-node utilization bars and pair/ground byte totals. Sweep only
  capacity on a fixed workload, plotting deadline success against traffic.

In the [seed-42 baseline](orbital-scheduling.md#observations), ECF → EGD
changed delivery from 972 to 997 of 1,000 and on-time success from 48.0%
to 61.1%, with 29.72× pair traffic. This is scenario-specific. Populate
plots from completed runs and label partial samples and empty denominators.

**Simulated failures.** Pause, choose a node or link, specify duration and
scope, preview the effective logical tick and apply to a new run branch.
Record disable/restore, outage, rate change, CPU pause, overload or modeled
worker loss in an ordered input log. Require portable availability and rate
events, explicit in-flight byte and queue rules, restart versus resume semantics,
retry limits and replay tests. Respect completion before disruption, schedule
at the next legal tick and keep future surprises hidden from policies.
Distinguish full simulated transfer retries from [native IPC and recovery](fault-tolerance.md).
Browser worker termination is an application error, never a simulated failure.

### Optional 80-second walkthrough

Use a dedicated replay manifest with hashes and event selectors. A local
WASM audit of the original baseline identified **T921**. Resolve milestones
from the journal for the chosen run. Skip idle gaps visibly, allow exit at
any point and disable the tour on input mismatch.

| Elapsed | Evidence on screen |
|---|---|
| 0–12 s | Orient Earth, select Istanbul and reveal predicted passes. |
| 12–27 s | Jump to T921 submission on 62261 at +5,526.685569 s. Compare EGD's selected 41335 with ECF's local choice. |
| 27–44 s | Replay the 21,840,060-byte input at 1× from +7,855.739134 s to +7,857.494679 s, then follow computation at 10× to +7,886.954679 s. |
| 44–60 s | Show the wait, jump to the downlink and pause on acceptance at +13,099.612724 s, before the +19,926.685569 s deadline. |
| 60–72 s | ECF finished computing earlier but delivered at +44,235.102244 s. Open matched outcomes and traffic. |
| 72–80 s | Only after validation, switch to a separately labeled interrupted run and inspect retry or failure. Otherwise end at 72 s. |

## Performance and release engineering

[Phase 8 measurements](browser-validation.md#performance) on M2, audit off,
exclude graphics. Chrome client creation took 28.2 ms after page load.
Warm median load through decoded report took 41.6/45.1 ms for ECF/EGD
in Chrome and 118.6/128.0 ms in Node workers. Chrome midpoint snapshots
were 1,488/1,455 compact JSON bytes with ~0.3 ms round trips and 8 MiB
WASM linear capacity.

**Proposed gates** for the eight-node day on M2 Air and an integrated-GPU
laptop at 1440 × 900. Measure cold starts at 25 Mbit/s and 40 ms RTT,
then profile ten minutes of play, camera use, fast replay and 20 resets.

| Measure | Target and mitigation |
|---|---|
| Cold load | Controls ≤1.5 s, worker ready ≤300 ms after asset fetch, first usable globe ≤4 s from navigation. Split scene code and defer high-detail tiles. |
| Frame time | Aim for 60 fps, P95 ≤33 ms while moving. Lower pixel ratio and atmosphere detail. Preserve the position error budget. |
| Memory | Tab working set <400 MiB, texture budget 96 MiB, no monotonic growth across resets. A single decoded 5400 × 2700 RGBA image costs ~56 MiB before mipmaps. |
| Worker and input | P95 snapshot ≤16 KiB compact JSON, control acknowledgment ≤100 ms, frozen replay seek ≤500 ms. Avoid full reports during playback. Profile FIFO backlog and clone cost. |
| Main thread | P95 interaction to paint ≤100 ms, no recurring tasks over 50 ms. Virtualize logs, batch changes and cap visible links at 28 pairs plus eight downlinks. |

### Static build proposal

1. In GitHub Actions build the existing pinned WASM target, run native,
   Node and Chrome parity, then publish a CI artifact bound to commit,
   toolchain, protocol and SHA-256 manifest. The frontend job verifies the
   artifact and fails closed on mismatch. Ordinary UI builds need no SDK.
2. Under one content-addressed [Vite public tree](https://vite.dev/guide/assets.html)
   keep `apps/wasm/runtime/*.mjs` and `build/wasm/{orbit.mjs,orbit.wasm}`.
   Import the client by resolved public URL outside bundler rewriting.
   This preserves relative module worker, dynamic import and sibling binary.
   Copy [Cesium Workers, ThirdParty, Assets and Widgets](https://cesium.com/blog/2024/02/13/configuring-vite-or-webpack-for-cesiumjs/)
   to their own versioned base. Set `CESIUM_BASE_URL` before import and
   include widget CSS. Use one same-origin manifest for data and tiles.
3. Test the built directory at root and a nested base. Check `text/javascript`,
   `application/wasm`, real 404s, [compression](https://vercel.com/docs/how-vercel-cdn-works/compression),
   [immutable hashed URLs](https://vercel.com/docs/caching/cache-control-headers)
   and revalidated HTML. Block external requests in
   integration tests. Require WebGL2 for 3D, module workers, WASM exceptions,
   BigInt and lossless decoding. On graphics loss pause and retain list,
   ruler and inspection. Report missing worker capabilities explicitly.
4. Vercel can serve [prebuilt output](https://vercel.com/docs/cli/deploy)
   assembled in CI using the [Build Output API](https://vercel.com/docs/build-output-api).
   Check [upload limits](https://vercel.com/docs/limits), retain prior assets
   for open tabs and verify response headers on the host only when authorized.

**Planning estimates.** Three direct runtime packages (`react`, `react-dom`,
`cesium`) plus Vite, TypeScript, React plugin and types for development.
Allow 250–600 MiB for dependencies and cache, 25–60 MiB static output
including one approved day, and ≤6 MiB first transfer with progressive tiles
and chunks. Current WASM plus glue is 507,123 bytes. Verify actual sizes
after pinning. Reuse the SDK and keep 8 GiB free.

## Delivery and review

| Phase | Scope and exit condition |
|---|---|
| 9A | Review this proposal. Resolve layout, accuracy budget, event feed and distributable input choices. |
| 9B | One integrated release. Establish the typed shell and worker bridge, validate display export, light Earth, add paths, station, picking, links and camera, then integrate transport, policy reload, timeline, metrics, inspector and console. Prove event and display alignment on built assets. |
| 10 | Workload controls, paired research plots, individual tasks, decision records, simulated faults and reproducible tour. |
| 11 | Optimize assets and performance, refine responsive access, test Safari, Firefox, mobile, keyboard and reduced motion. Verify production packaging. Publish only with explicit authorization. |
| 12 | Energy and resource models, multi-hop routing, bandwidth-aware scheduling and broader experiments. |
| 13 | Reproducible paper, release documentation, README, demonstration video and open-source presentation after licensing review. |

This proposed sequence updates the older [roadmap](architecture.md#approved-sequence)
pending approval. **Highest risks** are mismatched geometry, missing short
events, stale generations, graphics cost and data rights. Gate 9B with
offline propagation tests, typed-store and seek tests, and an extension of
the [browser harness](../tests/browser/run.mjs) covering close-time arrivals,
split ticks, skipped snapshots, interrupted replay, stale replies, failed
loads, keyboard picking and context loss. Compare recorded states and
journals with native runs. Review visual captures separately on real GPUs.
