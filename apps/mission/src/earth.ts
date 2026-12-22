import {
    Cartesian2,
    Cartesian3,
    CesiumWidget,
    Color,
    Ellipsoid,
    HeadingPitchRange,
    JulianDate,
    Material,
    Math as Geo,
    Matrix4,
    PerspectiveFrustum,
    PolylineCollection,
    SceneTransforms,
    Credit,
    CreditDisplay,
    PostProcessStage,
} from "cesium";
import "cesium/Build/Cesium/Widgets/widgets.css";
import surface from "./surface.glsl?raw";
import { bundle, trackHalfSpan, pathBucket } from "./model";
import type { Data, Layers, Snapshot } from "./model";

import type { Fault } from "./research";
export interface SceneState {
    faults: Fault[];
    replacement?: string;
    center?: string[];
    snap: Snapshot;
    selected: string;
    tracked: boolean;
    layers: Layers;
    hiddenPaths: Set<string>;
}
interface Point {
    id: string;
    x: number;
    y: number;
    name: string;
}
type Rect = [number, number, number, number];
const cyan = "#72d5f5",
    white = "#f2f6fa";

// Test the complete camera-to-target segment in scaled WGS84 space.
// Projected names and pick regions must disappear with their markers.
function visible(camera: Cartesian3, target: Cartesian3) {
    const e = Ellipsoid.WGS84;
    const p = e.transformPositionToScaledSpace(camera, new Cartesian3());
    const q = e.transformPositionToScaledSpace(target, new Cartesian3());
    const v = Cartesian3.subtract(q, p, new Cartesian3());
    const f = Geo.clamp(-Cartesian3.dot(p, v) / Cartesian3.magnitudeSquared(v), 0, 1);
    Cartesian3.multiplyByScalar(v, f, v);
    return Cartesian3.magnitudeSquared(Cartesian3.add(p, v, v)) >= 1 - 1e-10;
}

export function position(data: Data, index: number, t: number) {
    return Cartesian3.fromArray(data.eph.xyz(index, t));
}
export function geodetic(data: Data, index: number, t: number) {
    const p = Ellipsoid.WGS84.cartesianToCartographic(position(data, index, t));
    const a = Math.max(0, t - 2.5e6),
        b = Math.min(data.m.horizon_us, t + 2.5e6);
    const speed =
        (Cartesian3.distance(position(data, index, a), position(data, index, b)) * 1000) / (b - a);
    return {
        lat: Geo.toDegrees(p.latitude),
        lon: Geo.toDegrees(p.longitude),
        alt: p.height / 1000,
        speed,
    };
}

// Fade the open ends of a bounded trace rather than joining unrelated positions.
function trail(ink: Color) {
    return new Material({
        translucent: true,
        fabric: {
            uniforms: { ink },
            source: `uniform vec4 ink;
    czm_material czm_getMaterial(czm_materialInput line) {
      czm_material m=czm_getDefaultMaterial(line);
      m.diffuse=ink.rgb;
      m.alpha=ink.a*smoothstep(0.0,0.14,min(line.st.s,1.0-line.st.s));
      return m;
    }`,
        },
    });
}
export class Earth {
    private readonly widget: CesiumWidget;
    private readonly epoch: JulianDate;
    private readonly paths: PolylineCollection;
    private readonly overlay: CanvasRenderingContext2D;
    private readonly observer?: ResizeObserver;
    private readonly abort = new AbortController();
    private readonly ground: Cartesian3;
    private readonly normal = Color.fromCssColorString("#d4e0e9").withAlpha(0.56);
    private readonly accent = Color.fromCssColorString(cyan);
    private state?: SceneState;
    private points: Point[] = [];
    private hover = "";
    private bucket = -1;
    private homeView = true;
    private surface?: Material;
    private surfaceFrames = 0;
    private removeDraw: () => void;
    private pointer?: [number, number];

