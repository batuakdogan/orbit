import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { once } from "node:events";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { createServer } from "node:http";
import { extname } from "node:path";
import createOrbit from "../build/wasm/orbit.mjs";
import { chrome } from "../tests/browser/chrome.mjs";
import { checked, native, policies, read, scenarios } from "./wasm-checks.mjs";

const frozen = process.argv[2] === "--frozen";
assert.equal(process.argv.length, frozen ? 3 : 2, "usage: node scripts/browser-smoke.mjs [--frozen]");
const module = await createOrbit();
const sha = text => createHash("sha256").update(text).digest("hex");
const assets = new Map();
for (const file of [
  "tests/browser/index.html", "tests/browser/run.mjs", "tests/browser/probe.mjs",
  "build/wasm/orbit.mjs", "build/wasm/orbit.wasm",
  ...["client", "worker", "runtime", "protocol", "clock", "experiment"].map(n => "apps/wasm/runtime/" + n + ".mjs"),
]) assets.set(file, readFileSync(file));

// Prepare static reference data before listening. No simulation runs on HTTP requests.
function reference(name, policy, files, text) {
  const result = checked(native("orbit-reference", policy, "audit", ...files)).result;
  assert.deepEqual(result, checked(text).result);
  const { journal, ...science } = result;
  assets.set(name + "-" + policy + ".json", JSON.stringify({ ...science, journalHash: sha(journal) }));
}

for (const name of scenarios) {
  const file = "scenarios/" + name + ".json";
  const input = read(file);
  assets.set(name + ".json", input);
  for (const policy of policies)
    reference(name, policy, [file], module.runSyntheticScenario(input, policy, true));
}

function orbital(name, traceFile, configFile) {
  const dir = mkdtempSync("build/browser-reference-");
  try {
    const out = dir + "/workload.json";
    native("orbit", "workload", "generate", "--trace", traceFile, "--config", configFile, "--output", out);
    const trace = read(traceFile), config = read(configFile), workload = read(out);
    assert.equal(checked(module.generateWorkload(trace, config)).workload, workload);
    if (name === "frozen") {
      assert.equal(sha(trace), "51f6bc44a2b9d415e3a45ea048e1d95759c6e8801b5c9ab7c681ce244d4fab0e");
      assert.equal(sha(workload), "0e86ce0dc7987d876b6a84274fe634cdbe38a20cd07f878bd7ba2cc84e0458cc");
    }
    assets.set(name + ".json", JSON.stringify({ trace, config, workload, hash: sha(workload) }));
    for (const policy of policies)
      reference(name, policy, [traceFile, configFile, out],
        module.runOrbitalExperiment(trace, config, workload, policy, true));
  } finally {
    rmSync(dir, { recursive: true });
  }
}
orbital("fixture", "tests/fixtures/contacts.json", "tests/fixtures/config.json");
if (frozen) orbital("frozen", "traces/demo-24h.json", "experiments/baseline.json");

const types = { ".mjs": "text/javascript", ".wasm": "application/wasm",
  ".html": "text/html", ".json": "application/json" };
const missing = new Set(["/missing/build/wasm/orbit.wasm", "/invalid/tests/browser/invalid.wasm"]);
const requested = new Set(), unexpected = new Set();
const server = createServer((req, res) => {
  const path = req.url.split("?")[0];
  const file = path.replace(/^\/(?:nested\/|missing\/|invalid\/)?/, "") || "tests/browser/index.html";
  if (req.method !== "GET" || req.headers.host !== server.address().address + ":" + server.address().port ||
      !["none", "same-origin"].includes(req.headers["sec-fetch-site"])) {
    res.writeHead(403).end();
    return;
  }
  requested.add(path);
  if (!assets.has(file) || missing.has(path)) {
    if (!missing.has(path)) unexpected.add(path);
    res.writeHead(404).end();
    return;
  }
  res.writeHead(200, { "Content-Type": types[extname(file)], "X-Content-Type-Options": "nosniff",
    "Cache-Control": "no-store" });
  res.end(assets.get(file));
});
server.listen(0, "127.0.0.1");
await once(server, "listening");
try {
  await chrome("http://127.0.0.1:" + server.address().port, [
    frozen ? "/?frozen" : "/", "/nested/", "/missing/", "/invalid/",
  ]);
  for (const root of ["/", "/nested/"])
    for (const path of ["apps/wasm/runtime/worker.mjs", "build/wasm/orbit.mjs", "build/wasm/orbit.wasm"])
      assert.ok(requested.has(root + path), "missing request for " + root + path);
  for (const path of missing) assert.ok(requested.has(path), "missing error test for " + path);
  assert.deepEqual([...unexpected], []);
} finally {
  server.close();
  server.closeAllConnections();
}
