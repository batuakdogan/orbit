import { createRoot } from "react-dom/client";
import { lazy, Suspense, useEffect, useRef, useState, useSyncExternalStore } from "react";
import { bundle, initialLayers, dateLabel, utc } from "./model";
import type { Layers } from "./model";
import { Run } from "./run";
import { Earth } from "./earth";
import { Mark, Tool, Icon } from "./icons";
import { panels, Sidebar, PolicyMenu, Inspector, Console, Recent } from "./Panels";
import type { Panel } from "./Panels";
import { Timeline } from "./Timeline";
import "./style.css";
import githubMark from "./github.svg";
import type { Section } from "./research";
import type { Frame } from "./run";
const Lab = lazy(() => import("./Lab"));

Object.assign(window, { CESIUM_BASE_URL: bundle + "cesium/" });

function Mission({ run }: { run: Run }) {
    const {
        frame: live,
        inputs,
        data,
        error,
        busy: progress,
    } = useSyncExternalStore(run.subscribe, run.read);
    const [section, setSection] = useState<Section>();
    const [active, setActive] = useState<Section>();
    const [workspace, key] = useState(0);
    const [preview, show] = useState<Frame>();
    const frame = preview ?? live;
    const busy = preview ? "" : progress;
    const [selected, setSelected] = useState(""),
        [tracked, setTracked] = useState(false);
    const [panel, setPanel] = useState<Panel>(),
        [events, setEvents] = useState(false);
    const [layers, setLayers] = useState(initialLayers),
        [hidden, setHidden] = useState(new Set<string>());
    const [graphicsError, setGraphicsError] = useState(""),
        [fullscreen, setFullscreen] = useState(false);
    const host = useRef<HTMLDivElement>(null),
        canvas = useRef<HTMLCanvasElement>(null);
    const scene = useRef<Earth | null>(null);
    const { command } = run;
    const closeLab = () => {
        setActive(undefined);
        setSection(undefined);
        show(undefined);
    };
    const launch = async (s: Section) => {
        if (progress) return;
        if (active === s) {
            closeLab();
            return;
        }
        if (live?.snap.state === "Running") await command("pause");
        setPanel(undefined);
        setSelected("");
        setTracked(false);
        setEvents(false);
        show(undefined);
        key((x) => x + 1);
        setActive(s);
        setSection(s);
    };
    const select = (id: string) => {
        closeLab();
        setSelected(id);
        setTracked(false);
        setPanel(undefined);
        if (window.innerWidth < 750) setEvents(false);
    };
    const home = () => {
        setTracked(false);
        scene.current?.home();
    };
    const open = (id: Panel) => {
        closeLab();
        setPanel((old) => (old === id ? undefined : id));
        if (window.innerWidth < 1150) setSelected("");
        setTracked(false);
        if (window.innerWidth < 750) setEvents(false);
    };
    const toggle = (k: keyof Layers) => setLayers((old) => ({ ...old, [k]: !old[k] }));
    useEffect(() => {
        const compact = matchMedia("(max-width: 1149px)");
        const mobile = matchMedia("(max-width: 749px)");
        const collapse = () => {
            if (compact.matches) setPanel(undefined);
            if (window.innerWidth < 750) setEvents(false);
        };
        compact.addEventListener("change", collapse);
        mobile.addEventListener("change", collapse);
        return () => {
            compact.removeEventListener("change", collapse);
            mobile.removeEventListener("change", collapse);
        };
    }, []);
    useEffect(() => {
        void run.initialize();
        const visibility = () => {
            if (document.hidden) void command("pause");
        };
        const resized = () => setFullscreen(!!document.fullscreenElement);
        document.addEventListener("visibilitychange", visibility);
        document.addEventListener("fullscreenchange", resized);
        return () => {
            run.destroy();
            document.removeEventListener("visibilitychange", visibility);
            document.removeEventListener("fullscreenchange", resized);
        };
    }, [run, command]);
    useEffect(() => {
        const keys = (e: KeyboardEvent) => {
            if (e.altKey || e.ctrlKey || e.metaKey || e.repeat) return;
            if (e.key === "Escape") {
                if (section) closeLab();
                else if (panel) setPanel(undefined);
                else if (selected) select("");
                else setEvents(false);
                return;
            }
            if (
                e.target instanceof HTMLElement &&
                e.target.closest("input,select,textarea,button,[contenteditable]")
            )
                return;
            if (section) return;
            if (e.code === "Space") {
                e.preventDefault();
                void command("toggle");
            }
            if (e.key === "Home") {
                e.preventDefault();
                home();
            }
        };
        document.addEventListener("keydown", keys);
        return () => document.removeEventListener("keydown", keys);
    }, [command, panel, selected, section]);
    useEffect(() => {
        if (!host.current || !canvas.current || !data || !frame || error) return;
        try {
            scene.current = new Earth(
                host.current,
                canvas.current,
                data,
                select,
                () => setTracked(false),
                setGraphicsError,
            );
        } catch (e) {
            console.error(e);
            setGraphicsError("Unable to start 3D view. Enable WebGL2 hardware acceleration and reload.");
        }
        return () => {
            scene.current?.destroy();
            scene.current = null;
        };
    }, [data, !!frame, error]);
    useEffect(() => {
        if (frame)
            scene.current?.update({
                snap: frame.snap,
                selected,
                tracked,
                layers: frame.follow
                    ? { ...layers, station: true, transfers: true, labels: true }
                    : layers,
                hiddenPaths: hidden,
                center: frame.center,
                faults: frame.faults,
                replacement: frame.faults.length
                    ? frame.log.findLast(
                          (e) => e.type === "replacement" && e.at_us === frame.snap.cursor_us,
                      )?.to
                    : undefined,
            });
    }, [frame, selected, tracked, layers, hidden]);
    useEffect(() => {
        if (graphicsError) void command("pause");
    }, [graphicsError, command]);
    if (error || !data || !frame || !live || !inputs)
        return (
            <div className="loading" role={error ? "alert" : "status"}>
                <Mark />
                <p>{error || busy}</p>
                {error && (
                    <button className="action" onClick={() => location.reload()}>
                        Reload
                    </button>
                )}
            </div>
        );
    const { snap } = frame,
        t = snap.cursor_us;
    const props = { frame, data, selected, command, busy };
    const site = data.m.station.id;
    const scenario = site[0] + site.slice(1).toLowerCase();
    const focus = (id: string) => {
        setTracked(false);
        scene.current?.focus(id);
    };
    const path = layers.paths && !hidden.has(selected);
    return (
        <main
            data-state={snap.state}
            data-generation={frame.generation}
            data-cursor={t}
            aria-busy={!!busy}
        >
            <header>
                <Mark />
                <span className="divider" />
                <span className="scenario">
                    {scenario} / {data.m.horizon_us / 3.6e9}h
                </span>
                <button className="demoButton" onClick={() => launch("Demo")}>
                    <Icon name="play" size={13} /> Run demo
                </button>
                <button
                    aria-pressed={active === "Compare"}
                    className="compareButton"
                    aria-label="Compare schedulers"
                    title="Compare schedulers"
                    onClick={() => launch("Compare")}
                >
                    <svg width="15" height="15" viewBox="0 0 16 16" aria-hidden="true">
                        <path
                            d="M1 3h9m-9 3h14M1 10h14M1 13h7"
                            stroke="currentColor"
                            strokeWidth="1.5"
                        />
                    </svg>
                    <span>Compare</span>
                </button>
                <a
                    className="github"
                    href="https://github.com/batuakdogan/orbit"
                    target="_blank"
                    rel="noopener noreferrer"
                    aria-label="Star on GitHub"
                    title="Star on GitHub"
                >
                    <img src={githubMark} width="16" height="16" alt="" />
                    <span>Star on GitHub</span>
                </a>
                <span className="status" aria-live="polite">
                    <Icon
                        name={
                            snap.state === "Running"
                                ? "play"
                                : snap.state === "Completed"
                                  ? "check"
                                  : "pause"
                        }
                        size={18}
                    />
                    {preview ? "Replay" : busy && busy !== "Updating" ? busy : snap.state}
                </span>
                <time title={utc(data.epoch, t)}>
                    <span>{dateLabel(data.epoch, t)}</span> {utc(data.epoch, t).slice(11, 19)} UTC
                </time>
                <span className="divider" />
                <PolicyMenu
                    policy={snap.policy}
                    disabled={!!busy || !!section}
                    set={(p) => command("policy", p)}
                />
                <Tool
                    icon="settings"
                    label="Display settings"
                    aria-pressed={panel === "settings"}
                    onClick={() => open("settings")}
                />
            </header>
            <div className="work">
                <nav aria-label="Mission tools">
                    {(["layers", "sat"] as const).map((id) => (
                        <Tool
                            key={id}
                            icon={id}
                            label={panels[id]}
                            size={23}
                            aria-pressed={panel === id}
                            onClick={() => open(id)}
                        />
                    ))}
                    <Tool
                        icon="dish"
                        size={23}
                        label={"Inspect " + site}
                        aria-pressed={selected === site}
                        onClick={() => select(selected === site ? "" : site)}
                    />
                    <Tool
                        icon="wave"
                        size={23}
                        label="Event history"
                        aria-pressed={events}
                        onClick={() => {
                            closeLab();
                            setEvents(!events);
                            if (window.innerWidth < 750) {
                                setPanel(undefined);
                                setSelected("");
                                setTracked(false);
                            }
                        }}
                    />
                    <Tool
                        icon="setup"
                        label="Experiment"
                        aria-pressed={active === "Experiment"}
                        onClick={() => launch("Experiment")}
                    />
                    <Tool
                        icon="tasks"
                        label="Task explorer"
                        aria-pressed={active === "Tasks"}
                        onClick={() => launch("Tasks")}
                    />
                    <Tool
                        icon="fault"
                        label="Fault injection"
                        aria-pressed={active === "Faults"}
                        onClick={() => launch("Faults")}
                    />
                </nav>
                {section && (
                    <Suspense fallback={<aside className="sidebar">Loading experiment tools…</aside>}>
                        <Lab
                            key={workspace}
                            onTab={setActive}
                            initial={section}
                            run={run}
                            data={data}
                            inputs={inputs}
                            frame={live}
                            busy={progress}
                            close={closeLab}
                            show={show}
                            focus={focus}
                        />
                    </Suspense>
                )}
                {panel && (
                    <Sidebar
                        {...props}
                        panel={panel}
                        close={() => setPanel(undefined)}
                        select={select}
                        layers={layers}
                        toggle={toggle}
                    />
                )}
                <div className="scene" aria-label="Interactive orbital view">
                    <div className="earth" ref={host} />
                    <canvas className="overlay" ref={canvas} aria-hidden="true" />
                    {data.m.synthetic_elements && <span className="fixture">Synthetic orbits</span>}
                    <div className="camera">
                        <Tool label="Global view" icon="home" onClick={home} />
                        <Tool
                            label={"Focus " + (selected ? data.name(selected) : site)}
                            icon="focus"
                            onClick={() => focus(selected || site)}
                        />
                        {document.fullscreenEnabled && (
                            <Tool
                                icon={fullscreen ? "exit" : "full"}
                                label={fullscreen ? "Exit fullscreen" : "Fullscreen"}
                                onClick={() =>
                                    void (fullscreen
                                        ? document.exitFullscreen()
                                        : document.documentElement.requestFullscreen())
                                }
                            />
                        )}
                    </div>
                    {(snap.active_faults?.length ?? 0) > 0 && (
                        <span className="simFlag">
                            Simulated fault · {snap.active_faults!.map((i) => "F" + i).join(", ")}
                        </span>
                    )}
                    {graphicsError && (
                        <div className="warning" role="alert">
                            {graphicsError}
                        </div>
                    )}
                    {frame.dropped > 0 && (
                        <span className="warning" role="status">
                            {frame.dropped} older records unavailable
                        </span>
                    )}
                    {layers.history && <Recent frame={frame} data={data} />}
                    <button
                        className="credit"
                        onClick={() => open("settings")}
                        title="View imagery credits"
                    >
                        NASA Earth Observatory
                    </button>
                </div>
                {selected && (
                    <Inspector
                        {...props}
                        close={() => select("")}
                        focus={() => focus(selected)}
                        tracked={tracked}
                        track={() => setTracked(!tracked)}
                        path={path}
                        togglePath={() => {
                            if (!layers.paths) toggle("paths");
                            const change = new Set(hidden);
                            if (path) change.add(selected);
                            else change.delete(selected);
                            setHidden(change);
                        }}
                    />
                )}
            </div>
            {events && (
                <Console
                    key={frame.generation + "-" + selected}
                    {...props}
                    close={() => setEvents(false)}
                />
            )}
            <Timeline
                {...props}
                busy={preview ? "Replay" : busy}
                command={
                    preview
                        ? async () => {}
                        : async (op, value) => {
                              if (section) closeLab();
                              await command(op, value);
                          }
                }
                history={layers.history}
            />
        </main>
    );
}
const root = createRoot(document.getElementById("root")!);
root.render(<Mission run={new Run()} />);
window.addEventListener("pagehide", function release(event) {
    if (event.persisted) return;
    window.removeEventListener("pagehide", release);
    root.unmount();
});
