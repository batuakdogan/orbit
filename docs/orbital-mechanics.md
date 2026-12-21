# Orbital preprocessing

ORBIT turns public general perturbations (GP) elements into predicted geometry.
The station and link limits are synthetic. These predictions establish neither
current telemetry nor operational connectivity. No C++ scheduler reads this trace yet.

## Freeze once, run offline

Use the [native environment](../README.md#native-setup) from the repository root.
This sample selects Hubble, ISS and six Sentinel spacecraft by mission and inclination
diversity, independently of scheduling outcomes. No operational status is inferred.

```sh
python -m orbital fetch --catalog-id 20580 --catalog-id 25544 --catalog-id 41335 \
  --catalog-id 42063 --catalog-id 42969 --catalog-id 43437 --catalog-id 60989 \
  --catalog-id 62261 --output data/selection.json
python -m orbital inspect --dataset data/selection.json
```

Only `fetch` requests data. It uses individual [CelesTrak CATNR queries](https://celestrak.org/NORAD/documentation/gp-data-formats.php)
with gzip requested and CSV transport per the [usage policy](https://celestrak.org/usage-policy.php).
The CLI serializes cache access, waits two seconds before requests, uses a 20 s socket
timeout, and reuses validated entries for two hours. It stops on non-200 responses,
including redirects, with no retries. Investigate errors before resuming. A failed
request triggers a local 15-minute pause. Each cache replacement is atomic. The
combined output changes only after all requested records validate.

Alternatively, if you already have an OMM-keyed GP JSON array, use
`python -m orbital freeze --input FILE --source ORIGIN --output data/selection.json`
with its local filename and actual source URL or identifier.

`orbit.gp.v1` preserves OMM-keyed fields, including per-object catalog ID, name when
available and UTC element epoch. Each record carries format, source and UTC retrieval
time (null for local import). The manifest adds software versions and a SHA-256 over
sorted compact JSON with a final LF, excluding `dataset_id` and `sha256`. The ID uses
the first 16 hex digits. This detects edits, without authenticating the source.
CelesTrak can omit the Earth, TEME, UTC and SGP4 labels. Conflicting labels fail.
The supported subset is public type-0 GP, epochs 1957–2056, IDs 1–339999 (the pinned
SGP4 Alpha-5 limit) and up to 20 objects. This is a subset of OMM fields.

Data products stay local under `data/` and `traces/`. The [Space-Track redistribution guidance](https://www.space-track.org/documentation)
addresses its own basic data. Redistribution of the CelesTrak snapshot was not established.
The offline tests read published verification files from the locked
[sgp4 distribution](https://pypi.org/project/sgp4/2.27/). No copy of those files
is shipped here. The terrestrial test cites the source for its numerical inputs.

## Reproduce the 24-hour run

Use the selection created above and save the chosen start with the dataset.
A fresh query returns newer elements. Exact replay of the reported measurements
requires the original, untracked snapshot and `start=2026-12-21T16:00:00Z`.
The default age gate rejects either endpoint more than seven days from any element
epoch. `--max-age-days` changes that heuristic. Element age alone cannot guarantee
position accuracy, especially after maneuvers.

```sh
start=$(date -u +%Y-%m-%dT%H:%M:%SZ)
python -m orbital position --dataset data/selection.json --at "$start"
python -m orbital passes --dataset data/selection.json --start "$start" --duration-hours 24
python -m orbital contacts --dataset data/selection.json --start "$start" \
  --config configs/orbital-demo.json --output traces/demo-24h.json
python -m orbital validate traces/demo-24h.json
python -m orbital contacts --dataset data/selection.json --start "$start" \
  --config configs/orbital-demo.json --step-s 7 --output traces/fine7.json
python -m orbital convergence traces/demo-24h.json traces/fine7.json
```

## Geometry and time

- [Python SGP4](https://pypi.org/project/sgp4/) uses WGS72 propagation constants and
  Brouwer mean elements. [Skyfield](https://rhodesmill.org/skyfield/earth-satellites.html)
  maps native TEME to geocentric celestial GCRS. Its [frame APIs](https://rhodesmill.org/skyfield/coordinates.html)
  produce ITRS positions and rotating-frame velocities, including the rotation term.
  `position` reports TEME and ITRS in m and m/s. Geometry always uses simultaneous ITRS vectors.
- Input times require an explicit UTC offset with at most six fractional digits.
  [Skyfield time](https://rhodesmill.org/skyfield/time.html) uses its bundled leap seconds
  and ΔT for UT1, with elapsed SI time on TT. No polar motion table, live Earth orientation
  updates or planetary ephemeris is loaded. Split observations crossing a known leap
  second. Leap-second literals are unsupported. Extrapolated Earth orientation adds uncertainty.
- The [demo station](../configs/orbital-demo.json) is at 41.0082° N, 28.9784° E,
  50 m ellipsoidal height. Project the station-relative vector into east, north and
  geodetic up. Elevation is `atan2(up, hypot(east,north))`. Azimuth is clockwise from
  north and null for a vertical ray. The mask is ≥10°, without refraction or terrain.
- For each symmetric pair, divide ITRS coordinates by the [WGS84](https://earth-info.nga.mil/?action=wgs84&dir=wgs84)
  semi-axes plus the clearance parameter. For normalized endpoints `p` and `p+d`,
  minimize radius at `clamp(-p·d / (d·d), 0, 1)`. Require radius ≥1 + 10⁻¹² to
  exclude tangency and roundoff. Added clearance expands axes approximately, without
  modeling a constant geodetic altitude. Default clearance is zero. Physical separation
  must be positive and ≤2,500 km. No terminal, throughput or payload model is applied.

## Search and trace contract

A shared grid uses batches of 512 epochs. Refine bracketed local extrema and both
end cells by ternary search to check for grazing passes and brief gaps. Bisect every
observed sign change to ≤1,000 µs, keeping the visible side at both ends. Clip to
the horizon and omit zero-width results. This assumes locally unimodal extrema.
Multiple crossings inside a cell can still be missed. Microseconds encode time,
not physical prediction accuracy. Limits are 48 hours, 20,000 grid intervals,
100,000 refinement epochs per link and 100,000 range samples overall.

`orbit.contacts.v1` carries dataset identity and digest, software, start UTC, ordered
catalog IDs, model constants and settings including station and horizon. `ground` and
`inter_satellite` are ordered by ID or ascending pair, then by start. Each interval is
`[start_us,end_us)` relative to start UTC with `duration_us`. Ground entries include
estimated peak elevation. Range samples include both boundaries and interior grid
ticks. The closing sample is for interpolation only. Round range upward to meters,
then delay upward to µs using `range_m × 10⁶ / 299792458`. Changing range between
samples can be nonlinear. No constant range or interpolation error bound is implied.
The validator checks structure, intervals, units and samples, without repropagating.
Generation UTC and runtime appear only on the console. Preserve the software versions
and frozen inputs for byte-level repeats on the same environment.

## Phase 5 integration constraints

- Map numeric NORAD IDs explicitly to A and B and the case-sensitive station ID
  to G. Require distinct satellites, reject unknown endpoints and keep the mapping
  identical across policy runs. A ground window permits a satellite-to-G downlink.
- Each sorted pair encodes symmetric geometry once. Select the A→B direction
  explicitly regardless of numeric order. Reverse service and shared radio capacity
  need separate modeling decisions. Supply positive synthetic bitrates per directed
  link outside the trace. Geometry carries no terminal capability.
- Preserve the UTC origin, signed 64-bit relative microseconds and half-open windows.
  Phase 3 requires serialization plus propagation to fit, including arrival at close.
  The closing sample never authorizes a start. Keep hidden outages separate.
- Phase 3 assumes one constant distance per contact. Specify how to bound or estimate
  range during transfer before integration. Never add the exported delay twice or
  split a physical window at sample ticks in a way that prevents crossing a tick.
  At 20 s spacing, linear midpoint estimates differed from direct propagation by up
  to 5.98 km on ground links and 94.47 km on pairs. These are sample errors, not bounds.

## Evidence

CelesTrak GP snapshot `gp-f5e5a9a82d544809` was retrieved 2026-12-21 15:11:03–24 UTC.
The eight element epochs spanned 2026-12-20 19:15:34 to 2026-12-21 06:20:12 UTC.
The 20 s trace took 2.224 s including validation and writing, used 226,584 bytes,
and matched an offline repeat byte for byte. Summed durations count overlapping links
separately (`total_us`). The union (`union_us`) counts time with at least one
open link in that group. At 20 s it was 13,862.270511 s for Istanbul and
38,234.286495 s for pairs. Boundaries were paired by link and overlapping intervals.

| Geometry | Windows at both steps | 20 s total (s) | 7 s total (s) | Largest boundary shift |
| --- | ---: | ---: | ---: | ---: |
| Istanbul | 32 | 14,111.665043 | 14,111.656498 | 732 µs |
| Satellite pairs | 135 | 53,319.360341 | 53,319.319342 | 733 µs |

Sentinel-1C (62261) passed the mask from 16:19:28.789 to 16:27:41.589 UTC on
December 21, peaking at 29.08°. Sixteen of 28 pairs had windows. No candidate
pair was available for 48,165.714 s in total. Grid separation extrema were
79.175–14,372.630 km at 20 s and 62.845–14,372.706 km at 7 s. Stable boundary
counts did not imply converged closest approaches.
An additional one-second scan using the same SGP4, separate sidereal rotation and
range tests recovered both window counts. One ground sample preceded the inward
opening by 120 µs. Shorter events could still go undetected.

Run `pytest -qs orbital/tests/test_science.py` for numerical checks.

- [Vallado et al., AIAA 2006-6753](https://celestrak.org/publications/AIAA/2006-6753/)
  cases 5, 4632 and 6251 supply 13, 5 and 25 TEME vectors in `tcppver.out`.
  All three TLE pairs and 43 time-tagged states matched the conference archive's
  `sgp4/cpp/testsgp4/TestSGP4` TLE and ephemeris files after converting seconds to
  minutes. The expected vectors are published outputs of the same algorithm family.
  Direct TLE propagation tolerances are 0.1 mm and 2 µm/s per component. The GP
  round trip at printed TLE epochs had maximum vector errors of 3.525 mm and
  1.746 µm/s (limits 30 mm and 30 µm/s for epoch conversion). Tests recover epochs
  from decimal day fractions to avoid rounding the reference instant through
  Skyfield's TLE constructor.
- A separately coded GMST rotation and angular-velocity correction share Skyfield
  UT1 and the same SGP4 input state. This consistency check gave residuals of
  5.36 µm and 9.97 µm/s (limits 10 mm and 100 µm/s).
- The [Appendix C example, p. 32](https://celestrak.org/publications/AIAA/2006-6753/AIAA-2006-6753-Rev3.pdf#page=32)
  instead supplies both TEME and ITRF states and the time offsets. Removing the
  published pole offsets to first order for the zero-pole model gave 8.47 cm and
  45.2 µm/s residuals. This checks the transformation without SGP4. The angular
  allowance of 3 milliarcseconds covers differences in sidereal conventions, including
  [kinematic terms](https://github.com/CelesTrak/fundamentals-of-astrodynamics/blob/main/software/python/src/valladopy/astro/time/sidereal.py).
  The velocity allowance includes the example's length-of-day adjustment.
- Skyfield `find_events` agreed within 0.218 s on all 64 demo boundaries. Topocentric
  `altaz` checks at midpass and ±0.1 s around each transition agreed. These cross-checks
  share propagation and time data. The verification fixture uses a one-second event
  tolerance. None of these tests measure physical tracking error.
