/*
 * principal.c - BCFViewer.exe: começo e fim do programa, janela principal "BCF Viewer", procura na rede,
 * diálogo da senha e chaves K lembradas.
 *
 * Janela principal: lista das máquinas achadas (Nome | Endereço | Situação: Livre/Em uso), botão "Procurar máquinas"
 * (a procura também roda ao abrir, numa linha de execução que devolve o resultado com PostMessage), campo para
 * digitar o endereço e botão "Conectar" (também Enter e duplo clique na lista). Escolher uma linha da lista põe o
 * endereço dela no campo; "Conectar" usa sempre o campo.
 *
 * Senha: nunca vai para disco, log ou rede. A senha digitada vira UTF-8 só para calcular K (na linha leitora) e é
 * apagada com crypto_wipe logo depois. Se a pessoa marcar "Lembrar a senha enquanto o BCF Viewer estiver aberto",
 * guardamos K (não a senha) em memória, procurada só pelo sal (máquinas clonadas: a senha é pedida uma vez só);
 * tudo é apagado ao sair.
 */
#include "viewer.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../comum/aleatorio.h"
#include "../comum/enderecos.h"
#include "../comum/procura.h"
#include "../terceiros/monocypher/monocypher.h"

#define CLASSE_PRINCIPAL  L"BCFViewerPrincipal"

#define ID_ROTULO       101
#define ID_LISTA        102
#define ID_VAZIO        103
#define ID_ROTULO_END   104
#define ID_ENDERECO     105
#define ID_CONECTAR     106
#define ID_PROCURAR     107
#define ID_BARRA        108

#define TIMER_FECHAR    1

#define MAQUINAS_MAX    256
#define PROCURA_MS      1500u
#define REENVIO_MS      400u

#define TEXTO_NENHUMA \
    L"Nenhuma máquina encontrada. Confira se o PC e as máquinas estão na mesma rede (Wi-Fi do evento) e ligadas, " \
    L"e clique em \"Procurar máquinas\". Ou digite o endereço da máquina aqui embaixo."

HINSTANCE g_inst = NULL;
HWND g_janela = NULL;
sessao_v *g_sessoes = NULL;


static HWND g_rotulo, g_lista, g_vazio, g_rotulo_end, g_endereco, g_bt_conectar, g_bt_procurar, g_barra;
static HFONT g_fonte = NULL;
static UINT g_dpi = 96;
static HANDLE g_linha_procura = NULL;
static HWND g_foco = NULL;   /* controle com o foco quando a janela principal deixou de estar ativa */

typedef struct maquina_achada {
    uint32_t ip;
    uint16_t porta;
    int ocupada;
    wchar_t nome[BCF_TEXTO_MAX + 1];
    wchar_t endereco[ENDERECO_TEXTO_MAX];
} maquina_achada;

typedef struct procura_resultado {
    int erro;
    int n;
    maquina_achada m[MAQUINAS_MAX];
} procura_resultado;

static maquina_achada g_maquinas[MAQUINAS_MAX];
static int g_n_maquinas = 0;

/* ======================== Chaves K lembradas ======================== */

#define K_MAX     32
#define SAIS_MAX  MAQUINAS_MAX

/* K lembradas, uma por sal. */
static struct {
    int usada;
    uint8_t sal[16];
    uint8_t k[32];
} g_k[K_MAX];
static int g_k_proxima = 0;          /* cheia: a próxima a ser trocada (em rodízio) */
/* Último sal que cada endereço mandou no DESAFIO (público). */
static struct {
    uint32_t ip;
    uint8_t sal[16];
} g_sais[SAIS_MAX];
static int g_n_sais = 0, g_sais_proximo = 0;
static CRITICAL_SECTION g_trava_k;

/* Com a trava: índice da K deste sal ou -1. */
static int k_achar(const uint8_t sal[16])
{
    for (int i = 0; i < K_MAX; i++)
        if (g_k[i].usada && memcmp(g_k[i].sal, sal, 16) == 0)
            return i;
    return -1;
}

int k_procurar(const uint8_t sal[16], uint8_t k[32])
{
    int i;
    EnterCriticalSection(&g_trava_k);
    i = k_achar(sal);
    if (i >= 0)
        memcpy(k, g_k[i].k, 32);
    LeaveCriticalSection(&g_trava_k);
    return i >= 0;
}

