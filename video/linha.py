"""Linha do tempo do vídeo (75 s, 30 fps): falas, toques, impressões, efeitos e legendas.

Os tempos das falas vêm das durações da voz sintética (audio/vozes/duracoes.json) e do tempo de cada palavra
(audio/vozes/palavras.json); os toques na tela caem nas palavras certas ("pastel", "refrigerante", "Atualizar").
Grava cenas/linha.js (para as cenas), audio/eventos.json (para a mixagem) e saida/BC-Fichas-previa-75s.srt.

O filme pode sair sem a locução (roteiro.json, "som"): as falas continuam dando o tempo das legendas e dos toques.
A trilha é a do campo "trilha" do roteiro.json (audio/trilhas/); todas seguem a grade de compassos daqui."""
import json
from pathlib import Path

aqui = Path(__file__).resolve().parent
roteiro_inteiro = json.loads((aqui / "roteiro.json").read_text(encoding="utf-8"))
roteiro = roteiro_inteiro["falas"]
duracoes = json.loads((aqui / "audio" / "vozes" / "duracoes.json").read_text(encoding="utf-8"))
palavras = json.loads((aqui / "audio" / "vozes" / "palavras.json").read_text(encoding="utf-8"))
geometria = json.loads((aqui / "material" / "geometria.json").read_text(encoding="utf-8"))
# a trilha do filme tem de ser uma das músicas de audio/trilhas/ (confere antes de gravar qualquer arquivo)
TRILHAS = sorted(p.stem for p in (aqui / "audio" / "trilhas").glob("*.py"))
TRILHA = roteiro_inteiro.get("trilha")
assert TRILHA in TRILHAS, \
    f'roteiro.json: o campo "trilha" tem de ser uma destas: {", ".join(TRILHAS)}; está {TRILHA!r}'

DURACAO = 75.0
BPM = 120
COMPASSO = 4 * 60 / BPM
# Primeiro tempo forte da trilha (compasso 0). A 120 BPM o compasso dura 2 s e os compassos caem nos toques do filme:
# a banda entra inteira no toque em "Abrir caixa" (12,45 s, compasso 6), as fichas começam a aparecer no 2.º tempo do
# compasso 14 (28,95 s; o compasso começa em 28,45 s), o pulso volta cheio no toque em "Sangria" (36,45 s, compasso
# 18), a cartela final entra no compasso 34 (68,45 s) e o acorde final cai no compasso 36 (72,45 s).
GRADE = 12.45 - 6 * COMPASSO

# ---------------------------------------------------------------- falas
falas = []
fim_anterior = 0.0
for f in roteiro:
    inicio = f["inicio"] if "inicio" in f else fim_anterior + f.get("pausa", 0.4)
    fim = inicio + duracoes[f["id"]]
    falas.append({
        "id": f["id"], "inicio": round(inicio, 3), "fim": round(fim, 3), "texto": f["texto"],
        "cliente": f.get("voz") == "cliente",
        "palavras": [{"p": w["p"], "de": round(inicio + w["de"], 3), "ate": round(inicio + w["ate"], 3)}
                     for w in palavras[f["id"]]],
    })
    fim_anterior = fim
F = {f["id"]: f for f in falas}


def palavra(fala, texto, ocorrencia=1):
    """Início (s) da palavra na fala."""
    vistas = 0
    for w in F[fala]["palavras"]:
        if w["p"].strip(".,?!").lower().startswith(texto.lower()):
            vistas += 1
            if vistas == ocorrencia:
                return w["de"]
    raise KeyError(f"{texto} não está em {fala}")


for a, b in zip(falas, falas[1:]):
    assert b["inicio"] >= a["fim"] + 0.1, f"falas encostadas: {a['id']} e {b['id']}"
assert falas[-1]["fim"] <= DURACAO - 1.0

