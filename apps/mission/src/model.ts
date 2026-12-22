declare const __BUNDLE__: string;
export const base = new URL(import.meta.env.BASE_URL, document.baseURI).href;
export const bundle = base + "bundles/" + __BUNDLE__ + "/";
export type Policy = "egd" | "ecf";
export const speeds = [1, 10, 60, 100, 600, 1000, 3600];
export const hour = 3_600_000_000;
export interface Satellite {
    id: number;
    name: string;
    epoch: string;
}
interface Station {
    id: string;
    latitude_deg: number;
    longitude_deg: number;
    height_m: number;
    mask_deg: number;
}
export interface Manifest {
    blocks: { rows: number; sha256: string }[];
    synthetic_elements: boolean;
    schema: string;
    encoding: string;
    dataset_id: string;
    dataset_sha256: string;
    trace_sha256: string;
    start_utc: string;
    horizon_us: number;
    rows: number;
    step_us: number;
    bytes: number;
    sha256: string;
    frame: string;
    distance: string;
    time: string;
    satellites: Satellite[];
    station: Station;
    station_xyz_m: [number, number, number];
    max_error_m: number;
}
export interface WindowTime {
    start_us: number;
    end_us: number;
}
export interface Pass extends WindowTime {
    catalog_id: number;
    max_elevation_deg: number;
}
interface Trace {
    schema: string;
    dataset_id: string;
    dataset_sha256: string;
    start_utc: string;
    settings: { station: Station; horizon_us: number };
    catalog_ids: number[];
    ground: Pass[];
    inter_satellite: (WindowTime & { pair: number[] })[];
}
export interface Activity {
    id: number | bigint;
    index: number;
    at_us: number;
    type: string;
    task: string;
    from: string;
    to?: string;
    bytes?: number;
    late?: boolean;
}
export interface Snapshot {
    state: string;
    policy: Policy;
    active_faults?: number[];
    cursor_us: number;
    now_us: number;
    events: number;
    event_count: number;
    speed: number;
    submitted: number;
    computed: number;
    delivered: number;
    on_time: number;
    late: number;
    deadlines_missed: number;
    pending: number;
    satellites: {
        id: string;
        active_task: string | null;
        queued: number;
        utilization: number | null;
        busy_us: number;
    }[];
    contacts: (WindowTime & { first: string; second: string; type: string; disrupted: boolean })[];
    transfers: {
        source: string;
        destination: string;
        type: string;
        task: string;
        start_us: number;
        arrival_us: number;
        serialized_bytes: number;
        payload_bytes: number;
    }[];
}
export interface Layers {
    labels: boolean;
    paths: boolean;
    station: boolean;
    contacts: boolean;
    transfers: boolean;
    history: boolean;
    clouds: boolean;
    lights: boolean;
    stars: boolean;
}
export const initialLayers: Layers = {
    labels: true,
    paths: true,
    station: true,
    contacts: true,
    transfers: true,
    history: true,
    clouds: true,
    lights: true,
    stars: true,
};
export const two = (n: number) => String(n).padStart(2, "0");
export function elapsed(us: number) {
    const s = Math.floor(us / 1e6);
    return [Math.floor(s / 3600), Math.floor(s / 60) % 60, s % 60].map(two).join(":");
}
export function utc(epoch: number, us: number) {
    return new Date(epoch + Math.floor(us / 1000)).toISOString();
}
export function dateLabel(epoch: number, us: number) {
    const d = new Date(epoch + Math.floor(us / 1000));
    return (
        two(d.getUTCDate()) +
        " " +
        "JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC".split(" ")[d.getUTCMonth()] +
        " " +
        d.getUTCFullYear()
    );
}
export function bytes(n: number) {
    return n >= 1e6 ? (n / 1e6).toFixed(2) + " MB" : n >= 1e3 ? (n / 1e3).toFixed(1) + " kB" : n + " B";
}
function requireData(ok: boolean) {
    if (!ok)
        throw Error("Geometry and experiment do not match. Regenerate the display export and restart.");
}
async function digest(data: ArrayBuffer) {
    return Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", data)), (value) =>
        value.toString(16).padStart(2, "0"),
    ).join("");
}
async function fetchFile(name: string, limit: number) {
    const response = await fetch(bundle + name);
    if (!response.ok) throw Error("Missing " + name + ". Prepare the local experiment and restart.");
    requireData(Number(response.headers.get("Content-Length")) <= limit);
    const data = await response.arrayBuffer();
    requireData(data.byteLength <= limit);
    return data;
}

