import { parentPort } from "node:worker_threads";
import { createRuntime } from "../apps/wasm/runtime/runtime.mjs";

parentPort.on("message", createRuntime(message => parentPort.postMessage(message)));
