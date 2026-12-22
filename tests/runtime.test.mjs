import assert from "node:assert/strict";
import { test } from "node:test";
import { Worker } from "node:worker_threads";
import createOrbit from "../build/wasm/orbit.mjs";
import { OrbitEngine } from "../apps/wasm/runtime/client.mjs";
import { PlaybackClock } from "../apps/wasm/runtime/clock.mjs";
import { EventFeed, Experiment } from "../apps/wasm/runtime/experiment.mjs";
import { createRuntime } from "../apps/wasm/runtime/runtime.mjs";
import { createNodeEngine, nodeWorker } from "../scripts/orbit-node.mjs";
import { read } from "../scripts/wasm-checks.mjs";

const scenario = read("scenarios/nominal.json");
const nominal = { scenario, policy: "egd" };
const orbital = { trace: read("tests/fixtures/contacts.json"),
  config: read("tests/fixtures/config.json"), policy: "egd" };
const end = 20000000;
const rejects = (promise, code = "InvalidRuntimeState") => assert.rejects(promise, { code });

async function engine(t, options) {
  const client = await createNodeEngine(options);
  t.after(() => client.destroy());
  return client;
}

test("paged feed observes executed events, retries, reset and replacement", async t => {
  const orbit = await engine(t, { snapshotHz: 0 });
  const retry = { ...nominal, scenario: read("scenarios/input-interruption.json"), audit: true };
  await orbit.loadExperiment(retry);
  await rejects(orbit.getEvents());
  await orbit.advanceUntil(end);
  const reference = await orbit.getReport();
  await orbit.loadExperiment({ ...retry, feed: true });
  await orbit.advanceUntil(end);
  assert.deepEqual(await orbit.getReport(), reference);
  const page = await orbit.getEvents(0, 4);
  assert.equal(page.next, 4);
  assert.equal(page.dropped, 0);
  const rows = [...page.rows, ...(await orbit.getEvents(page.next)).rows];
  assert.equal(rows.length, (await orbit.getSnapshot()).event_count);
  assert.deepEqual(rows.map(r => r.type), ["submit", "assign", "input.start", "input.interrupt",
    "input.start", "input.arrive", "compute.start", "compute.finish", "downlink.start", "downlink.accept"]);
  assert.deepEqual(rows.filter(r => r.type.startsWith("input.")).map(r => r.attempt), [1, 1, 2, 2]);
  assert.equal(rows[1].to, "B");
  assert.equal(rows.at(-1).to, "G");
  assert.equal(rows.at(-1).late, false);
  assert.deepEqual(rows.map(r => r.index), rows.map((_, i) => i + 1));
  assert.equal(new Set(rows.map(r => r.id)).size, rows.length);
  assert.ok(rows.every((r, i) => i === 0 || r.at_us >= rows[i - 1].at_us));
  for (const args of [[0, 0], [0, 257], [-1], [rows.length + 1]])
    await rejects(orbit.getEvents(...args), "InvalidPayload");
  await rejects(orbit.loadExperiment({ ...orbital, trace: "{}", feed: true }), "InvalidTrace");
  assert.deepEqual(await orbit.getEvents(0, 4), page);
  const reset = orbit.reset();
  await rejects(orbit.getEvents(), "StaleGeneration");
  await reset;
  assert.equal((await orbit.getEvents()).total, 0);
  await orbit.advanceUntil(end);
  assert.deepEqual((await orbit.getEvents()).rows, rows);
  await orbit.loadExperiment({ ...nominal, policy: "ecf", feed: true });
  assert.equal((await orbit.getEvents()).total, 0);
  await orbit.advanceUntil(end);
  const late = (await orbit.getEvents()).rows;
  assert.equal(late.at(-1).late, true);
  assert.equal(late.at(-1).from, "A");
  assert.equal(late.filter(r => r.type === "deadline.missed").length, 1);
  assert.ok(!(await orbit.getReport()).journal);
});

