"use strict";
// Prévia de 75 s do BC Fichas. Cada quadro é desenhado por render(t) (t em segundos), sem animação do navegador:
// o mesmo t sempre dá o mesmo quadro. Os tempos vêm de linha.js (gerado por linha.py).
const L = window.LINHA, M = L.momentos, G = L.geometria;
const AREA = 900;                    // a faixa de baixo (900-1080) é das legendas
const K0 = 1.06;                     // escala da tela do caixa no plano aberto
const TROCA = .1;                    // a tela responde 0,1 s depois do toque (e o anel do toque some aí)
const BORDA = 5, BORDA_FINA = 3;     // traço da moldura verde (.destaque e .destaque.fino no index.html)
const parametros = new URLSearchParams(location.search);
const MARCACOES = parametros.get("marcacoes") === "1";

// ---------------------------------------------------------------- utilidades
const clamp = (x, a = 0, b = 1) => Math.min(b, Math.max(a, x));
const lerp = (a, b, k) => a + (b - a) * k;
const seg = (t, a, b) => clamp((t - a) / (b - a));
const suave = k => k * k * (3 - 2 * k);
const inOut = k => (k < .5 ? 4 * k * k * k : 1 - Math.pow(-2 * k + 2, 3) / 2);
const sai = k => 1 - Math.pow(1 - k, 3);
const mola = k => { const c = 1.25; return 1 + (c + 1) * Math.pow(k - 1, 3) + c * Math.pow(k - 1, 2); };
function janela(t, a, b, entra = .25, saida = .25) {
  if (t < a || t > b) return 0;
  return Math.min(entra > 0 ? clamp((t - a) / entra) : 1, saida > 0 ? clamp((b - t) / saida) : 1);
}
const carregando = [];
function el(tag, cls, pai, estilo) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (estilo) Object.assign(e.style, estilo);
  if (pai) pai.appendChild(e);
  return e;
}
function img(src, pai, cls, estilo) {
  const i = el("img", cls, pai, estilo);
  i.src = src;
  carregando.push(i.decode().catch(() => console.error("não carregou", src)));
  return i;
}
const meio = r => [r[0] + r[2] / 2, r[1] + r[3] / 2];
function mostrar(e, visivel) { e.style.display = visivel ? "" : "none"; }

// Câmera que anda entre posições: [[t, x, y, zoom], ...] com transição suave entre os pontos
function trilho(t, pontos) {
  if (t <= pontos[0][0]) return pontos[0].slice(1);
  for (let i = 1; i < pontos.length; i++) {
    const [t1] = pontos[i];
    if (t <= t1) {
      const [t0] = pontos[i - 1];
      const k = inOut(seg(t, t0, t1));
      return [1, 2, 3].map(j => lerp(pontos[i - 1][j], pontos[i][j], k));
    }
  }
  return pontos[pontos.length - 1].slice(1);
}

// Homografia: leva o retângulo (0,0)-(w,h) para o quadrilátero q (cima-esq, cima-dir, baixo-dir, baixo-esq)
function homografia(q) {
  const [[x0, y0], [x1, y1], [x2, y2], [x3, y3]] = q;
  const dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3;
  const dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
  let g = 0, hh = 0;
  if (dx3 !== 0 || dy3 !== 0) {
    const den = dx1 * dy2 - dx2 * dy1;
    g = (dx3 * dy2 - dx2 * dy3) / den;
    hh = (dx1 * dy3 - dx3 * dy1) / den;
  }
  return { a: x1 - x0 + g * x1, b: x3 - x0 + hh * x3, d: y1 - y0 + g * y1, e: y3 - y0 + hh * y3, g, hh, x0, y0 };
}
function matriz3d(w, h, q) {
  const { a, b, d, e, g, hh, x0, y0 } = homografia(q);
  return `matrix3d(${a / w},${d / w},0,${g / w},${b / h},${e / h},0,${hh / h},0,0,1,0,${x0},${y0},0,1)`;
}
// O ponto (u, v) do retângulo w x h, levado pela mesma homografia (onde ele cai no quadrilátero)
function projetar(w, h, q, u, v) {
  const { a, b, d, e, g, hh, x0, y0 } = homografia(q);
  const s = u / w, r = v / h, den = g * s + hh * r + 1;
  return [(a * s + b * r + x0) / den, (d * s + e * r + y0) / den];
}

const palco = document.getElementById("palco");
const fundo = el("div", "camada", palco);
const cenas = [];
function cena(de, ate, montar, desenhar, entra = 0, saida = 0) {
  const raiz = el("div", "camada", palco);
  const c = { de, ate, raiz, entra, saida };
  c.dados = montar(raiz);
  c.desenhar = desenhar;
  cenas.push(c);
  return c;
}

// ---------------------------------------------------------------- ícones (traço simples)
const ICONE = {
  turma: `<svg viewBox="0 0 40 40" fill="none" stroke="#3ddc77" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round"><circle cx="14" cy="13" r="5"/><circle cx="28" cy="15" r="4"/><path d="M5 31c1-6 5-9 9-9s8 3 9 9"/><path d="M23 29c1-4 3-6 6-6s5 2 6 6"/></svg>`,
  offline: `<svg viewBox="0 0 40 40" fill="none" stroke="#3ddc77" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round"><rect x="9" y="5" width="22" height="9" rx="1.5"/><rect x="5" y="14" width="30" height="13" rx="3"/><rect x="11" y="23" width="18" height="12" rx="1.5"/><path d="M15 28h10M15 32h6"/></svg>`,
  bobina: `<svg viewBox="0 0 40 40" fill="none" stroke="#3ddc77" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round"><ellipse cx="14" cy="20" rx="7" ry="12"/><ellipse cx="14" cy="20" rx="2.5" ry="4.5"/><path d="M14 8h17c3.5 0 6 5.4 6 12s-2.5 12-6 12H14"/></svg>`,
  wifi: `<svg viewBox="0 0 40 40" fill="none" stroke="#3ddc77" stroke-width="3.4" stroke-linecap="round"><path d="M5 15a22 22 0 0 1 30 0"/><path d="M10 21a15 15 0 0 1 20 0"/><path d="M15 27a8 8 0 0 1 10 0"/><circle cx="20" cy="32" r="2" fill="#3ddc77"/></svg>`,
  zap: `<svg viewBox="0 0 24 24"><path fill="currentColor" d="M17.472 14.382c-.297-.149-1.758-.867-2.03-.967-.273-.099-.471-.148-.67.15-.197.297-.767.966-.94 1.164-.173.199-.347.223-.644.075-.297-.15-1.255-.463-2.39-1.475-.883-.788-1.48-1.761-1.653-2.059-.173-.297-.018-.458.13-.606.134-.133.298-.347.446-.52.149-.174.198-.298.298-.497.099-.198.05-.371-.025-.52-.075-.149-.669-1.612-.916-2.207-.242-.579-.487-.5-.669-.51-.173-.008-.371-.01-.57-.01-.198 0-.52.074-.792.372-.272.297-1.04 1.016-1.04 2.479 0 1.462 1.065 2.875 1.213 3.074.149.198 2.096 3.2 5.077 4.487.709.306 1.262.489 1.694.625.712.227 1.36.195 1.871.118.571-.085 1.758-.719 2.006-1.413.248-.694.248-1.289.173-1.413-.074-.124-.272-.198-.57-.347m-5.421 7.403h-.004a9.87 9.87 0 0 1-5.031-1.378l-.361-.214-3.741.982.998-3.648-.235-.374a9.86 9.86 0 0 1-1.51-5.26c.001-5.45 4.436-9.884 9.888-9.884 2.64 0 5.122 1.03 6.988 2.898a9.825 9.825 0 0 1 2.893 6.994c-.003 5.45-4.437 9.884-9.885 9.884m8.413-18.297A11.815 11.815 0 0 0 12.05 0C5.495 0 .16 5.335.157 11.892c0 2.096.547 4.142 1.588 5.945L.057 24l6.305-1.654a11.882 11.882 0 0 0 5.683 1.448h.005c6.554 0 11.89-5.335 11.893-11.893a11.821 11.821 0 0 0-3.48-8.413Z"/></svg>`,
  girar: `<svg viewBox="0 0 24 24" width="100%" height="100%" style="display:block"><path fill="#fff" d="M17.65 6.35A7.96 7.96 0 0 0 12 4a8 8 0 1 0 7.73 10h-2.08A6 6 0 1 1 12 6c1.66 0 3.14.69 4.22 1.78L13 11h7V4z"/></svg>`,
};

