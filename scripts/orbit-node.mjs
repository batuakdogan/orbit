import { Worker } from "node:worker_threads";
import { OrbitEngine } from "../apps/wasm/runtime/client.mjs";

export function nodeWorker(worker = new Worker(new URL("./orbit-worker.mjs", import.meta.url))) {
  return {
    postMessage: (message, transfer) => worker.postMessage(message, transfer),
    terminate: () => worker.terminate(),
    addEventListener(type, listener) {
      if (type === "message") worker.on(type, data => listener({ data }));
      else worker.on(type, listener);
      if (type === "error") worker.on("exit", listener);
    },
  };
}

export const createNodeEngine = options =>
  OrbitEngine.create({ ...options, workerFactory: nodeWorker });