test("a late event reader sees overflow and precise cursors without duplicated records", () => {
  const feed = new EventFeed([["T", "A", "G", 1, 1, 2]]);
  for (let i = 0; i < 16390; i++)
    feed.append(JSON.stringify({ kind: "task.T.submit", id: i, outcome: "executed", at_us: i }) + "\n");
  const first = feed.page(0, 3);
  assert.equal(first.dropped, 6);
  assert.equal(first.next, 9);
  assert.deepEqual(first.rows.map(r => r.id), [6, 7, 8]);
  assert.equal(feed.page(first.next, 1).rows[0].id, 9);
  assert.equal(feed.page(16390, 1).rows.length, 0);
});

test("clock uses one origin, exact large offsets, speed changes, stalls and horizon clipping", () => {
  const clock = new PlaybackClock();
  const start = 9007199254740993n;
  for (const speed of [1, 10, 60, 100, 600, 1000, 3600]) {
    clock.speed = speed;
    clock.anchor(start, start + 10000000000n, 1);
    for (let i = 0; i < 1000; i++) clock.target(1 + i / 3000);
    assert.equal(clock.target(1001), start + BigInt(speed) * 1000000n);
    clock.change(10, 1001);
    assert.equal(clock.target(1011), start + BigInt(speed) * 1000000n + 100000n);
    assert.equal(clock.target(1e9), start + 10000000000n);
  }
});

test("owned objects release sessions and survive growth in another instance", async () => {
  const a = await createOrbit(), b = await createOrbit();
  const second = new Experiment(b);
  second.load(orbital);
  const initial = second.query("getSnapshot");
  const baseline = a.memoryUsage().allocated;
  for (let i = 0; i < 30; i++) {
    const active = new Experiment(a);
    active.load({ ...nominal, policy: i % 2 ? "egd" : "ecf" });
    for (let reset = 0; reset < 3; reset++) {
      assert.equal(active.query("reset").events, 0);
      active.advance(end, 256);
      assert.equal(active.query("getMetrics").on_time, i % 2);
    }
    active.destroy();
    active.destroy();
    assert.throws(() => active.query("getSnapshot"), { code: "ExperimentDestroyed" });
    assert.equal(a.memoryUsage().allocated, baseline);
  }
  const before = a.memoryUsage().capacity;
  a.runOrbitalExperiment("[" + "0,".repeat(460000) + "0]", orbital.config, null, "egd");
  assert.ok(a.memoryUsage().capacity > before);
  assert.deepEqual(second.query("getSnapshot"), initial);
  second.destroy();
});

test("actual worker protocol rejects malformed, duplicate, future and stale requests", async t => {
  const worker = new Worker(new URL("../scripts/orbit-worker.mjs", import.meta.url));
  t.after(() => worker.terminate());
  function request(message) {
    return new Promise(resolve => {
      function listener(data) {
        if (data.type === "response") {
          worker.off("message", listener);
          resolve(data);
        }
      }
      worker.on("message", listener);
      worker.postMessage(message);
    });
  }
  const base = { v: 1, generation: 0, id: 1, op: "initialize", payload: { snapshotHz: 10 } };
  assert.equal((await request(null)).error.code, "UnsupportedProtocol");
  assert.equal((await request({ ...base, v: 2 })).error.code, "UnsupportedProtocol");
  assert.ok((await request(base)).ok);
  assert.equal((await request(base)).error.code, "DuplicateRequest");
  for (const [index, [override, code]] of [
    [{ op: "unknown" }, "UnknownOperation"],
    [{ generation: 1 }, "StaleGeneration"],
    [{ op: "getMetrics" }, "InvalidPayload"],
    [{ op: "loadExperiment", payload: nominal }, undefined],
    [{ op: "step", payload: { count: 2 } }, "StaleGeneration"],
  ].entries()) {
    const response = await request({ ...base, ...override, id: index + 2 });
    assert.equal(response.error?.code, code);
  }
});

test("commands during initialization fail safely and loader failure is actionable", async () => {
  const messages = [];
  const loader = Promise.withResolvers();
  const receive = createRuntime(message => messages.push(message), () => loader.promise);
  const init = receive({ v: 1, generation: 0, id: 1, op: "initialize", payload: { snapshotHz: 0 } });
  await receive({ v: 1, generation: 0, id: 2, op: "start", payload: {} });
  assert.equal(messages.at(-1).error.code, "InvalidRuntimeState");
  loader.reject(new Error("missing binary"));
  await init;
  assert.equal(messages.at(-1).error.code, "ModuleInitializationFailed");
  assert.match(messages.at(-1).error.message, /orbit.wasm/);
  await rejects(OrbitEngine.create({ workerFactory() { throw new Error(); } }), "ModuleInitializationFailed");
});

