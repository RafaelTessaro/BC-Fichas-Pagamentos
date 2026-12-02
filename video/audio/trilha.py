"""Trilha do filme. As músicas ficam em audio/trilhas/, uma por arquivo, todas na grade de 120 BPM do linha.py (os
compassos caem nos toques do filme). Este script roda a que está no campo "trilha" do roteiro.json (que o linha.py
copia para audio/eventos.json) e grava audio/trilha.wav.

Uso: python audio/trilha.py [nome] [--notas]
     nome      roda outra música em vez da do roteiro, para comparar (o nome de um arquivo de audio/trilhas/)
     --notas   grava também audio/notas.json, com as notas de baixo, acordes e melodia, para conferência (sem ele,
               apaga o de antes, que podia ser de outra música)"""
import json
import runpy
import sys
from pathlib import Path

aqui = Path(__file__).resolve().parent
TRILHAS = sorted(p.stem for p in (aqui / "trilhas").glob("*.py"))
if {"-h", "--help"} & set(sys.argv[1:]):
    print(__doc__)
    sys.exit(0)
# o nome vale antes ou depois das opções; as opções (--notas) seguem para a música
nomes = [a for a in sys.argv[1:] if not a.startswith("-")]
if len(nomes) > 1:
    sys.exit(f"uma trilha de cada vez (vieram: {', '.join(nomes)}). Uso: python audio/trilha.py [nome] [--notas]")
if nomes:
    nome, origem = nomes[0], "o nome veio da linha de comando"
else:
    nome = json.loads((aqui / "eventos.json").read_text(encoding="utf-8")).get("trilha", "")
    origem = 'veja o campo "trilha" do roteiro.json e rode python linha.py'
if nome not in TRILHAS:
    sys.exit(f'não há trilha "{nome}" em audio/trilhas/ (há: {", ".join(TRILHAS)}); {origem}')
sys.argv[1:] = [a for a in sys.argv[1:] if a.startswith("-")]
(aqui / "notas.json").unlink(missing_ok=True)  # o notas.json de outra música não fica para trás
print("trilha:", nome)
runpy.run_path(str(aqui / "trilhas" / f"{nome}.py"), run_name="__main__")
