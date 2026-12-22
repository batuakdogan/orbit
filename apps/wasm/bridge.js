// Included inside each modularized factory. Keep 64-bit input tokens as JSON text.
function invokeOrbit(fields, audit, generateOnly) {
  const owned = [];
  const failure = (category, location, message) =>
    JSON.stringify({ ok: false, error: { category, location, message } });
  try {
    const args = [];
    for (const [name, text, limit] of fields) {
      if (name === "unused" || (name === "workload" && text === null)) {
        args.push(0);
        continue;
      }
      if (typeof text !== "string" || !text)
        return failure("input", name, "expected nonempty text");
      const bytes = text.length > limit ? text.length : lengthBytesUTF8(text);
      if (bytes > limit) return failure("limit", name, "input exceeds " + limit + " bytes");
      if (text.includes("\0") || !text.isWellFormed())
        return failure("input", name, "expected Unicode text without NUL");
      const size = bytes + 1;
      const ptr = _malloc(size);
      if (!ptr) return failure("allocation", name, "input allocation failed");
      owned.push(ptr);
      stringToUTF8(text, ptr, size);
      args.push(ptr);
    }
    const result = _orbit_run(...args, Boolean(audit), generateOnly);
    if (!result) return failure("internal", "module", "could not allocate or return a response");
    owned.push(result);
    return UTF8ToString(result);
  } finally {
    for (const ptr of owned) _free(ptr);
  }
}

Module["getInfo"] = () => JSON.parse(UTF8ToString(_orbit_info()));
Module["memoryUsage"] = () => ({ capacity: HEAPU8.byteLength, allocated: _orbit_live_bytes() });
Module["runSyntheticScenario"] = (scenario, policy, audit = false) =>
  invokeOrbit([["scenario", scenario, 262144], ["unused", null], ["unused", null],
               ["policy", policy, 64]], audit, false);
Module["runOrbitalExperiment"] = (trace, config, workload, policy, audit = false) =>
  invokeOrbit([["trace", trace, 1048576], ["configuration", config, 65536],
               ["workload", workload, 1048576], ["policy", policy, 64]], audit, false);
Module["generateWorkload"] = (trace, config) =>
  invokeOrbit([["trace", trace, 1048576], ["configuration", config, 65536],
               ["unused", null], ["unused", null]], false, true);
