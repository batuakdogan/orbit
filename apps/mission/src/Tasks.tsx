import { useState } from "react";
import type { Policy, Data } from "./model";
import { bytes } from "./model";
import type { Study, Pair, Task, Tick } from "./research";
import { clock, seconds, recovery } from "./research";

export function Tasks({
    study,
    data,
    inspect,
}: {
    study: Study;
    data: Data;
    inspect: (id: string) => void;
}) {
    const [search, setSearch] = useState(""),
        [source, setSource] = useState(""),
        [executor, setExecutor] = useState(""),
        [state, setState] = useState(""),
        [deadline, setDeadline] = useState(""),
        [route, setRoute] = useState(""),
        [delivery, setDelivery] = useState(""),
        [order, setOrder] = useState("submission_us"),
        [page, setPage] = useState(0);
    const sat = data.m.satellites.map((s) => String(s.id));
    const filter = (
        name: string,
        value: string,
        options: string[],
        set: (x: string) => void,
        satellite = false,
    ) => (
        <select
            aria-label={name}
            value={value}
            onChange={(e) => {
                set(e.target.value);
                setPage(0);
            }}
        >
            <option value="">{name}</option>
            {options.map((id) => (
                <option value={id} key={id}>
                    {satellite ? data.name(id) : id.replaceAll("_", " ")}
                </option>
            ))}
        </select>
    );
    const rows = study.tasks.filter(
        (t) =>
            t.id.includes(search.trim().toUpperCase()) &&
            (!source || source === t.source) &&
            (!executor || executor === t.executor) &&
            (!state || state === t.status) &&
            (!deadline || deadline === t.deadline) &&
            (!route ||
                (route === "affected"
                    ? t.history.some((m) => m.fault)
                    : route === "reassigned"
                      ? t.assignments > 1
                      : t.executor && (t.source === t.executor) === (route === "local"))) &&
            (!delivery || (delivery === "delivered") === (t.delivery_us !== null)),
    );
    const value = (t: Task) => Number(t[order as keyof Task] ?? Infinity);
    rows.sort((x, y) =>
        order === "id" ? Number(x.id.slice(1)) - Number(y.id.slice(1)) : value(x) - value(y),
    );
    const first = page * 30;
    return (
        <>
            <div className="filters">
                <input
                    aria-label="Search tasks"
                    placeholder="Task ID"
                    type="search"
                    value={search}
                    onChange={(e) => {
                        setSearch(e.target.value);
                        setPage(0);
                    }}
                />
                {filter("Source", source, sat, setSource, true)}
                {filter("Executor", executor, sat, setExecutor, true)}
                {filter("State", state, [...new Set(study.tasks.map((t) => t.status))], setState)}
                {filter("Deadline", deadline, ["met", "missed", "pending"], setDeadline)}
                {filter("Route", route, ["local", "offloaded", "affected", "reassigned"], setRoute)}
                {filter("Delivery", delivery, ["delivered", "undelivered"], setDelivery)}
            </div>
            <div className="strip">
                <small>{rows.length} tasks · elapsed time</small>
                <select
                    aria-label="Sort tasks"
                    value={order}
                    onChange={(e) => {
                        setOrder(e.target.value);
                        setPage(0);
                    }}
                >
                    {[
                        "submission_us",
                        "id",
                        "compute_finish_us",
                        "delivery_us",
                        "deadline_us",
                        "latency_us",
                    ].map((k) => (
                        <option value={k} key={k}>
                            Sort by {k.replace("_us", "").replaceAll("_", " ")}
                        </option>
                    ))}
                </select>
                <button disabled={!page} onClick={() => setPage(page - 1)}>
                    Previous
                </button>
                <span>
                    {page + 1} / {Math.max(1, Math.ceil(rows.length / 30))}
                </span>
                <button disabled={first + 30 >= rows.length} onClick={() => setPage(page + 1)}>
                    Next
                </button>
            </div>
            <div className="scroll">
                <table>
                    <thead>
                        <tr>
                            {[
                                "Task",
                                "Source",
                                "Executor",
                                "Submitted",
                                "Computed",
                                "Accepted",
                                "Deadline",
                                "State",
                            ].map((s) => (
                                <th key={s}>{s}</th>
                            ))}
                        </tr>
                    </thead>
                    <tbody>
                        {rows.slice(first, first + 30).map((t) => (
                            <tr key={t.id} onClick={() => inspect(t.id)}>
                                <td>
                                    <button>{t.id}</button>
                                </td>
                                <td>{t.source}</td>
                                <td>{t.executor ?? "—"}</td>
                                <td>{clock(t.submission_us)}</td>
                                <td>{clock(t.compute_finish_us)}</td>
                                <td>{clock(t.delivery_us)}</td>
                                <td className={t.deadline === "missed" ? "caution" : ""}>
                                    {clock(t.deadline_us)} · {t.deadline}
                                </td>
                                <td>{t.status.replaceAll("_", " ")}</td>
                            </tr>
                        ))}
                    </tbody>
                </table>
            </div>
            {!rows.length && <p>No matching submissions in this observation.</p>}
        </>
    );
}

