// Keep Emscripten and the module worker together, outside the JS bundler.
import sharp from "sharp";
import { createHash } from "node:crypto";
import {
    cpSync,
    existsSync,
    mkdirSync,
    readFileSync,
    readdirSync,
    writeFileSync,
    rmSync,
} from "node:fs";
import { join } from "node:path";

const release = process.argv.includes("--public-demo");
const display = release ? "public-display" : "display";
const publicRoot = release ? "../../build/mission-public" : "public";
const dist = join(publicRoot, "bundles");
const files = new Map();
for (const path of [
    "wasm/orbit.mjs",
    "wasm/orbit.wasm",
    `${display}/contacts.json`,
    `${display}/display.json`,
    `${display}/positions.bin`,
]) {
    if (!existsSync("../../build/" + path))
        throw Error(
            "Missing build/" +
                path +
                ". Follow docs/mission-control.md to prepare WASM and the display data.",
        );
}
for (const directory of ["apps/wasm/runtime", "build/wasm"]) {
    const names = directory.startsWith("build")
        ? ["orbit.mjs", "orbit.wasm"]
        : readdirSync("../../" + directory)
              .filter((name) => name.endsWith(".mjs"))
              .sort();
    for (const name of names)
        files.set(join(directory, name), readFileSync(join("../..", directory, name)));
}
for (const name of ["contacts.json", "display.json", "positions.bin"]) {
    files.set(name, readFileSync("../../build/" + display + "/" + name));
}
files.set("config.json", readFileSync("../../experiments/baseline.json"));
// Keep each source sample bit-exact. One shared boundary row makes each
// hourly file independently interpolable for a cold seek in either direction.
const manifest = JSON.parse(files.get("display.json"));
const raw = files.get("positions.bin");
const digest = (bytes) => createHash("sha256").update(bytes).digest("hex");
const stride = 8 + 24 * manifest.satellites.length;
if (digest(raw) !== manifest.sha256 || raw.length !== manifest.rows * stride || raw.length > 32 << 20)
    throw Error("Invalid display table");
if (release) {
    // Fail closed if the local research export or the small CI fixture was selected.
    if (
        !manifest.synthetic_elements ||
        manifest.satellites.length !== 8 ||
        manifest.dataset_id !== "gp-35defcd0c6e79346" ||
        digest(files.get("contacts.json")) !== manifest.trace_sha256
    )
        throw Error("Expected the eight-spacecraft public export");
    // The isolated staging folder contains generated assets only.
    rmSync(publicRoot, { recursive: true, force: true });
    mkdirSync(publicRoot, { recursive: true });
    cpSync("public/notices", join(publicRoot, "notices"), { recursive: true });
    for (const name of ["orbit.svg", "orbit-preview.jpg"])
        cpSync(join("public", name), join(publicRoot, name));
}
const hour = 3_600_000_000;
manifest.blocks = [];
let first = 0;
for (let i = 1; i < manifest.rows; i++) {
    const t = Number(raw.readBigInt64LE(i * stride));
    if (t % hour && i !== manifest.rows - 1) continue;
    const block = raw.subarray(first * stride, (i + 1) * stride);
    files.set("positions-" + manifest.blocks.length + ".bin", block);
    manifest.blocks.push({ rows: i - first + 1, sha256: digest(block) });
    first = i;
}
files.delete("positions.bin");
files.set("display.json", Buffer.from(JSON.stringify(manifest)));
sharp.concurrency(2);
for (const [name, quality] of [
    ["blue-marble", 88],
    ["black-marble", 90],
    ["clouds", 82],
]) {
    files.set(
        name + ".webp",
        await sharp("earth/" + name + ".jpg")
            .webp({ quality })
            .toBuffer(),
    );
}
const hash = createHash("sha256");
for (const [path, bytes] of files) hash.update(path).update(bytes);
hash.update(readFileSync("package-lock.json"));
hash.update(readFileSync("scripts/prepare.mjs"));
const key = hash.digest("hex").slice(0, 20);
const target = join(dist, key);
mkdirSync(dist, { recursive: true });
for (const prior of readdirSync(dist)) {
    if (/^[a-f0-9]{20}$/.test(prior) && prior !== key) rmSync(join(dist, prior), { recursive: true });
}
for (const [path, bytes] of files) {
    const file = join(target, path);
    mkdirSync(join(file, ".."), { recursive: true });
    writeFileSync(file, bytes);
}
for (const dir of ["Assets", "ThirdParty", "Workers", "Widgets"]) {
    cpSync("node_modules/cesium/Build/Cesium/" + dir, join(target, "cesium", dir), {
        recursive: true,
        // Synced desktops can contain numbered duplicate files outside the package.
        filter: (src) => !/ \d+\.[^/]+$/.test(src),
    });
}
for (const file of ["LICENSE.md", "ThirdParty.json", "ThirdParty.extra.json"])
    cpSync("node_modules/cesium/" + file, join(target, "cesium", file));
for (const name of ["react", "react-dom", "scheduler"])
    cpSync("node_modules/" + name + "/LICENSE", join(target, name + "-license.txt"));
cpSync("node_modules/@fontsource/ibm-plex-sans/LICENSE", join(target, "plex-license.txt"));
cpSync("node_modules/@fontsource/ibm-plex-mono/LICENSE", join(target, "mono-license.txt"));
writeFileSync(join(dist, "version.json"), JSON.stringify({ key }));
console.log("Prepared Mission Control assets", key);
