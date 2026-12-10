# BCF Viewer

Acesso remoto interno das máquinas de fichas, leve e só para a rede local. Do PC você vê a tela da máquina, usa o
mouse e o teclado, copia e cola texto e arquivos nos dois sentidos (Ctrl+C num lado, Ctrl+V no outro) e arrasta
arquivos do PC para dentro da janela da máquina, como no TeamViewer — mas sem internet, sem conta e sem nada
instalado além de dois programas pequenos.

| Parte | Onde vai | Tamanho | Pacote no GitHub (Actions → BCF Viewer) |
| --- | --- | --- | --- |
| `BCFViewerAgente.exe` | em cada máquina de fichas | ≈ 230 KB | `BCFViewer-Agente-tablet` (com o instalador) |
| `BCFViewer.exe` | no PC do técnico (Windows 7 ou mais novo) | ≈ 300 KB | `BCFViewer-PC` |

Os dois são programas Windows de 32 bits (rodam também em Windows de 64 bits), sem .NET, sem DLL extra e sem
instalador no PC. Parado, o agente gasta menos de 3 MB de memória própria e nenhum processador.

## Baixar os pacotes

1. Entre no GitHub com a sua conta e abra o projeto.
2. Clique na aba **Actions** e, à esquerda, em **BCF Viewer**.
3. Abra a execução mais de cima com o sinal verde (✓).
4. Lá embaixo, em **Artifacts**, clique em `BCFViewer-Agente-tablet` (para as máquinas) e `BCFViewer-PC` (para o
   PC); cada um baixa como ZIP. `BCFViewer-telas` tem fotos das telas tiradas no teste.
5. Se não houver Artifacts ou estiverem vencidos (o GitHub apaga depois de uns 90 dias), clique em **Run workflow**
   > **Run workflow** nessa mesma página, espere uns 10 minutos e volte ao passo 3.

Os programas não têm assinatura digital: se o Windows mostrar "O Windows protegeu o computador", clique em "Mais
informações" e depois em "Executar assim mesmo".

## Instalar nas máquinas de fichas

1. Baixe o pacote `BCFViewer-Agente-tablet`, tire tudo do ZIP e copie a pasta para o tablet principal (o que vira
   a imagem dos outros).
2. No tablet (fora do modo caixa), com o usuário do caixa (tem de ser administrador), abra o `instalar.cmd` e toque
   em Sim.
3. Escolha a **senha do BCF Viewer** (pelo menos 8 caracteres; de preferência uma frase longa) numa janela que abre
   pedindo duas vezes. Use a mesma em todas as máquinas.
4. Pronto: o agente fica em `C:\BCFViewer`, abre sozinho toda vez que o Windows entrar (também no modo caixa) e o
   firewall do Windows só o libera para a rede local.

Trocar a senha: `trocar-senha.cmd`. Tirar da máquina: `desinstalar.cmd`. O passo a passo completo está no
`LEIA-ME.txt` do pacote. O UltraVNC continua instalado e funcionando (outra porta).

## Usar no PC

1. Baixe o pacote `BCFViewer-PC` e abra o `BCFViewer.exe` com o PC na mesma rede das máquinas.
2. A lista mostra as máquinas achadas (nome, endereço, livre ou em uso). Se não aparecer, digite o endereço.
3. Dois cliques na máquina e a senha do BCF Viewer (as máquinas clonadas da mesma imagem pedem uma vez só). A tela
   abre numa janela; mouse e teclado vão para a máquina enquanto a janela estiver em foco (todas as teclas, até o
   Alt+F4; para fechar a janela, use o X ou Máquina > Desconectar).
4. Arquivos: copie e cole, ou arraste do PC para dentro da janela (vão para a pasta embaixo do mouse ou para a
   Área de Trabalho da máquina).

## Segurança

- **Só rede interna.** O agente recusa qualquer conexão que não venha de um endereço de rede local (192.168.x.x,
  10.x.x.x, 172.16–31.x.x, 169.254.x.x) e o PC recusa conectar fora disso. Não há servidor na internet.
- **Senha própria.** A máquina guarda só uma chave tirada da senha (Argon2id, 64 MB e 3 passadas), numa pasta que
  só administradores leem. A senha nunca passa pela rede: o PC prova que a conhece e as duas pontas combinam chaves
  novas a cada conexão (X25519); a tela, o teclado e os arquivos vão cifrados (XChaCha20-Poly1305). O PC recusa uma
  "máquina" que peça um cálculo de senha mais fraco que esse. Quem conseguisse se passar por uma máquina na rede
  ainda poderia testar senhas devagar (poucas por segundo): use uma senha longa.
- **Senha errada:** depois de 5 tentativas em 5 minutos, a máquina recusa por 5 minutos. Uma pessoa por vez em
  cada máquina; se a conexão cair, a máquina fica livre de novo em 20 segundos.
- **Nada do PC fica na máquina:** o texto copiado do PC sai da área de transferência da máquina quando a sessão
  acaba, e o que se copia numa máquina não vai para as outras.
- Arquivos recebidos só são gravados em caminhos conferidos (nada de `..`, unidade ou nome reservado).

## O que ainda não faz

- Tela de bloqueio do Windows e perguntas de permissão (UAC): o PC avisa; use o UltraVNC.
- Ctrl+Alt+Del de verdade (o Windows só aceita de serviços do sistema). No lugar dele, o menu Máquina tem "Abrir o
  Gerenciador de Tarefas da máquina".
- Arrastar da máquina para fora da janela, até o PC (versão 2). Por enquanto, da máquina para o PC é por copiar e
  colar.
- Copiar e colar imagens (só texto e arquivos); texto com mais de 1 MB também não vai.
- Avisar no tablet que alguém está conectado: quem está na máquina não vê nenhum sinal.

## Para quem for mexer no código

- C (MinGW-w64, i686), Win32 puro. `comum/` é C portátil (protocolo, cripto, tela, arquivos) e compila também no
  Linux para os testes. `agente/` e `viewer/` são os dois programas. Bibliotecas de terceiros em `terceiros/`
  (Monocypher e miniz, sem mudança).
- O protocolo, byte a byte, está em [`PROTOCOLO.md`](PROTOCOLO.md).
- `make` gera `saida/BCFViewerAgente.exe` e `saida/BCFViewer.exe`; `make testes-linux` (e `testes-linux-san`, com
  ASan e UBSan) roda os testes da parte comum; `make testes-windows` gera `testes_comum.exe` e `e2e.exe`.
- O GitHub Actions (`.github/workflows/bcfviewer.yml`) compila sem avisos e roda: os testes da parte comum no Linux
  (também com ASan e UBSan) e no Windows; o teste de ponta a ponta do agente (`testes/e2e.c`: sobe o agente de
  verdade e testa procura, senha, situações, tela, mouse, teclado, copiar e colar texto e arquivos nos dois
  sentidos, soltar arquivos, cancelamentos e a memória do agente parado); o do programa do PC
  (`testes/e2e_viewer.c`: a parte de rede de verdade do viewer contra o agente); os instaladores (instala, confere
  tarefa, firewall e permissões, troca a senha e desinstala); tira fotos das telas (`testes/capturar_telas.ps1`) e
  monta os pacotes.
