import assert from "node:assert/strict";
import { once } from "node:events";
import { Worker } from "node:worker_threads";
import { Experiment } from "../apps/wasm/runtime/experiment.mjs";
import { OrbitEngine } from "../apps/wasm/runtime/client.mjs";
import { nodeWorker } from "./orbit-node.mjs";
import { checked, read, policies } from "./wasm-checks.mjs";

const trace = read("traces/demo-24h.json");
const config = read("experiments/baseline.json");
const now = () => performance.now();
const started = now();
const { default: createOrbit } = await import("../build/wasm/orbit.mjs");
const module = await createOrbit();
const directInit = now() - started;
const { workload } = checked(module.generateWorkload(trace, config));
const spawning = now();
const thread = new Worker(new URL("./orbit-worker.mjs", import.meta.url));
await once(thread, "online");
const online = now();
const worker = await OrbitEngine.create({ workerFactory: () => nodeWorker(thread) });
console.log("cold ms", { directInit, online: online - spawning, onlineToReady: now() - online });

async function measure(policy) {
  const input = { trace, config, workload, policy };
  const samples = {};
  const released = [];
  for (let i = 0; i < 6; i++) {
    function record(key, time) {
      if (i) (samples[key] ??= []).push(time);
    }
    const start = now();
    const text = module.runOrbitalExperiment(trace, config, workload, policy);
    record("stateless", now() - start);
    const { timing_ms, result } = checked(text);
    record("statelessDispatch", timing_ms.execute);

    const direct = new Experiment(module);
    const load = now();
    const { horizon_us: end } = direct.load(input);
    const run = now();
    record("directLoad", run - load);
    while (!direct.advance(end, 32).finished) { /* same batch as the worker */ }
    record("directDispatch32", now() - run);
    const directFinish = now();
    const directReport = direct.query("getReport");
    record("directReport", now() - directFinish);
    record("directTotalIncludingReport", now() - load);
    assert.deepEqual(directReport, result);
    const workerLoad = now();
    await worker.loadExperiment(input);
    const advance = now();
    record("workerLoad", advance - workerLoad);
    await worker.advanceUntil(end);
    record("workerDispatch", now() - advance);
    const workerFinish = now();
    const report = await worker.getReport();
    record("workerReport", now() - workerFinish);
    record("workerTotalIncludingReport", now() - workerLoad);
    assert.deepEqual(report, result);

    const reset = now();
    await worker.reset();
    record("workerReset", now() - reset);
    direct.query("reset");
    const at = end / 2;
    while (direct.advance(at, 32).more) { /* stop at noon */ }
    await worker.advanceUntil(at);
    for (let j = 0; j < 5; j++) {
      const query = now();
      const snap = direct.query("getSnapshot");
      record("snapshotDirect", now() - query);
      const request = now();
      const { state, speed, lag_us, ...observed } = await worker.getSnapshot();
      record("snapshotWorker", now() - request);
      assert.deepEqual(snap, observed);
      record("snapshotBytes", Buffer.byteLength(JSON.stringify({ ...observed, state, speed, lag_us })));
      const ping = now();
      await worker.pause();
      record("pausedRoundTrip", now() - ping);
    }
    direct.destroy();
    released.push(module.memoryUsage().allocated);
  }
  const median = values => values.sort((a, b) => a - b)[Math.floor(values.length / 2)];
  console.log(policy, "warm median ms or bytes", Object.fromEntries(
    Object.entries(samples).map(([key, values]) => [key, median(values)])), { released });
}

try {
  for (const policy of policies) await measure(policy);
  console.log("linear memory bytes", module.memoryUsage());
} finally {
  const stop = now();
  await worker.destroy();
  console.log("worker destroy ms", now() - stop);
}
