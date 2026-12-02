"""Mixagem da prévia: a trilha, o bipe do Atualizar e os sons das duas passagens de cena, nos tempos de eventos.json;
e, quando ligados no roteiro.json ("som"), os cliques dos toques na tela, a locução com o pedido do cliente, o
burburinho e os sons da impressão (impressora com a guilhotina, gaveta, papel). O filme entregue está sem a voz
sintética e sem os sons da impressão, a pedido do dono, e sem os cliques dos toques: eles caem fora do tempo da
música e, por cima de uma batida firme, soariam como erro de percussão (a imagem já mostra cada toque).
Com a locução ligada, a trilha abaixa sozinha durante as falas.
Grava audio/mix.wav (48 kHz, estéreo), com volume final em -15 LUFS."""
import json
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import minimum_filter1d
from scipy.signal import butter, fftconvolve, lfilter, resample_poly, sosfilt

aqui = Path(__file__).resolve().parent
linha = json.loads((aqui / "eventos.json").read_text(encoding="utf-8"))
# o que entra no som (roteiro.json, "som"; o que não estiver lá entra)
SOM = {"locucao": True, "burburinho": True, "impressora": True, "gaveta": True, "papel": True, "toques": True,
       **linha.get("som", {})}
SR = 48000
DUR = linha["duracao"]
N = int(DUR * SR)
rng = np.random.default_rng(3)


def ler(arquivo):
    with wave.open(str(arquivo), "rb") as w:
        taxa, canais = w.getframerate(), w.getnchannels()
        dados = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float64) / 32768
    dados = dados.reshape(-1, canais)
    if taxa != SR:
        dados = resample_poly(dados, SR, taxa, axis=0)
    if canais == 1:
        dados = np.repeat(dados, 2, axis=1)
    return dados


def filtro(x, tipo, f, ordem=2):
    return sosfilt(butter(ordem, f, tipo, fs=SR, output="sos"), x, axis=0)


def db(v):
    return 10 ** (v / 20)


def colocar(pista, t, sinal, pan=0.0, ganho=1.0):
    i = int(round(t * SR))
    if i >= N or i + len(sinal) <= 0:
        return
    if sinal.ndim == 1:
        sinal = np.stack([sinal * np.cos((pan + 1) * np.pi / 4), sinal * np.sin((pan + 1) * np.pi / 4)], axis=1)
    sinal = sinal[: N - i] * ganho
    pista[i:i + len(sinal)] += sinal


def comprimir(x, limiar_db=-20, razao=3.0, ataque=0.005, soltura=0.12):
    """Compressor simples (nível RMS por envelope)."""
    nivel = np.abs(x).max(axis=1)
    env = np.zeros_like(nivel)
    a_at, a_so = np.exp(-1 / (ataque * SR)), np.exp(-1 / (soltura * SR))
    e = 0.0
    for i, v in enumerate(nivel):
        coef = a_at if v > e else a_so
        e = coef * e + (1 - coef) * v
        env[i] = e
    env_db = 20 * np.log10(np.maximum(env, 1e-6))
    reducao = np.where(env_db > limiar_db, (env_db - limiar_db) * (1 - 1 / razao), 0.0)
    return x * db(-reducao)[:, None]


def lufs(x):
    """Volume integrado (ITU-R BS.1770: filtro K e portas de -70 e -10 LU)."""
    # filtro K: prateleira de agudos + passa-altas (coeficientes para 48 kHz)
    b1, a1 = [1.53512485958697, -2.69169618940638, 1.19839281085285], [1.0, -1.69065929318241, 0.73248077421585]
    b2, a2 = [1.0, -2.0, 1.0], [1.0, -1.99004745483398, 0.99007225036621]
    y = lfilter(b2, a2, lfilter(b1, a1, x, axis=0), axis=0)
    bloco, passo = int(0.4 * SR), int(0.1 * SR)
    energias = np.array([np.mean(y[i:i + bloco] ** 2, axis=0).sum() for i in range(0, len(y) - bloco, passo)])
    l = -0.691 + 10 * np.log10(np.maximum(energias, 1e-12))
    energias = energias[l > -70]
    rel = -0.691 + 10 * np.log10(energias.mean()) - 10
    l = -0.691 + 10 * np.log10(np.maximum(energias, 1e-12))
    return -0.691 + 10 * np.log10(energias[l > rel].mean())


