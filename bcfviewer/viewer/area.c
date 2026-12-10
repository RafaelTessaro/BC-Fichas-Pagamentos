/*
 * area.c - área de transferência do PC compartilhada com cada sessão aberta (seção 6 do PROTOCOLO.md).
 *
 * Uma janela só de mensagens da linha principal (vive o programa todo) faz três papéis:
 *   - vigia a área de transferência (AddClipboardFormatListener). Quando ela muda por ação da pessoa (o dono não é
 *     esta janela: GetClipboardOwner) e há sessões abertas: com arquivos (CF_HDROP), monta a lista (pastas abertas
 *     por dentro, limites) e manda AREA_ARQUIVOS; com texto (CF_UNICODETEXT, até 1 MiB), manda AREA_TEXTO;
 *   - é a dona da área quando o BCF Viewer escreve nela: texto vindo da máquina, ou o CF_HDROP SOB DEMANDA dos
 *     arquivos copiados na máquina (SetClipboardData(CF_HDROP, NULL) + "Preferred DropEffect" = COPY). Quando alguém
 *     cola, chega WM_RENDERFORMAT: manda PEDIR_ARQUIVOS pela sessão que ofereceu, espera processando as mensagens
 *     (MsgWaitForMultipleObjects) e mostrando "Copiando arquivos de <máquina>…" com Cancelar, até 10 minutos, e
 *     entrega o CF_HDROP com os itens de primeiro nível da pasta temporária %TEMP%\BCFViewer\<sessão>-<id>\;
 *   - recebe os avisos das linhas de rede (WM_BCF_SESSAO) e passa para sessao_processar.
 * O que vem de uma máquina (texto ou arquivos) fica só no PC: não é repassado às outras sessões abertas, nem pelas
 * de outra instância do BCF Viewer aberta no mesmo PC (o dono da área é uma janela desta classe). Quando uma sessão
 * entra, recebe o que já estava copiado no PC, como se tivesse acabado de ser copiado.
 */
#include "viewer.h"

#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef DROPEFFECT_COPY
#define DROPEFFECT_COPY 1
#endif

#define CLASSE_AREA       L"BCFViewerArea"
#define TIMER_AREA        1
#define TIMER_DESCARTE    2
#define DESCARTE_MS       (2u * 60u * 1000u)    /* pasta de um colar antigo: apaga 2 minutos depois */
#define DESCARTE_MAX      16
#define COLAR_LIMITE_MS   (10u * 60u * 1000u)   /* 10 minutos */

HWND g_area = NULL;
HWND g_dlg_copiando = NULL;
int g_renderizando = 0;
int g_sair_depois_de_colar = 0;

static UINT g_cf_efeito = 0;     /* "Preferred DropEffect" */
static UINT g_cf_excluir = 0;    /* "ExcludeClipboardContentFromMonitorProcessing" (histórico da área no Win10) */

/* Lista da última geração copiada no PC (lida também pelas linhas leitoras ao responder PEDIR_ARQUIVOS). */
static CRITICAL_SECTION g_trava_lista;
static lista_pc *g_lista = NULL;
/* Ids do viewer com o bit 31 ligado (os do agente, desligado; PROTOCOLO.md, seção 6): o TRANSF_CANCELAR só traz o
 * id e vai para o receptor e para o enviador, e assim um cancelamento num sentido não desfaz a transferência do
 * outro. Gerações do PC: 0x80000001 a 0xBFFFFFFF; ids de "soltar": 0xC0000001 a 0xFFFFFFFF (sessao_rede.c). */
static uint32_t g_geracao = 0x80000000u;

/* Arquivos copiados numa máquina e oferecidos na área de transferência do PC. */
static struct {
    int ativa;
    uint32_t sessao_id;
    uint32_t geracao;
    wchar_t maquina[72];
    int entregue;                   /* o CF_HDROP já foi entregue (a pasta está em uso pela área) */
    wchar_t pasta[MAX_PATH + 64];
} g_oferta;

/* Espera dentro de WM_RENDERFORMAT. */
static struct {
    uint32_t sessao_id;
    uint32_t id;
    int terminou, deu_certo, cancelar;
    uint64_t feito, total;
    wchar_t erro[160];
} g_render;

/* O que veio da máquina e não pôde ser escrito na hora (área ocupada por outro programa ou esperando um colar):
 * só o mais novo importa. */
