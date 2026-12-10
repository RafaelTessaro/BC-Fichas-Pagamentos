/*
 * sessao_janela.c - a janela de cada sessão: "nome (endereço) — BCF Viewer".
 *
 *   - mostra a tela da máquina (DIB de 32 bits de cima para baixo) ajustada à janela sem distorcer (faixas pretas,
 *     StretchBlt com HALFTONE) ou em tamanho real com barras de rolagem;
 *   - depois de desenhar cada TELA pede a próxima (PEDIR_TELA 0): é isso que dá o ritmo numa rede lenta;
 *   - manda mouse (convertido para pixels da máquina; movimento no máximo ~60 por segundo, botões e roda na hora,
 *     o último estado nunca se perde) e teclado (WM_KEYDOWN/UP/SYSKEYDOWN/SYSKEYUP com vk, scan e estendida);
 *   - aceita arquivos soltos (motivo 1) e mostra o andamento e o resultado na barra de situação;
 *   - menus Máquina e Ver; se a conexão cair, mostra "A conexão com <nome> caiu" com Reconectar.
 *
 * Teclado (decisão): enquanto controla, TODAS as teclas vão para a máquina, inclusive Alt, F10 e Alt+F4 (o Alt não
 * abre o menu desta janela por engano). Para fechar, use o menu Máquina > Desconectar ou o X da janela. As teclas
 * Windows (esquerda e direita) não são mandadas: o Windows do PC sempre abre o próprio menu Iniciar com elas. No
 * modo "Só ver" o teclado volta a ser do PC (Alt abre o menu, Alt+F4 fecha a janela).
 */
#include "viewer.h"

#include <stdlib.h>
#include <string.h>
#include <windowsx.h>

#include "../comum/tela.h"
#include "../terceiros/monocypher/monocypher.h"

#define CLASSE_SESSAO  L"BCFViewerSessao"
#define CLASSE_VISTA   L"BCFViewerTela"

#define ID_VISTA        10
#define ID_BARRA        11
#define ID_RECONECTAR   12
#define ID_FECHAR       13

#define IDM_CAD             1001
#define IDM_ATUALIZAR       1002
#define IDM_CANCELAR_ENVIO  1003
#define IDM_DESCONECTAR     1004
#define IDM_AJUSTAR         1101
#define IDM_REAL            1102
#define IDM_SO_VER          1103

#define TIMER_MOUSE     1
#define TIMER_PEDIR     2

#define MOUSE_INTERVALO_MS  16   /* ~60 movimentos por segundo */

/* Onde a imagem da máquina fica na área da vista: (ox, oy) com dw x dh pixels. */
typedef struct mapa {
    int ox, oy, dw, dh;
} mapa;

static LRESULT CALLBACK sessao_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK vista_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

int janelas_registrar(void)
{
    WNDCLASSEXW c;
    memset(&c, 0, sizeof(c));
    c.cbSize = sizeof(c);
    c.lpfnWndProc = sessao_proc;
    c.hInstance = g_inst;
    c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    c.lpszClassName = CLASSE_SESSAO;
    c.hIcon = LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_BCF), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                         GetSystemMetrics(SM_CYICON), 0);
    c.hIconSm = LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_BCF), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                           GetSystemMetrics(SM_CYSMICON), 0);
    if (!RegisterClassExW(&c))
        return -1;
    memset(&c, 0, sizeof(c));
    c.cbSize = sizeof(c);
    c.style = CS_HREDRAW | CS_VREDRAW;   /* sem CS_DBLCLKS: dois cliques chegam como dois cliques */
    c.lpfnWndProc = vista_proc;
    c.hInstance = g_inst;
    c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    c.hbrBackground = NULL;
    c.lpszClassName = CLASSE_VISTA;
    return RegisterClassExW(&c) ? 0 : -1;
}

static sessao_v *da_janela(HWND h)
{
    return (sessao_v *)GetWindowLongPtrW(h, GWLP_USERDATA);
}

static int controlando(const sessao_v *sv)
{
    return sv->estado == EST_CONECTADO && !sv->fechando && !sv->ui.so_ver && !sv->ui.sem_entrada;
}

/* ======================== Barra de situação e textos ======================== */

void sessao_janela_texto(sessao_v *sv, const wchar_t *texto)
{
    if (sv->ui.barra)
        SendMessageW(sv->ui.barra, SB_SETTEXTW, 1, (LPARAM)(texto ? texto : L""));
}

static void barra_estado(sessao_v *sv)
{
    const wchar_t *t;
    if (!sv->ui.barra)
        return;
    if (sv->estado == EST_CONECTANDO)
        t = L"Conectando…";
    else if (sv->estado == EST_DESCONECTADO)
        t = L"Desconectado";
    else if (sv->ui.so_ver || sv->ui.sem_entrada)
        t = L"Só ver";
    else
        t = L"Controlando";
    SendMessageW(sv->ui.barra, SB_SETTEXTW, 0, (LPARAM)t);
}

static void barra_partes(sessao_v *sv)
{
    int partes[2];
    partes[0] = px(130, sv->ui.dpi);
    partes[1] = -1;
    if (sv->ui.barra)
        SendMessageW(sv->ui.barra, SB_SETPARTS, 2, (LPARAM)partes);
}

static void titulo_atualizar(sessao_v *sv)
{
    wchar_t t[200], m[120];
    maquina_rotulo(m, 120, sv->nome, sv->endereco);
    formatar(t, 200, L"%ls — BCF Viewer", m);
    if (sv->ui.janela)
        SetWindowTextW(sv->ui.janela, t);
}

/* "3 arquivos", "1 pasta", "4 itens". */
static void quantidade_texto(wchar_t *s, size_t cap, uint32_t arquivos, uint32_t pastas)
{
    if (pastas == 0)
        formatar(s, cap, arquivos == 1 ? L"1 arquivo" : L"%u arquivos", arquivos);
    else if (arquivos == 0)
        formatar(s, cap, pastas == 1 ? L"1 pasta" : L"%u pastas", pastas);
    else
        formatar(s, cap, L"%u itens", arquivos + pastas);
}

/* ======================== Mapa da imagem ======================== */

static void mapa_calcular(sessao_v *sv, mapa *m)
{
    janela_v *u = &sv->ui;
    RECT c;
    int cw, ch;
    memset(m, 0, sizeof(*m));
    if (!u->vista || u->l <= 0 || u->a <= 0)
        return;
    GetClientRect(u->vista, &c);
    cw = c.right;
    ch = c.bottom;
    if (u->ajustar) {
        if ((int64_t)cw * u->a <= (int64_t)ch * u->l) {
            m->dw = cw;
            m->dh = MulDiv(u->a, cw, u->l);
        } else {
            m->dh = ch;
            m->dw = MulDiv(u->l, ch, u->a);
        }
        if (m->dw < 1)
            m->dw = 1;
        if (m->dh < 1)
            m->dh = 1;
        m->ox = (cw - m->dw) / 2;
        m->oy = (ch - m->dh) / 2;
    } else {
        m->dw = u->l;
        m->dh = u->a;
        m->ox = u->l < cw ? (cw - u->l) / 2 : -u->rolar_x;
        m->oy = u->a < ch ? (ch - u->a) / 2 : -u->rolar_y;
    }
}

