// Run against the local Vite preview with the original frozen day. Uses installed Chrome.
import assert from "node:assert/strict";
import { mkdir, writeFile, readFile } from "node:fs/promises";
import { setTimeout as delay } from "node:timers/promises";
import { chrome } from "../tests/browser/chrome.mjs";

const output = process.argv[2] ? "build/mission-dev-shots" : "build/mission-shots";
await mkdir(output, { recursive: true });
const url = new URL(process.argv[2] ?? "http://127.0.0.1:4173/");
assert.equal(url.hostname, "127.0.0.1");
// Prove that packaging changes neither the samples nor the shared seam rows.
const root = process.argv[2] ? "apps/mission/public/bundles/" : "apps/mission/dist/bundles/";
const { key } = JSON.parse(await readFile(root + "version.json", "utf8"));
const folder = root + key + "/";
const manifest = JSON.parse(await readFile(folder + "display.json", "utf8"));
const original = await readFile("build/display/positions.bin");
const stride = 8 + 24 * manifest.satellites.length;
let offset = 0;
for (const [i, block] of manifest.blocks.entries()) {
    const bytes = await readFile(folder + "positions-" + i + ".bin");
    assert.equal(bytes.length, block.rows * stride);
    assert.ok(
        bytes.equals(original.subarray(offset, offset + bytes.length)),
        "changed ephemeris block " + i,
    );
    offset += bytes.length - stride;
}
assert.equal(offset + stride, original.length);
await chrome(url.origin, [url.pathname], async (send, address) => {
    async function evaluate(expression) {
        const reply = await send("Runtime.evaluate", {
            expression,
            returnByValue: true,
            awaitPromise: true,
        });
        if (reply.exceptionDetails)
            throw Error(reply.exceptionDetails.exception?.description ?? expression);
        return reply.result.value;
    }
    async function until(expression, timeout = 15000) {
        const start = Date.now();
        while (!(await evaluate(expression))) {
            if (Date.now() - start > timeout)
                throw Error(
                    expression + " · " + (await evaluate("document.body.innerText.slice(0,500)")),
                );
            await delay(80);
        }
    }
    const resize = (width, height) =>
        send("Emulation.setDeviceMetricsOverride", {
            width,
            height,
            deviceScaleFactor: 1,
            mobile: false,
        });
    const shot = async (name) => {
        const { data } = await send("Page.captureScreenshot", { format: "png" });
        await writeFile(output + "/" + name + ".png", Buffer.from(data, "base64"));
    };
    const ready = "document.querySelector('main[aria-busy=false]')";
    const paused = ready + "?.dataset.state==='Paused'";
    const cursor = "Number(document.querySelector('main').dataset.cursor)";
    const click = async (selector) => {
        const center = await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});
      if(!e || e.disabled) return null;
      const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2}})()`);
        assert.ok(center, selector);
        await tap(center.x, center.y);
    };
    async function tap(x, y) {
        for (const type of ["mousePressed", "mouseReleased"])
            await send("Input.dispatchMouseEvent", { type, x, y, button: "left", clickCount: 1 });
        await delay(100);
    }
    const button = (label) => click('button[aria-label="' + label + '"]');
    const select = async (name, value) => {
        await evaluate(`(()=>{const e=document.querySelector('select[aria-label="${name}"]');
      e.value="${value}";e.dispatchEvent(new Event("change",{bubbles:true}))})()`);
        await delay(150);
        await until(ready + " !== null");
    };
    await send("Page.addScriptToEvaluateOnNewDocument", {
        source: `
    window.draws=0;
    // Reproduce maps finishing after the paused globe has stopped drawing.
    const decode=HTMLImageElement.prototype.decode;
    HTMLImageElement.prototype.decode=async function(){
      await decode.call(this);
      if (this.src.endsWith(".webp")) {
        await new Promise(resolve=>setTimeout(resolve,900));
        window.beforeMaps=window.draws;
      }
    };
    const clear=CanvasRenderingContext2D.prototype.clearRect;
    CanvasRenderingContext2D.prototype.clearRect=function(...args){
      if (this.canvas.classList.contains("overlay")) window.draws++;
      return clear.apply(this,args);
    };
  `,
    });
    await resize(1440, 900);
    await send("Page.navigate", { url: address });
    await until("document.querySelector('main, [role=alert]')!==null");
    await until("performance.getEntriesByName('orbit:scene').length>0");
    assert.ok(await evaluate("window.draws >= window.beforeMaps + 2"), "missing texture upload frame");
    await delay(600);
    if (!manifest.synthetic_elements) await shot("global");
    await until(paused);
    const loaded = await evaluate(`(()=>{
    const gl=document.querySelector('.earth canvas')?.getContext("webgl2");
    const ext=gl?.getExtension("WEBGL_debug_renderer_info");
    const resources=performance.getEntriesByType("resource");
    return {renderer:ext && gl.getParameter(ext.UNMASKED_RENDERER_WEBGL),
      bytes:resources.reduce((s,r)=>s+r.transferSize,performance.getEntriesByType("navigation")[0].transferSize),
      external:resources.filter(r=>!r.name.startsWith(location.origin)&&r.name.startsWith("http")).map(r=>r.name),
      marks:performance.getEntriesByType("mark").map(e=>[e.name,e.startTime]).slice(-8),
      heap:performance.memory?.usedJSHeapSize, alerts:document.querySelector('[role=alert]')?.textContent};
  })()`);
    console.log(loaded);
    assert.deepEqual(loaded.external, []);
    assert.ok(!loaded.alerts);
    const state = (type) => ready + "?.dataset.state==='" + type + "'";
    const generation = "Number(document.querySelector('main').dataset.generation)";
    if (manifest.synthetic_elements) {
        await until("document.querySelector('.fixture')?.textContent==='Synthetic orbits'");
        await button("Reset experiment");
        await until(paused + " && " + cursor + "===0");
        // Overlapping seeks must not interleave two event streams.
        await evaluate(`for(const key of ["ArrowRight","End","Home"])
            document.querySelector(".ruler").dispatchEvent(new KeyboardEvent("keydown",{key,bubbles:true}))`);
        await until(paused + " && " + cursor + "===60000000");
        await button("Play");
        await until(state("Running"));
        await button("Reset experiment");
        await until(paused + " && " + cursor + "===0");
        const previous = await evaluate(generation);
        await select("Scheduling policy", "ecf");
        await until(paused + " && " + generation + ">" + previous);
        await evaluate("window.dispatchEvent(new PageTransitionEvent('pagehide'))");
        await until("!document.querySelector('main, .earth canvas')");
        return;
    }
    const metrics = () =>
        evaluate(
            "Object.fromEntries([...document.querySelectorAll('[data-metric]')].map(e=>[e.dataset.metric,Number(e.textContent)]))",
        );
    const key = async (key) => {
        for (const type of ["keyDown", "keyUp"])
            await send("Input.dispatchKeyEvent", { type, key, code: key });
        await delay(150);
    };
    async function layout() {
        const errors =
            await evaluate(`[...document.querySelectorAll("main,header,.transport,.work,.timeline,.console,.inspector")].filter(
      el=>el.scrollWidth>el.clientWidth+1 || (el.matches("main,.work")&&el.scrollHeight>el.clientHeight+1)).map(el=>el.tagName+"."+el.className)`);
        assert.deepEqual(errors, []);
        assert.ok(await evaluate("document.querySelector('.ruler canvas').height>=35"));
    }
    async function capture(name, width, height) {
        await resize(width, height);
        await delay(450);
        await shot(name);
        await layout();
    }
    const initial = await evaluate(cursor);
    const initialMetrics = await metrics();
    assert.deepEqual(initialMetrics, {
        Submitted: 1000,
        Computed: 1000,
        Delivered: 988,
        "On time": 603,
    });
    await layout();
    await tap(781, 464); // Projected HST at the frozen opening, 1440 × 900, DPR 1
    await until("document.querySelector('.inspector h2')?.innerText==='HST'");
    await until("document.querySelector('.inspector .flow')!==null");
    await delay(400);
    await shot("inspector");
    await click(".inspector .actions button:nth-child(3)");
    await until(
        "document.querySelector('.inspector .actions button:nth-child(3)').innerText==='Show path'",
    );
    await click(".inspector .actions button:nth-child(3)");
    await button("Focus HST");
    await delay(850);
    await shot("communication");
    await click(".inspector .actions button:nth-child(2)");
    await until("document.querySelector('.inspector small')?.innerText.includes('Tracking')");
    await button("Global view");
    await button("Close HST");
    await button("Satellite catalog");
    await delay(350);
    assert.equal(await evaluate("document.querySelectorAll('.catalog').length"), 8);
    await shot("catalog");
    await click("input[type=search]");
    await send("Input.insertText", { text: "20580" });
    await until("document.querySelectorAll('.catalog').length===1");
    await click(".catalog");
    await key("Escape");
    await button("Inspect ISTANBUL");
    await until("document.querySelector('.inspector')?.innerText.includes('Synthetic ground station')");
    await button("Focus ISTANBUL");
    await delay(850);
    await button("Global view");
    await button("Close ISTANBUL");
    for (const section of ["Layers", "Display settings"]) {
        await button(section);
        const checkboxes = await evaluate("document.querySelectorAll('.toggle input').length");
        assert.equal(checkboxes, section === "Layers" ? 6 : 3);
        for (let i = 0; i < checkboxes; i++) {
            const sel = ".toggle:nth-of-type(" + (i + 1) + ") input";
            await click(sel);
            assert.equal(await evaluate("document.querySelector('" + sel + "').checked"), false);
            await click(sel);
        }
        await key("Escape");
    }
    await button("Display settings");
    await click(".toggle:first-of-type input");
    await key("Escape");
    await delay(350);
    await shot("clouds-off");
    assert.ok(
        !(await readFile(output + "/global.png")).equals(await readFile(output + "/clouds-off.png")),
    );
    await button("Display settings");
    await click(".toggle:first-of-type input");
    await key("Escape");
    await button("Experiment");
    await until("document.querySelector('.sidebar')?.innerText.includes('1000')");
    await key("Escape");
    await button("Event history");
    await until("document.querySelector('.entry')!==null");
    await delay(450);
    await shot("console");
    await click(".console .heading button:nth-last-child(2)");
    await until("document.querySelector('.console .heading').innerText.includes('Follow')");
    await click(".console input");
    await send("Input.insertText", { text: "T837" });
    await until("document.querySelector('.route')?.innerText.includes('Executor HST')");
    await shot("route");
    await button("Close events");
    await capture("desktop", 1920, 1080);
    await capture("laptop", 1366, 768);
    await capture("compact", 1280, 800);
    await capture("mobile", 390, 844);
    await button("Inspect ISTANBUL");
    await capture("mobile-station", 390, 844);
    await button("Close ISTANBUL");
    await button("Event history");
    await until("document.querySelector('.entry')!==null");
    await capture("mobile-events", 390, 844);
    await button("Close events");
    await resize(1440, 900);
    await delay(400);
    const projection = "document.querySelector('.overlay').toDataURL()";
    const home = await evaluate(projection);
    const mouse = (type, x, y) =>
        send("Input.dispatchMouseEvent", {
            type,
            x,
            y,
            button: "left",
            buttons: type === "mouseReleased" ? 0 : 1,
            clickCount: 1,
        });
    await mouse("mousePressed", 730, 370);
    for (let x = 730; x < 870; x += 12) {
        await mouse("mouseMoved", x, 370);
        await delay(18);
    }
    await mouse("mouseReleased", 870, 370);
    await delay(400);
    assert.notEqual(await evaluate(projection), home);
    await button("Global view");
    await delay(300);
    const beforeZoom = await evaluate(projection);
    await send("Input.dispatchMouseEvent", {
        type: "mouseWheel",
        x: 730,
        y: 370,
        deltaX: 0,
        deltaY: -180,
    });
    await delay(500);
    assert.notEqual(await evaluate(projection), beforeZoom);
    await button("Global view");
    if (await evaluate("document.fullscreenEnabled")) {
        await button("Fullscreen");
        await until("!!document.fullscreenElement");
        await button("Exit fullscreen");
        await until("!document.fullscreenElement");
        console.log("Entered and exited fullscreen");
    }
    await button("Play");
    await until(state("Running") + " && " + cursor + ">" + initial);
    await until("document.querySelector('.recent')?.innerText.includes('History')");
    await shot("history");
    const start = await evaluate("[draws,performance.now()]");
    await delay(1900);
    const stop = await evaluate("[draws,performance.now()]");
    console.log({ renders: stop[0] - start[0], elapsedMs: stop[1] - start[1] });
    await shot("playback");
    await button("Pause");
    await until(paused);
    const after = await evaluate(cursor);
    await delay(250);
    assert.equal(await evaluate(cursor), after);
    await select("Playback speed", 1000);
    await button("Play");
    await until(state("Running") + " && " + cursor + ">" + after);
    await button("Pause");
    await until(paused);
    await button("Reset experiment");
    await until(paused + " && " + cursor + "===0");
    assert.equal((await metrics()).Submitted, 0);
    await button("Step one event");
    await until(paused);
    await button("Next ground pass or end");
    await until(paused + " && " + cursor + ">0");
    const before = await evaluate(generation);
    await click(".ruler");
    await until(paused + " && " + cursor + "===43200000000");
    await key("ArrowLeft");
    await until(paused + " && " + cursor + "===43140000000");
    assert.ok((await evaluate(generation)) > before);
    await button("Event history");
    await until("document.querySelector('.entry')!==null");
    await button("Close events");
    for (const [policy, delivered, onTime] of [
        ["ecf", 972, 480],
        ["egd", 997, 611],
    ]) {
        const old = await evaluate(generation);
        await select("Scheduling policy", policy);
        await until(paused + " && " + cursor + "===0 && " + generation + ">" + old);
        assert.deepEqual(await metrics(), { Submitted: 0, Computed: 0, Delivered: 0, "On time": 0 });
        await button("Event history");
        assert.equal(await evaluate("document.querySelectorAll('.entry').length"), 0);
        await button("Close events");
        if (policy === "ecf") {
            await evaluate("document.querySelector('.ruler').focus()");
            await key("End");
        } else {
            await select("Playback speed", 3600);
            await button("Play");
            await until(state("Running") + " && " + cursor + ">30000000000");
            await shot("workload");
            const partial = await metrics();
            assert.ok(partial.Submitted > partial.Delivered && partial.Submitted < 1000);
        }
        await until(state("Completed") + " && " + cursor + "===86400000000", 45000);
        const result = await metrics();
        console.log(policy, result);
        assert.deepEqual(result, {
            Submitted: 1000,
            Computed: 1000,
            Delivered: delivered,
            "On time": onTime,
        });
        await shot(policy);
    }
    await button("Replay");
    await until(state("Running") + " && " + cursor + "<10000000000");
    await button("Pause");
    await until(paused);
    await button("Reset experiment");
    await until(paused + " && " + cursor + "===0");
    await send("HeapProfiler.collectGarbage");
    console.log("After reset", await send("Runtime.getHeapUsage"));
    assert.equal(await evaluate("document.querySelectorAll('[role=alert]').length"), 0);
    assert.deepEqual(
        await evaluate(
            "performance.getEntriesByType('resource').filter(r=>r.responseStatus>=400).map(r=>r.name)",
        ),
        [],
    );
});
