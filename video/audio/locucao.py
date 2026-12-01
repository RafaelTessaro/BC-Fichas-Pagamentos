"""Gera as falas do vídeo com voz sintética (Piper, offline: o texto não sai desta máquina).

Uso: python locucao.py <pasta-dos-modelos> [--so id1,id2] [voz-da-locucao] [voz-do-cliente]
Grava audio/vozes/<id>.wav (mono) e audio/vozes/duracoes.json. Com --so, refaz só essas falas e mantém as outras
(a voz tem um pouco de acaso: cada geração sai um pouco diferente). Vozes usadas na prévia: pt_BR-cadu-medium
(locução) e pt_BR-faber-medium (cliente), de https://huggingface.co/rhasspy/piper-voices."""
import json
import sys
import wave
from pathlib import Path

import numpy as np
from piper import PiperVoice, SynthesisConfig

aqui = Path(__file__).resolve().parent
args = sys.argv[1:]
so = None
if "--so" in args:
    i = args.index("--so")
    so = set(args[i + 1].split(","))
    del args[i:i + 2]
modelos = Path(args[0])
voz_locucao = args[1] if len(args) > 1 else "pt_BR-cadu-medium"
voz_cliente = args[2] if len(args) > 2 else "pt_BR-faber-medium"
saida = aqui / "vozes"
saida.mkdir(parents=True, exist_ok=True)

roteiro = json.loads((aqui.parent / "roteiro.json").read_text(encoding="utf-8"))
vozes = {}


def voz(nome):
    if nome not in vozes:
        vozes[nome] = PiperVoice.load(str(modelos / f"{nome}.onnx"))
    return vozes[nome]


anteriores = json.loads((saida / "duracoes.json").read_text(encoding="utf-8")) if so else {}
duracoes = {}
for f in roteiro["falas"]:
    if so is not None and f["id"] not in so:
        duracoes[f["id"]] = anteriores[f["id"]]
        continue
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
