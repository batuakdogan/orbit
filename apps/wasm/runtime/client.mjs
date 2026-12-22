import { check, OrbitError, validate, version } from "./protocol.mjs";
export { OrbitError };

/** @typedef {string | ArrayBuffer} DocumentInput Original JSON or transferred UTF-8 bytes. */
/** @typedef {{policy:"ecf"|"egd", audit?:boolean, feed?:boolean, faults?:string} &
 * ({scenario:DocumentInput} | {trace:DocumentInput, config:DocumentInput, workload?:DocumentInput|null})} Input */

function browserWorker() {
  return new Worker(new URL("./worker.mjs", import.meta.url), { type: "module" });
}

const terminated = () => new OrbitError("WorkerTerminated", "Worker unavailable. Create a new engine.");
const destroyed = () => new OrbitError("ExperimentDestroyed", "Engine destroyed");

export class OrbitEngine {
  #worker;
  #state = "Uninitialized";
  #generation = 0;
  #id = 0;
  #pending = new Map();
  #closing;
  #termination;
  #snapshotHz;
  #notify;

  /** @param {{snapshotHz?:number, onEvent?:(event:object)=>void, workerFactory?:()=>Worker}} [options] */
  static async create(options) {
    const engine = new OrbitEngine(options);
    try {
      await engine.initialize();
      return engine;
    } catch (error) {
      await engine.destroy();
      throw error;
    }
  }

  constructor({ workerFactory = browserWorker, snapshotHz = 10, onEvent } = {}) {
    validate("initialize", { snapshotHz });
    check(onEvent === undefined || typeof onEvent === "function", "InvalidPayload", "Expected an event callback");
    this.#snapshotHz = snapshotHz;
    this.#notify = onEvent;
    try {
      const worker = this.#worker = workerFactory();
      worker.addEventListener("message", ({ data }) => this.#receive(data));
      for (const type of ["error", "messageerror"]) {
        worker.addEventListener(type, () => this.#fail(terminated()));
      }
    } catch {
      this.#worker?.terminate?.();
      throw new OrbitError("ModuleInitializationFailed", "Could not start the ORBIT module worker. Check its URL and worker policy.");
    }
  }

  get state() { return this.#state; }
  get generation() { return this.#generation; }

  #rejectPending(error) {
    for (const item of this.#pending.values()) {
      clearTimeout(item.timeout);
      item.reject(error);
    }
    this.#pending.clear();
  }

  #fail(error) {
    this.#rejectPending(error);
    if (this.#closing || this.#state === "Error") return;
    this.#state = "Error";
    this.#termination = Promise.resolve(this.#worker.terminate());
    this.#notify?.({ type: "error", state: this.state, generation: this.generation, error });
  }

  #receive(message) {
    if (message?.v !== version || !Number.isSafeInteger(message.generation) ||
        !["response", "state", "progress", "completed", "error"].includes(message.type) ||
        (message.type === "response" && typeof message.ok !== "boolean") ||
        ((message.type === "error" || message.ok === false) && typeof message.error?.code !== "string")) {
      this.#fail(new OrbitError("UnsupportedProtocol", "Invalid worker response"));
      return;
    }
    const { type, id, generation, state, ok, error } = message;
    if (type === "response") {
      const item = this.#pending.get(id);
      if (!item) return;
      this.#pending.delete(id);
      clearTimeout(item.timeout);
      const replaces = ok && ["loadExperiment", "reset"].includes(item.op);
      if (item.op !== "destroy" && (item.generation !== this.generation ||
          generation !== this.generation + Number(replaces))) {
        item.reject(new OrbitError("StaleGeneration", "Response belongs to a different experiment"));
        return;
      }
      if (!ok && state === "Error") {
        const problem = new OrbitError(error.code, error.message, error.location);
        item.reject(problem);
        this.#fail(problem);
        return;
      }
      if (replaces) this.#generation = generation;
      if (!this.#closing) this.#state = state;
      if (ok) item.resolve(message.result);
      else item.reject(new OrbitError(error.code, error.message, error.location));
      return;
    }
    if (generation !== this.generation || this.#closing || this.state === "Error") return;
    if (type === "error") {
      this.#fail(new OrbitError(error.code, error.message, error.location));
      return;
    }
    this.#state = state;
    if (type === "progress") {
      this.#worker.postMessage({ v: version, generation, op: "ack", id: ++this.#id,
        payload: { sequence: message.sequence } });
    }
    this.#notify?.(message);
  }

  async #request(op, payload = {}) {
    if (op !== "destroy") {
      if (this.#closing) throw destroyed();
      if (this.state === "Error") throw terminated();
      check(this.#pending.size < 32, "Busy", "Too many outstanding requests");
      if (["getSnapshot", "getStudy", "getComparison", "getReport", "loadExperiment"].includes(op)) {
        check(!Array.from(this.#pending.values()).some(item => item.op === op),
          "Busy", "A request of this type is already outstanding");
      }
    }
    validate(op, payload);
    const id = ++this.#id;
    const generation = this.generation;
    const transfer = Object.values(payload).filter(value => value instanceof ArrayBuffer);
    return new Promise((resolve, reject) => {
      const timeout = setTimeout(() => this.#fail(terminated()), op === "destroy" ? 1000 : 30000);
      this.#pending.set(id, { op, generation, resolve, reject, timeout });
      try {
        this.#worker.postMessage({ v: version, id, generation, op, payload }, transfer);
      } catch {
        clearTimeout(timeout);
        this.#pending.delete(id);
        reject(new OrbitError("InvalidPayload", "Cannot clone or transfer request"));
      }
    });
  }

  initialize() { return this.#request("initialize", { snapshotHz: this.#snapshotHz }); }
  /** @param {Input} input ArrayBuffers are detached on postMessage. */
  loadExperiment(input) { return this.#request("loadExperiment", input); }
  start() { return this.#request("start"); }
  pause() { return this.#request("pause"); }
  resume() { return this.#request("resume"); }
  step(count = 1) { return this.#request("step", { count }); }
  /** @param {number|bigint} until Inclusive microseconds from scenario start. */
  advanceUntil(until) { return this.#request("advanceUntil", { until }); }
  setPlaybackSpeed(speed) { return this.#request("setPlaybackSpeed", { speed }); }
  getSnapshot() { return this.#request("getSnapshot"); }
  getMetrics() { return this.#request("getMetrics"); }
  getSatellite(id) { return this.#request("getSatellite", { id }); }
  getTask(id) { return this.#request("getTask", { id }); }
  getActiveTransfers() { return this.#request("getActiveTransfers"); }
  getEvents(after = 0, limit = 128) { return this.#request("getEvents", { after, limit }); }
  getStudy() { return this.#request("getStudy"); }
  getComparison() { return this.#request("getComparison"); }
  getReport() { return this.#request("getReport"); }
  reset() { return this.#request("reset"); }

  destroy() {
    if (this.#closing) return this.#closing;
    this.#rejectPending(destroyed());
    const release = this.state === "Error" ? Promise.resolve() : this.#request("destroy");
    this.#state = "Destroyed";
    this.#notify = undefined;
    this.#closing = release.catch(() => {}).then(async () => {
      await (this.#termination ?? this.#worker.terminate());
      this.#worker = undefined;
    });
    return this.#closing;
  }
}
