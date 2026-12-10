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

O agente não guarda a senha: guarda a **chave da senha** `K` no arquivo `dados\senha.dat`, na pasta do executável
(a instalação deixa a pasta `dados` só para Administradores e SISTEMA, e os arquivos novos herdam isso):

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
disco) só se a pessoa marcar "lembrar enquanto o programa estiver aberto", indexado pelo sal (as máquinas clonadas
da mesma imagem têm o mesmo sal e a mesma `K`: a senha é pedida uma vez só para todas).

**O PC exige o cálculo forte.** O DESAFIO não é autenticado: uma "máquina" falsa (ou alguém no meio) poderia pedir
`nb_blocks` e `nb_passes` pequenos e, com o ENTRAR que o PC mandaria, testar senhas fora da rede milhares de vezes
mais rápido. Por isso o viewer recusa, sem calcular nada a partir da senha, um DESAFIO com `nb_blocks` fora de 65536
a 262144 ou `nb_passes` fora de 3 a 10 ("A máquina pediu parâmetros de senha fora do padrão do BCF Viewer").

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

O agente responde **DESAFIO** (79 a 142 bytes):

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
chaves novas. Quem se passar por uma máquina (responder no lugar dela) recebe um ENTRAR com que pode testar senhas
fora da rede, ao custo do Argon2 de 64 MiB por palpite (poucos por segundo): por isso a senha deve ser longa. (Isso
só desaparece com um PAKE, que fica para depois.)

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
responde situação 2 a qualquer OLÁ até passarem 5 minutos da última falha. A falha é contada ANTES de mandar o
DESAFIO de situação 0, para que conexões em paralelo não testem mais senhas que o limite, e desfeita se a entrada
der certo ou se a conexão fechar (ou estourar o tempo) sem ter mandado um primeiro quadro inteiro: quem não mandou
ENTRAR não testou senha nenhuma (o PC faz isso quando percebe, pelo sal, que a senha da máquina mudou).

Tempo: o aperto de mão e a entrada têm de terminar em 10 s; uma sessão sem nenhuma mensagem do viewer por 20 s
(contados também desde a última TELA que terminou de sair, para uma tela grande numa rede lenta não derrubar a
sessão) é fechada (o viewer pede tela pelo menos 1 vez por segundo, mesmo minimizado; assim, se a conexão cair, a
máquina fica livre de novo em 20 s). Uma sessão por vez: enquanto houver uma, um novo OLÁ recebe situação 4. O
agente faz cada aperto de mão numa linha de execução curta própria (no máximo 4 ao mesmo tempo e 1 por endereço; as
demais fecham na hora), para que conexões que não falam não segurem a procura nem a entrada do técnico.

### 5. Mensagens

Viewer → agente:

| Tipo | Nome | Conteúdo |
| --- | --- | --- |
| `0x10` | PEDIR_TELA | u8: 1 = tela inteira, 0 = só o que mudou |
| `0x11` | MOUSE | x u16, y u16 (pixels da tela do agente), botões u8 (bit 0 esquerdo, bit 1 direito, bit 2 do meio), roda i16 (múltiplos de 120) |
| `0x12` | TECLA | vk u16, scan u16, flags u8 (bit 0 = soltou, bit 1 = tecla estendida) |
| `0x13` | CTRL_ALT_DEL | (nada): abre o Gerenciador de Tarefas da máquina (ver abaixo) |
| `0x1F` | TCHAU | (nada) |

Agente → viewer:

| Tipo | Nome | Conteúdo |
| --- | --- | --- |
| `0x02` | BEM-VINDO | ver acima |
| `0x20` | TELA | largura u16, altura u16, quantidade de retângulos u16, e cada retângulo: x u16, y u16, l u16, a u16, codificação u8, tamanho dos dados u32, dados |
| `0x21` | AVISO | texto (1 + até 63) |

Tipo desconhecido: ignora (compatibilidade futura). Mensagem curta demais: fecha.

### 6. Área de transferência e arquivos (como no TeamViewer)

Valem nos **dois sentidos** (do viewer para o agente e do agente para o viewer), só depois da entrada:

