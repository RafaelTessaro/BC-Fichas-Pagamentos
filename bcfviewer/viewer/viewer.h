/*
 * viewer.h - BCFViewer.exe, o programa do PC do técnico: declarações comuns às partes do viewer.
 *
 * Partes:
 *   principal.c      wWinMain, janela principal (lista de máquinas, procura, Conectar), diálogo da senha, chaves K
 *                    lembradas e o encerramento do programa.
 *   sessao_rede.c    uma sessão = uma conexão: linha leitora (conecta, entra e depois só recebe) e linha de envio
 *                    (só manda: fila de saída e pedaços de arquivo).
 *   sessao_janela.c  janela de cada sessão: tela, mouse, teclado, menus, barra de situação, Reconectar.
 *   area.c           área de transferência do PC (seção 6): vigia, manda, recebe, entrega arquivos ao colar.
 *   arquivos.c       listas de arquivos do PC, pastas temporárias, gravação e leitura de disco das transferências.
 *   util.c           UTF-8/UTF-16, DPI, fonte do sistema e mensagens.
 *
 * Linhas de execução:
 *   principal  todas as janelas e a área de transferência. NUNCA chama quadro_enviar nem espera a rede: põe as
 *              mensagens na fila de saída da sessão (sessao_mandar) e acorda a linha de envio.
 *   procura    uma por procura (UDP, 1,5 s); devolve o resultado com PostMessage para a janela principal.
 *   leitora    uma por sessão: só recebe (sempre lendo, para nunca travar o TCP com o agente, que também manda
 *              telas grandes) e responde pondo mensagens na fila de saída.
 *   envio      uma por sessão: é a única que chama quadro_enviar (mesmo assim protegido por trava_quadro).
 * As linhas de rede avisam a principal com PostMessage para a janela da área de transferência (que existe do
 * começo ao fim do programa), levando só o número da sessão: os dados ficam na fila de eventos da sessão, protegida
 * por trava. Nada é mandado por PostMessage para uma janela que pode ter sido destruída.
 */
#ifndef BCF_VIEWER_H
#define BCF_VIEWER_H

#include "../comum/rede_win.h"   /* antes de <windows.h> (winsock2) */

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdint.h>

#include "../comum/bcf.h"
#include "../comum/mensagens.h"
#include "../comum/sessao.h"
#include "../comum/transf.h"
#include "recursos.h"

/* ---- Mensagens privadas ---- */
#define WM_BCF_SESSAO    (WM_APP + 1)   /* janela da área: wParam = id da sessão com novidades */
#define WM_BCF_PROCURA   (WM_APP + 2)   /* janela principal: lParam = procura_resultado* (dono: quem recebe) */
#define WM_BCF_AREA      (WM_APP + 3)   /* janela da área: tentar de novo o que ficou pendente */

#define TITULO_PROGRAMA  L"BCF Viewer"
#define CAMINHO_MAX_W    32768          /* caminhos longos (\\?\) */
/* sessao_conectar falhou (o Windows não criou a linha de execução da conexão). */
#define TEXTO_SEM_LINHA  L"Não foi possível começar a conexão (faltou memória)."

/* ======================== util.c ======================== */

/* Converte n bytes de UTF-8 (sequências inválidas viram U+FFFD) para um texto UTF-16 novo (malloc, com zero no fim).
 * NULL se faltar memória. */
