"""Trilha original da prévia (sintetizada aqui, sem amostras de terceiros): instrumental brasileiro, 110 BPM.

Baixo elétrico sincopado, aro de caixa seco, ganzá discreto e acordes curtos de teclado (tipo piano elétrico).
O timbre é pensado para a trilha tocar sozinha, inclusive em alto-falante de celular: o teclado tem brilho, o baixo
tem harmônicos (em caixa pequena é por eles que se ouve o baixo) e o ganzá não passa de 11 kHz (sem chiado).
Começa leve, já no primeiro quadro (o filme pode sair sem locução: a trilha não deixa buraco), o baixo entra no
toque em "Abrir caixa", a percussão recua quando as fichas aparecem (ficam os acordes longos, o baixo e o ganzá
baixinho), o pulso volta na sangria e termina com uma cadência curta quando aparece o WhatsApp.
Grava audio/trilha.wav (48 kHz, estéreo)."""
import json
from pathlib import Path

import numpy as np
from scipy.signal import butter, fftconvolve, sosfilt

aqui = Path(__file__).resolve().parent
linha = json.loads((aqui / "eventos.json").read_text(encoding="utf-8"))
SR = 48000
DUR = linha["duracao"]
BPM = linha["bpm"]
COMP = 4 * 60 / BPM
SEMI = COMP / 16
GRADE = linha["grade"]
rng = np.random.default_rng(7)

N = int(DUR * SR)
pistas = {nome: np.zeros((N, 2), dtype=np.float64) for nome in ("baixo", "teclado", "aro", "ganza")}


def hz(midi):
    return 440.0 * 2 ** ((midi - 69) / 12)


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


def baixo(midi, dur, vel):
    f = hz(midi)
    t = np.arange(int((dur + 0.25) * SR)) / SR
    env = (1 - np.exp(-t / 0.003)) * np.exp(-t / 0.55) * np.clip((dur + 0.05 - t) / 0.05, 0, 1)
    y = (np.sin(2 * np.pi * f * t) + 0.6 * np.exp(-t / 0.50) * np.sin(4 * np.pi * f * t)
         + 0.40 * np.exp(-t / 0.35) * np.sin(6 * np.pi * f * t) + 0.25 * np.exp(-t / 0.25) * np.sin(8 * np.pi * f * t)
         + 0.12 * np.exp(-t / 0.15) * np.sin(10 * np.pi * f * t))
    y = np.tanh(1.6 * y) / np.tanh(1.6)
    estalo = sosfilt(butter(2, 1800, "low", fs=SR, output="sos"), rng.standard_normal(len(t))) * np.exp(-t / 0.004) * 0.25
    return vel * env * (y + estalo)


def teclado(midi, dur, vel):
    f = hz(midi)
    t = np.arange(int((dur + 0.9) * SR)) / SR
    indice = 1.7 * np.exp(-t / 0.09) + 0.7
    y = np.sin(2 * np.pi * f * t + indice * np.sin(2 * np.pi * f * t))
    y += 0.20 * np.exp(-t / 0.06) * np.sin(2 * np.pi * 7.1 * f * t)
    env = (1 - np.exp(-t / 0.002)) * np.exp(-t / 1.4) * np.clip((dur + 0.14 - t) / 0.14, 0, 1)
    return vel * env * y


def acorde(t, notas, dur, vel, pan_largura=0.35):
    # Os dois canais saem juntos, sem atraso entre eles: celular de um alto-falante só soma os canais, e um atraso
    # (mesmo de poucos milésimos de segundo) apaga notas do teclado nessa soma. A largura vem da posição de cada
    # nota e da reverberação.
    for k, m in enumerate(notas):
        sinal = teclado(m, dur, vel * (0.9 if k else 1.0))
        p = (k / max(1, len(notas) - 1) - 0.5) * 2 * pan_largura
        estereo = np.stack([sinal * np.cos((p + 1) * np.pi / 4), sinal * np.sin((p + 1) * np.pi / 4)], axis=1)
        colocar("teclado", t + k * 0.004, estereo)


def aro(vel):
    t = np.arange(int(0.12 * SR)) / SR
    ruido = sosfilt(butter(2, [1400, 6500], "band", fs=SR, output="sos"), rng.standard_normal(len(t)))
    y = ruido * np.exp(-t / 0.010) * 0.9 + np.sin(2 * np.pi * 1720 * t) * np.exp(-t / 0.006) * 0.6
    y += np.sin(2 * np.pi * 420 * t) * np.exp(-t / 0.018) * 0.35
    return vel * y