void k_guardar(const uint8_t sal[16], const uint8_t k[32])
{
    int lugar;
    EnterCriticalSection(&g_trava_k);
    lugar = k_achar(sal);
    for (int i = 0; i < K_MAX && lugar < 0; i++)
        if (!g_k[i].usada)
            lugar = i;
    if (lugar < 0) {
        lugar = g_k_proxima;
        g_k_proxima = (g_k_proxima + 1) % K_MAX;
    }
    crypto_wipe(&g_k[lugar], sizeof(g_k[lugar]));
    g_k[lugar].usada = 1;
    memcpy(g_k[lugar].sal, sal, 16);
    memcpy(g_k[lugar].k, k, 32);
    LeaveCriticalSection(&g_trava_k);
}

void k_esquecer(const uint8_t sal[16])
{
    int i;
    EnterCriticalSection(&g_trava_k);
    i = k_achar(sal);
    if (i >= 0)
        crypto_wipe(&g_k[i], sizeof(g_k[i]));
    LeaveCriticalSection(&g_trava_k);
}

int k_sal_visto(uint32_t ip, const uint8_t sal[16])
{
    int r = K_SAL_NOVO, i;
    EnterCriticalSection(&g_trava_k);
    for (i = 0; i < g_n_sais && g_sais[i].ip != ip; i++)
        ;
    if (i < g_n_sais) {
        r = memcmp(g_sais[i].sal, sal, 16) == 0 ? K_SAL_IGUAL : K_SAL_TROCADO;
    } else if (g_n_sais < SAIS_MAX) {
        i = g_n_sais++;
    } else {
        i = g_sais_proximo;
        g_sais_proximo = (g_sais_proximo + 1) % SAIS_MAX;
    }
    g_sais[i].ip = ip;
    memcpy(g_sais[i].sal, sal, 16);
    LeaveCriticalSection(&g_trava_k);
    return r;
}

int k_tentar(uint32_t ip)
{
    int r = 0, i;
    EnterCriticalSection(&g_trava_k);
    for (i = 0; i < g_n_sais && g_sais[i].ip != ip; i++)
        ;
    if (i < g_n_sais) {
        r = k_achar(g_sais[i].sal) >= 0;
    } else {
        for (int j = 0; j < K_MAX && !r; j++)
            r = g_k[j].usada;
    }
    LeaveCriticalSection(&g_trava_k);
    return r;
}

static void k_apagar_todas(void)
{
    EnterCriticalSection(&g_trava_k);
    crypto_wipe(g_k, sizeof(g_k));
    crypto_wipe(g_sais, sizeof(g_sais));
    g_n_sais = 0;
    LeaveCriticalSection(&g_trava_k);
}

/* ======================== Diálogo da senha ======================== */

typedef struct pedido_senha {
    const wchar_t *maquina;
    const wchar_t *aviso;
    char *senha8;
    size_t n;
    int lembrar;
} pedido_senha;

static INT_PTR CALLBACK senha_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    pedido_senha *p = (pedido_senha *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        wchar_t t[200];
        p = (pedido_senha *)lp;
        SetWindowLongPtrW(h, DWLP_USER, lp);
        formatar(t, 200, L"Máquina: %ls", p->maquina);
        SetDlgItemTextW(h, IDC_SENHA_MAQUINA, t);
        SetDlgItemTextW(h, IDC_SENHA_AVISO, p->aviso ? p->aviso : L"");
        SendDlgItemMessageW(h, IDC_SENHA, EM_LIMITTEXT, 128, 0);
        EnableWindow(GetDlgItem(h, IDOK), FALSE);
        centralizar(h, GetWindow(h, GW_OWNER));
        SetForegroundWindow(h);
        SetFocus(GetDlgItem(h, IDC_SENHA));
        return FALSE;   /* nós pusemos o foco */
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == GetDlgItem(h, IDC_SENHA_AVISO)) {
            SetTextColor((HDC)wp, RGB(176, 0, 0));
            SetBkMode((HDC)wp, TRANSPARENT);
            return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_SENHA:
            if (HIWORD(wp) == EN_CHANGE)
                EnableWindow(GetDlgItem(h, IDOK), GetWindowTextLengthW(GetDlgItem(h, IDC_SENHA)) > 0);
            return TRUE;
        case IDOK: {
            wchar_t w[132];
            int n = GetDlgItemTextW(h, IDC_SENHA, w, 132);
            if (n <= 0)
                return TRUE;
            p->senha8 = utf16_para_utf8(w, (size_t)n, &p->n);
            crypto_wipe(w, sizeof(w));
            SetDlgItemTextW(h, IDC_SENHA, L"");
            if (!p->senha8) {
                mensagem(h, L"Faltou memória.", MB_ICONERROR);
                return TRUE;
            }
            p->lembrar = IsDlgButtonChecked(h, IDC_LEMBRAR) == BST_CHECKED;
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            SetDlgItemTextW(h, IDC_SENHA, L"");
            EndDialog(h, IDCANCEL);
            return TRUE;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return FALSE;
}

int pedir_senha(HWND dono, const wchar_t *maquina, const wchar_t *aviso, char **senha8, size_t *n, int *lembrar)
{
    pedido_senha p;
    INT_PTR r;
    memset(&p, 0, sizeof(p));
    p.maquina = maquina;
    p.aviso = aviso;
    r = DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_SENHA), dono, senha_proc, (LPARAM)&p);
    if (r != IDOK || !p.senha8) {
        if (p.senha8) {
            crypto_wipe(p.senha8, p.n);
            free(p.senha8);
        }
        return 0;
    }
    *senha8 = p.senha8;
    *n = p.n;
    *lembrar = p.lembrar;
    return 1;
}