wchar_t *utf8_para_utf16(const char *s, size_t n);
/* Converte n caracteres UTF-16 para UTF-8 novo (malloc, com zero no fim); *n8 = bytes sem o zero. */
char *utf16_para_utf8(const wchar_t *w, size_t n, size_t *n8);
/* Copia texto UTF-8 (com zero no fim) para um buffer UTF-16 de cap caracteres (corta se não couber). */
void utf8_copiar(wchar_t *destino, size_t cap, const char *s);
/* Copia UTF-16 para UTF-8 num buffer de cap bytes, sem partir caractere (corta se não couber). */
void utf16_copiar(char *destino, size_t cap, const wchar_t *w);
/* Monta texto com formato (_vsnwprintf), sempre com zero no fim. Use %ls para textos e %u para números. */
void formatar(wchar_t *s, size_t cap, const wchar_t *formato, ...);
/* "12 bytes", "3,4 KB", "12,5 MB", "1,2 GB". */
void formatar_bytes(wchar_t *s, size_t cap, uint64_t n);
/* "nome (endereço)", ou só o endereço quando a máquina não tem outro nome (endereço digitado e ainda não entrou). */
void maquina_rotulo(wchar_t *s, size_t cap, const wchar_t *nome, const wchar_t *endereco);

UINT dpi_sistema(void);
UINT dpi_janela(HWND h);
int px(int valor, UINT dpi);  /* valor em pixels a 96 DPI convertido para o DPI */
/* Fonte de mensagens do sistema (NONCLIENTMETRICSW.lfMessageFont) no DPI pedido. */
HFONT fonte_sistema(UINT dpi);
/* Põe a fonte em todas as janelas filhas. */
void fonte_aplicar(HWND pai, HFONT fonte);

void mensagem(HWND dono, const wchar_t *texto, UINT icone);
void mensagem8(HWND dono, const char *texto_utf8, UINT icone);
int perguntar(HWND dono, const wchar_t *texto);   /* 1 = Sim */
/* Centraliza a janela h sobre 'sobre' (ou na área de trabalho do monitor do mouse, se 'sobre' for NULL). */
void centralizar(HWND h, HWND sobre);

/* ======================== arquivos.c ======================== */

/* Lista de arquivos copiados no PC (uma geração da área de transferência ou um "soltar"). Imutável depois de
 * montada; contada por referências porque várias sessões podem mandar a mesma lista ao mesmo tempo. */
typedef struct lista_pc {
    volatile LONG refs;
    uint32_t geracao;
    uint32_t n;                 /* itens (pastas antes do conteúdo) */
    uint64_t total;             /* soma dos tamanhos */
    transf_item *itens;         /* caminho relativo UTF-8 com '/' */
    wchar_t **completos;        /* caminho completo de cada item, já com \\?\ (para ler) */
    uint32_t topo_arquivos;     /* itens de primeiro nível: para o texto "3 arquivos copiados" */
    uint32_t topo_pastas;
} lista_pc;

/*
 * Monta a lista a partir de caminhos completos (CF_HDROP ou WM_DROPFILES): abre as pastas por dentro, pastas antes do
 * conteúdo, caminhos conferidos com caminho_relativo_valido (os que não passam ficam de fora e contam em *pulados),
 * nomes repetidos no primeiro nível ganham "nome (2)". Para ao passar de 10 000 itens ou 4 GiB (*demais = 1, devolve
 * NULL). Devolve NULL também se não sobrou nenhum item ou faltou memória.
 */
lista_pc *lista_montar(wchar_t *const *caminhos, uint32_t n, int *demais, uint32_t *pulados);
lista_pc *lista_pegar(lista_pc *l);    /* +1 referência (aceita NULL) */
void lista_soltar(lista_pc *l);        /* -1 referência; libera na última (aceita NULL) */
/* "3 arquivos copiados", "1 pasta copiada", "4 itens copiados" (sem o destino). */
void lista_resumo(wchar_t *s, size_t cap, uint32_t arquivos, uint32_t pastas);

/* Caminhos com prefixo \\?\ (ou \\?\UNC\) para passar de MAX_PATH. Devolve malloc ou NULL. */
wchar_t *caminho_longo(const wchar_t *caminho);

