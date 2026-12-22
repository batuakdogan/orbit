import { useEffect, useState } from "react";
import { sandbox } from "./run";
import type { Frame, Engine } from "./run";
import type { Policy, Data } from "./model";
import { bytes } from "./model";
import type { Inputs, Task, Pair } from "./research";
import { clock, seconds, interpret } from "./research";

interface Beat {
    at: number;
    title: string;
    body: string;
    center: string[];
}
function tour(data: Data, pair: Pair, t: Task): Beat[] {
    const a = pair.ecf.tasks.find((x) => x.id === t.id)!;
    const id = t.executor!,
        station = t.destination;
    const intro = t.submission_us;
    const event = (name: string) => t.history.find((x) => x.action === name)!.at;
    const winner = t.decisions[0].candidates.find((c) => c.node === id)!;
    return [
        {
            at: 0,
            title: "When can the result reach Earth?",
            body:
                data.m.satellites.length +
                " satellites orbit Earth. Istanbul can receive data only during a ground pass. Watch the Ground row as the satellites move.",
            center: [station],
        },
        {
            at: intro,
            title: t.id + " · A new " + t.profile + " task",
            body:
                data.name(t.source) +
                " has " +
                bytes(t.input_bytes) +
                " of input. A complete result must reach " +
                station +
                " by " +
                clock(t.deadline_us) +
                ". Keep it local or send it elsewhere?",
            center: [t.source],
        },
        {
            at: intro,
            title: "Two ways to choose",
            body:
                "ECF minimizes computation finish time. It chooses " +
                data.name(a.executor!) +
                " for a predicted finish at " +
                clock(a.decisions[0].candidates.find((c) => c.node === a.executor)!.finish) +
                ". EGD minimizes time to Earth. It chooses " +
                data.name(id) +
                " for predicted ground acceptance at " +
                clock(winner.delivery) +
                ".",
            center: [id],
        },
        {
            at: event("Input started"),
            title: "Send the input",
            body:
                "The crosslink is open. " +
                data.name(t.source) +
                " sends " +
                bytes(t.input_bytes) +
                " to " +
                data.name(id) +
                ". The arrow is paused at transmission start. Input arrives at " +
                clock(t.input_ready_us) +
                ".",
            center: [t.source, id],
        },
        {
            at: t.compute_finish_us!,
            title: "Finished, still in orbit",
            body:
                "Computation took " +
                seconds(t.compute_finish_us! - t.compute_start_us!) +
                ". The result now waits " +
                seconds(event("Downlink started") - t.compute_finish_us!) +
                " for a usable ground slot.",
            center: [id],
        },
        {
            at: event("Downlink started"),
            title: "Transmit to Istanbul",
            body:
                "The result is " +
                bytes(t.output_bytes) +
                ". The downlink takes " +
                seconds(t.delivery_us! - event("Downlink started")) +
                ". This is the actual start frame.",
            center: [id, station],
        },
        {
            at: t.delivery_us!,
            title: "Ground accepted · " + (t.deadline === "met" ? "on time" : "late"),
            body:
                "EGD delivered at " +
                clock(t.delivery_us) +
                ". ECF finished computing earlier but delivered at " +
                clock(a.delivery_us) +
                ", " +
                seconds(a.delivery_us! - t.delivery_us!) +
                " later.",
            center: [station],
        },
        {
            at: t.delivery_us!,
            title: "What did it cost?",
            body:
                interpret(pair) +
                " This task alone used " +
                bytes(t.inter_satellite_bytes) +
                " under EGD and " +
                bytes(a.inter_satellite_bytes) +
                " under ECF.",
            center: [station],
        },
    ];
}

