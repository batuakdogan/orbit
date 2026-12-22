import { useEffect, useMemo, useState } from "react";
import { Tool } from "./icons";
import { sandbox } from "./run";
import type { Run, Frame } from "./run";
import type { Policy, Data } from "./model";
import type { Pair, Section, Inputs, Study } from "./research";
import { example, clock } from "./research";
import { Builder, Faults, Method } from "./Controls";
import { Comparison } from "./Comparison";
import { Detail, Tasks } from "./Tasks";
import { Replay } from "./Replay";
import "./lab.css";

export default function Lab({
    run,
    onTab,
    initial,
    close,
    show,
    focus,
    data,
    frame,
    inputs,
    busy,
}: {
    run: Run;
    onTab: (s: Section) => void;
    initial: Section;
    close: () => void;
    show: (f?: Frame) => void;
    focus: (id: string) => void;
    data: Data;
    frame: Frame;
    inputs: Inputs;
    busy: string;
}) {
    const [section, go] = useState(initial),
        [pair, save] = useState<Pair>(),
        [study, observe] = useState<Study>(),
        [policy, choose] = useState<Policy | "live">("live");
    const [selected, pick] = useState(""),
        [index, follow] = useState<number>(),
        [error, fail] = useState(""),
        [refresh, bump] = useState(0);
    const live = frame.snap.policy;
    useEffect(() => onTab(section), [section, onTab]);
    const [controlled, setControlled] = useState(false);
    const [recovery, recover] = useState<Study>();
    const demo = section === "Demo";
    const nominal = useMemo(() => ({ config: data.config, faults: [] }), [data]);
    const scope = demo ? nominal : inputs;
    const benchmark = section === "Compare" || demo || (section === "Tasks" && policy !== "live");
    const taskPolicy = demo ? "egd" : policy === "live" ? live : policy;
    const population = policy === "live" ? study : pair?.[policy];
    const task = demo ? pair && example(pair) : population?.tasks.find((t) => t.id === selected);
    const replay = demo || index !== undefined;
    const incident = useMemo<Inputs | undefined>(() => {
        if (
            !demo ||
            !controlled ||
            !task?.executor ||
            task.compute_start_us === null ||
            task.compute_finish_us === null
        )
            return;
        const start_us =
            task.compute_start_us +
            Math.min(1000000, Math.floor((task.compute_finish_us - task.compute_start_us) / 2));
        return {
            ...nominal,
            faults: [
                {
                    kind: "satellite",
                    from: task.executor,
                    to: task.destination,
                    start_us,
                    end_us: Math.min(data.m.horizon_us, start_us + 300e6),
                    rate: 0,
                },
            ],
        };
    }, [controlled, demo, task, nominal, data]);
    useEffect(() => {
        if (!incident) return;
        const c = new AbortController();
        async function investigate(inputs: Inputs) {
            const e = await sandbox(data, inputs, "egd", c.signal);
            try {
                await e.advanceUntil(data.m.horizon_us);
                const result = await e.getStudy();
                if (!c.signal.aborted) recover(result);
            } finally {
                await e.destroy();
            }
        }
        investigate(incident).catch((e) => {
            if (!c.signal.aborted) fail(e.message);
        });
        return () => c.abort();
    }, [incident, data]);
    const affected = recovery?.tasks.find((x) => x.id === task?.id);
    const wide = !replay && (section === "Compare" || section === "Tasks");
    const navigate = (s: Section) => {
        if (s === "Demo" || demo) save(undefined);
        pick("");
        follow(undefined);
        fail("");
        go(s);
        if (s === "Tasks") choose("live");
    };
    useEffect(() => {
        if (!benchmark || pair) return;
        const c = new AbortController();
        async function compare() {
            const e = await sandbox(data, scope, "egd", c.signal);
            try {
                const x = await e.getComparison();
                if (!c.signal.aborted) save(x);
            } finally {
                await e.destroy();
            }
        }
        compare().catch((e) => {
            if (!c.signal.aborted) fail(e.message);
        });
        return () => c.abort();
    }, [scope, benchmark, refresh, pair, data]);
    useEffect(() => {
        if (section !== "Tasks" || policy !== "live" || busy || replay) return;
        let current = true;
        observe(undefined);
        run.study()
            .then((result) => {
                if (current) observe(result);
            })
            .catch((e) => {
                if (current) fail(e.message);
            });
        return () => {
            current = false;
        };
    }, [section, policy, frame, busy, run, replay]);
    const apply = async (next: Inputs, p: Policy, at: number) => {
        fail("");
        try {
            await run.apply(next, p, at);
            save(undefined);
            observe(undefined);
            if (section === "Experiment") close();
        } catch (e) {
            fail((e as Error).message);
        }
    };
    const controls = { inputs, frame, data, busy, apply };
    return (
        <aside
            className={"sidebar lab" + (wide ? " wide" : "") + (replay ? " replay" : "")}
            aria-label={section}
        >
            <div className="labhead">
                <div className="heading">
                    <h2>
                        {demo
                            ? "Run demo"
                            : replay
                              ? "Follow task"
                              : section === "Compare"
                                ? "Compare schedulers"
                                : section === "Tasks"
                                  ? selected
                                      ? "Task inspector"
                                      : "Task explorer"
                                  : section === "Faults"
                                    ? "Simulated faults"
                                    : section === "Method"
                                      ? "Methodology"
                                      : "Experiment builder"}
                    </h2>
                    <Tool icon="close" label="Close workspace" onClick={close} />
                </div>
                {!replay && (
                    <div className="tabs">
                        {(["Experiment", "Compare", "Tasks", "Faults", "Method"] as Section[]).map(
                            (s) => (
                                <button key={s} aria-pressed={s === section} onClick={() => navigate(s)}>
                                    {s}
                                </button>
                            ),
                        )}
                    </div>
                )}
            </div>
            <div key={section + selected + String(replay)} className="labbody">
                {error && <p role="alert">{error}</p>}
                {section === "Experiment" && <Builder {...controls} />}
                {section === "Faults" && (
                    <Faults
                        {...controls}
                        inspect={(id) => {
                            navigate("Tasks");
                            pick(id);
                        }}
                    />
                )}
                {section === "Method" && <Method data={data} />}
                {benchmark && !pair && !error && <p>Running both policies with one C++ workload…</p>}
                {section === "Compare" && pair && (
                    <Comparison
                        {...{ pair, inputs, data }}
                        repeat={() => {
                            save(undefined);
                            bump(refresh + 1);
                        }}
                        inspect={(id) => {
                            choose("egd");
                            pick(id);
                            go("Tasks");
                        }}
                    />
                )}
                {section === "Tasks" && !replay && (
                    <>
                        <div className="strip">
                            {selected && <button onClick={() => pick("")}>← List</button>}
                            {(["live", "ecf", "egd"] as const).map((p) => (
                                <button
                                    key={p}
                                    aria-pressed={p === policy}
                                    onClick={() => {
                                        choose(p);
                                        fail("");
                                        if (p === "live") pick("");
                                    }}
                                >
                                    {p === "live"
                                        ? "Observed · " + live.toUpperCase()
                                        : "Completed · " + p.toUpperCase()}
                                </button>
                            ))}
                            <small>
                                {policy === "live"
                                    ? "Through " + clock(frame.snap.cursor_us)
                                    : "Full horizon"}{" "}
                                · {inputs.faults.length} faults
                            </small>
                        </div>
                        {population &&
                            (task ? (
                                <Detail
                                    task={task}
                                    policy={taskPolicy}
                                    data={data}
                                    pair={policy === "live" ? undefined : pair}
                                    follow={follow}
                                />
                            ) : (
                                <Tasks data={data} study={population} inspect={pick} />
                            ))}
                    </>
                )}
                {demo && pair && !task && (
                    <p>
                        This trace has no matching local versus remote delivery example. Use Compare for
                        measured results.
                    </p>
                )}
                {replay && task && !controlled && (
                    <Replay
                        outage={() => setControlled(true)}
                        data={data}
                        inputs={scope}
                        policy={taskPolicy}
                        pair={demo ? pair : undefined}
                        initial={index ?? 0}
                        task={task}
                        show={show}
                        focus={focus}
                        exit={() => (demo ? close() : follow(undefined))}
                    />
                )}
                {controlled && !affected && !error && <p>Running a separate EGD outage experiment…</p>}
                {controlled && incident && affected && (
                    <Replay
                        task={affected}
                        inputs={incident}
                        data={data}
                        policy="egd"
                        initial={Math.max(
                            0,
                            affected.history.findIndex((m) => m.action === "Assignment invalidated"),
                        )}
                        show={show}
                        focus={focus}
                        exit={close}
                        controlled
                    />
                )}
            </div>
        </aside>
    );
}