/* %TEMP%\BCFViewer (sem barra no fim). 0 ou -1. */
int pasta_base(wchar_t *s, size_t cap);
/* %TEMP%\BCFViewer\<sessão>-<id>. 0 ou -1. */
int pasta_transf(wchar_t *s, size_t cap, uint64_t sessao, uint32_t id);
/* Apaga a pasta e tudo dentro (aceita caminho normal; usa \\?\ por dentro). */
void apagar_pasta(const wchar_t *pasta);
/* Limpeza das pastas temporárias. 'exceto' (pode ser NULL) não é apagada. */
#define LIMPAR_ANTIGAS   0   /* mais de 24 horas (ao iniciar) */
#define LIMPAR_SESSAO    1   /* as de uma sessão (ao fechar a sessão) */
#define LIMPAR_PROCESSO  2   /* todas as deste processo (ao sair) */
void pastas_limpar(int modo, uint64_t sessao, const wchar_t *exceto);
/* Número de sessão único (também entre processos: pid * 10000 + contador). */
uint64_t sessao_numero_novo(void);

/* CF_HDROP (DROPFILES largo) com os itens de primeiro nível da pasta. NULL se vazia ou erro. */
HGLOBAL hdrop_da_pasta(const wchar_t *pasta);

/* Disco de quem recebe (transf_disco) e leitura de quem manda (transf_fonte). */
typedef struct disco_ctx {
    uint64_t sessao;
    wchar_t pasta[MAX_PATH + 64];   /* pasta temporária da transferência atual */
    HANDLE h;                       /* arquivo aberto ou INVALID_HANDLE_VALUE */
} disco_ctx;

typedef struct fonte_ctx {
    lista_pc *lista;
    HANDLE h;
} fonte_ctx;

void disco_preparar(transf_disco *d, disco_ctx *ctx, uint64_t sessao);
void fonte_preparar(transf_fonte *f, fonte_ctx *ctx);

/* ======================== sessao_rede.c ======================== */

/* Mensagem na fila de saída (o quadro todo: QUADRO_CABECALHO de folga + texto). */
typedef struct envio {
    struct envio *prox;
    size_t n;                       /* bytes de texto */
    uint8_t q[];                    /* QUADRO_CABECALHO + n */
} envio;

/* Eventos das linhas de rede para a linha principal. */
#define EV_CONECTOU       1   /* entrou: largura, altura, flags; texto = nome da máquina */
#define EV_AVISO          2   /* texto */
#define EV_AREA_TEXTO     3   /* texto (pode ser grande) */
#define EV_AREA_ARQUIVOS  4   /* id = geração, quantidade, total */
#define EV_COLAR_FIM      5   /* recebimento pedido ao colar acabou: id, codigo (1 = deu certo), texto */
#define EV_ENVIO_FIM      6   /* envio acabou: codigo = TRANSF_*, motivo, texto, arquivos/pastas de 1º nível */
#define EV_ENVIO_INICIO   7   /* começou a mandar arquivos pedidos pela máquina (colar lá) */
#define EV_FIM            8   /* as duas linhas terminaram: codigo, entrou, pedir_senha; texto = o que mostrar */
                              /* pedir_senha: 1 = a K lembrada não serve (sal novo), 2 = a senha foi trocada */

typedef struct evento_v {
    struct evento_v *prox;
    int tipo;
    int codigo;
    int entrou;
    int pedir_senha;
    int motivo;
    uint32_t id;
    uint32_t quantidade;
    uint64_t total;
    uint16_t largura, altura;
    uint32_t flags;
    uint32_t arquivos, pastas;
    wchar_t *texto;                 /* malloc ou NULL */
} evento_v;

#define EST_CONECTANDO    0
#define EST_CONECTADO     1
#define EST_DESCONECTADO  2

/* Estado do mouse mandado para a máquina. */
typedef struct mouse_estado {
    uint16_t x, y;
    uint8_t botoes;
} mouse_estado;

/* Andamento das transferências da sessão (cópia tirada pela linha principal). */
typedef struct andamento_v {
    int rec_ativo;
    uint64_t rec_feito, rec_total;
    int env_ativo;
    uint64_t env_feito, env_total;
} andamento_v;