function rotulo(pai, icone, texto, x, y) {
  const r = el("div", "rotulo", pai, { left: x + "px", top: y + "px" });
  r.innerHTML = ICONE[icone] + `<span>${texto}</span>`;
  return r;
}
// lado: 1 = o rótulo entra pela esquerda (preso à esquerda); -1 = entra pela direita (preso à direita)
function desenharRotulo(r, t, de, ate, lado = 1) {
  const a = janela(t, de, ate, .35, .3);
  mostrar(r, a > 0);
  if (a <= 0) return;
  const k = sai(seg(t, de, de + .45));
  r.style.opacity = a;
  r.style.transformOrigin = lado > 0 ? "0 50%" : "100% 50%";
  r.style.transform = `translateX(${(1 - k) * -24 * lado}px) scale(${.96 + .04 * k})`;
}

// ---------------------------------------------------------------- tela do caixa
const TELAS = ["01-abertura", "02-abertura-digito-1", "02-abertura-digito-2", "02-abertura-digito-3",
  "02-abertura-digito-4", "03-venda-caixa-aberto", "04-venda-vazia", "05-venda-pastel", "06-venda-aba-bebidas",
  "07-venda-pastel-e-refrigerante", "08-pagamento-formas", "09-pagamento-dinheiro", "10-pagamento-recebido-20",
  "11-pagamento-imprimindo", "12-pagamento-concluido", "13-venda-ultimo-troco", "14-venda-antes-da-sangria",
  "15-sangria", "16-sangria-10", "17-sangria-feita", "17b-venda-fim-da-festa", "18-fechamento",
  "18-fechamento-digito-1", "18-fechamento-digito-2", "18-fechamento-digito-3", "19-fechamento-contado",
  "21-caixa-fechado"];

// Qual tela o caixa mostra em cada momento da história
function telaEm(t) {
  const d = M.digitos, df = M.digitos_fechamento, r = TROCA;
  const passos = [
    [0, "04-venda-vazia"], [M.teaser_toque_pastel + r, "05-venda-pastel"],
    [M.cena2, "01-abertura"], [d[0] + r, "02-abertura-digito-1"], [d[1] + r, "02-abertura-digito-2"],
    [d[2] + r, "02-abertura-digito-3"], [d[3] + r, "02-abertura-digito-4"], [M.toque_abrir + r, "03-venda-caixa-aberto"],
    [M.cena2_fim, "04-venda-vazia"], [M.toque_pastel + r, "05-venda-pastel"], [M.toque_bebidas + r, "06-venda-aba-bebidas"],
    [M.toque_refri + r, "07-venda-pastel-e-refrigerante"], [M.toque_pagamento + r, "08-pagamento-formas"],
    [M.toque_dinheiro + r, "09-pagamento-dinheiro"], [M.toque_nota20 + r, "10-pagamento-recebido-20"],
    [M.toque_confirmar + r, "11-pagamento-imprimindo"], [L.impressoes[3].inicio + L.impressoes[3].dur + .15, "12-pagamento-concluido"],
    [M.cena5, "14-venda-antes-da-sangria"], [M.toque_sangria + r, "15-sangria"], [M.toque_nota10 + r, "16-sangria-10"],
    [M.toque_registrar + r, "17-sangria-feita"], [M.cena7, "17b-venda-fim-da-festa"], [M.toque_fechar + r, "18-fechamento"],
    [df[0] + r, "18-fechamento-digito-1"], [df[1] + r, "18-fechamento-digito-2"], [df[2] + r, "18-fechamento-digito-3"],
    [df[3] + r, "19-fechamento-contado"], [M.toque_fechar_imprimir + r, "21-caixa-fechado"],
  ];
  let atual = passos[0][1];
  for (const [quando, nome] of passos) if (t >= quando) atual = nome;
  return atual;
}

class Tela {
  constructor(pai) {
    this.raiz = el("div", "camada", pai);
    this.caixa = el("div", "tela", this.raiz);
    this.imgs = {};
    for (const n of TELAS) this.imgs[n] = img(`../material/telas/${n}.png`, this.caixa, null, { visibility: "hidden" });
    this.marcas = el("div", "camada", this.raiz);
    this.atual = null;
    this.k = K0; this.tx = 0; this.ty = 0;
  }
  mostrar(nome) {
    if (nome === this.atual) return;
    if (this.atual) this.imgs[this.atual].style.visibility = "hidden";
    this.imgs[nome].style.visibility = "visible";
    this.atual = nome;
  }
  camera(cx, cy, z) {
    this.k = K0 * z;
    // não deixa aparecer fundo dentro do quadro quando a tela cabe sobrando (centraliza) ou passa do quadro (limita)
    const vw = 1920 / this.k, vh = AREA / this.k;
    cx = vw >= 1280 ? 640 : clamp(cx, vw / 2, 1280 - vw / 2);
    cy = vh >= 800 ? 400 : clamp(cy, vh / 2, 800 - vh / 2);
    this.tx = 960 - cx * this.k;
    this.ty = AREA / 2 - cy * this.k;
    this.caixa.style.transform = `translate(${this.tx}px,${this.ty}px) scale(${this.k})`;
  }
  ponto(x, y) { return [this.tx + x * this.k, this.ty + y * this.k]; }
}

