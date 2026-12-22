// Opt-in private frozen-day regression. Only compact observations go to stdout.
import assert from "node:assert/strict";
import { mkdtempSync, writeFileSync, rmSync } from "node:fs";
import { createNodeEngine } from "./orbit-node.mjs";
import { native, checked, read } from "./wasm-checks.mjs";

const tracePath = "traces/demo-24h.json",
    trace = read(tracePath);
const cfg = JSON.parse(read("experiments/baseline.json"));
const dir = mkdtempSync("build/paired-");
const engine = await createNodeEngine();
const find = (run) => run.tasks.find((t) => t.id === "T921");
const outcome = (run) => [run.metrics.delivered, run.metrics.on_time];
const fault = (kind, start_us, end_us, from = "41335", to = "ISTANBUL") => ({
    kind,
    start_us,
    end_us,
    from,
    to,
    rate: 0,
});
async function pair(label, config = cfg, changes = []) {
    const faults = JSON.stringify(changes);
    await engine.loadExperiment({
        trace,
        config: JSON.stringify(config),
        policy: "egd",
        faults,
        feed: true,
    });
    const result = await engine.getComparison();
    const { ecf, egd, worker_ms, workload_sha256 } = result;
    assert.deepEqual(
        ecf.tasks.map((t) => [t.id, t.submission_us, t.source, t.deadline_us]),
        egd.tasks.map((t) => [t.id, t.submission_us, t.source, t.deadline_us]),
    );
    console.log(
        label,
        Math.round(worker_ms),
        workload_sha256,
        outcome(ecf),
        outcome(egd),
        egd.metrics.inter_satellite_bytes,
        egd.metrics.interruptions,
        egd.tasks.filter((t) => t.assignments > 1).length,
        find(egd)?.delivery_us,
    );
    if (changes.length) {
        const files = [dir + "/config.json", dir + "/tasks.json", dir + "/faults.json"];
        writeFileSync(files[0], JSON.stringify(config));
        writeFileSync(files[2], faults);
        native(
            "orbit",
            "workload",
            "generate",
            "--trace",
            tracePath,
            "--config",
            files[0],
            "--output",
            files[1],
        );
        for (const policy of ["ecf", "egd"]) {
            const ref = checked(native("orbit-reference", policy, "audit", tracePath, ...files)).result;
            await engine.loadExperiment({
                trace,
                config: JSON.stringify(config),
                policy,
                faults,
                audit: true,
                feed: true,
            });
            await engine.advanceUntil(cfg.horizon_us);
            const report = await engine.getReport();
            assert.deepEqual(report.metrics, ref.metrics);
            assert.ok(report.journal === ref.journal);
            assert.deepEqual(report.tasks, ref.tasks);
            assert.deepEqual(result[policy].metrics, report.metrics);
        }
    }
    return result;
}
try {
    const baseline = await pair("Baseline");
    assert.deepEqual(outcome(baseline.ecf), [972, 480]);
    assert.deepEqual(outcome(baseline.egd), [997, 611]);
    const t = find(baseline.egd),
        a = find(baseline.ecf);
    console.log("T921", JSON.stringify(t), a.executor, a.compute_finish_us, a.delivery_us);
    assert.deepEqual(
        [
            t.source,
            t.executor,
            a.executor,
            t.submission_us,
            t.input_bytes,
            t.compute_finish_us,
            t.delivery_us,
            t.deadline_us,
            a.delivery_us,
        ],
        [
            "62261",
            "41335",
            "62261",
            5526685569,
            21840060,
            7886954679,
            13099612724,
            19926685569,
            44235102244,
        ],
    );
    const input = t.history.find((x) => x.action === "Input started").at;
    assert.equal(input, 7855739134);
    for (const [label, config] of [
        [
            "Limited",
            { ...cfg, communication: { ...cfg.communication, pair_bps: 1000000, ground_bps: 500000 } },
        ],
        ["Mixed", { ...cfg, rates_units_s: [50, 100, 200, 400] }],
    ]) {
        const x = await pair(label, config);
        assert.equal(x.workload_sha256, baseline.workload_sha256);
    }
    const link = await pair("Link", cfg, [
        fault("link", input + 500000, input + 30500000, t.source, t.executor),
    ]);
    assert.ok(find(link.egd).interruptions > 0);
    console.log(
        "Link T921",
        JSON.stringify(find(link.egd).history),
        find(link.egd).wasted_bytes,
        find(link.egd).retransmitted_bytes,
    );
    const at = t.compute_start_us + 1000000;
    const unavailable = await pair("Executor", cfg, [fault("satellite", at, at + 300000000)]);
    const reassigned = find(unavailable.egd);
    console.log("Reassigned", JSON.stringify(reassigned.history));
    assert.equal(reassigned.assignments, 2);
    assert.equal(reassigned.accepted_results, 1);
    const blocked = await pair("No restoration", cfg, [
        fault("satellite", at, null),
        fault("satellite", at, null, t.source),
    ]);
    assert.equal(find(blocked.egd).delivery_us, null);
} finally {
    await engine.destroy();
    rmSync(dir, { recursive: true, force: true });
}