def pico_real(x):
    """Pico entre as amostras (4x), amostra por amostra."""
    acima = np.abs(resample_poly(x, 4, 1, axis=0)).max(axis=1)
    p = acima[: 4 * len(x)].reshape(len(x), 4).max(axis=1)
    return np.maximum(p, np.roll(p, 1))


def pico_db(x):
    return 20 * np.log10(pico_real(x).max())


def limitar(x, teto_db, antecipa=0.005, soltura=0.08):
    """Limitador com antecipação (feito sobre o arquivo inteiro): o ganho começa a baixar 5 ms antes do pico, em
    rampa, e volta em ~80 ms. Nada de recorte: só o volume muda, devagar, e o pico entre as amostras fica no teto.
    Devolve o sinal limitado e a maior redução (dB)."""
    alvo = np.minimum(1.0, db(teto_db) / np.maximum(pico_real(x), 1e-9))
    L = int(antecipa * SR)
    h = minimum_filter1d(alvo, size=2 * L + 1, mode="nearest")
    a = np.exp(-1 / (soltura * SR))
    r = np.ones_like(h)
    g = 1.0
    # só percorre os trechos com redução (e a volta, até 8 vezes a soltura depois)
    reduz = np.cumsum(h < 1)
    K = int(soltura * SR * 8)
    perto = reduz - np.concatenate([np.zeros(K, dtype=reduz.dtype), reduz[:-K]]) > 0
    for i in np.flatnonzero(perto):
        v = h[i]
        g = v if v < g else v + (g - v) * a
        r[i] = g
    # rampa de ataque: média dos últimos 5 ms (no pico, o ganho já chegou ao mínimo)
    c = np.concatenate([[0.0], np.cumsum(r)])
    i = np.arange(len(r))
    ini = np.maximum(i - L, 0)
    ganho = (c[i + 1] - c[ini]) / (i + 1 - ini)
    return x * ganho[:, None], -20 * np.log10(ganho.min())


def girar_fase(x, frequencias=(120, 240, 480, 960)):
    """Rotador de fase (filtros passa-tudo): não muda o timbre, mas deixa a onda da voz mais simétrica e baixa os
    picos em ~2,5 dB, o que poupa o limitador."""
    for f in frequencias:
        w0 = 2 * np.pi * f / SR
        alfa = np.sin(w0) / (2 * 0.7)
        x = lfilter([1 - alfa, -2 * np.cos(w0), 1 + alfa], [1 + alfa, -2 * np.cos(w0), 1 - alfa], x, axis=0)
    return x


# ---------------------------------------------------------------- vozes
locucao = np.zeros((N, 2))
cliente = np.zeros((N, 2))
for f in linha["falas"] if SOM["locucao"] else []:
    voz = ler(aqui / "vozes" / f"{f['id']}.wav")
    if f["cliente"]:
        # Do outro lado do balcão: mais longe, com a sala, um pouco à esquerda
        voz = filtro(voz, "band", [260, 4200])
        tt = np.arange(int(0.6 * SR)) / SR
        ir = rng.standard_normal((len(tt), 2)) * np.exp(-tt / 0.09)[:, None]
        ir = filtro(ir, "low", 4000)
        ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
        sala = np.stack([fftconvolve(voz[:, c], ir[:, c]) for c in range(2)], axis=1)
        voz = np.vstack([voz, np.zeros((len(sala) - len(voz), 2))]) * 0.75 + sala * 0.45
        mono = voz.mean(axis=1)
        colocar(cliente, f["inicio"], mono, pan=-0.25)
    else:
        voz = filtro(voz, "high", 85)
        # presença (2,5-5 kHz) para a fala ficar clara no celular
        voz = voz + 0.25 * filtro(voz, "band", [2500, 5000])
        voz = comprimir(voz, -24, 3.0, ataque=0.004, soltura=0.09)
        colocar(locucao, f["inicio"], voz[:, 0])
# A locução sai com os picos controlados antes da soma: pico real até 11 dB acima do volume dela (assim o
# limitador final quase não trabalha e não mexe na voz)
if SOM["locucao"]:
    locucao = girar_fase(locucao)
    locucao, reducao = limitar(locucao, lufs(locucao) + 11.0)
    print(f"locução: limitador tirou até {reducao:.1f} dB")
    locucao *= db(-3) / max(1e-9, np.abs(locucao).max())
    cliente *= db(-9) / max(1e-9, np.abs(cliente).max())