| Tipo | Nome | Conteúdo |
| --- | --- | --- |
| `0x50` | AREA_TEXTO | tamanho u32 (até 1 048 576) + texto UTF-8 |
| `0x51` | AREA_ARQUIVOS | geração u32, quantidade u32 (0 a 10 000; 0 = não há mais arquivos), total u64 (soma dos tamanhos, até 4 GiB), e cada item: tamanho u64, flags u8 (bit 0 = pasta), caminho (tamanho u16 + UTF-8) |
| `0x52` | PEDIR_ARQUIVOS | geração u32 |
| `0x53` | TRANSF_INICIO | id u32, motivo u8 (0 = resposta a PEDIR_ARQUIVOS, e então id = geração; 1 = soltar arquivos arrastados, só do viewer para o agente), x u16, y u16 (onde soltou, pixels da tela do agente; 0 no motivo 0), quantidade u32, total u64 |
| `0x54` | TRANSF_ITEM | id u32, índice u32, tamanho u64, flags u8 (bit 0 = pasta), caminho (u16 + UTF-8) |
| `0x55` | TRANSF_DADOS | id u32 + de 1 a 262 144 bytes do item atual |
| `0x56` | TRANSF_FIM | id u32 |
| `0x57` | TRANSF_CANCELAR | id u32, texto (1 + até 63) |
| `0x58` | TRANSF_RESULTADO | id u32, situação u8 (0 = feito; 1 = cancelado; 2 = sem espaço no disco; 3 = erro ao gravar; 4 = recusado), texto (1 + até 63: onde ficou, por exemplo `Área de Trabalho`, ou o erro) |

**Caminhos.** Sempre relativos, com `/` separando as partes, até 1024 bytes, até 32 partes, cada parte de 1 a 255
bytes. Recusa (situação 4) qualquer caminho vazio, absoluto, com letra de unidade, com parte `.` ou `..`, com
caractere de controle, caractere de direção do texto (U+200E, U+200F, U+202A a U+202E, U+2066 a U+2069, que fariam
`fatura<U+202E>fdp.exe` parecer `faturaexe.pdf`) ou `<>:"\|?*`, parte que termina em ponto ou espaço, ou nome
reservado do Windows (`CON`, `PRN`, `AUX`, `NUL`, `COM1`–`COM9`, `LPT1`–`LPT9`, com ou sem extensão, maiúsculas ou
minúsculas). A verificação é uma função só em `comum/` (`caminho_relativo_valido`), usada pelos dois lados antes de
criar qualquer arquivo. As pastas aparecem como item próprio (flag pasta, tamanho 0) antes dos arquivos de dentro.

**Ids e gerações.** Cada lado escolhe os seus: os do **viewer têm o bit 31 ligado** (0x80000000 a 0xFFFFFFFF) e
os do **agente, desligado** (1 a 0x7FFFFFFF; 0 nunca é usado). O id de uma transferência é sempre de quem manda os
arquivos (no motivo 0, a geração que quem copiou anunciou). Como TRANSF_CANCELAR só traz o id e vai para o receptor
e para o enviador, as faixas separadas impedem que um cancelamento num sentido desfaça a transferência do outro.

