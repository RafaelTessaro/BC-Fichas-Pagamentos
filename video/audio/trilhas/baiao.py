"""Trilha original da prévia (sintetizada aqui, sem amostras de terceiros): baião de arraiá, 120 BPM, ré mixolídio.

Forró pé-de-serra instrumental: zabumba (grave aberto e abafado, bacalhau no contratempo), triângulo em
semicolcheias, pandeiro leve, baixo junto da zabumba, viola batida (cordas de Karplus-Strong), sanfona na melodia
(duas palhetas levemente desafinadas, em terças nas respostas) e pífano dobrando ou levando o tema.
A forma segue o filme (eventos.json: a grade é de 120 BPM e o compasso n começa em grade + 2n segundos):
entrada já com a levada e uma amostra do tema; a banda inteira entra no toque em "Abrir caixa" (compasso 6) com o
tema (pergunta e resposta de 4 compassos); respiro mais leve, com a sanfona na frente e o pífano de cor, quando as
fichas aparecem (14); tema B em terças no toque em "Sangria" (18); o tema no pífano, com a sanfona por baixo, na
parte do celular (22); a volta do tema com tudo no fechamento (30) e o fecho na cartela final (34), com o último
acorde em 72,45 s.
Quem roda este arquivo é o audio/trilha.py (python audio/trilha.py baiao [--notas] [--relatorio]): lê
audio/eventos.json e grava audio/trilha.wav (48 kHz estéreo); com --notas grava também audio/notas.json, e
--relatorio mostra o nível de cada pista."""
import json
import sys
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import minimum_filter1d
from scipy.signal import butter, fftconvolve, lfilter, sosfilt

aqui = Path(__file__).resolve().parent.parent      # a pasta audio/
linha = json.loads((aqui / "eventos.json").read_text(encoding="utf-8"))
SR = 48000
DUR = linha["duracao"]
BPM = linha["bpm"]
COMP = 4 * 60 / BPM              # um compasso 4/4 (dois compassos 2/4 de baião)
SEMI = COMP / 16
GRADE = linha["grade"]
ABRIR, SANGRIA = linha["momentos"]["toque_abrir"], linha["momentos"]["toque_sangria"]
if (BPM != 120 or abs(GRADE - 0.45) > 1e-6 or abs(ABRIR - (GRADE + 6 * COMP)) > 0.01
        or abs(SANGRIA - (GRADE + 18 * COMP)) > 0.01):
    sys.exit("a partitura foi escrita para a grade de 120 BPM do linha.py (compasso 0 em 0,45 s), com os toques em "
             "Abrir caixa e em Sangria nos compassos 6 e 18 (12,45 e 36,45 s); o eventos.json traz "
             f"{BPM} BPM, o compasso 0 em {GRADE} s e os toques em {ABRIR} e {SANGRIA} s")
SEMENTE = 555                    # tudo o que é "ao acaso" (balanço, força das batidas, ruídos) sai sempre igual
rng = np.random.default_rng(SEMENTE)
# um gerador de acaso por instrumento: mexer na receita de um não muda as notas dos outros
rng_z, rng_t, rng_c, rng_s, rng_p, rng_d = (np.random.default_rng(SEMENTE + k) for k in range(1, 7))

N = int(DUR * SR)
PISTAS = ("zabumba", "bacalhau", "triangulo", "pandeiro", "baixo", "viola", "sanfona", "fole", "pifano")
pistas = {nome: np.zeros((N, 2), dtype=np.float64) for nome in PISTAS}
notas = []                       # eventos com altura definida, para o notas.json


def hz(midi):
    return 440.0 * 2 ** ((midi - 69) / 12)


def T(n, passo=0.0):
    """Tempo (s) do passo (semicolcheia, 0 a 15) do compasso n."""
    return GRADE + n * COMP + passo * SEMI


def filtro(x, tipo, f):
    """Butterworth de 2.ª ordem (12 dB por oitava): "low", "high" ou "band" (com f = [de, até])."""
    return sosfilt(butter(2, f, tipo, fs=SR, output="sos"), x, axis=0)


def sino(x, f0, ganho_db, q):
    """Equalizador de sino (reforça ou atenua em volta de f0)."""
    w0 = 2 * np.pi * f0 / SR
    A, alfa = 10 ** (ganho_db / 40), np.sin(w0) / (2 * q)
    b = np.array([1 + alfa * A, -2 * np.cos(w0), 1 - alfa * A])
    a = np.array([1 + alfa / A, -2 * np.cos(w0), 1 - alfa / A])
    return lfilter(b / a[0], a / a[0], x, axis=0)


def bordas(n, ataque, fim):
    """Envelope de 1 com subida e descida em meio cosseno (nenhuma nota começa ou acaba em degrau)."""
    env = np.ones(n)
    a, f = min(n, max(2, int(ataque * SR))), min(n, max(2, int(fim * SR)))
    env[:a] *= 0.5 - 0.5 * np.cos(np.pi * np.arange(a) / a)
    env[n - f:] *= 0.5 + 0.5 * np.cos(np.pi * np.arange(f) / f)
    return env


def colocar(pista, t, sinal, pan=0.0):
    # Estéreo só por posição (ganho em cada canal), sem atraso entre os canais: a soma mono fica inteira
    i = max(0, int(round(t * SR)))
    if i >= N:
        return
    sinal = sinal[: N - i]
    esquerda, direita = np.cos((pan + 1) * np.pi / 4), np.sin((pan + 1) * np.pi / 4)
    pistas[pista][i:i + len(sinal), 0] += sinal * esquerda
    pistas[pista][i:i + len(sinal), 1] += sinal * direita


def anotar(parte, t, midi, dur, vel):
    notas.append({"parte": parte, "t": round(float(t), 4), "midi": int(midi), "dur": round(float(dur), 4),
                  "vel": round(float(vel), 3)})


def jeito(passo, solto=0.0025):
    """Balanço: as semicolcheias pares (2.ª e 4.ª de cada tempo) atrasam um nada, e ninguém toca na régua."""
    return (0.007 if passo % 2 else 0.0) + rng.normal(0, solto)


# ================================================================== instrumentos
ZAB_TAU = 0.090                  # quanto o grave aberto soa (s)


def zabumba(vel, aberto):
    """Grave da zabumba (maceta na pele de cima): aberto (soa) ou abafado (a mão segura a pele). Senoide com queda
    de altura, dois modos inarmônicos da pele (1,59 e 2,30 vezes a nota, como numa membrana: o tom não se firma; o
    aberto pousa perto de mi, 82 Hz, e o abafado perto de lá, 110 Hz, as notas do bipe da tela) e um modo curto mais
    agudo, a quatro vezes a nota (cai de 600 para 330 Hz no aberto e de 710 para 440 Hz no abafado). A batida da
    maceta é um ruído curto de 350 Hz a 3,2 kHz: é ela, com o modo curto, que leva a batida ao alto-falante do
    celular, que não toca o grave. Saturação leve (harmônicos para caixa pequena)."""
    dur = 0.46 if aberto else 0.17
    t = np.arange(int(dur * SR)) / SR
    f_fim, f_ini, queda = (hz(40), 150.0, 0.022) if aberto else (hz(45), 178.0, 0.014)
    fase = 2 * np.pi * np.cumsum(f_fim + (f_ini - f_fim) * np.exp(-t / queda)) / SR
    tau = ZAB_TAU if aberto else 0.042
    corpo = np.sin(fase) * np.exp(-t / tau) + 0.22 * np.sin(1.59 * fase + 0.4) * np.exp(-t / (0.45 * tau))
    corpo += 0.10 * np.sin(2.30 * fase + 1.1) * np.exp(-t / (0.30 * tau))
    corpo += 0.30 * np.sin(4.0 * fase + 0.7) * np.exp(-t / 0.035)               # modo curto da pele (4 vezes a nota)
    maceta = filtro(rng_z.standard_normal(len(t)), "band", [350, 3200]) * np.exp(-t / 0.011)
    maceta *= 1.3 if aberto else 1.0
    y = np.tanh(1.7 * (corpo + maceta) * (0.75 + 0.25 * vel)) / np.tanh(1.7)
    return vel * y * bordas(len(t), 0.0020, 0.03)


