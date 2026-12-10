/*
 * fila.c - comunicação entre a linha principal (janela) e a linha da rede.
 *
 * Duas filas protegidas por trava:
 *   principal -> rede      fila_para_rede; acorda o select da rede mandando 1 byte para um soquete UDP próprio em
 *                          127.0.0.1 (o select do Winsock só espera soquetes). As linhas do aperto de mão também
 *                          põem aqui a conexão que entrou (R_SESSAO).
 *   rede -> principal      fila_para_principal; avisa a janela com PostMessage(WM_APP_FILA).
 * E o estado do "colar" (WM_RENDERFORMAT): a principal espera um evento que a rede liga quando a transferência pedida
 * termina ou falha.
 */
#include "agente.h"

#include <stdlib.h>
#include <string.h>

#include "../comum/transf.h"

static CRITICAL_SECTION g_trava_rede, g_trava_principal, g_trava_colar;
static item_fila *g_rede_ini, *g_rede_fim, *g_princ_ini, *g_princ_fim;
static SOCKET g_acorda = INVALID_SOCKET;
static struct sockaddr_in g_acorda_end;

static HANDLE g_colar_evento;
static int g_colar_estado;
static uint32_t g_colar_geracao;
static wchar_t *g_colar_pasta;

int fila_iniciar(void)
{
    int tam = sizeof(g_acorda_end);
    u_long nao_bloqueia = 1;
    InitializeCriticalSection(&g_trava_rede);
    InitializeCriticalSection(&g_trava_principal);
    InitializeCriticalSection(&g_trava_colar);
    g_colar_evento = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_colar_evento)
        return BCF_ERRO;

    /* Soquete de acordar: UDP só em 127.0.0.1, porta escolhida pelo sistema. */
    g_acorda = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_acorda == INVALID_SOCKET)
        return BCF_OK;  /* sem ele, a rede olha as filas a cada 50 ms */
    memset(&g_acorda_end, 0, sizeof(g_acorda_end));
    g_acorda_end.sin_family = AF_INET;
    g_acorda_end.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_acorda_end.sin_port = 0;
    if (bind(g_acorda, (struct sockaddr *)&g_acorda_end, sizeof(g_acorda_end)) != 0
        || getsockname(g_acorda, (struct sockaddr *)&g_acorda_end, &tam) != 0
        || ioctlsocket(g_acorda, FIONBIO, &nao_bloqueia) != 0) {
        closesocket(g_acorda);
        g_acorda = INVALID_SOCKET;
    }
    return BCF_OK;
}

item_fila *item_novo(int tipo, uint32_t sessao)
{
    item_fila *it = calloc(1, sizeof(*it));
    if (it) {
        it->tipo = tipo;
        it->sessao = sessao;
    }
    return it;
}

void item_liberar(item_fila *it)
{
    if (!it)
        return;
    free(it->dados);
    free(it->pasta);
    lista_liberar(it->lista);
    conexao_liberar(it->conexao);
    free(it);
}

void fila_acordar(void)
{
    char b = 1;
    if (g_acorda != INVALID_SOCKET)
        sendto(g_acorda, &b, 1, 0, (struct sockaddr *)&g_acorda_end, sizeof(g_acorda_end));
}

SOCKET fila_acorda_soquete(void)
{
    return g_acorda;
}

void fila_acorda_drenar(void)
{
    char b[64];
    if (g_acorda == INVALID_SOCKET)
        return;
    /* Não bloqueante: lê até acabar (vários avisos viram uma volta só). */
    while (recv(g_acorda, b, sizeof(b), 0) > 0) {
    }
}

static void por(CRITICAL_SECTION *trava, item_fila **ini, item_fila **fim, item_fila *it)
{
    it->prox = NULL;
    EnterCriticalSection(trava);
    if (*fim)
        (*fim)->prox = it;
    else
        *ini = it;
    *fim = it;
    LeaveCriticalSection(trava);
}

static item_fila *tirar(CRITICAL_SECTION *trava, item_fila **ini, item_fila **fim)
{
    item_fila *it;
    EnterCriticalSection(trava);
    it = *ini;
    if (it) {
        *ini = it->prox;
        if (!*ini)
            *fim = NULL;
        it->prox = NULL;
    }
    LeaveCriticalSection(trava);
    return it;
}

void fila_para_rede(item_fila *it)
{
    if (!it)
        return;
    por(&g_trava_rede, &g_rede_ini, &g_rede_fim, it);
    fila_acordar();
}

item_fila *fila_rede_tirar(void)
{
    return tirar(&g_trava_rede, &g_rede_ini, &g_rede_fim);
}

void fila_para_principal(item_fila *it)
{
    if (!it)
        return;
    por(&g_trava_principal, &g_princ_ini, &g_princ_fim, it);
    PostMessageW(g_janela, WM_APP_FILA, 0, 0);
}

item_fila *fila_principal_tirar(void)
{
    return tirar(&g_trava_principal, &g_princ_ini, &g_princ_fim);
}

/* ======================== Colar ======================== */

void colar_preparar(uint32_t geracao)
{
    EnterCriticalSection(&g_trava_colar);
    g_colar_estado = COLAR_ESPERANDO;
    g_colar_geracao = geracao;
    free(g_colar_pasta);
    g_colar_pasta = NULL;
    ResetEvent(g_colar_evento);
    LeaveCriticalSection(&g_trava_colar);
}

HANDLE colar_evento(void)
{
    return g_colar_evento;
}

int colar_ver(wchar_t **pasta)
{
    int e;
    EnterCriticalSection(&g_trava_colar);
    e = g_colar_estado;
    if (e == COLAR_PRONTO || e == COLAR_FALHOU) {
        if (pasta && e == COLAR_PRONTO) {
            *pasta = g_colar_pasta;
            g_colar_pasta = NULL;
        }
        free(g_colar_pasta);
        g_colar_pasta = NULL;
        g_colar_estado = COLAR_NADA;
    }
    LeaveCriticalSection(&g_trava_colar);
    return e;
}

void colar_desistir(void)
{
    EnterCriticalSection(&g_trava_colar);
    if (g_colar_estado == COLAR_ESPERANDO)
        g_colar_estado = COLAR_NADA;
    LeaveCriticalSection(&g_trava_colar);
}

int colar_concluir(uint32_t geracao, int ok, const wchar_t *pasta)
{
    int aceito;
    EnterCriticalSection(&g_trava_colar);
    aceito = g_colar_estado == COLAR_ESPERANDO && g_colar_geracao == geracao;
    if (aceito) {
        g_colar_pasta = ok && pasta ? _wcsdup(pasta) : NULL;
        g_colar_estado = g_colar_pasta ? COLAR_PRONTO : COLAR_FALHOU;
        /* Com ok mas sem memória para a cópia, a principal não vai usar a pasta: quem chamou apaga. */
        if (ok && !g_colar_pasta)
            aceito = 0;
        SetEvent(g_colar_evento);
    }
    LeaveCriticalSection(&g_trava_colar);
    return aceito;
}
