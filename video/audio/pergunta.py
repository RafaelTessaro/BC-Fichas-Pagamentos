"""Entonação de pergunta nas falas em que a voz sintética faz a pergunta como afirmação.

Em "Pagou com vinte reais?" o Piper sobe o tom no "-te" de "vinte" e desce em "reais", o desenho de uma afirmação.
Este passo refaz só o tom da fala com o vocoder WORLD (pyworld, offline): do começo do "-te" até a sílaba tônica final
o tom fica grave, e nela ele sobe até o fim, como numa pergunta. A duração e as palavras não mudam, e o começo da fala
(até o ponto mais silencioso antes do "-te") fica com o som original do Piper.

Os tempos (s, dentro da fala) ficam no roteiro.json, no campo "pergunta" da fala: {"de": começo do "-te",
"sobe": começo da sílaba tônica final, "ate": fim da voz, "grave": Hz, "agudo": Hz}. Eles valem para a tomada gravada
em audio/vozes. Se a fala for gerada de novo (locucao.py), veja o tom da tomada nova com --mostrar e acerte os tempos.

Uso: python pergunta.py                 (aplica em todas as falas com "pergunta")
     python pergunta.py --mostrar l3a   (mostra o tom e o volume da tomada, a cada 10 ms)
A tomada sem o ajuste fica em vozes/<id>-sem-pergunta.wav; o ajuste sempre parte dela, então rodar de novo não acumula."""
import json
import shutil
import sys
import wave
from pathlib import Path

import numpy as np
import pyworld as pw

aqui = Path(__file__).resolve().parent
vozes = aqui / "vozes"
roteiro = json.loads((aqui.parent / "roteiro.json").read_text(encoding="utf-8"))["falas"]
QUADRO = 5.0                                   # ms entre as análises do WORLD


def ler(caminho):
    with wave.open(str(caminho)) as w:
        taxa = w.getframerate()
        return np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float64) / 32768, taxa


def gravar(caminho, audio, taxa):
    with wave.open(str(caminho), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(taxa)
        w.writeframes((np.clip(audio, -1, 1) * 32767).astype(np.int16).tobytes())


def tomada(fid):
    """A tomada sem o ajuste (guarda uma cópia na primeira vez)."""
    original = vozes / f"{fid}-sem-pergunta.wav"
    if not original.exists():
        shutil.copy(vozes / f"{fid}.wav", original)
    return original


def mostrar(fid):
    x, taxa = ler(tomada(fid))
    f0, t = pw.harvest(x, taxa, frame_period=10.0, f0_floor=60, f0_ceil=400)
    for tt, f in zip(t, f0):
        trecho = x[int(tt * taxa):int((tt + 0.01) * taxa)]
        volume = 20 * np.log10(np.sqrt(np.mean(trecho ** 2)) + 1e-9) if len(trecho) else -120
        if volume > -50:
            print(f"{tt:5.2f} s  tom {f:5.0f} Hz  volume {volume:5.1f} dB  " + "#" * int(f / 10))


def perguntar(x, taxa, p):
    f0, t = pw.harvest(x, taxa, frame_period=QUADRO, f0_floor=60, f0_ceil=400)
    f0 = pw.stonemask(x, f0, t, taxa)
    envelope = pw.cheaptrick(x, f0, t, taxa)
    aperiodicidade = pw.d4c(x, f0, t, taxa)
    # o tom de partida é o que a voz já tinha no começo do "-te"
    i = np.searchsorted(t, p["de"])
    perto = f0[max(0, i - 2):i + 1]
    partida = float(np.median(perto[perto > 0])) if np.any(perto > 0) else p["grave"]
    alvo = f0.copy()
    for k, tt in enumerate(t):
        if f0[k] <= 0 or tt < p["de"]:
            continue
        if tt < p["sobe"]:                     # até a sílaba tônica: desce suave até o grave
            a = min(1.0, (tt - p["de"]) / (p["sobe"] - p["de"]) * 1.6)
            alvo[k] = np.exp(np.log(partida) + (np.log(p["grave"]) - np.log(partida)) * a)
        else:                                  # na sílaba tônica: sobe até o fim (mais rápido no final)
            a = min(1.0, (tt - p["sobe"]) / max(1e-3, p["ate"] - p["sobe"]))
            alvo[k] = np.exp(np.log(p["grave"]) + (np.log(p["agudo"]) - np.log(p["grave"])) * a ** 1.4)
    # suaviza as emendas (25 ms, só onde há voz)
    suave = alvo.copy()
    for k in range(len(alvo)):
        if alvo[k] > 0:
            vizinhos = alvo[max(0, k - 2):k + 3]
            suave[k] = np.exp(np.mean(np.log(vizinhos[vizinhos > 0])))
    y = pw.synthesize(suave, envelope, aperiodicidade, taxa, frame_period=QUADRO)[:len(x)]
    y = np.pad(y, (0, len(x) - len(y)))
    # o vocoder deixa os ataques mais pontudos: o trecho que não muda de tom fica com o som original, e a troca
    # acontece no ponto mais silencioso (20 ms) entre 0,35 e 0,05 s antes do "-te", com uma passagem de 20 ms
    janela = int(0.02 * taxa)
    inicio, fim = int((p["de"] - 0.35) * taxa), int((p["de"] - 0.05) * taxa)
    energia = [np.mean(x[i:i + janela] ** 2) for i in range(inicio, fim - janela, janela // 4)]
    emenda = inicio + int(np.argmin(energia)) * (janela // 4)
    peso = np.zeros(len(x))
    peso[emenda + janela:] = 1
    peso[emenda:emenda + janela] = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, janela))
    return x * (1 - peso) + y * peso


if "--mostrar" in sys.argv:
    mostrar(sys.argv[sys.argv.index("--mostrar") + 1])
    sys.exit()
for f in roteiro:
    if "pergunta" not in f:
        continue
    x, taxa = ler(tomada(f["id"]))
    gravar(vozes / f"{f['id']}.wav", perguntar(x, taxa, f["pergunta"]), taxa)
    print(f"{f['id']}: tom de pergunta de {f['pergunta']['sobe']} a {f['pergunta']['ate']} s "
          f"({f['pergunta']['grave']} -> {f['pergunta']['agudo']} Hz)")
