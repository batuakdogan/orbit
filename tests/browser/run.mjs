import { OrbitEngine } from "../../apps/wasm/runtime/client.mjs";

const now = () => performance.now();
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const policies = ["ecf", "egd"];
const end = 20_000_000;
const encoder = new TextEncoder();
const stats = {};
const errors = [];
window.addEventListener("unhandledrejection", event => errors.push(String(event.reason)));
window.addEventListener("error", event => errors.push(event.message));

function check(ok, message) {
  if (!ok) throw new Error(message);
}

function same(a, b, path = "result") {
  if (a === b) return;
  check(a && b && typeof a === "object" && typeof b === "object" &&
    Array.isArray(a) === Array.isArray(b) && Object.keys(a).length === Object.keys(b).length,
    "Mismatch at " + path);
  for (const key of Object.keys(b)) same(a[key], b[key], path + "." + key);
}

async function rejects(promise, code) {
  try {
    await promise;
  } catch (error) {
    if (error.code === code) return;
    throw error;
  }
  throw new Error("Expected " + code);
}

async function get(name) {
  const response = await fetch(name + ".json");
  check(response.ok, "Missing input " + name);
  return response.text();
}

async function sha(text) {
  const digest = await crypto.subtle.digest("SHA-256", encoder.encode(text));
  return Array.from(new Uint8Array(digest), b => b.toString(16).padStart(2, "0")).join("");
}

async function compare(orbit, expected) {
  const { journal, tasks, metrics } = await orbit.getReport();
  same(tasks, expected.tasks, "tasks");
  same(metrics, expected.metrics, "metrics");
  same(await orbit.getMetrics(), metrics);
  check(await sha(journal) === expected.journalHash, "Journal differs");
  return { delivered: metrics.delivered, onTime: metrics.on_time, events: metrics.events };
}

function probe(info, query = "") {
  const worker = new Worker(new URL("./probe.mjs" + query, import.meta.url), { type: "module" });
  worker.addEventListener("message", ({ data }) => {
    if (data.probe) info[data.state] = data.probe;
    if (data.snapshotMs !== undefined) info.snapshotMs = data.snapshotMs;
  });
  return worker;
}

async function analytical(orbit, scenario) {
  const cases = { nominal: [13003003, 6003003], "input-interruption": [13003003, 7508007],
    "downlink-failure": [8003003, null] };
  stats.analytical = {};
  for (const [name, arrivals] of Object.entries(cases)) {
    const input = name === "nominal" ? scenario : await get(name);
    for (const [i, policy] of policies.entries()) {
      await orbit.loadExperiment({ scenario: input, policy, audit: true });
      same((await orbit.step()).events, 1);
      same((await orbit.step(2)).events, 3);
      await orbit.advanceUntil(end);
      await compare(orbit, JSON.parse(await get(name + "-" + policy)));
      const row = await orbit.getTask("T1");
      same(row.delivery_us, arrivals[i]);
      stats.analytical[name + "-" + policy] = row.delivery_us;
    }
  }
}

