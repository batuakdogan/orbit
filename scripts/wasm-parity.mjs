import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { mkdtempSync, rmSync } from "node:fs";
import createOrbit from "../build/wasm/orbit.mjs";
import { checked, native, parse, policies, read, scenarios } from "./wasm-checks.mjs";

const orbit = await createOrbit();
const temp = mkdtempSync("build/parity-");
const journal = temp + "/journal.jsonl";
const exportPath = temp + "/workload.json";
const sha = (bytes) => createHash("sha256").update(bytes).digest("hex");

function compare(actual, policy, ...files) {
  const reference = checked(native("orbit-reference", policy, "audit", ...files)).result;
  const { journal: events, ...science } = actual;
  assert.equal(events, read(journal), "CLI and WASM event histories differ");
  assert.equal(events, reference.journal, "replay event histories differ");
  assert.deepEqual(actual.tasks, reference.tasks);
  assert.deepEqual(actual.metrics, reference.metrics);
  assert.equal(actual.metrics.policy, policy);
  return science;
}

function analytical() {
  const arrivals = [[13003003, 6003003], [13003003, 7508007], [8003003, null]];
  for (const [i, name] of scenarios.entries()) {
    const path = "scenarios/" + name + ".json";
    for (const [j, policy] of policies.entries()) {
      const cli = parse(native("orbit", "simulate", "--scenario", path, "--policy", policy,
                               "--journal", journal, "--json"));
      const { result } = checked(orbit.runSyntheticScenario(read(path), policy, true));
      compare(result, policy, path);
      const [{ downlink_bytes, ...task }] = result.tasks;
      assert.deepEqual(task, cli.runs[0].tasks[0]);
      assert.equal(task.delivery_us, arrivals[i][j]);
      assert.equal(task.wasted_bytes, j === 0 ? 0 : [0, 524288, 512][i]);
      assert.equal(task.interruptions, Number(j === 1 && i !== 0));
      assert.equal(task.retries, Number(j === 1 && i === 1));
      assert.equal(downlink_bytes, task.delivery_us === null ? 512 : 1024);
      console.log(name, policy, task.executor, task.compute_finish_us, task.delivery_us,
                  task.deadline, task.status, task.inter_satellite_bytes);
    }
  }
}

function orbital(tracePath, configPath, frozen) {
  const trace = read(tracePath);
  const config = read(configPath);
  const args = ["--trace", tracePath, "--config", configPath];
  native("orbit", "workload", "generate", ...args, "--output", exportPath);
  const workload = read(exportPath);
  assert.equal(checked(orbit.generateWorkload(trace, config)).workload, workload,
               "workload bytes differ");
  if (frozen) {
    assert.equal(sha(trace), "51f6bc44a2b9d415e3a45ea048e1d95759c6e8801b5c9ab7c681ce244d4fab0e");
    assert.equal(sha(workload), "0e86ce0dc7987d876b6a84274fe634cdbe38a20cd07f878bd7ba2cc84e0458cc");
  }
  console.log(tracePath, "workload SHA-256", sha(workload));
  const expected = {};
  for (const policy of policies) {
    const cli = parse(native("orbit", "experiment", ...args, "--policy", policy,
                             "--journal", journal, "--json"));
    assert.equal(cli.workload_sha256, sha(workload));
    const { result } = checked(orbit.runOrbitalExperiment(trace, config, workload, policy, true));
    expected[policy] = compare(result, policy, tracePath, configPath, exportPath);
    assert.deepEqual(result.metrics, cli.runs[policy]);
    assert.deepEqual(checked(orbit.runOrbitalExperiment(trace, config, null, policy)).result,
                     expected[policy]);
    const m = result.metrics;
    if (frozen) {
      assert.deepEqual([cli.trace.catalog_ids.length, cli.trace.ground, cli.trace.inter_satellite,
                        cli.trace.horizon_us, cli.model.seed, m.submitted], [8, 32, 135, 86400000000, 42, 1000]);
      assert.deepEqual([m.delivered, m.on_time, m.offloaded, m.inter_satellite_bytes],
                       policy === "ecf" ? [972, 480, 18, 119713250] : [997, 611, 478, 3557957997]);
    } else {
      assert.equal(result.tasks[0].delivery_us, policy === "ecf" ? 13003003 : 6003003);
    }
    console.log(policy, m.delivered, m.on_time, m.inter_satellite_bytes, m.downlink_bytes,
                "events", m.events, "journal bytes", result.journal.length);
  }
  const before = orbit.memoryUsage();
  for (let i = 0; i < 10; ++i) {
    const policy = policies[i % 2];
    const { result } = checked(orbit.runOrbitalExperiment(trace, config, workload, policy));
    assert.deepEqual(result, expected[policy]);
    assert.equal(orbit.memoryUsage().allocated, before.allocated);
  }
  console.log("10 alternating runs matched", before, orbit.memoryUsage());
}

try {
  assert.ok(process.argv.length === 2 || (process.argv.length === 3 && process.argv[2] === "--frozen"));
  analytical();
  orbital("tests/fixtures/contacts.json", "tests/fixtures/config.json", false);
  if (process.argv[2] === "--frozen")
    orbital("traces/demo-24h.json", "experiments/baseline.json", true);
} finally {
  rmSync(temp, { recursive: true });
}
