"""Trilha da prévia do BC Fichas (sintetizada aqui, sem amostras de terceiros): samba-funk de baile, 120 BPM, em ré
maior.

Bateria com bumbo sincopado, caixa e palmas nos tempos 2 e 4, notas fantasma e chimbal em semicolcheias; tamborim em
teleco-teco, agogô, ganzá e surdo de resposta; baixo elétrico com oitavas; violão de samba-rock (Karplus-Strong:
acordes que soam nos acentos e batidas abafadas entre eles); naipe de metais (dois trompetes e um trombone: o
trompete 1 e o trombone cantam a melodia em oitavas, os três fazem os ataques em acorde); flauta e bandolim (em
oitavas) nas partes leves.

Forma (o compasso n começa em 0,45 + 2n s): entrada com a bateria completa (0-5: o motivo logo no compasso 0, na
flauta e no bandolim, as respostas dos metais, a subida nos compassos 4-5 e uma colcheia de ar antes da barra), tema A
com a banda inteira no toque em "Abrir caixa" (6-13), respiro quando as fichas aparecem, com a flauta adiantando o
tema B (14-17), tema B nos metais no toque em "Sangria" (18-21), o tema A na flauta e no bandolim na parte do celular
(22-29, com um breque de um tempo para o bipe do "Atualizar"), a volta do tema com tudo (30-33) e o fecho na cartela
(34-36: o motivo com a banda acentuando 68,45 / 69,20 / 69,70 s, a cadência e o acorde final em 72,45 s).

Quem roda este arquivo é o audio/trilha.py (python audio/trilha.py samba [--notas]): lê audio/eventos.json e grava
audio/trilha.wav; com --notas grava também audio/notas.json, com baixo, acordes e melodia.
"""
import json
import sys
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import maximum_filter1d, uniform_filter1d
from scipy.signal import butter, fftconvolve, lfilter, sosfilt

aqui = Path(__file__).resolve().parent.parent      # a pasta audio/
linha = json.loads((aqui / "eventos.json").read_text(encoding="utf-8"))
SR = 48000
DUR = linha["duracao"]
BPM = linha["bpm"]
COMP = 4 * 60 / BPM              # um compasso (2 s)
SEMI = COMP / 16                 # uma semicolcheia (125 ms)
GRADE = linha["grade"]           # o compasso 0 começa aqui (0,45 s)
ABRIR, SANGRIA = linha["momentos"]["toque_abrir"], linha["momentos"]["toque_sangria"]
if (BPM != 120 or abs(GRADE - 0.45) > 1e-6 or abs(ABRIR - (GRADE + 6 * COMP)) > 0.01
        or abs(SANGRIA - (GRADE + 18 * COMP)) > 0.01):
    sys.exit("a partitura foi escrita para a grade de 120 BPM do linha.py (compasso 0 em 0,45 s), com os toques em "
             "Abrir caixa e em Sangria nos compassos 6 e 18 (12,45 e 36,45 s); o eventos.json traz "
             f"{BPM} BPM, o compasso 0 em {GRADE} s e os toques em {ABRIR} e {SANGRIA} s")
BALANCO = 0.009                  # as semicolcheias pares (2.ª e 4.ª de cada tempo) chegam 9 ms depois: o suingue
N = int(DUR * SR)
rng = np.random.default_rng(2026)

PISTAS = ("bumbo", "caixa", "chimbal", "prato", "palmas", "ganza", "tamborim", "agogo", "surdo", "baixo", "violao",
          "bandolim", "metais", "flauta")
pistas = {nome: np.zeros((N, 2), dtype=np.float64) for nome in PISTAS}
notas = []                       # eventos com altura definida (para o --notas), nos tempos da grade


# ---------------------------------------------------------------- utilidades
def hz(midi):
    return 440.0 * 2 ** ((np.asarray(midi, dtype=float) - 69) / 12)


def tempo(dur):
    return np.arange(int(dur * SR)) / SR


def ruido(n):
    return rng.standard_normal(n)


_sos = {}


def filtro(x, tipo, f, ordem=2):
    chave = (tipo, tuple(np.atleast_1d(f)), ordem)
    if chave not in _sos:
        _sos[chave] = butter(ordem, f, tipo, fs=SR, output="sos")
    return sosfilt(_sos[chave], x, axis=0)


def sino(x, f, ganho_db, q=0.8):
    """Equalizador de sino (pico ou vale) em volta de f."""
    w0 = 2 * np.pi * f / SR
    a, alfa = 10 ** (ganho_db / 40), np.sin(w0) / (2 * q)
    a0 = 1 + alfa / a
    b = np.array([1 + alfa * a, -2 * np.cos(w0), 1 - alfa * a]) / a0
    den = np.array([1.0, -2 * np.cos(w0) / a0, (1 - alfa / a) / a0])
    return lfilter(b, den, x, axis=0)


def prateleira(x, f, ganho_db):
    """Prateleira de agudos: sobe (ou desce) tudo acima de f."""
    a = 10 ** (ganho_db / 40)
    w0 = 2 * np.pi * f / SR
    alfa, c = np.sin(w0) / np.sqrt(2), np.cos(w0)
    b = a * np.array([(a + 1) + (a - 1) * c + 2 * np.sqrt(a) * alfa, -2 * ((a - 1) + (a + 1) * c),
                      (a + 1) + (a - 1) * c - 2 * np.sqrt(a) * alfa])
    den = np.array([(a + 1) - (a - 1) * c + 2 * np.sqrt(a) * alfa, 2 * ((a - 1) - (a + 1) * c),
                    (a + 1) - (a - 1) * c - 2 * np.sqrt(a) * alfa])
    return lfilter(b / den[0], den / den[0], x, axis=0)


def passa_tudo(x, frequencias):
    """Gira a fase sem mexer no timbre: espalha os pulsos dos metais no tempo e baixa os picos."""
    for f in frequencias:
        w0 = 2 * np.pi * f / SR
        alfa = np.sin(w0) / (2 * 0.7)
        x = lfilter([1 - alfa, -2 * np.cos(w0), 1 + alfa], [1 + alfa, -2 * np.cos(w0), 1 - alfa], x, axis=0)
    return x


def um_polo(x, tau):
    a = np.exp(-1 / (tau * SR))
    return lfilter([1 - a], [1, -a], x)


def pontas(y, entra=0.001, sai=0.008):
    """Rampa curta no começo e no fim: nenhuma nota começa nem acaba em degrau (sem estalos)."""
    a, b = max(2, int(entra * SR)), max(2, int(sai * SR))
    y = y.copy()
    y[:a] *= np.sin(np.linspace(0, np.pi / 2, a)) ** 2
    y[-b:] *= np.cos(np.linspace(0, np.pi / 2, b)) ** 2
    return y


def colocar(pista, t, sinal, pan=0.0):
    """Soma o sinal (mono) na pista a partir do instante t. Posição só por nível (lei de seno e cosseno), sem
    atraso entre os canais, para a soma em mono (celular) não apagar nada."""
    i = int(round(t * SR))
    if i >= N or i < 0:
        return
    sinal = sinal[: N - i]
    pistas[pista][i:i + len(sinal), 0] += sinal * np.cos((pan + 1) * np.pi / 4)
    pistas[pista][i:i + len(sinal), 1] += sinal * np.sin((pan + 1) * np.pi / 4)


# ---------------------------------------------------------------- bateria e percussão
def bumbo(vel=1.0):
    """Senoide com queda de altura (de ~175 para 56 Hz), estalo do batedor e saturação leve: os harmônicos fazem o
    bumbo existir em alto-falante pequeno. Seco (decaimento de 70 ms): a cauda de 56 Hz gasta volume e o celular
    não a toca."""
    t = tempo(0.26)
    f = 56 + 100 * np.exp(-t / 0.016) + 20 * np.exp(-t / 0.060)
    corpo = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / 0.070)
    corpo = np.tanh(2.0 * corpo) / np.tanh(2.0)
    batedor = filtro(ruido(len(t)), "band", [1600, 5200]) * np.exp(-t / 0.0035) * 0.30
    return pontas(vel * (corpo + batedor * (0.6 + 0.4 * vel)), 0.0012, 0.02)