    constructor(
        private host: HTMLElement,
        canvas: HTMLCanvasElement,
        private data: Data,
        select: (id: string) => void,
        stopTracking: () => void,
        private error: (msg: string) => void,
    ) {
        this.overlay = canvas.getContext("2d")!;
        this.epoch = JulianDate.fromIso8601(data.m.start_utc);
        const station = data.m.station;
        this.ground = Cartesian3.fromArray(data.m.station_xyz_m);
        const expected = Cartesian3.fromDegrees(
            station.longitude_deg,
            station.latitude_deg,
            station.height_m,
        );
        if (Cartesian3.distance(expected, this.ground) > 0.01)
            throw Error("Station coordinates disagree");
        CreditDisplay.cesiumCredit = new Credit("CesiumJS", true);
        const w = (this.widget = new CesiumWidget(host, {
            baseLayer: false,
            shouldAnimate: false,
            automaticallyTrackDataSourceClocks: false,
            scene3DOnly: true,
            requestRenderMode: true,
            maximumRenderTimeChange: Infinity,
            showRenderLoopErrors: false,
            useBrowserRecommendedResolution: true,
            contextOptions: { webgl: { alpha: false, antialias: true } },
        }));
        try {
            const { scene } = w;
            scene.backgroundColor = Color.fromCssColorString("#030507");
            scene.highDynamicRange = false;
            // Attenuate the faint background in Cesium's Tycho sky box, preserving
            // bright stars, colored limb scattering and all depth-writing geometry.
            scene.postProcessStages.add(
                new PostProcessStage({
                    fragmentShader: `
      uniform sampler2D colorTexture;
      uniform sampler2D depthTexture;
      in vec2 v_textureCoordinates;
      void main() {
        vec4 color = texture(colorTexture, v_textureCoordinates);
        if (texture(depthTexture, v_textureCoordinates).r >= 1.0) {
          float light = max(max(color.r, color.g), color.b);
          float gain = smoothstep(0.10, 0.53, light);
          color.rgb *= 0.08 + 0.92 * gain;
        }
        out_FragColor = color;
      }`,
                }),
            );
            scene.postProcessStages.fxaa.enabled = true;
            scene.globe.baseColor = Color.fromCssColorString("#101921");
            scene.globe.enableLighting = true;
            scene.globe.dynamicAtmosphereLighting = true;
            scene.globe.dynamicAtmosphereLightingFromSun = true;
            // Retain the Sun-driven sky. The surface shader performs illumination
            // once, so keep Cesium's additional Lambert pass beyond the zoom limit.
            scene.globe.lightingFadeInDistance = 2e8;
            scene.globe.lightingFadeOutDistance = 1e8;
            scene.globe.showGroundAtmosphere = false;
            scene.globe.showWaterEffect = false;
            scene.globe.depthTestAgainstTerrain = true;
            scene.globe.maximumScreenSpaceError = 1.3;
            if (scene.skyAtmosphere) {
                scene.skyAtmosphere.brightnessShift = 0.015;
                scene.skyAtmosphere.saturationShift = -0.12;
            }
            if (scene.sun) scene.sun.show = false;
            if (scene.moon) scene.moon.show = false;
            const controls = scene.screenSpaceCameraController;
            controls.minimumZoomDistance = 160000;
            controls.maximumZoomDistance = 85e6;
            controls.inertiaSpin = 0.68;
            controls.inertiaZoom = 0.65;
            this.paths = scene.primitives.add(new PolylineCollection());
            // Cesium destroys each polyline’s material when its collection is released.
            data.m.satellites.forEach(() =>
                this.paths.add({ positions: [], show: false, material: trail(this.normal) }),
            );
            this.removeDraw = scene.postRender.addEventListener(() => this.draw());
            scene.renderError.addEventListener(() =>
                error("Rendering stopped. Check WebGL2 acceleration and reload."),
            );
            const options = { signal: this.abort.signal };
            const cancel = () => {
                scene.camera.cancelFlight();
                this.homeView = false;
                if (this.state?.tracked) stopTracking();
            };
            scene.canvas.addEventListener(
                "webglcontextlost",
                () => error("Graphics context lost. Close other 3D tabs and reload."),
                options,
            );
            scene.canvas.addEventListener(
                "pointerdown",
                (e) => {
                    scene.camera.cancelFlight();
                    if (!this.hit(e) || e.button !== 0) cancel();
                    this.pointer = [e.clientX, e.clientY];
                },
                options,
            );
            scene.canvas.addEventListener("wheel", cancel, { ...options, passive: true });
            scene.canvas.addEventListener(
                "pointermove",
                (e) => {
                    if (e.buttons) {
                        if (
                            this.pointer &&
                            Math.hypot(e.clientX - this.pointer[0], e.clientY - this.pointer[1]) > 6
                        ) {
                            cancel();
                            this.pointer = undefined;
                        }
                        return;
                    }
                    const id = this.hit(e);
                    if (id !== this.hover) {
                        this.hover = id;
                        scene.canvas.style.cursor = id ? "pointer" : "grab";
                        scene.canvas.title = id
                            ? data.name(id) + (id === station.id ? "" : " · " + data.idLabel + " " + id)
                            : "";
                        scene.requestRender();
                    }
                },
                options,
            );
            scene.canvas.addEventListener(
                "pointerleave",
                () => {
                    this.hover = "";
                    scene.requestRender();
                },
                options,
            );
            scene.canvas.addEventListener(
                "pointerup",
                (e) => {
                    if (
                        !this.pointer ||
                        e.button !== 0 ||
                        Math.hypot(e.clientX - this.pointer[0], e.clientY - this.pointer[1]) > 6
                    )
                        return;
                    const id = this.hit(e);
                    if (id) select(id);
                },
                options,
            );
            this.observer = new ResizeObserver(() => {
                w.resize();
                if (this.homeView) this.home();
                scene.requestRender();
            });
            this.observer.observe(host);
            w.resolutionScale = Math.min(devicePixelRatio, 1.65);
            this.home();
            void this.imagery();
        } catch (error) {
            this.abort.abort();
            this.observer?.disconnect();
            w.destroy();
            throw error;
        }
    }

