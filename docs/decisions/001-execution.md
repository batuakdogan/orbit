# ADR 001 — Separate simulation from worker execution

**Accepted in Phase 0. Implementation starts in Phase 2.**

## Context

A scheduling comparison needs repeatable inputs and ordering. An actual process finishes
when the host operating system and processor allow it to finish. Using its wall-clock
completion to advance simulation time would make the experiment depend on host load.

## Decision

The C++20 simulator will have one writer of authoritative state and a discrete-event
queue. Use checked integer microseconds elapsed from a documented UTC start. Advance
directly to the next event. Order ties by event phase and a monotonic sequence number.

At each time, commit existing completions before closures and failures, then recoveries
and openings, submissions, deadlines, scheduling and observations. A transfer may finish
exactly at contact close. A new transfer cannot start there. Use generation identifiers
to invalidate canceled completions. Record stable ordering, seeds and state transitions.

The real runtime will use two independent local C++ worker processes, a monotonic host
clock and private Unix-domain socket pairs. A coordinator-owned broker will gate all
application payloads. Management channels cannot convey inputs or results. Computation
may continue while a link is unavailable. A planned outage alone cannot establish a crash.

Use a short scripted outage for the worker demonstration and frozen orbital contacts for
the policy benchmark. Share task definitions, policy logic and event vocabulary. Give
each runtime its own clock, transfer progress and resource accounting.

## Consequences

Simulation reruns must reproduce canonical logical events. Worker journals can reconstruct
observed outcomes, while OS interleavings and timings may vary. Keep their performance
reports separate. Bound retries and accept at most one verified result per task within
a surviving coordinator run. Duplicate physical execution remains possible.