def caixa(vel=1.0, fantasma=False):
    """Pele (dois modos, ~185 e 330 Hz, que morrem rápido) e esteira (ruído de 1,5 a 9 kHz). A nota fantasma é
    quase só esteira, curta."""
    t = tempo(0.10 if fantasma else 0.22)
    f = 185 * (1 + 0.30 * np.exp(-t / 0.010))
    pele = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / 0.048) \
        + 0.45 * np.sin(2 * np.pi * 331 * t) * np.exp(-t / 0.028)
    r = ruido(len(t))
    esteira = filtro(r, "band", [1500, 9000]) * np.exp(-t / (0.028 if fantasma else 0.070))
    estalo = filtro(r, "band", [2500, 7500]) * np.exp(-t / 0.0022)
    y = pele * (0.25 if fantasma else 0.85) + esteira * 0.75 + estalo * (0.3 if fantasma else 0.7)
    return pontas(vel * y, 0.0008, 0.015)


# Os modos dos pratos são sempre os mesmos (é o mesmo chimbal e o mesmo prato de ataque a música inteira); muda a
# força de cada um a cada toque. São muitos (300 no chimbal, de 3 a 10 kHz; 260 no prato de ataque, de 1,5 a 11 kHz):
# com poucas dezenas o prato soa como sintetizador, sino ou alarme.
_g = np.random.default_rng(12)
_prato_f = np.exp(_g.uniform(np.log(3000), np.log(10000), 300))
_prato_fase = _g.uniform(0, 2 * np.pi, 300)
_ataque_f = np.exp(_g.uniform(np.log(1500), np.log(11000), 260))
_ataque_fase = _g.uniform(0, 2 * np.pi, 260)
_aperto = np.minimum(1.0, (_prato_f / 6000) ** 3).astype(np.float32)      # chimbal apertado: ver chimbal()
_modos = {}


def _modos_do_chimbal(aberto):
    if aberto not in _modos:
        t = tempo(0.42 if aberto else 0.10)
        morre = (0.16 if aberto else 0.030) * (5000 / _prato_f) ** 0.5
        senos = np.sin(2 * np.pi * _prato_f[:, None] * t[None, :] + _prato_fase[:, None])
        _modos[aberto] = (np.exp(-t[None, :] / morre[:, None]) * senos).astype(np.float32)
    return _modos[aberto]


def chimbal(vel=1.0, aberto=False, apertado=False):
    """Prato: 300 modos inarmônicos entre 3 e 10 kHz (a matriz fica pronta) mais um pouco de ruído acima de 6 kHz.
    `apertado` = com o pé firme no pedal: os modos abaixo de 6 kHz quase não soam (caem 18 dB por oitava). É como
    o chimbal fechado é tocado enquanto o naipe canta: o corpo de 3 a 6 kHz ficava soando entre as batidas, na
    faixa de presença dos metais."""
    m = _modos_do_chimbal(aberto)
    t = tempo(0.42 if aberto else 0.10)
    pesos = (rng.uniform(0.4, 1.0, len(m)) / np.sqrt(len(m))).astype(np.float32)
    if apertado:
        pesos *= _aperto
    chiado = filtro(ruido(len(t)), "band", [6000, 11000]) * np.exp(-t / (0.11 if aberto else 0.022))
    return pontas(vel * ((pesos @ m).astype(np.float64) + chiado * 0.55), 0.0008, 0.03 if aberto else 0.012)


def prato(vel=1.0, dur=1.3):
    """Prato de ataque: 260 modos mais graves e longos que os do chimbal, chiado e a pancada da baqueta. Usado nas
    entradas, nos três acentos da cartela e no acorde final."""
    t = tempo(dur)
    pesos = rng.uniform(0.4, 1.0, len(_ataque_f)) / np.sqrt(len(_ataque_f))
    morre = 0.38 * (4000 / _ataque_f) ** 0.6
    metal = np.zeros(len(t))
    for a in range(0, len(_ataque_f), 20):                     # em blocos de 20 modos (a matriz inteira pesa)
        b = slice(a, a + 20)
        metal += (pesos[b, None] * np.exp(-t[None, :] / morre[b, None])
                  * np.sin(2 * np.pi * _ataque_f[b, None] * t[None, :] + _ataque_fase[b, None])).sum(axis=0)
    r = ruido(len(t))
    chiado = filtro(r, "band", [4000, 10500]) * np.exp(-t / 0.22)
    pancada = filtro(r, "band", [2500, 9000]) * np.exp(-t / 0.03)             # a baqueta no metal
    return pontas(vel * (metal * 1.6 + chiado * 0.5 + pancada * 0.4), 0.001, 0.2)


_MAOS = ((950, 3600), (1150, 4200), (850, 3100))


def palmas(vel=1.0):
    """Três pessoas batendo palmas: cada uma são três rajadas de ruído (1 a 4 kHz) a ~10 ms uma da outra e uma
    cauda curta; ninguém bate exatamente junto."""
    t = tempo(0.20)
    y = np.zeros(len(t))
    for faixa in _MAOS:
        cor = filtro(ruido(len(t)), "band", list(faixa))
        ini = rng.uniform(0, 0.010)
        env = np.zeros(len(t))
        for k in range(3):
            tk = ini + k * rng.uniform(0.008, 0.012)
            env += np.where(t >= tk, np.exp(-np.maximum(t - tk, 0) / 0.0035), 0.0) * (0.6 + 0.2 * k)
        env += np.where(t >= ini + 0.03, np.exp(-np.maximum(t - ini - 0.03, 0) / 0.040), 0.0) * 0.45
        y += cor * env * rng.uniform(0.75, 1.0)
    return pontas(vel * y, 0.0005, 0.02)


def ganza(vel=1.0):
    """Ganzá: grãos (ruído de 5 a 10 kHz) com ataque macio."""
    t = tempo(0.08)
    y = filtro(ruido(len(t)), "band", [5000, 10000]) * (1 - np.exp(-t / 0.005)) * np.exp(-t / 0.024)
    return pontas(vel * y, 0.001, 0.015)


def tamborim(vel=1.0):
    """Pele pequena e esticada batida com baqueta: modos de membrana a partir de ~590 Hz, secos, e o estalo."""
    t = tempo(0.11)
    f1 = 587.3 * (1 + 0.012 * rng.standard_normal())
    y = np.zeros(len(t))
    for razao, amp, morre in ((1.0, 1.0, 0.040), (1.59, 0.55, 0.028), (2.14, 0.40, 0.020), (2.30, 0.28, 0.017),
                              (2.65, 0.22, 0.014), (3.16, 0.16, 0.011)):
        y += amp * np.sin(2 * np.pi * f1 * razao * t) * np.exp(-t / morre)
    y += filtro(ruido(len(t)), "band", [2500, 8000]) * np.exp(-t / 0.005) * 0.9
    return pontas(vel * y, 0.0008, 0.015)


def agogo(alto, vel=1.0, grave=493.9):
    """Campânula de ferro, seca (decaimento curto, para não soar como campainha): parciais inarmônicas sobre a nota
    da boca grave (si4; lá4 nos compassos de ré com sétima, que têm dó natural) ou sobre mi5 (boca aguda)."""
    t = tempo(0.20)
    f = 659.3 if alto else grave
    y = np.zeros(len(t))
    for razao, amp, morre in ((1.0, 1.0, 0.062), (1.504, 0.25, 0.030), (2.71, 0.50, 0.042), (4.13, 0.26, 0.025),
                              (5.43, 0.16, 0.018), (7.1, 0.08, 0.012)):
        y += amp * np.sin(2 * np.pi * f * razao * (1 + 0.003 * rng.standard_normal()) * t) * np.exp(-t / morre)
    y += filtro(ruido(len(t)), "band", [2000, 6000]) * np.exp(-t / 0.003) * 0.5
    return pontas(vel * y, 0.001, 0.03)


def surdo(vel=1.0, abafado=False):
    """Surdo de resposta: grave de ~110 Hz (lá), com a pancada macia da maceta."""
    t = tempo(0.16 if abafado else 0.40)
    f = 110 * (1 + 0.18 * np.exp(-t / 0.020))
    y = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / (0.040 if abafado else 0.130))
    y += 0.30 * np.sin(2 * np.pi * np.cumsum(f * 1.59) / SR) * np.exp(-t / 0.045)
    y += filtro(ruido(len(t)), "band", [150, 900]) * np.exp(-t / 0.008) * 0.6
    y = np.tanh(1.4 * y) / np.tanh(1.4)
    return pontas(vel * y, 0.002, 0.03)