test("live snapshot, transfer serialization, propagation, FIFO and phase boundaries", async t => {
  const orbit = await engine(t);
  assert.equal(orbit.state, "Ready");
  await rejects(orbit.initialize());
  await rejects(orbit.start());
  await orbit.loadExperiment(nominal);
  const initial = await orbit.getSnapshot();
  assert.equal(initial.unsubmitted, 1);
  assert.equal(initial.submitted, 0);
  assert.equal(initial.satellites[0].utilization, null);
  await rejects(orbit.getTask("T1"), "UnknownTask");
  await rejects(orbit.getSatellite("Z"), "UnknownSatellite");
  await rejects(orbit.getReport());
  await orbit.pause();
  assert.equal((await orbit.step()).events, 1);
  await orbit.step();
  assert.equal((await orbit.getTask("T1")).executor, null);
  await orbit.advanceUntil(0);
  const [task, satellite, snapshot, metrics] = await Promise.all([
    orbit.getTask("T1"), orbit.getSatellite("B"), orbit.getSnapshot(), orbit.getMetrics(),
  ]);
  assert.equal(task.executor, "B");
  assert.deepEqual(satellite.fifo, ["T1"]);
  assert.equal(satellite.queued, 1);
  assert.equal(satellite.active_task, null);
  assert.equal(snapshot.transfers[0].arrival_us, 1005004);
  assert.equal(metrics.latency_us.mean, null);
  assert.equal(metrics.pending, 1);
  assert.equal(metrics.failed, 0);
  const half = await orbit.advanceUntil(500000);
  assert.equal(half.now_us, 0);
  assert.equal(half.cursor_us, 500000);
  assert.equal((await orbit.getActiveTransfers())[0].serialized_bytes, 524288);
  await orbit.advanceUntil(1000001);
  assert.equal((await orbit.getActiveTransfers())[0].serialized_bytes, 1048576);
  await orbit.advanceUntil(1005004);
  assert.deepEqual(await orbit.getActiveTransfers(), []);
  assert.equal((await orbit.getSatellite("B")).active_task, "T1");
  await orbit.advanceUntil(6000000);
  assert.equal((await orbit.getSatellite("A")).contacts.length, 0);
  assert.equal((await orbit.getSnapshot()).station.accepted, 0);
  await orbit.advanceUntil(6003003);
  assert.equal((await orbit.getSnapshot()).station.accepted, 1);
  await orbit.advanceUntil(end);
  await rejects(orbit.resume());
  await orbit.reset();
  assert.deepEqual(await orbit.getSnapshot(), initial);
});

test("earlier failures remain hidden, interrupted attempts restart and exhaustion is terminal", async t => {
  const orbit = await engine(t);
  const input = JSON.parse(read("scenarios/input-interruption.json"));
  input.outages = [100000, 300000, 500000].map(start_us =>
    ({ source: "A", destination: "B", start_us, end_us: start_us + 100000 }));
  await orbit.loadExperiment({ ...nominal, scenario: JSON.stringify(input) });
  await orbit.advanceUntil(99999);
  assert.equal((await orbit.getSnapshot()).contacts[0].disrupted, false);
  await orbit.advanceUntil(100000);
  assert.deepEqual(await orbit.getActiveTransfers(), []);
  assert.equal((await orbit.getSnapshot()).contacts[0].disrupted, true);
  await orbit.advanceUntil(200000);
  assert.equal((await orbit.getActiveTransfers())[0].serialized_bytes, 0);
  await orbit.advanceUntil(500000);
  assert.equal((await orbit.getMetrics()).failed, 1);
  assert.equal((await orbit.getMetrics()).pending, 0);
  await orbit.loadExperiment({ ...nominal, policy: "ecf" });
  await orbit.advanceUntil(10000000);
  assert.equal((await orbit.getMetrics()).deadlines_missed, 1);
  assert.equal((await orbit.getMetrics()).pending, 1);
  await orbit.advanceUntil(13003003);
  assert.equal((await orbit.getMetrics()).late, 1);
});