# ---------------------------------------------------------------- momentos (toques, impressões, cenas)
M = {}
# 1. Abertura do filme (00:00-00:05): o pedido falado, a ficha de pastel e a máquina inteira
M["teaser_toque_pastel"] = round(palavra("cliente", "pastel") - 0.02, 2)
M["teaser_impressao"] = 2.55
M["teaser_revelar"] = 3.35
M["titulo"] = 3.45                  # o título fica inteiro na tela por ~1,5 s antes do corte
# 2. Início do turno (00:05-00:14)
M["cena2"] = 5.35
M["treinamento"] = 6.1
inicial = palavra("l1b", "troco")
M["digitos"] = [round(inicial - 0.48 + 0.30 * i, 2) for i in range(4)]
M["toque_abrir"] = 12.45
M["impressao_abertura"] = 13.20     # depois de "...e abrir o caixa": a impressora não cobre a fala
M["cena2_fim"] = 14.30
# 3. O pedido (00:14-00:24)
M["toque_pastel"] = round(palavra("l2a", "pastel") - 0.05, 2)
M["toque_bebidas"] = round(palavra("l2a", "outro") - 0.07, 2)
M["toque_refri"] = round(palavra("l2a", "refrigerante") + 0.03, 2)
M["zoom_fotos"] = round(palavra("l2b", "fotos") - 0.25, 2)
M["zoom_total"] = round(palavra("l2b", "total") - 0.30, 2)
# 4. Pagamento, fichas e entrega (00:24-00:35)
M["toque_pagamento"] = 23.90
M["toque_dinheiro"] = 24.55
M["toque_nota20"] = round(palavra("l3a", "reais") + 0.05, 2)
M["destaque_troco"] = round(palavra("l3b", "troco") - 0.05, 2)
M["toque_confirmar"] = round(F["l3b"]["fim"] + 0.06, 2)
M["impressao_fichas"] = round(M["toque_confirmar"] + 0.25, 2)
M["destacar_fichas"] = round(palavra("l3c", "ficha") + 0.05, 2)
M["nome_festa"] = round(palavra("l3c", "nome") - 0.10, 2)
M["entregar"] = round(F["l3c"]["fim"] - 0.55, 2)
M["zoom_festa"] = round(M["nome_festa"] - 0.20, 2)          # close no nome da festa na ficha
M["zoom_festa_fim"] = round(M["entregar"] - 0.25, 2)
M["sem_internet"] = 28.90          # quando as fichas começam a aparecer (sem a máquina: só o papel)
M["bobinas"] = round(M["destacar_fichas"] + 0.55, 2)
# 5. Sangria (00:35-00:46)
M["cena5"] = 35.40
M["toque_sangria"] = 36.45
M["toque_nota10"] = round(palavra("l4b", "você") - 0.05, 2)
# ampliação com "Depois da sangria: R$ 55,00" e "Imprimir comprovante: Sim" enquanto a voz diz "escolhe o valor"
M["lupa_sangria"] = round(M["toque_nota10"] + 0.20, 2)
M["toque_registrar"] = round(F["l4b"]["fim"] - 0.08, 2)
M["impressao_sangria"] = round(M["toque_registrar"] + 0.20, 2)
M["sangria_fim"] = round(M["toque_registrar"] + 0.45, 2)    # a tela com R$ 55,00 fica um instante antes do corte
M["comprovante_close"] = round(palavra("l4c", "comprovante") - 0.12, 2)
M["guardar_comprovante"] = round(F["l4c"]["fim"] - 0.30, 2)
# 6. Painel no celular (00:46-00:59)
M["celular"] = round(M["guardar_comprovante"] + 0.40, 2)
# o rótulo do celular entra no respiro logo depois da fala (sem disputar com a legenda dela)
M["rede"] = round(F["l5a"]["fim"] - 0.2, 2)
M["wifi"] = round(M["rede"] + 0.6, 2)                      # o ícone de Wi-Fi do rótulo pulsa logo que ele entra
M["toque_atualizar"] = round(palavra("l5b", "Atualizar") + 0.02, 2)
# O bipe do Atualizar toca 0,05 s depois do toque (de 54,08 a 54,43 s), e a trilha guarda lugar para ele no 4.º tempo
# do compasso 26 (de 53,95 a 54,45 s). O toque segue a fala l5b: se ela for regravada, tem de continuar no lugar.
assert 54.0 <= M["toque_atualizar"] <= 54.06, \
    f"toque em Atualizar em {M['toque_atualizar']} s: a trilha guarda lugar para o bipe com o toque em 54,03 s " \
    "(acerte o inicio de l5b no roteiro.json)"