async function controls(orbit, scenario, notifications) {
  const input = { scenario, policy: "egd" };
  const bytes = encoder.encode(scenario).buffer;
  await orbit.loadExperiment({ ...input, scenario: bytes });
  same(bytes.byteLength, 0);
  const initial = await orbit.getSnapshot();
  same([initial.policy, initial.events, initial.submitted], ["egd", 0, 0]);
  await rejects(orbit.getTask("T1"), "UnknownTask");
  await rejects(orbit.getSatellite("X"), "UnknownSatellite");
  await rejects(orbit.advanceUntil(-1), "InvalidTimestamp");
  await rejects(orbit.advanceUntil(end + 1), "InvalidTimestamp");
  await rejects(orbit.loadExperiment({ ...input, policy: "invalid" }), "UnknownPolicy");
  await rejects(orbit.loadExperiment({ ...input, scenario: "{" }), "InvalidExperiment");
  await rejects(orbit.loadExperiment({ ...input, scenario: scenario.replace('"version": 1', '"version": 2') }),
    "InvalidExperiment");
  same(await orbit.getSnapshot(), initial);
  await orbit.advanceUntil(500000);
  const [transfer] = await orbit.getActiveTransfers();
  same([transfer.source, transfer.destination, transfer.serialized_bytes], ["A", "B", 524288]);
  same((await orbit.getMetrics()).inter_satellite_bytes, 524288);
  same((await orbit.getSatellite("B")).queued, 1);
  await orbit.advanceUntil(1005004);
  same(await orbit.getActiveTransfers(), []);
  same((await orbit.getSatellite("B")).active_task, "T1");
  await orbit.advanceUntil(6003003);
  same((await orbit.getSnapshot()).station.accepted, 1);
  const reset = orbit.reset();
  await rejects(orbit.getMetrics(), "StaleGeneration");
  await reset;
  same(await orbit.getSnapshot(), initial);

  // A longer observation interval keeps fast playback active during control checks.
  const extended = scenario.replace('"horizon_us": 20000000', '"horizon_us": 86400000000');
  await orbit.loadExperiment({ ...input, scenario: extended });
  await orbit.start();
  let cursor = 0;
  const pauses = [];
  for (const speed of [1, 10, 100, 1000, 3600]) {
    const change = await orbit.setPlaybackSpeed(speed);
    check(change.cursor_us >= cursor && change.speed === speed, "Playback discontinuity");
    // Wait for observed progress, without a frame-rate or timer-precision requirement.
    for (let i = 0; i < 100; i++) {
      await delay(20);
      if ((await orbit.getSnapshot()).cursor_us > cursor) break;
    }
    const start = now();
    const paused = await orbit.pause();
    pauses.push(now() - start);
    check(paused.cursor_us > cursor, "Playback did not advance");
    cursor = paused.cursor_us;
    await delay(35);
    same((await orbit.getSnapshot()).cursor_us, cursor);
    same((await orbit.resume()).cursor_us, cursor);
  }
  check(notifications.some(e => e.type === "progress" && e.result.satellites), "No live snapshot");
  stats.pauseMs = median(pauses);
  await orbit.reset();
  await delay(35);
  same((await orbit.getSnapshot()).events, 0);
  await orbit.loadExperiment({ ...input, audit: true });
  await orbit.start();
  for (let i = 0; orbit.state !== "Completed" && i < 100; i++) await delay(20);
  same(orbit.state, "Completed");
  await compare(orbit, JSON.parse(await get("nominal-egd")));
  const offset = 2n ** 53n;
  const shifted = scenario.replace(/("(?:horizon|submission|deadline|start|end)_us":\s*)(\d+)/g,
    (_, key, value) => key + (BigInt(value) + offset));
  await orbit.loadExperiment({ ...input, scenario: shifted });
  await orbit.advanceUntil(offset + 6003003n);
  same((await orbit.getTask("T1")).delivery_us, offset + 6003003n);
}

// Web Worker termination outside the public API need not dispatch an error event.
// Exercise the real request timeout in parallel with the remaining checks.
async function abruptExit(scenario) {
  let worker;
  const orbit = await OrbitEngine.create({ workerFactory() {
    worker = new Worker(new URL("../../apps/wasm/runtime/worker.mjs", import.meta.url), { type: "module" });
    return worker;
  } });
  try {
    await orbit.loadExperiment({ scenario, policy: "egd" });
    const pending = rejects(orbit.getSnapshot(), "WorkerTerminated");
    worker.terminate();
    const start = now();
    await pending;
    same(orbit.state, "Error");
    stats.exitDetectionMs = now() - start;
  } finally {
    await orbit.destroy();
  }
}

