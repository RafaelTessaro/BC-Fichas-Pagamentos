"""Burburinho de festa ao fundo (gente conversando longe do balcão), feito com as vozes sintéticas: várias frases
de festa ditas por vozes diferentes, em alturas diferentes, abafadas e com eco de lugar aberto. Não dá para
entender o que dizem (é só o clima). Grava audio/ambiente.wav (48 kHz, estéreo, 75 s).

Uso: python ambiente.py <pasta-dos-modelos>"""
import sys
import wave
from pathlib import Path

import numpy as np
from piper import PiperVoice, SynthesisConfig
from scipy.signal import butter, fftconvolve, resample, sosfilt

aqui = Path(__file__).resolve().parent
modelos = Path(sys.argv[1])
SR = 48000
DUR = 75.0
N = int(DUR * SR)
rng = np.random.default_rng(11)

frases = [
    "Me vê dois quentões, por favor.", "Quanto é o milho verde?", "Ô, Zé, vem cá ver a quadrilha!",
    "Tem pastel de queijo ainda?", "Nossa, que fila grande.", "Pega uma pipoca pra criança.",
    "A quadrilha começa que horas?", "Olha a fogueira, que bonita!", "Vamos comer um espetinho?",
    "Cadê a sua mãe?", "Me dá um refri e uma água.", "Que noite gostosa, né?", "Ganhei na pescaria!",
    "Bora dançar?", "Esse caldo tá bom demais.", "Tem cachorro-quente?", "Oi, tudo bem com vocês?",
    "Depois a gente pega um bolo.", "Senta aqui com a gente.", "Olha o correio elegante!",
]
vozes = [PiperVoice.load(str(modelos / f"{n}.onnx")) for n in
         ("pt_BR-faber-medium", "pt_BR-jeff-medium", "pt_BR-cadu-medium")]

pista = np.zeros((N, 2))
t = 0.0
k = 0
while t < DUR:
    v = vozes[k % len(vozes)]
    frase = frases[rng.integers(len(frases))]
    cfg = SynthesisConfig(length_scale=float(rng.uniform(0.85, 1.15)), noise_scale=0.7, noise_w_scale=0.9,
                          normalize_audio=True)
    audio = np.concatenate([np.frombuffer(c.audio_int16_bytes, dtype=np.int16) for c in v.synthesize(frase, cfg)])
    audio = audio.astype(np.float64) / 32768
    # Muda a altura (voz mais grave ou mais aguda) mudando a velocidade de amostragem
    fator = rng.choice([80, 86, 92, 100, 108, 116, 124]) / 100
    audio = resample(audio, int(len(audio) * SR / v.config.sample_rate / fator))
    audio = sosfilt(butter(2, [180, 2600], "band", fs=SR, output="sos"), audio)
    ganho = rng.uniform(0.25, 1.0)
    pan = rng.uniform(-0.8, 0.8)
    i = int(t * SR)
    pedaco = audio[: max(0, N - i)] * ganho
    pista[i:i + len(pedaco), 0] += pedaco * np.cos((pan + 1) * np.pi / 4)
    pista[i:i + len(pedaco), 1] += pedaco * np.sin((pan + 1) * np.pi / 4)
    t += rng.uniform(0.18, 0.75)
    k += 1

# Eco de lugar aberto (difuso) e um fundo de ruído rosado bem baixo
tt = np.arange(int(2.2 * SR)) / SR
ir = rng.standard_normal((len(tt), 2)) * np.exp(-tt / 0.32)[:, None]
ir = sosfilt(butter(2, 3200, "low", fs=SR, output="sos"), ir, axis=0)
ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
eco = np.stack([fftconvolve(pista[:, c], ir[:, c])[:N] for c in range(2)], axis=1)
pista = 0.35 * pista + 1.0 * eco
branco = rng.standard_normal((N, 2))
rosa = sosfilt(butter(1, 400, "low", fs=SR, output="sos"), branco, axis=0) * 0.6 + \
    sosfilt(butter(1, [400, 3000], "band", fs=SR, output="sos"), branco, axis=0) * 0.15
pista += rosa * 0.02
pista = sosfilt(butter(2, 120, "high", fs=SR, output="sos"), pista, axis=0)
pista *= 10 ** (-6 / 20) / np.abs(pista).max()
pcm = (np.clip(pista, -1, 1) * 32767).astype("<i2")
with wave.open(str(aqui / "ambiente.wav"), "wb") as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(SR)
    w.writeframes(pcm.tobytes())
print("ambiente.wav", k, "frases")