/* Parte da janela da sessão (só a linha principal mexe). */
typedef struct janela_v {
    HWND janela, vista, barra, bt_reconectar, bt_fechar;
    HMENU menu;
    HFONT fonte;
    UINT dpi;
    int ajustar;                    /* 1 = ajustar à janela; 0 = tamanho real com barras de rolagem */
    int so_ver;                     /* escolhido no menu Ver */
    int sem_entrada;                /* a máquina não aceita mouse e teclado (BEM-VINDO sem o bit 0) */
    /* quadro desenhado (cópia do da linha leitora) */
    HDC dc;
    HBITMAP dib, dib_antigo;
    uint8_t *bits;
    int l, a;
    int rolar_x, rolar_y, ajustando;
    /* entrada */
    mouse_estado atual, enviado;
    int tem_enviado, timer_mouse, roda_resto, capturado;
    uint64_t ultimo_mouse;
    uint16_t teclas[256];           /* 0 = solta; senão 0x8000 | (estendida ? 0x4000 : 0) | scan */
    /* ritmo da tela */
    int pedir_inteira, pedido_atrasado;
    /* aviso no meio da janela (conexão caiu, reconectando) */
    int mostrar_aviso, mostrar_botoes;
    wchar_t aviso[300];
    /* transferências para a máquina */
    uint32_t soltar_id;             /* último id de transferência motivo 1 */
    andamento_v andam;              /* último andamento recebido */
    /* vezes seguidas que a janela da senha foi aberta sozinha (senha errada, senha trocada) desde que a pessoa
     * pediu (Conectar, Reconectar) ou entrou: no máximo 1 */
    int senha_auto;
} janela_v;


typedef struct sessao_v {
    struct sessao_v *prox;          /* lista da linha principal */
    uint32_t id;                    /* vai no WM_BCF_SESSAO */
    uint64_t numero;                /* número único (pastas temporárias) */
    uint32_t ip;
    uint16_t porta;
    wchar_t endereco[16];
    wchar_t nome[72];

    /* ---- só a linha principal ---- */
    int estado;                     /* EST_* */
    int fechando;                   /* a pessoa fechou: TCHAU mandado, esperando as linhas */
    uint64_t fechando_desde;
    int ocupada;                    /* > 0: a linha principal está num diálogo sobre esta sessão */
    HANDLE linha_leitora;
    janela_v ui;

    /* ---- pedido de conexão: escrito pela principal antes de criar a leitora, depois só da leitora ---- */
    char *senha8;                   /* NULL = usar a chave K lembrada para (endereço, sal) */
    size_t n_senha8;
    int lembrar;

    /* ---- das linhas de rede ---- */
    HANDLE linha_envio;
    HANDLE ev_envio;                /* acorda a linha de envio (automático) */
    rede_canal canal;
    bcf_io io;
    sessao s;
    CRITICAL_SECTION trava_quadro;  /* em volta de quadro_enviar */
    transf_receptor rec;            /* só a leitora */
    transf_disco disco;
    disco_ctx disco_ctx;

    /* ---- protegido por 'trava' (nunca segurada durante E/S de rede) ---- */
    CRITICAL_SECTION trava;
    SOCKET sock;                    /* para shutdown vindo de outra linha */
    int envio_aberto;               /* 1 = a fila de saída aceita mensagens */
    int parar_envio;
    int pedido_fechar;
    int erro_envio;
    envio *saida_ini, *saida_fim;
    evento_v *ev_ini, *ev_fim;
    int notificado;                 /* já há um WM_BCF_SESSAO a caminho */
    int tela_nova;                  /* TELAs aplicadas desde a última vez que a janela olhou */
    int colar_esperando;            /* a janela pediu PEDIR_ARQUIVOS(colar_id) e espera */
    uint32_t colar_id;
    int colar_cancelar;             /* a janela desistiu do colar colar_cancelar_id */
    uint32_t colar_cancelar_id;
    int rec_ativo;
    uint64_t rec_feito, rec_total;
    int env_ativo;
    uint64_t env_feito, env_total;

    /* ---- protegido por 'trava_tela' ---- */
    CRITICAL_SECTION trava_tela;
    uint8_t *tela;                  /* tela inteira da máquina, BGRX */
    uint16_t tela_l, tela_a;
    RECT tela_suja;                 /* área mudada desde a última cópia para a janela (vazia = nada) */

    /* ---- protegido por 'trava_transf' (nunca segurada durante E/S de rede) ---- */
    CRITICAL_SECTION trava_transf;
    transf_enviador env;
    transf_fonte fonte;
    fonte_ctx fonte_ctx;
    lista_pc *env_lista;
    int env_motivo;
} sessao_v;