async function lifetime(scenario, other) {
  const released = [];
  const initial = await other.getSnapshot();
  for (let i = 0; i < 20; i++) {
    const info = {};
    const orbit = await OrbitEngine.create({ workerFactory: () => probe(info) });
    try {
      await orbit.loadExperiment({ scenario, policy: policies[i % 2] });
      await orbit.advanceUntil(end);
      same((await orbit.getMetrics()).on_time, i % 2);
      await orbit.reset();
      await orbit.start();
      const pending = rejects(orbit.getSnapshot(), "ExperimentDestroyed");
      await Promise.all([orbit.destroy(), pending]);
    } finally {
      await orbit.destroy();
    }
    same(orbit.state, "Destroyed");
    check(info.Destroyed, "Missing delete acknowledgement");
    released.push(info.Destroyed.memory);
  }
  same(await other.getSnapshot(), initial);
  same(new Set(released.map(x => x.allocated)).size, 1);
  stats.lifetime = { cycles: released.length, allocated: [...new Set(released.map(x => x.allocated))],
    capacity: [...new Set(released.map(x => x.capacity))] };
  const starting = new OrbitEngine();
  await Promise.all([rejects(starting.initialize(), "ExperimentDestroyed"), starting.destroy()]);
}

function median(samples) {
  const values = samples.toSorted((a, b) => a - b);
  return Number(values[Math.floor(values.length / 2)].toFixed(3));
}

async function benchmark(input, expected) {
  const info = {}, timings = {}, gaps = [], long = [];
  const start = now();
  const orbit = await OrbitEngine.create({ workerFactory: () => probe(info) });
  const initMs = now() - start;
  const supported = PerformanceObserver.supportedEntryTypes.includes("longtask");
  const observer = new PerformanceObserver(list => long.push(...list.getEntries()));
  if (supported) observer.observe({ type: "longtask" });
  try {
    for (let round = 0; round < 6; round++) {
      for (const policy of policies) {
        const samples = timings[policy] ??= {};
        function record(key, duration) {
          if (round) (samples[key] ??= []).push(duration);
        }
        const load = now();
        const { horizon_us } = await orbit.loadExperiment({ ...input, policy });
        const dispatch = now();
        record("load", dispatch - load);
        let previous = dispatch;
        const pulse = setInterval(() => {
          const at = now();
          gaps.push(at - previous);
          previous = at;
        }, 5);
        try {
          await orbit.advanceUntil(horizon_us);
        } finally {
          clearInterval(pulse);
        }
        const finish = now();
        gaps.push(finish - previous);
        record("advance", finish - dispatch);
        const report = await orbit.getReport();
        const stop = now();
        record("report", stop - finish);
        record("total", stop - load);
        same(report.tasks, expected[policy].tasks);
        same(report.metrics, expected[policy].metrics);
        const reset = now();
        await orbit.reset();
        record("reset", now() - reset);
        await orbit.advanceUntil(horizon_us / 2);
        for (let j = 0; j < 5; j++) {
          const query = now();
          const snapshot = await orbit.getSnapshot();
          record("snapshotRTT", now() - query);
          record("snapshotWorker", info.snapshotMs);
          record("snapshotBytes", encoder.encode(JSON.stringify(snapshot)).length);
          const ping = now();
          await orbit.pause();
          record("pauseRTT", now() - ping);
        }
      }
    }
    for (const samples of Object.values(timings))
      for (const key of Object.keys(samples)) samples[key] = median(samples[key]);
    check(gaps.length > 12, "No main-thread timer ran during the advances");
  } finally {
    await orbit.destroy();
    long.push(...observer.takeRecords());
    observer.disconnect();
  }
  stats.performance = { initMs, timings, timerTicks: gaps.length - 12, maxGapMs: Math.max(...gaps),
    longTasks: supported ? long.length : null, memory: info.Destroyed };
}