/* Ponto da vista -> pixel da máquina. 'prender' = fora da imagem vale a borda (arrastando); senão, fora = 0. */
static int cliente_para_maquina(sessao_v *sv, int cx, int cy, uint16_t *mx, uint16_t *my, int prender)
{
    janela_v *u = &sv->ui;
    mapa m;
    int64_t x, y;
    mapa_calcular(sv, &m);
    if (m.dw <= 0 || m.dh <= 0)
        return 0;
    if (!prender && (cx < m.ox || cy < m.oy || cx >= m.ox + m.dw || cy >= m.oy + m.dh))
        return 0;
    x = ((int64_t)(cx - m.ox) * u->l) / m.dw;
    y = ((int64_t)(cy - m.oy) * u->a) / m.dh;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x > u->l - 1)
        x = u->l - 1;
    if (y > u->a - 1)
        y = u->a - 1;
    *mx = (uint16_t)x;
    *my = (uint16_t)y;
    return 1;
}

/* Barras de rolagem (tamanho real) e posição; chamada a cada mudança de tamanho ou de modo. */
static void vista_ajustar(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    SCROLLINFO si;
    if (!u->vista || u->ajustando)
        return;
    u->ajustando = 1;
    for (int volta = 0; volta < 3; volta++) {
        RECT antes, depois;
        GetClientRect(u->vista, &antes);
        memset(&si, 0, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        if (u->ajustar || u->l <= 0) {
            u->rolar_x = u->rolar_y = 0;
            si.nMin = si.nMax = 0;
            si.nPage = 1;   /* página maior que o alcance: a barra some */
            SetScrollInfo(u->vista, SB_HORZ, &si, TRUE);
            SetScrollInfo(u->vista, SB_VERT, &si, TRUE);
        } else {
            int maxx = u->l - antes.right, maxy = u->a - antes.bottom;
            if (maxx < 0)
                maxx = 0;
            if (maxy < 0)
                maxy = 0;
            if (u->rolar_x > maxx)
                u->rolar_x = maxx;
            if (u->rolar_y > maxy)
                u->rolar_y = maxy;
            if (u->rolar_x < 0)
                u->rolar_x = 0;
            if (u->rolar_y < 0)
                u->rolar_y = 0;
            si.nMin = 0;
            si.nMax = u->l - 1;
            si.nPage = (UINT)(antes.right > 0 ? antes.right : 1);
            si.nPos = u->rolar_x;
            SetScrollInfo(u->vista, SB_HORZ, &si, TRUE);
            si.nMax = u->a - 1;
            si.nPage = (UINT)(antes.bottom > 0 ? antes.bottom : 1);
            si.nPos = u->rolar_y;
            SetScrollInfo(u->vista, SB_VERT, &si, TRUE);
        }
        GetClientRect(u->vista, &depois);
        if (EqualRect(&antes, &depois))
            break;
    }
    u->ajustando = 0;
}

static void vista_rolar(sessao_v *sv, int barra, int acao, int passo)
{
    janela_v *u = &sv->ui;
    SCROLLINFO si;
    int pos, max;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    if (u->ajustar || !GetScrollInfo(u->vista, barra, &si))
        return;
    pos = si.nPos;
    max = si.nMax - (int)si.nPage + 1;
    if (max < 0)
        max = 0;
    switch (acao) {
    case SB_LINEUP: pos -= passo; break;
    case SB_LINEDOWN: pos += passo; break;
    case SB_PAGEUP: pos -= (int)si.nPage; break;
    case SB_PAGEDOWN: pos += (int)si.nPage; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: pos = si.nTrackPos; break;
    case SB_TOP: pos = 0; break;
    case SB_BOTTOM: pos = max; break;
    default: return;
    }
    if (pos < 0)
        pos = 0;
    if (pos > max)
        pos = max;
    if (barra == SB_HORZ)
        u->rolar_x = pos;
    else
        u->rolar_y = pos;
    si.fMask = SIF_POS;
    si.nPos = pos;
    SetScrollInfo(u->vista, barra, &si, TRUE);
    InvalidateRect(u->vista, NULL, FALSE);
}

/* ======================== Quadro (DIB) ======================== */

static int dib_recriar(sessao_v *sv, int l, int a)
{
    janela_v *u = &sv->ui;
    BITMAPINFO bi;
    void *bits = NULL;
    HBITMAP novo;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = l;
    bi.bmiHeader.biHeight = -a;   /* de cima para baixo, como a TELA */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    if (!u->dc)
        u->dc = CreateCompatibleDC(NULL);
    if (!u->dc)
        return -1;
    novo = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!novo || !bits) {
        if (novo)
            DeleteObject(novo);
        return -1;
    }
    if (u->dib) {
        SelectObject(u->dc, u->dib_antigo);
        DeleteObject(u->dib);
    }
    u->dib_antigo = SelectObject(u->dc, novo);
    u->dib = novo;
    u->bits = bits;
    u->l = l;
    u->a = a;
    return 0;
}

static void dib_liberar(janela_v *u)
{
    if (u->dc) {
        if (u->dib) {
            SelectObject(u->dc, u->dib_antigo);
            DeleteObject(u->dib);
        }
        DeleteDC(u->dc);
    }
    u->dc = NULL;
    u->dib = NULL;
    u->bits = NULL;
    u->l = u->a = 0;
}

/* Área da máquina (pixels) -> área da vista, com folga para o filtro do HALFTONE. */
static void invalidar_area(sessao_v *sv, const RECT *s)
{
    janela_v *u = &sv->ui;
    mapa m;
    RECT r;
    mapa_calcular(sv, &m);
    if (m.dw <= 0 || !u->l || !u->a)
        return;
    r.left = m.ox + (int)(((int64_t)s->left * m.dw) / u->l) - 2;
    r.top = m.oy + (int)(((int64_t)s->top * m.dh) / u->a) - 2;
    r.right = m.ox + (int)(((int64_t)s->right * m.dw + u->l - 1) / u->l) + 2;
    r.bottom = m.oy + (int)(((int64_t)s->bottom * m.dh + u->a - 1) / u->a) + 2;
    InvalidateRect(u->vista, &r, FALSE);
}

/* Copia o que mudou do quadro da linha leitora para o DIB da janela. 0 ou -1 (faltou memória). */
static int tela_copiar(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    RECT suja;
    int recriou = 0, r = 0;
    GdiFlush();   /* o GDI não pode estar usando o DIB enquanto escrevemos nele */
    EnterCriticalSection(&sv->trava_tela);
    if (sv->tela && (!u->dib || sv->tela_l != u->l || sv->tela_a != u->a)) {
        if (dib_recriar(sv, sv->tela_l, sv->tela_a) == 0) {
            SetRect(&sv->tela_suja, 0, 0, sv->tela_l, sv->tela_a);
            recriou = 1;
        } else {
            r = -1;
        }
    }
    suja = sv->tela_suja;
    SetRectEmpty(&sv->tela_suja);
    if (r == 0 && u->dib && sv->tela && !IsRectEmpty(&suja)) {
        if (suja.left < 0)
            suja.left = 0;
        if (suja.top < 0)
            suja.top = 0;
        if (suja.right > u->l)
            suja.right = u->l;
        if (suja.bottom > u->a)
            suja.bottom = u->a;
        for (int y = suja.top; y < suja.bottom; y++) {
            size_t ini = ((size_t)y * (size_t)u->l + (size_t)suja.left) * 4u;
            memcpy(u->bits + ini, sv->tela + ini, (size_t)(suja.right - suja.left) * 4u);
        }
    }
    LeaveCriticalSection(&sv->trava_tela);
    if (recriou) {
        vista_ajustar(sv);
        InvalidateRect(u->vista, NULL, FALSE);
    } else if (r == 0 && !IsRectEmpty(&suja)) {
        invalidar_area(sv, &suja);
    }
    return r;
}