# ---------------------------------------------------------------- baixo elétrico
def baixo(midi, dur, vel, estalado=False):
    """Corda de baixo por modos (aditivo): cada harmônico com o seu decaimento (os agudos morrem antes), pente da
    posição do dedo e leve inarmonicidade. `estalado` = nota puxada (a oitava), mais brilhante e curta."""
    f0 = float(hz(midi))
    t = tempo(dur + 0.05)
    k = np.arange(1, int(min(60, (5200 if estalado else 3600) / f0)) + 1)
    fk = k * f0 * np.sqrt(1 + 1.1e-4 * k ** 2)
    amp = np.abs(np.sin(np.pi * k * (0.13 if estalado else 0.21))) / k ** (0.75 if estalado else 1.0)
    amp[0] *= 1.25
    morre = (0.55 if estalado else 0.9) / (1 + (0.05 if estalado else 0.09) * k ** 1.5)
    y = (amp[:, None] * np.exp(-t[None, :] / morre[:, None]) * np.sin(2 * np.pi * fk[:, None] * t[None, :])).sum(axis=0)
    y /= np.abs(y).max() + 1e-9
    y = np.tanh(0.9 * y) / np.tanh(0.9)
    dedo = filtro(ruido(len(t)), "low", 3500 if estalado else 2200) * np.exp(-t / 0.004) * (0.30 if estalado else 0.18)
    env = np.clip((dur + 0.045 - t) / 0.045, 0, 1) ** 1.5         # o dedo abafa a corda no fim da nota
    return pontas(vel * env * (y + dedo), 0.002, 0.004)


# ---------------------------------------------------------------- cordas dedilhadas (Karplus-Strong)
_cordas = {}


def corda(midi, dur, t60, brilho=0.5, palheta=0.16, polo=0.2, dedo=0.8, excita=5000, variante=0):
    """Karplus-Strong estendido. A excitação é a corda puxada (triângulo na posição da palheta) com um pouco de
    ruído; no laço, um passa-baixas (um zero e um polo: os agudos morrem antes) e um passa-tudo de atraso
    fracionário calculado para a fase exata na fundamental (afinação certa também nas notas agudas). `t60` é o
    tempo de decaimento: curto = corda abafada pela mão. O resultado fica guardado (a mesma nota volta muito)."""
    chave = (midi, round(dur, 3), t60, brilho, palheta, polo, dedo, excita, variante)
    if chave in _cordas:
        return _cordas[chave]
    g = np.random.default_rng(int(round(1000 * midi)) + 31 * variante + int(997 * t60))
    f0 = float(hz(midi))
    w0 = 2 * np.pi * f0 / SR
    n = int((dur + 0.03) * SR)
    s = 0.5 - 0.35 * brilho
    e = np.exp(-1j * w0)
    resposta = ((1 - s) + s * e) * (1 - polo) / (1 - polo * e)
    periodo = SR / f0 + np.angle(resposta) / w0          # tira o atraso do passa-baixas
    inteiro = int(np.floor(periodo - 0.2))
    d = periodo - inteiro
    c = np.sin((1 - d) * w0 / 2) / np.sin((1 + d) * w0 / 2)
    rho = min(0.9997, 10 ** (-3 / (f0 * t60)) / abs(resposta))
    pos = max(2, int(palheta * inteiro))
    tri = np.concatenate([np.linspace(0, 1, pos, endpoint=False), np.linspace(1, 0, inteiro - pos)])
    puxada = np.diff(tri, prepend=tri[-1])
    rajada = g.uniform(-1, 1, inteiro)
    rajada -= rajada.mean()
    pente = max(1, int(round(palheta * inteiro)))
    rajada[pente:] -= 0.9 * rajada[:-pente].copy()
    x = np.zeros(n)
    x[:inteiro] = dedo * puxada / np.abs(puxada).max() + (1 - dedo) * rajada
    x = filtro(x, "low", excita, 2)
    num = np.convolve([1.0, -polo], [1.0, c])
    den = np.zeros(inteiro + 4)
    den[:len(num)] += num
    laco = rho * np.convolve((1 - polo) * np.array([1 - s, s]), [c, 1.0])
    den[inteiro:inteiro + len(laco)] -= laco
    y = lfilter(num, den, x)
    y /= np.abs(y).max() + 1e-9
    solta = min(0.03, dur * 0.4)
    y *= np.clip((dur + 0.02 - np.arange(n) / SR) / solta, 0, 1) ** 1.5
    _cordas[chave] = pontas(y, 0.0008, 0.006)
    return _cordas[chave]


def batida(t, acorde, tipo, vel, para_baixo, ate, pan=-0.32):
    """Uma batida de violão: as cordas disparadas com alguns milésimos entre elas (para baixo: do grave ao agudo;
    para cima: ao contrário e sem as mais graves). tipo: 'm' abafada, 'a' acorde curto, 'l' acorde que soa até a
    batida seguinte (`ate` = quanto falta para ela, em segundos), 'f' acorde final (soa `ate` segundos)."""
    ordem = list(acorde) if para_baixo else list(acorde)[::-1][:4]
    passo = {"m": 0.004, "a": 0.007, "l": 0.011, "f": 0.016}[tipo] * rng.uniform(0.8, 1.25)
    for k, m in enumerate(ordem):
        var = int(rng.integers(0, 3))
        if tipo == "m":
            som = corda(m, 0.05, 0.03, 0.3, 0.12, 0.2, 0.8, 2500, var)
        elif tipo == "f":
            som = corda(m, ate, 3.5, 0.5, 0.17, 0.2, 0.8, 5000, var)
        else:
            dur = round(min(0.20 if tipo == "a" else 0.75, ate - 0.02) / 0.025) * 0.025
            som = corda(m, max(0.075, dur), 1.2 if tipo == "a" else 2.5, 0.5, 0.15 if tipo == "a" else 0.17, 0.2, 0.8,
                        5000, var)
        colocar("violao", t + k * passo, som * vel * rng.uniform(0.85, 1.1), pan)


def bandolim(n, p, midi, semis, vel, pan=-0.05):
    """Nota de bandolim na semicolcheia p do compasso n: duas cordas quase em uníssono (o par) e, nas notas longas,
    o trêmulo de palheta (repica a cada semicolcheia). Toca na região média (lá3 a ré5): dedilhado agudo demais
    lembra toque de telefone."""
    repiques = range(int(semis)) if semis >= 3 else (0,)
    for k in repiques:
        forca = 1.0 if k == 0 else 0.45 + 0.10 * (k % 2 == 0)
        dur = max(0.075, round((1 if k + 1 < len(repiques) else semis - k) * SEMI / 0.025) * 0.025)
        for par, cents in enumerate((-2.5, 2.5)):
            som = corda(midi + cents / 100, dur, 1.1, 0.4, 0.2, 0.12, 0.8, 3500, int(rng.integers(0, 3)))
            colocar("bandolim", quando(n, p + k) + par * 0.002 + rng.normal(0, 0.002), som * vel * forca * 0.7, pan)


# ---------------------------------------------------------------- metais
_tab_b = np.linspace(0, 60, 6001)
_tab_i0e = np.i0(_tab_b) * np.exp(-_tab_b)
# Cada músico do naipe: corte do espectro em Hz (do sopro fraco ao forte), quina da campana em Hz, ataque em s,
# vibrato em cents e em Hz
METAL = {
    "trompete1": (800, 4500, 900, 0.028, 22, 5.6),
    "trompete2": (800, 4300, 950, 0.030, 14, 5.9),
    "trombone": (350, 2600, 400, 0.038, 13, 5.3),
}
vozes_metais = {nome: [] for nome in METAL}      # as notas de cada músico: (t, midi, dur, vel, queda)


