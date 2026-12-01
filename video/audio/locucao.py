"""Gera as falas do vídeo com voz sintética (Piper, offline: o texto não sai desta máquina).

Uso: python locucao.py <pasta-dos-modelos> [voz-da-locucao] [voz-do-cliente]
Grava audio/vozes/<id>.wav (mono) e audio/vozes/duracoes.json. Vozes usadas na prévia: pt_BR-cadu-medium
(locução) e pt_BR-faber-medium (cliente), de https://huggingface.co/rhasspy/piper-voices."""
import json
import sys
import wave
from pathlib import Path

import numpy as np
from piper import PiperVoice, SynthesisConfig

aqui = Path(__file__).resolve().parent
modelos = Path(sys.argv[1])
voz_locucao = sys.argv[2] if len(sys.argv) > 2 else "pt_BR-cadu-medium"
voz_cliente = sys.argv[3] if len(sys.argv) > 3 else "pt_BR-faber-medium"
saida = aqui / "vozes"
saida.mkdir(parents=True, exist_ok=True)

roteiro = json.loads((aqui.parent / "roteiro.json").read_text(encoding="utf-8"))
vozes = {}


def voz(nome):
    if nome not in vozes:
        vozes[nome] = PiperVoice.load(str(modelos / f"{nome}.onnx"))
    return vozes[nome]


duracoes = {}
for f in roteiro["falas"]:
    v = voz(voz_cliente if f.get("voz") == "cliente" else voz_locucao)
    config = SynthesisConfig(length_scale=f.get("escala", 1.0), noise_scale=0.6, noise_w_scale=0.75,
                             normalize_audio=True)
    texto = f.get("fala", f["texto"])
    taxa = v.config.sample_rate
    pedacos = []
    for frase in v.phonemize(texto):
        fonemas = "".join(frase)
        for de, para in f.get("trocas", []):
            fonemas = fonemas.replace(de, para)
        audio = v.phoneme_ids_to_audio(v.phonemes_to_ids(list(fonemas)), config)
        pedacos += [audio, np.zeros(int(0.18 * taxa), dtype=np.float32)]
    audio = np.concatenate(pedacos[:-1])
    pcm = (np.clip(audio, -1, 1) * 32767).astype(np.int16)
    with wave.open(str(saida / f"{f['id']}.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(taxa)
        w.writeframes(pcm.tobytes())
    duracoes[f["id"]] = round(len(pcm) / taxa, 3)
    print(f"{f['id']:8s} {duracoes[f['id']]:6.2f}s  {texto}")

(saida / "duracoes.json").write_text(json.dumps(duracoes, indent=1), encoding="utf-8")
