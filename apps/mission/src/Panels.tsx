import { useEffect, useMemo, useState } from "react";
import type { ReactNode } from "react";
import { Icon, Tool } from "./icons";
import type { Activity, Data, Layers, Policy } from "./model";
import { bundle, bytes, elapsed, utc } from "./model";
import type { Frame } from "./run";
import type { ControlProps } from "./Timeline";
import { geodetic } from "./earth";

export const panels = {
    setup: "Experiment",
    sat: "Satellite catalog",
    layers: "Layers",
    settings: "Display settings",
} as const;
export type Panel = keyof typeof panels;
export function PolicyMenu({
    policy,
    disabled,
    set,
}: {
    policy: Policy;
    disabled: boolean;
    set: (p: Policy) => void;
}) {
    return (
        <label
            className="select"
            title="ECF · Earliest Compute Finish / EGD · Earliest Ground Delivery. Changing policy resets time."
        >
            <select
                aria-label="Scheduling policy"
                value={policy}
                disabled={disabled}
                onChange={(e) => set(e.target.value as Policy)}
            >
                <option value="ecf">ECF</option>
                <option value="egd">EGD</option>
            </select>
            <Icon name="arrow" size={16} />
        </label>
    );
}
function Row({ label, children }: { label: string; children: ReactNode }) {
    return (
        <div className="row">
            <span>{label}</span>
            <strong>{children}</strong>
        </div>
    );
}
function Heading({ label, close }: { label: string; close: () => void }) {
    return (
        <div className="heading">
            <h2>{label}</h2>
            <Tool icon="close" label={"Close " + label} onClick={close} />
        </div>
    );
}
const options: Record<keyof Layers, string> = {
    labels: "Satellite labels",
    paths: "Earth-fixed trajectories",
    station: "Ground station",
    contacts: "Geometric opportunities",
    transfers: "Active transfers",
    history: "Transfer history",
    clouds: "Illustrative clouds",
    lights: "City lights",
    stars: "Starfield",
};
export function Sidebar({
    panel,
    close,
    select,
    frame,
    data,
    layers,
    toggle,
    command,
    busy,
    selected,
}: ControlProps & {
    panel: Panel;
    close: () => void;
    select: (id: string) => void;
    layers: Layers;
    toggle: (key: keyof Layers) => void;
}) {
    const [search, setSearch] = useState("");
    const { info, m } = data,
        { snap } = frame;
    const sats = m.satellites.filter((s) =>
        (s.name + " " + s.id).toLowerCase().includes(search.trim().toLowerCase()),
    );
    return (
        <aside className="sidebar" aria-label={panels[panel]}>
            <Heading label={panels[panel]} close={close} />
            {panel === "sat" ? (
                <>
                    <label className="search">
                        <Icon name="search" size={17} />
                        <input
                            aria-label="Find satellite"
                            type="search"
                            placeholder="Name or catalog ID"
                            value={search}
                            onChange={(e) => setSearch(e.target.value)}
                        />
                    </label>
                    <h3>Spacecraft · {sats.length}</h3>
                    {sats.map((s) => {
                        const cpu = snap.satellites.find((a) => a.id === String(s.id))!;
                        return (
                            <button
                                key={s.id}
                                className="catalog"
                                aria-pressed={String(s.id) === selected}
                                onClick={() => select(String(s.id))}
                            >
                                <span>
                                    {s.name}
                                    <small>
                                        {s.id} ·{" "}
                                        {cpu.active_task
                                            ? "Computing " + cpu.active_task
                                            : cpu.queued
                                              ? cpu.queued + " queued"
                                              : "Idle"}
                                    </small>
                                </span>
                                <Icon name="expand" size={16} />
                            </button>
                        );
                    })}
                    {!sats.length && <p>No matching spacecraft.</p>}
                </>
            ) : panel === "setup" ? (
                <>
                    <h3>Frozen experiment</h3>
                    <Row label="Policy">
                        <PolicyMenu
                            policy={snap.policy}
                            disabled={!!busy}
                            set={(v) => command("policy", v)}
                        />
                    </Row>
                    <p>
                        {snap.policy === "egd" ? "Earliest Ground Delivery" : "Earliest Compute Finish"}.
                        Switching policy restarts the same workload at zero.
                    </p>
                    <Row label="Spacecraft">{m.satellites.length}</Row>
                    <Row label="Stations">1 · {m.station.id}</Row>
                    <Row label="Start · UTC">{utc(data.epoch, 0).slice(0, 16).replace("T", " ")}</Row>
                    <Row label="Duration">{elapsed(m.horizon_us)}</Row>
                    <Row label="Dataset">{m.dataset_id}</Row>
                    <h3>Synthetic workload</h3>
                    <Row label="Tasks">{info.count}</Row>
                    <Row label="Seed">{info.seed}</Row>
                    <Row label="Pair rate">{info.communication.pair_bps / 1e6} Mbit/s</Row>
                    <Row label="Ground rate">{info.communication.ground_bps / 1e6} Mbit/s</Row>
                    <button className="action" disabled={!!busy} onClick={() => command("reset")}>
                        Reset experiment
                    </button>
                </>
            ) : (
                <>
                    {Object.entries(options)
                        .filter(
                            ([k]) =>
                                (k === "lights" || k === "stars" || k === "clouds") ===
                                (panel === "settings"),
                        )
                        .map(([k, label]) => (
                            <label key={k} className="toggle">
                                <input
                                    type="checkbox"
                                    checked={layers[k as keyof Layers]}
                                    onChange={() => toggle(k as keyof Layers)}
                                />
                                {label}
                            </label>
                        ))}
                    {panel === "layers" ? (
                        <>
                            <h3>Scene key</h3>
                            <p>
                                Short paths show predicted positions relative to rotating Earth. Cyan
                                marks selection or an active source. Markers are symbolic.
                            </p>
                            <p>
                                Dashed lines show geometric opportunity. Cyan arrows carry input, amber
                                arrows carry results. White ticks on the ruler mark completed transfers.
                            </p>
                        </>
                    ) : (
                        <>
                            <h3>Map credits</h3>
                            <p>
                                Static cloud mask for illustration only. No current weather data. Adapted
                                for opacity and lighting from{" "}
                                <a
                                    href="https://www.solarsystemscope.com/textures/"
                                    target="_blank"
                                    rel="noreferrer"
                                >
                                    Solar System Scope
                                </a>{" "}
                                ·{" "}
                                <a
                                    href="https://creativecommons.org/licenses/by/4.0/"
                                    target="_blank"
                                    rel="noreferrer"
                                >
                                    CC BY 4.0
                                </a>
                                .
                            </p>
                            <p>
                                NASA Earth Observatory · Blue Marble Next Generation, December 2004. Reto
                                Stöckli, NASA/GSFC. Black Marble 2016 · Joshua Stevens, Suomi NPP VIIRS
                                data from Miguel Román, NASA/GSFC.
                            </p>
                            <p>
                                Static composites. Lighting follows experiment UTC. The station and
                                resource model are synthetic.
                            </p>
                            <a href={bundle + "cesium/LICENSE.md"}>CesiumJS license</a> ·{" "}
                            <a href={bundle + "plex-license.txt"}>Plex Sans</a> ·{" "}
                            <a href={bundle + "mono-license.txt"}>Mono</a>
                            <h3>Keyboard</h3>
                            <p>
                                Space to play or pause. Home for global view. Escape closes panels. On
                                the timeline, use arrows for minutes or Shift + arrows for hours.
                            </p>
                        </>
                    )}
                </>
            )}
        </aside>
    );
}
const coordinate = (value: number, positive: string, negative: string) =>
    Math.abs(value).toFixed(3) + "° " + (value >= 0 ? positive : negative);
