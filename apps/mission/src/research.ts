import type { Policy } from "./model";
export type Section = "Experiment" | "Compare" | "Tasks" | "Faults" | "Method" | "Demo";
export interface Fault {
    kind: "satellite" | "cpu" | "link" | "bandwidth";
    from: string;
    to: string;
    start_us: number;
    end_us: number | null;
    rate: number;
}
export interface Inputs {
    config: string;
    faults: Fault[];
}
export type Tick = number | null;
export interface Mark {
    at: number;
    action: string;
    executor: string | null;
    attempt: number;
    fault: number;
}
export interface Candidate {
    node: string;
    cpu: number;
    input: Tick;
    start: Tick;
    finish: Tick;
    ground: Tick;
    delivery: Tick;
    reason: string;
}
export interface Task {
    id: string;
    source: string;
    executor: string | null;
    destination: string;
    profile: string;
    work_units: number;
    input_bytes: number;
    output_bytes: number;
    submission_us: number;
    deadline_us: number;
    deadline: string;
    status: string;
    input_ready_us: Tick;
    compute_start_us: Tick;
    compute_finish_us: Tick;
    delivery_us: Tick;
    latency_us: Tick;
    inter_satellite_bytes: number;
    downlink_bytes: number;
    wasted_bytes: number;
    retransmitted_bytes: number;
    retries: number;
    interruptions: number;
    assignments: number;
    computations: number;
    history: Mark[];
    decisions: { at: number; executor: string; candidates: Candidate[] }[];
}
interface Distribution {
    n: number;
    mean: Tick;
    median: Tick;
    p95: Tick;
    p99: Tick;
}
export interface Metrics {
    policy: Policy;
    submitted: number;
    computed: number;
    delivered: number;
    on_time: number;
    late: number;
    undelivered: number;
    deadline_success: Tick;
    offloading_rate: Tick;
    inter_satellite_bytes: number;
    downlink_bytes: number;
    retries: number;
    processors: Record<string, { utilization: number }>;
    latency_us: Distribution;
    states: Record<string, number>;
}
export interface Study {
    metrics: Metrics;
    tasks: Task[];
}
export interface Pair {
    ecf: Study;
    egd: Study;
    matched: {
        both: number;
        only_ecf: number;
        only_egd: number;
        neither: number;
        egd_earlier: number;
        egd_later: number;
        equal: number;
        matched_egd_minus_ecf_us: Distribution;
    };
    worker_ms: number;
    workload_sha256: string;
    nominal?: Record<Policy, Metrics>;
}
export const options = {
    Baseline: {},
    "Light load": { count: 100 },
    "Heavy load": { profile: "analysis" },
    "Limited bandwidth": { pair: 1, ground: 0.5 },
    "Mixed hardware": { cpu: "mixed" },
    "Short deadlines": { deadline: 30 },
};
export function settings(config: string) {
    const c = JSON.parse(config);
    return {
        count: c.count as number,
        seed: c.seed as number,
        deadline: c.deadline_us / 6e7,
        first: c.first_us / 6e7,
        cutoff: c.cutoff_us / 6e7,
        profile: c.profiles.length === 1 ? String(c.profiles[0].id) : "all",
        cpu: c.rates_units_s.length > 1 ? "mixed" : String(c.rates_units_s[0]),
        pair: c.communication.pair_bps / 1e6,
        ground: c.communication.ground_bps / 1e6,
    };
}
export type Settings = ReturnType<typeof settings>;
export const limits = {
    count: [1, 1000],
    seed: [0, 4294967295],
    deadline: [1, 1439],
    first: [0, 1438],
    cutoff: [1, 1439],
    pair: [0.01, 1000],
    ground: [0.01, 1000],
};
export function configuration(base: string, n: number, v: Settings) {
    const c = JSON.parse(base);
    for (const name of Object.keys(limits) as (keyof typeof limits)[]) {
        const [lo, hi] = limits[name],
            x = v[name];
        if (
            x < lo ||
            x > hi ||
            !Number.isSafeInteger(x * (name === "pair" || name === "ground" ? 1000000 : 1))
        )
            throw Error("Check " + name + " range and precision.");
    }
    if (v.first >= v.cutoff || v.cutoff + v.deadline > c.horizon_us / 6e7)
        throw Error("Start must precede cutoff. Cutoff plus deadline must fit the day.");
    if (!["mixed", "50", "100", "200"].includes(v.cpu)) throw Error("Unknown processor profile.");
    if (v.profile !== "all") c.profiles = c.profiles.filter((p: { id: string }) => p.id === v.profile);
    if (!c.profiles.length) throw Error("Unknown workload profile.");
    c.rates_units_s = v.cpu === "mixed" ? [50, 100, 200, 400].slice(0, n) : [Number(v.cpu)];
    Object.assign(c.communication, { ground_bps: v.ground * 1e6, pair_bps: v.pair * 1e6 });
    return JSON.stringify({
        ...c,
        count: v.count,
        seed: v.seed,
        deadline_us: v.deadline * 6e7,
        first_us: v.first * 6e7,
        cutoff_us: v.cutoff * 6e7,
    });
}
export const seconds = (t: Tick) => (t === null ? "—" : (t / 1e6).toFixed(3) + " s");
export const clock = (t: Tick) =>
    t === null
        ? "—"
        : [Math.floor(t / 3.6e9), Math.floor(t / 6e7) % 60, Math.floor(t / 1e6) % 60]
              .map((x) => String(x).padStart(2, "0"))
              .join(":") +
          "." +
          String(Math.floor(t / 1000) % 1000).padStart(3, "0");