**Uma transferência.** Quem manda envia TRANSF_INICIO, depois, para cada item na ordem, TRANSF_ITEM seguido de
TRANSF_DADOS que somam exatamente o tamanho do item (nenhum para pasta ou arquivo vazio), e por fim TRANSF_FIM. Quem
recebe grava numa pasta temporária própria, `<sessão>-<id>` (com um número de sessão único no processo): no PC
dentro de `%TEMP%\BCFViewer\`; no agente, que roda como administrador, dentro de `temp\` na pasta do executável
(`C:\BCFViewer\temp`, onde só administradores gravam; o `%TEMP%` do usuário permitiria a um programa comum trocar a
pasta por um atalho e fazer o agente gravar ou apagar como administrador). Confere quantidade, tamanhos e total
(diferente = cancela), confere espaço livre no disco antes (`GetDiskFreeSpaceExW`, com folga de 100 MB) e responde
TRANSF_RESULTADO. Qualquer lado pode mandar TRANSF_CANCELAR; quem recebe apaga o que gravou. Uma transferência por
sentido de cada vez. As mensagens de tela, mouse e teclado continuam entre os pedaços (os pedaços de 256 KiB não
seguram a tela por muito tempo).

**Copiar e colar texto.** Cada lado vigia a própria área de transferência (`AddClipboardFormatListener` numa janela
própria; o agente usa uma janela só de mensagens, `HWND_MESSAGE`). Quando ela muda por ação da pessoa (não quando foi o
próprio programa que escreveu: `GetClipboardOwner()` é a sua janela) e tem texto (`CF_UNICODETEXT`), manda AREA_TEXTO
para o outro lado, que põe o texto na área de transferência dele. Texto maior que 1 MiB não é mandado.

**Copiar e colar arquivos.** Quando a área de transferência passa a ter arquivos (`CF_HDROP`), o lado que copiou
manda AREA_ARQUIVOS com a lista (pastas abertas por dentro). Mais de 10 000 itens, mais de 4 GiB ou nenhum nome
aceito: manda AREA_ARQUIVOS com quantidade 0 (o outro lado esquece a oferta anterior) e avisa (o agente com AVISO
"Demais para copiar de uma vez (máximo 10 000 arquivos e 4 GB)" ou "Nenhum arquivo copiado pode ir: os nomes não
são aceitos", o viewer na barra da janela). Itens repetidos no primeiro nível: só o primeiro vai. O outro lado põe na
sua área de transferência um `CF_HDROP` **sob demanda** (`SetClipboardData(CF_HDROP, NULL)`) e o formato `Preferred
DropEffect` = `DROPEFFECT_COPY`. Só quando alguém cola (Ctrl+V ou Colar no menu) chega `WM_RENDERFORMAT`: aí ele
manda PEDIR_ARQUIVOS, recebe a transferência na pasta temporária, mostrando o andamento (no PC: janela "Copiando
arquivos de <máquina>…" com Cancelar), e entrega o `CF_HDROP` com os itens de primeiro nível da pasta temporária; o
Windows copia de lá para onde a pessoa colou. Enquanto espera, a janela que respondeu ao `WM_RENDERFORMAT` processa
as próprias mensagens (`MsgWaitForMultipleObjects`). Limite de 10 minutos; passou disso ou foi cancelado, entrega
nada (o colar falha sem travar). Quem copiou guarda a lista (caminhos completos) da última geração; PEDIR_ARQUIVOS
de geração antiga recebe TRANSF_CANCELAR.

**Arrastar do PC para a máquina.** A janela da sessão aceita arquivos soltos (`DragAcceptFiles`, `WM_DROPFILES`). O
viewer converte o ponto para pixels da máquina e manda a transferência com motivo 1. No fim, o agente escolhe a pasta
de destino pelo ponto: se a janela embaixo (`WindowFromPoint`, `GetAncestor(GA_ROOT)`) for uma pasta aberta no
Explorador (classe `CabinetWClass`), a pasta dela (achada pela lista `IShellWindows`, comparando `HWND` e lendo
`LocationURL`, convertida com `PathCreateFromUrlW`); se for a Área de Trabalho (`Progman` ou `WorkerW`) ou qualquer
outra coisa, a Área de Trabalho do usuário (`SHGetKnownFolderPath(FOLDERID_Desktop)`). Move os itens para lá
(`MoveFileExW`, e, se já existir um com o mesmo nome, `nome (2).ext`, `nome (3).ext`…) e responde TRANSF_RESULTADO
com o nome da pasta. O viewer mostra "3 arquivos copiados para a Área de Trabalho da máquina".

**Arrastar da máquina para o PC** (soltar fora da janela da sessão): fica para a versão 2. Na versão 1, da máquina
para o PC é por copiar e colar.

**Limpeza.** As pastas temporárias de transferências terminadas são apagadas quando a sessão fecha (as do colar,
quando a área de transferência muda de novo) e, ao iniciar, as que tiverem mais de 24 horas.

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

Os retângulos de uma TELA nunca se sobrepõem. O viewer recusa (fecha) TELA cuja soma das áreas dos retângulos passe
de 2 telas (uma TELA com milhares de retângulos da tela inteira prenderia o PC por minutos), retângulo fora da
tela, tamanho descomprimido diferente de `l × a × 3` ou tela maior que
8192 × 8192.

**Mouse e teclado no agente.** `SendInput`. Mouse: `MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE` com `dx = x * 65535 /
(largura - 1)` (e o mesmo para y), mais os eventos de botão quando o estado muda em relação à última mensagem e
`MOUSEEVENTF_WHEEL` com a roda. Teclado: `wVk`, `wScan`, `KEYEVENTF_KEYUP` e `KEYEVENTF_EXTENDEDKEY` conforme as
flags. CTRL_ALT_DEL: o Ctrl+Alt+Del de verdade (`SendSAS`) só funciona num serviço do Windows ou num programa
assinado com `uiAccess`; o agente abre no lugar o Gerenciador de Tarefas (`taskmgr.exe` da pasta do sistema, com
prioridade normal), que é o que se quer quando o BC Fichas trava no modo caixa. Ao fechar a sessão, solta os botões
e as teclas que ficaram apertadas.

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

O viewer manda o pedido duas vezes (em 0 e 400 ms: broadcast se perde no Wi-Fi), junta as respostas por 1,5 s e
ignora as de `n` diferente e as repetidas (mesmo endereço).

## Agente: como roda

- `BCFViewerAgente.exe` sem argumentos: roda escondido (programa de janela sem janela, `-mwindows`), instância única
  (mutex `Local\BCFViewerAgente`), prioridade `BELOW_NORMAL_PRIORITY_CLASS`. Duas linhas de execução: a principal,
  com a janela só de mensagens da área de transferência e o laço de mensagens; e a de rede, que espera em `select`
  (TCP e UDP) sem gastar processador. Parado, não guarda imagens; as telas só existem durante a sessão. A área de
  transferência só é vigiada e mandada enquanto há uma sessão.
- `--definir-senha`: pede a senha duas vezes no console (sem mostrar o que se digita; se a entrada não for um
  console, lê duas linhas da entrada padrão, para os testes), exige 8 caracteres, grava `senha.dat`. Sai com 0 se
  gravou.
- `--teste`: como sem argumentos, mas no console, escrevendo o que acontece na saída padrão (para os testes).
- Registro curto em `dados\agente.log` (até 256 KB; passou disso, o anterior vira `agente.log.1` e recomeça):
  início, conexões (endereço), entradas, senhas erradas, fim de sessão. Nunca a senha nem chaves.
- Ciente de DPI (manifesto `dpiAware` = `true/pm`), para capturar e posicionar o mouse em pixels de verdade.
- Captura: `BitBlt` da tela (`GetDC(NULL)`) para uma `CreateDIBSection` de 32 bits de cima para baixo, sem
  `CAPTUREBLT`. Até 10 capturas por segundo; depois de 2 s sem mudança, 4 por segundo, voltando a 10 quando a tela
  muda ou chega mouse ou teclado. Se a captura falhar (tela de bloqueio, UAC), manda uma vez o AVISO "Tela bloqueada
  ou pergunta do Windows (UAC): use o UltraVNC" e, quando voltar, "A tela da máquina voltou a aparecer".
- Ao fim da sessão, tira da área de transferência da máquina o texto que veio do PC e a oferta de arquivos ainda
  não colada (o que o técnico copiou não fica no tablet).
- Instalação (scripts de `instalar/`): pasta `C:\BCFViewer`, tarefa agendada "BCF Viewer Agente" ao entrar no Windows
  (qualquer usuário, `S-1-5-32-545`, privilégios mais altos), regra do firewall do Windows só para o
  `BCFViewerAgente.exe` e só para `localsubnet`, pasta `dados` (com o `senha.dat` e o log) só para Administradores e
  SISTEMA. O usuário do tablet tem de ser administrador (a tarefa roda com o token elevado dele).

## Viewer: como roda

- Janela principal "BCF Viewer": lista das máquinas achadas (nome, endereço, situação), botão **Procurar máquinas**
  (também ao abrir), campo para digitar um endereço, botão **Conectar** (e duplo clique na lista).
- Conectar: pede a senha (campo escondido) com a opção "Lembrar a senha enquanto o BCF Viewer estiver aberto". A
  conexão e o Argon2 rodam numa linha de execução separada ("Conectando…"), sem travar a janela.
- Cada sessão abre uma janela "nome (endereço) — BCF Viewer" que mostra a tela inteira ajustada à janela, sem
  distorcer (`StretchBlt` com `HALFTONE`). Mouse e teclado vão para a máquina quando a janela está em foco (todas as
  teclas, até Alt+F4; as teclas do Windows ficam no PC). Menus: **Máquina** (Abrir o Gerenciador de Tarefas da
  máquina, Atualizar a tela, Cancelar a cópia de arquivos, Desconectar) e **Ver** (Ajustar à janela / Tamanho
  real com barras de rolagem, Só ver — sem mandar mouse e teclado).
- Área de transferência compartilhada com cada sessão aberta (texto e arquivos, nos dois sentidos; ao conectar, o que
  já estava copiado no PC também vai) e arquivos soltos na janela da sessão vão para a máquina (seção 6). O que vem
  de uma máquina fica só no PC (não é repassado às outras sessões).
- O BCFViewer.exe não importa DLLs que o Windows procuraria primeiro na pasta do programa (`bcrypt.dll` e
  `iphlpapi.dll` são carregadas pelo caminho da pasta do sistema), para que uma DLL deixada na pasta de Downloads não
  rode dentro dele.
- Mensagens em português para cada situação e erro (senha incorreta, ocupada, muitas tentativas, sem senha
  definida, versão diferente, fora da rede interna, não conectou, a conexão caiu).