sessao_v *sessao_nova(uint32_t ip, uint16_t porta, const wchar_t *nome);
/* Libera tudo (só depois de as linhas terminarem). */
void sessao_liberar(sessao_v *sv);
/* Começa (ou recomeça) a conexão: zera a parte de rede e cria a linha leitora. 'senha8' (malloc) passa a ser da
 * sessão (apagada com crypto_wipe assim que K for calculada); NULL = usar K lembrada. BCF_OK ou BCF_ERRO. */
int sessao_conectar(sessao_v *sv, char *senha8, size_t n_senha8, int lembrar);
/* Põe uma mensagem (texto com o tipo no primeiro byte) na fila de saída. BCF_OK ou BCF_ERRO (fila fechada). */
int sessao_mandar(sessao_v *sv, const uint8_t *texto, size_t n);
/* MOUSE: se a última da fila ainda não saiu e for só movimento com os mesmos botões, troca a posição dela. */
int sessao_mandar_mouse(sessao_v *sv, const msg_mouse *m);
/* A pessoa fechou: manda TCHAU (ou derruba a conexão que ainda está entrando). */
void sessao_fechar(sessao_v *sv);
/* Derruba a conexão (shutdown) para as linhas acabarem logo. */
void sessao_derrubar(sessao_v *sv);
/* Tira todos os eventos (a linha principal libera com evento_liberar), quantas TELAs chegaram e o andamento. */
evento_v *sessao_tirar_eventos(sessao_v *sv, int *tela_nova, andamento_v *andam);
void evento_liberar(evento_v *e);
/* Colar na área de transferência do PC: pede os arquivos da geração g / desiste. */
void sessao_pedir_colar(sessao_v *sv, uint32_t g);
void sessao_cancelar_colar(sessao_v *sv, uint32_t g);
/* Arquivos soltos na janela: começa a transferência motivo 1 (fica com uma referência da lista).
 * BCF_OK, BCF_ERRO (já há uma em andamento ou sessão fechada) ou o erro de transf_enviador_comecar. */
int sessao_soltar(sessao_v *sv, lista_pc *l, uint16_t x, uint16_t y);
/* A pessoa cancelou o envio. 1 se havia um. */
int sessao_cancelar_envio(sessao_v *sv);

/*
 * Chaves K lembradas (principal.c), procuradas SÓ pelo sal: máquinas clonadas da mesma imagem têm o mesmo senha.dat
 * (mesmo sal, mesma K), então a senha é pedida uma vez só para todas. Seguras para várias linhas.
 */
int k_procurar(const uint8_t sal[16], uint8_t k[32]);
void k_guardar(const uint8_t sal[16], const uint8_t k[32]);
void k_esquecer(const uint8_t sal[16]);
/* A máquina ip mandou este sal no DESAFIO (o sal é público: guardamos o último de cada endereço só para saber,
 * na próxima vez, se vale tentar entrar sem pedir a senha). Devolve o que se sabia antes: */
