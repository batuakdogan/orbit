// Verify the packaged public demo against the independent native invocation.
import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, readdirSync, rmSync } from "node:fs";
import { example } from "../apps/mission/src/research.ts";
import { createNodeEngine } from "./orbit-node.mjs";
import { checked, native, policies, read } from "./wasm-checks.mjs";

const root = "build/mission-dist/bundles/";
const { key } = JSON.parse(read(root + "version.json"));
assert.deepEqual(readdirSync(root).sort(), [key, "version.json"]);
const dir = root + key + "/";
const manifest = JSON.parse(read(dir + "display.json"));
assert.equal(manifest.synthetic_elements, true);
assert.equal(manifest.dataset_id, "gp-35defcd0c6e79346");
assert.equal(manifest.satellites.length, 8);
const original = readFileSync("build/public-display/positions.bin");
const stride = 8 + 24 * manifest.satellites.length;
let offset = 0;
for (const [i, block] of manifest.blocks.entries()) {
    const chunk = readFileSync(dir + "positions-" + i + ".bin");
    assert.equal(chunk.length, block.rows * stride);
    assert.ok(chunk.equals(original.subarray(offset, offset + chunk.length)));
    offset += chunk.length - stride;
}
assert.equal(offset + stride, original.length);

const trace = dir + "contacts.json";
const config = dir + "config.json";
assert.equal(read(config), read("experiments/baseline.json"));
assert.equal(read(trace), read("build/public-trace.json"));
const input = { trace: read(trace), config: read(config), feed: true, audit: true };
const engine = await createNodeEngine();
const temp = mkdtempSync("build/public-parity-");
try {
    const tasks = temp + "/tasks.json";
    native("orbit", "workload", "generate", "--trace", trace, "--config", config, "--output", tasks);
    await engine.loadExperiment({ ...input, policy: "egd" });
    const pair = await engine.getComparison();
    for (const policy of policies) {
        const ref = checked(native("orbit-reference", policy, "audit", trace, config, tasks)).result;
        await engine.loadExperiment({ ...input, policy });
        await engine.advanceUntil(manifest.horizon_us);
        const report = await engine.getReport();
        assert.ok(report.journal === ref.journal, policy + " journal mismatch");
        assert.deepEqual(report.tasks, ref.tasks);
        assert.deepEqual(report.metrics, ref.metrics);
        assert.deepEqual(pair[policy].metrics, ref.metrics);
        const { delivered, on_time } = ref.metrics;
        assert.deepEqual([delivered, on_time], policy === "ecf" ? [850, 530] : [931, 849]);
        console.log(policy, delivered, on_time);
    }
    const task = example(pair);
    assert.equal(task.id, "T921");
    const local = pair.ecf.tasks.find((t) => t.id === task.id);
    assert.equal(local.delivery_us - task.delivery_us, 3806855733);
    assert.equal(task.deadline, "missed");
    assert.equal(pair.matched.egd_later, 210);
} finally {
    await engine.destroy();
    rmSync(temp, { recursive: true });
}
