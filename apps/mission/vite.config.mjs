import { readFileSync } from "node:fs";
import { defineConfig } from "vite";

export default defineConfig(({ mode }) => {
    const release = mode === "public-demo";
    const publicDir = release ? "../../build/mission-public" : "public";
    const { key } = JSON.parse(readFileSync(publicDir + "/bundles/version.json"));
    return {
        base: "./",
        publicDir,
        define: { __BUNDLE__: JSON.stringify(key) },
        build: {
            ...(release ? { outDir: "../../build/mission-dist", emptyOutDir: true } : {}),
            license: { fileName: "third-party-licenses.md" },
            target: "es2023",
            chunkSizeWarningLimit: 5100,
        },
    };
});