def ganza(vel):
    t = np.arange(int(0.07 * SR)) / SR
    ruido = sosfilt(butter(2, [4200, 11000], "band", fs=SR, output="sos"), rng.standard_normal(len(t)))
    env = (1 - np.exp(-t / 0.004)) * np.exp(-t / 0.028)
    return vel * ruido * env


# Acordes (sem a fundamental: o baixo faz a fundamental). G maj9 | E m9 | A m9 | D9
RAIZ = [43, 40, 45, 38]
VOZES = [[59, 62, 66, 69], [55, 59, 62, 66], [60, 64, 67, 71], [54, 60, 64, 69]]
CADENCIA = [[60, 64, 67, 71], [54, 60, 64, 69], [59, 62, 66, 69, 74]]

# Seções (índice do compasso a partir da GRADE)
ULTIMO = 32                      # acorde final
PERC_SAI = linha["momentos"]["impressao_fichas"] - 0.5     # a percussão recua quando as fichas aparecem
PULSO_VOLTA = linha["momentos"]["toque_sangria"]           # e volta no toque em Sangria


def compasso_t(n):
    return GRADE + n * COMP


BAIXO = [(0, 0, 2, 1.0), (3, 0, 1, 0.55), (4, 7, 2, 0.85), (7, 0, 1, 0.7), (8, 0, 2, 0.9), (10, 9, 1, 0.6),
         (11, 7, 1, 0.7), (14, None, 2, 0.8)]
TECLADO = [(2, 1, 0.55), (5, 1, 0.7), (8, 2, 0.6), (11, 1, 0.68), (14, 2, 0.72)]
CLAVE = [(0, 0.85), (6, 0.8), (12, 0.85), (20, 0.8), (24, 0.85)]          # 2 compassos (3-2)
ACENTO = [0.45, 0.8, 0.5, 1.0]

# Entrada: o filme começa com som. Um acorde macio no primeiro quadro (o D9, que resolve no G do compasso 0) e o
# ganzá chegando nas últimas colcheias antes dele
acorde(0.12, VOZES[3], GRADE - 0.12 - 0.1, 0.44)
for k in range(8, 0, -1):
    colocar("ganza", GRADE - k * SEMI, ganza(0.34 * ACENTO[(16 - k) % 4] * (1 - k / 11)), pan=-0.3)