export function Replay({
    controlled,
    outage,
    data,
    inputs,
    task,
    policy,
    pair,
    initial,
    show,
    exit,
    focus,
}: {
    controlled?: boolean;
    outage?: () => void;
    data: Data;
    inputs: Inputs;
    task: Task;
    policy: Policy;
    pair?: Pair;
    initial: number;
    show: (f?: Frame) => void;
    exit: () => void;
    focus: (id: string) => void;
}) {
    const demo = !!pair;
    const [step, set] = useState(initial),
        [playing, play] = useState(
            (demo || !!controlled) && !matchMedia("(prefers-reduced-motion: reduce)").matches,
        );
    const [error, fail] = useState(""),
        [loaded, ready] = useState(-1),
        [jumpUs, recordJump] = useState(0);
    const beats = pair
        ? tour(data, pair, task)
        : task.history.map((m) => {
              const id = m.executor ?? task.source;
              const center =
                  m.action === "Input started"
                      ? [task.source, id]
                      : m.action === "Downlink started"
                        ? [id, task.destination]
                        : [m.action === "Ground accepted" ? task.destination : id];
              return {
                  at: m.at,
                  title: m.action,
                  center,
                  body:
                      (m.attempt ? "Assignment " + m.attempt + " · " : "") +
                      center.map(data.name).join(" → ") +
                      (m.fault ? " · Fault F" + m.fault : ""),
              };
          });
    const beat = beats[step],
        last = step === beats.length - 1;
    const [worker, setWorker] = useState<Engine>();
    useEffect(() => {
        const control = new AbortController();
        sandbox(data, inputs, policy, control.signal)
            .then((e) => {
                if (!control.signal.aborted) setWorker(e);
            })
            .catch((e) => {
                if (!control.signal.aborted) fail(e.message);
            });
        return () => {
            control.abort();
            show(undefined);
        };
    }, [data, inputs, policy, show]);
    useEffect(() => {
        if (!worker) return;
        let obsolete = false;
        async function jump(e: Engine) {
            try {
                const now = await e.getSnapshot();
                if (beat.at < now.cursor_us) await e.reset();
                if (e.state === "Paused") await e.advanceUntil(beat.at);
                const snap = await e.getSnapshot();
                await data.eph.ensure(snap.cursor_us);
                if (!obsolete) {
                    show({
                        snap,
                        log: [],
                        generation: e.generation,
                        dropped: 0,
                        faults: inputs.faults,
                        follow: task,
                        center: beat.center,
                    });
                    recordJump(snap.cursor_us - now.cursor_us);
                    ready(step);
                }
            } catch (e) {
                if (!obsolete) fail((e as Error).message);
            }
        }
        void jump(worker);
        return () => {
            obsolete = true;
        };
    }, [worker, step]);
    useEffect(() => {
        if (!playing || loaded !== step) return;
        if (last) {
            play(false);
            return;
        }
        const handle = setTimeout(() => set(step + 1), demo ? 10000 : 4000);
        return () => clearTimeout(handle);
    }, [playing, step, last, loaded, demo]);
    const move = (n: number) => {
        ready(-1);
        set(n);
    };
    const pending = loaded !== step;
    return (
        <>
            <small>
                {demo ? "Guided demo · nominal" : controlled ? "Separate outage replay" : "Task replay"}{" "}
                · {policy.toUpperCase()} · {task.id}
            </small>
            <div className="beats">
                {beats.map((_, i) => (
                    <i key={i} className={i <= step ? "done" : ""} />
                ))}
            </div>
            <h2>
                {step + 1} / {beats.length}　{beat.title}
            </h2>
            <p>{beat.body}</p>
            <strong>{pending ? "Resolving event…" : "+" + clock(beat.at)}</strong>
            <p>
                Paused logical frame
                {!pending && jumpUs !== 0
                    ? (jumpUs < 0 ? " · back " : " · jumped ") + seconds(Math.abs(jumpUs))
                    : ""}
                . White ticks mark recorded task events.
            </p>
            {controlled && (
                <p className="caution">
                    Controlled EGD run only. A five-minute loss of {inputs.faults[0].from} during
                    computation forces a new placement if eligible. Outcome · {task.status}, deadline{" "}
                    {task.deadline}.
                </p>
            )}
            {demo && last && (
                <button className="action" onClick={outage}>
                    Try a separate executor outage →
                </button>
            )}
            {error && <p role="alert">{error}</p>}
            <div className="strip">
                <button disabled={pending || step === 0} onClick={() => move(step - 1)}>
                    Previous
                </button>
                <button className="primary" disabled={last} onClick={() => play(!playing)}>
                    {playing ? "Pause" : "Resume"}
                </button>
                <button disabled={pending || last} onClick={() => move(step + 1)}>
                    Next
                </button>
                <button disabled={pending || last} onClick={() => move(beats.length - 1)}>
                    Skip
                </button>
            </div>
            <div className="strip">
                <button
                    disabled={pending || step === 0}
                    onClick={() => {
                        move(0);
                        play(true);
                    }}
                >
                    Restart
                </button>
                <button onClick={exit}>Exit {demo ? "demo" : "replay"}</button>
            </div>
            <h3>Camera · focus object</h3>
            <div className="strip">
                {[...new Set([task.source, task.executor, task.destination])].map(
                    (id) =>
                        id && (
                            <button key={id} disabled={pending} onClick={() => focus(id)}>
                                {id}
                            </button>
                        ),
                )}
            </div>
            {!demo && (
                <>
                    <h3>Jump to event</h3>
                    {beats.map((b, i) => (
                        <button
                            className="milestone"
                            key={i}
                            disabled={pending}
                            aria-pressed={step === i}
                            onClick={() => {
                                if (i !== step) move(i);
                            }}
                        >
                            <strong>{clock(b.at)}</strong>
                            {b.title}
                        </button>
                    ))}
                </>
            )}
        </>
    );
}
