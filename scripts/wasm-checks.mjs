import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";

export const read = (path) => readFileSync(path, "utf8");
export const policies = ["ecf", "egd"];
export const scenarios = ["nominal", "input-interruption", "downlink-failure"];

// Node 22 supplies the original token, even if Number has already rounded it.
export function parse(text) {
  return JSON.parse(text, (_, value, context) => {
    if (typeof value === "number" && Number.isInteger(value) && !Number.isSafeInteger(value)) {
      assert.ok(context?.source, "lossless integer decoding needs JSON.parse source access");
      if (/^-?\d+$/.test(context.source)) return BigInt(context.source);
    }
    return value;
  });
}

export function checked(text) {
  const response = parse(text);
  assert.equal(response.ok, true, JSON.stringify(response.error));
  if ("workload" in response) {
    assert.equal(parse(response.workload).schema, "orbit.workload.v1");
  } else {
    const { tasks, metrics } = response.result;
    assert.equal(metrics.finished, true);
    assert.ok(tasks.length > 0);
    assert.equal(tasks.length, metrics.submitted);
    assert.equal(metrics.delivered + metrics.undelivered, tasks.length);
    assert.equal(metrics.on_time + metrics.late, metrics.delivered);
    assert.equal(new Set(tasks.map((t) => t.id)).size, tasks.length);
    for (const task of tasks) {
      assert.ok(task.id && task.executor && task.status);
      assert.equal(task.accepted_results, task.delivery_us === null ? 0 : 1);
    }
  }
  return response;
}

export function native(executable, ...args) {
  return execFileSync("build/release/" + executable, args, {
    encoding: "utf8", maxBuffer: 16 * 1024 * 1024,
  });
}