/* ======================== Sessões ======================== */

sessao_v *sessao_achar(uint32_t id)
{
    for (sessao_v *sv = g_sessoes; sv; sv = sv->prox)
        if (sv->id == id)
            return sv;
    return NULL;
}

void sessao_talvez_liberar(sessao_v *sv)
{
    sessao_v **p;
    if (!sv || sv->linha_leitora || sv->ui.janela || sv->ocupada > 0)
        return;
    for (p = &g_sessoes; *p; p = &(*p)->prox) {
        if (*p == sv) {
            *p = sv->prox;
            break;
        }
    }
    sessao_liberar(sv);
}

void principal_situacao(const wchar_t *texto)
{
    if (g_barra)
        SendMessageW(g_barra, SB_SETTEXTW, 0, (LPARAM)(texto ? texto : L""));
}

void fechamento_vigiar(void)
{
    if (g_janela)
        SetTimer(g_janela, TIMER_FECHAR, 1000, NULL);
}

/* Sessões que mandaram TCHAU há mais de 3 s e não acabaram: derruba a conexão. */
static void fechamento_conferir(void)
{
    int falta = 0;
    uint64_t agora = GetTickCount64();
    for (sessao_v *sv = g_sessoes; sv; sv = sv->prox) {
        if (sv->fechando && sv->linha_leitora) {
            falta = 1;
            if (agora - sv->fechando_desde > 3000)
                sessao_derrubar(sv);
        }
    }
    if (!falta)
        KillTimer(g_janela, TIMER_FECHAR);
}

/* em_uso: a última procura disse que a máquina já estava sendo acessada (pergunta antes de pedir a senha). */
static void conectar(uint32_t ip, uint16_t porta, const wchar_t *nome, int em_uso)
{
    sessao_v *sv;
    wchar_t maquina[120], t[200];
    char *s8 = NULL;
    size_t n8 = 0;
    int lembrar = 0;

    for (sv = g_sessoes; sv; sv = sv->prox) {
        if (sv->ip == ip && !sv->fechando) {
            if (sv->ui.janela) {
                if (IsIconic(sv->ui.janela))
                    ShowWindow(sv->ui.janela, SW_RESTORE);
                SetForegroundWindow(sv->ui.janela);
            } else {
                principal_situacao(L"Já está conectando a esta máquina…");
            }
            return;
        }
    }
    if (em_uso
        && !perguntar(g_janela, L"Esta máquina estava em uso por outro PC na última procura. "
                                L"Tentar conectar mesmo assim?"))
        return;
    sv = sessao_nova(ip, porta, nome);
    if (!sv) {
        mensagem(g_janela, L"Faltou memória.", MB_ICONERROR);
        return;
    }
    sv->prox = g_sessoes;
    g_sessoes = sv;
    maquina_rotulo(maquina, 120, sv->nome, sv->endereco);
    formatar(t, 200, L"Conectando a %ls…", maquina);
    if (k_tentar(ip)) {
        /* Há K lembrada que pode servir: tenta sem perguntar (se não servir, a senha é pedida depois). */
        if (sessao_conectar(sv, NULL, 0, 0) == BCF_OK) {
            principal_situacao(t);
            return;
        }
    } else {
        sv->ocupada++;
        if (pedir_senha(g_janela, maquina, NULL, &s8, &n8, &lembrar)) {
            sv->ocupada--;
            if (sessao_conectar(sv, s8, n8, lembrar) == BCF_OK) {   /* a senha passa a ser da sessão */
                principal_situacao(t);
                return;
            }
        } else {
            sv->ocupada--;
            sessao_talvez_liberar(sv);
            return;
        }
    }
    mensagem(g_janela, TEXTO_SEM_LINHA, MB_ICONERROR);   /* CreateThread falhou */
    sessao_talvez_liberar(sv);
}

