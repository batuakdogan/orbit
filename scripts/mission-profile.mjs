// Compare installed Chrome renders at a fixed viewport. All probes are test-only.
import { chrome } from "../tests/browser/chrome.mjs";
import { mkdir, writeFile } from "node:fs/promises";
import { setTimeout as delay } from "node:timers/promises";
const out = "build/mission-" + (process.argv.includes("--before") ? "before" : "after");
await mkdir(out, { recursive: true });

function pageProbe(workerProbe) {
    const port = new BroadcastChannel("orbit-profile");
    window.workerStats = () =>
        new Promise((resolve) => {
            port.onmessage = (e) => resolve(e.data);
            port.postMessage("sample");
        });
    window.counts = { raf: 0, draw: 0, motion: 0, progress: 0 };
    function raf() {
        counts.raf++;
        requestAnimationFrame(raf);
    }
    requestAnimationFrame(raf);
    window.Worker = class extends Worker {
        constructor(url, opts) {
            const probe = String(url).endsWith("/runtime/worker.mjs");
            if (probe) {
                const source = "import " + JSON.stringify(String(url)) + ";(" + workerProbe + ")()";
                const wrapper = URL.createObjectURL(new Blob([source], { type: "text/javascript" }));
                super(wrapper, opts);
                this.addEventListener("message", () => URL.revokeObjectURL(wrapper), { once: true });
            } else super(url, opts);
            if (probe)
                this.addEventListener("message", (e) => {
                    if (e.data.type === "progress") counts.progress++;
                });
        }
    };
    const proto = CanvasRenderingContext2D.prototype;
    const clear = proto.clearRect,
        arc = proto.arc;
    let previous = "",
        current = "";
    proto.clearRect = function (...args) {
        if (this.canvas.classList.contains("overlay")) {
            counts.draw++;
            if (current !== previous) counts.motion++;
            previous = current;
            current = "";
        }
        return clear.apply(this, args);
    };
    proto.arc = function (x, y, ...args) {
        if (this.canvas.classList.contains("overlay"))
            current += x.toFixed(2) + "," + y.toFixed(2) + " ";
        return arc.call(this, x, y, ...args);
    };
}

function workerProbe() {
    // runtime.mjs schedules its normal playback turns via a 16 ms timer.
    self.turns = 0;
    const schedule = self.setTimeout;
    self.setTimeout = (fn, ms, ...args) =>
        ms === 16 && fn.name === "next"
            ? schedule(() => {
                  self.turns++;
                  fn();
              }, ms)
            : schedule(fn, ms, ...args);
    const port = new BroadcastChannel("orbit-profile");
    port.onmessage = () =>
        port.postMessage({
            turns: self.turns,
            assets: performance
                .getEntriesByType("resource")
                .map((r) => [r.name.split("/").at(-1), r.transferSize]),
        });
}

await chrome("http://127.0.0.1:4173", ["/"], async (send, url) => {
    const run = async (expr) => {
        const { result, exceptionDetails } = await send("Runtime.evaluate", {
            expression: expr,
            returnByValue: true,
            awaitPromise: true,
        });
        if (exceptionDetails) throw Error(exceptionDetails.exception?.description);
        return result.value;
    };
    const click = async (selector) => {
        await run("document.querySelector(" + JSON.stringify(selector) + ").click()");
        await delay(300);
    };
    const button = (name) => click('button[aria-label="' + name + '"]');
    const shot = async (name) => {
        const { data } = await send("Page.captureScreenshot", { format: "png" });
        await writeFile(out + "/" + name + ".png", Buffer.from(data, "base64"));
    };
    await send("Page.addScriptToEvaluateOnNewDocument", {
        source: "(" + pageProbe + ")(" + workerProbe + ")",
    });
    await send("Emulation.setDeviceMetricsOverride", {
        width: 1440,
        height: 900,
        deviceScaleFactor: 1,
        mobile: false,
    });
    await send("Page.navigate", { url });
    for (let n = 0; !(await run("performance.getEntriesByName('orbit:scene').length")); n++) {
        if (n > 150) throw Error(await run("document.body.innerText"));
        await delay(100);
    }
    await delay(1200);
    const { assets } = await run("workerStats()");
    const page = await run(
        "performance.getEntries().filter(e=>['navigation','resource'].includes(e.entryType)).map(r=>[r.name.split('/').at(-1),r.transferSize])",
    );
    console.log({
        page: page.filter((r) => r[1] > 50000),
        assets,
        pageBytes: page.reduce((s, r) => s + r[1], 0),
        workerBytes: assets.reduce((s, r) => s + r[1], 0),
    });
    await shot("global");
    async function sample(name, motion) {
        const stats = async () => ({
            ...(await run("({...counts,ms:performance.now()})")),
            turns: (await run("workerStats()")).turns,
        });
        const start = await stats();
        if (!motion) await delay(3000);
        else {
            const from = performance.now();
            while (performance.now() - from < 3000) {
                await motion((performance.now() - from) / 1000);
                await delay(10);
            }
        }
        const end = await stats(),
            seconds = (end.ms - start.ms) / 1000;
        console.log(
            name,
            Object.fromEntries(
                ["raf", "draw", "motion", "progress", "turns"].map((k) => [
                    k,
                    +((end[k] - start[k]) / seconds).toFixed(1),
                ]),
            ),
        );
    }
    if (!process.argv.includes("--views")) {
        await sample("paused");
        await button("Play");
        await sample("playback");
        const mouse = (type, x, y, extra = {}) =>
            send("Input.dispatchMouseEvent", { type, x, y, ...extra });
        await mouse("mousePressed", 730, 400, { button: "left", buttons: 1 });
        await sample("rotation", (s) =>
            mouse("mouseMoved", 730 + 165 * Math.sin(s * 3), 400 + 45 * Math.sin(s * 4), {
                button: "left",
                buttons: 1,
            }),
        );
        await mouse("mouseReleased", 790, 380, { button: "left" });
        await shot("rotation");
        await button("Global view");
        await sample("zoom", (s) =>
            mouse("mouseWheel", 730, 400, { deltaX: 0, deltaY: Math.floor(s * 2) % 2 ? 4 : -4 }),
        );
        await button("Global view");
        await button("Satellite catalog");
        await click(".catalog");
        await sample("inspector");
        await click(".inspector .actions button:nth-child(2)");
        await sample("tracking");
        await shot("tracking");
        await button("Global view");
        await button("Close HST");
        await button("Event history");
        await sample("console");
        await button("Close events");
        await button("Pause");
    }
    for (const [name, h] of [
        ["day", 18],
        ["twilight", 22],
        ["night", 8],
    ]) {
        await run("document.querySelector('.ruler').focus()");
        const current = await run("Number(document.querySelector('main').dataset.cursor)");
        for (const [key, shift] of [
            ["Home", false],
            ...Array.from({ length: h }, () => ["ArrowRight", true]),
        ]) {
            await run(
                "document.querySelector('.ruler').dispatchEvent(new KeyboardEvent('keydown',{key:'" +
                    key +
                    "',shiftKey:" +
                    shift +
                    ",bubbles:true}))",
            );
            await delay(45);
            for (
                let i = 0;
                i < 60 && (await run("document.querySelector('main').ariaBusy==='true'"));
                i++
            )
                await delay(25);
        }
        await run("document.querySelector('.ruler').blur()");
        await delay(550);
        if ((await run("Number(document.querySelector('main').dataset.cursor)")) !== h * 3600000000)
            throw Error("seek from " + current);
        await shot(name);
    }
});