    private async imagery() {
        const { scene } = this.widget;
        try {
            const [dayMap, nightMap, cloudMap] = await Promise.all(
                ["blue-marble", "black-marble", "clouds"].map(async (name) => {
                    const image = new Image();
                    image.src = bundle + name + ".webp";
                    await image.decode();
                    return image;
                }),
            );
            if (this.abort.signal.aborted) return;
            const flags = this.state?.layers;
            this.surface = new Material({
                translucent: false,
                fabric: {
                    uniforms: {
                        dayMap,
                        nightMap,
                        cloudMap,
                        lights: Number(flags?.lights ?? true),
                        clouds: Number(flags?.clouds ?? true),
                    },
                    source: surface,
                },
            });
            scene.globe.material = this.surface;
            scene.requestRender();
        } catch {
            if (!this.abort.signal.aborted)
                this.error("Earth map unavailable. Check local imagery files and reload.");
        }
    }
    private hit(e: PointerEvent) {
        const r = this.host.getBoundingClientRect();
        return (
            this.points.find((p) => Math.hypot(e.clientX - r.left - p.x, e.clientY - r.top - p.y) < 14)
                ?.id ?? ""
        );
    }
    private target(id: string) {
        const i = this.data.m.satellites.findIndex((s) => String(s.id) === id);
        return i < 0 ? this.ground : position(this.data, i, this.state?.snap.cursor_us ?? 0);
    }
    home() {
        const { camera } = this.widget.scene;
        camera.cancelFlight();
        camera.lookAtTransform(Matrix4.IDENTITY);
        this.homeView = true;
        const aspect = this.host.clientWidth / Math.max(1, this.host.clientHeight);
        const fovy = (camera.frustum as PerspectiveFrustum).fovy!;
        const fraction = Math.min(0.87, aspect * 0.93);
        const distance = 6378137 * Math.hypot(1, 1 / (fraction * Math.tan(fovy / 2)));
        camera.setView({ destination: Cartesian3.fromDegrees(22, 36, distance - 6378137) });
        this.widget.scene.requestRender();
    }
    focus(id: string) {
        this.homeView = false;
        const { camera } = this.widget.scene;
        camera.cancelFlight();
        camera.lookAtTransform(Matrix4.IDENTITY);
        const p = Ellipsoid.WGS84.cartesianToCartographic(this.target(id));
        camera.flyTo({
            destination: Cartesian3.fromRadians(p.longitude, p.latitude, p.height + 4.5e6),
            duration: matchMedia("(prefers-reduced-motion: reduce)").matches ? 0 : 0.65,
        });
    }