static void conectar_endereco(void)
{
    wchar_t texto[64];
    char t8[64];
    uint32_t ip;
    uint16_t porta = BCF_PORTA;
    const wchar_t *nome = NULL;
    int em_uso = 0;
    GetWindowTextW(g_endereco, texto, 64);
    utf16_copiar(t8, sizeof(t8), texto);
    if (!t8[0]) {
        mensagem(g_janela, L"Escolha uma máquina na lista ou digite o endereço dela (por exemplo 192.168.0.25).",
                 MB_ICONINFORMATION);
        SetFocus(g_endereco);
        return;
    }
    if (endereco_ler(t8, &ip) != BCF_OK) {
        mensagem(g_janela, L"Endereço inválido. Digite os quatro números do endereço da máquina separados por pontos, "
                           L"por exemplo 192.168.0.25.",
                 MB_ICONWARNING);
        SetFocus(g_endereco);
        return;
    }
    if (!endereco_interno(ip)) {
        mensagem8(g_janela, BCF_TEXTO_FORA_DA_REDE, MB_ICONWARNING);
        SetFocus(g_endereco);
        return;
    }
    for (int i = 0; i < g_n_maquinas; i++) {
        if (g_maquinas[i].ip == ip) {
            porta = g_maquinas[i].porta;
            nome = g_maquinas[i].nome;
            em_uso = g_maquinas[i].ocupada;
        }
    }
    conectar(ip, porta, nome, em_uso);
}

/* ======================== Procura na rede ======================== */

static void mandar_pedido(SOCKET u, const uint8_t *pedido, const uint32_t *bc, int nb)
{
    rede_udp_enviar(u, 0xFFFFFFFFu, BCF_PORTA, pedido, PROCURA_PEDIDO_TAM);
    for (int i = 0; i < nb; i++)
        if (bc[i] != 0xFFFFFFFFu)
            rede_udp_enviar(u, bc[i], BCF_PORTA, pedido, PROCURA_PEDIDO_TAM);
}

static DWORD WINAPI linha_procura(LPVOID nada)
{
    procura_resultado *r = calloc(1, sizeof(*r));
    SOCKET u = INVALID_SOCKET;
    uint8_t n8[8], pedido[PROCURA_PEDIDO_TAM], buf[512];
    uint32_t bc[16];
    int nb, reenviou = 0;
    uint64_t t0, agora;
    (void)nada;
    if (!r)
        return 0;
    u = rede_udp_abrir(0, 1);
    if (u == INVALID_SOCKET || aleatorio(n8, sizeof(n8)) != BCF_OK) {
        r->erro = 1;
        goto fim;
    }
    procura_pedido_montar(pedido, n8);
    nb = rede_broadcasts(bc, 16);
    mandar_pedido(u, pedido, bc, nb);
    t0 = rede_agora_ms();
    while ((agora = rede_agora_ms()) - t0 < PROCURA_MS) {
        size_t tam = 0;
        uint32_t ip = 0, espera = (uint32_t)(PROCURA_MS - (agora - t0));
        uint16_t porta = 0;
        procura_maquina m;
        int rr, repetido = 0;
        /* Broadcast se perde fácil no Wi-Fi: manda o mesmo pedido mais uma vez (as respostas repetidas são
         * ignoradas pelo endereço). */
        if (!reenviou) {
            if (agora - t0 >= REENVIO_MS) {
                mandar_pedido(u, pedido, bc, nb);
                reenviou = 1;
            } else if (espera > REENVIO_MS - (agora - t0)) {
                espera = (uint32_t)(REENVIO_MS - (agora - t0));
            }
        }
        rr = rede_udp_receber(u, buf, sizeof(buf), &tam, &ip, &porta, espera);
        if (rr < 0)
            break;
        if (rr == 0 || tam == 0 || !endereco_interno(ip) || procura_resposta_ler(buf, tam, n8, &m) != BCF_OK)
            continue;
        for (int i = 0; i < r->n; i++)
            repetido |= r->m[i].ip == ip;
        if (repetido || r->n >= MAQUINAS_MAX)
            continue;
        {
            char e8[ENDERECO_TEXTO_MAX];
            maquina_achada *a = &r->m[r->n++];
            a->ip = ip;
            a->porta = m.porta;
            a->ocupada = m.ocupada;
            utf8_copiar(a->nome, BCF_TEXTO_MAX + 1, m.nome);
            endereco_texto(ip, e8);
            utf8_copiar(a->endereco, ENDERECO_TEXTO_MAX, e8);
            if (!a->nome[0])
                wcscpy(a->nome, a->endereco);
        }
    }
fim:
    rede_fechar(u);
    if (!g_janela || !PostMessageW(g_janela, WM_BCF_PROCURA, 0, (LPARAM)r))
        free(r);
    return 0;
}

