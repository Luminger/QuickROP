import {cp, mkdir, rm, writeFile} from "node:fs/promises";
import path from "node:path";
import {fileURLToPath} from "node:url";
import esbuild from "esbuild";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const buildRomfs = path.join(ROOT, "build/romfs");
const output = process.argv[2]
    ? path.resolve(process.argv[2])
    : path.join(buildRomfs, "quickjs/bundle.js");
const result = await esbuild.build({
    entryPoints: [path.join(ROOT, "quickjs/index.ts")],
    bundle: true,
    platform: "neutral",
    target: "es2020",
    format: "iife",
    globalName: "__BEDROP_GUEST",
    minify: true,
    logLevel: "silent",
    write: false
});
const source = result.outputFiles[0].text;

if (!source.startsWith('"use strict";var __BEDROP_GUEST=')) {
    throw new Error("QuickJS script prefix changed; review esbuild output and the pinned checksum.");
}

if (!process.argv[2]) {
    await rm(buildRomfs, {recursive: true, force: true});
    await cp(path.join(ROOT, "romfs"), buildRomfs, {recursive: true});
}
await mkdir(path.dirname(output), {recursive: true});
await writeFile(output, source, "utf8");