else:
    print("sem locução (roteiro.json, \"som\"): as falas ficam só nas legendas")

# ---------------------------------------------------------------- sons físicos


def toque(agudo=False):
    t = np.arange(int(0.05 * SR)) / SR
    clique = filtro(rng.standard_normal(len(t)), "band", [2500, 7000] if agudo else [1800, 5500]) * np.exp(-t / 0.0018)
    corpo = np.sin(2 * np.pi * (260 if agudo else 170) * t) * np.exp(-t / 0.012)
    return 0.5 * clique + 0.35 * corpo


def impressora(dur):
    t = np.arange(int((dur + 0.32) * SR)) / SR
    ativo = (t < dur).astype(float)
    ativo = np.convolve(ativo, np.ones(int(0.012 * SR)) / int(0.012 * SR), mode="same")
    # motor de passo: zumbido agudo com as linhas da impressão (sobe e desce conforme o que imprime)
    f0 = 1150 * (1 + 0.02 * np.sin(2 * np.pi * 7 * t))
    fase = 2 * np.pi * np.cumsum(f0) / SR
    serra = 2 * ((fase / (2 * np.pi)) % 1) - 1
    linhas = 0.6 + 0.4 * (np.sin(2 * np.pi * 96 * t) > 0)
    densidade = np.repeat(rng.uniform(0.55, 1.0, int(len(t) / (0.05 * SR)) + 2), int(0.05 * SR))[: len(t)]
    densidade = np.convolve(densidade, np.ones(240) / 240, mode="same")
    motor = filtro(serra, "band", [700, 5200]) * linhas * densidade * 0.55
    atrito = filtro(rng.standard_normal(len(t)), "band", [2200, 9000]) * 0.18 * densidade
    som = (motor + atrito) * ativo
    # guilhotina no fim: um zumbido curto do motor e dois estalos
    tc = t - dur
    corte = np.where((tc >= 0) & (tc < 0.08), np.sin(2 * np.pi * 310 * tc) * 0.35, 0.0)
    # (os estalos têm 2 ms de subida: estalo seco demais faz a compressão AAC passar do teto)
    for atraso, f, amp in [(0.075, 2400, 0.55), (0.075, 760, 0.45), (0.16, 1900, 0.38)]:
        ta = np.maximum(tc - atraso, 0)
        corte += np.where(tc >= atraso, np.sin(2 * np.pi * f * ta) * (1 - np.exp(-ta / 0.002)) * np.exp(-ta / 0.014) * amp, 0.0)
    estalo = filtro(rng.standard_normal(len(t)), "band", [1500, 7000])
    te = np.maximum(tc - 0.075, 0)
    corte += np.where((tc >= 0.075) & (tc < 0.105), estalo * 0.4 * (1 - np.exp(-te / 0.002)), 0.0)
    return som * 0.8 + filtro(corte, "low", 9000)


def gaveta():
    t = np.arange(int(0.6 * SR)) / SR
    trava = np.sin(2 * np.pi * 1150 * t) * np.exp(-t / 0.008) * 0.7 + np.sin(2 * np.pi * 320 * t) * np.exp(-t / 0.02) * 0.5
    trilho = filtro(rng.standard_normal(len(t)), "band", [900, 3800]) * np.clip((t - 0.03) / 0.03, 0, 1) * \
        np.exp(-np.maximum(t - 0.06, 0) / 0.12) * 0.35 * (0.7 + 0.3 * np.sin(2 * np.pi * 38 * t))
    tb = t - 0.30
    batida = np.where(tb >= 0, np.sin(2 * np.pi * 110 * tb) * np.exp(-np.maximum(tb, 0) / 0.07) * 0.9, 0.0)
    batida += np.where(tb >= 0, filtro(rng.standard_normal(len(t)), "band", [2000, 6000]) * np.exp(-np.maximum(tb, 0) / 0.01) * 0.4, 0.0)
    return trava + trilho + batida


def papel():
    t = np.arange(int(0.22 * SR)) / SR
    graos = (rng.random(len(t)) < 0.06).astype(float) * rng.uniform(0.3, 1.0, len(t))
    rasgo = filtro(graos + 0.15 * rng.standard_normal(len(t)), "band", [1500, 9000])
    return rasgo * np.sin(np.pi * np.clip(t / 0.22, 0, 1)) ** 0.6 * 0.9