static void pedir_tela(sessao_v *sv)
{
    uint8_t t[MSG_PEDIR_TELA_TAM];
    sessao_mandar(sv, t, msg_pedir_tela_montar(t, sv->ui.pedir_inteira));
    sv->ui.pedir_inteira = 0;
}

static void aviso_mostrar(sessao_v *sv, const wchar_t *texto, int botoes);

/* Chegou TELA: copia, desenha e só então pede a próxima (é isso que segura o ritmo). */
static void tela_chegou(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    if (!u->janela || sv->fechando)
        return;
    if (tela_copiar(sv) != 0) {
        aviso_mostrar(sv, L"Faltou memória para mostrar a tela desta máquina.", 0);
        sessao_fechar(sv);
        return;
    }
    UpdateWindow(u->vista);
    if (IsIconic(u->janela)) {
        /* Minimizada: pede devagar (uma por segundo), só para manter o quadro e a conexão em dia. */
        if (!u->pedido_atrasado) {
            SetTimer(u->vista, TIMER_PEDIR, 1000, NULL);
            u->pedido_atrasado = 1;
        }
    } else {
        pedir_tela(sv);
    }
}

/* ======================== Pintura ======================== */

#define AVISO_FOLGA 16

/* Caixa do aviso (texto e, se houver, botões) no meio da vista. */
static void aviso_geometria(sessao_v *sv, RECT *caixa, RECT *texto, int *bw, int *bh)
{
    janela_v *u = &sv->ui;
    RECT c;
    HDC dc = GetDC(u->vista);
    HGDIOBJ antiga = dc ? SelectObject(dc, u->fonte) : NULL;
    int folga = px(AVISO_FOLGA, u->dpi), largura;
    GetClientRect(u->vista, &c);
    largura = px(420, u->dpi);
    if (largura > c.right - 2 * folga)
        largura = c.right - 2 * folga;
    if (largura < px(120, u->dpi))
        largura = px(120, u->dpi);
    SetRect(texto, 0, 0, largura, 0);
    if (dc) {
        DrawTextW(dc, u->aviso, -1, texto, DT_CALCRECT | DT_WORDBREAK | DT_CENTER | DT_NOPREFIX);
        SelectObject(dc, antiga);
        ReleaseDC(u->vista, dc);
    }
    if (texto->right < largura)
        texto->right = largura;
    *bw = px(100, u->dpi);
    *bh = px(28, u->dpi);
    {
        int w = (texto->right - texto->left) + 2 * folga;
        int h = (texto->bottom - texto->top) + 2 * folga + (u->mostrar_botoes ? *bh + folga : 0);
        caixa->left = (c.right - w) / 2;
        caixa->top = (c.bottom - h) / 2;
        caixa->right = caixa->left + w;
        caixa->bottom = caixa->top + h;
        OffsetRect(texto, caixa->left + folga, caixa->top + folga);
    }
}

static void aviso_posicionar(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    RECT caixa, texto;
    int bw, bh, folga = px(AVISO_FOLGA, u->dpi), x;
    if (!u->bt_reconectar)
        return;
    if (!u->mostrar_aviso || !u->mostrar_botoes) {
        ShowWindow(u->bt_reconectar, SW_HIDE);
        ShowWindow(u->bt_fechar, SW_HIDE);
        return;
    }
    aviso_geometria(sv, &caixa, &texto, &bw, &bh);
    x = (caixa.left + caixa.right) / 2 - bw - folga / 4;
    SetWindowPos(u->bt_reconectar, HWND_TOP, x, caixa.bottom - folga - bh, bw, bh, SWP_SHOWWINDOW);
    SetWindowPos(u->bt_fechar, HWND_TOP, x + bw + folga / 2, caixa.bottom - folga - bh, bw, bh, SWP_SHOWWINDOW);
}

static void aviso_mostrar(sessao_v *sv, const wchar_t *texto, int botoes)
{
    janela_v *u = &sv->ui;
    wcsncpy(u->aviso, texto, sizeof(u->aviso) / sizeof(u->aviso[0]) - 1);
    u->aviso[sizeof(u->aviso) / sizeof(u->aviso[0]) - 1] = 0;
    u->mostrar_aviso = 1;
    u->mostrar_botoes = botoes;
    if (u->vista) {
        aviso_posicionar(sv);
        InvalidateRect(u->vista, NULL, FALSE);
    }
}

static void aviso_esconder(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    u->mostrar_aviso = 0;
    u->mostrar_botoes = 0;
    if (u->vista) {
        aviso_posicionar(sv);
        InvalidateRect(u->vista, NULL, FALSE);
    }
}

