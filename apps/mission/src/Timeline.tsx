import { useEffect, useRef, useState } from "react";
import type { PointerEvent } from "react";
import { elapsed, hour, speeds, utc, two } from "./model";
import type { Data } from "./model";
import type { Frame, Run } from "./run";
import { Icon, Tool } from "./icons";

export interface ControlProps {
    data: Data;
    frame: Frame;
    busy: string;
    command: Run["command"];
    selected: string;
}
export function Timeline({
    data,
    frame,
    busy,
    selected,
    command,
    history,
}: ControlProps & { history: boolean }) {
    const { snap, log } = frame,
        end = data.m.horizon_us;
    const canvas = useRef<HTMLCanvasElement>(null);
    const [hover, setHover] = useState<number>();
    const [{ width, height }, setSize] = useState({ width: 1120, height: 55 });
    const running = snap.state === "Running",
        done = snap.state === "Completed";
    const step = width < 470 ? 6 : width < 950 ? 3 : 1;
    const current = snap.cursor_us;
    const x = (at: number) => (at / end) * 100 + "%";
    useEffect(() => {
        const obs = new ResizeObserver(([entry]) =>
            setSize({ width: entry.contentRect.width, height: entry.contentRect.height }),
        );
        obs.observe(canvas.current!);
        return () => obs.disconnect();
    }, []);
    useEffect(() => {
        const el = canvas.current!,
            h = height;
        const ratio = Math.min(devicePixelRatio, 2);
        if (el.width !== Math.round(width * ratio) || el.height !== Math.round(h * ratio)) {
            el.width = Math.round(width * ratio);
            el.height = Math.round(h * ratio);
        }
        const ctx = el.getContext("2d")!;
        ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
        ctx.clearRect(0, 0, width, h);
        const pos = (t: number) => (width * t) / end;
        const line = h / 3;
        const bar = (row: number, a: number, b: number, color: string, height = 4) => {
            ctx.fillStyle = color;
            ctx.fillRect(
                pos(a),
                Math.round((row + 0.5) * line - height / 2),
                Math.max(1, pos(b) - pos(a)),
                height,
            );
        };
        const chosen = selected && selected !== data.m.station.id ? selected : "";
        for (const w of data.trace.inter_satellite) {
            if (chosen && !w.pair.includes(+chosen)) continue;
            bar(
                0,
                w.start_us,
                w.end_us,
                w.start_us <= current && current < w.end_us ? "#72d5f5" : "#657888",
            );
        }
        for (const w of data.passes) {
            if (chosen && w.catalog_id !== +chosen) continue;
            bar(
                1,
                w.start_us,
                w.end_us,
                w.start_us <= current && current < w.end_us ? "#ffc274" : "#67bfc6",
            );
        }
        const start = new Map<string, number>();
        for (const e of log) {
            if (chosen && chosen !== e.from && chosen !== e.to) continue;
            if (e.type === "compute.start") start.set(e.task, e.at_us);
            if (e.type === "compute.finish" || e.type === "invalidated") {
                const at = start.get(e.task);
                if (at !== undefined) bar(2, at, e.at_us, "#889aaa");
                start.delete(e.task);
            }
            if (history && (e.type === "input.arrive" || e.type === "downlink.accept")) {
                bar(e.type === "input.arrive" ? 0 : 1, e.at_us, e.at_us, "#f2f6fc", 9);
            }
        }
        for (const a of start.values()) bar(2, a, current, "#72d5f5");
        for (const f of frame.faults)
            bar(
                f.kind === "cpu" ? 2 : f.kind === "satellite" ? 2 : f.to === data.m.station.id ? 1 : 0,
                f.start_us,
                f.end_us ?? end,
                "#f18d72",
                3,
            );
        if (frame.follow) {
            const task = frame.follow;
            for (const m of task.history) {
                if (m.action === "Input started") {
                    const w = data.trace.inter_satellite.find(
                        (w) =>
                            w.pair.includes(+task.source) &&
                            w.pair.includes(Number(m.executor)) &&
                            w.start_us <= m.at &&
                            m.at < w.end_us,
                    );
                    if (w) bar(0, w.start_us, w.end_us, "#72d5f5", 7);
                }
                if (m.action === "Downlink started") {
                    const w = data.passes.find(
                        (w) =>
                            w.catalog_id === Number(m.executor) && w.start_us <= m.at && m.at < w.end_us,
                    );
                    if (w) bar(1, w.start_us, w.end_us, "#ffca73", 7);
                }
                bar(
                    m.action.startsWith("Input") ? 0 : /Downlink|Ground/.test(m.action) ? 1 : 2,
                    m.at,
                    m.at,
                    "#ffffff",
                    11,
                );
            }
            if (task.compute_start_us !== null)
                bar(2, task.compute_start_us, task.compute_finish_us ?? current, "#72d5f5", 7);
        }
    }, [frame, data, log, history, selected, width, height, current, end]);
    const readTime = (e: PointerEvent<HTMLDivElement>) => {
        const r = e.currentTarget.getBoundingClientRect();
        return Math.max(0, Math.min(end, Math.round(((e.clientX - r.left) / r.width) * end)));
    };
    return (
        <footer>
            <div className="transport">
                <Tool
                    icon={running ? "pause" : "play"}
                    label={running ? "Pause" : done ? "Replay" : "Play"}
                    size={24}
                    disabled={!!busy}
                    onClick={() => command("toggle")}
                />
                <Tool
                    icon="step"
                    label="Step one event"
                    disabled={!!busy || done}
                    onClick={() => command("step")}
                />
                <Tool
                    icon="next"
                    label="Next ground pass or end"
                    disabled={!!busy || done}
                    onClick={() => command("next")}
                />
                <Tool
                    icon="reset"
                    label="Reset experiment"
                    disabled={!!busy}
                    size={18}
                    onClick={() => command("reset")}
                />
                <span className="divider" />
                <label className="select">
                    <select
                        value={snap.speed}
                        aria-label="Playback speed"
                        disabled={!!busy}
                        onChange={(e) => command("speed", +e.target.value)}
                    >
                        {speeds.map((x) => (
                            <option key={x} value={x}>
                                {x}×
                            </option>
                        ))}
                    </select>
                    <Icon name="arrow" size={16} />
                </label>
                <span className="divider" />
                <span className="duration" title={"Elapsed μs · " + current}>
                    {elapsed(current)} <b>/</b> {elapsed(end)}
                </span>
                <div className="metrics">
                    {(
                        [
                            ["Submitted", snap.submitted],
                            ["Computed", snap.computed],
                            ["Delivered", snap.delivered],
                            ["On time", snap.on_time],
                        ] as const
                    ).map(([k, v]) => (
                        <span
                            key={k}
                            title={k === "On time" ? snap.deadlines_missed + " deadlines missed" : k}
                        >
                            {k} <strong data-metric={k}>{v}</strong>
                        </span>
                    ))}
                </div>
            </div>
            <section className="timeline">
                <div className="keys">
                    <span>UTC</span>
                    <span>Crosslinks</span>
                    <span>Ground</span>
                    <span>Compute</span>
                </div>
                <div
                    className="ruler"
                    role="slider"
                    tabIndex={0}
                    aria-label="Seek experiment time"
                    aria-valuemin={0}
                    aria-valuemax={end}
                    aria-valuenow={current}
                    aria-valuetext={elapsed(current)}
                    onPointerMove={(e) => setHover(readTime(e))}
                    onPointerLeave={() => setHover(undefined)}
                    onPointerDown={(e) => {
                        if (!busy && e.button === 0) command("seek", readTime(e));
                    }}
                    onKeyDown={(e) => {
                        const delta = (e.shiftKey ? 3600 : 60) * 1e6;
                        const target: Record<string, number> = {
                            ArrowRight: current + delta,
                            ArrowLeft: current - delta,
                            End: end,
                            Home: 0,
                        };
                        if (!busy && e.key in target) {
                            e.stopPropagation();
                            e.preventDefault();
                            command("seek", target[e.key]);
                        }
                    }}
                >
                    <div className="times">
                        {Array.from(
                            { length: Math.floor((4 * end) / hour / step) },
                            (_, i) =>
                                i % 4 !== 0 && (
                                    <i key={"tick" + i} style={{ left: x((i * hour * step) / 4) }} />
                                ),
                        )}
                        {Array.from({ length: Math.floor(end / hour / step) + 1 }, (_, i) => {
                            const time = i * hour * step;
                            const d = new Date(data.epoch + time / 1000);
                            return (
                                <span key={i} style={{ left: x(time) }}>
                                    {two(d.getUTCHours())}:{two(d.getUTCMinutes())}
                                </span>
                            );
                        })}
                    </div>
                    <canvas ref={canvas} aria-label="Predicted links and observed computation" />
                    <i className="cursor" style={{ left: x(current) }} />
                    {hover !== undefined && (
                        <div className="peek" style={{ left: x(hover) }}>
                            <span
                                style={{
                                    transform:
                                        "translateX(" +
                                        -Math.max(0, Math.min(100, (hover / end - 0.42) * 650)) +
                                        "%)",
                                }}
                            >
                                {utc(data.epoch, hover).slice(5, 19).replace("T", " ")} UTC
                            </span>
                        </div>
                    )}
                </div>
            </section>
        </footer>
    );
}