M["atualizado"] = round(M["toque_atualizar"] + 0.50, 2)
M["toque_maquinas"] = round(palavra("l5c", "máquina") - 0.15, 2)
M["destaque_caixa01"] = round(M["toque_maquinas"] + 0.45, 2)
# 7. Fechamento (00:59-01:08)
M["cena7"] = 59.0
M["toque_fechar"] = 59.30
M["digitos_fechamento"] = [round(palavra("l6a", "festa") + 0.25 + 0.30 * i, 2) for i in range(4)]
M["destaque_confere"] = round(M["digitos_fechamento"][-1] + 0.15, 2)
M["toque_fechar_imprimir"] = round(F["l6a"]["fim"] - 0.20, 2)
# (a confirmação "Fechar o caixa?" fica fora da montagem: do toque já corta para o relatório saindo)
M["impressao_fechamento"] = round(M["toque_fechar_imprimir"] + 0.20, 2)
M["relatorio_close"] = round(M["impressao_fechamento"] + 1.15, 2)
# o relatório: vendas por forma de pagamento e, no fim, o dinheiro da gaveta (com a sangria)
M["relatorio_gaveta"] = round(palavra("l6b", "pagamento") - 0.02, 2)
# 8. Cartela final (01:08-01:15)
M["final"] = 68.50
M["orcamento"] = round(M["final"] + 0.35, 2)
M["whatsapp"] = 69.18      # (a trilha acentua a colcheia depois do 2.º tempo do compasso 34, em 69,20 s)
M["parado"] = 71.0
M["acorde_final"] = round(GRADE + 36 * COMPASSO, 2)

# ---------------------------------------------------------------- impressões (o som e o papel saindo)
# Cada documento: começa, sai em 'dur' segundos e a guilhotina corta no fim
impressoes = [
    {"doc": "02-ficha-pastel", "inicio": M["teaser_impressao"], "dur": 0.70},
    {"doc": "01-comprovante-abertura", "inicio": M["impressao_abertura"], "dur": 0.62},
    {"doc": "02-ficha-pastel", "inicio": round(M["impressao_fichas"] + 0.18, 2), "dur": 0.88},
    {"doc": "03-ficha-refrigerante", "inicio": round(M["impressao_fichas"] + 1.16, 2), "dur": 0.80},
    {"doc": "04-comprovante-sangria", "inicio": M["impressao_sangria"], "dur": 0.58},
    {"doc": "05-relatorio-fechamento", "inicio": M["impressao_fechamento"], "dur": 0.95},
]
# A impressora (com a guilhotina, ~0,2 s depois do papel) cai nas pausas da locução
for i in impressoes[1:]:
    fim_corte = i["inicio"] + i["dur"] + 0.2
    for f in falas:
        # (o arquivo da voz termina com um pouco de silêncio: vale o fim da última palavra)
        if not f["cliente"]:
            assert fim_corte <= f["inicio"] or i["inicio"] >= f["palavras"][-1]["ate"], \
                f"impressão {i['doc']} em cima da fala {f['id']}"

# ---------------------------------------------------------------- efeitos sonoros
toques = ([M["teaser_toque_pastel"]] + M["digitos"] + [M["toque_abrir"], M["toque_pastel"], M["toque_bebidas"],
          M["toque_refri"], M["toque_pagamento"], M["toque_dinheiro"], M["toque_nota20"], M["toque_confirmar"],
          M["toque_sangria"], M["toque_nota10"], M["toque_registrar"], M["toque_fechar"]] + M["digitos_fechamento"]
          + [M["toque_fechar_imprimir"]])
efeitos = [{"tipo": "toque", "t": t} for t in toques]
efeitos += [{"tipo": "toque_celular", "t": M["toque_atualizar"]}, {"tipo": "toque_celular", "t": M["toque_maquinas"]},
            {"tipo": "atualizar", "t": M["toque_atualizar"] + 0.05}]
efeitos += [{"tipo": "impressora", "t": i["inicio"], "dur": i["dur"]} for i in impressoes]
efeitos += [{"tipo": "gaveta", "t": M["toque_confirmar"] + 0.10}, {"tipo": "gaveta", "t": M["toque_registrar"] + 0.12}]
efeitos += [{"tipo": "papel", "t": M["destacar_fichas"]}, {"tipo": "papel", "t": M["comprovante_close"] - 0.15},
            {"tipo": "papel", "t": M["relatorio_close"] - 0.12}]
efeitos += [{"tipo": "passagem", "t": t} for t in (M["celular"], M["final"])]