// Toques (anel verde que abre) e destaques (moldura verde) desenhados por cima, em coordenadas do palco
class Marcas {
  constructor(pai, n = 6) {
    this.pai = pai;
    this.toques = Array.from({ length: n }, () => {
      const e = el("div", "toque", pai);
      return { e, anel: el("div", "anel", e), dedo: el("div", "dedo", e) };
    });
    this.molduras = Array.from({ length: 4 }, () => el("div", "destaque", pai));
  }
  limpar() { this.usados = 0; this.molduras_usadas = 0; }
  // troca: o toque muda a tela (abre outra, muda o layout). Aí o anel e o dedo somem quando a tela muda, para
  // não parecer um toque em outro botão da tela nova.
  toque(t, quando, [x, y], escala = 1, troca = false) {
    const dt = t - quando;
    if (dt < -.16 || dt >= (troca ? TROCA : .55)) return;
    const o = this.toques[this.usados++];
    if (!o) return;
    mostrar(o.e, true);
    o.e.style.left = x + "px"; o.e.style.top = y + "px";
    const some = troca ? 1 - seg(dt, TROCA - .05, TROCA) : 1;
    const k = clamp(dt / .5);
    const r = (22 + 46 * sai(k)) * escala;
    Object.assign(o.anel.style, { left: -r + "px", top: -r + "px", width: 2 * r + "px", height: 2 * r + "px",
      opacity: dt < 0 ? 0 : (1 - k) * .95 * some });
    const rd = 26 * escala * (dt < 0 ? .85 + .15 * seg(dt, -.16, 0) : 1);
    Object.assign(o.dedo.style, { left: -rd + "px", top: -rd + "px", width: 2 * rd + "px", height: 2 * rd + "px",
      opacity: janela(dt, -.16, .22, .1, .14) * some });
  }
  // folga: distância do alvo até o lado de dentro do traço, igual nos quatro lados. fino: traço de 3 px sem o anel
  // escuro (onde o vizinho fica perto demais para a moldura normal)
  moldura(t, de, ate, [x, y, w, h], folga = 12, fino = false) {
    const a = janela(t, de, ate, .25, .25);
    if (a <= 0) return;
    const o = this.molduras[this.molduras_usadas++];
    if (!o) return;
    mostrar(o, true);
    o.classList.toggle("fino", fino);
    const traco = fino ? BORDA_FINA : BORDA;
    const k = .96 + .04 * sai(seg(t, de, de + .3));
    const cx = x + w / 2, cy = y + h / 2;
    const W = (w + 2 * folga) * k, H = (h + 2 * folga) * k;
    // (o traço do .destaque fica por fora da largura e da altura: desconta para a moldura ficar centrada)
    Object.assign(o.style, { left: cx - W / 2 - traco + "px", top: cy - H / 2 - traco + "px", width: W + "px",
      height: H + "px", opacity: a });
  }
  terminar() {
    for (let i = this.usados; i < this.toques.length; i++) mostrar(this.toques[i].e, false);
    for (let i = this.molduras_usadas; i < this.molduras.length; i++) mostrar(this.molduras[i], false);
  }
}

// Retângulo de tela do caixa -> retângulo no palco
function retangulo(tela, [x, y, w, h]) {
  const [a, b] = tela.ponto(x, y);
  return [a, b, w * tela.k, h * tela.k];
}
function centroNoPalco(tela, r) { return tela.ponto(...meio(r)); }

// ---------------------------------------------------------------- máquina (fotos do site)
const FOTOS = {
  cima: { src: "../arte/maquina-cima.png", w: 1172, h: 1080,
    tela: [[613, 258], [1016, 246], [987, 472], [616, 483]], fenda: { x: 152, y: 387, w: 186 } },
  frente: { src: "../arte/maquina-frente.png", w: 1200, h: 1050,
    tela: [[539, 259], [872, 398], [719, 681], [438, 480]] },
};

class Maquina {
  constructor(pai, qual, telas) {
    this.f = FOTOS[qual];
    this.raiz = el("div", "camada", pai);
    this.grupo = el("div", "foto", this.raiz, { width: this.f.w + "px", height: this.f.h + "px" });
    img(this.f.src, this.grupo, "base", { width: this.f.w + "px", height: this.f.h + "px" });
    this.vidro = el("div", "vidro", this.grupo);
    this.vidro.style.transform = matriz3d(1280, 800, this.f.tela);
    this.imgs = {};
    for (const n of telas) this.imgs[n] = img(`../material/telas/${n}.png`, this.vidro, null, { visibility: "hidden" });
    this.atual = null;
    if (this.f.fenda) {
      const { x, y, w } = this.f.fenda;
      this.fita = el("div", "fita", this.grupo, { left: x - 10 + "px", top: "0px", width: w + 20 + "px", height: y + "px" });
      this.rolo = el("div", "abs", this.fita, { left: "10px", width: w + "px" });
      this.papeis = {};
    }
  }
  mostrar(nome) {
    if (nome === this.atual) return;
    if (this.atual) this.imgs[this.atual].style.visibility = "hidden";
    this.imgs[nome].style.visibility = "visible";
    this.atual = nome;
  }
  // Fichas saindo da impressora: docs = [{doc, inicio, dur}] na ordem em que saem
  imprimir(t, docs) {
    if (!this.fita) return;
    const { y, w } = this.f.fenda;
    const escala = w / 576;
    let total = 0;
    const visiveis = [];
    for (const d of docs) {
      const p = this.papeis[d.doc] || (this.papeis[d.doc] = this.novoPapel(d.doc, w));
      const k = clamp((t - d.inicio) / d.dur);
      const altura = p.h * escala * k;
      visiveis.push([p, altura]);
      total += altura;
    }
    for (const p of Object.values(this.papeis)) mostrar(p.e, false);
    // O papel sobe: o que saiu primeiro fica mais alto
    let topo = y - total;
    for (const [p, altura] of visiveis) {
      if (altura <= 0) continue;
      mostrar(p.e, true);
      p.e.style.top = topo + "px";
      p.e.style.height = altura + "px";
      topo += altura;
    }
  }
  novoPapel(doc, w) {
    const e = el("div", "papel", this.rolo, { left: "0px", width: w + "px", overflow: "hidden" });
    const i = img(`../material/impressoes/${doc}.png`, e, null, { width: w + "px" });
    const h = { "01-comprovante-abertura": 373, "02-ficha-pastel": 608, "03-ficha-refrigerante": 548,
      "04-comprovante-sangria": 311, "05-relatorio-fechamento": 946 }[doc];
    return { e, i, h };
  }
  // Câmera em coordenadas da foto: centro (x, y) e zoom (1 = foto com 1000 px de altura)
  camera(x, y, z) {
    const k = (1000 / this.f.h) * z;
    this.tx = 960 - x * k; this.ty = 490 - y * k; this.k = k;
    this.grupo.style.transform = `translate(${this.tx}px,${this.ty}px) scale(${k})`;
  }
  // Onde o ponto (u, v) da tela do caixa (1280 x 800) aparece no palco, com a câmera atual (para tocar na tela da foto)
  ponto(u, v) {
    const [x, y] = projetar(1280, 800, this.f.tela, u, v);
    return [this.tx + x * this.k, this.ty + y * this.k];
  }
}

// ---------------------------------------------------------------- papel em close (fichas e comprovantes)
function papelGrande(pai, doc, largura) {
  const h = { "01-comprovante-abertura": 373, "02-ficha-pastel": 608, "03-ficha-refrigerante": 548,
    "04-comprovante-sangria": 311, "05-relatorio-fechamento": 946 }[doc];
  const e = el("div", "papel", pai, { width: largura + "px", height: h * largura / 576 + "px" });
  img(`../material/impressoes/${doc}.png`, e);
  return { e, h: h * largura / 576, w: largura };
}

// ---------------------------------------------------------------- legendas, faixa e marcações
const faixa = el("div", "faixa", palco);
const legenda = el("div", "legenda", palco);
const LISTA_MARCACOES = [
  [0, M.cena2, "T1/T2 · Abertura do filme", "pedido no balcão, ficha de pastel, máquina inteira"],
  [M.cena2, M.cena2_fim, "T1 · Operação do caixa", "troco inicial, Abrir caixa, comprovante"],
  [M.cena2_fim, M.maquina_confirmar, "T1 · Operação do caixa", "pedido e pagamento (tela gravada em paralelo)"],
  [M.maquina_confirmar, M.fichas_close, "T1 · Operação do caixa", "Confirmar e imprimir: tela e impressora no mesmo plano até o papel sair"],
  [M.fichas_close, M.cena5, "T2 · Impressão e entrega", "papel em close, corte, destacar e entregar"],
  [M.cena5, M.celular, "T3 · Sangria", "toque, valor, dinheiro saindo e comprovante"],
  [M.celular, M.cena7, "T4 · Painel no celular", "mão no celular + gravação nativa da tela"],
  [M.cena7, M.final, "T3 · Fechamento", "valor contado, Fechar caixa e imprimir, relatório"],
  [M.final, 99, "Plano final", "máquina e as duas fichas (foto ou filmagem)"],
];
const marcacao = el("div", "marcacao", palco);
const relogio = el("div", "relogio", palco);