test("invalid inputs preserve the running experiment, reset and replacement invalidate stale work", async t => {
  const orbit = await engine(t);
  await orbit.loadExperiment(nominal);
  for (const time of [-1, end + 1, 1.1, 2 ** 53, 1n << 63n])
    await rejects(orbit.advanceUntil(time), "InvalidTimestamp");
  await orbit.advanceUntil(1);
  await rejects(orbit.advanceUntil(0), "InvalidTimestamp");
  await orbit.start();
  await rejects(orbit.step());
  await rejects(orbit.advanceUntil(end));
  await rejects(orbit.setPlaybackSpeed(0), "InvalidPayload");
  await rejects(orbit.loadExperiment({ ...nominal, policy: "other" }), "UnknownPolicy");
  await rejects(orbit.loadExperiment({ ...orbital, trace: "{}" }), "InvalidTrace");
  await rejects(orbit.loadExperiment({ ...orbital, workload: "[]" }), "InvalidExperiment");
  assert.equal(orbit.generation, 1);
  assert.equal(orbit.state, "Running");
  const reset = orbit.reset();
  await rejects(orbit.step(), "StaleGeneration");
  await reset;
  assert.equal(orbit.generation, 2);
  assert.equal((await orbit.getMetrics()).events, 0);
  await orbit.start();
  await orbit.loadExperiment({ ...nominal, policy: "ecf" });
  assert.equal(orbit.state, "Paused");
  assert.equal((await orbit.getMetrics()).policy, "ecf");
  assert.equal((await orbit.getSnapshot()).events, 0);
});

test("transferred replay bytes detach, reset retains immutable inputs and 64-bit ticks", async t => {
  const orbit = await engine(t);
  const module = await createOrbit();
  const config = orbital.config.replace('"seed": 42', '"seed": 18446744073709551615');
  const { workload } = JSON.parse(module.generateWorkload(orbital.trace, config));
  const bytes = new TextEncoder().encode(workload.replace('"T1"', '"replay"')).buffer;
  await orbit.loadExperiment({ ...orbital, config, workload: bytes });
  assert.equal(bytes.byteLength, 0);
  await orbit.reset();
  await orbit.advanceUntil(0);
  assert.equal((await orbit.getTask("replay")).source, "11");
  const offset = 2n ** 53n;
  const shifted = scenario.replace(/("(?:horizon|submission|deadline|start|end)_us":\s*)(\d+)/g,
    (_, key, value) => key + (BigInt(value) + offset));
  await orbit.loadExperiment({ ...nominal, scenario: shifted });
  await orbit.advanceUntil(offset + 6003003n);
  assert.equal((await orbit.getTask("T1")).delivery_us, offset + 6003003n);
});

test("a delayed timer catches up in bounded turns, with one unacknowledged snapshot", async t => {
  const events = [];
  const module = await createOrbit();
  const receive = createRuntime(message => events.push(message), async () => module);
  let now = 0, id = 0;
  t.mock.method(performance, "now", () => now);
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const send = (op, payload = {}) =>
    receive({ v: 1, generation: op === "initialize" || op === "loadExperiment" ? 0 : 1,
      id: ++id, op, payload });
  const updates = () => events.filter(message => message.type === "progress");
  await send("initialize", { snapshotHz: 10 });
  await send("loadExperiment", { ...orbital, config: orbital.config.replace('"count": 1', '"count": 300') });
  await send("start");
  now = 500;
  t.mock.timers.tick(0);
  const [update] = updates();
  assert.ok(update.result.lag_us > 0);
  assert.ok(update.result.events <= 256);
  now = 600;
  t.mock.timers.tick(16);
  assert.equal(updates().length, 1);
  await send("ack", { sequence: update.sequence });
  t.mock.timers.tick(16);
  assert.equal(updates().length, 2);
  await send("pause");
  const paused = events.at(-1).result;
  now += 30000;
  t.mock.timers.tick(30000);
  await send("getSnapshot");
  assert.equal(events.at(-1).result.cursor_us, paused.cursor_us);
  await send("destroy");
});

