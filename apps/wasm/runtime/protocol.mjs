export const version = 1;

export class OrbitError extends Error {
  constructor(code, message, location = "runtime") {
    super(message);
    this.name = "OrbitError";
    this.code = code;
    this.location = location;
  }
}

export function check(condition, code, message, location) {
  if (!condition) throw new OrbitError(code, message, location);
}

export function fields(value, names) {
  check(value && typeof value === "object" && Object.getPrototypeOf(value) === Object.prototype &&
    Object.keys(value).every(key => names.includes(key)), "InvalidPayload", "Unexpected fields");
}

export function timestamp(value) {
  check((typeof value === "bigint" || Number.isSafeInteger(value)) &&
    value >= 0 && value <= 9223372036854775807n,
    "InvalidTimestamp", "Use a nonnegative safe integer or signed 64-bit BigInt");
  return BigInt(value);
}

// Check before cloning on the client and again at the worker trust boundary.
export function validate(op, payload) {
  switch (op) {
    case "initialize":
      fields(payload, ["snapshotHz"]);
      check(Number.isInteger(payload.snapshotHz) && payload.snapshotHz >= 0 && payload.snapshotHz <= 20,
        "InvalidPayload", "snapshotHz must be an integer from 0 to 20");
      break;
    case "loadExperiment": {
      const synthetic = Object.hasOwn(payload ?? {}, "scenario");
      fields(payload, synthetic ? ["scenario", "policy", "audit", "feed", "faults"] :
        ["trace", "config", "workload", "policy", "audit", "feed", "faults"]);
      check(payload.faults === undefined || (typeof payload.faults === "string" &&
        payload.faults.length > 0 && payload.faults.length <= 8192 && !payload.faults.includes("\0")),
        "InvalidPayload", "Invalid fault document");
      check(payload.feed === undefined || typeof payload.feed === "boolean",
        "InvalidPayload", "Expected feed flag");
      check(["ecf", "egd"].includes(payload.policy), "UnknownPolicy", "Expected ecf or egd", "policy");
      check(payload.audit === undefined || typeof payload.audit === "boolean",
        "InvalidPayload", "audit must be boolean");
      const limits = synthetic ? { scenario: 262144 } : { trace: 1048576, config: 65536, workload: 1048576 };
      for (const [key, limit] of Object.entries(limits)) {
        const input = payload[key];
        if (key === "workload" && input == null) continue;
        const valid = typeof input === "string" ?
          input.length && input.length <= limit && input.isWellFormed() && !input.includes("\0") :
          input instanceof ArrayBuffer && input.byteLength && input.byteLength <= limit;
        check(valid, key === "trace" ? "InvalidTrace" : "InvalidExperiment",
          "Expected nonempty UTF-8 JSON within the document limit", key);
      }
      break;
    }
    case "step":
      fields(payload, ["count"]);
      check(Number.isInteger(payload.count) && payload.count >= 1 && payload.count <= 256,
        "InvalidPayload", "Expected 1 to 256 events");
      break;
    case "advanceUntil":
      fields(payload, ["until"]);
      timestamp(payload.until);
      break;
    case "setPlaybackSpeed":
      fields(payload, ["speed"]);
      check([1, 10, 60, 100, 600, 1000, 3600].includes(payload.speed),
        "InvalidPayload", "Unsupported playback speed");
      break;
    case "getEvents":
      fields(payload, ["after", "limit"]);
      check(Number.isSafeInteger(payload.after) && payload.after >= 0 &&
        Number.isInteger(payload.limit) && payload.limit >= 1 && payload.limit <= 256,
        "InvalidPayload", "Expected nonnegative cursor and 1 to 256 rows");
      break;
    case "getSatellite": case "getTask":
      fields(payload, ["id"]);
      check(typeof payload.id === "string" && /^[\w-]{1,128}$/.test(payload.id),
        "InvalidPayload", "Expected an ASCII identifier");
      break;
    case "ack":
      fields(payload, ["sequence"]);
      check(Number.isSafeInteger(payload.sequence), "InvalidPayload", "Missing sequence");
      break;
    case "start": case "pause": case "resume": case "reset": case "destroy":
    case "getStudy": case "getComparison": case "getSnapshot": case "getMetrics": case "getActiveTransfers": case "getReport":
      fields(payload, []);
      break;
    default:
      throw new OrbitError("UnknownOperation", "Unknown worker operation");
  }
}