static void procurar(void)
{
    if (g_linha_procura)
        return;
    EnableWindow(g_bt_procurar, FALSE);
    principal_situacao(L"Procurando máquinas na rede…");
    g_linha_procura = CreateThread(NULL, 0, linha_procura, NULL, 0, NULL);
    if (!g_linha_procura) {
        EnableWindow(g_bt_procurar, TRUE);
        principal_situacao(L"Não foi possível procurar máquinas.");
    }
}

static int comparar_maquinas(const void *a, const void *b)
{
    const maquina_achada *x = a, *y = b;
    int c = lstrcmpiW(x->nome, y->nome);
    return c ? c : (x->ip < y->ip ? -1 : x->ip > y->ip);
}

static void lista_texto(int linha, int coluna, const wchar_t *texto)
{
    LVITEMW it;
    memset(&it, 0, sizeof(it));
    it.iSubItem = coluna;
    it.pszText = (LPWSTR)texto;
    SendMessageW(g_lista, LVM_SETITEMTEXTW, (WPARAM)linha, (LPARAM)&it);
}

static void procura_terminou(procura_resultado *r)
{
    wchar_t t[120];
    if (g_linha_procura) {
        WaitForSingleObject(g_linha_procura, INFINITE);
        CloseHandle(g_linha_procura);
        g_linha_procura = NULL;
    }
    EnableWindow(g_bt_procurar, TRUE);
    g_n_maquinas = r->n;
    memcpy(g_maquinas, r->m, sizeof(maquina_achada) * (size_t)r->n);
    qsort(g_maquinas, (size_t)g_n_maquinas, sizeof(maquina_achada), comparar_maquinas);
    SendMessageW(g_lista, LVM_DELETEALLITEMS, 0, 0);
    for (int i = 0; i < g_n_maquinas; i++) {
        LVITEMW it;
        memset(&it, 0, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = i;
        it.pszText = g_maquinas[i].nome;
        it.lParam = i;
        SendMessageW(g_lista, LVM_INSERTITEMW, 0, (LPARAM)&it);
        lista_texto(i, 1, g_maquinas[i].endereco);
        lista_texto(i, 2, g_maquinas[i].ocupada ? L"Em uso" : L"Livre");
    }
    ShowWindow(g_lista, g_n_maquinas ? SW_SHOW : SW_HIDE);
    ShowWindow(g_vazio, g_n_maquinas ? SW_HIDE : SW_SHOW);
    if (r->erro)
        wcscpy(t, L"Não foi possível procurar máquinas na rede.");
    else if (g_n_maquinas == 0)
        wcscpy(t, L"Nenhuma máquina encontrada.");
    else
        formatar(t, 120, g_n_maquinas == 1 ? L"1 máquina encontrada." : L"%u máquinas encontradas.",
                 (unsigned)g_n_maquinas);
    principal_situacao(t);
    free(r);
}

/* ======================== Janela principal ======================== */

static void layout_principal(void)
{
    RECT c, b;
    int m = px(12, g_dpi), y, hb = 0, bh = px(28, g_dpi), linha_y, w, x;
    if (!g_janela || !g_lista)
        return;
    GetClientRect(g_janela, &c);
    w = c.right;
    SendMessageW(g_barra, WM_SIZE, 0, 0);
    GetWindowRect(g_barra, &b);
    hb = b.bottom - b.top;
    y = m;
    MoveWindow(g_rotulo, m, y, w - 2 * m, px(20, g_dpi), TRUE);
    y += px(24, g_dpi);
    linha_y = c.bottom - hb - m - bh;
    MoveWindow(g_lista, m, y, w - 2 * m, linha_y - m - y > 20 ? linha_y - m - y : 20, TRUE);
    MoveWindow(g_vazio, m, y, w - 2 * m, linha_y - m - y > 20 ? linha_y - m - y : 20, TRUE);
    x = m;
    MoveWindow(g_rotulo_end, x, linha_y + (bh - px(20, g_dpi)) / 2, px(150, g_dpi), px(20, g_dpi), TRUE);
    x += px(152, g_dpi);
    MoveWindow(g_endereco, x, linha_y + px(2, g_dpi), px(140, g_dpi), bh - px(4, g_dpi), TRUE);
    x += px(148, g_dpi);
    MoveWindow(g_bt_conectar, x, linha_y, px(110, g_dpi), bh, TRUE);
    MoveWindow(g_bt_procurar, w - m - px(160, g_dpi), linha_y, px(160, g_dpi), bh, TRUE);
}

static void colunas_principal(void)
{
    static const int larguras[3] = {230, 130, 110};
    for (int i = 0; i < 3; i++)
        SendMessageW(g_lista, LVM_SETCOLUMNWIDTH, (WPARAM)i, px(larguras[i], g_dpi));
}

static HWND filho(DWORD ex, const wchar_t *classe, const wchar_t *texto, DWORD estilo, int id)
{
    return CreateWindowExW(ex, classe, texto, WS_CHILD | estilo, 0, 0, 0, 0, g_janela, (HMENU)(INT_PTR)id, g_inst,
                           NULL);
}

static int principal_controles(void)
{
    static const wchar_t *nomes[3] = {L"Nome", L"Endereço", L"Situação"};
    g_rotulo = filho(0, L"STATIC", L"Máquinas encontradas na rede:", WS_VISIBLE | SS_NOPREFIX, ID_ROTULO);
    g_lista = filho(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                    WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, ID_LISTA);
    g_vazio = filho(WS_EX_CLIENTEDGE, L"STATIC", L"\n\n" TEXTO_NENHUMA, SS_CENTER | SS_NOPREFIX, ID_VAZIO);
    g_rotulo_end = filho(0, L"STATIC", L"Endereço da máquina:", WS_VISIBLE | SS_NOPREFIX, ID_ROTULO_END);
    g_endereco = filho(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, ID_ENDERECO);
    g_bt_conectar = filho(0, L"BUTTON", L"Conectar", WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, ID_CONECTAR);
    g_bt_procurar = filho(0, L"BUTTON", L"Procurar máquinas", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, ID_PROCURAR);
    g_barra = filho(0, STATUSCLASSNAMEW, NULL, WS_VISIBLE | SBARS_SIZEGRIP, ID_BARRA);
    if (!g_rotulo || !g_lista || !g_vazio || !g_endereco || !g_bt_conectar || !g_bt_procurar || !g_barra)
        return -1;
    SendMessageW(g_lista, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    for (int i = 0; i < 3; i++) {
        LVCOLUMNW col;
        memset(&col, 0, sizeof(col));
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = (LPWSTR)nomes[i];
        col.cx = px(100, g_dpi);
        col.iSubItem = i;
        SendMessageW(g_lista, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
    }
    SendMessageW(g_endereco, EM_LIMITTEXT, 15, 0);
    SendMessageW(g_endereco, EM_SETCUEBANNER, TRUE, (LPARAM)L"ex.: 192.168.0.25");
    g_fonte = fonte_sistema(g_dpi);
    if (g_fonte)
        fonte_aplicar(g_janela, g_fonte);
    colunas_principal();
    return 0;
}

static LRESULT CALLBACK principal_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_janela = h;
        g_dpi = dpi_janela(h);
        if (principal_controles() != 0)
            return -1;
        SetWindowPos(h, NULL, 0, 0, px(660, g_dpi), px(470, g_dpi), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        layout_principal();
        return 0;
    case WM_SIZE:
        layout_principal();
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = px(600, g_dpi);
        mm->ptMinTrackSize.y = px(320, g_dpi);
        return 0;
    }
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        HFONT nova;
        g_dpi = HIWORD(wp);
        nova = fonte_sistema(g_dpi);
        if (nova) {
            fonte_aplicar(h, nova);
            if (g_fonte)
                DeleteObject(g_fonte);
            g_fonte = nova;
        }
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        colunas_principal();
        layout_principal();
        return 0;
    }
    case DM_GETDEFID:
        return MAKELRESULT(ID_CONECTAR, DC_HASDEFID);   /* Enter (IsDialogMessage) = Conectar */
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == g_vazio) {
            SetTextColor((HDC)wp, GetSysColor(COLOR_GRAYTEXT));
            SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_CONECTAR:
        case IDOK:
            conectar_endereco();
            return 0;
        case ID_PROCURAR:
            procurar();
            return 0;
        default:
            break;
        }
        break;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)lp;
        if (n->idFrom == ID_LISTA && n->code == LVN_ITEMCHANGED) {
            NMLISTVIEW *lv = (NMLISTVIEW *)lp;
            /* As linhas foram inseridas na ordem de g_maquinas (a lista não reordena): índice = posição. */
            if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED) && lv->iItem >= 0
                && lv->iItem < g_n_maquinas)
                SetWindowTextW(g_endereco, g_maquinas[lv->iItem].endereco);
        } else if (n->idFrom == ID_LISTA && n->code == NM_DBLCLK) {
            NMITEMACTIVATE *ia = (NMITEMACTIVATE *)lp;
            if (ia->iItem >= 0)
                conectar_endereco();
        }
        return 0;
    }
    case WM_ACTIVATE:
        /* Como num diálogo: o foco volta para o controle onde estava (senão ficaria na própria janela). */
        if (LOWORD(wp) == WA_INACTIVE) {
            HWND f = GetFocus();
            if (f && IsChild(h, f))
                g_foco = f;
        } else {
            SetFocus(g_foco && IsWindowVisible(g_foco) ? g_foco : g_endereco);
        }
        return 0;
    case WM_BCF_PROCURA:
        procura_terminou((procura_resultado *)lp);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_FECHAR)
            fechamento_conferir();
        return 0;
    case WM_CLOSE: {
        int abertas = 0;
        if (g_renderizando) {
            /* Esperando arquivos para um colar: desiste e fecha quando a espera acabar. */
            g_sair_depois_de_colar = 1;
            area_cancelar_colar();
            return 0;
        }
        for (sessao_v *sv = g_sessoes; sv; sv = sv->prox)
            if (sv->ui.janela || sv->linha_leitora)
                abertas++;
        if (abertas && !g_sair_depois_de_colar
            && !perguntar(h, abertas == 1 ? L"Fechar o BCF Viewer vai desconectar a máquina aberta. Fechar?"
                                          : L"Fechar o BCF Viewer vai desconectar todas as máquinas abertas. Fechar?"))
            return 0;
        DestroyWindow(h);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(h, TIMER_FECHAR);
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        g_janela = NULL;
        break;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static int principal_criar(int mostrar)
{
    WNDCLASSEXW c;
    memset(&c, 0, sizeof(c));
    c.cbSize = sizeof(c);
    c.lpfnWndProc = principal_proc;
    c.hInstance = g_inst;
    c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    c.lpszClassName = CLASSE_PRINCIPAL;
    c.hIcon = LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_BCF), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                         GetSystemMetrics(SM_CYICON), 0);
    c.hIconSm = LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_BCF), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                           GetSystemMetrics(SM_CYSMICON), 0);
    if (!RegisterClassExW(&c))
        return -1;
    if (!CreateWindowExW(WS_EX_CONTROLPARENT, CLASSE_PRINCIPAL, TITULO_PROGRAMA, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                         CW_USEDEFAULT, px(660, dpi_sistema()), px(470, dpi_sistema()), NULL, NULL, g_inst, NULL))
        return -1;
    ShowWindow(g_janela, mostrar);
    UpdateWindow(g_janela);
    SetFocus(g_endereco);
    return 0;
}

