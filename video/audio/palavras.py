"""Tempo de cada palavra das falas (reconhecimento de voz offline, faster-whisper): serve para sincronizar os
toques na tela com a locução e para quebrar as legendas. Grava audio/vozes/palavras.json."""
import json
from pathlib import Path

from faster_whisper import WhisperModel

aqui = Path(__file__).resolve().parent
roteiro = json.loads((aqui.parent / "roteiro.json").read_text(encoding="utf-8"))
modelo = WhisperModel("small", device="cpu", compute_type="int8")
resultado = {}
for f in roteiro["falas"]:
    trechos, _ = modelo.transcribe(str(aqui / "vozes" / f"{f['id']}.wav"), language="pt", beam_size=5,
                                   word_timestamps=True, initial_prompt=f["texto"])
    palavras = [{"p": w.word.strip(), "de": round(w.start, 3), "ate": round(w.end, 3)} for t in trechos for w in t.words]
    resultado[f["id"]] = palavras
    print(f["id"], " ".join(f"{w['p']}@{w['de']:.2f}" for w in palavras))
(aqui / "vozes" / "palavras.json").write_text(json.dumps(resultado, ensure_ascii=False, indent=1), encoding="utf-8")
