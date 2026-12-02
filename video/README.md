# Vídeo de apresentação (prévia de 75 s)

Prévia do filme comercial da locação do BC Fichas, montada sem filmagem: telas, fichas e painel gerados pelo
próprio programa (a versão com o painel do celular) com o evento de exemplo **Arraiá da Praça**, fotos da
máquina do site, trilha original e legendas. A máquina não aparece imprimindo: em cada etapa entra só o papel
daquela etapa (ficha, comprovante ou relatório). As cenas de operação, do papel e da entrega devem ser trocadas
por filmagens reais: a versão com marcações (abaixo) mostra a tomada a filmar em cada trecho, e a lista de
captação fica num documento à parte, fora deste repositório.

O filme está **sem locução e sem o som da impressão**, a pedido do dono: o som é a trilha, um bipe curto no toque
em **Atualizar** do celular e um sopro leve nas duas passagens de cena (para o celular e para a cartela final); as
legendas contam a história. O clique dos toques na tela também saiu: os toques seguem as falas, não o compasso da
música, e um clique fora do tempo soaria como erro da percussão. A cartela final mostra o WhatsApp e o site
**bcfichas.balancass.com**. O que entra no som fica em `roteiro.json`, no campo `som` (`locucao`, `burburinho`,
`impressora`, `gaveta`, `papel`, `toques`): com tudo em `false`, a voz sintética, os sons da impressão e os cliques
ficam fora da mixagem. As falas gravadas em `audio/vozes` continuam no projeto porque dão o tempo das legendas e dos
toques; para gravar um locutor de verdade, use o texto de `roteiro.json` e ligue `locucao`.

## A trilha

As músicas são originais, feitas pelo próprio projeto com numpy e scipy (sem gravação nem amostra de terceiros), em
120 BPM. O dono pediu uma música "mais animada, pra deixar a pessoa entusiasmada" (a anterior, de 110 BPM, era
calma), e há três para escolher de ouvido, todas na mesma grade do filme:

| `trilha` | Estilo | Animação · alegre · festa |
| --- | --- | --- |
| `eletronico` | pop tropical: marimba, flauta, palmas, bateria eletrônica, agogô e tamborim | 0,79 · 0,82 · 0,85 |
| `baiao` | baião de arraiá: sanfona, pífano, zabumba, triângulo, pandeiro e viola | 0,76 · 0,71 · 0,74 |
| `samba` | samba-funk de baile: metais, flauta, bandolim, bateria, tamborim, agogô e violão | 0,76 · 0,63 · 0,89 |

As músicas ficam em `audio/trilhas/`, uma por arquivo, e o campo `trilha` do `roteiro.json` diz qual entra no filme
(hoje, `eletronico`; para trocar, mude o campo, rode os passos 3 e 4 e troque o som como em "Quando só o som muda",
abaixo, sem renderizar). Uma música nova entra como mais um arquivo nessa pasta: um script Python que lê
`audio/eventos.json` (andamento, grade e momentos do filme) e grava `audio/trilha.wav` com os 75 s do filme (48 kHz,
estéreo, 16 bits) e, com `--notas`, a lista das notas em `audio/notas.json`. Todas seguem a mesma grade: o compasso
dura 2 s e a música acompanha o filme. Ela toca desde o começo; a banda entra inteira no toque em **Abrir caixa**
(12,45 s), dá um respiro quando as fichas aparecem, volta no toque em **Sangria** (36,45 s), abre espaço para o bipe
do Atualizar (54,08 s), acentua a entrada da cartela final (68,45 s), o WhatsApp (69,20 s) e o site (69,70 s) e
fecha em 72,45 s.