def bacalhau(vel):
    """A vareta fina na pele de baixo: estalo agudo e seco, com um pouco do tom da pele."""
    t = np.arange(int(0.11 * SR)) / SR
    ruido = filtro(rng_z.standard_normal(len(t)), "band", [1700, 7200]) * np.exp(-t / 0.013)
    estalo = filtro(rng_z.standard_normal(len(t)), "high", 3000) * np.exp(-t / 0.0025) * 0.7
    pele = (np.sin(2 * np.pi * hz(62) * t) * np.exp(-t / 0.020) * 0.50          # (tons da pele: ré e lá)
            + np.sin(2 * np.pi * hz(69) * t + 0.6) * np.exp(-t / 0.014) * 0.30)
    # (2 ms de subida, como na zabumba e no pandeiro: estalo seco demais faz a compressão AAC do filme criar picos)
    return vel * (ruido * 0.85 + estalo + pele) * bordas(len(t), 0.0020, 0.02)


def pandeiro(vel, toque):
    """Pandeiro. As platinelas (pares de pratinhos de latão) são ruído de 3,6 a 11 kHz com duas ressonâncias, em
    três grãos seguidos (os pratinhos batem um no outro e chocalham). A pele entra no polegar ("grave": um tom
    curto e baixo, para não dobrar a zabumba) e no tapa (estalo seco, de médios); "ponta" é a ponta dos dedos: só
    as platinelas, de leve."""
    t = np.arange(int({"grave": 0.15, "tapa": 0.13, "ponta": 0.075}[toque] * SR)) / SR
    ruido = rng_d.standard_normal(len(t))
    chapa = (filtro(ruido, "band", [3600, 11000]) + 0.6 * filtro(ruido, "band", [5200, 6400])
             + 0.5 * filtro(ruido, "band", [7600, 9200]))
    tau = 0.016 if toque == "ponta" else 0.030
    graos = np.zeros(len(t))
    for atraso, forca in ((0.0, 1.0), (rng_d.uniform(0.007, 0.011), 0.6), (rng_d.uniform(0.016, 0.022), 0.35)):
        graos += forca * np.clip((t - atraso) / 0.002, 0, 1) * np.exp(-np.maximum(t - atraso, 0) / tau)
    y = chapa * graos * (0.55 if toque == "ponta" else 0.8)
    if toque == "grave":
        fase = 2 * np.pi * np.cumsum(135.0 + 55.0 * np.exp(-t / 0.012)) / SR
        y += 0.5 * np.sin(fase) * np.exp(-t / 0.040) + filtro(ruido, "low", 1500) * np.exp(-t / 0.004) * 0.5
    elif toque == "tapa":
        y += (filtro(ruido, "band", [700, 3600]) * np.exp(-t / 0.014) * 1.1
              + np.sin(2 * np.pi * 310.0 * t) * np.exp(-t / 0.016) * 0.4)
    return vel * y * bordas(len(t), 0.0020, 0.02)


# Parciais do triângulo (Hz, força, quanto dura em relação à mais grave): inarmônicas, afastadas mais de 500 Hz. O
# tom fica de 5,9 kHz para cima: um triângulo com parciais fortes entre 2 e 5 kHz, batendo oito vezes por segundo,
# é reconhecido como campainha de telefone (medido no YAMNet); assim ele brilha sem tocar "trim-trim"
TRI = [(4630.0, 0.06, 0.85), (5210.0, 0.07, 0.8), (5935.0, 0.31, 0.75), (6740.0, 0.41, 0.7), (7480.0, 0.51, 0.62),
       (8215.0, 0.50, 0.55), (9050.0, 0.36, 0.5), (9870.0, 0.22, 0.45), (10700.0, 0.16, 0.4)]
TRI_TAU, TRI_TOM, TRI_TIQUE = 0.20, (1.05, 0.40), (0.50, 0.75)      # (aberto, fechado)


def triangulo(vel, aberto, lado, soa=SEMI):
    """Triângulo de ferro: parciais inarmônicas agudas, o 'tique' do batedor e o estalo de ferro contra ferro.
    Fechado (a mão segura): quase só o tique e um resto de tom; aberto: soa até a mão fechar. O batedor pega embaixo
    (lado 0) ou do lado (lado 1), o que muda a força de cada parcial, e cada toque sorteia a força e um desvio de
    até 0,4 % na altura de cada uma: nove senoides idênticas repetidas oito vezes por segundo é o que o detector de
    telefone reconhece; assim nenhuma batida é igual à outra."""
    dur = soa + 0.035 if aberto else 0.075
    t = np.arange(int(dur * SR)) / SR
    tau = TRI_TAU if aberto else 0.013
    y = np.zeros(len(t))
    for i, (f, a, r) in enumerate(TRI):
        f = f * (1.0 if aberto else 0.992) * rng_t.uniform(0.996, 1.004)
        a = a * (1.0 + 0.8 * np.cos(1.9 * i + 2.4 * lado)) * rng_t.uniform(0.55, 1.25)
        y += a * np.exp(-t / (tau * r)) * np.sin(2 * np.pi * f * t + rng_t.uniform(0, 6.28))
    y *= TRI_TOM[0 if aberto else 1] / 2.6
    ruido = rng_t.standard_normal(len(t))
    tique = filtro(ruido, "band", [4200, 10500]) * np.exp(-t / (0.004 if aberto else 0.008))
    estalo = filtro(ruido, "high", 2500) * np.exp(-t / 0.0012)                # (dura 1 ms)
    y += (tique + 0.6 * estalo) * TRI_TIQUE[0 if aberto else 1]
    return vel * y * bordas(len(t), 0.0006, 0.014 if aberto else 0.02)


def lagrange(atraso):
    """Coeficientes do interpolador de Lagrange de 3.ª ordem para um atraso fracionário (em amostras)."""
    h = np.ones(4)
    for k in range(4):
        for m in range(4):
            if m != k:
                h[k] *= (atraso - m) / (k - m)
    return h


def corda(midi, dur, brilho, t60, palheta, dureza, cents=0.0):
    """Corda dedilhada (Karplus-Strong): linha de atraso com passa-baixas no laço e atraso fracionário (Lagrange de
    3.ª ordem) para afinar de verdade também nos agudos; a posição da palhetada entra como filtro pente."""
    f = hz(midi) * 2 ** (cents / 1200)
    periodo = SR / f
    inteiro = int(np.floor(periodo - brilho)) - 1          # o passa-baixas [1-b, b] atrasa b amostras
    frac = periodo - brilho - inteiro                      # entre 1 e 2: onde o Lagrange é mais exato
    h = 10 ** (-3.0 / (f * t60)) * np.convolve([1 - brilho, brilho], lagrange(frac))
    a = np.zeros(inteiro + len(h))
    a[0] = 1.0
    a[inteiro:] = -h
    exc = rng_c.standard_normal(inteiro)
    exc = filtro(np.concatenate([exc, exc]), "low", dureza)[inteiro:]     # (em anel: sem degrau na emenda)
    exc = exc - np.roll(exc, max(1, int(round(palheta * inteiro))))
    exc -= exc.mean()
    exc /= np.sqrt(np.mean(exc ** 2)) + 1e-12
    x = np.zeros(int(dur * SR))
    x[:inteiro] = exc[:len(x)]
    return lfilter([1.0], a, x)


def baixo(midi, dur, vel):
    """Baixo de corda dedilhada (Karplus-Strong escuro) com a fundamental reforçada: ataque de dedo, harmônicos
    que aparecem em caixa pequena (até 1,4 kHz: acima disso ele só disputava os médios com a melodia) e nota
    curta."""
    y = corda(midi, dur + 0.10, brilho=0.5, t60=1.3, palheta=0.22, dureza=1400.0)
    t = np.arange(len(y)) / SR
    y = filtro(y, "low", 1400) + 0.9 * np.sin(2 * np.pi * hz(midi) * t) * np.exp(-t / 0.5)
    y = np.tanh(0.9 * y) / np.tanh(0.9)
    env = (1 - np.exp(-t / 0.003)) * np.clip((dur + 0.09 - t) / 0.09, 0, 1) ** 2
    return vel * env * y / 2.2


SANF_PULSO, SANF_CANTO = 0.10, 3050.0     # largura do pulso de ar das palhetas e onde os harmônicos começam a cair
SANF_ATAQUE = 0.042                       # quanto as palhetas levam para firmar (s)


def formante(f):
    """Curva de timbre da sanfona: um corpo discreto em ~1,1 kHz (mais do que isso soa anasalado) e os agudos
    caindo depois de 5 kHz."""
    return (1 + 0.5 * np.exp(-((f - 1100) / 650) ** 2)) / (1 + (f / 5200) ** 3)


_sanfonas = {}