export function Detail({
    task: t,
    pair,
    follow,
    policy,
    data,
}: {
    task: Task;
    pair?: Pair;
    policy: Policy;
    data: Data;
    follow: (i: number) => void;
}) {
    const start = (name: string) => t.history.findLast((m) => m.action === name)?.at ?? null;
    const diff = (end: Tick, begin: Tick) =>
        end === null || begin === null ? "—" : seconds(end - begin);
    const other = pair?.[policy === "egd" ? "ecf" : "egd"].tasks.find((x) => x.id === t.id);
    // A replacement can be midway through retransmission. Pair each arrival
    // only with the preceding start from that assignment.
    const received = t.history.findLastIndex((m) => m.action === "Input received");
    const sent =
        received < 0
            ? null
            : (t.history.slice(0, received).findLast((m) => m.action === "Input started")?.at ?? null);
    const durations = [
        ["Input transfer", diff(start("Input received"), sent)],
        ["CPU queue", diff(t.compute_start_us, t.input_ready_us)],
        ["Computation", diff(t.compute_finish_us, t.compute_start_us)],
        ["Ground wait", diff(start("Downlink started"), t.compute_finish_us)],
        ["Transmission", diff(t.delivery_us, start("Downlink started"))],
        ["Total latency", seconds(t.latency_us)],
    ];
    return (
        <>
            <div className="overview">
                <div>
                    <small>
                        {t.profile} · {t.work_units} work units · {t.input_bytes.toLocaleString("en-US")}{" "}
                        B in / {t.output_bytes.toLocaleString("en-US")} B out
                    </small>
                    <h2>
                        {t.id} · {data.name(t.source)} →{" "}
                        {t.executor ? data.name(t.executor) : "Unassigned"} → {t.destination}
                    </h2>
                </div>
                <button className="action primary" onClick={() => follow(0)}>
                    Follow task →
                </button>
            </div>
            <p>
                {t.status.replaceAll("_", " ")} · deadline {clock(t.deadline_us)} · {t.deadline} ·
                Assignments {t.assignments} · Compute starts {t.computations} · Transfer retries{" "}
                {t.retries} · {bytes(t.inter_satellite_bytes)} crosslink
            </p>
            {other && (
                <p>
                    Ground acceptance · {policy.toUpperCase()} {clock(t.delivery_us)} vs{" "}
                    {policy === "egd" ? "ECF" : "EGD"} {clock(other.delivery_us)} via{" "}
                    {other.executor ?? "unassigned"}. Latency difference{" "}
                    {diff(t.latency_us, other.latency_us)}.
                </p>
            )}
            {t.history.some((m) => m.fault) && (
                <p className="caution">
                    Simulated disruption · {t.interruptions} interruptions · {bytes(t.wasted_bytes)}{" "}
                    discarded · {bytes(t.retransmitted_bytes)} retransmitted · recovery to ground{" "}
                    {seconds(recovery(t))}
                </p>
            )}
            <div className="charts">
                <div>
                    <h3>Observed events · elapsed · select to replay</h3>
                    {t.history.map((m, i) => (
                        <button className="milestone" key={i} onClick={() => follow(i)}>
                            <strong>{clock(m.at)}</strong>
                            <span>
                                {m.action}
                                {m.fault ? " · F" + m.fault : ""}
                            </span>
                            <small>
                                {m.attempt ? "#" + m.attempt + " · " + (m.executor ?? "—") : ""}
                            </small>
                        </button>
                    ))}
                </div>
                <div>
                    <h3>Durations · latest legs</h3>
                    {durations.map(([label, d]) => (
                        <div className="row" key={label}>
                            <span>{label}</span>
                            <strong>{d}</strong>
                        </div>
                    ))}
                    <p>
                        Each transfer shows the latest completed attempt. Total latency includes retries
                        and waiting. Only ground acceptance counts as delivery.
                    </p>
                </div>
            </div>
            {t.decisions.map((d, i) => (
                <div key={i}>
                    <h3>
                        Scheduling decision {i + 1} · {clock(d.at)}
                    </h3>
                    <p>
                        {data.name(d.executor)} selected by{" "}
                        {policy === "ecf"
                            ? "earliest compute finish. Ground times are diagnostics only"
                            : d.candidates.some((c) => c.delivery !== null)
                              ? "earliest predicted ground acceptance, then compute finish"
                              : "compute finish because no candidate had a feasible ground delivery"}
                        . Numeric ID breaks remaining ties. Times are forecasts at assignment, before
                        later submissions or surprises.
                    </p>
                    <div className="scroll">
                        <table>
                            <thead>
                                <tr>
                                    {[
                                        "Executor",
                                        "CPU free",
                                        "Input ready",
                                        "CPU start",
                                        "Finish",
                                        "Ground start",
                                        "Acceptance",
                                    ].map((x) => (
                                        <th key={x}>{x}</th>
                                    ))}
                                </tr>
                            </thead>
                            <tbody>
                                {[...d.candidates]
                                    .sort(
                                        (a, b) =>
                                            Number(b.node === d.executor) -
                                            Number(a.node === d.executor),
                                    )
                                    .map((p) => (
                                        <tr
                                            key={p.node}
                                            className={p.node === d.executor ? "winner" : ""}
                                        >
                                            <td>
                                                {p.node} {p.node === t.source ? "local" : "remote"}{" "}
                                                {p.node === d.executor ? "✓" : ""}
                                            </td>
                                            <td>
                                                {p.reason.startsWith("Processor") ? "—" : clock(p.cpu)}
                                            </td>
                                            {p.reason ? (
                                                <td colSpan={5}>{p.reason}</td>
                                            ) : (
                                                <>
                                                    {[
                                                        p.input,
                                                        p.start,
                                                        p.finish,
                                                        p.ground,
                                                        p.delivery,
                                                    ].map((n, i) => (
                                                        <td key={i}>{clock(n)}</td>
                                                    ))}
                                                </>
                                            )}
                                        </tr>
                                    ))}
                            </tbody>
                        </table>
                    </div>
                </div>
            ))}
        </>
    );
}
