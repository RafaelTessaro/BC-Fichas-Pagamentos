"""Trilha original da prévia (sintetizada aqui, sem amostras de terceiros): pop eletrônico alegre e tropical, 120 BPM.

Ré maior. Bumbo nos quatro tempos, caixa com palmas nos tempos 2 e 4, chimbal aberto (discreto) no contratempo e
ganzá em semicolcheias; baixo curto que salta de oitava; acordes em "pluck" no ritmo 3-3-2, que "respiram" um pouco a
cada batida do bumbo; a melodia principal é de marimba (nas voltas do tema, com segunda voz em terças) e, na parte do
celular, a flauta responde a cada chamada da marimba. Agogô (frase de samba) e tamborim dão o toque brasileiro.
Bateria, baixo e acordes têm a folga de tempo e de força de quem toca (sorteio à parte).
Na mixagem: sala curta (resposta fixa, com sorteio próprio), passa-altas de fase zero e, antes do limitador, o corpo
do bumbo cede um pouco onde a soma passaria do teto.

Forma (o compasso n começa em GRADE + 2n segundos):
  entrada 0-5 (já com a melodia; subida e breque no compasso 5) | tema 6-13, banda inteira, no toque em "Abrir caixa"
  | respiro 14-17 (as fichas aparecem) | tema de volta 18-21, no toque em "Sangria" | parte do celular 22-29 (marimba
  chama, flauta responde; a flauta toca lá-mi junto do bipe do "Atualizar") | tema com tudo 30-33 | final 34-36
  (acentos quando entram o WhatsApp e o site; último acorde em momentos.acorde_final).

Quem roda este arquivo é o audio/trilha.py (python audio/trilha.py [--notas]), quando o campo "trilha" do roteiro.json
é "eletronico". Lê audio/eventos.json e grava audio/trilha.wav (48 kHz, estéreo, 16 bits, pico em -3 dBFS); com
--notas grava também audio/notas.json (baixo, acordes, melodia, segunda voz e flauta, com o tempo nominal da grade)."""
import json
import sys
import wave
from functools import lru_cache
from pathlib import Path

import numpy as np
from scipy.ndimage import maximum_filter1d, uniform_filter1d
from scipy.signal import butter, fftconvolve, sosfilt, sosfiltfilt

aqui = Path(__file__).resolve().parent.parent      # a pasta audio/
linha = json.loads((aqui / "eventos.json").read_text(encoding="utf-8"))
SR = 48000
DUR = linha["duracao"]
BPM = linha["bpm"]
COMP = 4 * 60 / BPM
SEMI = COMP / 16
GRADE = linha["grade"]
MOM = linha["momentos"]
N = int(DUR * SR)
rng = np.random.default_rng(2026)
humano = np.random.default_rng(7)        # a mão de quem toca tem um sorteio à parte: mexer nela não muda o resto

PISTAS = ("bumbo", "estalo", "caixa", "palmas", "chimbal", "ganza", "agogo", "tamborim", "prato", "baixo", "acordes",
          "marimba", "flauta")
pistas = {nome: np.zeros((N, 2), dtype=np.float64) for nome in PISTAS}
notas = []                       # eventos com altura definida (para o notas.json)
batidas_do_bumbo = []            # tempos do bumbo: os acordes e o baixo "respiram" com ele


def hz(midi):
    return 440.0 * 2 ** ((midi - 69) / 12)


def tempo(n, passo=0.0):
    """Segundo em que cai a semicolcheia `passo` (0 a 15) do compasso n."""
    return GRADE + n * COMP + passo * SEMI


def no_balanco(n, passo):
    """Segundo em que a semicolcheia cai com o balanço: as ímpares saem um nada atrasadas."""
    return tempo(n, passo) + (BALANCO if passo % 2 else 0.0)


def toque(pista, n, passo, balanco=False):
    """Segundo em que a mão toca de verdade: a grade (ou o balanço) mais a folga de tempo de quem toca."""
    return (no_balanco(n, passo) if balanco else tempo(n, passo)) + humano.normal(0.0, FOLGA[pista])


def mao(pista):
    """Quanto a força de um toque varia de uma vez para a outra."""
    return humano.uniform(*MAO[pista])


def colocar(pista, t, sinal, pan=0.0):
    i = int(round(t * SR))
    if i >= N:
        return
    sinal = sinal[: N - i]
    if sinal.ndim == 1:
        esquerda, direita = np.cos((pan + 1) * np.pi / 4), np.sin((pan + 1) * np.pi / 4)
        pistas[pista][i:i + len(sinal), 0] += sinal * esquerda
        pistas[pista][i:i + len(sinal), 1] += sinal * direita
    else:
        pistas[pista][i:i + len(sinal)] += sinal


def anotar(parte, n, passo, midi, dur, vel):
    notas.append({"parte": parte, "t": round(tempo(n, passo), 4), "midi": int(midi), "dur": round(dur * SEMI, 4),
                  "vel": round(float(vel), 2)})


def faixa(x, tipo, f, ordem=2):
    return sosfilt(butter(ordem, f, tipo, fs=SR, output="sos"), x, axis=0)


def borda(y, entra_ms, sai_ms):
    """Rampas de meio cosseno no começo e no fim: nenhuma nota começa nem termina em degrau (sem estalos)."""
    a, b = max(2, int(entra_ms * SR / 1000)), max(2, int(sai_ms * SR / 1000))
    y = y.copy()
    y[:a] *= 0.5 - 0.5 * np.cos(np.pi * np.arange(a) / a)
    y[-b:] *= 0.5 + 0.5 * np.cos(np.pi * np.arange(b) / b)
    return y


# ---------------------------------------------------------------------------------------------- instrumentos
def bumbo(vel):
    """O corpo do bumbo (o estalo do batedor vai em pista à parte: na mixagem só o corpo cede aos outros)."""
    t = np.arange(int(0.26 * SR)) / SR
    f = 57 + 118 * np.exp(-t / 0.020)                      # de ~175 Hz para 57 Hz em poucas dezenas de ms
    corpo = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / 0.072)
    corpo = np.tanh(2.0 * corpo) / np.tanh(2.0)            # harmônicos: o bumbo existe em alto-falante pequeno
    return vel * borda(corpo, 1.2, 12)