#define K_SAL_NOVO     0   /* ainda não se sabia o sal desta máquina */
#define K_SAL_IGUAL    1
#define K_SAL_TROCADO  2   /* a máquina mandou outro sal antes: a senha dela foi trocada */
int k_sal_visto(uint32_t ip, const uint8_t sal[16]);
/* 1 = vale tentar entrar sem pedir a senha: há K para o último sal que esta máquina mandou ou, se ainda não se sabe
 * o sal dela, há alguma K lembrada (se não servir, nada além do OLÁ foi mandado e a senha é pedida; o agente conta
 * essa conexão como uma tentativa errada). */
int k_tentar(uint32_t ip);

/* ======================== sessao_janela.c ======================== */

int janelas_registrar(void);
/* Trata as novidades da sessão de número id (WM_BCF_SESSAO). */
void sessao_processar(uint32_t id);
/* Fecha a janela da sessão (se houver) e encerra a conexão. */
void sessao_janela_fechar(sessao_v *sv);
/* Mostra um texto na barra de situação da janela da sessão (se houver). */
void sessao_janela_texto(sessao_v *sv, const wchar_t *texto);

/* ======================== principal.c ======================== */

extern HINSTANCE g_inst;
extern HWND g_janela;               /* janela principal */
extern sessao_v *g_sessoes;         /* lista das sessões (só a linha principal) */

sessao_v *sessao_achar(uint32_t id);
/* Libera a sessão se as linhas acabaram, a janela foi fechada e nenhum diálogo a usa. */
void sessao_talvez_liberar(sessao_v *sv);
/* Pede a senha. aviso pode ser NULL. 1 = Entrar (senha8 em malloc, apague com crypto_wipe), 0 = Cancelar. */
int pedir_senha(HWND dono, const wchar_t *maquina, const wchar_t *aviso, char **senha8, size_t *n, int *lembrar);
/* Situação na barra da janela principal. */
void principal_situacao(const wchar_t *texto);
/* Lê as mensagens pendentes (laços de espera dentro de WM_RENDERFORMAT). 0 se chegou WM_QUIT (já reposto). */
int processar_mensagens(void);
/* Começa o temporizador que derruba sessões que demoram a fechar. */
void fechamento_vigiar(void);

/* ======================== area.c ======================== */

extern HWND g_area;                 /* janela só de mensagens da área de transferência (vive o programa todo) */
extern HWND g_dlg_copiando;         /* janela "Copiando arquivos de <máquina>…" (ou NULL) */
extern int g_renderizando;          /* 1 = dentro de WM_RENDERFORMAT esperando arquivos */
extern int g_sair_depois_de_colar;  /* a janela principal pediu para fechar durante a espera do colar */

int area_iniciar(void);
void area_terminar(void);
/* A lista do PC da geração g, com +1 referência, ou NULL se a geração não é a atual. Segura para várias linhas. */
lista_pc *area_lista_da_geracao(uint32_t g);
/* Eventos da área vindos de uma sessão (linha principal). */
void area_texto_recebido(sessao_v *sv, const wchar_t *texto);
void area_arquivos_recebidos(sessao_v *sv, uint32_t geracao, uint32_t quantidade, uint64_t total);
void area_colar_andamento(sessao_v *sv, uint64_t feito, uint64_t total);
void area_colar_fim(sessao_v *sv, uint32_t id, int deu_certo, const wchar_t *texto);
/* Desiste da espera do colar (a pessoa fechou o programa). */
void area_cancelar_colar(void);
/* A sessão acabou: apaga as pastas temporárias dela (menos a do colar que ainda está na área) e tira da área de
 * transferência a oferta de arquivos dela que ninguém colou. */
void area_sessao_acabou(sessao_v *sv);
/* A sessão acabou de entrar: manda a ela o que já estava copiado no PC (texto ou arquivos). */
void area_sessao_conectou(sessao_v *sv);
/* 1 se um colar no PC está esperando os arquivos desta sessão. */
int area_colando_de(const sessao_v *sv);
/* Caminho da pasta do colar ainda em uso pela área de transferência (ou NULL). */
const wchar_t *area_pasta_em_uso(void);

#endif
