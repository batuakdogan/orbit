// Test-only instrumentation around the shared worker, outside the scientific report.
import { createRuntime } from "../../apps/wasm/runtime/runtime.mjs";
import createOrbit from "../../build/wasm/orbit.mjs";

let module, initial, snapshotStart;
const receive = createRuntime(message => {
  if (message.type === "response" && module) {
    if (message.state === "Ready" || message.state === "Destroyed")
      message.probe = { initial, memory: module.memoryUsage(), postTask: !!self.scheduler?.postTask };
    if (message.result?.satellites) message.snapshotMs = performance.now() - snapshotStart;
  }
  postMessage(message);
}, async () => {
  if (!(self instanceof DedicatedWorkerGlobalScope)) throw new Error("Expected dedicated worker");
  const options = location.search === "?bad-path"
    ? { locateFile: () => new URL("./invalid.wasm", import.meta.url).href } : {};
  module = await createOrbit(options);
  // The table accepts exported WebAssembly functions. Ordinary JS functions fail.
  new WebAssembly.Table({ element: "anyfunc", initial: 1 }).set(0, module._orbit_info);
  if (!(module.HEAPU8.buffer instanceof ArrayBuffer)) throw new Error("Unexpected WASM memory");
  initial = module.memoryUsage();
  return module;
});

self.onmessage = ({ data }) => {
  if (data.op === "getSnapshot") snapshotStart = performance.now();
  return receive(data);
};