A trilha foi composta e ajustada por medida, não de ouvido: modelos de humor musical (Essentia) dão de 0 a 1 o
quanto a música soa alegre e de festa, e a animação é um índice do projeto, a média de oito medidas desses modelos
(alegre, festa, dançante, o contrário de relaxada e de triste, energia, agrado e temas animados); o YAMNet, depois
de um filtro que imita o alto-falante do celular, acusa som que lembre telefone, alarme ou videogame; o resto é
conta (picos, soma dos dois canais, ataques nos momentos do filme, notas contra os acordes, semelhança com melodias
conhecidas). No som do vídeo pronto, a música antiga media 0,52 de animação, 0,29 de alegre e 0,33 de festa (as
novas estão na tabela acima). Os scripts de medição não estão neste repositório. A última palavra é de quem ouve.

## Arquivos prontos (`saida/`)

| Arquivo | O que é |
| --- | --- |
| `BC-Fichas-previa-75s.mp4` | Prévia limpa: MP4, H.264, 1920 × 1080, 30 fps, som AAC 48 kHz (trilha, sem voz), legendas na imagem |
| `BC-Fichas-previa-75s-marcacoes.mp4` | A mesma, com o nome da tomada a filmar em cada trecho e o tempo no canto |
| `BC-Fichas-previa-75s.srt` | Legendas em português (até 2 linhas) |
| `opcoes/BC-Fichas-previa-75s-musica-baiao.mp4` | A prévia limpa com a música `baiao`, para comparar |
| `opcoes/BC-Fichas-previa-75s-musica-samba.mp4` | A prévia limpa com a música `samba`, para comparar |

Os vídeos de `opcoes/` têm a mesma imagem da prévia limpa e servem para o dono escolher a música de ouvido; a troca
de som descrita abaixo não mexe neles.

## Como refazer

Precisa de .NET 10, libfaketime, Node.js com o pacote `playwright` (e o Chromium dele), ffmpeg e Python 3 com
`piper-tts`, `numpy`, `scipy` (e `faster-whisper` para o tempo das palavras e a escolha das tomadas, `pyworld` para
o tom de pergunta). Os scripts de `cenas/` carregam o `playwright` com `require`: com o pacote instalado globalmente,
o Node só o encontra com `export NODE_PATH=$(npm root -g)`.

1. `./gerar-telas.sh` — telas, fichas, comprovantes e painel do celular (`material/`), pelo teste
   `rede/tests/BCFichas.Tests/Video/VideoDaApresentacaoTests.cs` (só roda quando chamado por este script).