function desenharLegenda(t) {
  const l = L.legendas.find(x => t >= x.de && t <= x.ate);
  if (!l) { legenda.style.opacity = 0; return; }
  const html = l.linhas.join("<br>");
  if (legenda.innerHTML !== html) legenda.innerHTML = html;
  legenda.classList.toggle("cliente", l.cliente);
  legenda.style.opacity = janela(t, l.de, l.ate, .12, .12);
  legenda.style.top = (l.linhas.length > 1 ? 906 : 940) + "px";
}

// ================================================================ CENAS

// 1a. O pedido no balcão: close no botão do pastel
cena(0, M.teaser_impressao - .1, raiz => {
  const tela = new Tela(raiz);
  const marcas = new Marcas(raiz);
  return { tela, marcas };
}, (t, { tela, marcas }) => {
  tela.mostrar(telaEm(t));
  const [x, y, z] = trilho(t, [[0, 400, 190, 2.35], [M.teaser_impressao, 420, 205, 2.2]]);
  tela.camera(x, y, z);
  marcas.limpar();
  marcas.toque(t, M.teaser_toque_pastel, centroNoPalco(tela, G.venda.pastel), 1.3);
  marcas.terminar();
  tela.raiz.style.opacity = seg(t, 0, .45);
});

// 1b. A ficha de pastel saindo da impressora
cena(M.teaser_impressao - .1, M.teaser_revelar, raiz => new Maquina(raiz, "cima", ["05-venda-pastel"]),
  (t, maq) => {
    maq.mostrar("05-venda-pastel");
    const [x, y, z] = trilho(t, [[M.teaser_impressao - .1, 250, 330, 2.6], [M.teaser_revelar, 250, 300, 2.75]]);
    maq.camera(x, y, z);
    maq.imprimir(t, [L.impressoes[0]]);
  });

// 1c. A máquina inteira e o título
cena(M.teaser_revelar, M.cena2, raiz => {
  const maq = new Maquina(raiz, "frente", ["04-venda-vazia"]);
  const marca = el("div", "marca", raiz, { left: "120px", top: "300px" });
  img("../arte/icone.svg", marca);
  el("div", "nome", marca).textContent = "BC Fichas";
  const sub = el("div", "sub", raiz, { left: "124px", top: "456px", color: "#fff", fontSize: "62px", fontWeight: 600 });
  sub.innerHTML = `<span style="color:var(--verde)">·</span> Locação para eventos`;
  return { maq, marca, sub };
}, (t, { maq, marca, sub }) => {
  maq.mostrar("04-venda-vazia");
  // a máquina já entra à direita e a câmera recua devagar até ela caber inteira no quadro (com margem); o título
  // aparece à esquerda, no fundo preto
  const k = sai(seg(t, M.teaser_revelar, M.cena2 - .05));
  maq.camera(lerp(520, 470, k), lerp(470, 520, k), lerp(1.3, .92, k));
  maq.grupo.style.marginLeft = "330px";
  const a = sai(seg(t, M.titulo, M.titulo + .35));
  marca.style.opacity = a;
  marca.style.transform = `translateY(${(1 - a) * 26}px)`;
  const b = sai(seg(t, M.titulo + .1, M.titulo + .45));
  sub.style.opacity = b;
  sub.style.transform = `translateY(${(1 - b) * 20}px)`;
});

// 2a. Início do turno: a máquina com a tela de abertura
const rotTreino = { r: null };
cena(M.cena2, M.digitos[0] - 2.25, raiz => new Maquina(raiz, "cima", ["01-abertura"]), (t, maq) => {
  maq.mostrar("01-abertura");
  const [x, y, z] = trilho(t, [[M.cena2, 590, 500, 1.0], [M.digitos[0] - 2.25, 790, 370, 1.95]]);
  maq.camera(x, y, z);
});

// 2b. O troco inicial e o Abrir caixa
cena(M.digitos[0] - 2.25, M.toque_abrir + TROCA, raiz => ({ tela: new Tela(raiz), marcas: new Marcas(raiz) }),
  (t, { tela, marcas }) => {
    tela.mostrar(telaEm(t));
    const [x, y, z] = trilho(t, [[M.digitos[0] - 2.25, 640, 400, 1.0], [M.digitos[0] - .4, 760, 360, 1.12],
      [M.toque_abrir - .5, 760, 380, 1.12]]);
    tela.camera(x, y, z);
    marcas.limpar();
    const teclas = ["5", "0", "0", "0"];
    M.digitos.forEach((d, i) => marcas.toque(t, d, centroNoPalco(tela, G.abertura[teclas[i]]), .9));
    marcas.toque(t, M.toque_abrir, centroNoPalco(tela, G.abertura.abrir), 1.1, true);
    marcas.terminar();
  });

// 2c. O comprovante de abertura saindo e o cardápio carregado na tela
cena(M.toque_abrir + TROCA, M.cena2_fim, raiz => new Maquina(raiz, "cima", ["03-venda-caixa-aberto"]), (t, maq) => {
  maq.mostrar("03-venda-caixa-aberto");
  const [x, y, z] = trilho(t, [[M.toque_abrir + TROCA, 560, 380, 1.32], [M.cena2_fim, 575, 372, 1.38]]);
  maq.camera(x, y, z);
  maq.imprimir(t, [L.impressoes[1]]);
});

// Lupa da tela do caixa: recortes da própria captura, ampliados (para ler no celular). Cada recorte pode ter a
// sua escala ([x, y, w, h, escala]); a largura do cartão é a do primeiro recorte.
function lupaDeTela(pai, nome, recortes, escala) {
  const card = el("div", "lupa", pai);
  let y = 0;
  const partes = recortes.map(([rx, ry, rw, rh, e = escala]) => {
    const janelaRecorte = el("div", "abs", card, { left: "0px", top: y + "px", width: rw * e + "px", height: rh * e + "px",
      overflow: "hidden", borderTop: y ? "2px solid #e6e9ee" : "none" });
    img(`../material/telas/${nome}.png`, janelaRecorte, null, { position: "absolute", width: 1280 * e + "px",
      height: 800 * e + "px", left: -rx * e + "px", top: -ry * e + "px" });
    y += rh * e;
    return janelaRecorte;
  });
  const [, , rw0, , e0 = escala] = recortes[0];
  card.style.width = rw0 * e0 + "px";
  card.style.height = y + "px";
  return { card, w: rw0 * e0, h: y };
}

