import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import createOrbit from "../build/wasm/orbit.mjs";
import { checked, parse, policies, read, scenarios } from "./wasm-checks.mjs";

const a = await createOrbit();
const b = await createOrbit({
  locateFile: (name) => fileURLToPath(new URL("../build/wasm/" + name, import.meta.url)),
});
assert.ok(a.HEAPU8.buffer instanceof ArrayBuffer);
assert.notEqual(a.HEAPU8.buffer, b.HEAPU8.buffer);
assert.deepEqual(a.getInfo(), {
  version: read("CMakeLists.txt").match(/project\(orbit VERSION ([\d.]+)/)[1],
  scenario: 1, trace: "orbit.contacts.v1", configuration: "orbit.experiment.v1",
  workload: "orbit.workload.v1",
});

const inputs = scenarios.map((name) => read("scenarios/" + name + ".json"));
const [nominal] = inputs;
const config = read("tests/fixtures/config.json");
const trace = read("tests/fixtures/contacts.json");
const run = (text, policy = "egd") => a.runSyntheticScenario(text, policy);
const orbital = (t, c, w = null) => a.runOrbitalExperiment(t, c, w, "egd");
const reference = checked(run(nominal)).result;
assert.equal(reference.tasks[0].delivery_us, 6003003);
const baseline = a.memoryUsage();
let rejected = 0;
function reject(text, location, category) {
  const response = parse(text);
  assert.equal(a.memoryUsage().allocated, baseline.allocated);
  assert.equal(response.ok, false);
  assert.equal(response.error.location, location);
  assert.ok(response.error.message && response.error.category);
  if (category) assert.equal(response.error.category, category);
  assert.deepEqual(checked(run(nominal)).result, reference);
  rejected++;
}

reject(run(""), "scenario", "input");
reject(run("["), "scenario", "json");
reject(run(nominal + "\0{}"), "scenario");
reject(run(nominal.replace('"version": 1', '"version": 2')), "scenario");
reject(run(nominal, "unknown"), "policy", "policy");
reject(run("é".repeat(131073)), "scenario", "limit");
reject(run(nominal.replace("20000000", "9223372036854775808")), "scenario");
reject(run(nominal.replace("20000000", "-1")), "scenario");
reject(run(nominal.replace('"work_units": 6', '"work_units": 9223372036854775807')), "scenario", "overflow");
reject(orbital("", config), "trace");
reject(orbital("{}", config), "trace");
reject(orbital(trace.replace("contacts.v1", "contacts.v2"), config), "trace");
reject(orbital(trace.replace(/"range_m": \d+/, '"range_m": 0'), config), "trace");
reject(orbital(trace, config.replace('"count": 1', '"count": 4294967297')), "configuration");
reject(orbital(trace, config.replace('"count": 1', '"count": 2049')), "configuration", "limit");
reject(orbital(trace, config.replace('"seed": 42', '"seed": 18446744073709551616')), "configuration");
reject(orbital(trace, config, "{}"), "workload");
reject(orbital(trace, config, ""), "workload");
reject(orbital(" ".repeat(1048577), config), "trace", "limit");

for (const value of [9007199254740991n, 9007199254740993n, 9223372036854775807n]) {
  const result = checked(run(nominal.replace("20000000", String(value)))).result;
  assert.equal(BigInt(result.metrics.now_us), value);
}
// Shift every event beyond Number precision, including a nonrepresentable delivery.
const shift = 9007199254740992n;
const shifted = nominal.replace(/("(?:horizon|submission|deadline|start|end)_us":\s*)(\d+)/g,
  (_, key, value) => key + (BigInt(value) + shift));
const late = checked(run(shifted)).result.tasks[0];
assert.equal(late.compute_finish_us, shift + 4005004n);
assert.equal(late.delivery_us, shift + 6003003n);
assert.equal(late.latency_us, 6003003);

const high = config.replace('"seed": 42', '"seed": 18446744073709551615');
const { workload } = checked(a.generateWorkload(trace, high));
assert.equal(parse(workload).seed, 18446744073709551615n);
assert.deepEqual(checked(orbital(trace, high, workload)).result, checked(orbital(trace, high)).result);

// A generated workload alone cannot expose a binding that ignores replay input.
const replay = workload.replace('"T1"', '"replayed"');
const retained = orbital(trace, high, replay);
assert.equal(checked(retained).result.tasks[0].id, "replayed");

const other = nominal.replace('"T1"', '"other"');
const outcomes = inputs.map((input) => policies.map((p) => checked(run(input, p)).result));
for (let i = 0; i < 100; ++i) {
  const j = i % 3;
  assert.deepEqual(checked(run(inputs[j], policies[i % 2])).result, outcomes[j][i % 2]);
  assert.equal(checked(b.runSyntheticScenario(other, "ecf")).result.tasks[0].id, "other");
}
assert.equal(a.memoryUsage().allocated, baseline.allocated);
const second = b.memoryUsage();
const oldBuffer = a.HEAPU8.buffer;
// Force allocator growth during a rejected DOM parse and then reuse both instances.
reject(orbital("[" + "{},".repeat(180000) + "{}]", config), "trace", "limit");
reject(orbital("[" + "0,".repeat(460000) + "0]", config), "trace", "validation");
assert.ok(a.memoryUsage().capacity > baseline.capacity);
assert.notEqual(a.HEAPU8.buffer, oldBuffer);
assert.deepEqual(checked(orbital(trace, high, replay)).result, checked(retained).result);
assert.equal(a.memoryUsage().allocated, baseline.allocated);
assert.deepEqual(b.memoryUsage(), second);
assert.deepEqual(checked(b.runSyntheticScenario(nominal, "egd")).result, reference);
console.log({ version: a.getInfo().version, rejected, repeatsPerInstance: 100, baseline,
              afterGrowth: a.memoryUsage(), independent: b.memoryUsage() });