def passagem():
    t = np.arange(int(0.7 * SR)) / SR
    env = np.sin(np.pi * t / 0.7) ** 2
    ruido = rng.standard_normal(len(t))
    baixo = filtro(ruido, "band", [300, 1400]) * (1 - t / 0.7)
    alto = filtro(ruido, "band", [1400, 5000]) * (t / 0.7)
    return (baixo + alto) * env * 0.22


def atualizar():
    t = np.arange(int(0.35 * SR)) / SR
    a = np.sin(2 * np.pi * 880 * t) * np.exp(-t / 0.05) * (t < 0.12)
    tb = t - 0.09
    b = np.where(tb >= 0, np.sin(2 * np.pi * 1320 * tb) * np.exp(-np.maximum(tb, 0) / 0.08), 0.0)
    return (a + b) * 0.18


efeitos = np.zeros((N, 2))
impressoes = np.zeros((N, 2))
# Com os cliques ligados e sem a locução a trilha fica inteira, sem abaixar: os toques sobem 4 dB para continuarem
# audíveis, como um clique discreto junto do dedo (na altura das batidas da percussão, não acima delas)
mais = 0 if SOM["locucao"] else 4
for e in linha["efeitos"]:
    tipo = e["tipo"]
    if tipo == "toque" and SOM["toques"]:
        colocar(efeitos, e["t"] - 0.01, toque(), pan=0.15, ganho=db(-12 + mais))
    elif tipo == "toque_celular" and SOM["toques"]:
        colocar(efeitos, e["t"] - 0.01, toque(True), pan=-0.1, ganho=db(-14 + mais))
    elif tipo == "impressora" and SOM["impressora"]:
        colocar(impressoes, e["t"], impressora(e["dur"]), pan=-0.3, ganho=db(-3))
    elif tipo == "gaveta" and SOM["gaveta"]:
        colocar(efeitos, e["t"], gaveta(), pan=0.05, ganho=db(-6))
    elif tipo == "papel" and SOM["papel"]:
        colocar(efeitos, e["t"], papel(), pan=-0.1, ganho=db(-8))
    elif tipo == "passagem":
        colocar(efeitos, e["t"] - 0.35, passagem(), ganho=db(-10))

# ---------------------------------------------------------------- trilha e burburinho


def envelope(sinal, ataque, soltura):
    nivel = np.abs(sinal).max(axis=1)
    janela = int(0.02 * SR)
    nivel = np.sqrt(np.convolve(nivel ** 2, np.ones(janela) / janela, mode="same"))
    saida = np.zeros_like(nivel)
    a_at, a_so = np.exp(-1 / (ataque * SR)), np.exp(-1 / (soltura * SR))
    e = 0.0
    for i, v in enumerate(nivel):
        coef = a_at if v > e else a_so
        e = coef * e + (1 - coef) * v
        saida[i] = e
    return saida


trilha = ler(aqui / "trilha.wav")[:N]
trilha = np.vstack([trilha, np.zeros((N - len(trilha), 2))])
# a trilha entra sempre com o mesmo volume (-19,8 LUFS antes de abaixar nas falas), qualquer que seja o pico do arquivo
trilha *= db(-19.8 - lufs(trilha))

# O bipe do Atualizar entra depois da trilha, porque o volume dele depende dela: a conta põe o bipe 3 dB acima da
# música na faixa das duas notas dele (lá5 e mi6), os dois medidos na média dos canais, e o volume fica entre -18 e
# -6 dB. (Os 6 dB da conta valem para o bipe antes de ir para o centro, onde cada canal leva cos 45° dele: 3 dB a
# menos.) Assim, se a música abre um breque para o bipe, ele abaixa junto e não fica gritando sozinho; se a música
# toca cheia (é o caso da trilha eletronico), a conta pede mais que -6 dB e ele entra nesse teto, o volume de sempre.
FAIXA_BIPE = [780, 1480]


def nivel_na_faixa(sinal, faixa):
    return np.sqrt(np.mean(filtro(sinal.mean(axis=1) if sinal.ndim > 1 else sinal, "band", faixa, 4) ** 2) + 1e-20)