// 3. O pedido: pastel e refrigerante
cena(M.cena2_fim, M.toque_pagamento - .02, raiz => {
  const tela = new Tela(raiz);
  const veu = el("div", "camada", raiz, { background: "rgba(7,10,8,.5)" });
  const marcas = new Marcas(raiz);
  const lupa = lupaDeTela(raiz, "07-venda-pastel-e-refrigerante", [[910, 22, 350, 210], [910, 632, 350, 72]], 2.6);
  return { tela, veu, marcas, lupa };
}, (t, { tela, veu, marcas, lupa }) => {
    tela.mostrar(telaEm(t));
    const [x, y, z] = trilho(t, [[M.cena2_fim, 640, 400, 1.0], [M.zoom_fotos, 640, 400, 1.03],
      [M.zoom_fotos + .9, 520, 400, 1.2], [M.zoom_total - .1, 520, 400, 1.2], [M.zoom_total + .6, 640, 400, 1.0],
      [M.toque_pagamento, 640, 400, 1.0]]);
    tela.camera(x, y, z);
    marcas.limpar();
    marcas.toque(t, M.toque_pastel, centroNoPalco(tela, G.venda.pastel), 1.2);
    marcas.toque(t, M.toque_bebidas, centroNoPalco(tela, G.venda.bebidas), 1.0);
    marcas.toque(t, M.toque_refri, centroNoPalco(tela, G.venda.refrigerante), 1.2);
    marcas.toque(t, M.toque_pagamento, centroNoPalco(tela, G.venda.pagamento), 1.1, true);
    // (justa no texto "TOTAL ... R$ 15,00", em traço fino: o botão PAGAMENTO fica a 13 px do texto)
    marcas.moldura(t, M.zoom_total + .5, M.toque_pagamento - .15, retangulo(tela, [925, 651, 329, 39]), 5, true);
    marcas.terminar();
    const a = janela(t, M.zoom_total + .35, M.toque_pagamento - .1, .35, .2);
    mostrar(lupa.card, a > 0);
    veu.style.opacity = a * .9;
    mostrar(veu, a > 0);
    if (a > 0) {
      const k = sai(seg(t, M.zoom_total + .35, M.zoom_total + .85));
      Object.assign(lupa.card.style, { left: 90 + (1 - k) * -40 + "px", top: 450 - lupa.h / 2 + "px", opacity: a });
    }
  });

// 4a. Pagamento em dinheiro: nota de vinte e o troco (o close termina quando a voz diz "troco")
cena(M.toque_pagamento - .02, M.maquina_confirmar, raiz => ({ tela: new Tela(raiz), marcas: new Marcas(raiz) }),
  (t, { tela, marcas }) => {
    tela.mostrar(telaEm(t));
    const [x, y, z] = trilho(t, [[M.toque_pagamento, 640, 400, 1.0], [M.toque_pagamento + .45, 640, 400, 1.18],
      [M.toque_dinheiro + .25, 640, 400, 1.18], [M.toque_dinheiro + .85, 560, 440, 1.6]]);
    tela.camera(x, y, z);
    marcas.limpar();
    marcas.toque(t, M.toque_pagamento, centroNoPalco(tela, G.venda.pagamento), 1.1, true);
    marcas.toque(t, M.toque_dinheiro, centroNoPalco(tela, G.pagamento.dinheiro), 1.1, true);
    marcas.toque(t, M.toque_nota20, centroNoPalco(tela, G.pagamento["nota-20"]), 1.0);
    const tr = G.pagamento.troco, vt = G.pagamento["valor-troco"];
    // (a caixa verde do troco, com folga pequena: os botões de nota ficam logo acima e o Confirmar logo abaixo)
    marcas.moldura(t, M.destaque_troco, M.maquina_confirmar,
      retangulo(tela, [tr[0] - 16, Math.min(tr[1], vt[1]) - 10, vt[0] + vt[2] - tr[0] + 32, Math.max(tr[3], vt[3]) + 20]), 6);
    marcas.terminar();
  });

// 4b. O toque em "Confirmar e imprimir fichas" e as duas fichas saindo, com a tela e a impressora no mesmo plano
// (sem corte entre o toque e o papel: o tempo real entre a confirmação e a impressão)
const docsFichas = [L.impressoes[2], L.impressoes[3]];
cena(M.maquina_confirmar, M.fichas_close, raiz => ({
  maq: new Maquina(raiz, "cima", ["10-pagamento-recebido-20", "11-pagamento-imprimindo", "12-pagamento-concluido"]),
  marcas: new Marcas(raiz),
}), (t, { maq, marcas }) => {
  maq.mostrar(telaEm(t));
  // fechado o bastante para ler o toque na tela, com a impressora (à esquerda) no mesmo quadro; a ficha sobe e sai
  // por cima, e o close do papel continua o movimento
  const [x, y, z] = trilho(t, [[M.maquina_confirmar, 584, 330, 1.75], [M.fichas_close, 575, 322, 1.82]]);
  maq.camera(x, y, z);
  maq.imprimir(t, docsFichas);
  marcas.limpar();
  marcas.toque(t, M.toque_confirmar, maq.ponto(...meio(G.pagamento.confirmar)), .9, true);
  marcas.terminar();
});

// 4c. Destacar as fichas e entregar ao cliente
cena(M.fichas_close, M.cena5, raiz => {
  const mesa = el("div", "camada", raiz);
  const p1 = papelGrande(mesa, "02-ficha-pastel", 410);
  const p2 = papelGrande(mesa, "03-ficha-refrigerante", 410);
  // marca-texto verde atrás do nome da festa, dentro da ficha (acompanha a ficha e o close). Na ficha de 576 x 608:
  // nome em x 129-446, y 169-205 (com o acento); a fogueira termina em y 161 e o pontilhado fica em y 216
  const s = p1.w / 576;
  const brilho = el("div", "marcatexto", p1.e, { left: 119 * s + "px", top: 165 * s + "px", width: 337 * s + "px",
    height: 45 * s + "px" });
  // no close do nome, o resto da ficha passa por baixo da legenda: um véu escuro a mais (só nesse close) para nenhum
  // texto do papel aparecer ao lado das linhas da legenda
  const veu = el("div", "camada", raiz, { top: "860px", height: "220px",
    background: "linear-gradient(180deg, rgba(7,10,8,0) 0%, rgba(7,10,8,.95) 20%, #070a08 34%)" });
  return { mesa, p1, p2, brilho, veu };
}, (t, { mesa, p1, p2, brilho, veu }) => {
  // Antes de destacar: as duas fichas em fila (como saíram); depois, lado a lado; no fim, vão para o cliente
  const kd = inOut(seg(t, M.destacar_fichas, M.destacar_fichas + .7));
  const ke = inOut(seg(t, M.entregar, M.entregar + .9));
  const cam = lerp(1.0, 1.0, kd);
  const alturaFila = p1.h + p2.h;
  const x1 = lerp(960 - p1.w / 2, 960 - p1.w - 30, kd) + ke * 1300;
  const y1 = lerp(450 - alturaFila / 2 + 20 - 60 * seg(t, M.fichas_close, M.destacar_fichas), 450 - p1.h / 2, kd);
  const x2 = lerp(960 - p2.w / 2, 990, kd) + ke * 1300;
  const y2 = lerp(y1 + p1.h + 2, 450 - p2.h / 2 + 30, kd);
  const r1 = lerp(0, -2.2, kd) - ke * 8;
  p1.e.style.transform = `translate(${x1}px,${y1}px) rotate(${r1}deg) scale(${cam})`;
  p2.e.style.transform = `translate(${x2}px,${y2}px) rotate(${lerp(0, 2.4, kd) - ke * 6}deg) scale(${cam})`;
  mesa.style.opacity = seg(t, M.fichas_close, M.fichas_close + .2) * (1 - seg(t, M.entregar + .55, M.entregar + .95));
  // close de 3x no topo da ficha do pastel em "com o nome da sua festa" (o nome chega a ~50 px de altura)
  const kz = inOut(seg(t, M.zoom_festa, M.zoom_festa + .45)) * (1 - inOut(seg(t, M.zoom_festa_fim, M.zoom_festa_fim + .4)));
  const th = r1 * Math.PI / 180, u = p1.w * .5, v = p1.h * 188 / 608;
  const px = x1 + u * Math.cos(th) - v * Math.sin(th), py = y1 + u * Math.sin(th) + v * Math.cos(th);
  const Z = 1 + 2 * kz;
  // (o topo da ficha fica abaixo do rótulo das bobinas, no canto de cima, e a data da ficha sai por baixo do quadro)
  const alvoX = lerp(px, 1080, kz), alvoY = lerp(py, 545, kz);
  mesa.style.transformOrigin = "0 0";
  mesa.style.transform = `translate(${alvoX - px * Z}px,${alvoY - py * Z}px) scale(${Z})`;
  veu.style.opacity = kz;
  mostrar(veu, kz > 0);
  // marca-texto no nome da festa (na ficha do pastel): passa da esquerda para a direita
  const a = janela(t, M.nome_festa, M.entregar - .05, .12, .2);
  mostrar(brilho, a > 0);
  brilho.style.opacity = a;
  brilho.style.transform = `scaleX(${sai(seg(t, M.nome_festa, M.nome_festa + .3))})`;
});

