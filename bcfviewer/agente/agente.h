/*
 * agente.h - declarações compartilhadas pelas partes do BCFViewerAgente.exe (PROTOCOLO.md, "Agente: como roda").
 *
 * Linhas de execução:
 *   principal  janela só de mensagens (HWND_MESSAGE): área de transferência, pastas de destino (COM), fila vinda da
 *              rede (PostMessage WM_APP_FILA). Arquivos: principal.c, area.c.
 *   rede       select em TCP, UDP e no soquete de acordar: procura, aperto de mão, sessão, tela, mouse, teclado e
 *              transferências. Arquivos: rede.c, tela_win.c.
 * As duas conversam só pelas filas de fila.c (trava + soquete de acordar / PostMessage) e pelo estado do "colar".
 */
#ifndef BCF_AGENTE_H
#define BCF_AGENTE_H

#include "../comum/rede_win.h"  /* antes de <windows.h> */

#include <windows.h>

#include "../comum/bcf.h"
#include "../comum/mensagens.h"
#include "../comum/transf.h"

#define AGENTE_VERSAO       "1.0.0"
#define AGENTE_CLASSE       L"BCFViewerAgente"     /* classe da janela só de mensagens */
#define AGENTE_MUTEX        L"Local\\BCFViewerAgente"
#define CAMINHO_LONGO       32768                  /* caracteres de um caminho com \\?\ */

/* Mensagens próprias da janela. */
#define WM_APP_FILA    (WM_APP + 1)  /* há itens na fila da principal */
#define WM_APP_LIMPAR  (WM_APP + 2)  /* apagar as pastas do colar que saíram da área de transferência */
#define WM_APP_MUDOU   (WM_APP + 3)  /* tratar uma mudança da área de transferência que ficou para depois */

/* ======================== principal.c ======================== */

extern HWND g_janela;                 /* janela só de mensagens (dona da área de transferência) */
extern volatile LONG g_parar;         /* 1 = o agente está fechando */
extern wchar_t g_caminho_senha[];     /* <pasta do exe>\dados\senha.dat */
extern char g_nome_maquina[];         /* nome da máquina em UTF-8 */

/* ======================== registro.c ======================== */

/* Começa o registro em 'caminho' (dados\agente.log). saida != INVALID_HANDLE_VALUE: também escreve lá (--teste). */
void registro_iniciar(const wchar_t *caminho, HANDLE saida);
/* Uma linha no registro (UTF-8, com data e hora). Nunca passe senha nem chaves. */
void registro(const char *formato, ...) __attribute__((format(printf, 1, 2)));
/* Escreve texto UTF-8 na saída (console: WriteConsoleW; arquivo ou cano: os bytes). */
void saida_escrever(HANDLE saida, const char *utf8);

/* UTF-16 -> UTF-8 com zero no fim, cortado sem partir caractere. Devolve os bytes (sem o zero). */
size_t texto_utf8(const wchar_t *w, char *saida, size_t cap);
/* UTF-8 (n bytes) -> UTF-16 alocado com zero no fim (free depois), ou NULL. */
wchar_t *texto_utf16(const char *s, size_t n);

/* ======================== fila.c ======================== */

typedef struct lista_arquivos lista_arquivos;

enum {
    /* principal -> rede */
    R_ENVIAR = 1,        /* dados = quadro (folga + texto), n = tamanho do texto */
    R_LISTA,             /* lista copiada pela pessoa; dados/n = quadro AREA_ARQUIVOS */
    R_PEDIR,             /* a = geração a pedir (alguém colou) */
    R_DESISTIR_COLAR,    /* a = geração (passou o tempo do colar) */
    R_RESULTADO,         /* a = id, b = situação, texto (fim do soltar) */
    /* rede -> principal */
    P_COMECOU,           /* sessão nova (sessao) */
    P_ACABOU,            /* sessão terminou */
    P_TEXTO,             /* dados/n = texto UTF-8 recebido */
    P_ARQUIVOS,          /* a = geração, b = quantidade (AREA_ARQUIVOS recebido) */
    P_SOLTAR             /* a = id, x, y, pasta = pasta temporária com os itens soltos */
};

typedef struct item_fila {
    struct item_fila *prox;
    int tipo;
    uint32_t sessao;                /* número da sessão a que o item pertence */
    uint32_t a, b;
    uint16_t x, y;
    uint8_t *dados;                 /* malloc (liberado por item_liberar) */
    size_t n;
    lista_arquivos *lista;          /* liberada por item_liberar se ainda estiver aqui */
    wchar_t *pasta;                 /* malloc */
    char texto[BCF_TEXTO_MAX + 1];
} item_fila;

/* Travas, soquete de acordar (UDP em 127.0.0.1) e evento do colar. BCF_OK ou BCF_ERRO. */
int fila_iniciar(void);
item_fila *item_novo(int tipo, uint32_t sessao);
void item_liberar(item_fila *it);
/* Põe na fila da rede e acorda o select dela. */
void fila_para_rede(item_fila *it);
item_fila *fila_rede_tirar(void);
/* Põe na fila da principal e avisa a janela (PostMessage WM_APP_FILA). */
void fila_para_principal(item_fila *it);
item_fila *fila_principal_tirar(void);
/* Acordar o select da rede (também para fechar). */
void fila_acordar(void);
SOCKET fila_acorda_soquete(void);  /* INVALID_SOCKET se não houver: a rede então espera no máximo 50 ms */
void fila_acorda_drenar(void);

