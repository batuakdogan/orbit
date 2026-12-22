import { bytes } from "./model";
import type { Data, Policy } from "./model";
import { csv, interpret, measures, recovery, seconds, signed, example } from "./research";
import type { Inputs, Pair, Task, Metrics, Tick } from "./research";

const policies = ["ecf", "egd"] as const;
export function download(name: string, data: unknown) {
    const table = typeof data === "string";
    const url = URL.createObjectURL(
        new Blob([table ? data : JSON.stringify(data, null, 2)], {
            type: table ? "text/csv;charset=utf-8" : "application/json",
        }),
    );
    const a = document.createElement("a");
    a.href = url;
    a.download = "orbit-" + name + (table ? ".csv" : ".json");
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}
export function metadata(data: Data, inputs: Inputs) {
    return {
        schema: "orbit.study.v1",
        dataset_id: data.m.dataset_id,
        trace_sha256: data.m.trace_sha256,
        epoch: data.m.start_utc,
        configuration: JSON.parse(inputs.config),
        faults: inputs.faults,
        units: {
            time: "microseconds from epoch",
            traffic: "bytes",
            rates: "bit/s",
            cpu: "work units/s",
            ratios: "fraction",
        },
    };
}
function Exports({ pair, inputs, data }: { pair: Pair; inputs: Inputs; data: Data }) {
    const { worker_ms: _workerMs, workload_sha256, ...results } = pair;
    const meta = { ...metadata(data, inputs), workload_sha256, policies };
    const columns = [
        "id",
        "source",
        "executor",
        "profile",
        "submission_us",
        "deadline_us",
        "compute_finish_us",
        "delivery_us",
        "latency_us",
        "status",
        "deadline",
        "assignments",
        "retries",
        "inter_satellite_bytes",
        "downlink_bytes",
        "retransmitted_bytes",
    ] as const;
    return (
        <div className="strip exports">
            <button onClick={() => download("configuration", meta)}>Config JSON</button>
            <button onClick={() => download("results", { ...meta, ...results })}>Results JSON</button>
            <button
                onClick={() =>
                    download(
                        "tasks",
                        csv([
                            ["workload_sha256", "policy", ...columns],
                            ...policies.flatMap((p) =>
                                pair[p].tasks.map((t) => [
                                    workload_sha256,
                                    p,
                                    ...columns.map((c) => t[c]),
                                ]),
                            ),
                        ]),
                    )
                }
            >
                Tasks CSV
            </button>
            <button
                onClick={() =>
                    download(
                        "comparison",
                        csv([
                            [
                                "workload_sha256",
                                "metric",
                                "unit",
                                "ecf",
                                "egd",
                                "delta (pp for %)",
                                "change_pct",
                            ],
                            ...measures(pair.ecf.metrics, pair.egd.metrics).map((r) => [
                                workload_sha256,
                                r.label,
                                r.unit,
                                r.left,
                                r.right,
                                r.delta,
                                r.relative,
                            ]),
                        ]),
                    )
                }
            >
                Summary CSV
            </button>
            {inputs.faults.length > 0 && (
                <button onClick={() => download("faults", meta)}>Faults JSON</button>
            )}
        </div>
    );
}

