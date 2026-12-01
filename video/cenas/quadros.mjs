// Tira alguns quadros soltos para conferir: node quadros.mjs <pasta> t1 t2 ... [--marcacoes]
import { createRequire } from "node:module";
const require = createRequire(import.meta.url);
const { chromium } = require("playwright");
import { join, dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
const aqui = dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
const pasta = resolve(args[0]);
const marcacoes = args.includes("--marcacoes");
const tempos = args.slice(1).filter(a => !a.startsWith("--")).map(Number);
const b = await chromium.launch();
const p = await b.newPage({ viewport: { width: 1920, height: 1080 } });
const erros = [];
p.on("console", m => { if (m.type() === "error") erros.push(m.text()); });
p.on("pageerror", e => erros.push(String(e)));
await p.goto("file://" + join(aqui, "index.html") + (marcacoes ? "?marcacoes=1" : ""));
await p.evaluate(() => window.pronto);
for (const t of tempos) {
  await p.evaluate(t => window.render(t), t);
  await p.screenshot({ path: join(pasta, `q-${t.toFixed(2)}.png`) });
}
await b.close();
if (erros.length) console.log("ERROS:", erros.join("\n"));
console.log("ok", tempos.length);