def linha_de_metal(nome, pan, ganho, desafina):
    """Sintetiza um músico (uma voz só, como no instrumento) frase a frase, com a fase contínua: a altura desliza
    de uma nota para a outra, a língua rearticula cada nota, o brilho abre com o ataque e fecha na soltura, o
    vibrato entra aos 0,08 s, as notas longas atacam, recuam e crescem. O som é uma soma de harmônicos com pesos de
    Bessel (exp(beta.cos(fase)): um pulso por ciclo, como o lábio; os pesos caem como uma gaussiana acima do corte,
    que sobe com a força do sopro) passada pela campana (passa-altas). Acima de três vezes o corte (13,5 kHz) não
    sobra harmônico: não há serrilhado."""
    c0, c1, quina, ataque, vib, vib_hz = METAL[nome]
    eventos = sorted(vozes_metais[nome])
    frases, atual = [], [eventos[0]]
    for ev in eventos[1:]:
        if ev[0] - (atual[-1][0] + atual[-1][2]) > 0.30:
            frases.append(atual)
            atual = [ev]
        else:
            atual.append(ev)
    frases.append(atual)
    for fr in frases:
        t0 = fr[0][0] - 0.01
        n = int((fr[-1][0] + fr[-1][2] + 0.45 - t0) * SR)
        t = np.arange(n) / SR
        alvo = np.full(n, float(fr[0][1]))
        env, brilho, vibra, desvio = np.zeros(n), np.zeros(n), np.zeros(n), np.zeros(n)
        for j, (ti, m, d, v, queda) in enumerate(fr):
            i0 = int((ti - t0) * SR)
            solta = 0.26 if queda else 0.07
            i1 = min(n, int((ti - t0 + d + solta * 1.2) * SR))
            if j:       # se houve pausa antes, a altura já chega certa; se não, desliza (ligado)
                folga = max(0.0, ti - (fr[j - 1][0] + fr[j - 1][2]))
                antes = min(folga, 0.03)
                if folga > 0.08 and abs(m - fr[j - 1][1]) > 9:         # salto grande depois de uma pausa (o ré6 do
                    antes = min(folga - 0.05, 0.09)                    # acorde final): a embocadura se prepara antes
                alvo[i0 - int(antes * SR):] = m
            tt = t[i0:i1] - t[i0]
            if d >= 0.42:               # nota longa: ataca, recua e cresce até o fim (forte-piano)
                forma = 0.64 + 0.36 * np.exp(-tt / 0.08) + 0.40 * np.clip(tt / d, 0, 1) ** 2.2
                cor = 0.55 + 0.45 * np.exp(-tt / 0.10) + 0.45 * np.clip(tt / d, 0, 1) ** 2.2
            else:
                forma = (1 + 0.35 * np.exp(-tt / 0.06)) * (0.85 + 0.15 * np.exp(-tt / 0.6))
                cor = 0.65 + 0.35 * np.exp(-tt / 0.15)
            e = (1 - np.exp(-tt / ataque)) ** 1.5 * forma * np.clip((d + solta - tt) / solta, 0, 1) ** 1.5
            env[i0:i1] = np.maximum(env[i0:i1], v * e)
            bb = (0.30 + 0.70 * v) * (1 - np.exp(-tt / (ataque * 1.4))) ** 1.5 * cor
            bb *= np.clip((d + solta * 0.6 - tt) / (solta * 0.6), 0, 1)
            brilho[i0:i1] = np.maximum(brilho[i0:i1], bb)
            vibra[i0:i1] = np.maximum(vibra[i0:i1], np.clip((tt - 0.08) / 0.18, 0, 1))
            desvio[i0:i1] += -18 * np.exp(-tt / 0.013)
            if queda:   # queda de naipe: a nota escorrega para baixo enquanto morre
                desvio[i0:i1] += -650 * np.clip((tt - d * 0.75) / (solta + d * 0.25), 0, 1) ** 1.3
        altura = alvo[0] + um_polo(alvo - alvo[0], 0.012)      # o deslize parte da primeira nota da frase
        tremor = filtro(ruido(n), "low", 18, 1)
        cents = desvio + vib * vibra * np.sin(2 * np.pi * vib_hz * t + 0.4 * np.sin(2 * np.pi * 0.7 * t)
                                               + rng.uniform(0, 6.28)) + 1.7 * tremor / tremor.std()
        fase = 2 * np.pi * np.cumsum(hz(altura) * 2 ** ((cents + desafina) / 1200)) / SR
        b = np.clip(brilho * (1 + 0.10 * vibra * np.sin(2 * np.pi * vib_hz * t + 1.2)), 0, 1)
        # beta a partir de um corte em Hz (como um formante): as notas graves ganham mais harmônicos que as agudas
        beta = np.clip(0.5 * ((c0 + (c1 - c0) * b) / hz(altura)) ** 2, 0.5, 55)
        media = np.interp(beta, _tab_b, _tab_i0e)
        y = (np.exp(beta * (np.cos(fase) - 1)) - media) / (1 - media)
        y *= ((1 + beta) / 8) ** 0.2                    # pulso mais estreito tem menos energia: nivela grave e agudo
        y = filtro(filtro(y, "high", quina, 1), "low", 7000, 2)
        sopro = filtro(ruido(n), "band", [1500, 6000]) * (0.03 * brilho + 0.004)
        folego = filtro(ruido(n), "low", 14, 1)
        som = env * (1 + 0.025 * folego / folego.std()) * (y + sopro)
        colocar("metais", t0, som * ganho, pan)


def metais(t, midi, dur, vel, queda=False):
    """Entrega uma nota a cada músico do naipe: `midi` é uma nota só (o trompete 1 e o trombone uma oitava abaixo) ou
    a lista das notas do trompete 1, do trompete 2 e do trombone (None = não toca)."""
    alturas = [midi, None, midi - 12] if np.isscalar(midi) else list(midi)
    for nome, m in zip(("trompete1", "trompete2", "trombone"), alturas):
        if m is not None:
            vozes_metais[nome].append((t + rng.uniform(0, 0.006), m, dur, vel * rng.uniform(0.94, 1.0), queda))


# ---------------------------------------------------------------- flauta
def flauta(midi, dur, vel):
    """Flauta: fundamental com quatro harmônicos que caem depressa (mais fracos, a nota fica pura e lembra teclado;
    mais fortes, lembra som de jogo), sopro em volta da nota, ataque com um "tu" de ar e vibrato de 5 Hz que entra
    depois."""
    f0 = float(hz(midi))
    t = tempo(dur + 0.10)
    n = len(t)
    env = (1 - np.exp(-t / 0.028)) ** 1.3 * np.clip((dur + 0.07 - t) / 0.07, 0, 1) ** 1.4
    vib = np.clip((t - 0.08) / 0.15, 0, 1)
    cents = 20 * vib * np.sin(2 * np.pi * 5.1 * t + rng.uniform(0, 6.28)) - 18 * np.exp(-t / 0.02)
    fase = 2 * np.pi * np.cumsum(f0 * 2 ** (cents / 1200)) / SR
    trem = 1 + 0.18 * vib * np.sin(2 * np.pi * 5.1 * t + 1.0)
    y = np.sin(fase) + 0.34 * np.sin(2 * fase + 0.6) + 0.12 * np.sin(3 * fase + 1.1) + 0.05 * np.sin(4 * fase) \
        + 0.02 * np.sin(5 * fase)
    r = ruido(n)
    ar = filtro(r, "band", [f0 * 0.8, min(f0 * 5, 9000)]) * 0.10 + filtro(r, "band", [3000, 9000]) * 0.04
    tu = filtro(r, "band", [1500, 7000]) * np.exp(-t / 0.012) * 0.35
    return pontas(vel * env * (y * trem + ar * (0.7 + 0.3 * trem) + tu), 0.004, 0.02)


# ================================================================ a música
# Acordes: a fundamental e a quinta do baixo, a nota de passagem do baixo (6.ª nos maiores, 7.ª menor nos de
# sétima), as cordas do violão e as vozes dos metais nos ataques (trombone, trompete 2, trompete 1).
# D6 = ré fá# lá si; D7 = ré fá# lá dó (com o mi, a nona, no violão); D/F# = ré maior com fá# no baixo;
# G6 = sol si ré mi; A7 = lá dó# mi sol; Em7 = mi sol si ré
ACORDES = {
    "D6": dict(raiz=38, quinta=45, passo=47, violao=[50, 57, 62, 66, 71], metais=[66, 71, 74]),
    "D7": dict(raiz=38, quinta=45, passo=48, violao=[50, 54, 60, 64, 69], metais=[66, 72, 76]),
    "D/F#": dict(raiz=42, quinta=45, passo=50, violao=[42, 50, 57, 62, 66], metais=[66, 69, 74]),
    "G6": dict(raiz=43, quinta=50, passo=52, violao=[43, 50, 59, 64, 67], metais=[67, 71, 76]),
    "A7": dict(raiz=45, quinta=52, passo=55, violao=[45, 52, 55, 61, 64], metais=[67, 73, 76]),
    "Em7": dict(raiz=40, quinta=47, passo=50, violao=[40, 47, 55, 62, 64], metais=[67, 71, 74]),
}
# Harmonia compasso a compasso (dois nomes = meio compasso cada)
HARMONIA = (["D6", "D6", "D6", "D6", "G6", "A7"]                                  # 0-5 entrada
            + ["D6", "D6", "G6", "A7", "D6", "D7", ("G6", "A7"), "D6"]            # 6-13 tema A
            + ["G6", "D/F#", "Em7", "A7"]                                         # 14-17 respiro
            + ["G6", "D6", "Em7", "A7"]                                           # 18-21 tema B
            + ["D6", "D6", "G6", "A7", "D6", "D7", ("G6", "A7"), ("D6", "A7")]    # 22-29 celular (tema A)
            + ["D6", "D7", ("G6", "A7"), "D6"]                                    # 30-33 volta
            + ["D6", ("G6", "A7"), "D6"])                                         # 34-36 fecho