#define PEND_NADA    0
#define PEND_TEXTO   1
#define PEND_OFERTA  2
static int g_pend = PEND_NADA;
static uint32_t g_pend_sessao, g_pend_geracao;
static wchar_t *g_pend_texto = NULL;
static int g_pend_ler = 0;          /* a área do PC mudou e não deu para ler */
static DWORD g_seq_lida = 0;        /* GetClipboardSequenceNumber do último conteúdo lido e mandado às sessões */

/* Pastas de colares que já saíram da área de transferência: o Explorador pode ainda estar copiando delas. */
static struct {
    wchar_t pasta[MAX_PATH + 64];
    uint64_t desde;
} g_descarte[DESCARTE_MAX];
static int g_n_descarte = 0;

static void area_mudou(void);

static void descartar_vencidas(int todas)
{
    uint64_t agora = GetTickCount64();
    int j = 0;
    for (int i = 0; i < g_n_descarte; i++) {
        if (todas || agora - g_descarte[i].desde >= DESCARTE_MS)
            apagar_pasta(g_descarte[i].pasta);
        else
            g_descarte[j++] = g_descarte[i];
    }
    g_n_descarte = j;
    if (g_n_descarte == 0 && g_area)
        KillTimer(g_area, TIMER_DESCARTE);
}

static void descartar_depois(const wchar_t *pasta)
{
    if (g_n_descarte == DESCARTE_MAX) {
        apagar_pasta(g_descarte[0].pasta);   /* cheia: a mais antiga vai agora */
        memmove(&g_descarte[0], &g_descarte[1], sizeof(g_descarte[0]) * (DESCARTE_MAX - 1));
        g_n_descarte--;
    }
    wcsncpy(g_descarte[g_n_descarte].pasta, pasta, MAX_PATH + 63);
    g_descarte[g_n_descarte].pasta[MAX_PATH + 63] = 0;
    g_descarte[g_n_descarte].desde = GetTickCount64();
    g_n_descarte++;
    SetTimer(g_area, TIMER_DESCARTE, 30000, NULL);
}

/* ======================== Utilidades ======================== */

static int abrir_area(void)
{
    for (int i = 0; i < 5; i++) {
        if (OpenClipboard(g_area))
            return 1;
        Sleep(10);   /* outro programa está com ela aberta: tenta de novo logo */
    }
    return 0;
}

static void tentar_depois(void)
{
    SetTimer(g_area, TIMER_AREA, 300, NULL);
}

/* 1 se quem escreveu por último na área de transferência foi um BCF Viewer: este (eco do que veio de uma máquina)
 * ou outra instância aberta no mesmo PC (ler a oferta sob demanda dela dispararia a cópia sem ninguém colar). */
static int dono_bcf(void)
{
    HWND d = GetClipboardOwner();
    wchar_t classe[32];
    if (!d)
        return 0;
    if (d == g_area)
        return 1;
    return GetClassNameW(d, classe, 32) > 0 && wcscmp(classe, CLASSE_AREA) == 0;
}

static int ha_sessao_conectada(void)
{
    for (sessao_v *sv = g_sessoes; sv; sv = sv->prox)
        if (sv->estado == EST_CONECTADO && !sv->fechando)
            return 1;
    return 0;
}

static void texto_para_sessoes(const wchar_t *texto)
{
    for (sessao_v *sv = g_sessoes; sv; sv = sv->prox)
        if (sv->estado == EST_CONECTADO && !sv->fechando)
            sessao_janela_texto(sv, texto);
}

/* Manda AREA_TEXTO (UTF-8) para as sessões abertas (so == NULL) ou só para 'so'. */
static void mandar_texto(const char *t8, size_t n, sessao_v *so)
{
    uint8_t *m;
    size_t tam;
    if (n > AREA_TEXTO_MAX)
        return;   /* texto maior que 1 MiB não é mandado */
    m = malloc(MSG_AREA_TEXTO_CABECALHO + n);
    if (!m)
        return;
    tam = msg_area_texto_montar(m, t8, n);
    for (sessao_v *sv = g_sessoes; tam && sv; sv = sv->prox)
        if ((!so || sv == so) && sv->estado == EST_CONECTADO && !sv->fechando)
            sessao_mandar(sv, m, tam);
    free(m);
}

/* ======================== Do PC para as máquinas ======================== */

