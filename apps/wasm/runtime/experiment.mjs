import { check, OrbitError, timestamp, validate } from "./protocol.mjs";

// Preserve integer tokens without changing floating-point statistics.
function result(text) {
  const reply = JSON.parse(text, (_, value, context) => {
    if (typeof value === "number" && Number.isInteger(value) && !Number.isSafeInteger(value)) {
      check(context?.source, "UnsupportedPrecision", "Lossless integers require JSON.parse source access");
      if (/^-?\d+$/.test(context.source)) return BigInt(context.source);
    }
    return value;
  });
  if (reply.ok) return reply.result;
  const { category, message, location } = reply.error;
  const code = /^[A-Z]/.test(category) ? category :
    location === "trace" ? "InvalidTrace" : "InvalidExperiment";
  throw new OrbitError(code, message, location);
}

function decode(input) {
  if (!(input instanceof ArrayBuffer)) return input;
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(input);
  } catch {
    throw new OrbitError("InvalidExperiment", "Invalid UTF-8 document");
  }
}

/** Internal synchronous owner. The worker is the only production caller. */
export class Experiment {
  #binding;
  constructor(module) {
    this.#binding = new module.Interactive();
  }

  get #live() {
    check(this.#binding, "ExperimentDestroyed", "Experiment has been destroyed");
    return this.#binding;
  }

  load(input) {
    const docs = Object.fromEntries(Object.entries(input).map(([key, value]) => [key, decode(value)]));
    validate("loadExperiment", docs);
    const { scenario, trace, config = "", workload, policy, audit = false } = docs;
    return result(this.#live.load({ input: scenario ?? trace, config, workload: workload ?? "", policy, audit }));
  }

  advance(until, budget) {
    validate("step", { count: budget });
    return result(this.#live.advance({ until: timestamp(until), budget }));
  }

  query(op, id = "") {
    return result(this.#live.query(op, id));
  }

  destroy() {
    this.#binding?.delete();
    this.#binding = null;
  }
}