# A melodia, por compasso: (semicolcheia, nota MIDI, duração em semicolcheias)
A1 = [(0, 78, 3), (3, 81, 3), (6, 83, 2), (8, 81, 2), (10, 83, 2), (12, 86, 2), (14, 83, 2)]      # o motivo (ré)
A2 = [(0, 81, 5), (10, 69, 2), (12, 74, 2), (14, 78, 2)]
A3 = [(0, 79, 3), (3, 83, 3), (6, 81, 2), (8, 79, 2), (10, 76, 2), (12, 74, 2), (14, 76, 2)]      # o motivo em sol
A4 = [(0, 76, 3), (3, 79, 3), (6, 81, 6)]
A6 = [(0, 78, 3), (3, 81, 3), (6, 84, 6), (12, 86, 2), (14, 84, 2)]                               # ré7: o dó natural
A7 = [(0, 83, 3), (3, 79, 3), (6, 76, 2), (8, 79, 3), (11, 76, 3), (14, 73, 2)]                   # cadência
A8 = [(0, 74, 3), (3, 78, 3), (6, 81, 2), (8, 86, 4)]                                             # chegada
TEMA_A = [A1, A2, A3, A4, A1, A6, A7, A8]
B1 = [(0, 83, 2), (2, 83, 1), (3, 86, 3), (6, 83, 2), (8, 79, 3), (11, 83, 3), (14, 81, 2)]
B2 = [(0, 78, 2), (2, 78, 1), (3, 81, 3), (6, 78, 2), (8, 74, 4)]
B3 = [(0, 79, 2), (2, 79, 1), (3, 83, 3), (6, 79, 2), (8, 76, 3), (11, 79, 3), (14, 78, 2)]
B4 = [(0, 76, 2), (2, 76, 1), (3, 79, 3), (6, 81, 2), (8, 85, 3), (11, 81, 3)]
TEMA_B = [B1, B2, B3, B4]
# Padrões de um compasso (16 semicolcheias)
BUMBO = {0: 1.0, 3: 0.72, 8: 0.95, 11: 0.72}
CAIXA = {4: 1.0, 12: 1.0}
FANTASMAS = {7: 0.20, 9: 0.24, 15: 0.28}
CHIMBAL = [1.0, 0.36, 0.68, 0.48]                                   # acentos dentro de cada tempo
GANZA = [0.85, 0.40, 0.55, 0.70]
TAMBORIM = {0: .9, 2: .6, 4: .8, 5: .55, 7: .85, 9: .7, 11: .8, 13: .7, 14: .5}       # teleco-teco
# Agogô: (semicolcheia, boca: 0 = grave e 1 = aguda, força)
AGOGO = [(0, 0, .9), (3, 0, .55), (6, 1, .85), (8, 1, .5), (10, 0, .7), (12, 1, .8), (15, 0, .5)]
VIOLAO = "l.ma.ml..ml.mamm"
VIOLAO_2 = "l.ma.ml.m.l.ma.m"
VIOLAO_DOIS = "l.ma.m.ml.ma.mam"                                    # compasso com dois acordes
VIOLAO_CARTELA = "l..m..l.m.l.mamm"                                 # os acordes soam nos três acentos da cartela
VIRADAS = {5: "rufo", 9: "curta", 13: "longa", 17: "rufo", 21: "curta", 29: "longa", 33: "longa"}
RUFOS = [n for n, tipo in VIRADAS.items() if tipo == "rufo"]        # antes das duas entradas que marcam toques
CARTELA = 34                                                        # o compasso da cartela final
ACENTOS = (0, 6, 10)                                                # 68,45 / 69,20 / 69,70 s: logo, WhatsApp e site


def quando(n, p):
    """Instante da semicolcheia p do compasso n (com o suingue nas semicolcheias pares)."""
    return GRADE + n * COMP + p * SEMI + (BALANCO if int(p) == p and int(p) % 2 else 0.0)


def anotar(parte, n, p, midi, dur, vel):
    notas.append({"parte": parte, "t": round(GRADE + n * COMP + p * SEMI, 4), "midi": int(midi),
                  "dur": round(dur * SEMI, 4), "vel": round(float(vel), 2)})


def acorde_em(n, p):
    h = HARMONIA[n]
    return h if isinstance(h, str) else h[0 if p < 8 else 1]


def raiz_seguinte(n):
    h = HARMONIA[n + 1]
    return ACORDES[h if isinstance(h, str) else h[0]]["raiz"]


def secao(n):
    for nome, de, ate in (("entrada", 0, 5), ("tema", 6, 13), ("respiro", 14, 17), ("temaB", 18, 21),
                          ("celular", 22, 29), ("volta", 30, 33), ("fecho", 34, 36)):
        if de <= n <= ate:
            return nome


def tocar_bateria(n):
    """Bateria e percussão de um compasso. A bateria toca desde o compasso 0 (bumbo sincopado, caixa nos tempos 2 e
    4, fantasmas, chimbal em semicolcheias) e o tamborim também (a 60 % na entrada, a 80 % na parte do celular); com
    a banda inteira entram as palmas e o surdo de resposta. No respiro ela continua, mais leve (sem tamborim nem
    surdo, palmas fracas; o agogô marca as partes leves): sem bumbo e caixa o trecho mede como música de fundo. Na
    cartela (compasso 34) caixa, palmas, surdo e agogô só tocam nos três acentos (o bumbo, neles e na última
    semicolcheia), sem tamborim nem ganzá: entre eles ficam o chimbal, o baixo e o violão."""
    s = secao(n)
    if n >= 35:
        return
    breque = n == 26                                           # um tempo sem a banda, para o bipe do "Atualizar"
    vira = n in VIRADAS                                        # o 4.º tempo fica para a virada
    cartela = n == CARTELA

    def livre(p):
        return not ((breque or vira) and p >= 12)

    # bumbo
    padrao = dict(BUMBO)
    if s == "respiro":
        padrao = {0: 0.95, 8: 0.9, 11: 0.6}
    if s == "volta" or n in (12, 13, 28):
        padrao.update({7: 0.5, 15: 0.55} if n % 2 == 0 else {6: 0.5, 15: 0.5})
    if cartela:
        padrao = {0: 1.0, 6: 1.0, 10: 1.0, 15: 0.55}
    for p, v in padrao.items():
        if not breque or p < 12:
            colocar("bumbo", quando(n, p) + rng.normal(0, 0.0015), bumbo(v * rng.uniform(0.95, 1.03)))
    # caixa, palmas e fantasmas
    batidas = {0: 0.9, 6: 1.0, 10: 1.0} if cartela else CAIXA
    for p, v in batidas.items():
        if not livre(p):
            continue
        colocar("caixa", quando(n, p) + rng.normal(0, 0.002),
                caixa(v * (0.8 if s in ("respiro", "entrada") else 1.0) * rng.uniform(0.92, 1.0)), 0.05)
        if s in ("tema", "temaB", "volta") or 24 <= n <= 29 or cartela:
            forca = 1.05 if cartela else 1.0                   # nos acentos da cartela, um pouco mais fortes
            colocar("palmas", quando(n, p) + rng.normal(0, 0.004), palmas(forca * rng.uniform(0.9, 1.05)), -0.1)
        elif s == "respiro":                                   # palmas fracas: a festa continua no respiro
            colocar("palmas", quando(n, p) + rng.normal(0, 0.004), palmas(rng.uniform(0.6, 0.75)), -0.1)
    if not cartela:
        for p, v in FANTASMAS.items():
            if livre(p) and rng.random() > 0.12:
                colocar("caixa", quando(n, p) + rng.normal(0, 0.003), caixa(v * rng.uniform(0.8, 1.2), True), 0.05)
    # chimbal em semicolcheias (aberto no contratempo do 4.º tempo de dois em dois compassos) e ganzá; no respiro o
    # chimbal fica como nos temas e na parte do celular um pouco mais forte. Enquanto o naipe canta a melodia (temas
    # e volta) o chimbal fechado é tocado apertado; nas partes leves fica inteiro (é ele que conduz)
    nivel = {"entrada": 0.8, "tema": 0.9, "temaB": 0.92, "celular": 0.95, "volta": 1.0, "respiro": 0.9}.get(s, 0.9)
    for p in range(16):
        if (breque and p in (12, 13, 15)) or (vira and p >= 12):
            continue
        aberto = p == 14 and n % 2 == 1 and not vira
        if p == 15 and n % 2 == 1 and not vira:
            continue                                            # o aberto soa até fechar no tempo seguinte
        v = CHIMBAL[p % 4] * nivel * rng.uniform(0.85, 1.12) * (0.8 if aberto else 1.0)
        if breque and p == 14:
            v *= 0.6                                            # um toque leve no meio do breque (não fica um buraco)
        apertado = s in ("tema", "temaB", "volta") and not aberto
        colocar("chimbal", quando(n, p) + rng.normal(0, 0.002), chimbal(v, aberto, apertado), 0.28)
        if s in ("celular", "volta"):
            v = 0.6 * GANZA[p % 4] * rng.uniform(0.85, 1.1)
            colocar("ganza", quando(n, p) + rng.normal(0, 0.003), ganza(v), -0.3)
    # tamborim (teleco-teco) e agogô
    if s != "respiro" and not cartela:
        f = {"entrada": 0.6, "celular": 0.8}.get(s, 1.0)
        for p, v in TAMBORIM.items():
            if livre(p) and rng.random() > 0.04:
                som = tamborim(v * f * rng.uniform(0.85, 1.1))
                colocar("tamborim", quando(n, p) + rng.normal(0, 0.003), som, -0.42)
    if s in ("entrada", "respiro", "celular", "volta") or cartela:
        for p, boca, v in AGOGO:
            if (breque and p >= 12) or (n % 2 == 1 and p == 15) or (cartela and p not in ACENTOS):
                continue
            grave = 440.0 if acorde_em(n, p) == "D7" else 493.9          # com o dó do ré7, lá4 no lugar do si4
            t = quando(n, p) + rng.normal(0, 0.003)
            colocar("agogo", t, agogo(boca, v * rng.uniform(0.85, 1.1), grave), 0.45)
    # surdo de resposta nos tempos 2 e 4 (abafado no 1 e no 3); na cartela, aberto com os acentos
    if n >= 6 and s != "respiro":
        toques = ((4, 0.85, False), (12, 0.95, False), (0, 0.4, True), (8, 0.4, True))
        if cartela:
            toques = ((0, 0.9, False), (6, 0.95, False), (10, 0.95, False))
        for p, v, abafa in toques:
            if livre(p):
                colocar("surdo", quando(n, p) + rng.normal(0, 0.002), surdo(v * rng.uniform(0.9, 1.05), abafa), -0.15)