    update(state: SceneState) {
        const old = this.state;
        this.state = state;
        const { scene, clock } = this.widget;
        const t = state.snap.cursor_us;
        clock.currentTime = JulianDate.addSeconds(this.epoch, t / 1e6, new JulianDate());
        if (scene.skyBox) scene.skyBox.show = state.layers.stars;
        if (this.surface) {
            this.surface.uniforms.lights = Number(state.layers.lights);
            this.surface.uniforms.clouds = Number(state.layers.clouds);
        }
        if (
            state.tracked &&
            state.selected &&
            (!old?.tracked || old.snap.cursor_us !== t || state.selected !== old.selected)
        ) {
            this.homeView = false;
            scene.camera.cancelFlight();
            scene.camera.lookAt(
                this.target(state.selected),
                new HeadingPitchRange(0, -Math.PI / 2, 4.5e6),
            );
        } else if (old?.tracked && !state.tracked) scene.camera.lookAtTransform(Matrix4.IDENTITY);
        if (state.center && state.center !== old?.center) {
            this.homeView = false;
            const sum = state.center.reduce(
                (v, id) => Cartesian3.add(v, this.target(id), v),
                new Cartesian3(),
            );
            const p = Ellipsoid.WGS84.cartesianToCartographic(sum);
            scene.camera.cancelFlight();
            scene.camera.flyTo({
                destination: Cartesian3.fromRadians(p.longitude, p.latitude, 13e6),
                duration: matchMedia("(prefers-reduced-motion: reduce)").matches ? 0 : 0.6,
            });
        } else if (old?.center && !state.center) this.home();
        const bucket = Math.floor(t / pathBucket);
        const active =
            state.selected || (state.layers.transfers ? state.snap.transfers[0]?.source : undefined);
        const prior =
            old?.selected || (old?.layers.transfers ? old.snap.transfers[0]?.source : undefined);
        this.paths.show = state.layers.paths;
        this.data.m.satellites.forEach((sat, i) => {
            const line = this.paths.get(i);
            line.show = !state.hiddenPaths.has(String(sat.id));
            const primary = String(sat.id) === active;
            if (this.bucket === bucket && primary === (String(sat.id) === prior)) return;
            const half = primary ? trackHalfSpan : 750e6;
            const center = bucket * pathBucket + pathBucket / 2;
            const start = Math.max(0, center - half),
                end = Math.min(this.data.m.horizon_us, center + half);
            const samples: Cartesian3[] = [];
            for (let time = start; time < end; time += 10e6) samples.push(position(this.data, i, time));
            samples.push(position(this.data, i, end));
            line.positions = samples;
            line.material.uniforms.ink = primary ? this.accent : this.normal;
            line.width = primary ? 1.85 : 1.15;
        });
        this.bucket = bucket;
        scene.requestRender();
    }

