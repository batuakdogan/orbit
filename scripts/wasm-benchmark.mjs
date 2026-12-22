import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { gzipSync } from "node:zlib";
import { checked, native, policies, read } from "./wasm-checks.mjs";

const files = process.argv.slice(2);
assert.ok(files.length === 0 || files.length === 2, "supply trace and configuration together");
const [tracePath, configPath] = files.length ? files : ["traces/demo-24h.json", "experiments/baseline.json"];
const trace = read(tracePath);
const config = read(configPath);
const temp = mkdtempSync("build/measure-");
const path = temp + "/workload.json";
const sizes = ["wasm", "mjs"].map((type) => {
  const bytes = readFileSync("build/wasm/orbit." + type);
  return { type, bytes: bytes.length, gzip: gzipSync(bytes, { level: 9 }).length };
});

function times(samples) {
  const result = {};
  for (const key of ["prepare", "execute", "report", "total"]) {
    const series = samples.map(s => key === "total" ? s.prepare + s.execute + s.report : s[key])
      .sort((a, b) => a - b);
    assert.equal(series.length, 5);
    result[key] = [series[2], series[0], series[4]];
  }
  return result;
}

try {
  native("orbit", "workload", "generate", "--trace", tracePath, "--config", configPath, "--output", path);
  const workload = read(path);
  const start = performance.now();
  const { default: createOrbit } = await import("../build/wasm/orbit.mjs");
  const orbit = await createOrbit();
  const initialization = performance.now() - start;
  const heap = () => {
    global.gc?.();
    return { ...orbit.memoryUsage(), jsHeap: process.memoryUsage().heapUsed };
  };
  const before = heap();
  const results = {};
  function measure(policy) {
    const wasm = [];
    let expected;
    for (let i = 0; i < 7; ++i) {
      const text = orbit.runOrbitalExperiment(trace, config, workload, policy);
      const { result, timing_ms } = checked(text);
      expected ??= result;
      assert.deepEqual(result, expected);
      wasm.push(timing_ms);
    }
    const lines = native("orbit-reference", policy, "measure", tracePath, configPath, path);
    const cpp = lines.trimEnd().split("\n").map((line) => {
      const { result, timing_ms } = checked(line);
      assert.deepEqual(result, expected);
      return timing_ms;
    });
    return {
      tasks: expected.tasks.length, firstNative: cpp[0], firstWasm: wasm[0],
      warmNative: times(cpp.slice(2)), warmWasm: times(wasm.slice(2)),
    };
  }
  for (const policy of policies) results[policy] = { ...measure(policy), after: heap() };
  console.log(JSON.stringify({ node: process.version, sizes, initialization, before,
    units: "ms, bytes", warm: "median, min, max", results }, null, 2));
} finally {
  rmSync(temp, { recursive: true });
}