def virada(n, tipo):
    """Viradas no 4.º tempo (ou nos dois últimos) do compasso n: caixa e surdo."""
    if tipo == "curta":
        toques = [(12, "c", .8), (13, "c", .5), (14, "c", .9), (14, "s", .7), (15, "s", .95), (15, "c", .6)]
    elif tipo == "longa":
        toques = [(8, "c", .55), (10, "c", .65), (11, "c", .45), (12, "c", .85), (13, "c", .55), (14, "c", .9),
                  (14, "s", .8), (15, "c", .7), (15, "s", 1.0)]
    else:
        # rufo que cresce, fraco, e acaba uma colcheia antes da barra: o ar faz a entrada marcar o toque na tela
        toques = [(p, "c", 0.19 + 0.04 * (p - 8)) for p in range(8, 12)]
        toques += [(12 + k / 2, "c", 0.36 + 0.065 * k) for k in range(5)]
        toques += [(13, "s", .6), (14, "s", .8)]
    for p, qual, v in toques:
        if qual == "c":
            colocar("caixa", quando(n, p) + rng.normal(0, 0.002), caixa(v, v < 0.5), 0.05)
        else:
            colocar("surdo", quando(n, p) + rng.normal(0, 0.002), surdo(v), -0.15)


def tocar_baixo(n):
    if n == 36:
        colocar("baixo", quando(n, 0), baixo(38, 2.0, 1.0))
        anotar("baixo", n, 0, 38, 16, 1.0)
        return
    aprox = raiz_seguinte(n) - 1                               # chega à próxima fundamental por um semitom abaixo
    if raiz_seguinte(n) == ACORDES[acorde_em(n, 15)]["raiz"]:
        aprox = ACORDES[acorde_em(n, 15)]["quinta"]            # mesmo acorde: passa pela quinta
    dois = not isinstance(HARMONIA[n], str)
    linhas = []
    for metade in (0, 1):
        ac = ACORDES[acorde_em(n, metade * 8)]
        r, q, sx = ac["raiz"], ac["quinta"], ac["passo"]
        b = metade * 8
        if n == 35:                                            # fecho: o baixo vai junto com a frase dos metais
            linhas += [(b, r, 2, 1.0, False), (b + 3, r, 2, .85, False),
                       (b + 6, r + (12 if metade else 0), 1.5, .9, bool(metade))]
        elif metade == 0:
            linhas += [(0, r, 2.5, 1.0, False), (3, r, 1, .7, False), (6, r + 12, 1, .85, True),
                       (7, (ACORDES[acorde_em(n, 8)]["raiz"] - 1) if dois else sx, 1, .58, False)]
        elif n % 2 == 0 or dois:
            linhas += [(8, r, 2, .95, False), (10, q, 1, .65, False), (11, r, 1, .75, False),
                       (14, r + 12, 1, .8, True), (15, aprox, 1, .7, False)]
        else:
            linhas += [(8, r + 12, 1, .9, True), (10, r + 12, 1, .7, True), (11, r, 1, .8, False),
                       (14, q, 1, .7, False), (15, aprox, 1, .72, False)]
    if n == CARTELA:                                           # a fundamental cheia nos três acentos
        linhas = [(0, 38, 2.5, 1.0, False), (3, 38, 1, .7, False), (6, 38, 2.5, 1.0, False), (10, 38, 1.5, 1.0, False),
                  (12, 45, 1, .7, False), (14, 50, 1, .8, True), (15, aprox, 1, .7, False)]
    for p, m, d, v, est in linhas:
        if n == 26 and p >= 12 or n in RUFOS and p >= 14:      # o breque do bipe; a colcheia de ar antes das entradas
            continue
        if n == 26 and p == 11:
            d, v = 5.5, 0.62                                   # o ré do baixo fica soando no breque, com o violão
        som = baixo(m, d * SEMI * 0.92, v * rng.uniform(0.93, 1.03), est)
        colocar("baixo", quando(n, p) + rng.normal(0, 0.002), som)
        anotar("baixo", n, p, m, d, v)


def tocar_violao(n):
    s = secao(n)
    if n == 36:
        batida(quando(n, 0), ACORDES["D6"]["violao"] + [74], "f", 1.0, True, 2.3)
        for m in ACORDES["D6"]["violao"] + [74]:
            anotar("acordes", n, 0, m, 16, 1.0)
        return
    dois = not isinstance(HARMONIA[n], str)
    padrao = VIOLAO_DOIS if dois else (VIOLAO if n % 2 == 0 else VIOLAO_2)
    if n == CARTELA:
        padrao = VIOLAO_CARTELA
    if n == 35:
        padrao = "l..l..l.l..l..l."
    # o violão acompanha mais baixo quando há melodia por cima (o naipe nos temas, a flauta e o bandolim)
    nivel = {"entrada": 0.85, "respiro": 0.95, "tema": 0.66, "temaB": 0.62, "celular": 0.7, "volta": 0.70}.get(s, 0.9)
    toques = [p for p, c in enumerate(padrao) if c != "."]
    for i, p in enumerate(toques):
        if n == 26 and p >= 12 or n in RUFOS and p >= 14:
            continue
        tipo = padrao[p]
        fim = toques[i + 1] if i + 1 < len(toques) else 16
        if n == 26 and tipo != "m" and fim >= 12:
            fim = 16.5                                         # o último acorde fica soando no breque
        cordas = ACORDES[acorde_em(n, p)]["violao"]
        if n == 26 and fim > 16:
            cordas = [50, 62, 66, 74]                          # ré e fá#, sem lá: o lá do violão apagava o lá5 do bipe
        v = {"l": 0.92, "a": 0.95, "m": 0.5}[tipo] * nivel * (1.0 if p % 2 == 0 else 0.88)
        v *= rng.uniform(0.9, 1.08)
        batida(quando(n, p) + rng.normal(0, 0.003), cordas, tipo, v, p % 2 == 0, (fim - p) * SEMI)
        if tipo != "m":
            for m in cordas:
                anotar("acordes", n, p, m, min(fim - p, 6 if tipo == "l" else 1.6), v)


