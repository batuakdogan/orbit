import { PlaybackClock } from "./clock.mjs";
import { Experiment } from "./experiment.mjs";
import { check, fields, OrbitError, timestamp, validate, version } from "./protocol.mjs";

async function loadModule() {
  const { default: createOrbit } = await import("../../../build/wasm/orbit.mjs");
  return createOrbit();
}

function failure(error) {
  if (!(error instanceof OrbitError))
    return { code: "InternalSimulationError", message: "Unexpected WASM failure. Recreate the worker." };
  return { code: error.code, message: error.message, location: error.location };
}

function expect(condition) {
  check(condition, "InvalidRuntimeState", "Operation unavailable in the current runtime state");
}

// Only the transports differ between browsers and Node. One instance owns one writer.
export function createRuntime(post, load = loadModule) {
  const clock = new PlaybackClock();
  let state = "Uninitialized", generation = 0, lastId = 0;
  let experiment, position, timer, manual, scheduled;
  let snapshots, interval, nextUpdate, sequence = 0, inFlight;

  function send(message) {
    post({ v: version, generation, state, ...message });
  }

  function reply(id, result, error) {
    send(error ? { type: "response", id, ok: false, error } :
      { type: "response", id, ok: true, result });
  }

  function transition(next) {
    if (state === next) return;
    state = next;
    send({ type: "state" });
  }

  function stop(error) {
    scheduled = undefined;
    clearTimeout(timer);
    if (manual) {
      reply(manual.id, null, error ?? failure(new OrbitError("Interrupted", "Advance interrupted by control request")));
      manual = undefined;
    }
  }

  function fatal(error, id) {
    state = "Error";
    experiment?.destroy();
    experiment = undefined;
    stop(error);
    if (id !== undefined) reply(id, null, error);
    send({ type: "error", error });
  }

  function playback() {
    const lag = state === "Running" ? clock.target(performance.now()) - BigInt(position.cursor_us) : 0n;
    return { state, speed: clock.speed, lag_us: lag <= Number.MAX_SAFE_INTEGER ? Number(lag) : lag };
  }

  function snapshot() {
    return { ...experiment.query("getSnapshot"), ...playback() };
  }

  function complete() {
    transition("Completed");
    send({ type: "completed", result: position });
  }

  function schedule(delay) {
    const current = generation;
    const next = () => {
      // A pause and resume can replace a pending turn within the same generation.
      if (scheduled !== next || current !== generation) return;
      scheduled = undefined;
      turn();
    };
    scheduled = next;
    // Yield backlogged work without paying nested timer delays in browsers.
    if (!delay && globalThis.scheduler?.postTask) {
      globalThis.scheduler.postTask(next).catch(error => {
        if (scheduled === next) fatal(failure(error));
      });
    } else {
      timer = setTimeout(next, delay);
    }
  }

  function turn() {
    try {
      const started = performance.now();
      const target = manual?.until ?? clock.target(started);
      // Check elapsed time between bounded calls. Yield between turns.
      for (let batch = 0; batch < 8; ++batch) {
        position = experiment.advance(target, 32);
        if (!position.more || performance.now() - started >= 4) break;
      }
      if (manual && !position.more) {
        const { id } = manual;
        manual = undefined;
        if (position.finished) complete();
        else transition("Paused");
        reply(id, position);
        return;
      }
      if (position.finished) {
        complete();
        return;
      }
      if (!manual && !inFlight && started >= nextUpdate) {
        nextUpdate = started + interval;
        inFlight = ++sequence;
        send({ type: "progress", sequence, result: snapshots ? snapshot() :
          { ...position, ...playback() } });
      }
      schedule(position.more ? 0 : 16);
    } catch (error) {
      fatal(failure(error));
    }
  }

  async function receive(request) {
    const id = Number.isSafeInteger(request?.id) && request.id > 0 ? request.id : null;
    try {
      check(request?.v === version, "UnsupportedProtocol", "Expected protocol v1");
      fields(request, ["v", "generation", "id", "op", "payload"]);
      check(id !== null, "InvalidRequest", "Expected positive request ID");
      check(id > lastId, "DuplicateRequest", "Request IDs must strictly increase");
      lastId = id;
      const { op, payload } = request;
      validate(op, payload);
      if (op === "destroy") {
        stop();
        experiment?.destroy();
        experiment = undefined;
        transition("Destroyed");
        reply(id, null);
        return;
      }
      check(state !== "Destroyed", "ExperimentDestroyed", "Runtime has been destroyed");
      check(request.generation === generation, "StaleGeneration", "Experiment has changed");
      if (op === "initialize") {
        expect(state === "Uninitialized");
        transition("LoadingModule");
        try {
          const module = await load();
          check(state !== "Destroyed", "ExperimentDestroyed", "Initialization cancelled");
          experiment = new Experiment(module);
          snapshots = payload.snapshotHz > 0;
          interval = 1000 / (payload.snapshotHz || 10);
          transition("Ready");
          reply(id, module.getInfo());
        } catch {
          check(state !== "Destroyed", "ExperimentDestroyed", "Initialization cancelled");
          throw new OrbitError("ModuleInitializationFailed",
            "Build orbit.mjs and orbit.wasm together. Check worker paths, WASM MIME type and exception support.");
        }
        return;
      }
      expect(experiment);
      if (op === "ack") {
        if (payload.sequence === inFlight) inFlight = undefined;
        return;
      }
      if (op === "loadExperiment" || op === "reset") {
        expect(op === "loadExperiment" || position);
        const previous = state;
        transition("LoadingExperiment");
        try {
          position = op === "reset" ? experiment.query("reset") : experiment.load(payload);
        } catch (error) {
          transition(previous);
          throw error;
        }
        stop();
        generation++;
        inFlight = undefined;
        state = "Paused";
        reply(id, position);
        send({ type: "state" });
        return;
      }
      expect(position);
      switch (op) {
        case "start": case "resume":
          expect(state === "Paused");
          nextUpdate = performance.now();
          clock.anchor(position.cursor_us, position.horizon_us, nextUpdate);
          transition("Running");
          schedule(0);
          break;
        case "pause":
          expect(["Paused", "Running", "Advancing"].includes(state));
          stop();
          transition("Paused");
          break;
        case "setPlaybackSpeed":
          if (state === "Running") clock.change(payload.speed, performance.now());
          else clock.speed = payload.speed;
          break;
        case "step":
          expect(state === "Paused");
          position = experiment.advance(position.horizon_us, payload.count);
          if (position.finished) complete();
          break;
        case "advanceUntil": {
          expect(state === "Paused");
          const until = timestamp(payload.until);
          check(until >= position.cursor_us && until <= position.horizon_us,
            "InvalidTimestamp", "Expected cursor through horizon");
          manual = { id, until };
          transition("Advancing");
          turn();
          return;
        }
        case "getComparison": {
          expect(state === "Paused" || state === "Completed");
          const current = generation;
          const data = await experiment.compare();
          check(current === generation && state !== "Destroyed", "StaleGeneration", "Experiment replaced");
          reply(id, data);
          return;
        }
        case "getEvents":
          reply(id, experiment.events(payload.after, payload.limit));
          return;
        case "getSnapshot":
          reply(id, snapshot());
          return;
        default:
          reply(id, experiment.query(op, payload.id));
          return;
      }
      reply(id, { ...position, ...playback() });
    } catch (error) {
      const detail = failure(error);
      if (["ModuleInitializationFailed", "InternalSimulationError", "UnsupportedPrecision"].includes(detail.code))
        fatal(detail, id);
      else reply(id, null, detail);
    }
  }

  return receive;
}