function Bars({
    name,
    left,
    right,
    scale = 1,
    format,
}: {
    name: string;
    left: number;
    right: number;
    scale?: number;
    format: (n: number) => string;
}) {
    return (
        <div className="paired">
            <span>{name}</span>
            <div>
                {[left, right].map((n, i) => (
                    <div
                        key={i}
                        className={policies[i]}
                        style={{ width: (scale ? (100 * n) / scale : 0) + "%" }}
                    />
                ))}
            </div>
            <strong>{format(left)}</strong>
            <strong>{format(right)}</strong>
        </div>
    );
}
function Distribution({ pair }: { pair: Pair }) {
    const delta = pair.egd.tasks
        .flatMap((t, i) => {
            const x = pair.ecf.tasks[i].latency_us;
            return t.latency_us === null || x === null ? [] : [(t.latency_us - x) / 3.6e9];
        })
        .sort((a, b) => a - b);
    if (!delta.length) return <p>No common deliveries.</p>;
    const bound = Math.max(1, Math.ceil(Math.max(Math.abs(delta[0]), Math.abs(delta.at(-1)!))));
    const x = (n: number) => 40 + (360 * (n / bound + 1)) / 2;
    const d =
        "M" +
        x(-bound) +
        " 141" +
        delta
            .map(
                (v, i) =>
                    "H" + x(v).toFixed(2) + "V" + (141 - (126 * (i + 1)) / delta.length).toFixed(2),
            )
            .join("") +
        "H400";
    return (
        <>
            <svg
                viewBox="0 0 424 174"
                className="cdf"
                role="img"
                aria-label="Empirical cumulative distribution of matched latency difference"
            >
                {[0, 50, 100].map((p) => (
                    <g key={p}>
                        <path stroke="#38414a" d={"M40 " + (141 - 1.26 * p) + "h360"} />
                        <text x={32} textAnchor="end" y={145 - 1.26 * p}>
                            {p}%
                        </text>
                    </g>
                ))}
                {[-bound, 0, bound].map((v) => (
                    <text key={v} x={x(v)} y={160} textAnchor="middle">
                        {signed(v)} h
                    </text>
                ))}
                <path d="M220 15V141" stroke="#97a9b8" strokeDasharray="3 4" />
                <path d={d} fill="none" stroke="#72d5f5" strokeWidth="1.65" />
            </svg>
            <small>
                Cumulative share · EGD − ECF latency · {delta.length} common deliveries. Negative means
                earlier with EGD.
            </small>
        </>
    );
}
const fmt = (x: Tick, unit: string) =>
    x === null ? "—" : x.toLocaleString("en-US", { maximumFractionDigits: unit ? 3 : 0 });