export function Inspector({
    frame,
    data,
    selected,
    close,
    focus,
    tracked,
    track,
    path,
    togglePath,
    command,
}: ControlProps & {
    close: () => void;
    focus: () => void;
    tracked: boolean;
    track: () => void;
    path: boolean;
    togglePath: () => void;
}) {
    const { snap, log } = frame,
        t = snap.cursor_us;
    const { m } = data,
        site = selected === m.station.id;
    const i = m.satellites.findIndex((s) => String(s.id) === selected);
    const cpu = snap.satellites.find((s) => s.id === selected);
    const p = site
        ? { lat: m.station.latitude_deg, lon: m.station.longitude_deg, alt: m.station.height_m / 1000 }
        : geodetic(data, i, t);
    const totals = useMemo(() => {
        let computed = 0,
            sent = 0;
        for (const e of log)
            if (e.from === selected) {
                if (e.type === "compute.finish") computed++;
                if (e.type === "input.arrive" || e.type === "downlink.accept") sent += e.bytes!;
            }
        return { computed, sent };
    }, [log, selected]);
    const contacts = snap.contacts.filter((x) => x.first === selected || x.second === selected);
    const flows = snap.transfers.filter((x) => x.source === selected || x.destination === selected);
    const passes = data.passes.filter(
        (w) => (site || String(w.catalog_id) === selected) && w.end_us > t,
    );
    return (
        <aside className="inspector" aria-label="Object inspector">
            <Heading label={data.name(selected)} close={close} />
            <small>
                {site
                    ? "Synthetic ground station"
                    : data.idLabel + " " + selected + " · " + (tracked ? "Tracking" : "Selected")}
            </small>
            <div className="actions">
                <button className="action" onClick={focus}>
                    Focus
                </button>
                {!site && (
                    <>
                        <button className="action" aria-pressed={tracked} onClick={track}>
                            {tracked ? "Untrack" : "Track"}
                        </button>
                        <button className="action" aria-pressed={path} onClick={togglePath}>
                            {path ? "Hide path" : "Show path"}
                        </button>
                    </>
                )}
            </div>
            <h3>
                {site ? "WGS84 station" : "Predicted orbit"} · {utc(data.epoch, t).slice(11, 19)} UTC
            </h3>
            <Row label="Latitude">{coordinate(p.lat, "N", "S")}</Row>
            <Row label="Longitude">{coordinate(p.lon, "E", "W")}</Row>
            <Row label="Ellipsoid height">
                {site ? m.station.height_m + " m" : p.alt.toFixed(2) + " km"}
            </Row>
            {"speed" in p && <Row label="ITRS speed · approx.">{p.speed.toFixed(2)} km/s</Row>}
            {site ? (
                <>
                    <Row label="Elevation mask">{m.station.mask_deg}°</Row>
                    <Row label="Results accepted">{snap.delivered}</Row>
                    <Row label="On time">{snap.on_time}</Row>
                </>
            ) : (
                cpu && (
                    <>
                        <Row label="Element epoch">
                            {m.satellites[i].epoch.slice(0, 16).replace("T", " ")}
                        </Row>
                        <h3>Synthetic processor</h3>
                        <Row label="Execution">
                            {cpu.active_task ? "Computing " + cpu.active_task : "Idle"}
                        </Row>
                        <Row label="Queue">{cpu.queued}</Row>
                        <Row label="Utilization">
                            {cpu.utilization === null ? "—" : (cpu.utilization * 100).toFixed(2) + "%"}
                        </Row>
                        <Row label="Completed">{frame.dropped ? "—" : totals.computed}</Row>
                        <Row label="Completed payloads">{frame.dropped ? "—" : bytes(totals.sent)}</Row>
                    </>
                )
            )}
            <h3>Communication</h3>
            <Row label="Visible now">
                {contacts.map((x) => data.name(x.first === selected ? x.second : x.first)).join(", ") ||
                    "None"}
            </Row>
            {!flows.length && <Row label="Active transfers">None</Row>}
            {flows.map((x) => (
                <div key={x.task} className="flow">
                    <Row label={x.task + " · " + x.type}>
                        {x.source} → {x.destination}
                    </Row>
                    <Row label="Serialized">
                        {bytes(x.serialized_bytes)} / {bytes(x.payload_bytes)}
                    </Row>
                </div>
            ))}
            <h3>Ground passes · UTC</h3>
            {!passes.length && <p>No further passes in this experiment.</p>}
            {passes.slice(0, site ? 5 : 2).map((w) => (
                <button
                    key={w.start_us + "-" + w.catalog_id}
                    className="catalog"
                    title="Seek to contact opening"
                    onClick={() => command("seek", w.start_us)}
                >
                    <span>
                        {site ? data.name(String(w.catalog_id)) : m.station.id}
                        <small>
                            {utc(data.epoch, w.start_us).slice(11, 19)} ·{" "}
                            {w.start_us <= t
                                ? elapsed(w.end_us - t) + " remaining"
                                : elapsed(w.end_us - w.start_us)}
                        </small>
                    </span>
                    <Icon name="expand" size={16} />
                </button>
            ))}
        </aside>
    );
}
const titles: Record<string, string> = {
    submit: "Submitted",
    assign: "Assigned",
    "compute.start": "Compute started",
    "compute.finish": "Computed",
    "downlink.start": "Downlink started",
    "downlink.accept": "Ground accepted",
    "input.start": "Input started",
    "input.arrive": "Input arrived",
    "deadline.missed": "Deadline missed",
    "input.interrupt": "Input interrupted",
    "downlink.interrupt": "Downlink interrupted",
};