// 5a. Sangria: toque, valor, comprovante marcado, registrar
cena(M.cena5, M.sangria_fim, raiz => {
  const tela = new Tela(raiz);
  const veu = el("div", "camada", raiz, { background: "rgba(7,10,8,.5)" });
  const marcas = new Marcas(raiz);
  // o valor e o "Depois da sangria: R$ 55,00" bem grandes; embaixo, "Imprimir comprovante: Sim" (mesma largura)
  const lupa = lupaDeTela(raiz, "16-sangria-10", [[196, 192, 384, 98, 2.6], [24, 505, 556, 42, 2.6 * 384 / 556]]);
  return { tela, veu, marcas, lupa };
}, (t, { tela, veu, marcas, lupa }) => {
    tela.mostrar(telaEm(t));
    // com zoom 1,18 a tela fica centrada na largura; no fim ela sobe para o "Registrar sangria" ficar acima da legenda
    const [x, y, z] = trilho(t, [[M.cena5, 640, 400, 1.0], [M.toque_sangria + .3, 640, 400, 1.0],
      [M.toque_sangria + 1.1, 820, 360, 1.18], [M.toque_nota10 - .1, 820, 360, 1.18], [M.toque_nota10 + .7, 820, 440, 1.18]]);
    tela.camera(x, y, z);
    marcas.limpar();
    marcas.toque(t, M.toque_sangria, centroNoPalco(tela, G.venda.sangria), 1.0, true);
    marcas.toque(t, M.toque_nota10, centroNoPalco(tela, G.sangria["nota-10"]), 1.0, true);
    marcas.toque(t, M.toque_registrar, centroNoPalco(tela, G.sangria.registrar), 1.1, true);
    // o cartão escuro inteiro ("Dinheiro que deve estar no caixa: R$ 65,00")
    const nc = G.sangria["no-caixa"];
    marcas.moldura(t, M.toque_sangria + .9, M.toque_nota10 - .25, retangulo(tela, [nc[0] - 20, nc[1] - 40, 370, 196]), 6);
    marcas.terminar();
    const a = janela(t, M.lupa_sangria, M.toque_registrar - .15, .2, .15);
    mostrar(lupa.card, a > 0);
    mostrar(veu, a > 0);
    veu.style.opacity = a * .9;
    if (a > 0) {
      const k = sai(seg(t, M.lupa_sangria, M.lupa_sangria + .4));
      // (encostada à direita: o texto original "Depois da sangria" continua inteiro ao lado)
      Object.assign(lupa.card.style, { left: 1920 - 36 - lupa.w + (1 - k) * 40 + "px", top: 400 - lupa.h / 2 + "px", opacity: a });
    }
  });

// 5b. O comprovante da sangria saindo
cena(M.sangria_fim, M.comprovante_close, raiz => new Maquina(raiz, "cima", ["17-sangria-feita"]), (t, maq) => {
  maq.mostrar("17-sangria-feita");
  const [x, y, z] = trilho(t, [[M.sangria_fim, 520, 380, 1.45], [M.comprovante_close, 500, 370, 1.55]]);
  maq.camera(x, y, z);
  maq.imprimir(t, [L.impressoes[4]]);
});

// 5c. O valor no papel e o comprovante sendo guardado
cena(M.comprovante_close, M.celular + .25, raiz => {
  const p = papelGrande(raiz, "04-comprovante-sangria", 820);
  return { p };
}, (t, { p }) => {
  const k1 = inOut(seg(t, M.comprovante_close, M.comprovante_close + 1.4));
  const k2 = inOut(seg(t, M.comprovante_close + 1.6, M.guardar_comprovante - .1));
  // o comprovante inteiro e grande, do "ARRAIÁ DA PRAÇA" (com o acento, a ~30 px do topo mesmo com o papel
  // inclinado) até a assinatura (acima da faixa da legenda): "SANGRIA (RETIRADA)", o VALOR e o DINHEIRO NO CAIXA
  // sem corte; a câmera chega devagar e depois abre para o papel ser guardado
  const z = lerp(1.84, 1.05, k2) * lerp(.94, 1, k1);
  const fy = lerp(p.h * .534, p.h * .55, k2);
  const desce = inOut(seg(t, M.guardar_comprovante, M.celular + .2)) * 900;
  const x = 960 - p.w / 2 * z - (p.w * .5 - p.w / 2) * z;
  const y = 450 - fy * z + desce;
  p.e.style.transform = `translate(${x}px,${y}px) scale(${z}) rotate(${-1.2 + 1.2 * k2}deg)`;
  p.e.style.opacity = seg(t, M.comprovante_close, M.comprovante_close + .15);
});