static void vista_pintar(sessao_v *sv, HDC dc, const RECT *pinta)
{
    janela_v *u = &sv->ui;
    HBRUSH preto = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RECT c, img, alvo, faixa;
    mapa m;
    GetClientRect(u->vista, &c);
    mapa_calcular(sv, &m);
    if (!u->dib || m.dw <= 0) {
        FillRect(dc, pinta, preto);
    } else {
        SetRect(&img, m.ox, m.oy, m.ox + m.dw, m.oy + m.dh);
        /* Faixas pretas em volta da imagem. */
        SetRect(&faixa, c.left, c.top, c.right, img.top);
        FillRect(dc, &faixa, preto);
        SetRect(&faixa, c.left, img.bottom, c.right, c.bottom);
        FillRect(dc, &faixa, preto);
        SetRect(&faixa, c.left, img.top, img.left, img.bottom);
        FillRect(dc, &faixa, preto);
        SetRect(&faixa, img.right, img.top, c.right, img.bottom);
        FillRect(dc, &faixa, preto);
        if (IntersectRect(&alvo, pinta, &img)) {
            if (m.dw == u->l && m.dh == u->a) {
                BitBlt(dc, alvo.left, alvo.top, alvo.right - alvo.left, alvo.bottom - alvo.top, u->dc,
                       alvo.left - m.ox, alvo.top - m.oy, SRCCOPY);
            } else {
                /* Só o pedaço da imagem que cobre a área a pintar (com 1 pixel de folga para o filtro). */
                int sx0 = (int)(((int64_t)(alvo.left - m.ox) * u->l) / m.dw) - 1;
                int sy0 = (int)(((int64_t)(alvo.top - m.oy) * u->a) / m.dh) - 1;
                int sx1 = (int)(((int64_t)(alvo.right - m.ox) * u->l + m.dw - 1) / m.dw) + 1;
                int sy1 = (int)(((int64_t)(alvo.bottom - m.oy) * u->a + m.dh - 1) / m.dh) + 1;
                int dx0, dy0, dx1, dy1;
                if (sx0 < 0)
                    sx0 = 0;
                if (sy0 < 0)
                    sy0 = 0;
                if (sx1 > u->l)
                    sx1 = u->l;
                if (sy1 > u->a)
                    sy1 = u->a;
                dx0 = m.ox + (int)(((int64_t)sx0 * m.dw) / u->l);
                dy0 = m.oy + (int)(((int64_t)sy0 * m.dh) / u->a);
                dx1 = m.ox + (int)(((int64_t)sx1 * m.dw) / u->l);
                dy1 = m.oy + (int)(((int64_t)sy1 * m.dh) / u->a);
                if (sx1 > sx0 && sy1 > sy0 && dx1 > dx0 && dy1 > dy0) {
                    SetStretchBltMode(dc, HALFTONE);
                    SetBrushOrgEx(dc, 0, 0, NULL);
                    StretchBlt(dc, dx0, dy0, dx1 - dx0, dy1 - dy0, u->dc, sx0, sy0, sx1 - sx0, sy1 - sy0, SRCCOPY);
                }
            }
        }
    }
    if (u->mostrar_aviso) {
        RECT caixa, texto;
        int bw, bh;
        HBRUSH fundo = CreateSolidBrush(RGB(40, 40, 40));
        HGDIOBJ antiga;
        aviso_geometria(sv, &caixa, &texto, &bw, &bh);
        FillRect(dc, &caixa, fundo ? fundo : preto);
        if (fundo)
            DeleteObject(fundo);
        antiga = SelectObject(dc, u->fonte);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        DrawTextW(dc, u->aviso, -1, &texto, DT_WORDBREAK | DT_CENTER | DT_NOPREFIX);
        SelectObject(dc, antiga);
    }
}

/* ======================== Mouse e teclado ======================== */

static void mouse_enviar(sessao_v *sv, int16_t roda)
{
    janela_v *u = &sv->ui;
    msg_mouse m;
    m.x = u->atual.x;
    m.y = u->atual.y;
    m.botoes = u->atual.botoes;
    m.roda = roda;
    sessao_mandar_mouse(sv, &m);
    u->enviado = u->atual;
    u->tem_enviado = 1;
    u->ultimo_mouse = GetTickCount64();
}

static void mouse_mover(sessao_v *sv, int cx, int cy)
{
    janela_v *u = &sv->ui;
    uint16_t x, y;
    uint64_t agora, passou;
    if (!cliente_para_maquina(sv, cx, cy, &x, &y, u->atual.botoes != 0))
        return;
    u->atual.x = x;
    u->atual.y = y;
    if (u->tem_enviado && u->enviado.x == x && u->enviado.y == y && u->enviado.botoes == u->atual.botoes)
        return;   /* só quando muda */
    agora = GetTickCount64();
    passou = agora - u->ultimo_mouse;
    if (passou >= MOUSE_INTERVALO_MS) {
        mouse_enviar(sv, 0);
    } else if (!u->timer_mouse) {
        /* Cedo demais: o temporizador manda o último estado (nunca se perde). */
        SetTimer(u->vista, TIMER_MOUSE, (UINT)(MOUSE_INTERVALO_MS - passou), NULL);
        u->timer_mouse = 1;
    }
}

static void mouse_botao(sessao_v *sv, int cx, int cy, uint8_t bit, int apertou)
{
    janela_v *u = &sv->ui;
    uint16_t x, y;
    if (apertou) {
        if (!cliente_para_maquina(sv, cx, cy, &x, &y, 0))
            return;   /* clique nas faixas pretas não vai para a máquina */
        u->atual.botoes |= bit;
        if (!u->capturado) {
            u->capturado = 1;
            SetCapture(u->vista);
        }
    } else {
        if (!(u->atual.botoes & bit))
            return;
        if (!cliente_para_maquina(sv, cx, cy, &x, &y, 1)) {
            x = u->atual.x;
            y = u->atual.y;
        }
        u->atual.botoes &= (uint8_t)~bit;
    }
    u->atual.x = x;
    u->atual.y = y;
    mouse_enviar(sv, 0);   /* botões vão na hora, sem esperar o intervalo */
    if (!u->atual.botoes && u->capturado) {
        u->capturado = 0;
        ReleaseCapture();
    }
}

static void mandar_tecla(sessao_v *sv, uint16_t vk, uint16_t scan, int estendida, int soltou)
{
    uint8_t t[MSG_TECLA_TAM];
    msg_tecla k;
    k.vk = vk;
    k.scan = scan;
    k.flags = (uint8_t)((soltou ? TECLA_SOLTOU : 0) | (estendida ? TECLA_ESTENDIDA : 0));
    sessao_mandar(sv, t, msg_tecla_montar(t, &k));
}

static void tecla(sessao_v *sv, UINT msg, WPARAM wp, LPARAM lp)
{
    janela_v *u = &sv->ui;
    uint16_t vk = (uint16_t)wp, scan = (uint16_t)((lp >> 16) & 0xFF);
    int estendida = (int)((lp >> 24) & 1), soltou = msg == WM_KEYUP || msg == WM_SYSKEYUP;
    if (vk == 0 || vk > 0xFE || vk == VK_PACKET || vk == VK_PROCESSKEY || vk == VK_LWIN || vk == VK_RWIN)
        return;
    if (soltou && vk == VK_SNAPSHOT && !(u->teclas[vk] & 0x8000))
        mandar_tecla(sv, vk, scan, estendida, 0);   /* Print Screen só chega solta: manda apertar antes */
    mandar_tecla(sv, vk, scan, estendida, soltou);
    u->teclas[vk] = soltou ? 0 : (uint16_t)(0x8000 | (estendida ? 0x4000 : 0) | scan);
}

/* Solta na máquina tudo o que ficou apertado (perdeu o foco, Só ver, desconectou). */
static void soltar_tudo(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    for (int vk = 0; vk < 256; vk++) {
        if (u->teclas[vk] & 0x8000) {
            if (sv->estado == EST_CONECTADO)
                mandar_tecla(sv, (uint16_t)vk, u->teclas[vk] & 0xFF, (u->teclas[vk] & 0x4000) != 0, 1);
            u->teclas[vk] = 0;
        }
    }
    if (u->atual.botoes) {
        u->atual.botoes = 0;
        if (sv->estado == EST_CONECTADO)
            mouse_enviar(sv, 0);
    }
    if (u->capturado) {
        u->capturado = 0;
        ReleaseCapture();
    }
}

/* ======================== Arquivos soltos ======================== */

