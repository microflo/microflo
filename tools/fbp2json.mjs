/**
 * .fbp to FBP JSON bootstrap for MicroFlo 2.0 (dev-time tool).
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
import { fileURLToPath } from "node:url";
import path from "node:path";

const require_ = createRequire(import.meta.url);
let parse;
try {
    const nofloFbp = path.join(fileURLToPath(new URL(".", import.meta.url)), "../../noflo/packages/fbp/src/parse.js");
    ({ parse } = require_(nofloFbp));
} catch {
    console.error("reference @noflo/fbp parser not found; expected the noflo checkout at ../noflo");
    process.exit(1);
}

for (const file of process.argv.slice(2)) {
    const source = readFileSync(file, "utf8");
    const graph = parse(source);
    // Dedupe identical connections: a duplicated edge delivers every packet
    // twice, which breaks the pacing-sensitive kick chains. First wins.
    const seen = new Set();
    const dupes = [];
    graph.connections = graph.connections.filter((c) => {
        let key;
        if (c.src && c.tgt) {
            key = `e ${c.src.process}.${c.src.port} -> ${c.tgt.process}.${c.tgt.port}`;
        } else {
            key = `i ${c.tgt.process}.${c.tgt.port} ${JSON.stringify(c.data)}`;
        }
        if (seen.has(key)) {
            dupes.push(key);
            return false;
        }
        seen.add(key);
        return true;
    });
    if (dupes.length) {
        console.warn(`${file}: removed ${dupes.length} duplicate connection(s):`);
        for (const d of dupes) {
            console.warn(`  ${d}`);
        }
    }
    const out = file.replace(/\.fbp$/, ".fbp.json");
    writeFileSync(out, JSON.stringify(graph, null, " ") + "\n");
    console.error(`${file} -> ${out}`);
}
