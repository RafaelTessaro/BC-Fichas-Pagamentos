// Renderiza a prévia quadro a quadro (Chromium headless) e junta com o som.
// Uso: node renderizar.mjs <saida.mp4> [--marcacoes] [--de 0] [--ate 75] [--partes 3] [--audio ../audio/mix.wav]
import { createRequire } from "node:module";
const require = createRequire(import.meta.url);
const { chromium } = require("playwright");
import { spawn } from "node:child_process";
import { mkdtempSync, writeFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const aqui = dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
const opcao = (nome, padrao) => { const i = args.indexOf(nome); return i >= 0 ? args[i + 1] : padrao; };
const saida = resolve(args[0]);
const marcacoes = args.includes("--marcacoes");
const FPS = 30;
const de = parseFloat(opcao("--de", "0")), ate = parseFloat(opcao("--ate", "75"));
const partes = parseInt(opcao("--partes", "3"));
const audio = opcao("--audio", join(aqui, "..", "audio", "mix.wav"));
const pasta = mkdtempSync(join(tmpdir(), "bcfichas-video-"));
const primeiro = Math.round(de * FPS), ultimo = Math.round(ate * FPS);   // [primeiro, ultimo)

function ffmpeg(argumentos) {
  const p = spawn("ffmpeg", ["-hide_banner", "-loglevel", "error", "-y", ...argumentos], { stdio: ["pipe", "inherit", "inherit"] });
  const fim = new Promise((ok, erro) => p.on("close", c => (c === 0 ? ok() : erro(new Error("ffmpeg " + c)))));
  return { p, fim };
}

const navegador = await chromium.launch();
const url = "file://" + join(aqui, "index.html") + (marcacoes ? "?marcacoes=1" : "");
const total = ultimo - primeiro;
const tamanho = Math.ceil(total / partes);
const inicio = Date.now();
let feitos = 0;
await Promise.all(Array.from({ length: partes }, async (_, n) => {
  const a = primeiro + n * tamanho, b = Math.min(ultimo, a + tamanho);
  if (a >= b) return;
  const pagina = await navegador.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
  await pagina.goto(url);
  await pagina.evaluate(() => window.pronto);
  const { p, fim } = ffmpeg(["-f", "image2pipe", "-framerate", String(FPS), "-c:v", "png", "-i", "-",
    // cores em BT.709 (o padrão do vídeo HD): sem isso o ffmpeg converte em BT.601 e o verde da marca muda de tom
    "-vf", "scale=out_color_matrix=bt709:out_range=tv", "-c:v", "libx264", "-preset", "veryfast", "-crf", "10",
    "-pix_fmt", "yuv444p", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv",
    join(pasta, `parte-${n}.mp4`)]);
  for (let f = a; f < b; f++) {
    await pagina.evaluate(t => window.render(t), f / FPS);
    const png = await pagina.screenshot({ type: "png" });
    if (!p.stdin.write(png)) await new Promise(ok => p.stdin.once("drain", ok));
    feitos++;
    if (feitos % 150 === 0) {
      const s = (Date.now() - inicio) / 1000;
      console.log(`${feitos}/${total} quadros (${(feitos / s).toFixed(1)} q/s)`);
    }
  }
  p.stdin.end();
  await fim;
  await pagina.close();
}));
await navegador.close();

const lista = join(pasta, "lista.txt");
writeFileSync(lista, Array.from({ length: partes }, (_, n) => `file '${join(pasta, `parte-${n}.mp4`)}'`).join("\n"));
const temAudio = de === 0 && ate >= 75;
const { fim } = ffmpeg(["-f", "concat", "-safe", "0", "-i", lista, ...(temAudio ? ["-i", audio] : []),
  "-c:v", "libx264", "-preset", "slow", "-crf", "18", "-profile:v", "high", "-pix_fmt", "yuv420p", "-r", String(FPS),
  "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv",
  "-movflags", "+faststart",
  // som AAC sem a substituição de ruído ("-aac_pns 0"): com ela, numa das músicas feitas para o filme (o
  // samba-funk), o pico do som comprimido passou de -1 dBTP, o limite do arquivo final; nas outras quase não muda
  ...(temAudio ? ["-c:a", "aac", "-b:a", "192k", "-aac_pns", "0", "-ar", "48000", "-shortest"] : []),
  "-metadata", "title=BC Fichas - prévia 75 s", saida]);
await fim;
rmSync(pasta, { recursive: true, force: true });
console.log("pronto:", saida, `(${((Date.now() - inicio) / 1000).toFixed(0)} s)`);