    private draw() {
        if (!this.state) return;
        const { layers, snap, selected } = this.state;
        const { scene } = this.widget;
        if (this.surface && scene.globe.tilesLoaded && this.surfaceFrames < 2) {
            // Cesium queues decoded images on the first material update and
            // uploads them on the next. A paused scene may otherwise stay white.
            if (++this.surfaceFrames === 1) scene.requestRender();
            else performance.mark("orbit:scene");
        }
        const w = this.host.clientWidth,
            h = this.host.clientHeight;
        const c = this.overlay,
            ratio = Math.min(devicePixelRatio, 2);
        if (c.canvas.width !== Math.round(w * ratio) || c.canvas.height !== Math.round(h * ratio)) {
            c.canvas.width = Math.round(w * ratio);
            c.canvas.height = Math.round(h * ratio);
        }
        c.setTransform(ratio, 0, 0, ratio, 0, 0);
        c.clearRect(0, 0, w, h);
        const points: Point[] = [];
        const add = (id: string, name: string, p: Cartesian3) => {
            if (!visible(scene.camera.positionWC, p)) return;
            const s = SceneTransforms.worldToWindowCoordinates(scene, p, new Cartesian2());
            if (s && s.x >= 0 && s.y >= 0 && s.x <= w && s.y <= h)
                points.push({ x: s.x, y: s.y, id, name });
        };
        const station = this.data.m.station.id;
        if (layers.station) add(station, station, this.ground);
        for (const [i, sat] of this.data.m.satellites.entries()) {
            add(String(sat.id), sat.name, position(this.data, i, snap.cursor_us));
        }
        this.points = points;
        const link = (from: string, to: string, kind: string) => {
            const a = points.find((p) => p.id === from),
                b = points.find((p) => p.id === to);
            if (!a || !b) return;
            const flow = kind !== "contact" && kind !== "blocked";
            c.save();
            c.strokeStyle = flow ? (kind === "downlink" ? "#ffca73" : cyan) : "rgba(231,237,241,.8)";
            if (kind === "blocked") c.strokeStyle = "#ed9275";
            c.lineWidth = flow ? 2 : 1;
            c.lineJoin = "round";
            if (!flow) c.setLineDash([4, 4]);
            c.beginPath();
            c.moveTo(a.x, a.y);
            c.lineTo(b.x, b.y);
            if (flow) {
                c.save();
                c.strokeStyle = "rgba(5,12,18,.48)";
                c.lineWidth = 3.5;
                c.stroke();
                c.restore();
            }
            c.stroke();
            if (flow && Math.hypot(a.x - b.x, a.y - b.y) > 24) {
                c.translate((a.x + b.x) / 2, (a.y + b.y) / 2);
                c.rotate(Math.atan2(b.y - a.y, b.x - a.x));
                c.beginPath();
                c.moveTo(-5, -4);
                c.lineTo(5, 0);
                c.lineTo(-5, 4);
                c.closePath();
                c.fillStyle = c.strokeStyle;
                c.strokeStyle = "rgba(5,12,18,.52)";
                c.lineWidth = 1;
                c.stroke();
                c.fill();
            }
            c.restore();
        };
        const faults = snap.active_faults?.map((i) => this.state!.faults[i - 1]) ?? [];
        if (layers.contacts || faults.length)
            for (const x of snap.contacts) {
                const changed =
                    x.disrupted ||
                    faults.some(
                        (f) =>
                            f.kind === "bandwidth" &&
                            [f.from, f.to].includes(x.first) &&
                            [f.from, f.to].includes(x.second),
                    );
                if (changed || layers.contacts) link(x.first, x.second, changed ? "blocked" : "contact");
            }
        if (layers.transfers) for (const x of snap.transfers) link(x.source, x.destination, x.type);
        const source = layers.transfers ? snap.transfers[0]?.source : undefined;
        const priority = (p: Point) =>
            p.id === selected
                ? 4
                : p.id === this.hover
                  ? 3
                  : p.id === station || p.id === source
                    ? 2
                    : 1;
        points.sort((a, b) => priority(b) - priority(a));
        const used: Rect[] = [
            [w - 158, 0, w, 48],
            [w - 151, h - 23, w, h],
            [0, h - 23, 68, h],
            ...points.map(({ x, y }): Rect => [x - 10, y - 10, x + 10, y + 10]),
        ];
        c.lineJoin = "round";
        const distant = scene.camera.positionCartographic.height > 42e6;
        const budget = w < 560 ? 4 : distant ? 5 : 8;
        c.textBaseline = "middle";
        let count = 0;
        for (const { x, y, id, name } of points) {
            const site = id === station,
                hot =
                    id === this.state.replacement ||
                    id === selected ||
                    id === this.hover ||
                    this.state?.center?.includes(id);
            const active = hot || (!selected && id === source);
            const down = faults.some(
                (f) => f.from === id && (f.kind === "satellite" || f.kind === "cpu"),
            );
            const color = down ? "#ff976f" : this.state?.center?.includes(id) || active ? cyan : white;
            c.lineWidth = 1.4;
            c.strokeStyle = "#05090e";
            c.fillStyle = color;
            c.beginPath();
            c.arc(x, y, site ? 2 : active ? 4.5 : 3.4, 0, Math.PI * 2);
            c.fill();
            c.stroke();
            c.strokeStyle = color;
            if (site || hot) {
                c.beginPath();
                c.arc(x, y, site ? 5.5 : 8, 0, Math.PI * 2);
                c.stroke();
                if (site) {
                    c.beginPath();
                    c.moveTo(x - 11, y);
                    c.lineTo(x + 11, y);
                    c.moveTo(x, y - 11);
                    c.lineTo(x, y + 11);
                    c.stroke();
                }
            }
            if (!hot && !site && (!layers.labels || (count >= budget && !active))) continue;
            c.font = (site || active ? "500 12px" : "400 11px") + ' "IBM Plex Mono", monospace';
            const width = Math.ceil(c.measureText(name).width) + 8;
            // Place labels toward open space first and try both sides before hiding one.
            const side = x < w * 0.46 ? -1 : 1;
            for (const [dx, dy] of [
                [side, -1],
                [-side, -1],
                [side, 1],
                [-side, 1],
                [side, -2],
                [-side, 2],
                [side, 2],
                [-side, -2],
            ]) {
                const left = Math.round(x + dx * 21 - (dx < 0 ? width : 0)),
                    top = Math.round(y + dy * 24 - 9);
                if (left < 4 || left + width > w - 4 || top < 3 || top + 18 > h - 5) continue;
                if (used.some(([l, t, r, b]) => left < r && left + width > l && top < b && top + 18 > t))
                    continue;
                used.push([left - 5, top - 4, left + width + 5, top + 22]);
                count++;
                const near = dx > 0 ? left : left + width;
                const baseline = top + 17.5;
                c.lineWidth = 0.85;
                c.strokeStyle = down ? color : active ? cyan : "rgba(229,239,248,.77)";
                c.beginPath();
                c.moveTo(x + dx * (hot ? 7 : 4), y + Math.sign(dy) * (hot ? 7 : 4));
                c.lineTo(near, baseline);
                c.lineTo(near + dx * width, baseline);
                c.stroke();
                c.strokeStyle = "rgba(3,8,15,.78)";
                c.lineWidth = 2.7;
                c.strokeText(name, left + 4, top + 9);
                c.fillStyle = color;
                c.fillText(name, left + 4, top + 9);
                break;
            }
        }
    }
    destroy() {
        this.abort.abort();
        this.observer?.disconnect();
        this.removeDraw();
        this.widget.destroy();
        if (this.surface && !this.surface.isDestroyed()) this.surface.destroy();
    }
}
