# ORBIT v0.1.0 · proposed release

This draft follows the version in [CMake](../CMakeLists.txt). No tag or GitHub
release has been created.

## What ships

- Run deterministic ECF and EGD simulations in the native CLI or in a browser
  worker using the same C++20 engine. Compare JSON reports and event journals.
- Propagate eight fictional spacecraft with SGP4 and model ground visibility
  over Istanbul and line of sight between pairs for 24 hours.
- Use [Mission Control](https://orbit-mission-control-taupe.vercel.app/) to
  explore six presets, inspect decisions, replay transfers, inject modeled
  outages and export paired outcomes. The globe now finishes loading its
  imagery even when playback stays paused.
- Exercise local worker crashes, stale submissions, duplicate results and
  bounded retries with [native recovery scenarios](fault-tolerance.md).

## Reproduction and limits

The [public experiment](build.md#public-experiment) uses seed 42. Of 1,000 tasks,
ECF delivered 850 and met 530 deadlines. EGD delivered 931 and met 849,
using 13.07 times as many crosslink bytes. With short deadlines ECF met
ten more deadlines. The [native and WASM check](../scripts/public-parity.mjs)
compares per-task results, metrics and journal bytes.

The [research run](orbital-scheduling.md) uses separate local data excluded from
distribution. Geometry predicts opportunities. Resources, communication and
faults are modeled. Native recovery is limited to one surviving controller.
See [asset credits and redistribution](mission-control.md#imagery-and-redistribution).
The project has no source license.
