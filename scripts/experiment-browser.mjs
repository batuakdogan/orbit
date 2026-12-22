// Headless Chrome against a local preview of the private frozen experiment.
import { chrome } from "../tests/browser/chrome.mjs";
import { setTimeout as wait } from "node:timers/promises";
import { mkdir, writeFile } from "node:fs/promises";
import assert from "node:assert/strict";
const output = "build/experiment-shots";
await mkdir(output, { recursive: true });
const origin = process.argv[2] ?? "http://127.0.0.1:4173";
assert.equal(new URL(origin).hostname, "127.0.0.1");
await chrome(origin, ["/"], async (send, url) => {
    const read = async (expression) => {
        const r = await send("Runtime.evaluate", {
            expression,
            returnByValue: true,
            awaitPromise: true,
        });
        if (r.exceptionDetails) throw Error(r.exceptionDetails.exception?.description);
        return r.result.value;
    };
    const q = (s) => "document.querySelector(" + JSON.stringify(s) + ")";
    const text = "document.body.textContent";
    const until = async (condition) => {
        for (let i = 0; i < 150; i++) {
            if (await read("Boolean(" + condition + ")")) return;
            await wait(100);
        }
        throw Error(condition + "\n" + (await read(text)).slice(0, 700));
    };
    const click = async (sel) => {
        await until(q(sel) + " && !" + q(sel) + ".disabled");
        await read(q(sel) + ".click()");
        await wait(110);
    };
    const by = (name) => click('button[aria-label="' + name + '"]');
    const has = (s) => until(text + ".includes(" + JSON.stringify(s) + ")");
    const press = async (name) => {
        const btn =
            "[...document.querySelectorAll('.lab button')].find(x=>x.textContent.trim()===" +
            JSON.stringify(name) +
            ")";
        await until(btn + "&&!" + btn + ".disabled");
        await read(btn + ".click()");
        await wait(120);
    };
    const resize = (width, height) =>
        send("Emulation.setDeviceMetricsOverride", {
            width,
            height,
            deviceScaleFactor: 1,
            mobile: false,
        });
    const shot = async (name) => {
        await wait(380);
        const overflow = await read(
            "[...document.querySelectorAll('header,.labbody,.labhead,.transport')].filter(x=>x.scrollWidth>x.clientWidth+2).map(x=>x.className)",
        );
        assert.deepEqual(overflow, []);
        const { data } = await send("Page.captureScreenshot", { format: "png" });
        await writeFile(output + "/" + name + ".png", Buffer.from(data, "base64"));
        console.log("Captured", name);
    };
    const set = async (sel, v) => {
        await until("!!" + q(sel));
        await read(
            `(()=>{const e=${q(sel)};Object.getOwnPropertyDescriptor(Object.getPrototypeOf(e),"value").set.call(e,${JSON.stringify(v)});e.dispatchEvent(new Event(e.tagName==="SELECT"?"change":"input",{bubbles:true}));})()`,
        );
        await wait(100);
    };
    const seek = async (us) => {
        const r = await read(q(".ruler") + ".getBoundingClientRect().toJSON()");
        await read(
            q(".ruler") +
                ".dispatchEvent(new PointerEvent('pointerdown',{bubbles:true,button:0,clientX:" +
                (r.x + (us / 864e8) * r.width) +
                "}))",
        );
        await wait(150);
        await until("Math.abs(Number(document.querySelector('main').dataset.cursor)-" + us + ")<100000");
    };
    const ready = "document.querySelector('main[aria-busy=false]')";
    const close = () => by("Close workspace");
    await send("Page.addScriptToEvaluateOnNewDocument", {
        source: `window.exportsSeen=[];const make=URL.createObjectURL.bind(URL);URL.createObjectURL=b=>{if(b.type.startsWith('text/csv')||b.type==='application/json')exportsSeen.push(b);return make(b)};document.addEventListener('click',e=>{if(e.target.download)e.preventDefault()},true);`,
    });
    await resize(1440, 900);
    await send("Page.navigate", { url });
    await until("performance.getEntriesByName('orbit:scene').length>0");
    await shot("opening");
    const initial = await read(q("main") + ".dataset.cursor");
    await by("Experiment");
    await shot("builder");
    const start = performance.now();
    await press("Compare");
    await has("131 more");
    console.log(
        "Compare to visible result, ms",
        Math.round(performance.now() - start),
        await read(q(".labbody") + ".textContent.match(/[0-9]+ ms in worker/)[0]"),
    );
    await shot("comparison");
    await read(q(".labbody") + ".scrollTop=650");
    await shot("metrics");
    for (const name of ["Config JSON", "Results JSON", "Tasks CSV", "Summary CSV"]) await press(name);
    assert.equal(await read("exportsSeen.length"), 4);
    assert.equal(await read("exportsSeen[1].text().then(s=>JSON.parse(s).egd.metrics.on_time)"), 611);
    assert.equal(await read("exportsSeen[2].text().then(s=>s.trim().split('\\n').length)"), 2001);
    await press("Tasks");
    await press("Completed · EGD");
    await shot("tasks");
    await set("[aria-label='Search tasks']", "T921");
    await press("T921");
    await has("Scheduling decision");
    await shot("inspector");
    await read(q(".labbody") + ".scrollTop=1000");
    await shot("decision");
    await press("Follow task →");
    await has("Jump to event");
    await click(".milestone:nth-last-child(6)");
    await until(q("main") + ".dataset.cursor==='7855739134'");
    await wait(850);
    await shot("replay");
    await press("Exit replay");
    await close();
    assert.equal(await read(q("main") + ".dataset.cursor"), initial);
    await click(".demoButton");
    await has("When can the result");
    await press("Pause");
    for (let i = 0; i < 3; i++) await press("Next");
    await has("Send the input");
    await wait(950);
    await shot("demo");
    await press("Previous");
    await has("back 2329.054 s");
    await press("Resume");
    await press("Pause");
    await press("Skip");
    await has("What did it cost?");
    await press("Exit demo");
    await click(".demoButton");
    await has("When can the result");
    await press("Skip");
    await press("Try a separate executor outage →");
    await has("Controlled EGD run only");
    await press("Pause");
    await press("Next");
    await has("Replacement assigned");
    await wait(940);
    await shot("replacement");
    await press("Skip");
    await has("Ground accepted");
    await until(q("main") + ".dataset.cursor==='31849151548'");
    await press("Exit replay");
    assert.equal(await read(q("main") + ".dataset.cursor"), initial);
    await seek(7858494679);
    await by("Fault injection");
    await set(".lab label:nth-of-type(2) select", "41335");
    await press("Inject fault");
    await has("Simulated fault · F1");
    await shot("failure");
    await press("Export scenario JSON");
    const outage = await read("exportsSeen.at(-1).text().then(s=>JSON.parse(s).faults[0])");
    assert.equal(outage.kind, "satellite");
    assert.equal(outage.from, "41335");
    assert.equal(outage.end_us - outage.start_us, 300000000);
    await press("Tasks");
    await set("[aria-label='Search tasks']", "T921");
    await press("T921");
    await has("Replacement assigned");
    await shot("recovery");
    await press("Compare");
    await has("7 reassignments");
    await press("Faults JSON");
    assert.deepEqual(await read("exportsSeen.at(-1).text().then(s=>JSON.parse(s).faults[0])"), outage);
    await press("Faults");
    await press("Restore F1");
    await has("Restored");
    await press("Clear & reset");
    await until(ready + "?.dataset.cursor==='0'");
    await close();
    await seek(7856239134);
    await by("Fault injection");
    await set(".lab select", "link");
    await set(".lab label:nth-of-type(2) select", "62261");
    await set(".lab label:nth-of-type(3) select", "41335");
    await press("Inject fault");
    await has("Simulated fault · F1");
    await press("Tasks");
    await set("[aria-label='Search tasks']", "T921");
    await press("T921");
    await has("Input interrupted");
    await press("Faults");
    await press("Restore F1");
    await has("Restored");
    await close();
    await by("Reset experiment");
    await until(ready + "?.dataset.cursor==='0'");
    for (const p of ["ecf", "egd"]) {
        await by("Experiment");
        await set(".lab label:nth-of-type(2) select", p);
        await set("[aria-label='Tasks']", "100");
        await press("Apply experiment");
        await until(ready + " && !document.querySelector('.lab')");
        await read(
            q(".ruler") + ".dispatchEvent(new KeyboardEvent('keydown',{key:'End',bubbles:true}))",
        );
        await until(ready + "?.dataset.state==='Completed'");
        assert.equal(await read(q("[data-metric='Submitted']") + ".textContent"), "100");
        assert.equal(await read(q("[aria-label='Scheduling policy']") + ".value"), p);
    }
    await resize(390, 844);
    await by("Experiment");
    await shot("mobile-builder");
    await press("Compare");
    await has("Matched outcomes");
    await shot("mobile");
    await close();
    await click(".demoButton");
    await has("When can the result");
    await shot("mobile-demo");
    await press("Exit demo");
    await read("window.dispatchEvent(new PageTransitionEvent('pagehide'))");
    await until("!document.querySelector('main')");
    await send("Page.reload");
    await until("performance.getEntriesByName('orbit:scene').length>0");
    await until(ready + "?.dataset.cursor===" + JSON.stringify(initial));
});
