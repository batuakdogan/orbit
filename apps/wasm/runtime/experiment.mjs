import { check, OrbitError, timestamp, validate } from "./protocol.mjs";

// Preserve integer tokens without changing floating-point statistics.
function parse(text) {
  return JSON.parse(text, (_, value, context) => {
    if (typeof value === "number" && Number.isInteger(value) && !Number.isSafeInteger(value)) {
      check(context?.source, "UnsupportedPrecision", "Lossless integers require JSON.parse source access");
      if (/^-?\d+$/.test(context.source)) return BigInt(context.source);
    }
    return value;
  });
}

function result(text) {
  const reply = parse(text);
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
  #feed;
  #seed;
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
    const request = { input: scenario ?? trace, config, workload: workload ?? "", policy, audit, faults: docs.faults ?? "" };
    const value = result(input.feed ? this.#live.loadWithFeed(request) : this.#live.load(request));
    this.#seed = config ? parse(config).seed : 0;
    return this.#replace(value);
  }

  #replace({ subjects, ...position }) {
    this.#feed = subjects && new EventFeed(subjects);
    return position;
  }

  events(after, limit) {
    check(this.#feed, "InvalidRuntimeState", "Enable the event feed when loading");
    return this.#feed.page(after, limit);
  }

  advance(until, budget) {
    validate("step", { count: budget });
    const position = result(this.#live.advance({ until: timestamp(until), budget }));
    if (this.#feed) {
      this.#feed.append(position.records);
      delete position.records;
    }
    return position;
  }

  async compare() {
    const started = performance.now();
    const data = this.query("getComparison");
    const bytes = new TextEncoder().encode(this.query("getWorkload", String(this.#seed)));
    const digest = await crypto.subtle.digest("SHA-256", bytes);
    data.workload_sha256 = Array.from(new Uint8Array(digest), x => x.toString(16).padStart(2, "0")).join("");
    data.worker_ms = performance.now() - started;
    return data;
  }

  query(op, id = "") {
    const value = result(this.#live.query(op, id));
    if (op === "reset") return this.#replace(value);
    if (op === "getSnapshot" && this.#feed) value.event_count = this.#feed.count;
    return value;
  }

  destroy() {
    this.#binding?.delete();
    this.#binding = null;
  }
}

// Journal order is independent of progress coalescing. Only observed transitions
// leave the worker. A late reader can detect exactly how many entries it lost.
export class EventFeed {
  #tasks;
  #rows = new Array(16384);
  count = 0;

  constructor(subjects) {
    this.#tasks = new Map(subjects.map(([id, source, station, input, output, deadline]) =>
      [id, { source, station, input, output, deadline }]));
  }

  append(records) {
    for (const line of records.split("\n")) {
      if (!line) continue;
      const { kind, id, at_us, outcome } = parse(line);
      if (outcome !== "executed") continue;
      const fault = /^fault\.(\d+)\.([\w-]+)\.([\w-]+)\.(begin|restore)$/.exec(kind);
      if (fault) {
        this.#rows[this.count % this.#rows.length] = { index: ++this.count, id, at_us,
          type: "fault." + fault[4], task: "F" + fault[1], from: fault[2], to: fault[3] };
        continue;
      }
      const match = /^task\.([\w-]+)\.(submit|assign|invalidated|exhausted|compute\.(?:start|finish)|input\.(?:start|arrive|interrupt)|downlink\.(?:start|accept|interrupt)|deadline\.missed)(?:\.(.+))?$/.exec(kind);
      if (!match) continue;
      const [, task, type, detail] = match;
      const spec = this.#tasks.get(task);
      if (!spec) continue;
      const replacement = type === "assign" && spec.executor;
      if (type === "assign") spec.executor = detail.split(".").at(-1);
      const input = type.startsWith("input.");
      const ground = type.startsWith("downlink.");
      const from = input || !spec.executor || type === "assign" ? spec.source : spec.executor;
      const to = ground ? spec.station : input || type === "assign" ? spec.executor : undefined;
      this.#rows[this.count % this.#rows.length] = {
        index: this.count + 1, id, at_us, task, type: replacement ? "replacement" : type, from, to,
        ...(input || ground ? { attempt: Number(detail), bytes: input ? spec.input : spec.output } : {}),
        ...(type === "downlink.accept" ? { late: at_us > spec.deadline } : {}),
      };
      this.count++;
    }
  }

  page(after, limit) {
    check(after <= this.count, "InvalidPayload", "Event cursor is ahead of this run");
    const first = Math.max(after, this.count - this.#rows.length);
    const next = Math.min(this.count, first + limit);
    const rows = [];
    for (let i = first; i < next; i++) rows.push(this.#rows[i % this.#rows.length]);
    return { rows, next, dropped: first - after, total: this.count };
  }
}
