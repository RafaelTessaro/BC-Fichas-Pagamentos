"""Gera as falas do vídeo com voz sintética (Piper, offline: o texto não sai desta máquina).

Uso: python locucao.py <pasta-dos-modelos> [--so id1,id2] [--tomadas N] [voz-da-locucao] [voz-do-cliente]
Grava audio/vozes/<id>.wav (mono) e audio/vozes/duracoes.json. Com --so, refaz só essas falas e mantém as outras
(a voz tem um pouco de acaso: cada geração sai um pouco diferente). Com --tomadas N, gera N tomadas de cada fala e
fica com a que o reconhecimento de voz (faster-whisper, offline) entende melhor: a mesma palavra às vezes sai
embolada numa tomada e clara em outra. Vozes usadas na prévia: pt_BR-cadu-medium (locução) e pt_BR-faber-medium
(cliente), de https://huggingface.co/rhasspy/piper-voices."""
import json
import re
import sys
import unicodedata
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
tomadas = 1
if "--tomadas" in args:
    i = args.index("--tomadas")
    tomadas = int(args[i + 1])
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


UNIDADES = "zero um dois três quatro cinco seis sete oito nove dez onze doze treze catorze quinze dezesseis " \
    "dezessete dezoito dezenove".split()
DEZENAS = "_ _ vinte trinta quarenta cinquenta sessenta setenta oitenta noventa".split()


def extenso(n):
    """Números até 99 por extenso (os da história)."""
    n = int(n)
    if n < 20:
        return UNIDADES[n]
    d, u = divmod(n, 10)
    return DEZENAS[d] + (f" e {UNIDADES[u]}" if u else "")


def palavras_de(texto):
    """Palavras para comparar o que a voz disse com o texto: minúsculas, sem acento nem pontuação, números por
    extenso, "R$ 20" como "vinte reais" (o reconhecimento escreve das duas formas) e as grafias da voz ("uátsap",
    "uai-fai") iguais às do texto."""
    t = texto.lower().replace("uátsap", "whatsapp").replace("uai-fai", "wi-fi").replace("wi-fi", "wifi")
    t = re.sub(r"r\$\s*(\d+)", r"\1 reais", t)
    t = re.sub(r"\d+", lambda m: extenso(m.group()), t)
    t = "".join(c for c in unicodedata.normalize("NFD", t) if unicodedata.category(c) != "Mn")
    return re.findall(r"[a-z]+", t)


def erros(a, b):
    """Palavras erradas (distância de edição) entre duas listas."""
    d = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        anterior, d[0] = d[0], i
        for j, y in enumerate(b, 1):
            anterior, d[j] = d[j], min(d[j] + 1, d[j - 1] + 1, anterior + (x != y))
    return d[-1]


ouvido = None


def ouvir(audio, taxa):
    """O que o reconhecimento de voz entende da tomada (sem dica do texto), em duas buscas diferentes."""
    global ouvido
    if ouvido is None:
        from faster_whisper import WhisperModel
        ouvido = WhisperModel("small", device="cpu", compute_type="int8")
    n = int(len(audio) * 16000 / taxa)
    a16 = np.interp(np.linspace(0, len(audio) - 1, n), np.arange(len(audio)), audio).astype(np.float32)
    return [" ".join(s.text.strip() for s in ouvido.transcribe(a16, language="pt", beam_size=b, temperature=0)[0])
            for b in (5, 1)]


def sintetizar(v, f, config):
    texto = f.get("fala", f["texto"])
    pedacos = []
    for frase in v.phonemize(texto):
        fonemas = "".join(frase)
        for de, para in f.get("trocas", []):
            fonemas = fonemas.replace(de, para)
        audio = v.phoneme_ids_to_audio(v.phonemes_to_ids(list(fonemas)), config)
        pedacos += [audio, np.zeros(int(0.18 * v.config.sample_rate), dtype=np.float32)]
    return np.concatenate(pedacos[:-1])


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
    if tomadas == 1:
        audio = sintetizar(v, f, config)
    else:
        # várias tomadas; fica a que o reconhecimento de voz entende melhor (empate: a de duração mais típica)
        alvo = palavras_de(f["texto"])
        candidatas = []
        for _ in range(tomadas):
            a = sintetizar(v, f, config)
            ouviu = ouvir(a, taxa)
            candidatas.append((sum(erros(alvo, palavras_de(o)) for o in ouviu), len(a), a, ouviu[0]))
        mediana = float(np.median([c[1] for c in candidatas]))
        nota, _, audio, ouviu = min(candidatas, key=lambda c: (c[0], abs(c[1] - mediana)))
        print(f"{f['id']:8s} melhor de {tomadas}: {nota} palavra(s) errada(s) nas duas buscas  ({ouviu})")
    pcm = (np.clip(audio, -1, 1) * 32767).astype(np.int16)
    with wave.open(str(saida / f"{f['id']}.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(taxa)
        w.writeframes(pcm.tobytes())
    duracoes[f["id"]] = round(len(pcm) / taxa, 3)
    print(f"{f['id']:8s} {duracoes[f['id']]:6.2f}s  {texto}")
    # tomada nova: a cópia sem o tom de pergunta (audio/pergunta.py) era da tomada antiga
    (saida / f"{f['id']}-sem-pergunta.wav").unlink(missing_ok=True)
    if "pergunta" in f:
        print(f"         (tem 'pergunta': veja o tom com 'python pergunta.py --mostrar {f['id']}', acerte os tempos "
              "no roteiro.json e rode 'python pergunta.py')")

(saida / "duracoes.json").write_text(json.dumps(duracoes, indent=1), encoding="utf-8")