/* Estado do colar (a principal espera dentro de WM_RENDERFORMAT; a rede conclui). */
#define COLAR_NADA      0
#define COLAR_ESPERANDO 1
#define COLAR_PRONTO    2
#define COLAR_FALHOU    3
void colar_preparar(uint32_t geracao);
HANDLE colar_evento(void);
/* Estado atual; em COLAR_PRONTO entrega a pasta (free depois) e volta a COLAR_NADA. */
int colar_ver(wchar_t **pasta);
void colar_desistir(void);
/* Rede: 1 = a principal esperava esta geração e foi avisada (com ok, a pasta passa a ser dela); 0 = ninguém. */
int colar_concluir(uint32_t geracao, int ok, const wchar_t *pasta);

/* ======================== arquivos.c ======================== */

/* Lista de arquivos copiados pela pessoa (pastas abertas por dentro). */
struct lista_arquivos {
    uint32_t geracao;
    uint32_t n, cap;
    uint64_t total;
    transf_item *itens;             /* caminho relativo UTF-8 (malloc) */
    wchar_t **completos;            /* caminho completo com \\?\ (NULL nas pastas) */
};

/* Prepara %TEMP%\BCFViewer (guarda o caminho). */
void arquivos_iniciar(void);
/* Caminho normal -> com \\?\ (ou \\?\UNC\). 0 = certo. */
int caminho_prefixado(const wchar_t *normal, wchar_t *saida, size_t cap);
/* Caminho com \\?\ -> normal. */
void caminho_normal(const wchar_t *prefixado, wchar_t *saida, size_t cap);
/* Apaga uma pasta (ou arquivo) e tudo o que tem dentro. Aceita caminho normal ou com \\?\. */
void apagar_arvore(const wchar_t *caminho);
/* Ao iniciar: apaga as pastas de %TEMP%\BCFViewer com mais de 24 horas. */
void limpar_temporarias_velhas(void);
/* Fim da sessão: apaga %TEMP%\BCFViewer\<sessao>-* menos as pastas em 'manter' (caminhos normais). */
void limpar_temporarias_da_sessao(uint32_t sessao, wchar_t *const *manter, int n_manter);

/* Monta a lista a partir dos caminhos do CF_HDROP. *erro: BCF_OK, BCF_ERRO_LIMITE (mais de 10 000 itens ou 4 GiB)
 * ou BCF_ERRO_MEMORIA. Itens com nome que o protocolo recusa ficam de fora. */
lista_arquivos *lista_montar(wchar_t *const *topo, uint32_t n_topo, int *erro);
void lista_liberar(lista_arquivos *l);

/* Leitura dos arquivos de uma lista (transf_fonte do enviador). */
typedef struct fonte_disco {
    lista_arquivos *lista;
    HANDLE h;
} fonte_disco;
void fonte_preparar(transf_fonte *f, fonte_disco *ctx, lista_arquivos *lista);

/* Gravação de uma transferência recebida em %TEMP%\BCFViewer\<sessao>-<id>\ (transf_disco do receptor). */
typedef struct disco_temp {
    uint32_t sessao;
    HANDLE h;                       /* arquivo aberto */
    int ativa;                      /* 1 = a pasta é desta transferência e ainda é nossa */
    size_t n_pasta;                 /* caracteres de 'caminho' até o fim da pasta da transferência */
    wchar_t caminho[4096];          /* \\?\...\BCFViewer\<sessao>-<id>[\item] */
} disco_temp;
void disco_preparar(transf_disco *d, disco_temp *ctx, uint32_t sessao);
/* Pasta da transferência que terminou, em caminho normal (malloc), e ela deixa de ser do disco. */
wchar_t *disco_entregar(disco_temp *ctx);

/* Move os itens de primeiro nível de 'origem' para 'destino' (MoveFileExW; nome já existente: "nome (2).ext").
 * Devolve TRANSF_FEITO ou TRANSF_ERRO_GRAVAR; *movidos = quantos foram. */
int mover_itens(const wchar_t *origem, const wchar_t *destino, unsigned *movidos);

/* ======================== area.c (linha principal) ======================== */

LRESULT CALLBACK area_janela(HWND janela, UINT msg, WPARAM wp, LPARAM lp);
/* Fecha COM e solta a área de transferência no fim do programa. */
void area_terminar(void);

/* ======================== rede.c ======================== */

/* Função da linha de execução da rede. */
DWORD WINAPI rede_linha(void *parametro);

/* ======================== tela_win.c ======================== */

typedef struct captura {
    HDC mem;
    HBITMAP dib;
    HGDIOBJ antigo;
    uint8_t *bits;                  /* BGRX de cima para baixo (tela.h) */
    uint16_t largura, altura;
} captura;

/* Tamanho da tela principal em pixels de verdade, entre 1 e 8192. */
void tela_tamanho(uint16_t *largura, uint16_t *altura);
void captura_iniciar(captura *c);
/* Captura a tela (BitBlt de GetDC(NULL) para a DIB, sem CAPTUREBLT). BCF_OK ou erro (tela de bloqueio, UAC). */
int captura_fazer(captura *c);
void captura_liberar(captura *c);

typedef struct entrada {
    uint8_t botoes;                 /* botões apertados (MOUSE_*) */
    uint8_t teclas[256];            /* 0 = solta; 1 = apertada; 3 = apertada e estendida */
    uint16_t scan[256];
} entrada;

void entrada_iniciar(entrada *e);
void entrada_mouse(entrada *e, const msg_mouse *m);
void entrada_tecla(entrada *e, const msg_tecla *k);
/* Ctrl+Alt+Del: SendSAS(FALSE) de sas.dll, se existir. */
void entrada_sas(void);
/* Fim da sessão: solta os botões e as teclas que ficaram apertados. */
void entrada_soltar_tudo(entrada *e);

#endif
