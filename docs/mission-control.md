# Mission Control · Phase 9B

[Mission Control](../apps/mission/src/main.tsx) is an optional static React and CesiumJS
client for the [worker runtime](interactive-runtime.md). The original research experiment
uses eight spacecraft, a synthetic Istanbul station, 24 hours, seed 42 and
1,000 synthetic tasks. Only acceptance at the required station counts as delivery.

## Public release

[Production](https://orbit-mission-control-taupe.vercel.app/) uses ORBIT-01
through ORBIT-08, fictional near-circular orbits with distinct planes,
inclinations from 32° to 98.8° and mean motions from 14.30 to 15.46 rev/day.
The [public build](../README.md#public-experiment) uses the same propagation,
contact, scheduling and replay pipeline as research runs. The public day
has 35 Istanbul passes and 231 pair windows. It opens at the start of
ORBIT-06's 11:41:32 UTC pass on 22 December. The two-object fixture remains
available for offline smoke tests.

In this run T921 originates on ORBIT-08. ECF finishes locally at
+5,556.145569 s and delivers at +25,866.544893 s. EGD selects ORBIT-06,
finishes at +6,250.551811 s and delivers at +22,059.689160 s. Both miss
the +19,926.685569 s deadline. The separate five-minute outage returns the
work to ORBIT-08 with acceptance at +25,865.417105 s.

### Distribution decision

The [CelesTrak GP documentation](https://celestrak.org/NORAD/documentation/gp-data-formats.php)
describes acquisition. The [Space-Track sharing guidance](https://www.space-track.org/documentation)
covers cited redistribution of basic data obtained via Space-Track. We could
not confirm that it covers republication of this CelesTrak selection. Raw GP
records contain elements. Position blocks contain generated ephemerides, and
the contact file contains predicted windows and sampled ranges. All three
remain private for the research day pending explicit clearance. Aggregate
scheduling observations in the research documentation describe simulator
outputs. Production generates geometry and results solely from the project's
fictional elements and includes no raw element files.

The release build checks the pinned synthetic dataset ID, stages assets
separately from local research data and uses a dedicated Vite output folder.
Only the verified contents of `build/mission-dist/` belong in
`.vercel/output/static/` alongside a version 3 `.vercel/output/config.json`
in the linked deployment workspace. Use `vercel deploy --prebuilt --prod`
for the existing `orbit-mission-control` project. Git pushes run CI only.
Keep generated outputs and project credentials outside Git.

The 1200 × 630 social card is a Chrome capture of the public opening view.
The repository button uses GitHub's [Primer Octicon](https://github.com/primer/octicons/blob/main/icons/mark-github-16.svg)
under its [MIT license](../apps/mission/public/notices/octicons.txt).

## Local setup

Use Node.js 22.21.1 with npm, the [root uv environment](../README.md#native-setup),
and the [WASM toolchain](../README.md#webassembly-verification). On first use add
`--install-sdk` to the WASM build if the pinned SDK is absent. Use a current
browser with WebGL2, module workers and WebAssembly exception support.
Run from the repository root.

```sh
uv sync --locked
source .venv/bin/activate
bash scripts/build-wasm.sh
npm ci --prefix apps/mission --ignore-scripts
```

With the original local GP manifest and matching contact trace, run

```sh
python -m orbital display --dataset data/demo.json --trace traces/demo-24h.json --output build/display
npm run dev --prefix apps/mission
```

Open [127.0.0.1:5173](http://127.0.0.1:5173/). Restart after changing prepared
inputs or rebuilding the module. All geometry and imagery are local. Only the
separate explicit orbital fetch command contacts CelesTrak. A fresh fetch changes
the experiment. Keep original inputs, derivatives and builds private pending
redistribution review.

The original frozen day requires the private matching pair above. A new
checkout can use the offline fixture below. For a new public-element run,
follow [orbital preprocessing](../README.md#orbital-preprocessing) through
the explicit fetch and 24-hour contact generation, then run

```sh
python -m orbital display --dataset data/selection.json --trace traces/selection.json --output build/display
npm run dev --prefix apps/mission
```

### Offline fixture

Without the original pair, run these commands after installing the tools.
They explicitly select [two invented element sets](../tests/fixtures/synthetic-elements.json)
and replace the generated display bundle. The UI marks their IDs and orbits as
synthetic. This exercises the same SGP4, contact and worker code with different
inputs. To restore the original, repeat its display export and restart.

```sh
python -m orbital freeze --input tests/fixtures/synthetic-elements.json --source orbit-synthetic --output build/test-gp.json
python -m orbital contacts --dataset build/test-gp.json --start 2026-12-21T16:00:00Z --output build/test-trace.json
python -m orbital display --dataset build/test-gp.json --trace build/test-trace.json --output build/display
npm run dev --prefix apps/mission
```

## Operating the experiment

For the experiment builder, paired measurements, task replay, guided demo and
simulated faults, see [interactive experiments](interactive-experiments.md).

- The opening EGD run advances to the HST pass at 12:27:33.463 UTC on
  22 December 2026, then pauses at 100×. The worker has executed 20 h 27 min
  of the experiment. The fallback is the first pass, or zero if there are none.
- Play, pause, step one event, jump to the next pass or reset. Select 1×, 10×,
  60×, 100×, 600×, 1,000× or 3,600×. Switching ECF/EGD reloads the same seeded
  workload at zero. Clicking the UTC ruler stops playback and advances to a
  target. Earlier targets reset and replay. Commands are serialized while busy.
- Use Space for playback, Home for global view and Escape to close a panel.
  On the ruler use Left/Right for minutes, Shift for hours and Home/End for
  the endpoints. Step may visit several distinct events at the same UTC time.
- Drag to rotate, wheel or pinch to zoom, and use middle drag or Ctrl + left
  drag to tilt. Pick a dot or use the searchable catalog. Focus moves once,
  Track follows the selected spacecraft until interrupted. The dish opens
  station details. Click a pass to seek to its opening.
- The Layers panel controls labels, Earth-fixed paths, geometric links, active
  transfers and history. Use Display settings for stars, night lights and
  **Illustrative clouds**. Dashed connections
  show geometric opportunity. Cyan arrows show input transfers and amber arrows
  show modeled downlinks. A link requires both endpoints in view. Solid arrows
  are present only during the transfer. The most recent arrival can appear as
  **History** for up to two wall-clock seconds.
- The timeline uses projected half-open contact windows, observed compute spans
  and white arrival ticks. Selecting a satellite filters these lanes. A one-pixel
  tick can represent multiple short events. The event console preserves individual
  rows. Scroll or freeze to read, follow to resume, filter by a complete task ID
  to inspect the route, or click an event for its timestamp. Seeking includes
  all events at that time. The inspector totals completed outbound payloads
  and exposes observed processor utilization, queue and transfer progress.

## Time, geometry and state

[Run](../apps/mission/src/run.ts) uses the existing dedicated module worker.
The C++ session owns scheduling and metrics. React receives snapshots at up
to 20 Hz and only new [event pages](interactive-runtime.md#optional-event-feed-for-mission-control).
Generation and event count fence every frame. Both sides retain at most 16,384
activity rows. Overflow is reported and incomplete inspector totals are withheld.
The historical console pages 80 rows at a time. The app leaves full audit off.

The [offline exporter](../orbital/display.py) validates the dataset, regenerates
the trace and requires equality. It writes a canonical contact copy, an
`orbit.display.v1` manifest and a little-endian position table capped at 32 MiB.
Each row contains a signed int64 relative microsecond followed by float64 ITRS
XYZ meters for each catalog ID in order. Rows include both horizon endpoints,
a five-second grid and all contact edges. The [reader](../apps/mission/src/model.ts)
checks SHA-256 digests, identity, epoch, frame, units, horizon, ordering, finiteness
and boundaries. It forwards the original JSON text to the worker to preserve
integer tokens.

Preparation verifies the complete table and partitions it by hour. Neighboring
blocks share one boundary sample. The client verifies each block's size, digest,
time range and contact edges before use. Each frame requires the visible time
range (±45 minutes plus a two-minute path update margin). Cold seeks wait for
missing blocks. Loaded samples stay cached for the experiment. The initial pass
loads three of 24 blocks. The browser regression reassembles all blocks and
checks byte equality with the exported table.

For `gp-f5e5a9a82d544809`, 17,614 rows occupied 3,522,800 bytes. The equivalent
compact array-of-rows JSON occupied 8,178,123 bytes and took about 37 ms to
parse in one Node run. DataView allows indexed access to the original bytes.
The exporter compared 422,712 vectors at quarter, half and three-quarter
intervals against direct propagation. Maximum observed linear interpolation
error was 25.6034 m with a 30 m rejection threshold. This measures agreement
with the same model. Physical tracking accuracy remains unknown.

[Earth](../apps/mission/src/earth.ts) uses the experiment epoch plus worker
cursor for lighting. Cesium's clock cannot advance independently. ITRS maps
directly to WGS84 fixed coordinates. The station must agree within 1 cm.
Approximate Earth-relative speed uses a position difference over up to five
seconds. The ellipsoid occludes symbolic markers and paths. Short context
paths and a longer cyan selected or transmitting path sample predicted
Earth-fixed motion. They are open segments relative to the rotating Earth.
Their ends fade at the sampling limits. A path can also disappear behind Earth.
No inertial ellipse, live weather, terrain or live telemetry is implied.
Only the contact plan and worker determine communication.

## Imagery and redistribution

- [Blue Marble Next Generation](https://science.nasa.gov/earth/earth-observatory/blue-marble-next-generation/base-topography-bathymetry/),
  December 2004 topography and bathymetry. Reto Stöckli, NASA/GSFC.
  [Original 5400 × 2700 JPEG](https://assets.science.nasa.gov/content/dam/science/esd/eo/images/bmng/bmng-topography-bathymetry/december/world.topo.bathy.200412.3x5400x2700.jpg) saved as `blue-marble.jpg`.
  SHA-256 `a9f0088972dee0254610af851c4d6838ca3f2cf79176987e0a5713e2c15ec042`.
- [Black Marble 2016](https://science.nasa.gov/earth/earth-observatory/earth-at-night/maps/).
  [NASA Earth Observatory, Joshua Stevens](https://science.nasa.gov/earth/earth-observatory/night-light-maps-open-up-new-applications-90008/),
  using Suomi NPP VIIRS data from Miguel Román, NASA/GSFC.
  [Original 3600 × 1800 JPEG](https://assets.science.nasa.gov/content/dam/science/esd/eo/images/imagerecords/144000/144898/BlackMarble_2016_01deg.jpg) saved as `black-marble.jpg`.
  SHA-256 `d87de751a264e4f8ff69c68de5dab9606daee87a6f15ae743c93200743bd7ec1`.

- [Earth Clouds](https://www.solarsystemscope.com/textures/), Solar System Scope
  (INOVE), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
  [Original 2048 × 1024 JPEG](https://www.solarsystemscope.com/textures/download/2k_earth_clouds.jpg) saved as `clouds.jpg`.
  SHA-256 `fffd7f68d41b37274822150e54a6ef605af1d3ec35624d9f628c3b896bfa42ed`.
  The static mask illustrates cloud cover. It represents neither current weather
  nor conditions at the simulated UTC.

The [original images](../apps/mission/earth) stay out of the public directory.
Preparation uses sharp to encode full-resolution WebP versions. The
[surface material](../apps/mission/src/surface.glsl) samples them together in
WGS84 longitude and latitude. It reduces the blue bathymetry tint, shades the
limb, blends twilight using Cesium's Sun direction and colors night lights
using Black Marble intensity. Cloud brightness controls opacity. Cloud cover
dims at night and attenuates the lights below. Toggling uses a uniform and
keeps the 518,178-byte encoded cloud asset available without a second download.
This is a visual approximation with no weather model or cloud parallax.

The two NASA maps are used for informational visualization under
[NASA's media guidelines](https://www.nasa.gov/nasa-brand-center/images-and-media/).
Keep source credits, check asset-specific third-party rights before publication
and avoid any implication of endorsement. NASA identifiers have separate rules.
The maps soften at close zoom. CesiumJS supplies the sky box and atmosphere.
Preparation copies its Apache 2.0 license and third-party notices, React's MIT
notices and both IBM Plex SIL Open Font License 1.1 files. The production build also emits bundled dependency notices in
`third-party-licenses.md`. The [WASM notices](../apps/mission/public/notices)
cover nlohmann/json 3.12.0 and the Emscripten 7.0.5 runtime, including musl
and LLVM library licenses. Vite copies these to `dist/notices/`. ORBIT source and
frozen GP redistribution still require separate decisions.

## Local production verification

```sh
npm run check --prefix apps/mission
npm run build --prefix apps/mission
npm run preview --prefix apps/mission -- --port 4173
```

In another shell with installed Chrome, run
`node scripts/mission-smoke.mjs`. The synthetic run checks packaging, initialization,
seeking, reset, policy switching and teardown. The original day runs the full
scientific and visual regression. With that original day, run `node scripts/mission-profile.mjs` separately
for camera measurements and UTC captures in `build/mission-after/`. To test the dev server instead, run
`node scripts/mission-smoke.mjs http://127.0.0.1:5173/`. The harness uses a
private pipe, a temporary profile and ignored screenshots in
`build/mission-shots/` or `build/mission-dev-shots/`. For per-task, journal
and feed comparisons use the [frozen regressions](development-handoff.md#reproduction-from-the-repository-root).

The [preparation script](../apps/mission/scripts/prepare.mjs) keeps relative
worker and WASM paths together in a directory keyed by content and the lockfile.
Vite emits relative URLs and hashed app assets. Serve all of `apps/mission/dist/`
over loopback HTTP or HTTPS, including Cesium resources. Serve module scripts
as JavaScript and binaries as `application/wasm`. Revalidate HTML, version
metadata and any unversioned resources. The content-keyed directory includes
imagery, position blocks and WASM and can be cached immutably.
The browser needs no Python, remote tile service or backend. This build contains
the chosen experiment and has not been published.

### Local observations

Headless Chrome 159.0.8154.113 reported ANGLE Metal on Apple M2. The application
passed in development and production preview. Checks covered selection, drag,
focus, tracking, layers, history, speed, pause/resume, stepping, seeking, reset
and both policy completions. Preview also passed zoom, fullscreen and continuous
EGD playback from zero to 24 hours at 3,600×.
Reviewed 1920×1080, 1440×900, 1366×768, 1280×800
and 390×844 CSS-pixel captures. No application console errors, failed resources
or external page requests were observed. All observed workers exited on close.
macOS logged display-link diagnostics in headless mode. Physical touch devices,
other browsers and sustained thermal performance remain unverified.

| Policy | Submitted / computed | Accepted | On time | Downlinks under 100 ms |
| --- | ---: | ---: | ---: | ---: |
| ECF | 1,000 / 1,000 | 972 | 480 | 694 |
| EGD | 1,000 / 1,000 | 997 | 611 | 712 |

The worker feed matched every accepted ID and timestamp in the native journal.

### Rendering and transfer comparison

The following samples predate the final lifecycle fixes and additional
license files. The [profile harness](../scripts/mission-profile.mjs) sampled three seconds
per mode at 1440×900, device scale 1, with a fresh headless Chrome profile.
Active cases ran EGD at 100×. Rates below count Cesium post-render callbacks
via the overlay clear, separately from browser animation callbacks. Each pair
shows the earlier Phase 9B build and the refined build. The last two columns
measure the refined worker.

| Mode | Cesium renders/s | Browser rAF/s | Worker turns/s | Progress notices/s |
| --- | ---: | ---: | ---: | ---: |
| Paused, settled | 0 → 0 | 60 → 60 | 0 | 0 |
| Playback, fixed camera | 17.3 → 17.3 | 60 → 60.2 | 50.9 | 17 |
| Continuous drag | 58.8 → 59.7 | 59.8 → 60 | 51.1 | 16.9 |
| Alternating wheel zoom | 38.2 → 39.9 | 59.9 → 60 | 50.4 | 16.8 |
| Inspector | 17 → 17 | 60 → 60 | 51 | 17 |
| Tracking HST | 29.3 → 30 | 60 → 60 | 50.6 | 17 |
| Event console | 17.3 → 17.3 | 60.3 → 60.2 | 50.9 | 17.3 |

The original 32 draws in 1.90 seconds counted fixed-camera playback renders.
A changing snapshot requests a frame. Camera motion can request additional
frames independently. During drag, projected marker coordinates changed on
58.8 → 59.7 frames/s and during zoom on 38.2 → 38.2. These are short renderer
samples, with satellite motion also active. Physical display presentation and
small differences between runs require separate measurements. The test-only
worker probe counts normal 16 ms playback callbacks, excluding immediate and
catch-up work. These turns advance logical time and can process multiple events.
The 20 Hz progress limit coalesces updates across turns.

The renderer reuses the surface textures and timeline canvas, updates path
geometry in time buckets and keeps marker projection independent of React.
Event history still arrives in incremental pages. The camera does not need a
faster worker or a continuous paused render loop.

| Cold preview measurement | Earlier | Refined |
| --- | ---: | ---: |
| Page navigation and resource transfers | 8.86 MiB | 5.29 MiB |
| Including observed worker loader and WASM | 9.04 MiB | 5.47 MiB |
| Entire production directory | 19,022,610 bytes | 18,376,474 bytes |

Resource Timing reported 9,291,418 → 5,551,587 page bytes plus 186,464 worker
bytes in both runs. These are browser estimates and may omit worker imports.
The full directory includes deferred position blocks and Cesium resources
that the opening scene does not fetch. In the production smoke run the first
ready scene took 916 ms. Page JS heap was 24.7 MB after load and 19.2 MB
after two completions, reset and explicit collection. GPU and worker memory
are separate.
