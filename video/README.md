# Vídeo de apresentação (prévia de 75 s)

Prévia do filme comercial da locação da BC Fichas, montada sem filmagem: telas, fichas e painel gerados pelo
próprio programa (versão Rede) com o evento de exemplo **Arraiá da Praça**, fotos da máquina do site,
locução guia com voz sintética, trilha original e legendas. As cenas de operação, impressão e entrega devem
ser trocadas por filmagens reais (lista de captação no documento do Claude).

## Arquivos prontos (`saida/`)

| Arquivo | O que é |
| --- | --- |
| `BC-Fichas-previa-75s.mp4` | Prévia limpa: MP4, H.264, 1920 × 1080, 30 fps, som AAC 48 kHz, legendas na imagem |
| `BC-Fichas-previa-75s-marcacoes.mp4` | A mesma, com o nome da tomada a filmar em cada trecho e o tempo no canto |
| `BC-Fichas-previa-75s.srt` | Legendas em português (até 2 linhas) |

## Como refazer

Precisa de .NET 10, libfaketime, Chromium/Playwright, ffmpeg e Python 3 com `piper-tts`, `numpy`, `scipy`
(e `faster-whisper` para o tempo das palavras).

1. `./gerar-telas.sh` — telas, fichas, comprovantes e painel do celular (`material/`), pelo teste
   `rede/tests/BCFichas.Tests/Video/VideoDaApresentacaoTests.cs` (só roda quando chamado por este script).
2. `python audio/locucao.py <pasta-dos-modelos>` — falas (vozes `pt_BR-cadu-medium` e `pt_BR-faber-medium`
   do [Piper](https://huggingface.co/rhasspy/piper-voices)); depois `python audio/palavras.py`. Com
   `--so l5b,l5c` os dois refazem só essas falas (a voz sintética sai um pouco diferente a cada geração).
3. `python linha.py` — linha do tempo (`cenas/linha.js`, `audio/eventos.json`) e legendas (`saida/*.srt`).
4. `python audio/trilha.py` e `python audio/mixar.py` — trilha e mixagem (-15 LUFS, pico até -3 dBTP, com
   limitador que antecipa os picos em vez de recortar a onda).
5. `node cenas/renderizar.mjs saida/BC-Fichas-previa-75s.mp4` (e `--marcacoes` para a versão da equipe).
   Para conferir quadros soltos: `node cenas/quadros.mjs <pasta> 12.5 33.0`.

O texto falado está em `roteiro.json`; os tempos dos toques na tela seguem as palavras da locução
(`linha.py`), e as impressões caem nas pausas da fala (`linha.py` confere). Mudou a locução, refaça a partir do
passo 2.