static void soltar_arquivos(sessao_v *sv, HDROP h)
{
    POINT p = {0, 0};
    UINT n = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0), lidos = 0;
    wchar_t **caminhos = n ? calloc(n, sizeof(*caminhos)) : NULL;
    uint16_t x = 0, y = 0;
    lista_pc *l;
    int demais = 0, r;
    uint32_t pulados = 0;
    wchar_t t[300], qt[64];
    HCURSOR antes;

    DragQueryPoint(h, &p);   /* ponto em coordenadas da vista */
    for (UINT i = 0; caminhos && i < n; i++) {
        UINT len = DragQueryFileW(h, i, NULL, 0);
        caminhos[lidos] = malloc(((size_t)len + 1) * sizeof(wchar_t));
        if (caminhos[lidos] && DragQueryFileW(h, i, caminhos[lidos], len + 1))
            lidos++;
        else
            free(caminhos[lidos]);
    }
    DragFinish(h);
    if (sv->estado != EST_CONECTADO || sv->fechando) {
        sessao_janela_texto(sv, L"Conecte-se à máquina para copiar arquivos para ela.");
    } else {
        cliente_para_maquina(sv, p.x, p.y, &x, &y, 1);
        antes = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
        l = lista_montar(caminhos, lidos, &demais, &pulados);
        SetCursor(antes);
        if (!l) {
            if (demais)
                utf8_copiar(t, 300, BCF_TEXTO_ARQUIVOS_DEMAIS);
            else if (pulados)
                wcscpy(t, L"Esses arquivos não podem ser copiados (nome longo demais ou não permitido).");
            else
                wcscpy(t, L"Nenhum arquivo para copiar.");
            sessao_janela_texto(sv, t);
            MessageBeep(MB_ICONWARNING);
        } else {
            r = sessao_soltar(sv, l, x, y);
            if (r == BCF_OK) {
                quantidade_texto(qt, 64, l->topo_arquivos, l->topo_pastas);
                if (pulados)
                    formatar(t, 300, L"Copiando %ls para a máquina… (%u ficaram de fora: nome não permitido)", qt,
                             pulados);
                else
                    formatar(t, 300, L"Copiando %ls para a máquina…", qt);
                sessao_janela_texto(sv, t);
            } else if (r == BCF_ERRO) {
                sessao_janela_texto(sv, L"Espere a cópia de arquivos anterior terminar.");
                MessageBeep(MB_ICONWARNING);
            } else {
                utf8_copiar(t, 300, bcf_texto_erro(r));
                sessao_janela_texto(sv, t);
            }
            lista_soltar(l);
        }
    }
    for (UINT i = 0; i < lidos; i++)
        free(caminhos[i]);
    free(caminhos);
}

/* ======================== Conexão, queda, reconexão ======================== */

static void tentar_com_senha(sessao_v *sv, const wchar_t *aviso);

/* A pessoa clicou em Reconectar. */
static void reconectar(sessao_v *sv)
{
    wchar_t t[200];
    if (sv->linha_leitora || sv->fechando)
        return;
    sv->ui.senha_auto = 0;   /* a pessoa pediu: a senha pode voltar a ser pedida sozinha uma vez */
    if (k_tentar(sv->ip)) {
        if (sessao_conectar(sv, NULL, 0, 0) == BCF_OK) {
            formatar(t, 200, L"Reconectando a %ls…", sv->nome);
            aviso_mostrar(sv, t, 0);
            barra_estado(sv);
        }
        return;
    }
    tentar_com_senha(sv, NULL);
}

/* Pede a senha e conecta de novo; sem janela (primeira conexão), Cancelar libera a sessão. */
static void tentar_com_senha(sessao_v *sv, const wchar_t *aviso)
{
    janela_v *u = &sv->ui;
    wchar_t maquina[120], t[300];
    char *s8 = NULL;
    size_t n8 = 0;
    int lembrar = 0, ok;
    maquina_rotulo(maquina, 120, sv->nome, sv->endereco);
    sv->ocupada++;
    ok = pedir_senha(u->janela ? u->janela : g_janela, maquina, aviso, &s8, &n8, &lembrar);
    sv->ocupada--;
    if (ok && !sv->fechando) {
        if (sessao_conectar(sv, s8, n8, lembrar) == BCF_OK) {   /* a senha passa a ser da sessão */
            formatar(t, 300, u->janela ? L"Reconectando a %ls…" : L"Conectando a %ls…", sv->nome);
            if (u->janela) {
                aviso_mostrar(sv, t, 0);
                barra_estado(sv);
            } else {
                principal_situacao(t);
            }
            return;
        }
        mensagem(u->janela ? u->janela : g_janela, TEXTO_SEM_LINHA, MB_ICONERROR);   /* CreateThread falhou */
    } else if (ok && s8) {
        crypto_wipe(s8, n8);   /* digitou, mas a sessão já estava fechando */
        free(s8);
    }
    if (u->janela) {
        formatar(t, 300, L"Desconectado de %ls.", sv->nome);
        aviso_mostrar(sv, t, 1);
        barra_estado(sv);
    } else {
        principal_situacao(L"");
        sessao_talvez_liberar(sv);
    }
}

static HMENU menu_criar(void)
{
    HMENU m = CreateMenu(), maq = CreatePopupMenu(), ver = CreatePopupMenu();
    if (!m || !maq || !ver) {
        if (m)
            DestroyMenu(m);
        if (maq)
            DestroyMenu(maq);
        if (ver)
            DestroyMenu(ver);
        return NULL;
    }
    AppendMenuW(maq, MF_STRING, IDM_CAD, L"Abrir o Gerenciador de Tarefas da máquina");
    AppendMenuW(maq, MF_STRING, IDM_ATUALIZAR, L"Atualizar a tela");
    AppendMenuW(maq, MF_SEPARATOR, 0, NULL);
    AppendMenuW(maq, MF_STRING, IDM_CANCELAR_ENVIO, L"Cancelar a cópia de arquivos");
    AppendMenuW(maq, MF_SEPARATOR, 0, NULL);
    AppendMenuW(maq, MF_STRING, IDM_DESCONECTAR, L"Desconectar");
    AppendMenuW(ver, MF_STRING, IDM_AJUSTAR, L"Ajustar à janela");
    AppendMenuW(ver, MF_STRING, IDM_REAL, L"Tamanho real");
    AppendMenuW(ver, MF_SEPARATOR, 0, NULL);
    AppendMenuW(ver, MF_STRING, IDM_SO_VER, L"Só ver (sem mouse e teclado)");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)maq, L"&Máquina");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)ver, L"&Ver");
    return m;
}