/* ======================== Laço de mensagens ======================== */

static int mensagem_de_dialogo(MSG *m)
{
    if (g_dlg_copiando && IsDialogMessageW(g_dlg_copiando, m))
        return 1;
    if (g_janela && IsDialogMessageW(g_janela, m))
        return 1;
    return 0;
}

int processar_mensagens(void)
{
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) {
            PostQuitMessage((int)m.wParam);
            return 0;
        }
        if (!mensagem_de_dialogo(&m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return 1;
}

/* Espera as linhas leitoras (cada uma espera a sua de envio) por até ms. */
static void esperar_linhas(DWORD ms)
{
    uint64_t fim = GetTickCount64() + ms;
    for (;;) {
        HANDLE hs[MAXIMUM_WAIT_OBJECTS];
        DWORD n = 0;
        uint64_t agora = GetTickCount64();
        for (sessao_v *sv = g_sessoes; sv && n < MAXIMUM_WAIT_OBJECTS; sv = sv->prox)
            if (sv->linha_leitora && WaitForSingleObject(sv->linha_leitora, 0) == WAIT_TIMEOUT)
                hs[n++] = sv->linha_leitora;
        if (n == 0 || agora >= fim)
            return;
        WaitForMultipleObjects(n, hs, TRUE, (DWORD)(fim - agora));
    }
}

static void sair(void)
{
    sessao_v *sv, *prox;
    wchar_t exceto[MAX_PATH + 64];
    const wchar_t *em_uso;

    /* 1. Fecha as janelas das sessões (cada uma manda TCHAU) e as conexões que ainda estavam entrando. */
    for (sv = g_sessoes; sv; sv = prox) {
        prox = sv->prox;
        if (sv->ui.janela)
            DestroyWindow(sv->ui.janela);   /* pode liberar sv (se as linhas já tinham acabado) */
    }
    for (sv = g_sessoes; sv; sv = sv->prox)
        sessao_fechar(sv);
    /* 2. Espera as linhas acabarem; quem demorar tem a conexão derrubada. */
    esperar_linhas(2000);
    for (sv = g_sessoes; sv; sv = sv->prox)
        if (sv->linha_leitora)
            sessao_derrubar(sv);
    esperar_linhas(3000);
    for (sv = g_sessoes; sv; sv = prox) {
        prox = sv->prox;
        if (sv->linha_leitora && WaitForSingleObject(sv->linha_leitora, 0) == WAIT_OBJECT_0) {
            CloseHandle(sv->linha_leitora);
            sv->linha_leitora = NULL;
        }
        sv->ocupada = 0;
        sessao_talvez_liberar(sv);   /* a que não acabou fica: o processo termina com ela */
    }
    if (g_linha_procura) {
        WaitForSingleObject(g_linha_procura, 3000);
        CloseHandle(g_linha_procura);
        g_linha_procura = NULL;
    }
    /* 3. Área de transferência e pastas temporárias (a do colar que ainda está na área fica). */
    exceto[0] = 0;
    em_uso = area_pasta_em_uso();
    if (em_uso)
        wcsncpy(exceto, em_uso, MAX_PATH + 63)[MAX_PATH + 63] = 0;
    area_terminar();
    pastas_limpar(LIMPAR_PROCESSO, 0, exceto[0] ? exceto : NULL);
    /* 4. Chaves lembradas. */
    k_apagar_todas();
    if (g_fonte)
        DeleteObject(g_fonte);
    rede_terminar();
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE anterior, PWSTR linha, int mostrar)
{
    INITCOMMONCONTROLSEX icc;
    MSG m;
    (void)anterior;
    (void)linha;
    g_inst = inst;
    HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);
    /* O programa pode rodar da pasta Downloads: as DLLs que o próprio Windows carregar depois são procuradas só na pasta
     * do sistema, nunca ao lado do BCFViewer.exe (uma DLL deixada lá rodaria dentro dele). SetDefaultDllDirectories
     * existe a partir do Windows 7 com a atualização KB2533623 (e no 8 ou mais novo): sem ela, segue como antes. */
    {
        typedef BOOL(WINAPI * dll_dirs_t)(DWORD);
        dll_dirs_t sdd = (dll_dirs_t)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                                     "SetDefaultDllDirectories");
        if (sdd)
            sdd(0x00000800 /* LOAD_LIBRARY_SEARCH_SYSTEM32 */);
    }
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    InitializeCriticalSection(&g_trava_k);
    if (rede_iniciar() != BCF_OK) {
        mensagem(NULL, L"Não foi possível iniciar a rede do Windows.", MB_ICONERROR);
        return 1;
    }
    pastas_limpar(LIMPAR_ANTIGAS, 0, NULL);
    if (janelas_registrar() != 0 || area_iniciar() != 0 || principal_criar(mostrar) != 0) {
        mensagem(NULL, L"Não foi possível abrir o BCF Viewer.", MB_ICONERROR);
        return 1;
    }
    procurar();
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!mensagem_de_dialogo(&m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    sair();
    return 0;
}
