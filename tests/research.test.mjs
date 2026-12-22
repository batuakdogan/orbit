import assert from "node:assert/strict";
import { test } from "node:test";
import { readFileSync } from "node:fs";
import {
    configuration,
    settings,
    interpret,
    measures,
    csv,
    example,
} from "../apps/mission/src/research.ts";
const base = readFileSync("experiments/baseline.json", "utf8"),
    v = settings(base);
test("builder preserves the baseline and validates before replacing a run", () => {
    assert.deepEqual(JSON.parse(configuration(base, 8, v)), JSON.parse(base));
    for (const change of [
        { first: 1080 },
        { cutoff: 1400 },
        { deadline: 0 },
        { count: 1001 },
        { count: 0 },
        { seed: NaN },
        { pair: -1 },
        { cpu: "bogus" },
        { ground: Infinity },
        { profile: "other" },
    ])
        assert.throws(() => configuration(base, 8, { ...v, ...change }));
    const limited = JSON.parse(configuration(base, 2, { ...v, cpu: "mixed", ground: 0.5 }));
    assert.equal(limited.communication.ground_bps, 500000);
    assert.deepEqual(limited.rates_units_s, [50, 100]);
});
test("comparison preserves signed effects and missing denominators", () => {
    const a = {
        on_time: 6,
        deadline_success: 0.6,
        latency_us: { mean: null },
        inter_satellite_bytes: 0,
        downlink_bytes: 3000000,
    };
    const b = {
        ...a,
        on_time: 4,
        deadline_success: 0.4,
        inter_satellite_bytes: 120,
        downlink_bytes: 1500000,
    };
    const row = (label) => measures(a, b).find((r) => r.label === label);
    assert.equal(Math.round(row("deadline success").delta), -20);
    assert.equal(row("mean latency").delta, null);
    assert.equal(row("crosslink").relative, null);
    assert.equal(row("downlink").relative, -50);
    const line = (x, y) => interpret({ ecf: { metrics: x }, egd: { metrics: y } });
    assert.match(line(a, b), /2 fewer.*120 B/);
    assert.match(line(b, a), /2 more/);
    assert.match(line(a, a), /same number/);
    assert.doesNotMatch(line(a, b), /NaN|Infinity/);
});
test("example requires both acceptances and a real later computation", () => {
    const a = { id: "T9", executor: "X", source: "X", delivery_us: 22, compute_finish_us: 5 };
    const b = { ...a, executor: "Y", delivery_us: 20, compute_finish_us: 7 };
    const pick = (x) => example({ ecf: { tasks: [a] }, egd: { tasks: [x] } });
    assert.equal(pick(b), b);
    assert.equal(pick({ ...b, delivery_us: null }), undefined);
    assert.equal(pick({ ...b, compute_finish_us: 4 }), undefined);
    assert.equal(csv([["\u0001 =X", "\n23"]]), '"\'\u0001 =X","\'\n23"\r\n');
    assert.equal(csv([['a,"b', "=X", -2]]), '"a,""b","\'=X","-2"\r\n');
});