static void mandar_arquivos(wchar_t **caminhos, uint32_t n)
{
    int demais = 0, r;
    uint32_t pulados = 0, g;
    lista_pc *l, *velha;
    uint8_t *q = NULL;
    size_t nq = 0;
    HCURSOR antes = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    l = lista_montar(caminhos, n, &demais, &pulados);
    SetCursor(antes);

    EnterCriticalSection(&g_trava_lista);
    if (++g_geracao < 0x80000001u || g_geracao >= 0xC0000000u)
        g_geracao = 0x80000001u;
    g = g_geracao;
    if (l)
        l->geracao = g;
    velha = g_lista;
    g_lista = l;   /* a lista anterior deixa de valer: PEDIR_ARQUIVOS dela recebe TRANSF_CANCELAR */
    LeaveCriticalSection(&g_trava_lista);
    lista_soltar(velha);

    /* Sem lista (demais, nada válido): manda quantidade 0 = "não há mais arquivos", para a máquina esquecer a
     * oferta anterior. */
    r = l ? msg_area_arquivos_montar(g, l->itens, l->n, &q, &nq) : msg_area_arquivos_montar(g, NULL, 0, &q, &nq);
    if (r == BCF_OK) {
        for (sessao_v *sv = g_sessoes; sv; sv = sv->prox)
            if (sv->estado == EST_CONECTADO && !sv->fechando)
                sessao_mandar(sv, q + QUADRO_CABECALHO, nq);
        free(q);
    }
    if (!l) {
        wchar_t t[200];
        if (demais)
            utf8_copiar(t, 200, BCF_TEXTO_ARQUIVOS_DEMAIS);
        else
            wcscpy(t, L"Os arquivos copiados não podem ir para a máquina (nome longo demais ou não permitido).");
        texto_para_sessoes(t);
    } else if (pulados) {
        wchar_t t[200];
        formatar(t, 200, L"Arquivos copiados no PC: cole na máquina (Ctrl+V). %u ficaram de fora (nome não permitido).",
                 pulados);
        texto_para_sessoes(t);
    } else {
        texto_para_sessoes(L"Arquivos copiados no PC: cole na máquina (Ctrl+V) para copiá-los para lá.");
    }
}

/* Manda a lista atual (a mesma geração que as outras sessões já receberam) só para a sessão sv. */
static void lista_para_sessao(sessao_v *sv)
{
    lista_pc *l;
    uint8_t *q = NULL;
    size_t nq = 0;
    EnterCriticalSection(&g_trava_lista);
    l = lista_pegar(g_lista);
    LeaveCriticalSection(&g_trava_lista);
    if (!l)
        return;   /* os arquivos copiados não puderam ir (demais, nomes): já foi avisado quando foram copiados */
    if (msg_area_arquivos_montar(l->geracao, l->itens, l->n, &q, &nq) == BCF_OK) {
        sessao_mandar(sv, q + QUADRO_CABECALHO, nq);
        free(q);
        sessao_janela_texto(sv, L"Arquivos copiados no PC: cole na máquina (Ctrl+V) para copiá-los para lá.");
    }
    lista_soltar(l);
}

/* Lê a área de transferência (já aberta) e manda o que houver para todas as sessões abertas (so == NULL) ou só para
 * 'so', que acabou de entrar (o conteúdo é o mesmo que as outras já receberam). Fecha a área. */
static void ler_e_mandar(sessao_v *so)
{
    g_seq_lida = GetClipboardSequenceNumber();
    if (IsClipboardFormatAvailable(CF_HDROP) && so) {
        CloseClipboard();
        lista_para_sessao(so);
        return;
    }
    if (IsClipboardFormatAvailable(CF_HDROP)) {
        HDROP h = (HDROP)GetClipboardData(CF_HDROP);
        UINT n = h ? DragQueryFileW(h, 0xFFFFFFFF, NULL, 0) : 0, lidos = 0;
        wchar_t **caminhos = n ? calloc(n, sizeof(*caminhos)) : NULL;
        for (UINT i = 0; caminhos && i < n; i++) {
            UINT len = DragQueryFileW(h, i, NULL, 0);
            caminhos[lidos] = malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (caminhos[lidos] && DragQueryFileW(h, i, caminhos[lidos], len + 1))
                lidos++;
            else
                free(caminhos[lidos]);
        }
        CloseClipboard();   /* o CF_HDROP da área é dela: nada de DragFinish */
        if (lidos)
            mandar_arquivos(caminhos, lidos);
        for (UINT i = 0; i < lidos; i++)
            free(caminhos[i]);
        free(caminhos);
        return;
    }
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HGLOBAL g = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *p = g ? GlobalLock(g) : NULL;
        char *t8 = NULL;
        size_t n8 = 0;
        if (p) {
            size_t max = GlobalSize(g) / sizeof(wchar_t);
            t8 = utf16_para_utf8(p, wcsnlen(p, max), &n8);
            GlobalUnlock(g);
        }
        CloseClipboard();
        if (t8) {
            mandar_texto(t8, n8, so);
            free(t8);
        }
        return;
    }
    CloseClipboard();   /* outro formato (imagem etc.): não é compartilhado */
}

