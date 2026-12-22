import { useState } from "react";
import type { Policy, Data } from "./model";
import type { Frame } from "./run";
import { options, settings, limits, configuration, clock } from "./research";
import type { Fault, Inputs, Settings } from "./research";
import { download, metadata } from "./Comparison";

type Controls = {
    inputs: Inputs;
    data: Data;
    frame: Frame;
    apply: (inputs: Inputs, p: Policy, t: number) => Promise<void>;
    busy: string;
};
export function Builder({ inputs, data, frame, apply, busy }: Controls) {
    const [policy, setPolicy] = useState(frame.snap.policy),
        [v, set] = useState(settings(inputs.config)),
        [preset, change] = useState("Current");
    const num = (key: keyof typeof limits, label: string, unit: string) => (
        <label>
            {label} · {unit}
            <input
                type="number"
                aria-label={label}
                min={limits[key][0]}
                max={limits[key][1]}
                step={key === "pair" || key === "ground" ? 0.01 : 1}
                required
                value={Number.isFinite(v[key]) ? v[key] : ""}
                onChange={(e) => update(key, e.target.valueAsNumber)}
            />
        </label>
    );
    function update(key: keyof Settings, x: number | string) {
        change("Custom");
        set({ ...v, [key]: x });
    }
    let config = "",
        error = "";
    try {
        config = configuration(data.config, data.m.satellites.length, v);
    } catch (e) {
        error = (e as Error).message;
    }
    return (
        <form
            onSubmit={(e) => {
                e.preventDefault();
                if (!error) void apply({ config, faults: [] }, policy, 0);
            }}
        >
            <small>
                {data.m.dataset_id} · {data.m.satellites.length} spacecraft ·{" "}
                {JSON.parse(inputs.config).count} tasks loaded
            </small>
            <label>
                Workload preset
                <select
                    value={preset}
                    onChange={(e) => {
                        const k = e.target.value as keyof typeof options;
                        change(k);
                        set({ ...settings(data.config), ...options[k] });
                    }}
                >
                    {!Object.hasOwn(options, preset) && <option disabled>{preset}</option>}
                    {Object.keys(options).map((k) => (
                        <option key={k}>{k}</option>
                    ))}
                </select>
            </label>
            <label>
                Scheduler
                <select value={policy} onChange={(e) => setPolicy(e.target.value as Policy)}>
                    <option value="egd">EGD · Earliest Ground Delivery</option>
                    <option value="ecf">ECF · Earliest Compute Finish</option>
                </select>
            </label>
            <h3>Synthetic tasks</h3>
            <div className="fields">
                {num("count", "Tasks", "1–1000")}
                {num("seed", "Seed", "uint32")}
                <label>
                    Workload mix
                    <select value={v.profile} onChange={(e) => update("profile", e.target.value)}>
                        {["all", "image", "telemetry", "analysis"].map((x) => (
                            <option key={x}>{x}</option>
                        ))}
                    </select>
                </label>
                {num("deadline", "Deadline", "min")}
                {num("first", "Start", "min")}
                {num("cutoff", "Cutoff", "min")}
            </div>
            <h3>Resource limits</h3>
            <label>
                Processors · work units/s
                <select value={v.cpu} onChange={(e) => update("cpu", e.target.value)}>
                    <option value="50">50 · uniform</option>
                    <option value="100">100 · uniform</option>
                    <option value="200">200 · uniform</option>
                    <option value="mixed">Mixed · 50 / 100 / 200 / 400 in order</option>
                </select>
            </label>
            <div className="fields">
                {num("pair", "Crosslink", "Mbit/s")}
                {num("ground", "Downlink", "Mbit/s")}
            </div>
            <p>
                {error ||
                    "Start and cutoff are minutes from epoch. Apply resets logical time and clears injected faults."}
            </p>
            <div className="strip">
                <button className="primary" disabled={!!busy || !!error}>
                    Apply experiment
                </button>
                <button
                    type="button"
                    onClick={() => {
                        change("Baseline");
                        set(settings(data.config));
                        setPolicy("egd");
                    }}
                >
                    Reset form
                </button>
            </div>
        </form>
    );
}