test("multiple workers, bounded snapshot requests, pause/resume, speed and completion", async t => {
  const completed = Promise.withResolvers();
  const a = await engine(t, { onEvent: event => {
    if (event.type === "completed") completed.resolve(event);
  } });
  const b = await engine(t);
  await Promise.all([a.loadExperiment(nominal), b.loadExperiment(orbital)]);
  const snapshot = a.getSnapshot();
  await rejects(a.getSnapshot(), "Busy");
  await snapshot;
  await a.start();
  await a.setPlaybackSpeed(10);
  await a.pause();
  await a.setPlaybackSpeed(3600);
  await a.resume();
  assert.equal((await completed.promise).state, "Completed");
  assert.equal((await b.getSnapshot()).events, 0);
  assert.equal((await a.getTask("T1")).delivery_us, 6003003);
  assert.equal((await a.getReport()).journal, undefined);
});

test("a replacement response cannot be overwritten by stale replies or progress", async t => {
  const transport = nodeWorker();
  const register = transport.addEventListener;
  transport.addEventListener = (type, listener) => {
    if (type !== "message") return register(type, listener);
    register(type, ({ data }) => {
      if (data.type === "response" && data.id === 3) {
        listener({ data: { ...data, generation: 0, state: "Completed" } });
        listener({ data: { ...data, type: "progress", generation: 0, state: "Running" } });
      }
      listener({ data });
    });
  };
  const orbit = await OrbitEngine.create({ workerFactory: () => transport });
  t.after(() => orbit.destroy());
  await orbit.loadExperiment(nominal);
  await rejects(orbit.getSnapshot(), "StaleGeneration");
  assert.equal(orbit.state, "Paused");
  assert.equal(orbit.generation, 1);
  assert.equal((await orbit.getSnapshot()).events, 0);
});

test("destroy while running rejects pending work, is idempotent and prevents reuse", async () => {
  const orbit = await createNodeEngine();
  await orbit.loadExperiment(nominal);
  await orbit.start();
  const pending = [orbit.getMetrics(), orbit.getSnapshot(), orbit.getTask("T1")];
  const release = orbit.destroy();
  await Promise.all(pending.map(p => rejects(p, "ExperimentDestroyed")));
  await Promise.all([release, orbit.destroy()]);
  assert.equal(orbit.state, "Destroyed");
  await rejects(orbit.start(), "ExperimentDestroyed");
});

test("abrupt worker exit rejects an outstanding initialization", async () => {
  const worker = new Worker(new URL("../scripts/orbit-worker.mjs", import.meta.url));
  const orbit = new OrbitEngine({ workerFactory: () => nodeWorker(worker) });
  const pending = rejects(orbit.initialize(), "WorkerTerminated");
  await worker.terminate();
  await pending;
  assert.equal(orbit.state, "Error");
  await orbit.destroy();
});

test("overflow during a callback reports a fatal simulation error and releases the worker", async t => {
  const failure = Promise.withResolvers();
  const orbit = await engine(t, { onEvent: event => {
    if (event.type === "error") failure.resolve(event.error);
  } });
  const input = JSON.parse(scenario);
  input.contacts = [];
  input.compute_rate_units_per_second.A = 1;
  input.tasks[0].work_units = 9000000000000;
  input.tasks.push({ ...input.tasks[0], id: "other" });
  await orbit.loadExperiment({ ...nominal, scenario: JSON.stringify(input) });
  await rejects(orbit.advanceUntil(end), "InternalSimulationError");
  assert.equal(orbit.state, "Error");
  assert.equal((await failure.promise).code, "InternalSimulationError");
  assert.equal(orbit.state, "Error");
  await rejects(orbit.reset(), "WorkerTerminated");
});

test("a manual advance can be interrupted between batches without leaving a timer", async t => {
  const messages = [];
  const module = await createOrbit();
  const receive = createRuntime(message => messages.push(message), async () => module);
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const send = (id, generation, op, payload = {}) => receive({ v: 1, id, generation, op, payload });
  await send(1, 0, "initialize", { snapshotHz: 0 });
  await send(2, 0, "loadExperiment", { ...orbital, config: orbital.config.replace('"count": 1', '"count": 300') });
  await send(3, 1, "advanceUntil", { until: end });
  assert.equal(messages.at(-1).state, "Advancing");
  await send(4, 1, "reset");
  assert.equal(messages.find(m => m.id === 3).error.code, "Interrupted");
  t.mock.timers.tick(10000);
  await send(5, 2, "getSnapshot");
  assert.equal(messages.at(-1).result.events, 0);
  await send(6, 2, "destroy");
});