static void area_mudou(void)
{
    if (dono_bcf())
        return;   /* veio de uma máquina (eco nosso ou outra instância): fica só no PC */
    if (!ha_sessao_conectada())
        return;
    if (g_renderizando || !abrir_area()) {
        g_pend_ler = 1;
        tentar_depois();
        return;
    }
    g_pend_ler = 0;
    ler_e_mandar(NULL);
}

void area_sessao_conectou(sessao_v *sv)
{
    if (dono_bcf())
        return;   /* o que está na área veio de uma máquina: fica só no PC */
    if (g_renderizando || GetClipboardSequenceNumber() != g_seq_lida) {
        area_mudou();   /* conteúdo que nenhuma sessão recebeu ainda: vai para todas, como uma mudança */
        return;
    }
    if (!abrir_area()) {
        g_pend_ler = 1;   /* daqui a pouco vai para todas (o mesmo conteúdo de novo, sem mal) */
        tentar_depois();
        return;
    }
    ler_e_mandar(sv);
}

lista_pc *area_lista_da_geracao(uint32_t g)
{
    lista_pc *l = NULL;
    EnterCriticalSection(&g_trava_lista);
    if (g_lista && g_lista->geracao == g)
        l = lista_pegar(g_lista);
    LeaveCriticalSection(&g_trava_lista);
    return l;
}

/* ======================== Das máquinas para o PC ======================== */

static int escrever_texto(const wchar_t *texto)
{
    size_t n = wcslen(texto);
    HGLOBAL g;
    if (!abrir_area())
        return 0;
    EmptyClipboard();   /* se éramos donos de uma oferta, WM_DESTROYCLIPBOARD apaga a pasta dela */
    g = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(wchar_t));
    if (g) {
        wchar_t *p = GlobalLock(g);
        if (p) {
            memcpy(p, texto, (n + 1) * sizeof(wchar_t));
            GlobalUnlock(g);
            if (!SetClipboardData(CF_UNICODETEXT, g))
                GlobalFree(g);
        } else {
            GlobalFree(g);
        }
    }
    CloseClipboard();
    return 1;
}

static void por_dword(UINT formato, DWORD valor)
{
    HGLOBAL g;
    DWORD *p;
    if (!formato)
        return;
    g = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (!g)
        return;
    p = GlobalLock(g);
    if (!p) {
        GlobalFree(g);
        return;
    }
    *p = valor;
    GlobalUnlock(g);
    if (!SetClipboardData(formato, g))
        GlobalFree(g);
}

static int escrever_oferta(sessao_v *sv, uint32_t geracao)
{
    if (!abrir_area())
        return 0;
    EmptyClipboard();
    SetClipboardData(CF_HDROP, NULL);           /* sob demanda: só vem quando alguém colar (WM_RENDERFORMAT) */
    por_dword(g_cf_efeito, DROPEFFECT_COPY);    /* colar copia (não move) */
    por_dword(g_cf_excluir, 0);                 /* histórico da área do Windows não deve pedir os arquivos */
    CloseClipboard();
    memset(&g_oferta, 0, sizeof(g_oferta));
    g_oferta.ativa = 1;
    g_oferta.sessao_id = sv->id;
    g_oferta.geracao = geracao;
    wcsncpy(g_oferta.maquina, sv->nome, sizeof(g_oferta.maquina) / sizeof(g_oferta.maquina[0]) - 1);
    return 1;
}

static void pendente_limpar(void)
{
    free(g_pend_texto);
    g_pend_texto = NULL;
    g_pend = PEND_NADA;
}