def estalo(vel):
    """O estalo do batedor no bumbo (1,2 a 4,5 kHz, 3 ms): o ataque do bumbo na faixa que o celular toca."""
    t = np.arange(int(0.03 * SR)) / SR
    return vel * borda(faixa(rng.standard_normal(len(t)), "band", [1200, 4500]) * np.exp(-t / 0.003), 1.2, 12)


def caixa(vel):
    t = np.arange(int(0.20 * SR)) / SR
    corpo = np.sin(2 * np.pi * (185 + 60 * np.exp(-t / 0.012)) * t) * np.exp(-t / 0.045)
    # a esteira vai até 6,5 kHz: fica na faixa que o celular toca e põe menos chiado acima de 5 kHz
    esteira = faixa(rng.standard_normal(len(t)), "band", [1300, 6500]) * np.exp(-t / 0.055)
    return vel * borda(0.55 * corpo + 0.6 * esteira, 1.0, 15)


def palmas(vel):
    """Três "pessoas" batendo palmas (estéreo, só por posição): cada uma com três rajadas curtas de ruído na faixa
    do "oco" da mão e uma cauda de ~25 ms."""
    n = int(0.15 * SR)
    t = np.arange(n) / SR
    saida = np.zeros((n, 2))
    for pan, f0 in ((-0.45, 1050), (0.05, 1250), (0.5, 1480)):
        bruto = rng.standard_normal(n)
        # (a parte aguda, até 6,5 kHz, entra a 28 %: com as palmas altas é ela que pesaria acima de 5 kHz)
        ruido = faixa(bruto, "band", [f0 * 0.8, f0 * 1.9]) + 0.28 * faixa(bruto, "band", [f0 * 1.9, 6500])
        env = np.zeros(n)
        t0 = rng.uniform(0.0, 0.003)
        for k in range(3):
            tk = t0 + k * rng.uniform(0.008, 0.011)
            env += np.where(t >= tk, np.exp(-(t - tk) / 0.0035), 0.0) * (0.7 + 0.15 * k)
        tk = t0 + 3 * 0.0095
        env += np.where(t >= tk, np.exp(-(t - tk) / 0.024), 0.0)
        y = borda(ruido * env, 1.0, 15) * rng.uniform(0.85, 1.0)
        saida[:, 0] += y * np.cos((pan + 1) * np.pi / 4)
        saida[:, 1] += y * np.sin((pan + 1) * np.pi / 4)
    return vel * saida * 0.6


def chimbal(vel):
    t = np.arange(int(0.26 * SR)) / SR
    ruido = faixa(rng.standard_normal(len(t)), "band", [6200, 11500], 3)
    metal = sum(np.sin(2 * np.pi * f * t + p) for f, p in ((6230, 0.3), (7410, 1.1), (8650, 2.0), (9870, 0.7)))
    return vel * borda((ruido + 0.10 * metal) * np.exp(-t / 0.070), 1.5, 25) * 0.5


def ganza(vel):
    """Ganzá: ruído de 4,5 a 10,5 kHz; o grão bate de uma vez (6 ms) e morre depressa, igual nas duas mãos."""
    dur = 0.085
    t = np.arange(int(dur * SR)) / SR
    env = (1 - np.exp(-t / 0.006)) * np.exp(-t / 0.024)
    return vel * faixa(rng.standard_normal(len(t)), "band", [4500, 10500]) * env * np.clip((dur - t) / 0.01, 0, 1)


def agogo(f, vel):
    """Campânula de agogô: a fundamental morre depressa e as parciais inarmônicas dão o som de ferro."""
    t = np.arange(int(0.22 * SR)) / SR
    y = np.zeros(len(t))
    for razao, amp, tau in ((1.0, 1.0, 0.050), (1.52, 0.55, 0.040), (2.34, 0.30, 0.030), (2.93, 0.42, 0.028),
                            (4.07, 0.30, 0.018), (5.31, 0.20, 0.012), (6.77, 0.12, 0.009)):
        y += amp * np.sin(2 * np.pi * f * razao * t + razao) * np.exp(-t / tau)
    batida = faixa(rng.standard_normal(len(t)), "band", [1800, 7000]) * np.exp(-t / 0.0025) * 0.5
    return vel * borda(y + batida, 1.0, 20) * 0.5


def tamborim(vel):
    t = np.arange(int(0.07 * SR)) / SR
    pele = np.sin(2 * np.pi * (930 + 200 * np.exp(-t / 0.004)) * t) * np.exp(-t / 0.011)
    pele += 0.5 * np.sin(2 * np.pi * 1490 * t + 1.0) * np.exp(-t / 0.007)
    estalido = faixa(rng.standard_normal(len(t)), "band", [2200, 9000]) * np.exp(-t / 0.007)
    return vel * borda(0.7 * pele + 0.75 * estalido, 1.0, 8)


@lru_cache(maxsize=None)
def _metal_do_prato(dur):
    """O metal do prato: 260 parciais inarmônicas, as agudas morrendo antes (só ruído soava a jato ou a vidro)."""
    sorteio = np.random.default_rng(3)
    t = np.arange(int(dur * SR)) / SR
    y = np.zeros(len(t))
    for f in np.exp(sorteio.uniform(np.log(350), np.log(12500), 260)):
        tau = 0.50 * (1000 / f) ** 0.35 * sorteio.uniform(0.6, 1.2)
        y += (sorteio.uniform(0.3, 1.0) * (f / 3000) ** 0.35 * np.sin(2 * np.pi * f * t + sorteio.uniform(0, 6.28))
              * np.exp(-t / tau))
    return y / np.abs(y).max()


def prato(vel):
    """Prato de ataque, discreto e só nas entradas de seção: o metal e o estalo da baqueta."""
    dur = 1.1
    t = np.arange(int(dur * SR)) / SR
    baqueta = faixa(rng.standard_normal(len(t)), "band", [2500, 11000]) * np.exp(-t / 0.012) * 0.5
    return vel * (_metal_do_prato(dur) + baqueta) * (1 - np.exp(-t / 0.001)) * np.clip((dur - t) / 0.1, 0, 1)


@lru_cache(maxsize=None)
def _baixo(midi, dur):
    f = hz(midi)
    n = int((dur + 0.05) * SR)
    t = np.arange(n) / SR
    y = np.zeros(n)
    for k in range(1, 13):
        y += (1 / k ** 0.9) * np.exp(-t * (k - 1) / 0.5) * np.sin(2 * np.pi * k * f * t + 0.3 * k)   # o filtro fecha
    y = np.tanh(1.2 * y) / np.tanh(1.2)
    return borda(y * np.exp(-t / 0.35) * np.clip((dur + 0.04 - t) / 0.04, 0, 1), 3.0, 5)