export function example(pair: Pair) {
    const possible = pair.egd.tasks.filter((b, i) => {
        const a = pair.ecf.tasks[i];
        return (
            b.id === a.id &&
            a.executor === a.source &&
            b.executor !== b.source &&
            b.delivery_us !== null &&
            a.delivery_us !== null &&
            b.compute_finish_us! > a.compute_finish_us! &&
            b.delivery_us < a.delivery_us
        );
    });
    return possible.find((t) => t.id === "T921") ?? possible[0];
}
export function interpret(pair: Pair) {
    const a = pair.ecf.metrics,
        b = pair.egd.metrics,
        d = b.on_time - a.on_time;
    const cost = b.inter_satellite_bytes - a.inter_satellite_bytes;
    const traffic =
        cost === 0
            ? "the same crosslink traffic"
            : a.inter_satellite_bytes === 0
              ? (b.inter_satellite_bytes < 1e6
                    ? b.inter_satellite_bytes.toLocaleString("en-US") + " B"
                    : (b.inter_satellite_bytes / 1e6).toFixed(2) + " MB") +
                " of crosslink traffic versus zero"
              : (b.inter_satellite_bytes / a.inter_satellite_bytes).toFixed(2) +
                "× the crosslink traffic";
    const same = pair.ecf.tasks?.every((t, i) => {
        const other = pair.egd.tasks[i];
        return (
            t.decisions.length === other.decisions.length &&
            t.decisions.every(
                (d, j) => d.executor === other.decisions[j].executor && d.at === other.decisions[j].at,
            )
        );
    });
    return (
        (same ? "Both policies made identical assignments. " : "") +
        "EGD delivered " +
        (d === 0 ? "the same number of" : Math.abs(d) + (d > 0 ? " more" : " fewer")) +
        (d === 0 ? " tasks on time as" : " tasks on time than") +
        " ECF, with " +
        traffic +
        "."
    );
}
export const signed = (x: number) => (x > 0 ? "+" + x : String(x));
export function measures(a: Metrics, b: Metrics) {
    const rows: { label: string; left: Tick; right: Tick; unit: string; delta: Tick; relative: Tick }[] =
        [];
    function add(label: string, left: Tick, right: Tick, unit = "") {
        const delta = left === null || right === null ? null : right - left;
        rows.push({
            label,
            left,
            right,
            unit,
            delta,
            relative:
                delta === null || !left || !["s", "MB"].includes(unit) ? null : (100 * delta) / left,
        });
    }
    for (const key of ["submitted", "computed", "delivered", "on_time", "late", "undelivered"] as const)
        add(key.replace("_", " "), a[key], b[key]);
    const pct = (x: Tick) => (x === null ? null : 100 * x);
    add("deadline success", pct(a.deadline_success), pct(b.deadline_success), "%");
    for (const field of ["mean", "median", "p95", "p99"] as const) {
        const duration = (x: Tick) => (x === null ? null : x / 1e6);
        add(field + " latency", duration(a.latency_us[field]), duration(b.latency_us[field]), "s");
    }
    add("crosslink", a.inter_satellite_bytes / 1e6, b.inter_satellite_bytes / 1e6, "MB");
    add("downlink", a.downlink_bytes / 1e6, b.downlink_bytes / 1e6, "MB");
    add("offloaded", pct(a.offloading_rate), pct(b.offloading_rate), "%");
    add("transfer retries", a.retries, b.retries);
    return rows;
}
function spreadsheetPrefix(text: string) {
    if (/^[\t\r\n]/.test(text)) return true;
    for (const char of text) {
        if (char.charCodeAt(0) <= 31 || !char.trim()) continue;
        return "=+@-".includes(char);
    }
    return false;
}
export function csv(rows: unknown[][]) {
    return (
        rows
            .map((row) =>
                row
                    .map((x) => {
                        const value = String(x ?? "");
                        return (
                            '"' +
                            (typeof x === "string" && spreadsheetPrefix(value) ? "'" : "") +
                            value.replaceAll('"', '""') +
                            '"'
                        );
                    })
                    .join(","),
            )
            .join("\r\n") + "\r\n"
    );
}
export function recovery(t: Task) {
    const impact = t.history.find(
        (m) => m.action.includes("interrupt") || m.action.includes("invalidated"),
    );
    return impact && t.delivery_us !== null ? t.delivery_us - impact.at : null;
}
