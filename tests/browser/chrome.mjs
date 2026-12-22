// Drive only the headless child we start. DevTools uses private pipes, never a port.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { setTimeout as delay } from "node:timers/promises";

export async function chrome(origin, paths, exercise) {
  const binary = process.env.ORBIT_CHROME ?? (process.platform === "darwin"
    ? "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" : "google-chrome");
  const profile = await mkdtemp(join(tmpdir(), "orbit-browser-"));
  const child = spawn(binary, ["--headless", "--remote-debugging-pipe", "--user-data-dir=" + profile,
    "--no-first-run", "--no-default-browser-check", "--disable-background-networking",
    "--disable-component-update", "--disable-extensions", "--disable-sync", "--use-mock-keychain",
    "--disk-cache-size=10485760", "about:blank"], { stdio: ["ignore", "ignore", "inherit", "pipe", "pipe"] });
  const closed = new Promise(resolve => child.once("close", resolve));
  const pending = new Map(), workers = new Set();
  const errors = [];
  let id = 0, buffer = "", done, count = 0;
  function fail(error) {
    done?.reject(error);
    for (const request of pending.values()) request.reject(error);
    pending.clear();
  }
  function command(method, params = {}, sessionId) {
    const request = Promise.withResolvers();
    pending.set(++id, request);
    child.stdio[3].write(JSON.stringify({ id, method, params, sessionId }) + "\0");
    return request.promise;
  }
  function handle({ id, result, error, method, params }) {
    if (id) {
      const request = pending.get(id);
      pending.delete(id);
      if (error) request?.reject(new Error(error.message));
      else request?.resolve(result);
    } else if (method === "Runtime.consoleAPICalled") {
      const line = params.args[0]?.value;
      if (params.type === "error") errors.push(String(line));
      if (typeof line === "string" && line.startsWith("ORBIT_RESULT "))
        done.resolve(JSON.parse(line.slice("ORBIT_RESULT ".length)));
    } else if (method === "Runtime.exceptionThrown") {
      fail(new Error(params.exceptionDetails.exception?.description ?? params.exceptionDetails.text));
    } else if (method === "Log.entryAdded" && params.entry.level === "error") {
      errors.push(params.entry.text);
    } else if (method === "Target.targetCreated" && params.targetInfo.type === "worker") {
      workers.add(params.targetInfo.targetId);
      count++;
    } else if (method === "Target.targetDestroyed") {
      workers.delete(params.targetId);
    }
  }
  const timeout = setTimeout(() => fail(new Error("Browser validation timed out")), 120000);
  child.on("error", fail);
  child.on("exit", code => fail(new Error("Chrome exited with " + code)));
  child.stdio[3].on("error", fail);
  child.stdio[4].setEncoding("utf8").on("data", data => {
    buffer += data;
    const frames = buffer.split("\0");
    buffer = frames.pop();
    try {
      for (const frame of frames) handle(JSON.parse(frame));
    } catch (error) {
      fail(error);
    }
  });
  try {
    await once(child, "spawn");
    const { product } = await command("Browser.getVersion");
    console.log(product);
    await command("Target.setDiscoverTargets", { discover: true });
    for (const path of paths) {
      const { targetId } = await command("Target.createTarget", { url: "about:blank" });
      const { sessionId } = await command("Target.attachToTarget", { targetId, flatten: true });
      for (const domain of ["Runtime", "Log", "Page"])
        await command(domain + ".enable", {}, sessionId);
      done = Promise.withResolvers();
      if (exercise) {
        const send = (method, params) => command(method, params, sessionId);
        await Promise.race([exercise(send, origin + path), done.promise]);
        assert.deepEqual(errors, []);
        await command("Target.closeTarget", { targetId });
        for (let i = 0; workers.size && i < 50; ++i) await delay(20);
        assert.equal(workers.size, 0, "dedicated worker survived closing Mission Control");
        continue;
      }
      const [, report] = await Promise.all([
        command("Page.navigate", { url: origin + path }, sessionId), done.promise,
      ]);
      assert.equal(report.ok, true, report.error);
      for (let i = 0; workers.size && i < 50; ++i) await delay(20);
      assert.equal(workers.size, 0, "dedicated worker survived destroy");
      if (report.expectedFailure) {
        for (const line of errors)
          assert.match(line, /wasm|WebAssembly|ArrayBuffer|404|Failed to load resource/i);
        console.log("Expected asset diagnostics", errors.splice(0));
      } else assert.deepEqual(errors, []);
      console.log(JSON.stringify({ path, ...report }));
      await command("Target.closeTarget", { targetId });
    }
    assert.ok(count > 0, "no dedicated worker targets observed");
    console.log({ workersCreated: count, workersRemaining: workers.size });
  } finally {
    clearTimeout(timeout);
    if (child.pid && child.exitCode === null) {
      child.stdio[3].write(JSON.stringify({ id: ++id, method: "Browser.close" }) + "\0");
      const force = setTimeout(() => child.kill("SIGKILL"), 3000);
      await closed;
      clearTimeout(force);
    }
    await rm(profile, { recursive: true, force: true, maxRetries: 3 });
  }
}