def baixo(midi, dur, vel, curto, solta):
    """Baixo redondo e saltitante: aditivo, notas curtas, com harmônicos acima de 150 Hz (é por eles que o celular
    mostra o baixo). `solta` encurta a nota curta (o dedo que abafa a corda mais cedo ou mais tarde)."""
    return vel * _baixo(midi, round(min(dur, 0.21) * solta if curto else dur, 4))


@lru_cache(maxsize=None)
def _pluck(midi, dur, brilho, decai, variante):
    f0 = hz(midi)
    n = int((dur + 0.30) * SR)
    t = np.arange(n) / SR
    corte = 420 + 5200 * brilho * np.exp(-t / 0.065) + 700 * brilho * np.exp(-t / 0.4)
    # Dois osciladores "soltos", a 2,4 Hz um do outro: a cada nota o segundo começa noutra fase (por isso as
    # variantes), como num sintetizador de verdade; nos dois primeiros harmônicos a diferença é pequena, para o corpo
    # da nota nunca se cancelar. As fases espalhadas entre os harmônicos baixam a crista sem mudar o timbre.
    r = np.random.default_rng(1000 * midi + variante)
    fases = r.uniform(0, 2 * np.pi, 64)
    desvio = r.uniform(-np.pi, np.pi, 64)
    desvio[1:3] *= 0.4
    y = np.zeros(n)
    for j, f in enumerate((f0 - 1.2, f0 + 1.2)):
        for k in range(1, int(9000 // f) + 1):
            # espectro um pouco mais claro que o dente-de-serra, menos graves (o corpo fica com o baixo e a marimba)
            # e o passa-baixas de 2 polos que fecha
            ganho = k ** -0.85 * (k * f) / np.hypot(k * f, 600.0) / np.sqrt(1 + (k * f / corte) ** 4)
            y += 0.5 * ganho * np.sin(2 * np.pi * k * f * t + fases[k] + j * desvio[k])
    return borda(y * np.exp(-t / decai) * np.clip((dur + 0.25 - t) / 0.25, 0, 1), 2.0, 10)


def pluck(midi, dur, vel, brilho, decai):
    """Nota de "pluck": soma de harmônicos (sem serrilhado) com um filtro passa-baixas que fecha depressa, em dois
    osciladores quase em uníssono."""
    return vel * _pluck(midi, round(dur, 4), round(brilho, 1), decai, int(rng.integers(4)))


def marimba(midi, dur, vel):
    """Marimba: parciais 1 : 4 : 10 (as de cima morrem mais depressa), o estalo da baqueta e o tubo ressoador."""
    f = hz(midi)
    tau = 0.28 * (587.0 / f) ** 0.6
    n = int(min(dur + 0.5, 6 * tau + 0.1) * SR)
    t = np.arange(n) / SR
    y = np.sin(2 * np.pi * f * t) * np.exp(-t / tau)
    y += 0.45 * (0.55 + 0.45 * vel) * np.sin(2 * np.pi * 3.98 * f * t + 0.3) * np.exp(-t / (tau * 0.21))
    if 10 * f < 15000:
        y += 0.18 * vel * np.sin(2 * np.pi * 9.9 * f * t + 0.9) * np.exp(-t / (tau * 0.065))
    y += 0.30 * np.sin(2 * np.pi * f * t + 0.4) * (1 - np.exp(-t / 0.012)) * np.exp(-t / (tau * 1.3))
    baqueta = faixa(rng.standard_normal(n), "band", [800, 4500]) * np.exp(-t / 0.0022) * 0.32
    return vel * borda(y + baqueta, 1.3, 30) * 0.7


def flauta(midi, dur, vel, some=0.0):
    """Flauta: senoide com 2.º e 3.º harmônicos fracos, sopro em volta da nota e vibrato que entra depois.
    Com `some` (segundos), a nota vai sumindo aos poucos (a última nota da música)."""
    f = hz(midi)
    n = int((dur + 0.10) * SR)
    t = np.arange(n) / SR
    tarde = np.clip((t - 0.14) / 0.22, 0, 1)
    fase = 2 * np.pi * np.cumsum(f * (1 + 0.0055 * np.sin(2 * np.pi * 5.2 * t) * tarde)) / SR
    y = np.sin(fase) + 0.30 * np.sin(2 * fase + 0.5) + 0.11 * np.sin(3 * fase + 1.0) + 0.04 * np.sin(4 * fase)
    sopro = faixa(rng.standard_normal(n), "band", [f * 0.9, min(f * 3.2, 9000)]) * 0.10 * (1 + 2.5 * np.exp(-t / 0.035))
    ataque = 0.5 - 0.5 * np.cos(np.pi * np.clip(t / 0.045, 0, 1))
    solta = np.clip((dur + 0.09 - t) / 0.09, 0, 1) * (np.exp(-t / some) if some else 1.0)
    tremor = 1 + 0.06 * np.sin(2 * np.pi * 5.2 * t + 1.0) * tarde
    return vel * (y + sopro) * ataque * solta * tremor * 0.5


# ---------------------------------------------------------------------------------------------- a música
# Âncoras do filme (compassos)
C_TEMA = int(round((MOM["toque_abrir"] - GRADE) / COMP))          # 6: a banda entra inteira
C_PULSO = int(round((MOM["toque_sangria"] - GRADE) / COMP))       # 18: o pulso volta cheio
C_FINAL = int(round((MOM["acorde_final"] - GRADE) / COMP))        # 36: último acorde
C_RESPIRO, C_CELULAR, C_VOLTA, C_CARTELA = C_TEMA + 8, C_PULSO + 4, C_FINAL - 6, C_FINAL - 2
if BPM != 120 or (C_TEMA, C_PULSO, C_FINAL) != (6, 18, 36):
    sys.exit("a partitura foi escrita para a grade de 120 BPM do linha.py, com os toques em Abrir caixa e em Sangria e "
             f"o acorde final nos compassos 6, 18 e 36; o eventos.json traz {BPM} BPM e os compassos {C_TEMA}, "
             f"{C_PULSO} e {C_FINAL}")

# cifra -> (fundamental do baixo, vozes do acorde)
CIFRAS = {"D": (38, (62, 66, 69, 74)), "A": (45, (61, 64, 69, 73)), "Bm": (47, (62, 66, 71, 74)),
          "G": (43, (62, 67, 71, 74)), "Em": (40, (64, 67, 71, 76)), "D/F#": (42, (62, 66, 69, 74))}
# harmonia: por compasso, (semicolcheia em que o acorde entra, cifra)
T4 = [[(0, "D")], [(0, "A")], [(0, "Bm")], [(0, "G"), (8, "A")]]
HARMONIA = ([[(0, "D")], [(0, "A")], [(0, "Bm")], [(0, "G")], [(0, "Em")], [(0, "A")]]                    # entrada
            + [[(0, "D")], [(0, "A")], [(0, "Bm")], [(0, "G")], [(0, "D")], [(0, "A")], [(0, "G"), (8, "A")],
               [(0, "D")]]                                                                               # tema
            + [[(0, "G")], [(0, "D/F#")], [(0, "Em")], [(0, "A")]]                                       # respiro
            + T4                                                                                         # tema
            + [[(0, "Bm")], [(0, "G")], [(0, "D")], [(0, "A")], [(0, "D")], [(0, "A")], [(0, "G")], [(0, "A")]]
            + T4                                                                                         # com tudo
            + [[(0, "D"), (6, "G"), (10, "D")], [(0, "G"), (8, "A")], [(0, "D")]])                       # final


def cifra_em(n, passo):
    return [c for p, c in HARMONIA[n] if p <= passo][-1]


# Melodia (marimba): (semicolcheia, nota MIDI, duração em semicolcheias)
M_A1 = [(0, 78, 3), (3, 81, 3), (6, 86, 4), (10, 83, 2), (12, 81, 2), (14, 78, 2)]      # fá# lá ré' - si lá fá#
M_A2 = [(0, 76, 3), (3, 81, 3), (6, 85, 4), (10, 83, 2), (12, 81, 2), (14, 76, 2)]      # mi lá dó#' - si lá mi
M_B = [(0, 83, 3), (3, 83, 3), (6, 81, 2), (8, 78, 3), (11, 78, 3), (14, 74, 2)]        # si si lá fá# fá# ré
M_C = [(0, 86, 3), (3, 79, 3), (6, 83, 6)]                                              # ré' sol si (pergunta)
M_CAD = [(0, 83, 2), (2, 79, 2), (4, 83, 2), (6, 86, 2), (8, 85, 2), (10, 81, 2), (12, 85, 2), (14, 88, 2)]
M_D = [(0, 86, 3), (3, 81, 3), (6, 86, 6)]                                              # ré' lá ré' (resposta)
CORRIDA = [(12, 69, 1), (13, 71, 1), (14, 74, 1), (15, 76, 1)]                          # o breque: lá si ré mi
MELODIA = {
    0: M_A1, 1: M_A2, 2: M_B, 3: M_C,
    4: [(0, 76, 3), (3, 79, 3), (6, 83, 4), (10, 79, 2), (12, 83, 2), (14, 86, 2)],        # a subida: mi sol si...
    5: [(0, 85, 3), (3, 81, 3), (6, 85, 2), (8, 88, 4)] + CORRIDA,                         # ...dó#' lá dó#' mi'

    6: M_A1, 7: M_A2, 8: M_B, 9: M_C, 10: M_A1, 11: M_A2, 12: M_CAD, 13: M_D,
    14: [(0, 83, 3), (3, 86, 3), (6, 83, 2), (8, 79, 4)], 15: [(0, 81, 3), (3, 86, 3), (6, 81, 2), (8, 78, 4)],
    16: [(0, 79, 3), (3, 83, 3), (6, 79, 2), (8, 76, 4)],
    17: [(0, 76, 2), (2, 81, 2), (4, 85, 2), (6, 88, 2)] + CORRIDA,
    18: M_A1, 19: M_A2, 20: M_B, 21: M_CAD,
    22: [(0, 86, 3), (3, 83, 3), (6, 78, 2), (8, 83, 2), (10, 86, 2)],                  # chamadas da marimba
    24: [(0, 78, 3), (3, 81, 3), (6, 78, 2), (8, 86, 2), (10, 81, 2)],
    26: [(0, 81, 3), (3, 86, 3), (6, 81, 2), (8, 78, 2), (10, 81, 2)],
    28: [(0, 79, 3), (3, 83, 3), (6, 79, 2), (8, 86, 2), (10, 83, 2)], 29: CORRIDA,
    30: M_A1, 31: M_A2, 32: M_B, 33: M_CAD,
    34: [(0, 86, 5), (6, 83, 3), (10, 81, 4)], 35: M_CAD, 36: [(0, 86, 8)]}
# Segunda voz (terças e quartas abaixo, sempre notas do acorde nos tempos fortes), nas voltas do tema
S_A1, S_A2, S_B = (74, 78, 81, 78, 78, 74), (73, 76, 81, 79, 76, 73), (78, 78, 78, 74, 74, 71)
SEGUNDA = {18: S_A1, 19: S_A2, 20: S_B, 30: S_A1, 31: S_A2, 32: S_B}         # (a cadência sobe sozinha)
# Flauta na parte do celular: entra no 4.º tempo (a troca de cena) e responde à marimba
FLAUTA = {
    22: [(12, 83, 4)], 23: [(0, 86, 6), (6, 83, 2), (8, 86, 10)],
    24: [(12, 81, 4)], 25: [(0, 85, 6), (6, 83, 2), (8, 81, 10)],
    26: [(12, 81, 4)], 27: [(0, 88, 6), (6, 85, 2), (8, 81, 7)],                       # lá -> mi': o bipe do Atualizar
    28: [(12, 83, 4)], 29: [(0, 85, 4), (4, 88, 7.5)]}
NOTA_NO_BIPE = (26, 12)                                  # o lá da flauta que soa junto da primeira nota do bipe...
FLAUTA_NO_BIPE = 0.6                                     # ...toca mais leve, para o bipe aparecer (as outras: 0.8)
BREQUES = (C_TEMA - 1, C_PULSO - 1, C_VOLTA - 1)         # no 4.º tempo destes compassos a banda para (a corrida)
FIM_DE_FRASE = (3, 9, 13, 25)                            # compassos em que os acordes e o baixo variam a levada
# Em que seções toca cada instrumento que entra e sai
ARRANJO = {"agogo": ("entrada", "respiro", "celular"), "tamborim": ("tema2", "volta"),
           "flauta_dobra": ("volta", "final"), "segunda": ("tema2", "volta"),
           "chimbal": ("tema", "tema2", "celular", "volta"),
           "fantasma": ("tema", "tema2", "celular", "volta")}
FORCA = {"entrada": 0.82, "respiro": 0.85, "celular": 0.95}      # dinâmica das seções mais leves (as outras, 1.0)
GANZA_NO_BREQUE, OITAVA_NO_BREQUE = 0.6, 0.5                     # o que sobra no 4.º tempo dos breques
FIM_ACORDE, FIM_FLAUTA = (16, 0.65), (12, 0.55)                  # último acorde: (duração, tempo de queda em s)
FORCA_SEGUNDA, FLAUTA_DOBRA = 0.50, 0.42                         # segunda voz e flauta que dobra, contra a melodia
# nos acentos da cartela e no último ataque a banda inteira bate junta: palmas e caixa (e os acordes) entram mais leves
BATIDA_NO_FINAL, ACORDE_NO_FINAL = 0.65, 0.80

BATIDA_CAIXA = 0.89                                      # força da caixa nos tempos 2 e 4
# A mão de quem toca (sorteio `humano`; só a força do ganzá vem do sorteio principal)
BALANCO = 0.009                                          # atraso das semicolcheias ímpares (s): ganzá, agogô,
#                                                          tamborim, acordes e baixo
FOLGA = {"bumbo": 0.0015, "caixa": 0.0018, "chimbal": 0.002, "acordes": 0.0015, "baixo": 0.0015}   # desvio do tempo (s)
MAO = {"bumbo": (0.85, 1.06), "caixa": (0.86, 1.08), "chimbal": (0.74, 1.14), "baixo": (0.82, 1.10)}   # força, de-até
ACENTO_CHIMBAL = {2: 0.8, 6: 1.0, 10: 0.8, 14: 1.0}      # o chimbal acentua o contratempo dos tempos 2 e 4
VARIA_GANZA = 0.36                                       # o ganzá varia ±36 % de uma semicolcheia para outra
SOLTA_BAIXO = (0.64, 0.73, 0.82, 0.91, 1.0)              # o baixo abafa a nota curta mais cedo ou mais tarde
ACENTO_GANZA = (0.80, 0.42, 0.55, 1.00)
TRESILLO = ((0, 1.00), (3, 0.72), (6, 0.90), (8, 0.68), (11, 0.78), (14, 0.90))
TRESILLO_FIM = ((0, 1.00), (3, 0.72), (6, 0.90), (10, 0.70), (12, 0.84), (14, 0.90))
# baixo: (semicolcheia, semitons acima da fundamental, duração, intensidade)
BAIXO = ((0, 0, 2.5, 1.00), (3, 0, 2.2, 0.78), (6, 12, 1.5, 0.86), (8, 0, 2.5, 0.94), (11, 7, 2.2, 0.76),
         (14, 12, 1.5, 0.86))
BAIXO_FIM = ((0, 0, 2.5, 1.00), (3, 0, 2.2, 0.78), (6, 12, 1.5, 0.86), (8, 0, 2.0, 0.94), (10, 7, 1.6, 0.78),
             (12, 12, 1.6, 0.86), (14, 7, 1.6, 0.82))
CLAVE = ((0, 1), (3, 0), (6, 1), (8, 1), (10, 0), (12, 1), (15, 0))      # agogô: frase de samba (1 = campânula aguda)
TELECO = (0, 2, 4, 5, 7, 9, 11, 13, 14)


def secao(n):
    if n < C_TEMA:
        return "entrada"
    if n < C_RESPIRO:
        return "tema"
    if n < C_PULSO:
        return "respiro"
    if n < C_CELULAR:
        return "tema2"
    if n < C_VOLTA:
        return "celular"
    if n < C_CARTELA:
        return "volta"
    return "final"


def toca_ganza(n, passo, vel):
    colocar("ganza", no_balanco(n, passo), ganza(vel), pan=-0.35)


def toca_bumbo(n, passo, vel):
    quando, forca = toque("bumbo", n, passo), vel * mao("bumbo")
    colocar("bumbo", quando, bumbo(forca))
    colocar("estalo", quando, estalo(forca))
    batidas_do_bumbo.append(quando)


def acorde(n, passo, dur, vel, brilho, decai=0.20):
    vozes = CIFRAS[cifra_em(n, passo)][1]
    quando = toque("acordes", n, passo, balanco=True)
    for k, m in enumerate(vozes):
        pan = (k / (len(vozes) - 1) - 0.5) * 0.8
        nota = pluck(m, dur * SEMI, vel * (1.0 if k else 1.1), brilho, decai)
        colocar("acordes", quando + 0.002 * k, nota, pan)
        anotar("acordes", n, passo, m, dur, vel)


def rufo(n, passos, de, ate):
    """Rufo de caixa em crescendo (virada)."""
    for k, p in enumerate(passos):
        v = de + (ate - de) * (k / max(1, len(passos) - 1)) ** 1.4
        colocar("caixa", toque("caixa", n, p), caixa(v * (1.0 if p % 4 == 0 else 0.82) * rng.uniform(0.95, 1.05)),
                pan=0.05)


def compor():
    # -------- anacruse: o filme começa com som (três notas da marimba e o ganzá chegando)
    for k, m in ((-3, 71), (-2, 74), (-1, 76)):
        colocar("marimba", tempo(0, k), marimba(m, 1.0 * SEMI, 0.62 + 0.1 * (k + 3)))
        anotar("melodia", 0, k, m, 1, 0.62 + 0.1 * (k + 3))
        toca_ganza(0, k, 0.5 + 0.12 * (k + 3))
    colocar("ganza", 0.012, ganza(0.4), pan=-0.35)

    for n in range(C_FINAL + 1):
        s = secao(n)
        breque = n in BREQUES
        ate = 12 if breque else 16                      # no breque, a banda para no 4.º tempo: ficam a corrida da
        #                                                 marimba, a chamada do tamborim e o ganzá, baixinho
        ultimo = n == C_FINAL
        forca = FORCA.get(s, 1.0)

        # ---------------- bumbo nos quatro tempos (no respiro, só no 1.º e no 3.º)
        if ultimo:
            bumbos = [(0, 1.0)]
        elif n == C_CARTELA:
            bumbos = [(0, 1.0), (6, 0.95), (10, 0.95)]
        elif s == "respiro" and n < C_PULSO - 1:
            bumbos = [(0, 0.85), (8, 0.8)]
        else:
            bumbos = [(p, (0.86 if s == "entrada" else 1.0) * v)
                      for p, v in ((0, 1.0), (4, 0.95), (8, 0.98), (12, 0.95)) if p < ate]
        for p, v in bumbos:
            toca_bumbo(n, p, v)

        # ---------------- caixa nos tempos 2 e 4, com as palmas por cima
        if ultimo:
            batidas = [(0, 1.0)]
        elif n == C_CARTELA:
            batidas = [(0, 1.0), (6, 0.9), (10, 0.95)]
        elif n < 2:
            batidas = []
        else:
            batidas = [(p, forca * v) for p, v in ((4, 1.0), (12, 0.96)) if p < ate]
            if n in (C_TEMA + 3, C_CELULAR - 1):                         # pequenas viradas no fim das frases
                batidas += [(14, 0.5), (15, 0.7)]
            if n == C_RESPIRO - 1:
                batidas += [(11, 0.5), (14, 0.6), (15, 0.75)]
        for p, v in batidas:
            if n in (C_CARTELA, C_FINAL):
                v *= BATIDA_NO_FINAL
            colocar("palmas", tempo(n, p) + rng.uniform(0, 0.003), palmas(v * rng.uniform(0.94, 1.04)))
            colocar("caixa", toque("caixa", n, p), caixa(BATIDA_CAIXA * v * mao("caixa")), pan=0.05)
        if s in ARRANJO["fantasma"] and not breque:                      # nota fantasma da caixa
            colocar("caixa", toque("caixa", n, 15 if n % 2 else 7) + 0.004, caixa(0.13 * rng.uniform(0.85, 1.15)),
                    pan=0.05)

        # ---------------- viradas
        if n == C_TEMA - 2:
            rufo(n, range(8, 16, 2), 0.18, 0.40)
        elif n == C_TEMA - 1:
            rufo(n, range(0, 12), 0.40, 0.95)
        elif n == C_PULSO - 1:
            rufo(n, range(6, 12), 0.35, 0.9)
        elif n == C_VOLTA - 1:
            rufo(n, (4, 6, 7, 8, 9, 10, 11), 0.4, 0.95)
        elif n in (C_CELULAR - 1, C_CARTELA - 1, C_CARTELA):
            rufo(n, (13, 14, 15), 0.5, 0.85)
        elif n == C_FINAL - 1:
            rufo(n, range(8, 16), 0.3, 0.95)

        # ---------------- chimbal aberto no contratempo
        if s in ARRANJO["chimbal"] or n in (C_TEMA - 2, C_TEMA - 1, C_PULSO - 1, C_FINAL - 1):
            for p in (2, 6, 10, 14):
                if p < ate:
                    colocar("chimbal", toque("chimbal", n, p),
                            chimbal(forca * ACENTO_CHIMBAL[p] * rng.uniform(0.9, 1.05) * mao("chimbal")), pan=0.3)

        # ---------------- ganzá em semicolcheias, no balanço; no breque, mais baixo
        if not ultimo:
            for p in range(16):
                toca_ganza(n, p, forca * ACENTO_GANZA[p % 4] * rng.uniform(1 - VARIA_GANZA, 1 + VARIA_GANZA)
                           * (GANZA_NO_BREQUE if p >= ate else 1.0))

        # ---------------- agogô (frase de samba) nas partes leves; tamborim (teleco-teco) nas voltas do tema; os
        #                  dois no mesmo balanço do ganzá
        if s in ARRANJO["agogo"]:
            for p, aguda in CLAVE:
                if p < (ate if not breque else 8):
                    f = hz(81) if aguda ^ (n % 2) else hz(76)
                    colocar("agogo", no_balanco(n, p),
                            agogo(f, (0.9 if p in (0, 12) else 0.75) * rng.uniform(0.9, 1.05)), pan=0.4)
        if s in ARRANJO["tamborim"] or n == C_FINAL - 1:
            for p in TELECO:
                colocar("tamborim", no_balanco(n, p),
                        tamborim((0.95 if p in (0, 5, 11) else 0.66) * rng.uniform(0.9, 1.06)), pan=-0.4)
        if breque:                                                       # no breque, o tamborim chama a volta
            for p in (12, 13, 14, 15):
                colocar("tamborim", tempo(n, p), tamborim(0.6 + 0.12 * (p - 12)), pan=-0.4)

        # ---------------- prato nas entradas
        entrada = {C_TEMA: 0.8, C_PULSO: 0.95, C_VOLTA: 0.9, C_CARTELA: 0.6, C_FINAL: 0.95, C_RESPIRO: 0.35,
                   C_CELULAR: 0.4}.get(n)
        if entrada:
            colocar("prato", tempo(n), prato(entrada), pan=0.15)

        # ---------------- baixo
        if ultimo:
            padrao = ((0, 0, 9, 1.0),)
        elif n == C_CARTELA:
            padrao = ((0, 0, 5, 1.0), (6, 0, 3.5, 0.9), (10, 0, 5, 0.95))
        elif n < 2:
            padrao = ()
        elif s == "respiro" and n < C_PULSO - 1:
            padrao = ((0, 0, 6, 0.86), (8, 0, 5, 0.76), (14, 12, 1.5, 0.6))
        else:
            padrao = BAIXO_FIM if n in FIM_DE_FRASE else BAIXO
        for p, salto, d, v in padrao:
            if p < ate:
                m = CIFRAS[cifra_em(n, p)][0] + salto
                quando = toque("baixo", n, p, balanco=True)
                colocar("baixo", quando, baixo(m, d * SEMI, v * forca ** 0.5 * mao("baixo"), curto=d < 3,
                                               solta=humano.choice(SOLTA_BAIXO)))
                anotar("baixo", n, p, m, d, v)

        # ---------------- acordes (pluck) no 3-3-2
        if ultimo:
            acorde(n, 0, FIM_ACORDE[0], ACORDE_NO_FINAL, 1.2, decai=FIM_ACORDE[1])
        elif n == C_CARTELA:
            for p in (0, 6, 10):
                acorde(n, p, 3.0, ACORDE_NO_FINAL, 1.2, decai=0.30)
        else:
            for p, v in (TRESILLO_FIM if n in FIM_DE_FRASE else TRESILLO):
                if p < ate:
                    v2 = forca * v * rng.uniform(0.95, 1.04)
                    acorde(n, p, 1.7, v2, 0.7 + 0.4 * v * (0.85 if s in ("entrada", "respiro") else 1.0))

        # ---------------- melodia: marimba (nas voltas do tema, com a segunda voz)
        for k, (p, m, d) in enumerate(MELODIA.get(n, ())):
            acento = 1.0 if p in (0, 6) else 0.9 if p % 4 == 0 else 0.84
            if breque and p >= 12:
                acento = 0.8 + 0.07 * (p - 12)
            if n in (C_TEMA - 2, C_TEMA - 1) and p < 12:
                acento *= 0.72 + 0.28 * ((n - C_TEMA + 2) * 16 + p) / 28            # a subida da entrada
            v = forca * acento * rng.uniform(0.95, 1.04)
            tt = tempo(n, p) + rng.uniform(0.0, 0.004)
            colocar("marimba", tt, marimba(m, d * SEMI, v))
            anotar("melodia", n, p, m, d, v)
            if breque and p >= 12:                                         # a corrida do breque, em oitavas
                colocar("marimba", tt, marimba(m - 12, d * SEMI, OITAVA_NO_BREQUE * v))
            if n in SEGUNDA and s in ARRANJO["segunda"]:
                colocar("marimba", tt + 0.003, marimba(SEGUNDA[n][k], d * SEMI, FORCA_SEGUNDA * v), pan=0.2)
                anotar("melodia2", n, p, SEGUNDA[n][k], d, FORCA_SEGUNDA * v)
            if ultimo or n == C_CARTELA:                                   # acordes de marimba no final
                for outra in ((78, 81) if cifra_em(n, p) == "D" else (79,)):
                    outra = 74 if outra == m else outra                    # a melodia já é o lá: entra o ré de baixo
                    colocar("marimba", tt + 0.004, marimba(outra, d * SEMI, 0.6 * v))
                    anotar("melodia2", n, p, outra, d, 0.6 * v)

        # ---------------- flauta: responde à marimba na parte do celular; dobra a melodia na volta e no final
        for p, m, d in FLAUTA.get(n, ()):
            v = FLAUTA_NO_BIPE if (n, p) == NOTA_NO_BIPE else 0.9 if p == 0 else 0.8
            colocar("flauta", tempo(n, p), flauta(m, d * SEMI * 0.97, v), pan=-0.2)
            anotar("flauta", n, p, m, d, v)
        if s in ARRANJO["flauta_dobra"]:
            for p, m, d in MELODIA.get(n, ()):
                if ultimo:
                    nota = flauta(m, FIM_FLAUTA[0] * SEMI, FLAUTA_DOBRA, some=FIM_FLAUTA[1])
                else:
                    nota = flauta(m, d * SEMI * (0.9 if d > 2 else 0.8), FLAUTA_DOBRA)
                colocar("flauta", tempo(n, p), nota, pan=-0.2)
                anotar("flauta", n, p, m, FIM_FLAUTA[0] if ultimo else d, FLAUTA_DOBRA)


# ---------------------------------------------------------------------------------------------- mixagem
NIVEIS = {"bumbo": 0.95, "estalo": 0.52, "caixa": 0.90, "palmas": 1.60, "chimbal": 0.32, "ganza": 0.30, "agogo": 0.22,
          "tamborim": 0.22, "prato": 0.30, "baixo": 0.50, "acordes": 0.46, "marimba": 0.66, "flauta": 0.40}
SALA = {"caixa": 0.14, "palmas": 0.16, "agogo": 0.14, "tamborim": 0.10, "acordes": 0.20, "marimba": 0.24,
        "flauta": 0.30, "chimbal": 0.05, "prato": 0.10}
LARGURA_SALA = 0.7                                    # a sala é mais estreita que os instrumentos (1.0 = inteira)
SEMENTE_DA_SALA = 1213                                # sorteio próprio da sala: não colore as notas da melodia
RESPIRA = {"baixo": 0.30, "acordes": 0.20}            # quanto cada pista abaixa a cada batida do bumbo
CRISTA_ACORDES = 15.0                                 # os acordes entram com os picos aparados (dB sobre o volume)
PASSA_ALTAS = 30.0                                    # a soma não leva nada abaixo disto (Hz)
PRATELEIRA_DB = 2.0                                   # agudos da soma (acima de 2,5 kHz): presença no celular
TETO_DB = 14.0                                        # teto do limitador, em dB acima do volume do tema (6 a 13)
ANTECIPA = 0.005                                      # o bumbo que cede e o limitador descem 5 ms antes do pico (s)
CEDE_BUMBO = 3.0                                      # antes do limitador, só o corpo do bumbo abaixa (até, dB)
VOLTA_BUMBO = 150.0                                   # ...e volta depressa, para o corpo dele não sumir (dB/s)
VOLTA_LIMITADOR = 60.0                                # o ganho do limitador geral volta a 60 dB/s


def prateleira(x, f0, ganho_db):
    """Prateleira de agudos (biquad): sobe ou desce tudo acima de f0."""
    A, w0 = 10 ** (ganho_db / 40), 2 * np.pi * f0 / SR
    alfa, c = np.sin(w0) / 2 * np.sqrt(2), np.cos(w0)
    r = 2 * np.sqrt(A) * alfa
    b = np.array([A * ((A + 1) + (A - 1) * c + r), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - r)])
    a = np.array([(A + 1) - (A - 1) * c + r, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - r])
    return sosfilt(np.concatenate([b / a[0], a / a[0]])[None, :], x, axis=0)


def passa_altas(x):
    """Passa-altas da soma, de fase zero (ida e volta). O filtro comum girava a fase dos graves e entortava as ondas
    achatadas do bumbo e do baixo: o pico subia sem o volume subir (1,6 dB no bumbo, até 4,8 dB numa nota do baixo),
    e o limitador tinha de aparar."""
    return sosfiltfilt(butter(2, PASSA_ALTAS, "high", fs=SR, output="sos"), x, axis=0)


def rampas(falta, antecipa, volta_db_s):
    """Quanto é preciso baixar (dB, amostra a amostra) vira um ganho sem degraus: desce em rampa nos `antecipa`
    segundos antes de cada pico e volta em rampa (dB por segundo)."""
    L = int(antecipa * SR)
    falta = maximum_filter1d(falta, size=2 * L + 1, mode="nearest")
    i = np.arange(len(falta)) * (volta_db_s / SR)
    falta = np.maximum.accumulate(falta + i) - i
    return uniform_filter1d(falta, size=L + 1, mode="nearest")


def limitar(x, teto, antecipa, volta_db_s):
    """Limitador com antecipação, sem recorte: o ganho desce em rampa nos `antecipa` segundos antes de cada pico e
    volta em rampa (dB por segundo). É o que segura a crista da trilha para a mixagem do filme não ter de esmagar cada
    batida."""
    falta = rampas(np.maximum(0.0, 20 * np.log10(np.maximum(np.abs(x).max(axis=1), 1e-9) / teto)), antecipa, volta_db_s)
    return x * (10 ** (-falta / 20))[:, None], float(falta.max())


def ceder(resto, quem, teto, ate_db, volta_db_s):
    """Onde a soma passaria do teto, quem abaixa é só `quem` (o corpo do bumbo), no máximo `ate_db`: o resto da
    música não mexe. Quase todo pico do limitador é o corpo do bumbo por baixo da melodia e dos acordes; no celular
    esse corpo quase não aparece, e era ele que fazia a música toda afundar a cada batida. Devolve `quem` com o
    ganho aplicado e o quanto ele cedeu (dB, amostra a amostra)."""
    soma = resto + quem
    canal = np.abs(soma).argmax(axis=1)
    linhas = np.arange(len(soma))
    pico = soma[linhas, canal]
    dele = quem[linhas, canal] * np.sign(pico)
    sobra = np.maximum(0.0, np.abs(pico) - teto)
    # só conta onde o bumbo empurra a soma para o mesmo lado do pico (senão, baixá-lo aumentaria o pico)
    fica = np.where(dele > 0, np.clip(1 - sobra / np.maximum(dele, 1e-9), 10 ** (-ate_db / 20), 1.0), 1.0)
    falta = rampas(-20 * np.log10(fica), ANTECIPA, volta_db_s)
    return quem * (10 ** (-falta / 20))[:, None], falta


def mixar():
    # o "respiro" com o bumbo: uma queda curta de volume em cada batida (sem exagero)
    queda = np.zeros(N)
    t = np.arange(int(0.45 * SR)) / SR
    forma = (1 - np.exp(-t / 0.004)) * np.exp(-t / 0.085)
    for tb in batidas_do_bumbo:
        i = int(round(tb * SR))
        queda[i:i + len(forma)] = np.maximum(queda[i:i + len(forma)], forma[: N - i])
    mix = np.zeros((N, 2))
    mandada = np.zeros((N, 2))
    a, b = int(tempo(C_TEMA) * SR), int(tempo(C_RESPIRO) * SR)
    for nome in PISTAS:
        seco = pistas[nome] * NIVEIS[nome]
        if nome == "bumbo":                               # o corpo do bumbo entra depois (ele cede aos outros)
            so_bumbo = seco
            continue
        if nome in RESPIRA:
            seco = seco * (1 - RESPIRA[nome] * queda)[:, None]
        if nome == "acordes":
            seco, _ = limitar(seco, np.sqrt(np.mean(seco[a:b] ** 2)) * 10 ** (CRISTA_ACORDES / 20), 0.003, 300.0)
        mix += seco
        if nome in SALA:
            mandada += seco * SALA[nome]
    # sala curta (resposta diferente em cada canal), sem graves. O sorteio é só dela, para a resposta não mudar com a
    # música: esta trata por igual as doze alturas da melodia (com outra, a sala chegava a tirar 5 dB do ré agudo)
    t = np.arange(int(1.2 * SR)) / SR
    ir = np.random.default_rng(SEMENTE_DA_SALA).standard_normal((len(t), 2)) * np.exp(-t / 0.19)[:, None]
    ir = faixa(faixa(ir, "low", 6000), "high", 300)
    ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
    # a sala fica mais estreita que os instrumentos: a parte igual nos dois canais (a que o alto-falante único do
    # celular toca) não muda; a diferença entre eles, que some na soma dos canais, entra só com LARGURA_SALA
    meio, lado = (ir[:, :1] + ir[:, 1:]) / 2, (ir[:, :1] - ir[:, 1:]) / 2
    ir = np.hstack([meio + LARGURA_SALA * lado, meio - LARGURA_SALA * lado])
    mix += np.stack([fftconvolve(mandada[:, c], ir[:, c])[:N] for c in range(2)], axis=1)
    mix = prateleira(passa_altas(mix), 2500, PRATELEIRA_DB)
    so_bumbo = prateleira(passa_altas(so_bumbo), 2500, PRATELEIRA_DB)
    # crista sob controle: o teto fica TETO_DB acima do volume do tema; primeiro cede o bumbo, depois o limitador
    teto = np.sqrt(np.mean((mix + so_bumbo)[a:b] ** 2)) * 10 ** (TETO_DB / 20)
    so_bumbo, cedeu = ceder(mix, so_bumbo, teto, CEDE_BUMBO, VOLTA_BUMBO)
    vezes = int((np.diff((cedeu > 1.0).astype(int)) == 1).sum())
    tempo_acima = (cedeu > 1.0).sum() / SR
    print(f"o bumbo cedeu até {cedeu.max():.2f} dB (passou de 1 dB {vezes} vezes, {tempo_acima:.2f} s somados)")
    mix, tirou = limitar(mix + so_bumbo, teto, ANTECIPA, VOLTA_LIMITADOR)
    print(f"limitador da trilha: tirou até {tirou:.2f} dB")
    fim = int((DUR - 0.25) * SR)
    mix[fim:] *= np.linspace(1, 0, N - fim)[:, None]
    mix *= 10 ** (-3 / 20) / np.abs(mix).max()
    return mix


def gravar(mix):
    pcm = (np.clip(mix, -1, 1) * 32767).astype("<i2")
    with wave.open(str(aqui / "trilha.wav"), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    print("trilha.wav", DUR, "s")


if __name__ == "__main__":
    compor()
    gravar(mixar())
    if "--notas" in sys.argv:
        notas.sort(key=lambda e: (e["t"], e["parte"], e["midi"]))
        (aqui / "notas.json").write_text(json.dumps(notas, ensure_ascii=False, indent=0), encoding="utf-8")
        print("notas.json", len(notas), "eventos")