/* Cria a janela da sessão com a tela da máquina em tamanho real, se couber, senão reduzida. 0 ou -1. */
static int janela_criar(sessao_v *sv, int l, int a)
{
    janela_v *u = &sv->ui;
    DWORD estilo = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    MONITORINFO mi;
    RECT r;
    UINT dpi = dpi_janela(g_janela);
    int barra = px(24, dpi), extra_w, extra_h, cw = l, ch = a, maxw, maxh, w, h;
    HMENU menu = menu_criar();

    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(g_janela, MONITOR_DEFAULTTONEAREST), &mi))
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    SetRect(&r, 0, 0, 100, 100);
    AdjustWindowRectEx(&r, estilo, TRUE, 0);
    extra_w = (r.right - r.left) - 100;
    extra_h = (r.bottom - r.top) - 100 + barra;
    maxw = (mi.rcWork.right - mi.rcWork.left) * 95 / 100 - extra_w;
    maxh = (mi.rcWork.bottom - mi.rcWork.top) * 95 / 100 - extra_h;
    if (maxw < 200)
        maxw = 200;
    if (maxh < 150)
        maxh = 150;
    if (cw > maxw || ch > maxh) {
        if ((int64_t)maxw * a <= (int64_t)maxh * l) {
            cw = maxw;
            ch = MulDiv(a, maxw, l);
        } else {
            ch = maxh;
            cw = MulDiv(l, maxh, a);
        }
    }
    w = cw + extra_w;
    h = ch + extra_h;
    u->dpi = dpi;
    u->janela = CreateWindowExW(0, CLASSE_SESSAO, TITULO_PROGRAMA, estilo,
                                mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2,
                                mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2, w, h, NULL, menu, g_inst,
                                sv);
    if (!u->janela) {
        if (menu)
            DestroyMenu(menu);
        return -1;
    }
    u->menu = menu;
    titulo_atualizar(sv);
    ShowWindow(u->janela, SW_SHOWNORMAL);
    SetForegroundWindow(u->janela);
    return 0;
}

static void conectou(sessao_v *sv, const evento_v *e)
{
    janela_v *u = &sv->ui;
    if (e->texto && e->texto[0]) {
        wcsncpy(sv->nome, e->texto, sizeof(sv->nome) / sizeof(sv->nome[0]) - 1);
        sv->nome[sizeof(sv->nome) / sizeof(sv->nome[0]) - 1] = 0;
    }
    sv->estado = EST_CONECTADO;
    u->sem_entrada = !(e->flags & BEM_VINDO_ACEITA_ENTRADA);
    memset(u->teclas, 0, sizeof(u->teclas));
    memset(&u->atual, 0, sizeof(u->atual));
    u->tem_enviado = 0;
    u->roda_resto = 0;
    u->pedir_inteira = 0;
    u->senha_auto = 0;
    principal_situacao(L"");
    if (!u->janela) {
        if (janela_criar(sv, e->largura, e->altura) != 0) {
            mensagem(g_janela, L"Não foi possível abrir a janela da máquina.", MB_ICONERROR);
            sessao_fechar(sv);
            return;
        }
    } else {
        aviso_esconder(sv);
        titulo_atualizar(sv);
    }
    barra_estado(sv);
    if (u->sem_entrada)
        sessao_janela_texto(sv, L"Esta máquina só permite ver a tela (sem mouse e teclado).");
    else
        sessao_janela_texto(sv, L"Dica: Ctrl+C e Ctrl+V copiam texto e arquivos entre o PC e a máquina; arquivos "
                                L"arrastados para cá vão para a pasta embaixo do mouse.");
    /* O que já estava copiado no PC vai para a máquina, como se tivesse acabado de ser copiado. */
    area_sessao_conectou(sv);
}

static void envio_fim(sessao_v *sv, const evento_v *e)
{
    wchar_t resumo[64], t[300], situ[64];
    const wchar_t *texto = (e->texto && e->texto[0]) ? e->texto : NULL;
    lista_resumo(resumo, 64, e->arquivos, e->pastas);
    if (e->codigo == TRANSF_FEITO) {
        if (e->motivo == TRANSF_MOTIVO_SOLTAR) {
            if (!texto || wcscmp(texto, L"Área de Trabalho") == 0)
                formatar(t, 300, L"%ls para a Área de Trabalho da máquina", resumo);
            else
                formatar(t, 300, L"%ls para a pasta \"%ls\" da máquina", resumo, texto);
        } else {
            formatar(t, 300, L"%ls para a máquina", resumo);
        }
        MessageBeep(MB_OK);
    } else {
        utf8_copiar(situ, 64, bcf_texto_transf(e->codigo));
        formatar(t, 300, L"Não foi possível copiar os arquivos para a máquina: %ls", texto ? texto : situ);
        MessageBeep(MB_ICONWARNING);
    }
    sessao_janela_texto(sv, t);
    if (sv->ui.janela && GetForegroundWindow() != sv->ui.janela)
        FlashWindow(sv->ui.janela, TRUE);
}

static void andamento_mostrar(sessao_v *sv, const andamento_v *a)
{
    wchar_t t[200], f[32], tot[32];
    sv->ui.andam = *a;
    if (a->env_ativo) {
        if (a->env_total > 0) {
            unsigned pct = (unsigned)(a->env_feito * 100 / a->env_total);
            formatar_bytes(f, 32, a->env_feito);
            formatar_bytes(tot, 32, a->env_total);
            formatar(t, 200, L"Copiando arquivos para a máquina… %u%% (%ls de %ls)", pct, f, tot);
        } else {
            wcscpy(t, L"Copiando arquivos para a máquina…");
        }
        sessao_janela_texto(sv, t);
    }
    if (a->rec_ativo)
        area_colar_andamento(sv, a->rec_feito, a->rec_total);
}

static void tratar_fim(sessao_v *sv, const evento_v *e)
{
    janela_v *u = &sv->ui;
    wchar_t t[400];
    if (sv->linha_leitora) {
        WaitForSingleObject(sv->linha_leitora, INFINITE);   /* a linha já está saindo: volta logo */
        CloseHandle(sv->linha_leitora);
        sv->linha_leitora = NULL;
    }
    sv->estado = EST_DESCONECTADO;
    area_sessao_acabou(sv);
    if (u->vista) {
        KillTimer(u->vista, TIMER_MOUSE);
        KillTimer(u->vista, TIMER_PEDIR);
    }
    u->timer_mouse = 0;
    u->pedido_atrasado = 0;
    soltar_tudo(sv);
    memset(&u->andam, 0, sizeof(u->andam));
    if (!u->janela)
        principal_situacao(L"");
    barra_estado(sv);
    if (sv->fechando) {
        sessao_talvez_liberar(sv);
        return;
    }
    if (e->entrou) {
        if (u->janela) {
            formatar(t, 400, L"A conexão com %ls caiu.", sv->nome);
            aviso_mostrar(sv, t, 1);
            sessao_janela_texto(sv, L"");
            if (GetForegroundWindow() != u->janela)
                FlashWindow(u->janela, TRUE);
        } else {
            sessao_talvez_liberar(sv);
        }
        return;
    }
    /* A tentativa de conectar falhou. */
    if (e->pedir_senha == 1) {
        /* Tentou com uma K lembrada que não serve para esta máquina (sal que ainda não tinha visto): pede a senha
         * como se a pessoa tivesse acabado de clicar em Conectar. Não volta a acontecer na tentativa seguinte, que
         * já vai com a senha digitada. */
        tentar_com_senha(sv, NULL);
        return;
    }
    if ((e->pedir_senha || e->codigo == BCF_ERRO_SENHA) && u->senha_auto < 1) {
        /* A janela da senha volta sozinha só uma vez seguida: um agente falso (ou alguém no meio) que responde
         * FE FF FF FF, ou que muda o sal, não faz ela voltar sem fim (cada senha digitada daria a ele mais um ENTRAR
         * para testar senhas fora da rede). Depois disso, só quando a pessoa pedir (Conectar ou Reconectar). */
        u->senha_auto++;
        tentar_com_senha(sv, e->pedir_senha ? L"A senha desta máquina foi trocada. Digite a senha nova."
                                            : L"Senha incorreta. Tente de novo.");
        return;
    }
    if (u->janela) {
        formatar(t, 400, L"Não foi possível reconectar a %ls.\n%ls", sv->nome,
                 e->texto ? e->texto : L"Não foi possível conectar à máquina");
        aviso_mostrar(sv, t, 1);
    } else {
        wchar_t maquina[120];
        maquina_rotulo(maquina, 120, sv->nome, sv->endereco);
        formatar(t, 400, L"Não foi possível conectar a %ls.\n\n%ls", maquina,
                 e->texto ? e->texto : L"Não foi possível conectar à máquina");
        sv->ocupada++;
        mensagem(g_janela, t, MB_ICONWARNING);
        sv->ocupada--;
        sessao_talvez_liberar(sv);
    }
}

