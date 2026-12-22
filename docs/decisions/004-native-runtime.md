# ADR 004 — Supervise two local workers over private socket pairs

**Phase 6 decision.** [ADR 001](001-execution.md) separates logical time from
host time. This decision updates the first real workload and the treatment of
planned native outages in [ADR 002](002-delivery.md).

## Decision

Use `posix_spawn` for separate address spaces, observable exits and explicit
parent ownership. Give each worker one inherited Unix stream socket. A socket
pair needs no listener, name, shared directory or port. Keeping the broker and
ground verifier with the controller gives each modeled link a single forwarding
point. Workers cannot reach each other through their inherited sockets.

Choose 4×4 downsampling over the proposed histogram. It provides a spatially
verifiable 64 KiB result that exercises multi-frame downlink delivery. A scripted
outage pauses a live transfer at the current byte offset. The deterministic
experiments retain their whole-object retry model. A process exit ends the Phase 6 job. [ADR 005](005-attempt-ownership.md) adds separate recovery scenarios.

## Consequences

Use explicit placement to isolate the IPC path. ECF and EGD evaluate synthetic
compute slots, reservations and complete contact windows on a logical clock.
A future adapter could map a selected executor ID to a registered worker before
assignment, keeping predictions and measured durations in separate records.
The current image demo makes no policy or orbital accuracy comparison.

POSIX descriptors, process signals and host clocks stay in native targets.
The [portable libraries](003-portability.md) can be built independently.
A browser would need its own execution and transport facilities. The [WASM build](../webassembly.md)
excludes the native process layer.