test("all playback speeds produce the same complete report after a delayed timer", async t => {
  const module = await createOrbit();
  const scenario = read("scenarios/input-interruption.json");
  const expected = JSON.parse(module.runSyntheticScenario(scenario, "egd", true)).result;
  const messages = [];
  const receive = createRuntime(message => messages.push(message), async () => module);
  let now = 0, id = 0, generation = 0;
  t.mock.method(performance, "now", () => now);
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const send = (op, payload = {}) => receive({ v: 1, id: ++id, generation, op, payload });
  await send("initialize", { snapshotHz: 0 });
  await send("loadExperiment", { scenario, policy: "egd", audit: true });
  generation++;
  for (const speed of [1, 10, 60, 100, 600, 1000, 3600]) {
    await send("setPlaybackSpeed", { speed });
    await send("start");
    now += Math.ceil(end / (speed * 1000));
    t.mock.timers.tick(1);
    assert.equal(messages.at(-1).type, "completed");
    await send("getReport");
    assert.deepEqual(messages.at(-1).result, expected);
    await send("reset");
    generation++;
  }
  await send("destroy");
});

test("destroy wins over either outcome of asynchronous initialization", async () => {
  for (const fail of [false, true]) {
    const loader = Promise.withResolvers();
    const messages = [];
    const receive = createRuntime(message => messages.push(message), () => loader.promise);
    const init = receive({ v: 1, generation: 0, id: 1, op: "initialize", payload: { snapshotHz: 0 } });
    await receive({ v: 1, generation: 0, id: 2, op: "destroy", payload: {} });
    if (fail) loader.reject(new Error("late failure"));
    else loader.resolve(await createOrbit());
    await init;
    assert.equal(messages.at(-1).state, "Destroyed");
    assert.equal(messages.find(m => m.id === 1).error.code, "ExperimentDestroyed");
    assert.ok(!messages.some(m => m.type === "error"));
  }
  const orbit = new OrbitEngine({ workerFactory: nodeWorker });
  const rejected = rejects(orbit.initialize(), "ExperimentDestroyed");
  await Promise.all([orbit.destroy(), rejected]);
  assert.equal(orbit.state, "Destroyed");
});

test("pause interrupts an inclusive advance and resume preserves its partial work", async t => {
  const module = await createOrbit();
  const config = orbital.config.replace('"count": 1', '"count": 300');
  const expected = JSON.parse(module.runOrbitalExperiment(orbital.trace, config, null, "egd", true));
  assert.equal(expected.ok, true);
  const messages = [];
  const receive = createRuntime(message => messages.push(message), async () => module);
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const send = (id, generation, op, payload = {}) => receive({ v: 1, id, generation, op, payload });
  await send(1, 0, "initialize", { snapshotHz: 10 });
  await send(2, 0, "loadExperiment", { ...orbital, config, audit: true });
  await send(3, 1, "advanceUntil", { until: end });
  await send(4, 1, "pause");
  assert.equal(messages.find(m => m.id === 3).error.code, "Interrupted");
  const { events } = messages.at(-1).result;
  assert.ok(events > 0 && events <= 256);
  t.mock.timers.tick(5000);
  await send(5, 1, "getSnapshot");
  assert.equal(messages.at(-1).result.events, events);
  await send(6, 1, "advanceUntil", { until: end });
  t.mock.timers.tick(5000);
  await send(7, 1, "getReport");
  assert.deepEqual(messages.at(-1).result, expected.result);
  await send(8, 1, "destroy");
});

