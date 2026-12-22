import { readFileSync } from "node:fs";
import { defineConfig } from "vite";

const { key } = JSON.parse(readFileSync("public/bundles/version.json"));
export default defineConfig({
    base: "./",
    define: { __BUNDLE__: JSON.stringify(key) },
    build: {
        license: { fileName: "third-party-licenses.md" },
        target: "es2023",
        chunkSizeWarningLimit: 5100,
    },
});
