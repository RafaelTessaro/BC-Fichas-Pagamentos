"""Tempo de cada palavra das falas (reconhecimento de voz offline, faster-whisper): serve para sincronizar os
toques na tela com a locução e para quebrar as legendas. Grava audio/vozes/palavras.json.
Uso: python palavras.py [--so id1,id2] (com --so, refaz só essas falas)."""
import json
import sys
from pathlib import Path

from faster_whisper import WhisperModel

aqui = Path(__file__).resolve().parent
roteiro = json.loads((aqui.parent / "roteiro.json").read_text(encoding="utf-8"))
modelo = WhisperModel("small", device="cpu", compute_type="int8")
so = set(sys.argv[sys.argv.index("--so") + 1].split(",")) if "--so" in sys.argv else None
anteriores = json.loads((aqui / "vozes" / "palavras.json").read_text(encoding="utf-8")) if so else {}
resultado = {}
for f in roteiro["falas"]:
    if so is not None and f["id"] not in so:
        resultado[f["id"]] = anteriores[f["id"]]
        continue
    trechos, _ = modelo.transcribe(str(aqui / "vozes" / f"{f['id']}.wav"), language="pt", beam_size=5,
                                   word_timestamps=True, initial_prompt=f["texto"])
    palavras = [{"p": w.word.strip(), "de": round(w.start, 3), "ate": round(w.end, 3)} for t in trechos for w in t.words]
    resultado[f["id"]] = palavras
    print(f["id"], " ".join(f"{w['p']}@{w['de']:.2f}" for w in palavras))
(aqui / "vozes" / "palavras.json").write_text(json.dumps(resultado, ensure_ascii=False, indent=1), encoding="utf-8")