def melodia_metais(n, frase, vel=0.92, queda_no_fim=False, anota="melodia", fortes=()):
    """A frase no naipe: o trompete 1 na melodia e o trombone uma oitava abaixo (o trompete 2 entra nos acordes).
    As notas são articuladas (não emendam): frase de metais de baile. A força segue a frase: os tempos e as síncopes
    do motivo pesam mais, a linha cresce para a nota mais alta; `fortes` são as semicolcheias que a banda acentua."""
    aguda, grave = max(m for _, m, _ in frase), min(m for _, m, _ in frase)
    for i, (p, m, d) in enumerate(frase):
        dur = (d - 1.0 if d >= 4 else {3: 2.0, 2: 1.2, 1: 0.7}[d]) * SEMI
        acento = 1.0 if p % 4 == 0 or p in (3, 6, 11) else 0.84              # os tempos e as síncopes do motivo
        if p:                                                  # a frase cresce para a nota mais alta
            acento *= 0.86 + 0.14 * (m - grave) / max(1, aguda - grave)
        if p in fortes:
            acento = 1.0
        metais(quando(n, p), [m, None, m - 12], dur, vel * acento, queda=queda_no_fim and i == len(frase) - 1)
        anotar(anota, n, p, m, d, vel * acento)
        anotar("metais", n, p, m - 12, d, vel * acento)


def ataque(n, p, dur=1.0, vel=0.9, sobe=0):
    """Ataque curto do naipe no acorde do momento (sobe = inversão mais aguda)."""
    vozes = list(ACORDES[acorde_em(n, p)]["metais"])
    for _ in range(sobe):
        vozes = vozes[1:] + [vozes[0] + 12]
    metais(quando(n, p), vozes[::-1], dur * SEMI, vel)         # trompete 1 em cima, trombone embaixo
    for m in vozes:
        anotar("metais", n, p, m, dur, vel)


def melodia_leve(n, frase, vel=0.8, flauta_toca=True, anota="melodia"):
    """A frase na flauta (na altura escrita) e no bandolim (uma oitava abaixo); sem a flauta, só o bandolim."""
    for p, m, d in frase:
        if flauta_toca:
            som = flauta(m, (d - 0.35) * SEMI, vel * (1.0 if p % 4 == 0 else 0.9))
            colocar("flauta", quando(n, p) + 0.004 + rng.normal(0, 0.003), som, 0.22)
            anotar(anota, n, p, m, d, vel)
        bandolim(n, p, m - 12, d, vel * rng.uniform(0.9, 1.05))
        anotar("dobra" if flauta_toca else anota, n, p, m - 12, d, vel)


def montar():
    # ---- anacruse: o filme começa com som (três notas dos metais subindo para o ré, com a caixa)
    for k, (m, v) in enumerate(((69, 0.70), (71, 0.78), (73, 0.86))):
        t = GRADE - (3 - k) * SEMI
        metais(t, m, 0.75 * SEMI, v)
        for parte, nota in (("melodia", m), ("metais", m - 12)):
            notas.append({"parte": parte, "t": round(t, 4), "midi": nota, "dur": round(0.75 * SEMI, 4), "vel": v})
        colocar("caixa", t + rng.normal(0, 0.002), caixa(0.35 + 0.2 * k, k < 2), 0.05)
        colocar("chimbal", t, chimbal(0.5 + 0.15 * k), 0.28)
    for n in range(37):
        tocar_bateria(n)
        tocar_baixo(n)
        tocar_violao(n)
    for n, tipo in VIRADAS.items():
        virada(n, tipo)
    # ---- pratos de ataque nas entradas
    for n, v in ((0, 0.5), (6, 1.0), (18, 1.0), (22, 0.5), (30, 0.9), (36, 1.0)):
        colocar("prato", quando(n, 0), prato(v, 2.3 if n == 36 else 1.3), 0.15)
    for p, v in zip(ACENTOS, (0.9, 0.6, 0.6)):                 # a cartela: um prato por acento, o primeiro mais forte
        colocar("prato", quando(CARTELA, p), prato(v, 1.3 if p == 0 else 0.7), 0.15)
    # ---- entrada (0-5): o motivo já no primeiro compasso (flauta e bandolim), a resposta dos metais e a subida
    ataque(0, 0, 1.6, 0.95, sobe=1)
    melodia_leve(0, A1, 0.9)
    melodia_leve(1, A2[:1], 0.9)
    melodia_metais(1, [(8, 69, 2), (10, 74, 3)], 0.88, fortes=(8, 10))       # 3,45 s: o título (lá-ré), com acento,
    melodia_leve(1, [(8, 81, 2), (10, 86, 3)], 0.7, flauta_toca=False, anota="dobra")   # o bandolim e a caixa (no fim)
    melodia_metais(2, B2, 0.85)                                # a resposta: a célula do tema B (fá# lá fá# ré)
    melodia_metais(3, A2[1:], 0.85)                            # lá ré fá#, que sobe para o sol maior
    for p, v in ((0, .8), (3, .8), (6, .85), (10, .85), (13, .9)):
        ataque(4, p, 1.2 if p in (6, 13) else 0.9, v)
    for p, v in ((0, .88), (3, .88), (6, .92)):
        ataque(5, p, 1.2 if p == 6 else 0.9, v, sobe=1)
    melodia_metais(5, [(8, 76, 2), (10, 79, 2), (12, 81, 2), (14, 79, 2)], 0.9)       # mi sol lá sol | fá#
    # ---- tema A (6-13)
    for k, frase in enumerate(TEMA_A):
        melodia_metais(6 + k, frase, 0.95, queda_no_fim=(k == 7))
    ataque(7, 6, 0.9, 0.85)
    ataque(7, 8, 1.3, 0.9)
    ataque(9, 14, 1.4, 0.9)
    # ---- respiro (14-17): a banda mais leve; a flauta e o bandolim adiantam o tema B e os metais respondem
    for k, frase in enumerate(TEMA_B):
        melodia_leve(14 + k, frase[:-1] if k == 3 else frase, 0.8)
    colocar("agogo", quando(14, 4), agogo(1, 1.0), 0.45)       # 28,95 s: as fichas aparecem
    melodia_metais(15, [(12, 66, 2), (14, 69, 2)], 0.7, anota="metais")      # resposta dos metais: fá# lá
    for p, v in ((8, .7), (11, .78), (14, .88)):
        ataque(17, p, 1.4, v, sobe=1)
    # ---- tema B (18-21)
    for k, frase in enumerate(TEMA_B):
        melodia_metais(18 + k, frase, 0.95)
    ataque(19, 13, 0.9, 0.85)
    ataque(19, 14, 1.4, 0.9)
    ataque(21, 14, 1.5, 0.95, sobe=1)
    # ---- parte do celular (22-29): o tema A na flauta e no bandolim; os metais respondem
    cel = [A1, A2, A3, A4, A1[:5], A6, A7, A8[:3]]             # no compasso 26 o bipe (lá-mi) fecha o motivo
    for k, frase in enumerate(cel):
        melodia_leve(22 + k, frase, 0.9)
    ataque(23, 6, 0.9, 0.75)
    ataque(23, 8, 1.3, 0.8)
    melodia_metais(25, [(12, 76, 2), (14, 79, 2)], 0.8, anota="metais")      # mi sol | fá#
    metais(quando(27, 0), [76, 72, 69], 1.0 * SEMI, 0.85)      # 54,45 s: a banda volta depois do breque (lá dó mi)
    for m in (76, 72, 69):
        anotar("metais", 27, 0, m, 1.0, 0.85)
    melodia_metais(29, [(8, 69, 2), (10, 73, 2), (12, 76, 2), (14, 79, 2)], 0.92)     # lá dó# mi sol | fá#
    # ---- a volta do tema (30-33)
    for k, frase in enumerate(TEMA_A[4:]):
        melodia_metais(30 + k, frase, 1.0, queda_no_fim=(k == 3))
    # ---- fecho (34-36): o motivo com a banda acentuando 68,45 / 69,20 / 69,70, a cadência e o acorde final
    melodia_metais(CARTELA, A1, 1.0, fortes=ACENTOS)
    melodia_metais(35, A7, 1.0)
    for p in (0, 3, 6, 8, 11, 14):                             # a cadência em bloco (ninguém bate exatamente junto)
        colocar("bumbo", quando(35, p) + rng.normal(0, 0.0015), bumbo(0.95))
        colocar("caixa", quando(35, p) + rng.normal(0, 0.002), caixa(0.8 if p != 14 else 0.95), 0.05)
        colocar("chimbal", quando(35, p) + rng.normal(0, 0.002), chimbal(0.9), 0.28)
    metais(quando(36, 0), [86, 74, 62], 0.6, 1.0)              # o naipe fecha em oitavas, curto (ataca, cresce, corta)
    for m in (86, 74, 62):
        anotar("melodia" if m == 86 else "metais", 36, 0, m, 5, 1.0)
    colocar("bumbo", quando(36, 0), bumbo(1.0))
    colocar("caixa", quando(36, 0) + rng.uniform(0, 0.002), caixa(1.0), 0.05)
    colocar("palmas", quando(36, 0) + rng.uniform(0, 0.004), palmas(1.0), -0.1)
    colocar("surdo", quando(36, 0) + rng.uniform(0, 0.003), surdo(1.0), -0.15)
    colocar("agogo", quando(36, 0), agogo(1, 0.8), 0.45)
    # os três músicos do naipe (posição, ganho, desafinação em cents)
    linha_de_metal("trompete1", 0.12, 1.0, -3.0)
    linha_de_metal("trompete2", 0.36, 0.72, 4.0)
    linha_de_metal("trombone", -0.25, 0.85, -2.0)
    # 3,45 s, o título na tela: a caixa bate junto com os metais (fica por último para não mudar o sorteio da
    # humanização de tudo o que vem antes)
    colocar("caixa", quando(1, 8) + rng.normal(0, 0.002), caixa(0.92 * rng.uniform(0.92, 1.0)), 0.05)


