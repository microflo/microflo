/**
 * MicroFlo 2.0 — .fbp → FBP JSON bootstrap (dev-time tool).
 *
 * The MicroFlo-native .fbp parser (graphs/fbpparse.fbp) is itself written
 * in .fbp, so it needs its FBP JSON compiled once with the reference
 * @noflo/fbp parser (EUPL-1.2, sibling noflo checkout) until it can parse
 * itself. This script produces graphs/*.fbp.json from graphs/*.fbp.
 *
 * Usage: node tools/fbp2json.mjs <graphs/*.fbp> [more.fbp ...]
 */

import { readFileSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";

const require_ = createRequire(new URL(".", import.meta.url).pathname + "x.js");
let parse;
try {
    ({ parse } = require_("/data/data/com.termux/files/home/projects/noflo/packages/fbp/src/parse.js"));
} catch {
    console.error("reference @noflo/fbp parser not found; expected the noflo checkout at ../noflo");
    process.exit(1);
}

for (const file of process.argv.slice(2)) {
    const source = readFileSync(file, "utf8");
    const graph = parse(source);
    const out = file.replace(/\.fbp$/, ".fbp.json");
    writeFileSync(out, JSON.stringify(graph, null, " ") + "\n");
    console.log(`${file} -> ${out}`);
}