// 6. O painel no celular (BC Fichas Rede, pelo Wi-Fi do evento)
// Celular à esquerda e a ampliação à direita; a etiqueta "BC Fichas Rede" fica em cima da ampliação, sem cobrir
// o celular. As capturas têm 824 px de largura (412 px CSS do painel, 2x).
const CEL = { x: 206, y: 16, k: 380 / 824 };
const LUPA = { x: 690, y: 140, escala: 1.28 };
const RECORTE = { painel: [12, 120, 800, 560], maquinas: [12, 386, 800, 560] };
// O botão do painel enquanto busca ("Atualizando…", girando, com 75% de opacidade sobre a faixa verde-clara):
// o mesmo desenho do botão de verdade, preso na mesma borda direita (cresce para a esquerda e cobre o "Atualizar")
function botaoAtualizando(pai, k) {             // k = px na tela por px CSS do painel
  const b = el("div", "abs", pai, { display: "none", alignItems: "center", gap: 6 * k + "px", borderRadius: "999px",
    background: "rgb(72,185,113)", color: "rgb(246,254,249)", font: `800 ${15 * k}px Inter`, lineHeight: 20 * k + "px",
    padding: `${9 * k}px ${16 * k}px ${9 * k}px ${12 * k}px`, whiteSpace: "nowrap", left: "auto" });
  b.innerHTML = `<span class="gira" style="display:block;flex:none;width:${20 * k}px;height:${20 * k}px">${ICONE.girar}</span><span>Atualizando…</span>`;
  b.querySelector("path").setAttribute("fill", "rgb(246,254,249)");
  return b;
}
cena(M.celular, M.cena7 - .2, raiz => {
  const fundoMaq = new Maquina(raiz, "frente", ["13-venda-ultimo-troco"]);
  fundoMaq.raiz.style.filter = "blur(14px) brightness(.45) saturate(.8)";
  const luzes = el("div", "camada", raiz);
  const cores = ["#ffb347", "#ff7a59", "#ffd166", "#7bdff2", "#ff9f1c", "#f4d35e", "#ee6c4d"];
  const bolas = Array.from({ length: 16 }, (_, i) => {
    const b = el("div", "bokeh", luzes);
    const r = 40 + (i * 37) % 70;
    Object.assign(b.style, { width: 2 * r + "px", height: 2 * r + "px", background: cores[i % cores.length] });
    return { b, r, x: (i * 271) % 1920, y: 40 + (i * 157) % 760, v: 6 + (i % 5) * 3, o: .18 + (i % 4) * .06 };
  });
  const cel = el("div", "celular", raiz);
  const visor = el("div", "visor", cel);
  const telas = {};
  for (const n of ["01-painel-antes", "03-painel-depois", "05-maquinas-depois"])
    telas[n] = img(`../material/celular/${n}.png`, visor, null, { opacity: 0 });
  const kv = 380 / 412;                          // px do visor por px CSS do painel
  const carregando = botaoAtualizando(visor, kv);
  Object.assign(carregando.style, { right: (412 - 402) * kv + "px", top: 70.75 * kv + "px" });
  const lupa = el("div", "lupa", raiz);
  const lupaImgs = {};
  for (const n of ["01-painel-antes", "03-painel-depois", "05-maquinas-depois"])
    lupaImgs[n] = img(`../material/celular/${n}.png`, lupa, null, { opacity: 0, width: "824px", transformOrigin: "0 0" });
  const lupaCarregando = botaoAtualizando(lupa, 2 * LUPA.escala);
  const marcas = new Marcas(raiz);
  const rot = rotulo(raiz, "wifi", "BC Fichas Rede · Wi-Fi do evento", LUPA.x, 36);
  return { fundoMaq, bolas, cel, telas, carregando, lupa, lupaImgs, lupaCarregando, marcas, rot };
}, (t, d) => {
  d.fundoMaq.mostrar("13-venda-ultimo-troco");
  d.fundoMaq.camera(600, 470, 1.15);
  for (const b of d.bolas) {
    const x = (b.x + t * b.v) % 2100 - 90;
    Object.assign(b.b.style, { left: x - b.r + "px", top: b.y - b.r + "px", opacity: b.o * (.7 + .3 * Math.sin(t * .8 + b.x)) });
  }
  // o celular sobe de baixo (no lugar onde o comprovante desceu)
  const sobe = sai(seg(t, M.celular, M.celular + .75));
  const cx = CEL.x, cy = CEL.y + (1 - sobe) * 1000;
  d.cel.style.transform = `translate(${cx}px,${cy}px) rotate(${(1 - sobe) * 6}deg)`;
  // troca seca, como no painel de verdade (sem animação): os números novos entram quando o "Atualizando…" acaba, e a
  // lista Máquinas 0,1 s depois do toque; o celular e a ampliação mudam no mesmo quadro
  const estado = t < M.atualizado ? "01-painel-antes" : t < M.toque_maquinas + TROCA ? "03-painel-depois" : "05-maquinas-depois";
  for (const [n, i] of Object.entries(d.telas)) i.style.opacity = n === estado ? 1 : 0;
  const girando = t >= M.toque_atualizar + .03 && t < M.atualizado;
  for (const c of [d.carregando, d.lupaCarregando]) {
    c.style.display = girando ? "flex" : "none";
    if (girando) c.querySelector(".gira").style.transform = `rotate(${(t - M.toque_atualizar) * 400}deg)`;
  }
  // a lupa: os números do celular em tamanho grande (gravação nativa da tela)
  const aLupa = sai(seg(t, M.celular + .5, M.celular + 1.1));
  const escala = LUPA.escala;
  const recorte = estado === "05-maquinas-depois" ? RECORTE.maquinas : RECORTE.painel;   // [x, y, w, h] na captura
  const W = recorte[2] * escala, H = recorte[3] * escala;
  const lx = LUPA.x + (1 - aLupa) * 60, ly = LUPA.y;
  Object.assign(d.lupa.style, { left: lx + "px", top: ly + "px", width: W + "px", height: H + "px", opacity: aLupa });
  for (const [n, i] of Object.entries(d.lupaImgs)) {
    i.style.transform = `translate(${-recorte[0] * escala}px,${-recorte[1] * escala}px) scale(${escala})`;
    i.style.opacity = d.telas[n].style.opacity;
  }
  Object.assign(d.lupaCarregando.style, { right: W - (2 * 402 - recorte[0]) * escala + "px",
    top: (2 * 70.75 - recorte[1]) * escala + "px" });
  // toques: no celular e também no "Atualizar" da lupa (o gesto que explica o recurso)
  const k = CEL.k, ox = cx + 12, oy = cy + 12;
  d.marcas.limpar();
  d.marcas.toque(t, M.toque_atualizar, [ox + 682 * k, oy + 180 * k], .9);
  d.marcas.toque(t, M.toque_atualizar, [lx + (682 - recorte[0]) * escala, ly + (180 - recorte[1]) * escala], 1.3);
  d.marcas.toque(t, M.toque_maquinas, [ox + 324 * k, oy + 1786 * k], .8, true);
  // destaques na lupa: total do evento e a linha do Caixa 01
  // (cartão do total na captura: x 28-796, y 387-657)
  d.marcas.moldura(t, M.atualizado + .1, M.toque_maquinas - .1, [lx + (28 - recorte[0]) * escala, ly + (387 - recorte[1]) * escala, 768 * escala, 270 * escala], 6);
  d.marcas.moldura(t, M.destaque_caixa01, M.cena7 - .2, [lx + (44 - recorte[0]) * escala, ly + (796 - recorte[1]) * escala, 736 * escala, 128 * escala], 6);
  d.marcas.terminar();
  desenharRotulo(d.rot, t, M.rede, M.cena7 - .3);
  const pulso = Math.max(0, 1 - Math.abs(t - M.wifi - .25) / .35);
  d.rot.querySelector("svg").style.transform = `scale(${1 + .18 * pulso})`;
}, 0, .2);

// 7a. Fechamento: valor contado, conferência e Fechar caixa e imprimir
cena(M.cena7, M.toque_fechar_imprimir + TROCA, raiz => ({ tela: new Tela(raiz), marcas: new Marcas(raiz) }),
  (t, { tela, marcas }) => {
    tela.mostrar(telaEm(t));
    const [x, y, z] = trilho(t, [[M.cena7, 640, 400, 1.0], [M.toque_fechar + .3, 640, 400, 1.0],
      [M.digitos_fechamento[0] - .25, 960, 400, 1.22], [M.toque_fechar_imprimir - .4, 960, 430, 1.22]]);
    tela.camera(x, y, z);
    marcas.limpar();
    marcas.toque(t, M.toque_fechar, centroNoPalco(tela, G.venda.fechar), 1.0, true);
    const teclas = ["5", "5", "0", "0"];
    M.digitos_fechamento.forEach((d, i) => marcas.toque(t, d, centroNoPalco(tela, G.fechamento[teclas[i]]), .9));
    // (justa no texto "Confere com o esperado": o campo R$ 55,00 fica logo acima e as teclas logo abaixo)
    marcas.moldura(t, M.destaque_confere, M.toque_fechar_imprimir - .05, retangulo(tela, [1043, 274, 192, 15]), 4);
    marcas.toque(t, M.toque_fechar_imprimir, centroNoPalco(tela, G.fechamento.fechar), 1.1, true);
    marcas.terminar();
  });