export function Console({
    frame,
    data,
    close,
    selected,
    command,
}: ControlProps & { close: () => void }) {
    const [filter, setFilter] = useState(""),
        [only, setOnly] = useState(false);
    const [anchor, setAnchor] = useState<number>();
    const [page, setPage] = useState(0);
    const task = filter.trim().toUpperCase();
    const assignment =
        task &&
        frame.log.find(
            (e) => e.task === task && e.type === "assign" && (anchor === undefined || e.index <= anchor),
        );
    const rows = useMemo(
        () =>
            frame.log
                .filter(
                    (e) =>
                        (anchor === undefined || e.index <= anchor) &&
                        (!only || !selected || e.from === selected || e.to === selected) &&
                        (assignment
                            ? e.task === task
                            : !filter ||
                              [e.task, e.from, e.to, titles[e.type]]
                                  .join(" ")
                                  .toLowerCase()
                                  .includes(filter.toLowerCase())),
                )
                .reverse(),
        [frame.log, anchor, filter, only, selected, assignment, task],
    );
    const freeze = () => {
        if (anchor === undefined) setAnchor(frame.snap.event_count);
    };
    return (
        <section className="console" aria-label="Event history">
            <div className="heading">
                <h2>Events</h2>
                <input
                    type="search"
                    placeholder="Task, ID, event"
                    aria-label="Filter events"
                    value={filter}
                    onChange={(e) => {
                        setFilter(e.target.value);
                        setPage(0);
                    }}
                />
                {selected && (
                    <button
                        onClick={() => {
                            setOnly(!only);
                            setPage(0);
                        }}
                        aria-pressed={only}
                    >
                        {selected}
                    </button>
                )}
                <button
                    onClick={() => {
                        setAnchor(anchor === undefined ? frame.snap.event_count : undefined);
                        setPage(0);
                    }}
                >
                    {anchor === undefined ? "Freeze" : "Follow"}
                </button>
                <button disabled={page === 0} onClick={() => setPage(page - 1)}>
                    Newer
                </button>
                <button
                    disabled={rows.length <= (page + 1) * 80}
                    onClick={() => {
                        freeze();
                        setPage(page + 1);
                    }}
                >
                    Older
                </button>
                <Tool icon="close" label="Close events" onClick={close} />
            </div>
            {assignment && (
                <div className="route">
                    Task {task} · Source {data.name(assignment.from)} · Executor{" "}
                    {data.name(assignment.to!)} · Required destination {data.m.station.id}
                </div>
            )}
            <div
                className="entries"
                key={page}
                onScroll={(e) => {
                    if (e.currentTarget.scrollTop > 0) freeze();
                }}
            >
                {!rows.length && <p>No matching events at this time.</p>}
                {rows.slice(page * 80, page * 80 + 80).map((e) => (
                    <button
                        className="entry"
                        key={e.index}
                        title={"Seek to event " + e.id + " · " + e.at_us + " μs"}
                        onClick={() => command("seek", e.at_us)}
                    >
                        <span>{utc(data.epoch, e.at_us).slice(11, 23)} UTC</span>
                        <span>{e.task}</span>
                        <span
                            className={
                                e.late || e.type === "deadline.missed"
                                    ? "warn"
                                    : e.type === "downlink.accept"
                                      ? "ok"
                                      : ""
                            }
                        >
                            {titles[e.type]}
                            {e.late ? " late" : ""}
                        </span>
                        <span>
                            {e.from}
                            {e.to ? " → " + e.to : ""}
                        </span>
                        <span>{e.bytes ? bytes(e.bytes) : ""}</span>
                    </button>
                ))}
            </div>
        </section>
    );
}

export function Recent({ frame, data }: { frame: Frame; data: Data }) {
    const event = frame.log.findLast(
        (e: Activity) => e.type === "downlink.accept" || e.type === "input.arrive",
    );
    const [visible, setVisible] = useState<Activity>();
    useEffect(() => {
        if (!event) return;
        setVisible(event);
        const timer = setTimeout(() => setVisible(undefined), 2000);
        return () => clearTimeout(timer);
    }, [event]);
    if (!event || visible !== event || frame.snap.cursor_us - event.at_us > frame.snap.speed * 2e6)
        return null;
    return (
        <span className="recent">
            History · {utc(data.epoch, event.at_us).slice(11, 23)} UTC · {event.task} · {event.from} →{" "}
            {event.to} · {titles[event.type]}
        </span>
    );
}