# ---------------------------------------------------------------- legendas (até 2 linhas, ~40 letras por linha)
quebras = {
    "cliente": [["— Um pastel e um refri, por favor."]],
    "l1a": [["Com o BC Fichas,", "o seu cardápio já vem pronto."]],
    "l1b": [["Antes de vender,", "é só digitar o troco e abrir o caixa."]],
    "l2a": [["Um toque no pastel,", "outro no refrigerante."]],
    "l2b": [["Com as fotos,", "ninguém se perde na correria,"], ["e o total aparece na hora."]],
    "l3a": [["Pagou com 20 reais?"]],
    "l3b": [["O troco já vem calculado."]],
    "l3c": [["Uma ficha para cada item,", "com o nome da sua festa."]],
    "l4a": [["E como tirar dinheiro da gaveta?"]],
    "l4b": [["Em Sangria, você escolhe o valor."]],
    "l4c": [["A retirada fica no comprovante", "e no fechamento do caixa."]],
    "l5a": [["Com o BC Fichas, você também acompanha", "as vendas pelo celular."]],
    "l5b": [["Toque em Atualizar."]],
    "l5c": [["E veja quanto cada máquina vendeu."]],
    "l6a": [["No fim da festa,", "você confere se o caixa bateu."]],
    "l6b": [["O relatório mostra quanto entrou", "em cada forma de pagamento."]],
    "l7a": [["Que tal um BC Fichas na festa?"]],
    "l7b": [["Mande a data e a cidade no WhatsApp."]],
}
# a legenda que vai para a imagem (quebras) tem de dizer o mesmo que o 'texto' do roteiro.json
for f in roteiro:
    junto = " ".join(l for b in quebras[f["id"]] for l in b).removeprefix("— ")
    assert junto == f["texto"], f"legenda de {f['id']} diferente do roteiro.json: {junto!r} x {f['texto']!r}"
legendas = []
for f in falas:
    blocos = quebras[f["id"]]
    ws = f["palavras"]
    # Divide as palavras da fala entre os blocos pela quantidade de palavras de cada bloco
    contagem = [len(" ".join(b).replace("—", "").split()) for b in blocos]
    pos = 0
    for i, bloco in enumerate(blocos):
        de = f["inicio"] if i == 0 else ws[min(pos, len(ws) - 1)]["de"]
        pos += contagem[i]
        ate = f["fim"] if i == len(blocos) - 1 else ws[min(pos, len(ws) - 1)]["de"]
        assert all(len(linha) <= 42 for linha in bloco), bloco
        legendas.append({"de": round(de, 3), "ate": round(ate + (0.25 if i == len(blocos) - 1 else 0), 3),
                         "linhas": bloco, "cliente": f["cliente"]})
for a, b in zip(legendas, legendas[1:]):
    if a["ate"] > b["de"] - 0.04:
        a["ate"] = round(b["de"] - 0.04, 3)


def srt_tempo(s):
    ms = int(round(s * 1000))
    return f"{ms // 3600000:02d}:{ms // 60000 % 60:02d}:{ms // 1000 % 60:02d},{ms % 1000:03d}"


srt = "\n".join(f"{i}\n{srt_tempo(l['de'])} --> {srt_tempo(l['ate'])}\n" + "\n".join(l["linhas"]) + "\n"
                for i, l in enumerate(legendas, 1))
(aqui / "saida").mkdir(exist_ok=True)
(aqui / "saida" / "BC-Fichas-previa-75s.srt").write_text(srt, encoding="utf-8")

dados = {"duracao": DURACAO, "fps": 30, "bpm": BPM, "grade": round(GRADE, 4), "compasso": round(COMPASSO, 5),
         "falas": falas, "momentos": M, "impressoes": impressoes, "efeitos": sorted(efeitos, key=lambda e: e["t"]),
         "legendas": legendas, "geometria": geometria,
         # o que entra na mixagem (audio/mixar.py): o filme pode sair sem a locução, sem os sons da impressão e
         # sem os cliques dos toques
         "som": roteiro_inteiro.get("som", {}),
         # a trilha do filme (audio/trilha.py roda a de mesmo nome em audio/trilhas/)
         "trilha": TRILHA}
(aqui / "cenas" / "linha.js").write_text("window.LINHA = " + json.dumps(dados, ensure_ascii=False) + ";\n", encoding="utf-8")
(aqui / "audio" / "eventos.json").write_text(json.dumps(dados, ensure_ascii=False, indent=1), encoding="utf-8")
for k, v in M.items():
    print(f"{k:24s} {v}")
print(len(legendas), "legendas")