def limitar(x, teto, antecipa=0.004, soltura=0.07):
    """Limitador com antecipação: o ganho começa a baixar 4 ms antes do pico, em rampa, e volta em ~70 ms (queda
    exponencial da redução). Nada de recorte: só o volume muda. Devolve o sinal e a maior redução (dB)."""
    L = int(antecipa * SR)
    pico = maximum_filter1d(np.abs(x).max(axis=1), 2 * L + 1)
    falta = np.maximum(20 * np.log10(np.maximum(pico, 1e-9) / teto), 0.0)       # redução pedida, em dB
    # seguidor com soltura exponencial: r[i] = max(falta[k] * exp(-(i - k) / tau)), feito com um máximo acumulado
    k = np.arange(len(falta)) / (soltura * SR)
    r = np.exp(np.maximum.accumulate(np.where(falta > 0, np.log(np.maximum(falta, 1e-12)), -1e9) + k) - k)
    r = uniform_filter1d(uniform_filter1d(r, L), L)                             # a rampa de ataque
    return x * (10 ** (-r / 20))[:, None], float(r.max())


# Mixagem: (nível, quanto vai para a sala) de cada pista. O grave (bumbo, surdo, baixo) fica contido: o celular não
# o toca e ele gasta o volume da faixa. Os metais não passam de 0.60 (mais altos, ficam expostos) e o envio de sala
# deles é o que os faz soar metais. O prato de ataque marca as entradas sem tomar a frente (mais alto, vira chiado)
NIVEIS = {"bumbo": (0.80, 0.02), "caixa": (0.78, 0.14), "chimbal": (0.36, 0.06), "prato": (0.30, 0.15),
          "palmas": (0.56, 0.18), "ganza": (0.18, 0.08), "tamborim": (0.48, 0.16), "agogo": (0.24, 0.16),
          "surdo": (0.42, 0.05), "baixo": (0.45, 0.02), "violao": (0.34, 0.14), "bandolim": (0.52, 0.20),
          "metais": (0.60, 0.30), "flauta": (0.22, 0.28)}
CRISTA = 14.4                    # o limitador próprio deixa os picos até 14,4 dB acima do volume médio (RMS)
# Dinâmica das partes (compasso, dB): a entrada meio decibel abaixo a partir do compasso 2, o respiro e a parte do
# celular um pouco abaixo, a volta do tema um pouco acima, a cadência do compasso 35 um pouco abaixo dos acentos da
# cartela. O ganho muda em rampa de meio segundo centrada no ponto dado: nos pontos "x.875" a subida acaba
# exatamente na barra da entrada seguinte (compassos 6, 18, 30 e 36)
DINAMICA = [(-1, 0.0), (2, -0.5), (5.875, 0.0), (14, -1.2), (17.5, -0.6), (17.875, 0.0), (22, -0.4), (29.5, 0.0),
            (29.875, 0.6), (35, -0.6), (35.875, 0.0)]


def tratar(nome, x):
    """Equalização de cada pista: corpo do violão e do bandolim, fase dos metais, saturação leve na bateria."""
    if nome == "violao":
        return filtro(sino(sino(filtro(x, "high", 110), 210, 4, 2.0), 420, 2, 2.0), "low", 7000)
    if nome == "bandolim":
        return filtro(sino(filtro(x, "high", 200), 420, 4, 2.0), "low", 5500)
    if nome == "metais":
        return passa_tudo(x, (350, 700, 1400, 2800, 5000))
    if nome == "baixo":
        return filtro(x, "high", 38)
    if nome in ("bumbo", "caixa"):                             # tira a ponta dos picos da bateria
        m = np.abs(x).max() + 1e-9
        return np.tanh(1.3 * x / m) * m / 1.3
    return x


def mixar():
    """Junta as pistas com a sala (curta, uma resposta diferente por canal) e controla os picos."""
    seco = np.zeros((N, 2))
    manda = np.zeros((N, 2))
    for nome, (nivel, sala) in NIVEIS.items():
        x = tratar(nome, pistas[nome])
        seco += nivel * x
        manda += nivel * sala * x
    t = np.arange(int(1.3 * SR)) / SR
    ir = np.random.default_rng(99).standard_normal((len(t), 2)) * np.exp(-t / 0.19)[:, None]
    ir[:int(0.004 * SR)] = 0
    ir = filtro(filtro(ir, "low", 6000), "high", 250)
    ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
    mix = seco + np.stack([fftconvolve(manda[:, c], ir[:, c])[:N] for c in range(2)], axis=1)
    mix = filtro(mix, "high", 40)                              # abaixo disso só se gasta volume
    mix = prateleira(mix, 3500, 2.0)                           # um pouco mais de brilho no conjunto
    mix = filtro(mix, "low", 10000, 4)                         # sem o chiado acima de 10 kHz
    # a dinâmica das partes
    quando_muda, ganhos, anterior = [], [], DINAMICA[0][1]
    for c, g in DINAMICA:
        quando_muda += [GRADE + c * COMP - 0.25, GRADE + c * COMP + 0.25]
        ganhos += [anterior, g]
        anterior = g
    mix *= (10 ** (np.interp(np.arange(N) / SR, quando_muda, ganhos) / 20))[:, None]
    # picos: saturação suave do conjunto e limitador (a mixagem do filme leva tudo a -15 LUFS com teto de -3 dBTP)
    teto = np.sqrt(np.mean(mix ** 2)) * 10 ** (CRISTA / 20)
    mix = np.tanh(mix / (teto * 1.6)) * teto * 1.6
    mix, tirou = limitar(mix, teto)
    de, ate = int((DUR - 0.50) * SR), int((DUR - 0.12) * SR)
    mix[de:ate] *= (np.cos(np.linspace(0, np.pi / 2, ate - de)) ** 2)[:, None]
    mix[ate:] = 0
    mix *= 10 ** (-3 / 20) / np.abs(mix).max()
    return mix, tirou


def principal():
    montar()
    mix, tirou = mixar()
    pcm = (np.clip(mix, -1, 1) * 32767).astype("<i2")
    with wave.open(str(aqui / "trilha.wav"), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    print(f"trilha.wav {DUR} s (limitador próprio tirou até {tirou:.1f} dB)")
    if "--notas" in sys.argv:
        notas.sort(key=lambda e: (e["t"], e["parte"], e["midi"]))
        linhas = ",\n".join(json.dumps(e, ensure_ascii=False) for e in notas)
        (aqui / "notas.json").write_text("[\n" + linhas + "\n]\n", encoding="utf-8")
        print(f"notas.json: {len(notas)} notas")


if __name__ == "__main__":
    principal()