void area_texto_recebido(sessao_v *sv, const wchar_t *texto)
{
    if (!texto)
        return;
    if (g_renderizando || !escrever_texto(texto)) {
        size_t n = wcslen(texto);
        pendente_limpar();
        g_pend_texto = malloc((n + 1) * sizeof(wchar_t));
        if (!g_pend_texto)
            return;
        memcpy(g_pend_texto, texto, (n + 1) * sizeof(wchar_t));
        g_pend = PEND_TEXTO;
        g_pend_sessao = sv->id;
        tentar_depois();
        return;
    }
    if (g_pend == PEND_TEXTO || g_pend == PEND_OFERTA)
        pendente_limpar();   /* o mais novo venceu */
    /* Fica só no PC: o texto de uma máquina não vai para as outras máquinas abertas. */
}

void area_arquivos_recebidos(sessao_v *sv, uint32_t geracao, uint32_t quantidade, uint64_t total)
{
    (void)total;
    if (quantidade == 0) {
        /* "Não há mais arquivos": se a oferta desta máquina ainda está na área (sem ter sido colada), tira. */
        if (g_pend == PEND_OFERTA && g_pend_sessao == sv->id)
            pendente_limpar();
        if (g_oferta.ativa && !g_oferta.entregue && g_oferta.sessao_id == sv->id && !g_renderizando
            && GetClipboardOwner() == g_area && abrir_area()) {
            EmptyClipboard();
            CloseClipboard();
        }
        return;
    }
    if (g_renderizando || !escrever_oferta(sv, geracao)) {
        pendente_limpar();
        g_pend = PEND_OFERTA;
        g_pend_sessao = sv->id;
        g_pend_geracao = geracao;
        tentar_depois();
        return;
    }
    if (g_pend != PEND_NADA)
        pendente_limpar();
    sessao_janela_texto(sv, L"Arquivos copiados na máquina: cole numa pasta do PC (Ctrl+V) para trazê-los.");
}

/* Alguém (outro programa ou nós mesmos) esvaziou a área: a oferta acabou e a pasta do colar pode ser apagada
 * (daqui a pouco: o Explorador pode ainda estar copiando dela). */
static void area_perdeu(void)
{
    if (g_oferta.entregue && g_oferta.pasta[0])
        descartar_depois(g_oferta.pasta);
    memset(&g_oferta, 0, sizeof(g_oferta));
}

static void pendencias(void)
{
    KillTimer(g_area, TIMER_AREA);
    if (g_renderizando)
        return;
    if (g_pend == PEND_TEXTO && g_pend_texto) {
        if (escrever_texto(g_pend_texto)) {
            pendente_limpar();
        } else {
            tentar_depois();
        }
    } else if (g_pend == PEND_OFERTA) {
        sessao_v *sv = sessao_achar(g_pend_sessao);
        if (!sv || sv->estado != EST_CONECTADO)
            pendente_limpar();
        else if (escrever_oferta(sv, g_pend_geracao))
            pendente_limpar();
        else
            tentar_depois();
    }
    if (g_pend_ler) {
        g_pend_ler = 0;
        area_mudou();
    }
}

/* ======================== Colar: WM_RENDERFORMAT ======================== */

static void copiando_atualizar(void)
{
    wchar_t f[32], t[32], d[100];
    if (!g_dlg_copiando)
        return;
    if (g_render.total > 0) {
        SendDlgItemMessageW(g_dlg_copiando, IDC_COPIANDO_BARRA, PBM_SETPOS,
                            (WPARAM)(g_render.feito * 1000u / g_render.total), 0);
        formatar_bytes(f, 32, g_render.feito);
        formatar_bytes(t, 32, g_render.total);
        formatar(d, 100, L"%ls de %ls", f, t);
        SetDlgItemTextW(g_dlg_copiando, IDC_COPIANDO_DETALHE, d);
    }
}

