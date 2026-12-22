import type { Inputs, Pair, Study, Task, Fault } from "./research";
import { bundle, loadData } from "./model";
import type { Activity, Data, Policy, Snapshot } from "./model";

interface Page {
    next: number;
    rows: Activity[];
    dropped: number;
}
export interface Engine {
    getStudy(): Promise<Study>;
    getComparison(): Promise<Pair>;
    initialize(): Promise<void>;
    state: string;
    generation: number;
    loadExperiment(input: {
        trace: string;
        config: string;
        policy: Policy;
        faults?: string;
        feed: true;
    }): Promise<void>;
    setPlaybackSpeed(rate: number): Promise<void>;
    getSnapshot(): Promise<Snapshot>;
    getEvents(after: number, limit: number): Promise<Page>;
    start(): Promise<void>;
    pause(): Promise<void>;
    resume(): Promise<void>;
    reset(): Promise<void>;
    step(): Promise<void>;
    advanceUntil(t: number): Promise<void>;
    destroy(): Promise<void>;
}
interface Notice {
    type: string;
    generation: number;
    result: Snapshot;
}
export interface Frame {
    snap: Snapshot;
    log: Activity[];
    dropped: number;
    generation: number;
    faults: Fault[];
    follow?: Task;
    center?: string[];
}
interface View {
    data?: Data;
    inputs?: Inputs;
    frame?: Frame;
    busy: string;
    error?: string;
}
type Action = "toggle" | "pause" | "reset" | "step" | "next" | "speed" | "seek" | "policy";

