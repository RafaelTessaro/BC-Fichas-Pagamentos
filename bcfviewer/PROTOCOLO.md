# BCF Viewer — protocolo e desenho (versão 1)

Documento técnico: é o que o agente (na máquina de fichas) e o BCF Viewer (no PC) seguem byte a byte. Quem só vai
usar o programa lê o `README.md`.

## Peças

| Programa | Onde roda | O que faz |
| --- | --- | --- |
| `BCFViewerAgente.exe` | em cada máquina de fichas (Windows 10 de 32 bits, pouca memória) | responde à procura na rede, confere a senha, captura a tela e repete o mouse e o teclado |
| `BCFViewer.exe` | no PC do técnico (Windows 7 ou mais novo, 32 ou 64 bits) | acha as máquinas da rede, pede a senha, mostra a tela e manda mouse e teclado |

Os dois são programas Win32 em C, sem dependências (nada de .NET, VC++ redist, DLL extra), compilados com MinGW-w64
para i686 (rodam em Windows de 32 e de 64 bits). O código comum fica em `comum/` e é C portátil (compila também no
Linux para os testes de unidade). Código de terceiros em `terceiros/` (Monocypher 4.0.2 e miniz 3.0.2, sem mudança).

## Regras que valem em tudo

- **Só rede interna.** Endereço "interno" é IPv4 em 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, 169.254.0.0/16 ou
  127.0.0.0/8. O agente fecha na hora qualquer conexão TCP e ignora qualquer pacote UDP que venha de outro endereço;
  o BCF Viewer recusa conectar num endereço que não seja interno (mensagem: "Endereço fora da rede interna: o BCF
  Viewer só funciona na rede local"). Não há servidor na internet, retransmissão nem IPv6.
- Inteiros em **little-endian**. Texto em **UTF-8** (no Windows, converter de/para UTF-16 com
  `WideCharToMultiByte`/`MultiByteToWideChar`). Tamanhos de texto em 1 byte, no máximo 63 bytes.
- **Porta 5960**: TCP para a sessão, UDP para a procura.
- Todo número aleatório vem do sistema: `BCryptGenRandom(NULL, buf, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG)` no Windows,
  `getrandom`/`/dev/urandom` no Linux (só nos testes). Uma função só: `aleatorio(buf, n)` em `comum/`.
- Segredos (senha digitada, chave da senha, chaves da sessão, segredos efêmeros) são apagados com `crypto_wipe` assim
  que deixam de ser usados.

## Senha

A senha é **própria do BCF Viewer** (não é a senha técnica do BC Fichas). Mínimo de 8 caracteres. É definida na
instalação do agente (`BCFViewerAgente.exe --definir-senha`) e pode ser trocada rodando o mesmo comando de novo.

O agente não guarda a senha: guarda a **chave da senha** `K` no arquivo `senha.dat`, na pasta do executável:

| Campo | Bytes | Valor |
| --- | --- | --- |
| marca | 4 | `BCFS` |
| versão | 1 | 1 |
| nb_blocks | 4 | 65536 (64 MiB) |
| nb_passes | 4 | 3 |
| sal | 16 | aleatório, novo a cada troca de senha |
| K | 32 | Argon2id(senha em UTF-8, sal, nb_blocks, nb_passes, 1 lane), extras: `ad` = `BCF Viewer senha v1`, sem `key` |

Total 61 bytes. Grava-se num arquivo temporário e troca-se com `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING |
MOVEFILE_WRITE_THROUGH)`. Ler: marca, versão e tamanho exatos, nb_blocks entre 8 e 1048576, nb_passes entre 1 e 10;
qualquer coisa diferente = "sem senha definida". O agente relê o arquivo a cada conexão (trocar a senha não exige
reiniciar). O BCF Viewer calcula `K` com os parâmetros e o sal que o agente manda e guarda `K` em memória (nunca em
disco) só se a pessoa marcar "lembrar enquanto o programa estiver aberto", indexado por (endereço, sal).

## Sessão TCP

### 1. Aperto de mão (sem cifra)

O BCF Viewer conecta e manda **OLÁ** (54 bytes):

| Campo | Bytes |
| --- | --- |
| `BCFV` | 4 |
| versão = 1 | 1 |
| papel = 1 (viewer) | 1 |
| `e_v`: chave pública X25519 efêmera do viewer | 32 |
| `n_v`: aleatório | 16 |

O agente responde **DESAFIO** (75 a 138 bytes):

| Campo | Bytes |
| --- | --- |
| `BCFV` | 4 |
| versão = 1 | 1 |
| situação | 1: 0 = pode entrar; 1 = sem senha definida; 2 = muitas tentativas erradas, espere; 3 = versão incompatível; 4 = máquina já está sendo acessada |
| nb_blocks | 4 |
| nb_passes | 4 |
| sal | 16 |
| `e_a`: chave pública X25519 efêmera do agente | 32 |
| `n_a`: aleatório | 16 |
| nome da máquina | 1 + até 63 (tamanho e UTF-8; nome do Windows, `GetComputerNameExW(ComputerNamePhysicalDnsHostname)`) |

Com situação diferente de 0, os campos de chave vão zerados e o agente fecha a conexão depois de mandar. Se o OLÁ
tiver marca, papel ou tamanho errados, o agente fecha sem responder; versão diferente de 1 = situação 3.

### 2. Chaves da sessão

Os dois lados calculam, com `crypto_*` do Monocypher:

```
dh     = X25519(segredo efêmero próprio, chave pública efêmera do outro)   -- se dh vier todo zero: aborta
th     = BLAKE2b, 64 bytes, de (OLÁ inteiro || DESAFIO inteiro)          -- os bytes exatamente como trafegaram
chaves = BLAKE2b com chave K, 64 bytes, de ("BCFV chaves v1" (14 bytes, sem zero no fim) || dh || th)
k_va   = chaves[0..32)    -- viewer -> agente
k_av   = chaves[32..64)   -- agente -> viewer
```

Assim a senha nunca trafega; quem só escuta a rede não consegue nem testar senhas (falta `dh`), e cada sessão tem
chaves novas.

### 3. Quadros cifrados

Depois do aperto de mão, tudo vai em quadros:

| Campo | Bytes |
| --- | --- |
| tamanho `L` (do que vem depois: 16 + texto) | 4 |
| `mac` | 16 |
| texto cifrado | `L - 16` |

Cifra: `crypto_aead_lock(cifrado, mac, chave da direção, nonce, ad = os 4 bytes de L, ad_size = 4, texto, L - 16)`
(XChaCha20-Poly1305). `nonce` = 24 bytes: contador da direção em u64 no início, o resto zero. Cada direção tem o seu
contador, que começa em 0 e sobe 1 por quadro; não pode dar a volta (fecha antes de 2^63). `L` vai de 17 a
16 777 216 (16 MiB); fora disso, fecha. Falha de `crypto_aead_unlock` = fecha a conexão (e, no agente, conta como
senha errada se for o primeiro quadro).

O primeiro byte do texto é o **tipo** da mensagem.

### 4. Entrada

1. O viewer manda o primeiro quadro: **ENTRAR** (`0x01`) seguido de `BCF Viewer` (10 bytes). Decifrar com sucesso é a
   prova de que ele sabe a senha.
2. Senha errada (falha ao decifrar o primeiro quadro ou conteúdo diferente): o agente espera 1 s, manda os 4 bytes
   `FE FF FF FF` (u32 `0xFFFFFFFE`, sem cifra) e fecha. O viewer, ao ler `0xFFFFFFFE` no lugar de um tamanho de
   quadro, mostra "Senha incorreta".
3. Senha certa: o agente manda **BEM-VINDO** (`0x02`): largura u16, altura u16 (pixels de verdade da tela principal),
   flags u32 (bit 0 = aceita mouse e teclado), nome da versão do agente (1 + até 63, ex.: `1.0.0`).

Tentativas erradas: o agente guarda as horas das últimas falhas (de qualquer endereço). Com 5 falhas em 5 minutos,
responde situação 2 a qualquer OLÁ até passarem 5 minutos da última falha.

Tempo: o aperto de mão e a entrada têm de terminar em 10 s; uma sessão sem nenhuma mensagem do viewer por 60 s é
fechada. Uma sessão por vez: enquanto houver uma, um novo OLÁ recebe situação 4.

### 5. Mensagens

Viewer → agente:

| Tipo | Nome | Conteúdo |
| --- | --- | --- |
| `0x10` | PEDIR_TELA | u8: 1 = tela inteira, 0 = só o que mudou |
| `0x11` | MOUSE | x u16, y u16 (pixels da tela do agente), botões u8 (bit 0 esquerdo, bit 1 direito, bit 2 do meio), roda i16 (múltiplos de 120) |
| `0x12` | TECLA | vk u16, scan u16, flags u8 (bit 0 = soltou, bit 1 = tecla estendida) |
| `0x13` | CTRL_ALT_DEL | (nada) |
| `0x1F` | TCHAU | (nada) |

Agente → viewer:

| Tipo | Nome | Conteúdo |
| --- | --- | --- |
| `0x02` | BEM-VINDO | ver acima |
| `0x20` | TELA | largura u16, altura u16, quantidade de retângulos u16, e cada retângulo: x u16, y u16, l u16, a u16, codificação u8, tamanho dos dados u32, dados |
| `0x21` | AVISO | texto (1 + até 63) |

Tipo desconhecido: ignora (compatibilidade futura). Mensagem curta demais: fecha.

**Fluxo da tela.** O viewer manda PEDIR_TELA (inteira na primeira vez) e só pede de novo depois de desenhar a
resposta: é isso que segura o ritmo numa rede lenta. Ao receber PEDIR_TELA com 0, o agente captura até achar mudança
(no máximo 10 capturas por segundo) ou até passar 1 s, e responde TELA (com 0 retângulos se nada mudou). Com 1,
responde a tela toda. Se a resolução mudar, a TELA traz o tamanho novo e a tela toda.

**Retângulos.** A tela é dividida em ladrilhos de 64 × 64 (os da borda menores). Ladrilho mudou = algum pixel
diferente da última tela mandada. Ladrilhos mudados vizinhos na mesma fileira viram um retângulo só. Codificações:

| Código | Dados |
| --- | --- |
| 0 | pixels em BGR (3 bytes por pixel, linha a linha, de cima para baixo), comprimidos com `mz_compress2(..., nível 1)` do miniz (formato zlib) |
| 1 | cor sólida: B, G, R (3 bytes) — quando o retângulo inteiro tem uma cor só |

O viewer recusa (fecha) retângulo fora da tela, tamanho descomprimido diferente de `l × a × 3` ou tela maior que
8192 × 8192.

**Mouse e teclado no agente.** `SendInput`. Mouse: `MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE` com
`dx = x * 65535 / (largura - 1)` (e o mesmo para y), mais os eventos de botão quando o estado muda em relação à última
mensagem e `MOUSEEVENTF_WHEEL` com a roda. Teclado: `wVk`, `wScan`, `KEYEVENTF_KEYUP` e `KEYEVENTF_EXTENDEDKEY`
conforme as flags. CTRL_ALT_DEL: `SendSAS(FALSE)` de `sas.dll` se existir (carregada com `LoadLibraryW`); se não,
ignora. Ao fechar a sessão, solta os botões e as teclas que ficaram apertadas.

## Procura na rede (UDP 5960)

O viewer manda para `255.255.255.255:5960` e para o endereço de broadcast de cada placa de rede IPv4 ligada
(`GetAdaptersAddresses`, endereço `|` máscara invertida):

| Campo | Bytes |
| --- | --- |
| `BCFV?` | 5 |
| versão = 1 | 1 |
| `n`: aleatório | 8 |

O agente responde só para o endereço de origem, e só se ele for interno:

| Campo | Bytes |
| --- | --- |
| `BCFV!` | 5 |
| versão = 1 | 1 |
| `n` (o mesmo do pedido) | 8 |
| porta TCP u16 | 2 |
| ocupado u8 (1 = já há uma sessão) | 1 |
| nome da máquina | 1 + até 63 |

O viewer junta as respostas por 1,5 s, ignora as de `n` diferente e as repetidas (mesmo endereço).

## Agente: como roda

- `BCFViewerAgente.exe` sem argumentos: roda escondido (programa de janela sem janela, `-mwindows`), instância única
  (mutex `Local\BCFViewerAgente`), prioridade `BELOW_NORMAL_PRIORITY_CLASS`. Parado, só espera em `select` (sem
  gastar processador) e não guarda imagens; as telas só existem durante a sessão.
- `--definir-senha`: pede a senha duas vezes no console (sem mostrar o que se digita; se a entrada não for um
  console, lê duas linhas da entrada padrão, para os testes), exige 8 caracteres, grava `senha.dat`. Sai com 0 se
  gravou.
- `--teste`: como sem argumentos, mas no console, escrevendo o que acontece na saída padrão (para os testes).
- Registro curto em `agente.log` na pasta do executável (até 256 KB; passou disso, recomeça): início, conexões
  (endereço), entradas, senhas erradas, fim de sessão. Nunca a senha nem chaves.
- Ciente de DPI (manifesto `dpiAware` = `true/pm`), para capturar e posicionar o mouse em pixels de verdade.
- Captura: `BitBlt` da tela (`GetDC(NULL)`) para uma `CreateDIBSection` de 32 bits de cima para baixo, sem
  `CAPTUREBLT`. Se a captura falhar (tela de bloqueio, UAC), não manda mudanças e tenta de novo na próxima.
- Instalação (scripts de `instalar/`): pasta `C:\BCFViewer`, tarefa agendada "BCF Viewer Agente" ao entrar no Windows
  (qualquer usuário, `S-1-5-32-545`, privilégios mais altos), regra do firewall do Windows só para o
  `BCFViewerAgente.exe` e só para `localsubnet`, `senha.dat` legível só por Administradores e SISTEMA.

## Viewer: como roda

- Janela principal "BCF Viewer": lista das máquinas achadas (nome, endereço, situação), botão **Procurar máquinas**
  (também ao abrir), campo para digitar um endereço, botão **Conectar** (e duplo clique na lista).
- Conectar: pede a senha (campo escondido) com a opção "Lembrar a senha enquanto o BCF Viewer estiver aberto". A
  conexão e o Argon2 rodam numa linha de execução separada ("Conectando…"), sem travar a janela.
- Cada sessão abre uma janela "nome (endereço) — BCF Viewer" que mostra a tela inteira ajustada à janela, sem
  distorcer (`StretchDIBits` com `HALFTONE`). Mouse e teclado vão para a máquina quando a janela está em foco.
  Menus: **Máquina** (Enviar Ctrl+Alt+Del, Atualizar a tela, Desconectar) e **Ver** (Ajustar à janela / Tamanho
  real com barras de rolagem, Só ver — sem mandar mouse e teclado).
- Mensagens em português para cada situação e erro (senha incorreta, ocupada, muitas tentativas, sem senha
  definida, versão diferente, fora da rede interna, não conectou, a conexão caiu).
