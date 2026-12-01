# Vídeo de apresentação (prévia de 75 s)

Prévia do filme comercial da locação do BC Fichas, montada sem filmagem: telas, fichas e painel gerados pelo
próprio programa (a versão com o painel do celular) com o evento de exemplo **Arraiá da Praça**, fotos da
máquina do site, trilha original e legendas. A máquina não aparece imprimindo: em cada etapa entra só o papel
daquela etapa (ficha, comprovante ou relatório). As cenas de operação, do papel e da entrega devem ser trocadas
por filmagens reais (lista de captação no documento do Claude).

O filme está **sem locução e sem o som da impressão**, a pedido do dono: o som é a trilha, um clique discreto em
cada toque na tela, um bipe curto no toque em **Atualizar** do celular e um sopro leve nas duas passagens de cena
(para o celular e para a cartela final); as legendas contam a história. A cartela final mostra o WhatsApp e o site
**bcfichas.balancass.com**. O que entra no som fica em `roteiro.json`, no campo `som` (`locucao`, `burburinho`,
`impressora`, `gaveta`, `papel`): com tudo em `false`, a voz sintética e os sons da impressão ficam fora da
mixagem. As falas gravadas em `audio/vozes` continuam no projeto porque dão o tempo das legendas e dos toques;
para gravar um locutor de verdade, use o texto de `roteiro.json` e ligue `locucao`.

## Arquivos prontos (`saida/`)

| Arquivo | O que é |
| --- | --- |
| `BC-Fichas-previa-75s.mp4` | Prévia limpa: MP4, H.264, 1920 × 1080, 30 fps, som AAC 48 kHz (trilha, sem voz), legendas na imagem |
| `BC-Fichas-previa-75s-marcacoes.mp4` | A mesma, com o nome da tomada a filmar em cada trecho e o tempo no canto |
| `BC-Fichas-previa-75s.srt` | Legendas em português (até 2 linhas) |

## Como refazer

Precisa de .NET 10, libfaketime, Chromium/Playwright, ffmpeg e Python 3 com `piper-tts`, `numpy`, `scipy`
(e `faster-whisper` para o tempo das palavras e a escolha das tomadas, `pyworld` para o tom de pergunta).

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
   limitador que antecipa os picos em vez de recortar a onda). A mixagem segue o campo `som` do `roteiro.json`,
   que o passo 3 copia para `audio/eventos.json` (mudou o `som`, rode `python linha.py` antes do `mixar.py`);
   o burburinho de festa (`audio/ambiente.py`) também é feito com vozes sintéticas e só entra com `burburinho`.
   Na trilha, os dois canais de cada instrumento saem juntos, sem atraso entre eles: celular de um alto-falante só
   soma os canais, e um atraso apagaria notas nessa soma.
5. `node cenas/renderizar.mjs saida/BC-Fichas-previa-75s.mp4` (e `--marcacoes` para a versão da equipe).
   Para conferir quadros soltos: `node cenas/quadros.mjs <pasta> 12.5 33.0`.

O texto das legendas (e da locução, quando ligada) está em `roteiro.json` (campo `texto`) e, já dividido em
linhas, na tabela `quebras` do `linha.py`, que é a que vai para a imagem e para o `.srt`: os dois têm de dizer a
mesma coisa (`linha.py` confere). Os tempos dos toques na tela seguem as palavras das falas gravadas (`linha.py`),
e os papéis entram nas pausas entre elas (`linha.py` confere). Mudou o texto, mude nos dois lugares e refaça a
partir do passo 2.