// Serialize transports and page reads. The snapshot's high-water mark prevents a
// concurrently running worker from leaking later events into an earlier frame.
export class Run {
    private engine?: Engine;
    private view: View = { busy: "Loading experiment" };
    private listeners = new Set<() => void>();
    private pending?: Snapshot;
    private draining?: Promise<void>;
    private stopped = false;
    private played = false;
    private completedWhileBusy = false;
    read = () => this.view;
    subscribe = (notify: () => void) => {
        this.listeners.add(notify);
        return () => {
            this.listeners.delete(notify);
        };
    };
    private update(patch: Partial<View>) {
        if (this.stopped) return;
        this.view = { ...this.view, ...patch };
        this.listeners.forEach((fn) => fn());
    }
    private fail = (error: unknown) => {
        const message =
            this.engine?.state === "Error" || !this.engine
                ? "Simulation unavailable. Check the worker and WASM build, then reload."
                : error instanceof Error
                  ? error.message
                  : "Unable to update experiment.";
        this.update({ busy: "", error: message });
        this.destroy();
    };
    private observe = (event: Notice) => {
        if (this.stopped || event.generation !== this.engine?.generation) return;
        if (event.type === "error") return this.fail(event);
        if (this.view.busy) {
            if (event.type === "completed") this.completedWhileBusy = true;
            return;
        }
        if (event.type === "completed") {
            void this.refresh();
        } else if (event.type === "progress") {
            this.pending = event.result;
            if (!this.draining) this.draining = this.drain();
        }
    };
    private async drain() {
        try {
            while (this.pending && !this.stopped) {
                const snap = this.pending;
                this.pending = undefined;
                await this.publish(snap);
            }
        } catch (error) {
            this.fail(error);
        } finally {
            this.draining = undefined;
        }
    }
    private async publish(snap: Snapshot) {
        const engine = this.engine!;
        const generation = engine.generation;
        await this.view.data!.eph.ensure(snap.cursor_us);
        const previous = this.view.frame?.generation === generation ? this.view.frame : undefined;
        let cursor = previous?.snap.event_count ?? 0;
        let dropped = previous?.dropped ?? 0;
        const rows: Activity[] = [];
        while (cursor < snap.event_count && !this.stopped) {
            const page = await engine.getEvents(cursor, Math.min(256, snap.event_count - cursor));
            if (page.next <= cursor) throw Error("Event feed stalled. Reset the run.");
            dropped += Math.min(page.dropped, snap.event_count - cursor);
            rows.push(...page.rows.filter((row) => row.index <= snap.event_count));
            cursor = page.next;
        }
        const old = previous?.log ?? [];
        const log = rows.length ? old.concat(rows) : old;
        const trim = Math.max(0, log.length - 16384);
        if (engine.generation === generation)
            this.update({
                frame: {
                    snap,
                    generation,
                    faults: this.view.inputs!.faults,
                    log: trim ? log.slice(trim) : log,
                    dropped: dropped + trim,
                },
            });
    }
    private async refresh() {
        this.update({ busy: "Updating" });
        try {
            await this.draining;
            // Completion can arrive while a running snapshot waits on a position block.
            do {
                this.completedWhileBusy = false;
                await this.publish(await this.engine!.getSnapshot());
            } while (this.completedWhileBusy && !this.stopped);
            this.update({ busy: "" });
        } catch (error) {
            this.fail(error);
        }
    }
    async initialize() {
        try {
            const url = bundle + "apps/wasm/runtime/client.mjs";
            const { OrbitEngine } = await import(/* @vite-ignore */ url);
            if (this.stopped) return;
            this.engine = new OrbitEngine({ snapshotHz: 20, onEvent: this.observe });
            const engine = this.engine!;
            const [data] = await Promise.all([loadData(), engine.initialize()]);
            if (this.stopped) return;
            this.update({
                data,
                inputs: { config: data.config, faults: [] },
                busy: "Loading orbital state",
            });
            await engine.loadExperiment({
                trace: data.text,
                config: data.config,
                policy: "egd",
                feed: true,
            });
            await engine.setPlaybackSpeed(100);
            // Start on a daylight Istanbul pass. Keep the research opening unchanged.
            const pass =
                data.passes.find(
                    (w) =>
                        w.catalog_id === (data.m.synthetic_elements ? 331006 : 20580) &&
                        new Date(data.epoch + w.start_us / 1000).getUTCHours() ===
                            (data.m.synthetic_elements ? 11 : 12),
                ) ?? data.passes[0];
            if (pass) await engine.advanceUntil(pass.start_us);
            await this.refresh();
        } catch (error) {
            this.fail(error);
        }
    }
    command = async (op: Action, value?: number | Policy) => {
        const { data, frame, busy } = this.view;
        const e = this.engine;
        if (!data || !e || !frame || busy || this.stopped) return;
        this.update({ busy: op === "seek" || op === "next" ? "Seeking" : "Updating" });
        this.pending = undefined;
        try {
            await this.draining;
            if (op === "toggle" && e.state === "Completed") {
                await e.reset();
                this.played = false;
            }
            if (op === "toggle" && e.state === "Paused") {
                if (this.played) await e.resume();
                else await e.start();
                this.played = true;
            } else if (op === "speed") {
                await e.setPlaybackSpeed(Number(value));
            } else {
                if (e.state === "Running") await e.pause();
                if (op === "reset") {
                    await e.reset();
                    this.played = false;
                }
                if (op === "policy" && typeof value === "string") {
                    await e.loadExperiment({
                        trace: data.text,
                        config: this.view.inputs!.config,
                        faults: JSON.stringify(this.view.inputs!.faults),
                        policy: value,
                        feed: true,
                    });
                    this.played = false;
                }
                if (op === "step" && e.state === "Paused") await e.step();
                if (op === "seek" || op === "next") {
                    const current = await e.getSnapshot();
                    const target =
                        op === "next"
                            ? (data.passes.find((w) => w.start_us > current.cursor_us)?.start_us ??
                              data.m.horizon_us)
                            : Math.min(data.m.horizon_us, Math.max(0, Math.round(Number(value))));
                    if (target < current.cursor_us) {
                        this.update({ busy: "Replaying" });
                        await e.reset();
                        this.played = false;
                    }
                    if (e.state === "Paused") await e.advanceUntil(target);
                }
            }
            await this.refresh();
        } catch (error) {
            this.fail(error);
        }
    };
    async study() {
        if (this.view.busy || !this.engine || this.engine.state === "Running")
            throw Error("Pause before inspecting tasks.");
        return this.engine.getStudy();
    }
    async apply(inputs: Inputs, policy: Policy, at: number) {
        const { data, busy } = this.view;
        const e = this.engine;
        if (!e || !data || busy || this.stopped) return;
        this.update({ busy: "Applying" });
        this.pending = undefined;
        try {
            await this.draining;
            if (e.state === "Running") await e.pause();
            await e.loadExperiment({
                trace: data.text,
                config: inputs.config,
                faults: JSON.stringify(inputs.faults),
                policy,
                feed: true,
            });
            this.played = false;
            this.update({ inputs });
            if (at > 0) await e.advanceUntil(at);
            await this.refresh();
        } catch (error) {
            if (e.state === "Error") this.fail(error);
            else await this.refresh();
            throw error;
        }
    }
    destroy() {
        this.stopped = true;
        this.listeners.clear();
        void this.engine?.destroy();
    }
}
// Isolated analysis and playback never replace the live worker's queues.
export async function sandbox(data: Data, inputs: Inputs, policy: Policy, signal: AbortSignal) {
    const url = bundle + "apps/wasm/runtime/client.mjs";
    const { OrbitEngine } = await import(/* @vite-ignore */ url);
    signal.throwIfAborted();
    const e: Engine = new OrbitEngine({ snapshotHz: 0 });
    signal.addEventListener("abort", () => void e.destroy(), { once: true });
    try {
        await e.initialize();
        await e.loadExperiment({
            trace: data.text,
            config: inputs.config,
            faults: JSON.stringify(inputs.faults),
            policy,
            feed: true,
        });
        return e;
    } catch (error) {
        await e.destroy();
        throw error;
    }
}
