# Vídeo de apresentação (prévia de 75 s)

Prévia do filme comercial da locação do BC Fichas, montada sem filmagem: telas, fichas e painel gerados pelo
próprio programa (a versão com o painel do celular) com o evento de exemplo **Arraiá da Praça**, fotos da
máquina do site, locução guia com voz sintética, trilha original e legendas. A máquina não aparece imprimindo:
em cada etapa entra só o papel daquela etapa (ficha, comprovante ou relatório), com o som da impressora. As cenas
de operação, do papel e da entrega devem ser trocadas por filmagens reais (lista de captação no documento do
Claude).

## Arquivos prontos (`saida/`)

| Arquivo | O que é |
| --- | --- |
| `BC-Fichas-previa-75s.mp4` | Prévia limpa: MP4, H.264, 1920 × 1080, 30 fps, som AAC 48 kHz, legendas na imagem |
| `BC-Fichas-previa-75s-marcacoes.mp4` | A mesma, com o nome da tomada a filmar em cada trecho e o tempo no canto |
| `BC-Fichas-previa-75s.srt` | Legendas em português (até 2 linhas) |

## Como refazer

Precisa de .NET 10, libfaketime, Chromium/Playwright, ffmpeg e Python 3 com `piper-tts`, `numpy`, `scipy`
(e `faster-whisper` para o tempo das palavras e a escolha das tomadas, `pyworld` para o tom de pergunta).

1. `./gerar-telas.sh` — telas, fichas, comprovantes e painel do celular (`material/`), pelo teste
   `rede/tests/BCFichas.Tests/Video/VideoDaApresentacaoTests.cs` (só roda quando chamado por este script).
2. `python audio/locucao.py <pasta-dos-modelos>` — falas (vozes `pt_BR-cadu-medium` e `pt_BR-faber-medium`
   do [Piper](https://huggingface.co/rhasspy/piper-voices)); depois `python audio/palavras.py`. Com
   `--so l5b,l5c` os dois refazem só essas falas (a voz sintética sai um pouco diferente a cada geração). Com
   `--tomadas 6`, a locução gera 6 tomadas de cada fala e fica com a que o reconhecimento de voz entende melhor;
   depois confira se cada fala cabe no tempo dela (`linha.py` avisa quando uma encosta na outra). Em seguida,
   `python audio/pergunta.py` dá o tom de pergunta às falas com o campo `pergunta` no `roteiro.json` (a voz
   sintética diz "Pagou com vinte reais?" como afirmação; o script sobe o tom em "reais" sem mudar a duração).
   Os tempos desse campo valem para a tomada gravada: se a fala for refeita, veja o tom da tomada nova com
   `python audio/pergunta.py --mostrar l3a` e acerte os tempos.
3. `python linha.py` — linha do tempo (`cenas/linha.js`, `audio/eventos.json`) e legendas (`saida/*.srt`).
4. `python audio/trilha.py` e `python audio/mixar.py` — trilha e mixagem (-15 LUFS, pico até -3 dBTP, com
   limitador que antecipa os picos em vez de recortar a onda).
5. `node cenas/renderizar.mjs saida/BC-Fichas-previa-75s.mp4` (e `--marcacoes` para a versão da equipe).
   Para conferir quadros soltos: `node cenas/quadros.mjs <pasta> 12.5 33.0`.

O texto falado está em `roteiro.json`; os tempos dos toques na tela seguem as palavras da locução
(`linha.py`), e as impressões caem nas pausas da fala (`linha.py` confere). Mudou a locução, refaça a partir do
passo 2.