for n in range(0, ULTIMO + 1):
    t0 = compasso_t(n)
    if t0 >= DUR:
        break
    i = n % 4
    proximo = (n + 1) % 4
    final = n >= 30
    # -- teclado
    if n < ULTIMO:
        notas = CADENCIA[n - 30] if final else VOZES[i]
        notas_prox = CADENCIA[n + 1 - 30] if n + 1 >= 30 else VOZES[proximo]
        recuo = PERC_SAI <= t0 + 2 * SEMI and t0 < PULSO_VOLTA - 0.1
        if n <= 1:
            # Introdução, em meio-tempo: um acorde longo e macio por compasso, outro leve no meio e um toque curto
            acorde(t0, notas, COMP * 0.85, 0.50 + 0.05 * n)
            acorde(t0 + 8 * SEMI, notas, SEMI * 4, 0.36)
            acorde(t0 + 14 * SEMI, notas_prox, SEMI * 2, 0.40)
        elif recuo:
            # com as fichas na tela, em meio-tempo: um acorde no começo do compasso e outro, mais leve, no meio
            acorde(max(t0, PERC_SAI), notas, COMP * 0.5, 0.42)
            if t0 + 8 * SEMI < PULSO_VOLTA - 0.6:
                acorde(t0 + 8 * SEMI, notas, COMP * 0.45, 0.36)
        elif n == 31:
            acorde(t0, notas, COMP * 0.95, 0.5)
        else:
            # (antes de o baixo entrar, o teclado vai um pouco mais à frente e abre espaço aos poucos)
            presenca = {2: 0.82, 3: 0.78, 4: 0.72}.get(n, 0.62)
            for passo, dur, vel in TECLADO:
                usa = notas_prox if passo == 14 else notas
                acorde(t0 + passo * SEMI, usa, dur * SEMI * 0.9, vel * presenca)
    else:
        acorde(t0, CADENCIA[2], 3.2, 0.62)
    # -- baixo (entra no toque em "Abrir caixa")
    if n >= 5:
        raiz = RAIZ[i] if not final else [45, 38, 43][n - 30]
        raiz_prox = RAIZ[proximo] if n + 1 < 30 else [45, 38, 43][min(n + 1 - 30, 2)]
        if n == ULTIMO:
            colocar("baixo", t0, baixo(raiz - 12, 3.0, 1.0))
        elif PERC_SAI <= t0 + 2 * SEMI and t0 < PULSO_VOLTA - 0.1:
            # meio-tempo: a fundamental no começo do compasso e a quinta no meio; no último, a nota de passagem
            colocar("baixo", t0, baixo(raiz, 7 * SEMI, 0.55))
            colocar("baixo", t0 + 8 * SEMI, baixo(raiz + 7, 5 * SEMI, 0.42))
            if abs(compasso_t(n + 1) - PULSO_VOLTA) < 0.05:
                colocar("baixo", t0 + 14 * SEMI, baixo(raiz_prox - 1, 2 * SEMI * 0.92, 0.6))
        elif n == 31:
            for passo, nota, vel in [(0, raiz, 0.95), (8, raiz + 2, 0.8), (12, raiz + 4, 0.85), (14, raiz + 6, 0.85)]:
                colocar("baixo", t0 + passo * SEMI, baixo(nota, 1.8 * SEMI, vel))
        else:
            for passo, intervalo, dur, vel in BAIXO:
                nota = raiz_prox - 1 if intervalo is None else raiz + intervalo
                tt = t0 + passo * SEMI
                if PERC_SAI - 0.05 <= tt < PULSO_VOLTA - 0.1:
                    continue
                colocar("baixo", tt, baixo(nota, dur * SEMI * 0.92, vel))
    # -- aro de caixa (a partir do início do turno)
    if 2 <= n < ULTIMO and n != 31:
        base = (n % 2) * 16
        for passo, vel in CLAVE:
            if base <= passo < base + 16:
                tt = t0 + (passo - base) * SEMI
                if PERC_SAI <= tt < PULSO_VOLTA - 0.6:
                    continue
                colocar("aro", tt, aro(vel * (0.66 if n < 5 else 0.75)), pan=0.25)
    # virada que traz o pulso de volta na sangria
    if abs(compasso_t(n + 1) - PULSO_VOLTA) < 0.05:
        for k, passo in enumerate([12, 13, 14, 15]):
            colocar("aro", t0 + passo * SEMI, aro(0.45 + 0.12 * k), pan=0.25)
    if n == ULTIMO:
        colocar("aro", t0, aro(0.9), pan=0.25)
    # -- ganzá (discreto, desde o primeiro compasso)
    if n < ULTIMO:
        for passo in range(16):
            tt = t0 + passo * SEMI + (0.008 if passo % 4 == 1 else 0.006 if passo % 4 == 3 else 0.0)
            vel = ACENTO[passo % 4] * (0.42 if n < 2 else 0.56 if n < 5 else 0.62)
            if PERC_SAI <= tt < PULSO_VOLTA - 0.6:
                vel *= 0.45
            if n == 31:
                vel *= 0.7
            if vel > 0:
                colocar("ganza", tt, ganza(vel * (0.9 + 0.2 * rng.random())), pan=-0.3)

# Reverberação curta (sala), mais no teclado e no aro
t = np.arange(int(1.6 * SR)) / SR
ir = rng.standard_normal((len(t), 2)) * np.exp(-t / 0.17)[:, None]
ir = sosfilt(butter(2, 5000, "low", fs=SR, output="sos"), ir, axis=0)
ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
niveis = {"baixo": (0.60, 0.06), "teclado": (0.66, 0.22), "aro": (0.66, 0.20), "ganza": (0.30, 0.10)}
mix = np.zeros((N, 2))
for nome, (nivel, molhado) in niveis.items():
    seco = pistas[nome]
    eco = np.stack([fftconvolve(seco[:, c], ir[:, c])[:N] for c in range(2)], axis=1)
    mix += nivel * (seco + molhado * eco)

# Baixo e graves sem lama; fim em fade
mix = sosfilt(butter(2, 35, "high", fs=SR, output="sos"), mix, axis=0)
# Presença: +4 dB em volta de 2,8 kHz (sino largo), para o teclado e o aro aparecerem também em alto-falante pequeno
w0 = 2 * np.pi * 2800 / SR
A, alfa = 10 ** (4 / 40), np.sin(w0) / (2 * 0.7)
a0 = 1 + alfa / A
sino = np.array([[(1 + alfa * A) / a0, -2 * np.cos(w0) / a0, (1 - alfa * A) / a0, 1.0, -2 * np.cos(w0) / a0, (1 - alfa / A) / a0]])
mix = sosfilt(sino, mix, axis=0)
fim = int((DUR - 0.25) * SR)
mix[fim:] *= np.linspace(1, 0, N - fim)[:, None]
mix *= 10 ** (-3 / 20) / np.abs(mix).max()

pcm = (np.clip(mix, -1, 1) * 32767).astype("<i2")
import wave
with wave.open(str(aqui / "trilha.wav"), "wb") as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(SR)
    w.writeframes(pcm.tobytes())
print("trilha.wav", DUR, "s")