2. `python audio/locucao.py <pasta-dos-modelos>` — falas (vozes `pt_BR-cadu-medium` e `pt_BR-faber-medium`
   do [Piper](https://huggingface.co/rhasspy/piper-voices)); depois `python audio/palavras.py`. Este passo só é
   preciso quando o texto muda: as falas servem de guia de tempo mesmo com a locução desligada. Com
   `--so l5b,l5c` os dois refazem só essas falas (a voz sintética sai um pouco diferente a cada geração). Com
   `--tomadas 6`, a locução gera 6 tomadas de cada fala e fica com a que o reconhecimento de voz entende melhor;
   depois confira se cada fala cabe no tempo dela (`linha.py` avisa quando uma encosta na outra). Em seguida,
   `python audio/pergunta.py` dá o tom de pergunta às falas com o campo `pergunta` no `roteiro.json` (a voz
   sintética diz "Pagou com vinte reais?" como afirmação; o script sobe o tom em "reais" sem mudar a duração).
   Os tempos desse campo valem para a tomada gravada: se a fala for refeita, veja o tom da tomada nova com
   `python audio/pergunta.py --mostrar l3a` e acerte os tempos.
3. `python linha.py` — linha do tempo (`cenas/linha.js`, `audio/eventos.json`) e legendas (`saida/*.srt`).
4. `python audio/trilha.py` e `python audio/mixar.py` — trilha e mixagem (-15 LUFS, pico até -3 dBTP, com
   limitador que antecipa os picos em vez de recortar a onda). O `trilha.py` gera a música do campo `trilha` e
   grava `audio/trilha.wav`, que é o que o `mixar.py` mixa. Com um nome (`python audio/trilha.py <nome>`), gera no
   mesmo arquivo a música de `audio/trilhas/<nome>.py`, para comparar: a mixagem seguinte sai com ela; para voltar
   à do filme, rode de novo sem o nome. Com `--notas` grava também `audio/notas.json`, a lista das notas, que
   serve para conferir a harmonia. A mixagem segue o campo `som` do `roteiro.json`, que o passo 3 copia para
   `audio/eventos.json` com o campo `trilha` (mudou um dos dois, rode `python linha.py` antes); o burburinho de
   festa (`audio/ambiente.py`) também é feito com vozes sintéticas e só entra com `burburinho`.
   O volume do bipe do Atualizar depende da música: a conta do `mixar.py` põe o bipe 3 dB acima dela na faixa das
   duas notas dele (780 a 1480 Hz), mas o volume nunca passa de -6 dB, o fixo que ele tinha antes, nem fica abaixo
   de -18 dB. Na `eletronico` e no `baiao`, que não param nesse ponto, a conta pede mais que esse teto e o bipe sai
   em -6 dB (o `mixar.py` mostra o valor); o `samba` faz um breque ali e o bipe abaixa para -17,2 dB, para não
   gritar sozinho. A soma dos dois canais, que é o que toca num celular de um alto-falante só, foi medida à parte
   nas três músicas: perde até 0,25 dB no som inteiro e até 0,55 dB na faixa que o celular toca.
5. `node cenas/renderizar.mjs saida/BC-Fichas-previa-75s.mp4` (e `--marcacoes` para a versão da equipe).
   Para conferir quadros soltos: `node cenas/quadros.mjs <pasta> 12.5 33.0`.

Quando só o som muda (outra trilha, outra mixagem), não é preciso renderizar: depois do passo 4, o comando abaixo
troca o som dos dois vídeos de `saida/`, põe cada resultado no lugar do original e deixa a imagem como está.

```
for v in BC-Fichas-previa-75s BC-Fichas-previa-75s-marcacoes; do
  ffmpeg -y -i saida/$v.mp4 -i audio/mix.wav -map 0:v:0 -map 1:a:0 -c:v copy -c:a aac -b:a 192k -aac_pns 0 \
    -ar 48000 -shortest -movflags +faststart novo.mp4 && mv novo.mp4 saida/$v.mp4
done
```

O `-aac_pns 0` (também usado pelo `renderizar.mjs`) desliga a substituição de ruído do codificador AAC do ffmpeg,
por precaução. A compressão AAC passa um pouco do teto da mixagem de qualquer jeito (o MP4 de hoje tem pico de
-2,7 dBTP, contra -3 do `mix.wav`); por isso o teto fica 2 dB abaixo do limite do arquivo final, que é -1 dBTP. Com
a substituição de ruído ligada, o pico do `samba` vira sorteio nas batidas de caixa: o `mix.wav` dele dá -1,2 dBTP,
mas com o volume 0,05 dB mais baixo passa de 0 dBTP (+0,3); desligada, fica entre -2,8 e -2,6 dBTP. Na
`eletronico` e no `baiao` a opção quase não muda nada (ligada, o pico da `eletronico` seria de -2,5 dBTP).

O texto das legendas (e da locução, quando ligada) está em `roteiro.json` (campo `texto`) e, já dividido em
linhas, na tabela `quebras` do `linha.py`, que é a que vai para a imagem e para o `.srt`: os dois têm de dizer a
mesma coisa (`linha.py` confere). Os tempos dos toques na tela seguem as palavras das falas gravadas (`linha.py`),
e os papéis entram nas pausas entre elas (`linha.py` confere). Mudou o texto, mude nos dois lugares e refaça a
partir do passo 2. O toque em **Atualizar** segue a fala `l5b`, e a música guarda lugar para o bipe dele (de 54,08 a
54,43 s): se a fala for regravada e o toque sair de perto de 54,03 s, o `linha.py` avisa, e é só acertar o `inicio`
dela no `roteiro.json`.