export function Faults({
    inputs,
    data,
    frame,
    apply,
    busy,
    inspect,
}: Controls & { inspect: (id: string) => void }) {
    const station = data.m.station.id,
        t = frame.snap.cursor_us,
        end = data.m.horizon_us;
    const [kind, setKind] = useState<Fault["kind"]>("satellite"),
        [from, setFrom] = useState(frame.snap.transfers[0]?.source ?? String(data.m.satellites[0].id)),
        [to, setTo] = useState(station),
        [duration, setDuration] = useState(300),
        [rate, setRate] = useState(0.1);
    const link = kind === "link" || kind === "bandwidth";
    const [custom, setCustom] = useState("");
    const start = custom === "" ? t + 1 : Number(custom);
    const invalidStart = !Number.isSafeInteger(start) || start <= t || start >= end;
    const recent = frame.log.filter(
        (e) =>
            e.at_us === t &&
            ["replacement", "invalidated", "input.interrupt", "downlink.interrupt"].includes(e.type),
    );
    const peer = link ? to : station;
    const cap = kind === "bandwidth" ? rate * 1e6 : 0;
    const v = settings(inputs.config);
    const invalid =
        kind === "bandwidth" &&
        (!Number.isSafeInteger(cap) || cap <= 0 || rate >= (peer === station ? v.ground : v.pair));
    const overlap = inputs.faults.some(
        (f) =>
            f.kind === kind &&
            (f.end_us ?? end) >= start &&
            ((f.from === from && f.to === peer) || (link && f.to === from && f.from === peer)),
    );
    const fault: Fault = {
        kind,
        from,
        to: peer,
        start_us: start,
        end_us: duration ? Math.min(end, start + duration * 1e6) : null,
        rate: cap,
    };
    const opt = data.m.satellites.map((s) => (
        <option key={s.id} value={s.id}>
            {s.name} · {s.id}
        </option>
    ));
    const run = (faults: Fault[], time: number) =>
        void apply({ ...inputs, faults }, frame.snap.policy, time);
    return (
        <>
            <p>
                Simulated outages only. The worker replays the run to the injection time. Leave it blank
                for the next logical microsecond. Original inputs and completed outputs remain stored.
            </p>
            <label>
                Disruption
                <select value={kind} onChange={(e) => setKind(e.target.value as Fault["kind"])}>
                    <option value="satellite">Satellite unavailable</option>
                    <option value="cpu">Processor unavailable</option>
                    <option value="link">Interrupt link</option>
                    <option value="bandwidth">Reduce bandwidth</option>
                </select>
            </label>
            <label>
                Target satellite
                <select
                    value={from}
                    onChange={(e) => {
                        setFrom(e.target.value);
                        if (e.target.value === to) setTo(station);
                    }}
                >
                    {opt}
                </select>
            </label>
            {link && (
                <label>
                    Link endpoint
                    <select value={to} onChange={(e) => setTo(e.target.value)}>
                        <option>{station}</option>
                        {opt.filter((x) => x.key !== from)}
                    </select>
                </label>
            )}
            {kind === "bandwidth" && (
                <label>
                    New rate · Mbit/s
                    <input
                        type="number"
                        step={0.01}
                        value={rate}
                        onChange={(e) => setRate(Number(e.target.value))}
                    />
                </label>
            )}
            <label>
                Logical duration
                <select value={duration} onChange={(e) => setDuration(+e.target.value)}>
                    {[30, 300, 900, 3600, 0].map((n) => (
                        <option key={n} value={n}>
                            {n ? n + " seconds" : "Until restored"}
                        </option>
                    ))}
                </select>
            </label>
            <label>
                Injection · elapsed µs
                <input
                    type="number"
                    placeholder={String(t + 1)}
                    value={custom}
                    min={t + 1}
                    max={end - 1}
                    onChange={(e) => setCustom(e.target.value)}
                />
            </label>
            <p>
                {invalidStart
                    ? "Choose a later tick inside the horizon."
                    : overlap
                      ? "Restore or clear the existing disruption first."
                      : invalid
                        ? "Set a positive rate below nominal."
                        : "Injection at +" +
                          start +
                          " µs · " +
                          (fault.end_us ? "restore " + clock(fault.end_us) : "manual restoration")}
            </p>
            <div className="strip">
                <button
                    className="primary"
                    disabled={!!busy || overlap || invalid || invalidStart || inputs.faults.length >= 16}
                    onClick={() => {
                        setCustom("");
                        run([...inputs.faults, fault], start);
                    }}
                >
                    Inject fault
                </button>
                <button disabled={!!busy || !inputs.faults.length} onClick={() => run([], 0)}>
                    Clear & reset
                </button>
            </div>
            {recent.length > 0 && (
                <>
                    <h3>Observed at this tick · {recent.length} events</h3>
                    {recent
                        .slice(-4)
                        .reverse()
                        .map((e) => (
                            <button key={e.index} className="milestone" onClick={() => inspect(e.task)}>
                                <strong>{e.task}</strong>
                                {e.type === "replacement"
                                    ? "Reassigned → " + data.name(e.to!)
                                    : e.type.replace(".", " ")}{" "}
                                ↗
                            </button>
                        ))}
                </>
            )}
            <h3>Absolute-time scenario · {inputs.faults.length} / 16</h3>
            {inputs.faults.map((f, i) => {
                const active = frame.snap.active_faults?.includes(i + 1);
                return (
                    <div key={i} className="incident">
                        <strong>
                            F{i + 1} · {f.kind} · {f.from}
                            {["bandwidth", "link"].includes(f.kind) ? " → " + f.to : ""}
                        </strong>
                        <p>
                            {active ? "Active" : t < f.start_us ? "Scheduled" : "Restored"} ·{" "}
                            {clock(f.start_us)} → {clock(f.end_us)}{" "}
                            {f.rate ? f.rate / 1e6 + " Mbit/s" : ""}
                        </p>
                        {active && (
                            <button
                                className="action"
                                disabled={!!busy || t >= end}
                                onClick={() =>
                                    run(
                                        inputs.faults.map((x) =>
                                            x === f ? { ...x, end_us: t + 1 } : x,
                                        ),
                                        t + 1,
                                    )
                                }
                            >
                                Restore F{i + 1}
                            </button>
                        )}
                    </div>
                );
            })}
            <p>
                Compare reuses these absolute times under both policies. Reset rewinds the scenario. Use
                Clear & reset to remove it.
            </p>
            <button
                className="action"
                onClick={() =>
                    download("faults", { ...metadata(data, inputs), policy: frame.snap.policy })
                }
            >
                Export scenario JSON
            </button>
        </>
    );
}
export function Method({ data }: { data: Data }) {
    return (
        <>
            <h3>What is ORBIT testing?</h3>
            <p>
                Does choosing where to compute based on the next ground pass help more tasks meet their
                deadlines? Try Compare, then inspect a task.
            </p>
            <h3>Scheduling</h3>
            <p>
                ECF minimizes compute finish. EGD projects ground acceptance as well. Both see the same
                queues and predicted contacts. Neither sees future work or unexpected faults.
            </p>
            <h3>Orbit source · {data.m.dataset_id}</h3>
            <p>
                {data.m.synthetic_elements
                    ? `These ${data.m.satellites.length} spacecraft use fictional orbital elements created for ORBIT. Names and IDs are synthetic. Positions and contacts are predictions from those inputs. Results apply only to this scenario.`
                    : "The local research run uses a frozen CelesTrak GP selection. Positions and contacts are predicted from those elements."}
            </p>
            <h3>Geometry and assumptions</h3>
            <p>
                Skyfield propagates frozen public elements or an explicitly synthetic fixture using SGP4.
                Earth blockage, range limits and station elevation define possible links. FIFO
                processors, payloads and bitrates are synthetic. A transfer occupies one link for
                serialization and light time.
            </p>
            <p>
                Deadlines run from submission. Only complete results accepted by the required station by
                the deadline count as on time. A later acceptance still counts as delivered.
            </p>
            <h3>Limits</h3>
            <p>
                Portable outages are logical events. They can cancel modeled work and trigger up to three
                placements. No native process is killed. These predictions cannot establish real
                connectivity, actual hardware throughput or flight readiness.
            </p>
            {[
                "",
                "docs/orbital-scheduling.md",
                "docs/fault-tolerance.md",
                "docs/interactive-experiments.md",
            ].map((p, i) => (
                <p key={p}>
                    <a
                        target="_blank"
                        rel="noreferrer"
                        href={"https://github.com/batuakdogan/orbit" + (p ? "/blob/main/" + p : "")}
                    >
                        {
                            [
                                "ORBIT repository",
                                "Orbital scheduling",
                                "Native recovery",
                                "Experiment methodology",
                            ][i]
                        }{" "}
                        ↗
                    </a>
                </p>
            ))}
        </>
    );
}