void sessao_processar(uint32_t id)
{
    sessao_v *sv = sessao_achar(id);
    evento_v *eventos, *e, *fim = NULL;
    andamento_v andam;
    int tela_nova = 0;
    wchar_t t[200];
    if (!sv)
        return;
    eventos = sessao_tirar_eventos(sv, &tela_nova, &andam);
    sv->ocupada++;
    for (e = eventos; e; e = e->prox) {
        switch (e->tipo) {
        case EV_CONECTOU:
            conectou(sv, e);
            break;
        case EV_AVISO:
            formatar(t, 200, L"Aviso da máquina: %ls", e->texto ? e->texto : L"");
            sessao_janela_texto(sv, t);
            break;
        case EV_AREA_TEXTO:
            area_texto_recebido(sv, e->texto);
            break;
        case EV_AREA_ARQUIVOS:
            area_arquivos_recebidos(sv, e->id, e->quantidade, e->total);
            break;
        case EV_COLAR_FIM:
            area_colar_fim(sv, e->id, e->codigo, e->texto);
            break;
        case EV_ENVIO_INICIO:
            sessao_janela_texto(sv, L"Copiando arquivos para a máquina…");
            break;
        case EV_ENVIO_FIM:
            envio_fim(sv, e);
            break;
        case EV_FIM:
            fim = e;   /* sempre o último */
            break;
        default:
            break;
        }
    }
    if (tela_nova && sv->estado == EST_CONECTADO)
        tela_chegou(sv);
    andamento_mostrar(sv, &andam);
    sv->ocupada--;
    if (fim)
        tratar_fim(sv, fim);   /* pode liberar a sessão: nada de sv depois daqui */
    evento_liberar(eventos);
}

void sessao_janela_fechar(sessao_v *sv)
{
    if (sv->ui.janela)
        DestroyWindow(sv->ui.janela);
    else
        sessao_fechar(sv);
}

/* ======================== Procedimentos de janela ======================== */

static void layout(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    RECT c, b;
    int hb = 0;
    if (!u->janela)
        return;
    GetClientRect(u->janela, &c);
    if (u->barra) {
        SendMessageW(u->barra, WM_SIZE, 0, 0);
        GetWindowRect(u->barra, &b);
        hb = b.bottom - b.top;
    }
    if (u->vista)
        MoveWindow(u->vista, 0, 0, c.right, c.bottom - hb > 0 ? c.bottom - hb : 0, TRUE);
}

static void fonte_trocar(sessao_v *sv)
{
    janela_v *u = &sv->ui;
    HFONT nova = fonte_sistema(u->dpi);
    if (!nova)
        return;
    fonte_aplicar(u->janela, nova);
    if (u->fonte)
        DeleteObject(u->fonte);
    u->fonte = nova;
    barra_partes(sv);
}