static INT_PTR CALLBACK copiando_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG:
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL) {
            g_render.cancelar = 1;
            EnableWindow(GetDlgItem(h, IDCANCEL), FALSE);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        g_render.cancelar = 1;
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

static void copiando_abrir(const wchar_t *maquina)
{
    wchar_t t[160];
    g_dlg_copiando = CreateDialogParamW(g_inst, MAKEINTRESOURCEW(IDD_COPIANDO), NULL, copiando_proc, 0);
    if (!g_dlg_copiando)
        return;
    formatar(t, 160, L"Copiando arquivos de %ls…", maquina);
    SetWindowTextW(g_dlg_copiando, t);
    SetDlgItemTextW(g_dlg_copiando, IDC_COPIANDO_TEXTO, t);
    SetDlgItemTextW(g_dlg_copiando, IDC_COPIANDO_DETALHE, L"Esperando a máquina…");
    SendDlgItemMessageW(g_dlg_copiando, IDC_COPIANDO_BARRA, PBM_SETRANGE32, 0, 1000);
    centralizar(g_dlg_copiando, NULL);
    /* Sem roubar o foco de quem está colando (ele espera por nós); a janela fica por cima (WS_EX_TOPMOST). */
    ShowWindow(g_dlg_copiando, SW_SHOWNOACTIVATE);
    UpdateWindow(g_dlg_copiando);
}

static void copiando_fechar(void)
{
    if (g_dlg_copiando)
        DestroyWindow(g_dlg_copiando);
    g_dlg_copiando = NULL;
}

static void renderizar(UINT formato)
{
    sessao_v *sv;
    uint64_t inicio, numero;
    uint32_t sid, g;
    wchar_t pasta[MAX_PATH + 64], t[300];
    int tempo_esgotado = 0;

    if (formato != CF_HDROP || !g_oferta.ativa || g_oferta.entregue || g_renderizando)
        return;
    sv = sessao_achar(g_oferta.sessao_id);
    if (!sv || sv->estado != EST_CONECTADO || sv->fechando)
        return;   /* a máquina que ofereceu já desconectou: o colar falha sem travar */
    sid = sv->id;
    numero = sv->numero;
    g = g_oferta.geracao;
    memset(&g_render, 0, sizeof(g_render));
    g_render.sessao_id = sid;
    g_render.id = g;
    g_renderizando = 1;
    sessao_pedir_colar(sv, g);
    copiando_abrir(g_oferta.maquina);

    inicio = GetTickCount64();
    while (!g_render.terminou && !g_render.cancelar) {
        if (GetTickCount64() - inicio > COLAR_LIMITE_MS) {
            tempo_esgotado = 1;
            break;
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 250, QS_ALLINPUT);
        if (!processar_mensagens())
            break;   /* WM_QUIT (reposto): desiste */
        sv = sessao_achar(sid);
        if (!sv || sv->estado != EST_CONECTADO)
            break;   /* a sessão caiu ou foi fechada */
        copiando_atualizar();
    }
    sv = sessao_achar(sid);
    if (!g_render.terminou && sv)
        sessao_cancelar_colar(sv, g);   /* a linha leitora manda TRANSF_CANCELAR e apaga o que gravou */
    copiando_fechar();

    if (g_render.terminou && g_render.deu_certo && pasta_transf(pasta, MAX_PATH + 64, numero, g) == 0) {
        HGLOBAL hd = hdrop_da_pasta(pasta);
        /* Dentro de WM_RENDERFORMAT a área já está aberta por quem cola: só SetClipboardData. */
        if (hd && SetClipboardData(CF_HDROP, hd)) {
            g_oferta.entregue = 1;
            wcsncpy(g_oferta.pasta, pasta, sizeof(g_oferta.pasta) / sizeof(g_oferta.pasta[0]) - 1);
        } else {
            if (hd)
                GlobalFree(hd);
            apagar_pasta(pasta);
        }
    } else if (sv) {
        if (g_render.terminou && !g_render.deu_certo) {
            formatar(t, 300, L"Não foi possível trazer os arquivos da máquina: %ls",
                     g_render.erro[0] ? g_render.erro : L"erro na cópia");
            sessao_janela_texto(sv, t);
            MessageBeep(MB_ICONWARNING);
        } else if (tempo_esgotado) {
            sessao_janela_texto(sv, L"A cópia dos arquivos da máquina passou de 10 minutos e foi cancelada.");
        } else {
            sessao_janela_texto(sv, L"Cópia dos arquivos da máquina cancelada.");
        }
    }
    g_renderizando = 0;
    PostMessageW(g_area, WM_BCF_AREA, 0, 0);   /* o que chegou enquanto esperávamos */
    if (g_sair_depois_de_colar && g_janela)
        PostMessageW(g_janela, WM_CLOSE, 0, 0);
}

void area_colar_andamento(sessao_v *sv, uint64_t feito, uint64_t total)
{
    if (!g_renderizando || sv->id != g_render.sessao_id)
        return;
    g_render.feito = feito;
    g_render.total = total;
    copiando_atualizar();
}

void area_colar_fim(sessao_v *sv, uint32_t id, int deu_certo, const wchar_t *texto)
{
    if (g_renderizando && sv->id == g_render.sessao_id && id == g_render.id) {
        g_render.terminou = 1;
        g_render.deu_certo = deu_certo;
        if (texto)
            wcsncpy(g_render.erro, texto, sizeof(g_render.erro) / sizeof(g_render.erro[0]) - 1);
        return;
    }
    if (deu_certo) {
        /* Chegou depois de desistirmos: ninguém vai usar. */
        wchar_t pasta[MAX_PATH + 64];
        if (pasta_transf(pasta, MAX_PATH + 64, sv->numero, id) == 0)
            apagar_pasta(pasta);
    }
}

void area_cancelar_colar(void)
{
    if (g_renderizando)
        g_render.cancelar = 1;
}

const wchar_t *area_pasta_em_uso(void)
{
    if (g_oferta.entregue && g_oferta.pasta[0] && GetClipboardOwner() == g_area)
        return g_oferta.pasta;
    return NULL;
}

void area_sessao_acabou(sessao_v *sv)
{
    if (g_renderizando && g_render.sessao_id == sv->id)
        return;   /* o fim do colar cuida da pasta dele; o resto sai ao fechar o programa */
    if (g_pend == PEND_OFERTA && g_pend_sessao == sv->id)
        pendente_limpar();
    /* Oferta desta máquina que ninguém colou: sem a sessão, colar não traria nada. Sai da área de transferência
     * (WM_DESTROYCLIPBOARD -> area_perdeu esquece a oferta). */
    if (g_oferta.ativa && !g_oferta.entregue && g_oferta.sessao_id == sv->id && !g_renderizando
        && GetClipboardOwner() == g_area && abrir_area()) {
        EmptyClipboard();
        CloseClipboard();
    }
    pastas_limpar(LIMPAR_SESSAO, sv->numero, area_pasta_em_uso());
}

int area_colando_de(const sessao_v *sv)
{
    return g_renderizando && g_render.sessao_id == sv->id;
}

/* ======================== Janela ======================== */

static LRESULT CALLBACK area_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLIPBOARDUPDATE:
        area_mudou();
        return 0;
    case WM_RENDERFORMAT:
        renderizar((UINT)wp);
        return 0;
    case WM_RENDERALLFORMATS:
        /* O programa está fechando: arquivos ainda não colados não podem mais ser trazidos (a sessão acabou). O
         * Windows tira da área os formatos não entregues. */
        return 0;
    case WM_DESTROYCLIPBOARD:
        area_perdeu();
        return 0;
    case WM_BCF_SESSAO:
        sessao_processar((uint32_t)wp);
        return 0;
    case WM_BCF_AREA:
        pendencias();
        return 0;
    case WM_TIMER:
        if (wp == TIMER_AREA)
            pendencias();
        else if (wp == TIMER_DESCARTE)
            descartar_vencidas(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int area_iniciar(void)
{
    WNDCLASSEXW c;
    InitializeCriticalSection(&g_trava_lista);
    g_cf_efeito = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    g_cf_excluir = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    memset(&c, 0, sizeof(c));
    c.cbSize = sizeof(c);
    c.lpfnWndProc = area_proc;
    c.hInstance = g_inst;
    c.lpszClassName = CLASSE_AREA;
    if (!RegisterClassExW(&c))
        return -1;
    g_area = CreateWindowExW(0, CLASSE_AREA, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_inst, NULL);
    if (!g_area)
        return -1;
    AddClipboardFormatListener(g_area);
    return 0;
}

void area_terminar(void)
{
    lista_pc *l;
    if (g_area) {
        RemoveClipboardFormatListener(g_area);
        DestroyWindow(g_area);   /* oferta não colada: WM_RENDERALLFORMATS, que ignoramos */
        g_area = NULL;
    }
    EnterCriticalSection(&g_trava_lista);
    l = g_lista;
    g_lista = NULL;
    LeaveCriticalSection(&g_trava_lista);
    lista_soltar(l);
    pendente_limpar();
    descartar_vencidas(1);
}