const pp = (n: number) => (100 * n).toFixed(1) + "%";
export function Comparison({
    data,
    inputs,
    pair,
    inspect,
    repeat,
}: {
    data: Data;
    inputs: Inputs;
    pair: Pair;
    inspect: (id: string) => void;
    repeat: () => void;
}) {
    const a = pair.ecf.metrics,
        b = pair.egd.metrics,
        m = pair.matched,
        story = example(pair);
    const max = Math.max(
        a.inter_satellite_bytes,
        b.inter_satellite_bytes,
        a.downlink_bytes,
        b.downlink_bytes,
    );
    return (
        <>
            <div className="overview">
                <div>
                    <small>
                        {data.m.dataset_id} · Seed {JSON.parse(inputs.config).seed} · {a.submitted}{" "}
                        identical tasks ·{" "}
                        {inputs.faults.length
                            ? inputs.faults.length + " injected faults"
                            : "No injected faults"}
                    </small>
                    <h2>{interpret(pair)}</h2>
                </div>
                <button className="action" onClick={repeat}>
                    Run again
                </button>
            </div>
            <div className="legend">
                <span className="ecf">ECF · Earliest Compute Finish</span>
                <span className="egd">EGD · Earliest Ground Delivery</span>
            </div>
            <div className="charts">
                <div>
                    <h3>Deadline outcomes · tasks</h3>
                    {policies.map((p) => {
                        const r = pair[p].metrics;
                        return (
                            <div key={p} className="outcomes">
                                <strong>{p.toUpperCase()}</strong>
                                <div>
                                    {[r.on_time, r.late, r.undelivered].map((n, i) => (
                                        <span
                                            key={i}
                                            title={String(n)}
                                            style={{ width: (100 * n) / r.submitted + "%" }}
                                        />
                                    ))}
                                </div>
                                <strong>{pp(r.deadline_success!)}</strong>
                            </div>
                        );
                    })}
                    <div className="legend outcomeKey">
                        <span>On time</span>
                        <span>Late</span>
                        <span>Undelivered</span>
                    </div>
                    <h3>Network traffic · serialized bytes</h3>
                    <Bars
                        name="Crosslink"
                        left={a.inter_satellite_bytes}
                        right={b.inter_satellite_bytes}
                        scale={max}
                        format={bytes}
                    />
                    <Bars
                        name="Downlink"
                        left={a.downlink_bytes}
                        right={b.downlink_bytes}
                        scale={max}
                        format={bytes}
                    />
                    <h3>Processor utilization · busy / horizon</h3>
                    {Object.keys(a.processors).map((node) => (
                        <Bars
                            key={node}
                            name={data.name(node)}
                            left={a.processors[node].utilization}
                            right={b.processors[node].utilization}
                            format={pp}
                        />
                    ))}
                </div>
                <div>
                    <h3>Delivery latency · paired tasks</h3>
                    <Distribution pair={pair} />
                    <h3>Matched outcomes</h3>
                    <div className="facts">
                        {[
                            ["Both", m.both],
                            ["Neither", m.neither],
                            ["ECF only", m.only_ecf],
                            ["EGD only", m.only_egd],
                            ["Earlier with EGD", m.egd_earlier],
                            ["Later with EGD", m.egd_later],
                            ["Same latency", m.equal],
                            ["Median Δ", seconds(m.matched_egd_minus_ecf_us.median)],
                        ].map(([k, v]) => (
                            <div key={k}>
                                {k}
                                <strong>{v}</strong>
                            </div>
                        ))}
                    </div>
                    {story && (
                        <button className="action primary" onClick={() => inspect(story.id)}>
                            Inspect {story.id} · Later compute, earlier delivery →
                        </button>
                    )}
                </div>
            </div>
            {pair.nominal && (
                <>
                    <h3>Fault impact · change from same policy without injection</h3>
                    {policies.map((p) => (
                        <Impact
                            key={p}
                            nominal={pair.nominal![p]}
                            policy={p}
                            tasks={pair[p].tasks}
                            metrics={pair[p].metrics}
                        />
                    ))}
                </>
            )}
            <h3>Measurements · EGD minus ECF</h3>
            <div className="scroll">
                <table>
                    <thead>
                        <tr>
                            {["Measure", "ECF", "EGD", "Difference", "Relative"].map((h) => (
                                <th key={h}>{h}</th>
                            ))}
                        </tr>
                    </thead>
                    <tbody>
                        {measures(a, b).map(({ label, left, right, unit, delta, relative }) => (
                            <tr key={label}>
                                <td>
                                    {label}
                                    {unit && " · " + unit}
                                </td>
                                <td>{fmt(left, unit)}</td>
                                <td>{fmt(right, unit)}</td>
                                <td>
                                    {delta && delta > 0 ? "+" : ""}
                                    {fmt(delta, unit)}
                                    {unit === "%" ? " pp" : ""}
                                </td>
                                <td>{relative === null ? "—" : signed(+relative.toFixed(1)) + "%"}</td>
                            </tr>
                        ))}
                    </tbody>
                </table>
            </div>
            <p>
                Rates use all submitted tasks. Offloading uses the final assignment. Latency runs from
                submission to required ground acceptance among each policy’s deliveries. P95 and P99 use
                nearest ranks. MB = 10⁶ bytes. A dash indicates no sample or undefined ratio.
            </p>
            <h3>Reproducibility · {pair.worker_ms.toFixed(0)} ms in worker</h3>
            <small className="digest">Workload SHA-256 · {pair.workload_sha256}</small>
            <Exports pair={pair} inputs={inputs} data={data} />
        </>
    );
}
function Impact({
    nominal,
    policy,
    tasks,
    metrics: m,
}: {
    nominal: Metrics;
    policy: Policy;
    tasks: Task[];
    metrics: Metrics;
}) {
    const durations = tasks.map(recovery).filter((n): n is number => n !== null);
    return (
        <p>
            <b>{policy.toUpperCase()}</b> · {signed(m.undelivered - nominal.undelivered)} undelivered ·{" "}
            {signed(m.on_time - nominal.on_time)} on time ·{" "}
            {signed((m.states.failed ?? 0) - (nominal.states.failed ?? 0))} failed ·{" "}
            {tasks.reduce((n, t) => n + Math.max(0, t.assignments - 1), 0)} reassignments ·{" "}
            {bytes(tasks.reduce((n, t) => n + t.retransmitted_bytes, 0))} resent · {durations.length}{" "}
            accepted after interruption or invalidation · mean recovery to ground{" "}
            {seconds(durations.length ? durations.reduce((x, y) => x + y, 0) / durations.length : null)}{" "}
            · mean latency Δ{" "}
            {seconds(
                m.latency_us.mean === null || nominal.latency_us.mean === null
                    ? null
                    : m.latency_us.mean - nominal.latency_us.mean,
            )}
        </p>
    );
}