static void menu_atualizar(sessao_v *sv, HMENU m)
{
    janela_v *u = &sv->ui;
    UINT ligado = sv->estado == EST_CONECTADO ? MF_ENABLED : MF_GRAYED;
    EnableMenuItem(m, IDM_CAD, MF_BYCOMMAND | (controlando(sv) ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(m, IDM_ATUALIZAR, MF_BYCOMMAND | ligado);
    EnableMenuItem(m, IDM_CANCELAR_ENVIO, MF_BYCOMMAND | (u->andam.env_ativo ? MF_ENABLED : MF_GRAYED));
    CheckMenuRadioItem(m, IDM_AJUSTAR, IDM_REAL, u->ajustar ? IDM_AJUSTAR : IDM_REAL, MF_BYCOMMAND);
    CheckMenuItem(m, IDM_SO_VER, MF_BYCOMMAND | ((u->so_ver || u->sem_entrada) ? MF_CHECKED : MF_UNCHECKED));
    EnableMenuItem(m, IDM_SO_VER, MF_BYCOMMAND | (u->sem_entrada ? MF_GRAYED : MF_ENABLED));
}

static void comando(sessao_v *sv, int id)
{
    janela_v *u = &sv->ui;
    uint8_t t[MSG_SIMPLES_TAM];
    switch (id) {
    case IDM_CAD:
        if (controlando(sv))
            sessao_mandar(sv, t, msg_simples_montar(t, MSG_CTRL_ALT_DEL));
        break;
    case IDM_ATUALIZAR:
        u->pedir_inteira = 1;   /* o próximo pedido (logo depois da próxima TELA) é da tela inteira */
        break;
    case IDM_CANCELAR_ENVIO:
        if (sessao_cancelar_envio(sv))
            sessao_janela_texto(sv, L"Cópia de arquivos cancelada.");
        break;
    case IDM_DESCONECTAR:
        PostMessageW(u->janela, WM_CLOSE, 0, 0);
        break;
    case IDM_AJUSTAR:
    case IDM_REAL:
        u->ajustar = id == IDM_AJUSTAR;
        vista_ajustar(sv);
        aviso_posicionar(sv);
        InvalidateRect(u->vista, NULL, FALSE);
        break;
    case IDM_SO_VER:
        if (u->sem_entrada)
            break;
        if (!u->so_ver)
            soltar_tudo(sv);
        u->so_ver = !u->so_ver;
        barra_estado(sv);
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK sessao_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    sessao_v *sv = da_janela(h);
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(h, msg, wp, lp);
    }
    case WM_CREATE: {
        janela_v *u = &sv->ui;
        u->janela = h;
        u->dpi = dpi_janela(h);
        u->fonte = fonte_sistema(u->dpi);
        u->barra = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, h,
                                   (HMENU)(INT_PTR)ID_BARRA, g_inst, NULL);
        u->vista = CreateWindowExW(0, CLASSE_VISTA, NULL,
                                   WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_HSCROLL | WS_VSCROLL, 0, 0, 0, 0, h,
                                   (HMENU)(INT_PTR)ID_VISTA, g_inst, sv);
        if (!u->vista)
            return -1;
        u->bt_reconectar = CreateWindowExW(0, L"BUTTON", L"Reconectar", WS_CHILD | BS_DEFPUSHBUTTON, 0, 0, 0, 0,
                                           u->vista, (HMENU)(INT_PTR)ID_RECONECTAR, g_inst, NULL);
        u->bt_fechar = CreateWindowExW(0, L"BUTTON", L"Fechar", WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, u->vista,
                                       (HMENU)(INT_PTR)ID_FECHAR, g_inst, NULL);
        fonte_aplicar(h, u->fonte);
        barra_partes(sv);
        DragAcceptFiles(u->vista, TRUE);
        /* Aberto como administrador, o Windows (UIPI) barra as mensagens do arrastar vindas do Explorador, que não é
         * elevado: deixa passar só estas (0x0049 = WM_COPYGLOBALDATA). Sem efeito (e sem erro) fora disso. */
        ChangeWindowMessageFilterEx(u->vista, WM_DROPFILES, MSGFLT_ALLOW, NULL);
        ChangeWindowMessageFilterEx(u->vista, WM_COPYDATA, MSGFLT_ALLOW, NULL);
        ChangeWindowMessageFilterEx(u->vista, 0x0049, MSGFLT_ALLOW, NULL);
        layout(sv);
        vista_ajustar(sv);
        return 0;
    }
    case WM_SIZE:
        if (sv)
            layout(sv);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        UINT dpi = sv ? sv->ui.dpi : 96;
        mm->ptMinTrackSize.x = px(360, dpi ? dpi : 96);
        mm->ptMinTrackSize.y = px(260, dpi ? dpi : 96);
        return 0;
    }
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        sv->ui.dpi = HIWORD(wp);
        fonte_trocar(sv);
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout(sv);
        aviso_posicionar(sv);
        return 0;
    }
    case WM_SETFOCUS:
        if (sv && sv->ui.vista)
            SetFocus(sv->ui.vista);
        return 0;
    case WM_INITMENUPOPUP:
        if (sv)
            menu_atualizar(sv, (HMENU)wp);
        return 0;
    case WM_COMMAND:
        if (sv && HIWORD(wp) == 0 && lp == 0)
            comando(sv, LOWORD(wp));
        return 0;
    case WM_CLOSE:
        if (sv) {
            const wchar_t *pergunta = NULL;
            if (area_colando_de(sv))
                pergunta = L"Os arquivos desta máquina ainda estão sendo copiados para o PC. Desconectar mesmo assim?";
            else if (sv->ui.andam.env_ativo)
                pergunta = L"Uma cópia de arquivos para a máquina ainda está em andamento. Desconectar mesmo assim?";
            if (pergunta && !perguntar(h, pergunta))
                return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (sv) {
            soltar_tudo(sv);
            if (sv->linha_leitora)
                sessao_fechar(sv);   /* manda TCHAU; as linhas terminam sozinhas */
        }
        return 0;
    case WM_NCDESTROY:
        if (sv) {
            janela_v *u = &sv->ui;
            dib_liberar(u);
            if (u->fonte)
                DeleteObject(u->fonte);
            u->fonte = NULL;
            u->janela = u->vista = u->barra = u->bt_reconectar = u->bt_fechar = NULL;
            u->menu = NULL;
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            sessao_talvez_liberar(sv);
        }
        return DefWindowProcW(h, msg, wp, lp);
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static LRESULT CALLBACK vista_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    sessao_v *sv = da_janela(h);
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(h, msg, wp, lp);
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        return DefWindowProcW(h, msg, wp, lp);
    default:
        break;
    }
    if (!sv)
        return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (dc)
            vista_pintar(sv, dc, &ps.rcPaint);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        vista_ajustar(sv);
        aviso_posicionar(sv);
        return 0;
    case WM_HSCROLL:
    case WM_VSCROLL:
        vista_rolar(sv, msg == WM_HSCROLL ? SB_HORZ : SB_VERT, LOWORD(wp), px(32, sv->ui.dpi));
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_RECONECTAR)
            reconectar(sv);
        else if (LOWORD(wp) == ID_FECHAR && sv->ui.janela)
            PostMessageW(sv->ui.janela, WM_CLOSE, 0, 0);
        return 0;
    case WM_MOUSEACTIVATE:
        SetFocus(h);
        return MA_ACTIVATE;
    case WM_MOUSEMOVE:
        if (controlando(sv))
            mouse_mover(sv, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP: {
        uint8_t bit = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP)   ? MOUSE_ESQUERDO
                      : (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? MOUSE_DIREITO
                                                                       : MOUSE_MEIO;
        int apertou = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN;
        if (apertou && GetFocus() != h)
            SetFocus(h);
        if (controlando(sv))
            mouse_botao(sv, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), bit, apertou);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p;
        int k;
        p.x = GET_X_LPARAM(lp);
        p.y = GET_Y_LPARAM(lp);
        ScreenToClient(h, &p);
        if (controlando(sv)) {
            janela_v *u = &sv->ui;
            uint16_t x, y;
            if (cliente_para_maquina(sv, p.x, p.y, &x, &y, 1)) {
                u->atual.x = x;
                u->atual.y = y;
            }
            u->roda_resto += GET_WHEEL_DELTA_WPARAM(wp);
            k = u->roda_resto / WHEEL_DELTA;   /* só múltiplos de 120; o resto fica para a próxima */
            if (k > 270)
                k = 270;
            if (k < -270)
                k = -270;
            if (k != 0) {
                u->roda_resto -= k * WHEEL_DELTA;
                mouse_enviar(sv, (int16_t)(k * WHEEL_DELTA));
            }
        } else if (!sv->ui.ajustar) {
            int passos = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
            for (int i = 0; i < (passos < 0 ? -passos : passos); i++)
                vista_rolar(sv, SB_VERT, passos < 0 ? SB_LINEDOWN : SB_LINEUP, px(64, sv->ui.dpi));
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (sv->ui.capturado && (HWND)lp != h) {
            sv->ui.capturado = 0;   /* outra janela tomou o mouse: solta os botões na máquina */
            if (sv->ui.atual.botoes && sv->estado == EST_CONECTADO) {
                sv->ui.atual.botoes = 0;
                mouse_enviar(sv, 0);
            }
        }
        return 0;
    case WM_TIMER:
        if (wp == TIMER_MOUSE) {
            janela_v *u = &sv->ui;
            KillTimer(h, TIMER_MOUSE);
            u->timer_mouse = 0;
            if (controlando(sv) && (!u->tem_enviado || u->atual.x != u->enviado.x || u->atual.y != u->enviado.y
                                    || u->atual.botoes != u->enviado.botoes))
                mouse_enviar(sv, 0);
        } else if (wp == TIMER_PEDIR) {
            KillTimer(h, TIMER_PEDIR);
            sv->ui.pedido_atrasado = 0;
            if (sv->estado == EST_CONECTADO && !sv->fechando)
                pedir_tela(sv);
        }
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        if (controlando(sv)) {
            tecla(sv, msg, wp, lp);
            return 0;   /* nem o Alt nem o F10 abrem o menu desta janela */
        }
        break;
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
        if (controlando(sv))
            return 0;
        break;
    case WM_KILLFOCUS:
        soltar_tudo(sv);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS | DLGC_WANTTAB;
    case WM_DROPFILES:
        soltar_arquivos(sv, (HDROP)wp);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
