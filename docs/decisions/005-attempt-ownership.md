# ADR 005 — Serialize result acceptance at the surviving controller

**Phase 7 decision.** A lost acknowledgement leaves the executor uncertain
whether ground accepted its output. A timeout also cannot establish that a
worker stopped processing.

The controller keeps one in-memory task record. Every assignment has a new
attempt ID bound to a registered worker and its incarnation. Invalidate that
binding before retrying. A new process must register over a new private socket.
SAT-A retains the original tile while recovery is possible.

Only the controller can commit delivery. It validates the binding and all
output bytes, then transitions to delivered on its single execution thread.
That transition precedes acknowledgement. A duplicate may be acknowledged
again without incrementing the success count.

This permits multiple physical executions and at most one accepted result
during the controller lifetime. Loss of the controller loses the record.
No durable deduplication, failover or guaranteed delivery is provided.
The [recovery experiments](../fault-tolerance.md) preserve the separate
[Phase 6 failure-detection path](004-native-runtime.md).
