# ADR 002 — Schedule for ground delivery using frozen orbital inputs

**Accepted in Phase 0. Implementation starts with synthetic inputs in Phase 3.**

## Context

A satellite can finish a task early and then wait through a long gap in ground coverage.
The experiment must isolate the value of anticipating that gap.

## Decision

Start with two satellites and one designated ground station. A task originates at A.
It runs locally or uses one A-to-B input hop. The executor stores the result until a
direct downlink is feasible. Count success when the destination accepts the complete
result. Acceptance exactly at the deadline is on time. Preserve late and pending outcomes.

Use one non-preemptive compute slot per satellite, FIFO queues and memory admission.
A whole object must fit within a contact including serialization and propagation.
An interruption consumes transmitted capacity and requires a full retry.
The initial proposal used a grayscale histogram. [ADR 004](004-native-runtime.md)
updates the native workload and planned outage behavior. The simulation retains full retries.

- **Earliest Compute Finish (ECF)** minimizes input availability, queueing and execution
  time combined.
- **Earliest Ground Delivery (EGD)** projects the same computation and then selects the
  earliest feasible arrival at the required ground station.

Both policies receive the same observable state, predicted contacts and committed queues.
Assume a centralized scheduler with immediate current state initially. Keep future
unannounced failures and future submissions private to the environment. Freeze workload,
failure schedule and starting conditions across policy comparisons.

## Orbital evidence

Preprocess a saved [CelesTrak GP JSON](https://celestrak.org/NORAD/documentation/gp-data-formats.php)
snapshot offline in Python with Skyfield, SGP4 and NumPy. Preserve source, digest,
per-object epoch, dependency versions and time and Earth-orientation inputs. Validate
against [published SGP4 cases](https://celestrak.org/publications/AIAA/2006-6753/) and
independently check frame transformations.

Transform native TEME states into Earth-fixed ITRS positions and velocities in meters
and meters per second. Use WGS84 ground coordinates, configurable elevation masks and
ellipsoidal Earth obstruction. Keep source elements, inferred geometric visibility and
synthetic radio capabilities separate. Public elements do not establish real-time
telemetry or operational links.

## Consequences

The C++ engine can reuse the same versioned contact plan offline without embedding
Python. Report on-time acceptance and incomplete tasks alongside latency and transferred
bytes. Include an unexpectedly lost downlink that can make EGD perform worse. Initial
claims apply only to the declared geometry, resource profiles and control assumptions.
