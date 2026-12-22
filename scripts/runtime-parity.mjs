import assert from "node:assert/strict";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import createOrbit from "../build/wasm/orbit.mjs";
import { Experiment } from "../apps/wasm/runtime/experiment.mjs";
import { checked, native, policies, read, scenarios } from "./wasm-checks.mjs";
import { createNodeEngine } from "./orbit-node.mjs";

assert.ok(process.argv.length === 2 || (process.argv.length === 3 && process.argv[2] === "--frozen"));
const module = await createOrbit();
const direct = new Experiment(module);
let completed;
const worker = await createNodeEngine({ onEvent(event) {
  if (event.type === "completed") completed?.resolve();
  if (event.type === "error") completed?.reject(event.error);
} });
const temp = mkdtempSync("build/runtime-");

async function check(files, input, fullDay = false) {
  for (const policy of policies) {
    const request = { ...input, policy, audit: true };
    const expected = checked(native("orbit-reference", policy, "audit", ...files)).result;
    const text = input.scenario ? module.runSyntheticScenario(input.scenario, policy, true) :
      module.runOrbitalExperiment(input.trace, input.config, input.workload, policy, true);
    assert.deepEqual(checked(text).result, expected);

    const { horizon_us: end } = direct.load(request);
    for (const budget of [1, 37]) {
      direct.query("reset");
      while (!direct.advance(end, budget).finished) { /* bounded dispatch */ }
      assert.deepEqual(direct.query("getReport"), expected);
    }

    await worker.loadExperiment(request);
    for (const stride of [3600000000, 7321987]) {
      let until = 0;
      do {
        until = Math.min(end, until + stride + (stride === 7321987 ? Math.floor(until / 3) : 0));
        const position = await worker.advanceUntil(until);
        assert.equal(position.cursor_us, until);
        assert.ok(position.now_us <= until);
      } while (until < end);
      assert.deepEqual(await worker.getReport(), expected);
      await worker.reset();
    }

    await worker.setPlaybackSpeed(1);
    await Promise.all([worker.start(), worker.pause()]);
    await worker.setPlaybackSpeed(3600);
    completed = Promise.withResolvers();
    const timeout = setTimeout(() => completed.reject(new Error("Playback timeout")), fullDay ? 90000 : 10000);
    try {
      await worker.resume();
      await completed.promise;
    } finally {
      clearTimeout(timeout);
    }
    assert.deepEqual(await worker.getMetrics(), expected.metrics);
    assert.deepEqual(await worker.getReport(), expected);
    const { delivered, on_time, events } = expected.metrics;
    console.log(files[0], policy, { delivered, on_time, events, journalBytes: expected.journal.length });
    // Read only at the end to exercise sub-snapshot transfers and every page.
    await worker.loadExperiment({ ...request, feed: true });
    await worker.advanceUntil(end);
    assert.deepEqual(await worker.getReport(), expected);
    const rows = [];
    const count = (await worker.getSnapshot()).event_count;
    while (rows.length < count) {
      const page = await worker.getEvents(rows.length, 256);
      assert.equal(page.dropped, 0);
      assert.ok(page.rows.length);
      rows.push(...page.rows);
    }
    const starts = new Map();
    const accepted = rows.filter(r => r.type === "downlink.accept");
    assert.equal(accepted.length, delivered);
    assert.equal(accepted.filter(r => !r.late).length, on_time);
    const journal = expected.journal.trim().split("\n").map(line => JSON.parse(line));
    const observed = journal.filter(r => r.outcome === "executed" && r.kind.includes(".downlink.accept."));
    assert.deepEqual(accepted.map(r => [r.id, r.at_us]), observed.map(r => [r.id, r.at_us]));
    let short = 0;
    for (const row of rows) {
      if (row.type === "downlink.start") starts.set(row.task, row.at_us);
      if (row.type === "downlink.accept") {
        assert.ok(starts.has(row.task));
        if (row.at_us - starts.get(row.task) < 100000) short++;
      }
    }
    console.log({ feedRows: count, downlinksUnder100ms: short });
  }
}

async function orbital(trace, config, fullDay) {
  const workload = temp + "/workload.json";
  native("orbit", "workload", "generate", "--trace", trace, "--config", config, "--output", workload);
  await check([trace, config, workload], {
    trace: read(trace), config: read(config), workload: read(workload),
  }, fullDay);
}

try {
  for (const name of scenarios) {
    const path = "scenarios/" + name + ".json";
    await check([path], { scenario: read(path) });
  }
  await orbital("tests/fixtures/contacts.json", "tests/fixtures/config.json", false);
  const faults = JSON.stringify([{ kind: "satellite", from: "11", to: "G",
    start_us: 1000000, end_us: 4000000, rate: 0 }]);
  const path = temp + "/faults.json";
  writeFileSync(path, faults);
  for (const policy of policies) {
    const files = ["tests/fixtures/contacts.json", "tests/fixtures/config.json", temp + "/workload.json"];
    const ref = checked(native("orbit-reference", policy, "audit", ...files, path)).result;
    const { horizon_us } = await worker.loadExperiment({ trace: read(files[0]), config: read(files[1]),
      workload: read(files[2]), faults, policy, audit: true, feed: true });
    await worker.advanceUntil(horizon_us);
    assert.deepEqual(await worker.getReport(), ref);
    assert.match(ref.journal, /fault\.1\.11\.G\.begin/);
  }
  if (process.argv[2] === "--frozen")
    await orbital("traces/demo-24h.json", "experiments/baseline.json", true);
} finally {
  direct.destroy();
  await worker.destroy();
  rmSync(temp, { recursive: true });
}