class PositionBlock {
    private readonly view: DataView;
    private readonly stride: number;
    readonly ticks: number[] = [];
    constructor(m: Manifest, raw: ArrayBuffer, trace: Trace, index: number) {
        this.view = new DataView(raw);
        this.stride = 8 + m.satellites.length * 24;
        const start = index * hour,
            end = Math.min(start + hour, m.horizon_us);
        const { rows } = m.blocks[index];
        requireData(rows >= 2 && rows * this.stride === raw.byteLength);
        for (let i = 0; i < rows; i++) {
            const t = Number(this.view.getBigInt64(i * this.stride, true));
            const diff = t - (this.ticks.at(-1) ?? 0);
            requireData(i === 0 ? t === start : diff > 0 && diff <= m.step_us);
            this.ticks.push(t);
            for (let k = 8; k < this.stride; k += 8)
                requireData(Number.isFinite(this.view.getFloat64(i * this.stride + k, true)));
        }
        requireData(this.ticks.at(-1) === end);
        const known = new Set(this.ticks);
        for (const w of [...trace.ground, ...trace.inter_satellite]) {
            for (const t of [w.start_us, w.end_us])
                if (t >= start && t <= end) requireData(known.has(t));
        }
    }
    xyz(index: number, t: number): [number, number, number] {
        let l = 0,
            r = this.ticks.length - 1;
        if (t < this.ticks[0] || t > this.ticks[r]) throw RangeError("Outside ephemeris");
        while (r - l > 1) {
            const mid = (l + r) >>> 1;
            if (this.ticks[mid] <= t) l = mid;
            else r = mid;
        }
        const f = (t - this.ticks[l]) / (this.ticks[r] - this.ticks[l]);
        const address = l * this.stride + 8 + index * 24;
        const value = (off: number) =>
            this.view.getFloat64(address + off, true) * (1 - f) +
            this.view.getFloat64(address + off + this.stride, true) * f;
        return [value(0), value(8), value(16)];
    }
}

// Load the visible trajectories before publishing a snapshot. The hour
// boundary belongs to both neighbors. Never interpolate over unloaded rows.
export const trackHalfSpan = 0.75 * hour;
export const pathBucket = 120e6;
class Ephemeris {
    private readonly cache = new Map<number, PositionBlock>();
    constructor(
        private m: Manifest,
        private trace: Trace,
    ) {
        const rows = m.blocks.reduce((sum, b) => sum + b.rows - 1, 1);
        requireData(
            m.blocks.length === Math.ceil(m.horizon_us / hour) &&
                rows === m.rows &&
                rows * (8 + 24 * m.satellites.length) === m.bytes &&
                m.bytes <= 32 << 20,
        );
    }
    private index(t: number) {
        return Math.min(this.m.blocks.length - 1, Math.floor(t / hour));
    }
    private async load(i: number) {
        const spec = this.m.blocks[i];
        const raw = await fetchFile(
            "positions-" + i + ".bin",
            spec.rows * (8 + 24 * this.m.satellites.length),
        );
        requireData((await digest(raw)) === spec.sha256);
        this.cache.set(i, new PositionBlock(this.m, raw, this.trace, i));
    }
    async ensure(t: number) {
        const radius = trackHalfSpan + pathBucket;
        const jobs = [];
        for (let i = this.index(Math.max(0, t - radius)); i <= this.index(t + radius); i++)
            if (!this.cache.has(i)) jobs.push(this.load(i));
        await Promise.all(jobs);
    }
    xyz(index: number, t: number) {
        const block = this.cache.get(this.index(t));
        if (!block) throw RangeError("Position block unavailable");
        return block.xyz(index, t);
    }
}

export async function loadData() {
    const [manifest, contact, settings] = await Promise.all([
        fetchFile("display.json", 65536),
        fetchFile("contacts.json", 1 << 20),
        fetchFile("config.json", 65536),
    ]);
    const decoder = new TextDecoder("utf-8", { fatal: true });
    const m: Manifest = JSON.parse(decoder.decode(manifest));
    const text = decoder.decode(contact),
        config = decoder.decode(settings);
    const trace: Trace = JSON.parse(text);
    const info: {
        horizon_us: number;
        count: number;
        seed: number;
        station: string;
        rates_units_s: number[];
        communication: { pair_bps: number; ground_bps: number };
    } = JSON.parse(config);
    requireData(
        m.schema === "orbit.display.v1" &&
            m.frame === "ITRS" &&
            m.step_us === 5e6 &&
            m.encoding === "le-i64-xyz-f64" &&
            m.distance === "m" &&
            m.time === "us" &&
            m.horizon_us === trace.settings.horizon_us &&
            m.horizon_us === info.horizon_us &&
            m.horizon_us <= 48 * hour &&
            m.dataset_id === trace.dataset_id &&
            m.dataset_sha256 === trace.dataset_sha256 &&
            m.start_utc === trace.start_utc &&
            m.station.id === info.station &&
            JSON.stringify(m.station) === JSON.stringify(trace.settings.station) &&
            Number.isSafeInteger(info.seed) &&
            m.satellites.length > 0 &&
            m.satellites.length <= 20 &&
            JSON.stringify(m.satellites.map((s) => s.id)) === JSON.stringify(trace.catalog_ids) &&
            m.trace_sha256 === (await digest(contact)),
    );
    const eph = new Ephemeris(m, trace);
    const passes = [...trace.ground].sort((a, b) => a.start_us - b.start_us);
    const epoch = Date.parse(m.start_utc);
    const name = (id: string) => m.satellites.find((s) => String(s.id) === id)?.name ?? id;
    return {
        m,
        info,
        trace,
        config,
        text,
        eph,
        passes,
        epoch,
        name,
        idLabel: m.synthetic_elements ? "Test ID" : "NORAD",
    };
}
export type Data = Awaited<ReturnType<typeof loadData>>;