for e in linha["efeitos"]:
    if e["tipo"] == "atualizar":
        bipe = atualizar()
        i = int(round(e["t"] * SR))
        musica = nivel_na_faixa(trilha[i:i + len(bipe)], FAIXA_BIPE)
        pedido = db(6) * musica / (nivel_na_faixa(bipe, FAIXA_BIPE) * db(-2))
        ganho = float(np.clip(pedido, db(-18), db(-6)))
        colocar(efeitos, e["t"], bipe, ganho=ganho)
        print(f"bipe do Atualizar em {20 * np.log10(ganho):.1f} dB (a conta pedia {20 * np.log10(pedido):+.1f} dB; "
              "o volume fica entre -18 e -6)")
fala = locucao + cliente
env_fala = envelope(fala, 0.04, 0.45)
env_imp = envelope(impressoes, 0.03, 0.30)
# Abaixa a trilha 9 dB com fala e 5 dB com a impressora
abaixa = np.clip(env_fala / (0.05 + env_fala), 0, 1) * 9 + np.clip(env_imp / (0.03 + env_imp), 0, 1) * 5
trilha *= db(-abaixa)[:, None]

ambiente = np.zeros((N, 2))
if SOM["burburinho"]:          # (é feito com as vozes sintéticas: sai junto com a locução)
    if not (aqui / "ambiente.wav").exists():
        # o burburinho fica guardado em FLAC (menor); refaz o WAV com o ffmpeg
        import subprocess
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", str(aqui / "ambiente.flac"),
                        str(aqui / "ambiente.wav")], check=True)
    ambiente = ler(aqui / "ambiente.wav")[:N]
    ambiente = np.vstack([ambiente, np.zeros((N - len(ambiente), 2))])
    t = np.arange(N) / SR
    m = linha["momentos"]
    # Mais alto no começo (o balcão da festa), baixo no meio, sobe um pouco no celular (a equipe continua vendendo)
    nivel_amb = np.interp(t, [0, 0.3, m["cena2"] - 0.75, m["cena2"] + 0.25, m["celular"], m["celular"] + 0.8,
                              m["cena7"] - 0.5, m["cena7"] + 0.5, DUR - 3, DUR],
                          [-60, -16, -16, -27, -27, -21, -21, -28, -28, -60])
    ambiente *= db(nivel_amb)[:, None]
    ambiente *= db(-abaixa * 0.4)[:, None]

# Com a locução ligada: a impressora fica audível, mas abaixo da voz (as impressões caem nas pausas da locução); a
# trilha fica ~12 LU abaixo da locução durante a fala e aparece nas pausas e cartelas; o pedido do cliente, ~5 LU
# abaixo da locução (longe, do outro lado do balcão, mas audível logo no começo).
# Sem a locução, sem os sons da impressão e sem os cliques dos toques (o filme entregue): sobram a trilha, inteira,
# o bipe do Atualizar e as duas passagens de cena.
mix = (locucao * db(0) + cliente * db(5) + trilha + ambiente * db(-4) + efeitos * db(-2) + impressoes * db(-2))

# ---------------------------------------------------------------- volume final (-15 LUFS, pico -3 dBTP)
# Teto em -3 dBTP: a compressão AAC do MP4 cria picos entre as amostras; com folga de 2 dB o arquivo final fica
# abaixo de -1 dBTP.
alvo = -15.0
bruto, ganho_fixo = mix.copy(), 1.0
for _ in range(4):
    g = db(alvo - lufs(mix))
    mix *= g
    ganho_fixo *= g
    if pico_db(mix) <= -3.0 and abs(lufs(mix) - alvo) < 0.05:
        break
    mix, _ = limitar(mix, -3.1)
# o quanto o limitador tirou, somando as passadas (o mesmo ganho nos dois canais: basta comparar com a soma original)
forte = np.abs(bruto).max(axis=1) > 1e-3
razao = np.abs(mix[forte]).max(axis=1) / (np.abs(bruto[forte]).max(axis=1) * ganho_fixo)
reducao = max(0.0, -20 * np.log10(max(razao.min(), 1e-9)))
acima_1db = np.count_nonzero(razao < db(-1)) / SR
print(f"volume {lufs(mix):.1f} LUFS, pico {pico_db(mix):.1f} dBTP (limitador final tirou até {reducao:.1f} dB; "
      f"mais de 1 dB em {acima_1db:.2f} s do filme)")

pcm = (np.clip(mix, -1, 1) * 32767).astype("<i2")
with wave.open(str(aqui / "mix.wav"), "wb") as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(SR)
    w.writeframes(pcm.tobytes())
print("mix.wav pronto")