// 7b. O relatório saindo
cena(M.toque_fechar_imprimir + TROCA, M.relatorio_close, raiz => new Maquina(raiz, "cima", ["21-caixa-fechado"]), (t, maq) => {
  maq.mostrar("21-caixa-fechado");
  const [x, y, z] = trilho(t, [[M.toque_fechar_imprimir + TROCA, 480, 330, 1.32], [M.relatorio_close, 470, 310, 1.38]]);
  maq.camera(x, y, z);
  maq.imprimir(t, [L.impressoes[5]]);
});

// 7c. O relatório: totais por forma de pagamento
cena(M.relatorio_close, M.final, raiz => ({ p: papelGrande(raiz, "05-relatorio-fechamento", 760) }), (t, { p }) => {
  // foco no papel (fração da altura de 946): vendas por forma de pagamento e total; depois o dinheiro da gaveta
  // inteiro ("DINHEIRO NA GAVETA" até "DIFERENÇA", com a sangria), acima da faixa da legenda
  const f = trilho(t, [[M.relatorio_close, .30, 0, 1.45], [M.relatorio_close + .6, .317, 0, 1.6],
    [M.relatorio_gaveta, .317, 0, 1.6], [M.relatorio_gaveta + .55, .668, 0, 1.5]]);
  const fy = f[0], z = f[2];
  const x = 960 - p.w / 2 * z;
  const y = 450 - fy * p.h * z;
  p.e.style.transform = `translate(${x}px,${y}px) scale(${z})`;
  p.e.style.opacity = 1 - seg(t, M.final - .3, M.final);
});

// 8. Cartela final: a máquina, as duas fichas e o WhatsApp
cena(M.final, 99, raiz => {
  const luzes = el("div", "camada", raiz);
  const cores = ["#ffb347", "#ffd166", "#ff7a59", "#f4d35e"];
  const bolas = Array.from({ length: 10 }, (_, i) => {
    const b = el("div", "bokeh", luzes);
    const r = 50 + (i * 41) % 60;
    Object.assign(b.style, { width: 2 * r + "px", height: 2 * r + "px", background: cores[i % cores.length],
      left: 900 + (i * 197) % 1000 - r + "px", top: 40 + (i * 131) % 700 - r + "px", opacity: .12 + (i % 3) * .04 });
    return b;
  });
  const maq = new Maquina(raiz, "frente", ["04-venda-vazia"]);
  const f1 = papelGrande(raiz, "02-ficha-pastel", 250);
  const f2 = papelGrande(raiz, "03-ficha-refrigerante", 250);
  const marca = el("div", "marca", raiz, { left: "110px", top: "118px" });
  img("../arte/icone.svg", marca, null, { width: "104px", height: "104px" });
  const nome = el("div", "nome", marca);
  nome.textContent = "BC Fichas";
  nome.style.fontSize = "100px";
  const orc = el("div", "titulo", raiz, { left: "110px", top: "318px" });
  orc.textContent = "Peça seu orçamento";
  const zap = el("div", "zap", raiz, { left: "110px", top: "470px" });
  zap.innerHTML = `<div class="bola">${ICONE.zap}</div><div class="numero">(19) 3023-9050</div>`;
  const sub = el("div", "sub", raiz, { left: "114px", top: "622px" });
  sub.textContent = "Mande a cidade e a data do seu evento";
  return { luzes, maq, f1, f2, marca, orc, zap, sub };
}, (t, d) => {
  const t0 = M.final;
  d.maq.mostrar("04-venda-vazia");
  const km = sai(seg(t, t0, t0 + 1.1));
  d.maq.grupo.style.marginLeft = "0px";
  d.maq.camera(lerp(110, 25, km), 470, lerp(.9, .8, km));
  d.maq.raiz.style.opacity = seg(t, t0, t0 + .45);
  const kf = sai(seg(t, t0 + .25, t0 + 1.25));
  d.f1.e.style.transform = `translate(${1190 + (1 - kf) * 120}px,${560 + (1 - kf) * 60}px) rotate(-7deg)`;
  d.f2.e.style.transform = `translate(${1430 + (1 - kf) * 140}px,${600 + (1 - kf) * 70}px) rotate(6deg)`;
  d.f1.e.style.opacity = d.f2.e.style.opacity = seg(t, t0 + .25, t0 + .6);
  const anima = (e, de, dy = 24) => {
    const k = sai(seg(t, de, de + .55));
    e.style.opacity = k;
    e.style.transform = `translateY(${(1 - k) * dy}px)`;
  };
  anima(d.marca, t0 + .15);
  anima(d.orc, M.orcamento);
  const kz = mola(seg(t, M.whatsapp - .05, M.whatsapp + .55));
  d.zap.style.opacity = seg(t, M.whatsapp - .05, M.whatsapp + .2);
  d.zap.style.transform = `scale(${.9 + .1 * kz})`;
  d.zap.style.transformOrigin = "0 50%";
  anima(d.sub, M.whatsapp + .4, 16);
  d.luzes.style.opacity = seg(t, t0, t0 + 1);
});

// ================================================================ quadro a quadro
let telaAtual = -1;
window.render = function (t) {
  for (const c of cenas) {
    const visivel = t >= c.de - c.entra && t < c.ate + c.saida;
    mostrar(c.raiz, visivel);
    if (!visivel) continue;
    let a = 1;
    if (c.entra > 0 && t < c.de + c.entra) a = Math.min(a, seg(t, c.de - c.entra, c.de + c.entra));
    if (c.saida > 0 && t > c.ate - c.saida) a = Math.min(a, 1 - seg(t, c.ate - c.saida, c.ate + c.saida));
    c.raiz.style.opacity = a;
    c.desenhar(t, c.dados);
  }
  // rótulos de recurso (no canto livre)
  desenharRotulo(rotulos.treino, t, M.treinamento, M.cena2_fim - .25);
  // "sem internet" no plano da máquina, no canto de cima à direita (a ficha sobe à esquerda); some antes do close
  desenharRotulo(rotulos.internet, t, M.sem_internet, M.fichas_close - .05, -1);
  if (t >= M.sem_internet && t < M.fichas_close) rotulos.internet.style.left = 1920 - 70 - rotulos.internet.offsetWidth + "px";
  desenharRotulo(rotulos.bobinas, t, M.bobinas, M.cena5 - .2);
  desenharLegenda(t);
  faixa.style.opacity = 1;
  // fade do começo e do fim
  palco.style.filter = t < .2 ? `brightness(${seg(t, 0, .2)})` : "";
  mostrar(marcacao, MARCACOES);
  mostrar(relogio, MARCACOES);
  if (MARCACOES) {
    const m = LISTA_MARCACOES.find(x => t >= x[0] && t < x[1]);
    marcacao.innerHTML = `PRÉVIA · trocar por filmagem: ${m[2]}<small>— ${m[3]}</small>`;
    const s = Math.floor(t), d = Math.floor((t - s) * 10);
    relogio.textContent = `${String(Math.floor(s / 60)).padStart(2, "0")}:${String(s % 60).padStart(2, "0")},${d}`;
  }
};

const camadaRotulos = el("div", "camada", palco);
const rotulos = {
  treino: rotulo(camadaRotulos, "turma", "Treinamento incluído", 70, 42),
  internet: rotulo(camadaRotulos, "offline", "Venda e impressão sem internet", 70, 42),
  bobinas: rotulo(camadaRotulos, "bobina", "Você só paga pelas bobinas que usar", 70, 42),
};
palco.appendChild(faixa);
palco.appendChild(legenda);
palco.appendChild(marcacao);
palco.appendChild(relogio);

window.pronto = Promise.all([document.fonts.ready, ...carregando]).then(() => {
  window.render(parseFloat(parametros.get("t") || "0"));
  return true;
});