test("isolated comparison reuses one workload and never advances the observed session", async t => {
  const client = await engine(t);
  await client.loadExperiment({ ...nominal, feed: true });
  assert.deepEqual((await client.getStudy()).tasks, []);
  const result = await client.getComparison();
  assert.equal(result.matched.both, 1);
  assert.equal(result.matched.matched_egd_minus_ecf_us.mean, -7000000);
  assert.equal(result.ecf.metrics.on_time, 0);
  assert.equal(result.egd.metrics.on_time, 1);
  assert.equal(result.egd.tasks[0].decisions[0].executor, "B");
  const winner = result.egd.tasks[0].decisions[0].candidates.find(c => c.node === "B");
  assert.deepEqual([winner.input, winner.start, winner.finish, winner.ground, winner.delivery],
    [1005004, 1005004, 4005004, 5000000, 6003003]);
  assert.equal(result.ecf.tasks[0].executor, "A");
  assert.deepEqual((await client.getStudy()).tasks, []);
  await client.advanceUntil(1005004);
  const task = (await client.getStudy()).tasks[0];
  assert.equal(task.delivery_us, null);
  assert.equal(task.compute_finish_us, null);
  assert.deepEqual(task.history.map(m => m.at), [0, 0, 0, 1005004, 1005004]);
  assert.equal(task.decisions[0].executor, task.executor);
});

test("regeneration preserves paired task identity across resource changes", async t => {
  const client = await engine(t);
  const cfg = { ...JSON.parse(orbital.config), count: 6, cutoff_us: 1000000 };
  async function compare(settings) {
    await client.loadExperiment({ ...orbital, config: JSON.stringify(settings), feed: true });
    return client.getComparison();
  }
  const first = await compare(cfg);
  const identity = ({ id, source, submission_us, deadline_us, input_bytes, output_bytes, work_units }) =>
    [id, source, submission_us, deadline_us, input_bytes, output_bytes, work_units];
  assert.deepEqual(first.ecf.tasks.map(identity), first.egd.tasks.map(identity));
  const again = await compare(cfg);
  assert.deepEqual(first.egd, again.egd);
  assert.equal(first.workload_sha256, again.workload_sha256);
  const faster = await compare({ ...cfg, rates_units_s: [30, 20] });
  assert.equal(first.workload_sha256, faster.workload_sha256);
  assert.notEqual(first.ecf.tasks[0].compute_finish_us, faster.ecf.tasks[0].compute_finish_us);
  const changed = await compare({ ...cfg, seed: 7 });
  assert.notDeepEqual(first.ecf.tasks.map(identity), changed.ecf.tasks.map(identity));
  assert.notEqual(first.workload_sha256, changed.workload_sha256);
});

test("absolute faults survive reset, keep nominal references and stay hidden before injection", async t => {
  const client = await engine(t);
  const outage = { kind: "satellite", from: "B", to: "G", start_us: 2000000, end_us: 4500000, rate: 0 };
  const run = { ...nominal, feed: true, audit: true, faults: JSON.stringify([outage]) };
  await client.loadExperiment(run);
  await client.advanceUntil(1999999);
  assert.deepEqual((await client.getSnapshot()).active_faults, []);
  assert.equal((await client.getTask("T1")).executor, "B");
  const result = await client.getComparison();
  assert.equal(result.nominal.egd.on_time, 1);
  assert.equal(result.egd.metrics.on_time, 0);
  assert.equal(result.egd.tasks[0].assignments, 2);
  assert.equal(result.egd.tasks[0].accepted_results, 1);
  assert.equal(result.egd.metrics.processors.B.busy_us, 994996);
  await client.advanceUntil(2000000);
  assert.deepEqual((await client.getSnapshot()).active_faults, [1]);
  assert.equal((await client.getTask("T1")).executor, "A");
  await client.advanceUntil(end);
  const events = (await client.getEvents()).rows;
  assert.deepEqual(events.filter(e => e.type.startsWith("fault.")).map(e => e.at_us), [2000000, 4500000]);
  assert.equal(events.find(e => e.type === "replacement").to, "A");
  const first = await client.getReport();
  await client.reset();
  await client.advanceUntil(end);
  assert.deepEqual(await client.getReport(), first);
  for (const changes of [[outage, outage], [{ ...outage, from: "C" }],
    [{ ...outage, start_us: 4500001 }], [{ ...outage, kind: "bandwidth", rate: 1000000 }]]) {
    await rejects(client.loadExperiment({ ...run, faults: JSON.stringify(changes) }), "InvalidExperiment");
    assert.deepEqual(await client.getReport(), first);
  }
});