def sanfona(midi, dur, vel, registro, ataque=SANF_ATAQUE):
    """Sanfona: palhetas livres (o ar passa em pulsos estreitos: espectro de trem de pulsos, rico e com vales) em
    síntese aditiva limitada a 15,5 kHz. Duas palhetas levemente desafinadas dão o tremido; a desafinação diminui
    nos agudos (o batimento fica em 6,4 Hz ou menos) e a segunda palheta firma uns 16 ms depois da primeira. Uma
    terceira, uma oitava abaixo, soa bem no registro "cheio" e baixinho no de "duas"; "uma" é uma palheta só, sem
    tremido. O fole abre o som em ~40 ms (o brilho chega um pouco depois) e há um vibrato leve e tardio nas notas
    longas. As notas repetidas saem de um cofre (mesma altura, duração e registro, em duas versões sorteadas, para
    as repetições não saírem idênticas)."""
    chave = (midi, round(dur, 3), registro, ataque, int(rng_s.integers(0, 2)))     # duas versões de cada nota
    if chave not in _sanfonas:
        f0 = hz(midi)
        n = int((dur + 0.08) * SR)
        t = np.arange(n) / SR
        vib = 1 + 0.0018 * np.sin(2 * np.pi * 5.6 * t + rng_s.uniform(0, 6.28)) * np.clip((t - 0.25) / 0.25, 0, 1)
        c = min(8.0, 1200 * np.log2(1 + 3.2 / f0))          # cents de cada palheta para o seu lado
        vozes = {"cheio": [(-c, 1.0, 1.0), (c, 1.0, 1.0), (-2.0, 0.34, 0.5)],
                 "duas": [(-c, 1.0, 1.0), (c, 1.0, 1.0), (-2.0, 0.20, 0.5)], "uma": [(0.0, 1.5, 1.0)]}[registro]
        abre = 1 - np.exp(-t / (ataque * 1.4))
        y = np.zeros(n)
        for i, (cents, nivel, razao) in enumerate(vozes):
            f = f0 * razao * 2 ** (cents / 1200)
            k = np.arange(1, int(min(40, 15500 // (f * 1.004))) + 1)
            amp = (np.abs(np.sinc(k * SANF_PULSO)) + 0.06) * formante(k * f) / (1 + (k * f / SANF_CANTO) ** 2)
            fase = 2 * np.pi * np.cumsum(f * vib) / SR + rng_s.uniform(0, 6.28)
            desloc = rng_s.uniform(0, 6.28, len(k))
            graves = (amp[:2, None] * np.sin(np.outer(k[:2], fase) + desloc[:2, None])).sum(axis=0)
            agudos = (amp[2:, None] * np.sin(np.outer(k[2:], fase) + desloc[2:, None])).sum(axis=0)
            voz = nivel * (graves + agudos * abre)
            if i == 1:                                      # a segunda palheta demora um pouco mais a firmar
                voz *= np.clip((t - rng_s.uniform(0.008, 0.024)) / 0.012, 0, 1)
            y += voz
        ar = filtro(rng_s.standard_normal(n), "band", [1500, 6000]) * 0.007 * (1 + 3 * np.exp(-t / 0.02))
        _sanfonas[chave] = bordas(n, ataque, 0.07) * (y / 2.14 + ar)
    return vel * _sanfonas[chave]


def pifano(midi, dur, vel):
    """Pífano (flauta de taboca): fundamental forte, harmônicos fracos, sopro em volta da nota (mais no ataque), a
    afinação chega por baixo e respira, e o vibrato entra depois do ataque."""
    f0 = hz(midi)
    n = int((dur + 0.07) * SR)
    t = np.arange(n) / SR
    vib = 0.006 * np.sin(2 * np.pi * (5.0 + 0.4 * rng_p.random()) * t + rng_p.uniform(0, 6.28))
    vib *= np.clip((t - 0.10) / 0.2, 0, 1)
    deriva = filtro(rng_p.standard_normal(n), "low", 6.0) * 0.045          # ~1 cent para cima e para baixo
    fase = 2 * np.pi * np.cumsum(f0 * (1 + vib + deriva - 0.018 * np.exp(-t / 0.022))) / SR
    b = 0.7 + 0.3 * vel
    y = (np.sin(fase) + 0.42 * b * np.sin(2 * fase + 0.5) + 0.20 * b * np.sin(3 * fase + 1.1)
         + 0.10 * b * np.sin(4 * fase + 0.2) + 0.05 * np.sin(5 * fase) + 0.03 * np.sin(6 * fase + 0.9))
    ruido = rng_p.standard_normal(n)
    tubo = filtro(ruido, "band", [f0 * 0.85, f0 * 1.2]) * 0.9 + filtro(ruido, "band", [f0 * 1.8, f0 * 2.3]) * 0.4
    sopro = (tubo * 0.13 + filtro(ruido, "band", [1800, 9000]) * 0.06) * (1 + 3.0 * np.exp(-t / 0.035))
    tremor = 1 + 0.10 * vib / 0.006 + 1.0 * filtro(rng_p.standard_normal(n), "low", 12.0)   # ~2% de sopro irregular
    return vel * bordas(n, 0.045, 0.07) * tremor * (y + sopro) / 1.7


# ================================================================== a viola (cada corda só soa uma nota por vez)
_cordas = {}
viola_ev = {}                    # corda -> [(amostra inicial, sinal, pan)]


def corda_pronta(midi, tipo, variante):
    """Uma corda da viola pronta para tocar. A mão direita bate mais para o meio da corda (palheta 0,26 a 0,30 do
    comprimento) e sem unha dura: perto do cavalete o som fica metálico e, no alto-falante do celular, a batida em
    semicolcheias era lida como campainha."""
    chave = (midi, tipo, variante)
    if chave not in _cordas:
        desafina = rng_c.uniform(-3, 3)
        if tipo == "forte":
            s = corda(midi, 0.80, brilho=0.28, t60=1.5, palheta=0.26, dureza=3800.0, cents=desafina)
        elif tipo == "suave":
            s = corda(midi, 0.80, brilho=0.33, t60=1.4, palheta=0.30, dureza=3400.0, cents=desafina)
        elif tipo == "abafada":
            s = corda(midi, 0.10, brilho=0.30, t60=0.09, palheta=0.16, dureza=3500.0, cents=desafina)
        else:                                               # "oitava": a corda fina do par oitavado da viola
            s = corda(midi + 12, 0.60, brilho=0.25, t60=1.1, palheta=0.14, dureza=4400.0, cents=desafina)
        _cordas[chave] = s * bordas(len(s), 0.001, 0.03)
    return _cordas[chave]


def tocar_corda(indice, t, midi, vel, tipo, par=True):
    variante = int(rng_c.integers(0, 2))
    pan = -0.38 + 0.05 * (indice % 6)
    viola_ev.setdefault(indice, []).append((int(round(t * SR)), corda_pronta(midi, tipo, variante) * vel, pan))
    if par and tipo != "abafada" and indice < 3:           # par oitavado nas três cordas graves
        viola_ev.setdefault(indice + 10, []).append(
            (int(round((t + 0.002) * SR)), corda_pronta(midi, "oitava", variante) * vel * 0.50, pan))


def batida(t, acorde, vel, sobe=False, abafada=False, cordas=None):
    """Batida da viola: as cordas disparam com ~11 ms entre elas (para baixo: do grave ao agudo; para cima: ao
    contrário e só nas cordas finas)."""
    vozes = list(enumerate(VIOLA[acorde]))
    if cordas:
        vozes = vozes[cordas[0]:cordas[1]]
    if sobe:
        vozes = vozes[::-1]
    tipo = "abafada" if abafada else ("forte" if vel >= 0.5 else "suave")
    for ordem, (indice, midi) in enumerate(vozes):
        tt = t + ordem * (0.011 if not abafada else 0.006)
        tocar_corda(indice, tt, midi, vel * rng.uniform(0.9, 1.1) * (0.8 if abafada else 1.0), tipo)
        if not abafada:
            anotar("acordes", tt, midi, 0.2, vel)


def abafar_viola(t):
    """A mão direita pousa nas cordas: o que a viola ainda soava morre em 30 ms, sem ataque novo."""
    for evs in viola_ev.values():
        evs.append((int(round(t * SR)), None, 0.0))


def fechar_viola():
    """Põe as cordas na pista: um ataque novo na mesma corda abafa o que ela ainda estava soando (em 6 ms); a mão
    pousada nas cordas (abafar_viola) também, mais devagar (30 ms) e sem som novo."""
    for evs in viola_ev.values():
        evs.sort(key=lambda e: e[0])
        for j, (i, s, pan) in enumerate(evs):
            if s is None:
                continue
            if j + 1 < len(evs):
                mao = evs[j + 1][1] is None
                corte = evs[j + 1][0] - i + int((0.030 if mao else 0.003) * SR)
                if 0 < corte < len(s):
                    f = min(corte, int((0.030 if mao else 0.006) * SR))
                    s = s[:corte].copy()
                    s[-f:] *= 0.5 + 0.5 * np.cos(np.pi * np.arange(f) / f)
            colocar("viola", i / SR, s, pan)


# ================================================================== a música
NOMES = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def midi_de(nome):
    """'F#5' -> 78 (dó central = C4 = 60)."""
    acidente = nome.count("#") - nome[1:].count("b")
    return 12 * (int(nome.lstrip("ABCDEFG#b")) + 1) + NOMES[nome[0]] + acidente


def frase(texto):
    """Um compasso em 16 semicolcheias: nota, '-' (segura a anterior) ou '.' (pausa). Devolve uma lista de
    [passo, midi, duração em passos]."""
    saida, passo = [], 0
    for simbolo in texto.replace("|", " ").split():
        if simbolo == "-":
            if saida and saida[-1][0] + saida[-1][2] == passo:
                saida[-1][2] += 1
        elif simbolo != ".":
            saida.append([passo, midi_de(simbolo), 1])
        passo += 1
    assert passo == 16, texto
    return saida


# Ré mixolídio (ré mi fá# sol lá si dó): I = D, IV = G, bVII = C. Um acorde por compasso (0 a 36).
ACORDES = (["D", "D", "D", "D", "G", "C"]                       # 0-5   entrada
           + ["D", "D", "C", "D", "D", "G", "C", "D"]           # 6-13  tema A (pergunta e resposta)
           + ["D", "C", "D", "D"]                               # 14-17 respiro
           + ["G", "D", "C", "D"]                               # 18-21 tema B
           + ["D", "D", "C", "D", "D", "G", "C", "D"]           # 22-29 o tema no pífano (celular)
           + ["D", "G", "C", "D"]                               # 30-33 volta do tema (a resposta, com tudo)
           + ["D", "C", "D"])                                   # 34-36 fecho
VIOLA = {"D": [50, 57, 62, 66, 69], "G": [47, 50, 55, 59, 62, 67], "C": [48, 52, 55, 60, 64, 67],
         "D5": [50, 57, 62, 69, 74]}                              # ré sem a terça: na hora do bipe da tela
FOLE = {"D": [62, 66, 69], "G": [62, 67, 71], "C": [60, 64, 67]}          # acordes curtos da sanfona
RAIZ = {"D": 50, "G": 43, "C": 48}
QUINTA = {"D": 45, "G": 50, "C": 43}
# nota de chegada do baixo, no fim do compasso, para a fundamental do acorde seguinte (de sol para ré o baixo sobe
# pela terça do acorde, si: o dó colava no si da viola a um semitom, e o lá ficaria a um tom dele, no grave)
CHEGADA = {("C", "D"): 48, ("G", "D"): 47, ("D", "G"): 45, ("D", "C"): 47, ("G", "C"): 47}

# Tema A: a célula rítmica (colcheia, semicolcheia-colcheia-semicolcheia, colcheia | colcheia pontuada,
# semicolcheia, semínima) se repete em todos os compassos. O gancho sobe o acorde até o lá e pousa no si; a sétima
# menor (dó) é o ponto mais alto, mas de passagem, no tempo fraco (si — dó lá): a sétima apoiada no tempo forte
# depois do arpejo é o desenho de um baião famoso, e isto é um comercial
TEMA = ["D5 - D5 F#5 - A5 A5 - | B5 - - C6 A5 - - .",             # D   ré ré fá# lá lá | si — dó lá
        "A5 - A5 F#5 - D5 D5 - | E5 - - F#5 D5 - - .",            # D   lá lá fá# ré ré | mi — fá# ré
        "C5 - C5 E5 - G5 G5 - | C6 - - B5 G5 - - .",              # C   dó dó mi sol sol | dó — si sol
        "A5 - A5 F#5 - D5 D5 - | F#5 - - G5 A5 - - .",            # D   lá lá fá# ré ré | fá# — sol lá (sobe)
        "D5 - D5 F#5 - A5 A5 - | B5 - - C6 A5 - - .",             # D   (o gancho de novo)
        "B5 - B5 D6 - E6 D6 - | B5 - - A5 G5 - - .",              # G   o ponto mais alto
        "E6 - E6 C6 - G5 G5 - | C6 - - B5 G5 - - .",              # C
        "A5 - F#5 A5 - C6 D6 - | . . . . . . . ."]                # D   convenção: chega no ré, a banda responde
TERCAS = [". . . . . . F#5 - | F#5 - - A5 F#5 - - .",
          ". . . . . . . . | C5 - - D5 A4 - - .",
          ". . . . . . E5 - | G5 - - G5 E5 - - .",
          ". . . . . . . . | D5 - - E5 F#5 - - .",
          ". . . . . . F#5 - | F#5 - - A5 F#5 - - .",
          "G5 - G5 B5 - C6 B5 - | G5 - - F#5 D5 - - .",
          "C6 - C6 G5 - E5 E5 - | G5 - - G5 E5 - - .",
          ". . . . . A5 A5 - | . . . . . . . ."]
# Tema B: semicolcheias corridas em terças, em sequência descendo um grau por compasso
TEMA_B = ["B5 C6 D6 C6 B5 G5 B5 - | D6 - - B5 G5 - - .",          # G
          "A5 B5 C6 B5 A5 G5 A5 - | C6 - - A5 F#5 - - .",         # D
          "G5 A5 B5 A5 G5 F#5 G5 - | C6 - - G5 E5 - - .",         # C
          "F#5 G5 A5 B5 C6 B5 A5 - | D6 - - C6 D6 - - ."]         # D   fecha na tônica pela sétima menor
TERCAS_B = ["G5 A5 B5 A5 G5 E5 G5 - | B5 - - G5 D5 - - .",
            "F#5 G5 A5 G5 F#5 E5 F#5 - | A5 - - F#5 D5 - - .",
            "E5 F#5 G5 F#5 E5 D5 E5 - | G5 - - E5 C5 - - .",
            "D5 E5 F#5 G5 A5 G5 F#5 - | F#5 - - E5 F#5 - - ."]
# Respiro: a sanfona canta com duas palhetas e o pífano dobra, de cor (a frase entra no 2.º tempo, com as fichas);
# depois a sanfona responde baixinho em terças, os dois tocam a célula da convenção e a sanfona sobe sozinha, em
# terças, pela escala nordestina (quarta aumentada de passagem: sol#) até o breque antes do tema B
RESPIRO = [". . . . A5 - D6 - | B5 - - C6 A5 - - .",              # D   sanfona e pífano
           "G5 - A5 C6 - G5 E5 - | G5 - - - - - . .",             # C   sanfona e pífano (a nota longa é da sanfona)
           ". . . . F#5 - A5 - | B5 - - C6 A5 - - .",             # D   sanfona, em terças
           "A5 - F#5 A5 - C6 D6 - | F#5 G#5 A5 B5 C6 D6 . ."]     # D   os dois na célula; a sanfona sobe; breque
RESPIRO_TERCAS = [None, None, ". . . . D5 - F#5 - | F#5 - - A5 F#5 - - .",
                  ". . . . . A5 A5 - | D5 E5 F#5 G#5 A5 B5 . ."]
VIRADA_5 = ". . . . . . . . | E6 D6 C6 B5 G5 E5 . ."               # C   desce do mi e pára: breque antes do tema
VIRADA_5_TERCAS = ". . . . . . . . | C6 B5 A5 G5 E5 C5 . ."
# Fecho: a cabeça do gancho, a cadência modal dó -> ré nos acentos da cartela, terças quebradas e lá-si-dó | RÉ
FECHO = ["D5 - D5 F#5 - A5 C6 - | - - D6 - - - - -",              # D (C no acento do 'e' do 2, D no 'e' do 3)
         "E6 C6 D6 B5 C6 A5 B5 G5 | A5 - B5 - C6 - . ."]          # C em terças quebradas; uníssono lá si dó
FECHO_TERCAS = [". . . . . . E5 - | - - F#5 - - - - -", None]


def secao(n):
    return ("entrada" if n < 6 else "tema" if n < 14 else "respiro" if n < 18 else "temaB" if n < 22
            else "celular" if n < 30 else "volta" if n < 34 else "fecho")


CONVENCAO = (13, 29, 33)          # compassos que acabam em parada: todos juntos nos passos 6 e 10
# ...mas ninguém bate exatamente junto: nas paradas o bacalhau e o pandeiro chegam uns milissegundos depois da
# zabumba e da viola (depois do silêncio, um ataque único e seco da banda toda é o pior caso para a compressão AAC)
ATRASO_PARADA = {"bacalhau": 0.006, "pandeiro": 0.010}
ACENTOS = (0, 3, 6, 8, 11, 12)    # passos acentuados da célula do tema


# Articulação da melodia: quanto de cada nota soa, pela duração escrita (em semicolcheias). As corridas de
# semicolcheias saem ligadas; as notas de colcheia e de colcheia pontuada saem destacadas ("picadas", com o fole
# marcando), como se toca baião: é o que deixa a levada aparecer entre as notas em vez de uma parede de som
SOLTA = {1: 0.80, 2: 0.55, 3: 0.68}
SOLTA_LONGA = 0.82
PIF_FOLEGO = 3 * SEMI * SOLTA[3]  # o pífano não segura nota longa (s): quem segura é a sanfona


def melodia(n, texto, instrumento, vel, parte="melodia", registro="cheio", pan=0.0, curta=None):
    """Toca um compasso escrito como em frase(). curta = {passo: duração} encurta notas (o espaço do bipe) e tira a
    cauda delas: a nota curta morre dentro da duração escrita (em 40 ms), sem a soltura que as outras deixam soar
    por cima do passo seguinte, para o bipe da tela entrar sozinho. As notas fora dos acentos da célula saem mais
    leves."""
    for passo, midi, passos in frase(texto):
        seca = bool(curta) and passo in curta
        if seca:
            passos = curta[passo]
        t = T(n, passo) + rng.normal(0, 0.002)
        dur = passos * SEMI * SOLTA.get(passos, SOLTA_LONGA)
        v = vel * (1.0 if passo in ACENTOS else 0.72) * rng.uniform(0.95, 1.05)
        if instrumento == "sanfona":
            som, atraso = sanfona(midi, dur, v, registro), 0.0
        else:
            dur = min(dur, PIF_FOLEGO)
            som, atraso = pifano(midi, dur * 1.06, v), 0.004
        if seca:
            som = som[: int((passos * SEMI - atraso) * SR)]
            som = som * bordas(len(som), 0.001, 0.04)
        colocar(instrumento, t + atraso, som, pan)
        anotar(parte, t, midi, dur, v)


def compor():
    # ---------------------------------------------------------------- anacruse: o fole abre e a sanfona chama
    for m in FOLE["D"]:
        colocar("fole", 0.005, sanfona(m, GRADE - 0.06, 0.30, "duas", ataque=0.30), -0.1)
        anotar("acordes", 0.005, m, GRADE - 0.06, 0.30)
    for k, (nome, terca) in enumerate([("A5", "F#5"), ("B5", "G5"), ("C6", "A5")]):
        t = GRADE - (3 - k) * SEMI
        colocar("sanfona", t, sanfona(midi_de(nome), SEMI * 0.85, 0.62 + 0.08 * k, "cheio"))
        colocar("sanfona", t, sanfona(midi_de(terca), SEMI * 0.85, 0.42 + 0.06 * k, "duas"))
        anotar("melodia", t, midi_de(nome), SEMI * 0.85, 0.62 + 0.08 * k)
        anotar("segunda_voz", t, midi_de(terca), SEMI * 0.85, 0.42 + 0.06 * k)
        colocar("triangulo", t, triangulo(0.35 + 0.12 * k, False, k % 2), 0.3)
        colocar("bacalhau", t, bacalhau(0.25 + 0.15 * k), 0.1)

    for n in range(37):
        s, ac = secao(n), ACORDES[n]
        prox = ACORDES[n + 1] if n < 36 else ac
        convencao = n in CONVENCAO

        # ------------------------------------------------------------ zabumba e bacalhau
        graves, estalos = [], []
        if n == 36:
            graves, estalos = [(0, True, 1.0)], [(0, 0.9)]
        elif n == 34:                                            # os três acentos da cartela final (0, 6 e 10)
            graves = [(0, True, 1.0), (3, False, 0.5), (6, True, 0.95), (10, True, 1.0), (14, True, 0.6)]
            estalos = [(0, 0.8), (2, 0.3), (6, 0.9), (10, 0.95), (14, 0.5)]
        elif n == 35:                                            # acompanha a escala e bate lá-si-dó com a banda
            graves = [(0, True, 0.9), (3, False, 0.6), (6, True, 0.7), (8, True, 0.9), (10, True, 0.95),
                      (12, True, 1.0)]
            estalos = [(2, 0.4), (6, 0.7), (8, 0.8), (10, 0.9), (12, 1.0)]
        elif s == "respiro" and n < 17:                          # (o 1.º tempo do respiro é marcado: zabumba aberta)
            graves, estalos = [(0, n == 14, 0.7 if n == 14 else 0.55), (8, False, 0.5)], [(6, 0.36), (14, 0.42)]
        elif s == "entrada" and n < 5:
            graves = [(0, True, 0.82), (3, False, 0.58), (8, True, 0.78), (11, False, 0.58)]
            estalos = [(2, 0.26), (6, 0.66), (10, 0.28), (14, 0.72)]
            if n == 4:
                graves += [(6, True, 0.6), (14, True, 0.7)]
        else:
            graves = [(0, True, 1.0), (3, False, 0.70), (6, True, 0.80), (8, True, 0.95), (11, False, 0.70),
                      (14, True, 0.84)]
            estalos = [(2, 0.60), (6, 0.95), (10, 0.64), (14, 1.0)]
            if n % 2:                                            # compassos pares e ímpares não são iguais
                graves.append((15, False, 0.42))
                estalos.append((12, 0.30))
        if n in (5, 17):                                         # rufo que cresce até o breque antes da entrada
            graves = [g for g in graves if g[0] < 8] if n == 5 else [(0, False, 0.6)]
            estalos = [e for e in estalos if e[0] < 8]
            for k, passo in enumerate(range(8, 14)):
                forca = 0.45 + 0.11 * k
                graves.append((passo, k == 5, forca * (1.0 if k % 2 == 0 or k == 5 else 0.55)))
                estalos.append((passo, forca * (0.5 if k % 2 == 0 else 0.9)))
        if convencao:
            graves = [g for g in graves if g[0] < 6] + [(6, True, 1.0), (10, True, 1.0)]
            estalos = [e for e in estalos if e[0] < 6] + [(6, 0.95), (10, 1.0)]
            if n != 13:                                          # virada que traz a seção seguinte
                graves += [(12, True, 0.62), (13, False, 0.5), (14, True, 0.8), (15, False, 0.66)]
                estalos += [(13, 0.5), (14, 0.7), (15, 0.9)]
        if n in (9, 25):                                         # viradinha no fim da pergunta
            graves.append((13, False, 0.5))
            estalos += [(13, 0.35), (15, 0.75)]
        if n == 21:                                              # virada para a parte do celular
            graves = [g for g in graves if g[0] < 12] + [(12, True, 0.8), (13, False, 0.55), (14, True, 0.9)]
            estalos = [e for e in estalos if e[0] < 12] + [(13, 0.6), (14, 0.8), (15, 0.95)]
        for passo, aberto, vel in graves:
            colocar("zabumba", T(n, passo) + jeito(passo, 0.002), zabumba(vel * rng.uniform(0.93, 1.05), aberto))
        for passo, vel in estalos:
            atraso = ATRASO_PARADA["bacalhau"] if convencao and passo in (6, 10) else 0.0
            colocar("bacalhau", T(n, passo) + atraso + jeito(passo, 0.002), bacalhau(vel * rng.uniform(0.9, 1.08)), 0.1)

        # ------------------------------------------------------------ triângulo: fechado, fechado, aberto, fechado
        forca = {"entrada": 0.74, "respiro": 0.42}.get(s, 1.0)
        for passo in range(16):
            if n == 36:
                break
            if n in (5, 17) and passo >= 14:
                continue
            if convencao and 6 <= passo < 12:                    # na parada o triângulo cala (zabumba e viola marcam)
                continue
            if n == 35 and (passo >= 14 or passo in (9, 11, 13)):
                continue
            if s == "respiro" and n < 17 and passo % 2:          # no respiro o triângulo só marca as colcheias
                continue
            aberto = passo % 4 == 2
            vel = forca * [0.56, 0.40, 0.8, 0.48][passo % 4] * rng.uniform(0.84, 1.12)
            soa = SEMI
            if n == 34:                                          # a levada segue baixinho por baixo dos acentos
                vel *= 0.7
            if (n == 34 and passo in (0, 6, 10)) or (n == 35 and passo >= 8):
                aberto, vel, soa = True, forca * 1.0, 0.07       # acento curto: não fica soando sozinho
            if n in (5, 17) and passo >= 8:
                vel *= 0.8 + 0.06 * (passo - 8)
            if n == 13 and passo >= 12:
                vel *= 0.55
            if (s == "respiro" and n < 17) or (convencao and passo >= 12):
                # no respiro e nas viradas das paradas a mão não abre: só o tique, com o acento no contratempo
                aberto, vel = False, vel * (0.85 if passo % 4 == 2 else 1.0)
            colocar("triangulo", T(n, passo) + jeito(passo, 0.002), triangulo(vel, aberto, passo % 2, soa), 0.3)
        if n == 36:
            colocar("triangulo", T(n), triangulo(0.8, True, 0, soa=0.45), 0.3)

        # ------------------------------------------------------------ pandeiro (entra com a banda no compasso 6)
        # por meio compasso: polegar no tempo, platinelas acentuadas no contratempo, polegar junto da zabumba
        # abafada, tapa no outro tempo e no contratempo dele (com o bacalhau); as pontas de dedo preenchem de leve.
        # Acento igual em tempo e contratempo: é o pulso que chega ao alto-falante do celular
        toques = []
        if n == 36:
            toques = [(0, "tapa", 1.0)]
        elif n == 34:                                            # os três acentos da cartela e a levada baixinho
            toques = [(p_, "tapa", 1.0) if p_ in (0, 6, 10) else (p_, "ponta", 0.3) for p_ in range(0, 16, 2)]
        elif s == "respiro" and n < 17:                          # só as platinelas, de leve, segurando o pulso
            toques = [(p_, "ponta", 0.5) for p_ in (0, 4, 8, 12)]
        elif n >= 6:
            meio = [(0, "grave", 1.0), (1, "ponta", 0.3), (2, "ponta", 0.95), (3, "grave", 0.5), (4, "tapa", 0.95),
                    (5, "ponta", 0.3), (6, "tapa", 0.8), (7, "ponta", 0.42)]
            toques = meio + [(p_ + 8, tq, v_) for p_, tq, v_ in meio]
        if n == 17:                                              # platinelas crescendo com o rufo, e o breque
            toques = toques[:8] + [(p_, "ponta", 0.4 + 0.1 * (p_ - 8)) for p_ in range(8, 14)]
        if n == 35:                                              # lá-si-dó com a banda, e o breque
            toques = toques[:8] + [(8, "tapa", 0.8), (10, "tapa", 0.9), (12, "tapa", 1.0)]
        if convencao:
            toques = [tq for tq in toques if tq[0] < 6] + [(6, "tapa", 1.0), (10, "tapa", 1.0)]
            if n != 13:
                toques += [(12, "ponta", 0.5), (13, "ponta", 0.55), (14, "tapa", 0.8), (15, "ponta", 0.7)]
        for passo, toque, vel in toques:
            atraso = ATRASO_PARADA["pandeiro"] if convencao and passo in (6, 10) else 0.0
            colocar("pandeiro", T(n, passo) + atraso + jeito(passo, 0.002),
                    pandeiro(vel * rng.uniform(0.9, 1.08), toque), -0.22)

        # ------------------------------------------------------------ baixo (entra com a banda no compasso 6)
        linha_baixo = []
        if n == 36:
            linha_baixo = [(0, RAIZ["D"], 12.0, 1.0), (0, RAIZ["D"] - 12, 12.0, 0.7)]
        elif n == 34:
            linha_baixo = [(0, 50, 2.6, 1.0), (3, 50, 2.4, 0.6), (6, 48, 3.0, 0.95), (10, 50, 3.5, 1.0),
                           (14, 45, 1.7, 0.7)]
        elif n == 35:
            linha_baixo = [(0, 48, 2.6, 0.95), (3, 48, 2.6, 0.75), (6, 43, 1.7, 0.8), (8, 45, 1.8, 0.95),
                           (10, 47, 1.8, 1.0), (12, 48, 1.8, 1.05)]
        elif s == "respiro" and n < 17:
            linha_baixo = [(0, RAIZ[ac], 6.0, 0.62), (8, QUINTA[ac], 5.0, 0.5)]
        elif n == 17:
            linha_baixo = [(0, 50, 5.0, 0.7), (8, 50, 2.6, 0.8), (11, 45, 2.2, 0.88)]
        elif n >= 6:
            chegada = QUINTA[ac] if prox == ac else CHEGADA[ac, prox]
            linha_baixo = [(0, RAIZ[ac], 2.6, 1.0), (3, RAIZ[ac], 2.6, 0.80), (6, QUINTA[ac], 1.7, 0.86),
                           (8, RAIZ[ac], 2.6, 0.95), (11, QUINTA[ac], 2.6, 0.80), (14, chegada, 1.7, 0.88)]
            if convencao:
                linha_baixo = linha_baixo[:2] + [(6, 50, 2.6, 1.0), (10, 50, 2.0, 1.0)]
        for passo, midi, passos, vel in linha_baixo:
            t = T(n, passo) + jeito(passo, 0.0015) * 0.5
            colocar("baixo", t, baixo(midi, passos * SEMI * 0.9, vel * rng.uniform(0.95, 1.05)))
            anotar("baixo", t, midi, passos * SEMI * 0.9, vel)

        # ------------------------------------------------------------ viola
        # (passo, força, para cima?, abafada?, cordas): cheia nos acentos do 3+3+2 (0, 3 e 6 de cada meio compasso);
        # as batidas do meio são leves, para os acentos aparecerem
        if n == 36:
            # o último acorde é uma batida cheia como as outras: quem segura o som até morrer é a sanfona (com cordas
            # mais longas e mais brilhantes, soando 2,5 s por baixo do acorde parado, a viola era lida como sino ou
            # campainha no alto-falante do celular)
            batida(T(n), "D", 1.0)
        else:
            padrao = [(0, 1.0, False, False, None), (1, 0.22, True, True, (2, 6)), (2, 0.40, False, False, (1, 6)),
                      (3, 0.90, False, False, None), (4, 0.30, False, True, None), (5, 0.36, True, False, (2, 6)),
                      (6, 0.85, False, False, None), (7, 0.32, True, False, (2, 6))]
            forca = {"entrada": 0.9, "volta": 1.07, "respiro": 0.62 if n < 17 else 1.0}.get(s, 1.0)
            for meio in (0, 8):
                for passo, vel, sobe, abafada, cordas in padrao:
                    p = meio + passo
                    if n in (5, 17) and p >= 14:                 # breque antes da entrada
                        continue
                    if n in (5, 17) and p >= 8:
                        vel *= 0.9 + 0.05 * (p - 8)
                    if convencao and p >= 6 and p not in (6, 10):
                        continue
                    if n == 35 and p >= 8:
                        continue
                    if (convencao and p in (6, 10)) or (n == 22 and p == 12):
                        vel, sobe, abafada, cordas = 1.0, False, False, None
                    acorde_ = "D5" if n == 26 and p >= 8 else ac
                    if n == 34:                                  # acentos em 0, 6 (dó) e 10 (ré); o resto, baixinho
                        acorde_ = "C" if 6 <= p < 10 else "D"
                        if p in (0, 6, 10):
                            vel, sobe, abafada, cordas = 1.0, False, False, None
                        else:
                            vel *= 0.55
                    batida(T(n, p) + jeito(p), acorde_, vel * forca * rng.uniform(0.92, 1.06), sobe, abafada,
                           cordas)
        if convencao and n != 13:
            # a resposta da banda é seca: uma semicolcheia depois do acorde a mão abafa as cordas, antes de a zabumba
            # começar a virada (o acorde soando por baixo das batidas regulares da virada era lido como campainha no
            # alto-falante do celular; abafado em cima da primeira batida da virada, como guincho)
            abafar_viola(T(n, 11))
        if n == 35:                                              # lá si dó em uníssono, antes do último acorde
            for passo, midi in [(8, 69), (10, 71), (12, 72)]:
                t = T(n, passo) + jeito(passo) * 0.5
                tocar_corda(4, t, midi, 0.95, "forte", par=False)
                tocar_corda(3, t + 0.001, midi - 12, 0.8, "forte", par=False)
                anotar("acordes", t, midi, 0.12, 0.9)

        # ------------------------------------------------------------ acordes curtos da sanfona (contratempo)
        toques = []
        if s == "entrada" and n < 4:
            toques = [(2, 0.40), (6, 0.50), (10, 0.40), (14, 0.50)]
        elif s in ("tema", "temaB", "volta") and not convencao:
            toques = [(2, 0.40), (6, 0.52), (10, 0.40), (14, 0.52)]
            if s == "volta":
                toques = [(p_, v_ * 1.2) for p_, v_ in toques]
        elif s == "celular" and not convencao:
            toques = [(2, 0.40), (6, 0.50), (10, 0.40), (14, 0.50)]
            if n == 22:                                          # o corte para o celular (45,97 s) é marcado por um
                toques.append((12, 0.9))                         # acorde de fole e pela batida cheia da viola
            if n == 26:
                toques = toques[:3]                              # espaço para o bipe do Atualizar (lá -> mi)
        if convencao:                                            # o acorde da parada e a resposta da banda
            toques = [(6, 0.70), (10, 0.80)]
        for passo, vel in toques:
            for m in FOLE[ac]:
                t = T(n, passo) + jeito(passo, 0.0015)
                colocar("fole", t, sanfona(m, SEMI * 0.80, vel * 0.5, "duas", ataque=0.012), -0.12)
                anotar("acordes", t, m, SEMI * 0.80, vel * 0.5)
        if n == 13:                                              # o fole abre um acorde baixinho, como na anacruse, e
            for m in FOLE["D"]:                                  # emenda a parada no respiro (até a melodia entrar)
                colocar("fole", T(n, 12), sanfona(m, SEMI * 7.5, 0.36, "duas", ataque=0.25), -0.1)
                anotar("acordes", T(n, 12), m, SEMI * 7.5, 0.36)

    # ---------------------------------------------------------------- melodias
    # entrada: a sanfona chega no ré, marca o título (3.º tempo do compasso 1) e mostra o gancho, ainda sem terças.
    # No acorde de chegada a nota de cima não salta das de dentro: um ré agudo com tremido, exposto sobre os tiques
    # do triângulo, era lido como toque de telefone no alto-falante do celular
    for m, vel in ((86, 0.62), (81, 0.56), (78, 0.56)):
        colocar("sanfona", T(0), sanfona(m, SEMI * 2.4, vel, "duas"))
        anotar("melodia" if m == 86 else "segunda_voz", T(0), m, SEMI * 2.4, vel)
    for m, vel in ((86, 0.78), (81, 0.5), (78, 0.5), (74, 0.5)):
        colocar("sanfona", T(1, 8), sanfona(m, SEMI * 2.6, vel, "duas"))
        anotar("melodia" if m == 86 else "segunda_voz", T(1, 8), m, SEMI * 2.6, vel)
    for k, nome in enumerate(["A4", "B4", "C5"]):
        colocar("sanfona", T(1, 13 + k), sanfona(midi_de(nome), SEMI * 0.85, 0.6 + 0.06 * k, "duas"))
        anotar("melodia", T(1, 13 + k), midi_de(nome), SEMI * 0.85, 0.6 + 0.06 * k)
    melodia(2, TEMA[0], "sanfona", 1.0, registro="duas")
    melodia(3, TEMA[1], "sanfona", 1.0, registro="duas")
    # compassos 4 e 5: a sanfona cresce no ritmo da zabumba (3+3+2) e desce a escala até o breque
    for n, topo, meio, grave in ((4, 86, 83, 79), (5, 88, 84, 79)):
        for k, passo in enumerate([0, 3, 6, 8, 11, 14] if n == 4 else [0, 3, 6]):
            vel = 0.52 + 0.05 * k + (0.3 if n == 5 else 0.0)
            passos = 1.6 if passo == 14 else 2.2                 # o último acorde não invade o compasso seguinte
            for m, peso in ((topo, 1.0), (meio, 0.75), (grave, 0.6)):
                som = sanfona(m, SEMI * 2.2, vel * peso, "duas")[: int(passos * SEMI * SR)]
                colocar("sanfona", T(n, passo), som * bordas(len(som), 0.001, 0.04))
                anotar("melodia" if m == topo else "segunda_voz", T(n, passo), m, SEMI * passos, vel * peso)
    melodia(5, VIRADA_5, "sanfona", 0.95)
    melodia(5, VIRADA_5_TERCAS, "sanfona", 0.62, parte="segunda_voz", registro="duas")

    # tema A (6-13): sanfona cheia e pífano na mesma linha; a segunda voz (terças) entra no fim de cada compasso e
    # canta os compassos 11 e 12 inteiros
    for k in range(8):
        melodia(6 + k, TEMA[k], "sanfona", 0.95)
        melodia(6 + k, TERCAS[k], "sanfona", 0.60, parte="segunda_voz", registro="duas")
        melodia(6 + k, TEMA[k], "pifano", 0.62, parte="dobra", pan=0.2)

    # respiro (14-17): a sanfona na frente, com duas palhetas, e o pífano de cor
    for k in (0, 1):
        melodia(14 + k, RESPIRO[k], "sanfona", 0.80, registro="duas")
        melodia(14 + k, RESPIRO[k], "pifano", 0.62, parte="dobra", pan=0.15)
    melodia(16, RESPIRO[2], "sanfona", 0.62, registro="duas")
    melodia(16, RESPIRO_TERCAS[2], "sanfona", 0.45, parte="segunda_voz", registro="duas")
    melodia(17, RESPIRO[3], "sanfona", 0.90)
    melodia(17, RESPIRO_TERCAS[3], "sanfona", 0.60, parte="segunda_voz", registro="duas")
    so_a_celula = RESPIRO[3][:RESPIRO[3].index("|")] + "| . . . . . . . ."      # o pífano não corre a escala
    melodia(17, so_a_celula, "pifano", 0.75, parte="dobra", pan=0.2)

    # tema B (18-21): terças corridas
    for k in range(4):
        melodia(18 + k, TEMA_B[k], "sanfona", 1.0)
        melodia(18 + k, TERCAS_B[k], "sanfona", 0.56, parte="segunda_voz", registro="duas")

    # o tema no pífano (22-29): a sanfona acompanha por baixo com uma palheta só (sem o tremido) e entra em terças
    # na resposta (26-29)
    for k in range(8):
        n = 22 + k
        # o lá do passo 12 do compasso 26 é a mesma nota do 1.º tom do bipe da tela (lá -> mi, 54,08 s): sai curto
        # e sem cauda, senão a cauda cobre o bipe (e, se calhar em oposição de fase, cancela)
        curta = {12: 1} if n == 26 else None
        melodia(n, TEMA[k], "pifano", 1.0, pan=0.15, curta=curta)
        melodia(n, TEMA[k], "sanfona", 0.80 if k == 7 else 0.60 if k < 4 else 0.66, parte="dobra",
                registro="cheio" if k == 7 else "uma", curta=curta)
        if k >= 4:
            melodia(n, TERCAS[k], "sanfona", 0.58, parte="segunda_voz", registro="duas", curta=curta)

    # volta do tema (30-33): a resposta inteira, sanfona e pífano juntos, com as terças
    for k in range(4):
        melodia(30 + k, TEMA[4 + k], "sanfona", 0.80)
        melodia(30 + k, TERCAS[4 + k], "sanfona", 0.66, parte="segunda_voz", registro="duas")
        melodia(30 + k, TEMA[4 + k], "pifano", 1.0, parte="dobra", pan=0.2)

    # fecho (34-36): o pífano dobra a cabeça do gancho e o lá-si-dó em uníssono; não corre as terças quebradas
    for k in range(2):
        melodia(34 + k, FECHO[k], "sanfona", 1.0)
        if FECHO_TERCAS[k]:
            melodia(34 + k, FECHO_TERCAS[k], "sanfona", 0.66, parte="segunda_voz", registro="duas")
        so_frase = FECHO[k] if k == 0 else ". . . . . . . . |" + FECHO[k].split("|")[1]
        melodia(34 + k, so_frase, "pifano", 0.72, parte="dobra", pan=0.2)
    # último acorde (72,45 s): um ataque só; o fole treme devagar (6 Hz) e vai fechando até o acorde morrer. As
    # vozes de dentro usam uma palheta só: com duas, todas batiam juntas a 6,4 Hz e o acorde parado, no celular,
    # era lido como toque de telefone
    t = np.arange(int((1.65 + 0.08) * SR)) / SR
    tremido = 1 - 0.20 * (0.5 - 0.5 * np.cos(2 * np.pi * 6.0 * t)) * np.clip((t - 0.15) / 0.2, 0, 1)
    for m, vel in ((86, 0.95), (81, 0.62), (78, 0.62), (74, 0.66)):
        som = sanfona(m, 1.65, vel, "cheio" if m == 86 else "uma")
        colocar("sanfona", T(36), som * tremido * np.exp(-t / 0.75))
        anotar("melodia" if m == 86 else "acordes", T(36), m, 1.65, vel)
    # o pífano ataca o ré junto com a banda e solta, como no resto da música: segurando a nota, o ré agudo dele,
    # quase puro e com vibrato, por cima do acorde parado, era lido como campainha no alto-falante do celular
    colocar("pifano", T(36) + 0.004, pifano(86, PIF_FOLEGO, 0.7), 0.2)
    anotar("dobra", T(36), 86, PIF_FOLEGO, 0.7)
    fechar_viola()


# ================================================================== mixagem
def lufs(x):
    """Volume integrado (ITU-R BS.1770: filtro K e portas de -70 e -10 LU), como no mixar.py."""
    b1, a1 = [1.53512485958697, -2.69169618940638, 1.19839281085285], [1.0, -1.69065929318241, 0.73248077421585]
    b2, a2 = [1.0, -2.0, 1.0], [1.0, -1.99004745483398, 0.99007225036621]
    y = lfilter(b2, a2, lfilter(b1, a1, x, axis=0), axis=0)
    bloco, passo = int(0.4 * SR), int(0.1 * SR)
    energias = np.array([np.mean(y[i:i + bloco] ** 2, axis=0).sum() for i in range(0, len(y) - bloco, passo)])
    nivel = -0.691 + 10 * np.log10(np.maximum(energias, 1e-12))
    energias = energias[nivel > -70]
    relativo = -0.691 + 10 * np.log10(energias.mean()) - 10
    nivel = -0.691 + 10 * np.log10(np.maximum(energias, 1e-12))
    return -0.691 + 10 * np.log10(energias[nivel > relativo].mean())


def limitar(x, teto):
    """Limitador com antecipação: o ganho começa a baixar 4 ms antes do pico, em rampa, e volta em ~70 ms. Só o
    volume muda (nada de recorte). Só percorre os trechos em que há redução."""
    antecipa, soltura = 0.004, 0.070
    alvo = np.minimum(1.0, teto / np.maximum(np.abs(x).max(axis=1), 1e-9))
    L = int(antecipa * SR)
    h = minimum_filter1d(alvo, size=2 * L + 1, mode="nearest")
    a = np.exp(-1 / (soltura * SR))
    r = np.ones_like(h)
    reduz = np.cumsum(h < 1)
    K = int(soltura * SR * 8)
    perto = reduz - np.concatenate([np.zeros(K, dtype=reduz.dtype), reduz[:-K]]) > 0
    g = 1.0
    for i in np.flatnonzero(perto):
        v = h[i]
        g = v if v < g else v + (g - v) * a
        r[i] = g
    c = np.concatenate([[0.0], np.cumsum(r)])
    i = np.arange(len(r))
    ini = np.maximum(i - L, 0)
    ganho = (c[i + 1] - c[ini]) / (i + 1 - ini)
    return x * ganho[:, None], -20 * np.log10(ganho.min())


# nível e quanto de sala (reverberação) em cada pista
NIVEIS = {"zabumba": (0.80, 0.04), "bacalhau": (0.85, 0.09), "triangulo": (0.45, 0.08), "pandeiro": (0.36, 0.08),
          "baixo": (0.80, 0.03),
          "viola": (0.27, 0.09), "sanfona": (0.31, 0.12), "fole": (0.30, 0.12), "pifano": (0.62, 0.15)}


# Vales na viola (Hz, dB, Q): em volta de 3 kHz, para não arder (o brilho de 5 kHz para cima fica); em 1,3 kHz,
# para abrir espaço para a melodia nos médios
VIOLA_VALES = ((3100.0, -6.0, 0.8), (1300.0, -3.0, 0.7))
BASE = ("zabumba", "bacalhau", "triangulo", "pandeiro", "baixo", "viola")       # quem bate junto
BASE_TETO = 18.5                 # dB acima do volume médio da base em que o barramento dela satura
RESPIRO_DB = 2.5                 # quanto o respiro (compassos 14 a 16) sobe na mesa
FOLGA = 11.3                     # dB entre o volume (LUFS) e o pico que o limitador deixa passar


def arredondar(base):
    """Saturação suave do barramento da base: zabumba, bacalhau, triângulo, pandeiro, baixo e viola batem juntos e
    os picos somados passam muito do volume médio; aqui eles são arredondados (como numa fita), sem tocar na
    melodia."""
    teto = np.sqrt(np.mean(base ** 2)) * 10 ** (BASE_TETO / 20)
    return teto * np.tanh(base / teto)


def mixar(relatorio):
    t = np.arange(int(1.4 * SR)) / SR
    ir = rng.standard_normal((len(t), 2)) * np.exp(-t / 0.16)[:, None]
    ir = filtro(ir, "low", 5500)
    ir[: int(0.004 * SR)] *= 0.2                                 # a sala responde depois do som direto
    ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
    mix, base = np.zeros((N, 2)), np.zeros((N, 2))
    for nome, (nivel, molhado) in NIVEIS.items():
        seco = pistas[nome]
        if nome in ("zabumba", "bacalhau"):                      # picos da percussão arredondados na própria pista
            teto = 0.9 * np.abs(seco).max()
            seco = teto * np.tanh(seco / teto * 1.25) / np.tanh(1.25)
        if nome == "viola":                                      # corpo da viola: duas ressonâncias largas da caixa
            seco = seco + 0.5 * filtro(seco, "band", [170, 260]) + 0.35 * filtro(seco, "band", [380, 520])
            for vale in VIOLA_VALES:
                seco = sino(seco, *vale)
        eco = np.stack([fftconvolve(seco[:, c], ir[:, c])[:N] for c in range(2)], axis=1)
        parcela = nivel * (seco + molhado * eco)
        if relatorio:
            a, b = int(T(6) * SR), int(T(14) * SR)
            print(f"  {nome:10s} RMS no tema {20 * np.log10(np.sqrt(np.mean(parcela[a:b] ** 2)) + 1e-12):6.1f} dB, "
                  f"pico {20 * np.log10(np.abs(parcela).max() + 1e-12):6.1f} dB")
        if nome in BASE:
            base += parcela
        else:
            mix += parcela
    mix += arredondar(base)
    mix = filtro(mix, "high", 42)
    # o respiro (compassos 14 a 16) é tocado leve, mas não pode murchar na cena das fichas: sobe na mesa
    sobe = np.interp(np.arange(N) / SR, [T(14) - 0.2, T(14) + 0.2, T(17) - 0.2, T(17) + 0.2],
                     [0.0, RESPIRO_DB, RESPIRO_DB, 0.0])
    mix *= (10 ** (sobe / 20))[:, None]
    # fim: o último acorde morre sozinho; rampa final para chegar ao silêncio antes de 75,0 s
    ini, fim = int((DUR - 1.1) * SR), int((DUR - 0.2) * SR)
    mix[ini:fim] *= (0.5 + 0.5 * np.cos(np.pi * np.arange(fim - ini) / (fim - ini)))[:, None]
    mix[fim:] = 0.0
    # picos: até FOLGA dB acima do volume. A mixagem do filme leva tudo a -15 LUFS com teto de -3 dBTP (12 dB de
    # folga, medidos no pico real, entre as amostras): com 11,3 aqui, sobra menos de 1 dB para o limitador dela
    for _ in range(2):
        mix, tirou = limitar(mix, 10 ** ((lufs(mix) + FOLGA) / 20))
        if relatorio:
            print(f"  limitador tirou até {tirou:.1f} dB")
    mix *= 10 ** (-3 / 20) / np.abs(mix).max()
    return mix


if __name__ == "__main__":
    compor()
    mix = mixar("--relatorio" in sys.argv)
    pcm = (np.clip(mix, -1, 1) * 32767).astype("<i2")
    with wave.open(str(aqui / "trilha.wav"), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    print("trilha.wav", DUR, "s")
    if "--notas" in sys.argv:
        notas.sort(key=lambda e: (e["t"], e["parte"], e["midi"]))
        (aqui / "notas.json").write_text(json.dumps(notas, ensure_ascii=False), encoding="utf-8")
        print("notas.json", len(notas), "notas")