async function orbital(orbit, name) {
  const { hash, ...input } = JSON.parse(await get(name));
  same(await sha(input.workload), hash);
  const workload = JSON.parse(input.workload).tasks;
  const trace = JSON.parse(input.trace);
  const expected = {};
  stats[name] = { hash };
  for (const policy of policies) {
    expected[policy] = JSON.parse(await get(name + "-" + policy));
    const { horizon_us } = await orbit.loadExperiment({ ...input, policy, audit: true });
    const samples = [];
    if (name === "frozen") {
      const interrupted = rejects(orbit.advanceUntil(horizon_us), "Interrupted");
      const paused = await orbit.pause();
      await interrupted;
      check(paused.events > 0 && !paused.finished, "Pause did not interrupt a long advance");
      await orbit.reset();
      same((await orbit.getSnapshot()).events, 0);
    }
    for (const at of name === "fixture" ? [0, 500000, 6003003, end] :
      [0, 1, 6, 12, 18, 24].map(h => h * 3600000000)) {
      await orbit.advanceUntil(at);
      const s = await orbit.getSnapshot();
      const m = await orbit.getMetrics();
      same([s.cursor_us, s.horizon_us, s.policy, s.satellites.length],
        [at, horizon_us, policy, trace.catalog_ids.length]);
      same(s.submitted, workload.filter(t => t.submission_us <= at).length);
      const future = workload.find(t => t.submission_us > at);
      if (future) await rejects(orbit.getTask(future.id), "UnknownTask");
      for (const key of ["computed", "delivered", "on_time", "late", "events"]) same(s[key], m[key]);
      same(s.station.accepted, m.delivered);
      const tasks = expected[policy].tasks;
      same(s.computed, tasks.filter(t => (t.compute_finish_us ?? Infinity) <= at).length);
      same(s.delivered, tasks.filter(t => (t.delivery_us ?? Infinity) <= at).length);
      same(s.deadlines_missed, s.late + workload.filter((t, i) => t.deadline_us <= at &&
        (expected[policy].tasks[i].delivery_us ?? Infinity) > at).length);
      const visible = [...trace.ground, ...trace.inter_satellite]
        .filter(w => w.start_us <= at && at < w.end_us)
        .map(w => (w.pair ?? [w.catalog_id, trace.settings.station.id]).join("/")).sort();
      same(s.contacts.map(c => c.first + "/" + c.second).sort(), visible);
      for (const t of s.transfers)
        check(t.start_us <= at && at < t.arrival_us && t.serialized_bytes <= t.payload_bytes,
          "Transfer outside its active interval");
      for (const sat of s.satellites) {
        same(sat.utilization, at ? sat.busy_us / at : null);
        const busy = tasks.filter(t => t.executor === sat.id && t.compute_start_us !== null)
          .reduce((sum, t) => sum + Math.max(0, Math.min(at, t.compute_finish_us ?? at) - t.compute_start_us), 0);
        same(sat.busy_us, busy, "historical CPU time " + sat.id);
        const active = tasks.find(t => t.executor === sat.id && t.compute_start_us !== null &&
          t.compute_start_us <= at && (t.compute_finish_us ?? Infinity) > at);
        same(sat.active_task, active?.id ?? null);
        if (sat.active_task) same((await orbit.getTask(sat.active_task)).executor, sat.id);
      }
      samples.push([s.submitted, s.computed, s.delivered]);
    }
    stats[name][policy] = { ...await compare(orbit, expected[policy]), samples };
  }
  if (name === "frozen") await benchmark(input, expected);
}

async function run() {
  if (["/missing/", "/invalid/"].includes(location.pathname)) {
    const options = location.pathname === "/invalid/" ? { workerFactory: () => probe({}, "?bad-path") } : {};
    await rejects(OrbitEngine.create(options), "ModuleInitializationFailed");
    await delay(20);
    same(errors, []);
    return { expectedFailure: "ModuleInitializationFailed" };
  }
  const notifications = [];
  const started = now();
  const orbit = await OrbitEngine.create({ onEvent: event => notifications.push(event) });
  stats.coldMs = now() - started;
  try {
    const scenario = await get("nominal");
    await analytical(orbit, scenario);
    await orbital(orbit, "fixture");
    if (location.pathname === "/") {
      await controls(orbit, scenario, notifications);
      await lifetime(scenario, orbit);
      if (location.search === "?frozen")
        await Promise.all([abruptExit(scenario), orbital(orbit, "frozen")]);
    }
  } finally {
    await orbit.destroy();
  }
  await delay(20);
  same(errors, []);
  return stats;
}

function output(report) {
  document.querySelector("#result").textContent = JSON.stringify(report);
  console.log("ORBIT_RESULT " + JSON.stringify(report));
}
run().then(result => output({ ok: true, ...result }), error => output({ ok: false, error: error.stack }));
