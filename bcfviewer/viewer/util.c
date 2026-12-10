/*
 * util.c - utilidades do viewer: UTF-8/UTF-16, textos, DPI, fonte do sistema e mensagens.
 */
#include "viewer.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ======================== Textos ======================== */

wchar_t *utf8_para_utf16(const char *s, size_t n)
{
    wchar_t *w;
    int m = 0;
    if (!s || n > 0x7FFFFFF0u)
        n = 0;
    if (n > 0) {
        m = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, NULL, 0);
        if (m <= 0)
            m = 0;
    }
    w = malloc(((size_t)m + 1) * sizeof(wchar_t));
    if (!w)
        return NULL;
    if (m > 0)
        m = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, w, m);
    w[m > 0 ? m : 0] = 0;
    return w;
}

char *utf16_para_utf8(const wchar_t *w, size_t n, size_t *n8)
{
    char *s;
    int m = 0;
    if (!w || n > 0x1FFFFFF0u)
        n = 0;
    if (n > 0) {
        m = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, NULL, 0, NULL, NULL);
        if (m <= 0)
            m = 0;
    }
    s = malloc((size_t)m + 1);
    if (!s)
        return NULL;
    if (m > 0)
        m = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, s, m, NULL, NULL);
    if (m < 0)
        m = 0;
    s[m] = 0;
    if (n8)
        *n8 = (size_t)m;
    return s;
}

void utf8_copiar(wchar_t *destino, size_t cap, const char *s)
{
    wchar_t *w;
    size_t n;
    if (!destino || cap == 0)
        return;
    destino[0] = 0;
    if (!s)
        return;
    w = utf8_para_utf16(s, strlen(s));
    if (!w)
        return;
    n = wcslen(w);
    if (n >= cap)
        n = cap - 1;
    /* Não deixa metade de um par substituto no fim. */
    if (n > 0 && w[n - 1] >= 0xD800 && w[n - 1] <= 0xDBFF)
        n--;
    memcpy(destino, w, n * sizeof(wchar_t));
    destino[n] = 0;
    free(w);
}

void utf16_copiar(char *destino, size_t cap, const wchar_t *w)
{
    size_t n8 = 0, n;
    char *s;
    if (!destino || cap == 0)
        return;
    destino[0] = 0;
    if (!w)
        return;
    s = utf16_para_utf8(w, wcslen(w), &n8);
    if (!s)
        return;
    n = utf8_cortar(s, n8, cap - 1);
    memcpy(destino, s, n);
    destino[n] = 0;
    free(s);
}

void formatar(wchar_t *s, size_t cap, const wchar_t *formato, ...)
{
    va_list ap;
    if (!s || cap == 0)
        return;
    va_start(ap, formato);
    _vsnwprintf(s, cap, formato, ap);
    va_end(ap);
    s[cap - 1] = 0;
}

void formatar_bytes(wchar_t *s, size_t cap, uint64_t n)
{
    static const wchar_t *unidades[] = {L"KB", L"MB", L"GB"};
    uint64_t base = 1024;
    int u = 0;
    if (n < 1024) {
        formatar(s, cap, n == 1 ? L"%u byte" : L"%u bytes", (unsigned)n);
        return;
    }
    while (u < 2 && n >= base * 1024) {
        base *= 1024;
        u++;
    }
    {
        uint64_t dez = (n * 10 + base / 2) / base;   /* uma casa decimal, arredondada */
        formatar(s, cap, L"%u,%u %ls", (unsigned)(dez / 10), (unsigned)(dez % 10), unidades[u]);
    }
}

void maquina_rotulo(wchar_t *s, size_t cap, const wchar_t *nome, const wchar_t *endereco)
{
    if (!nome || !nome[0] || wcscmp(nome, endereco) == 0)
        formatar(s, cap, L"%ls", endereco);
    else
        formatar(s, cap, L"%ls (%ls)", nome, endereco);
}

/* ======================== DPI e fonte ======================== */

typedef UINT(WINAPI *dpi_janela_t)(HWND);
typedef BOOL(WINAPI *spi_dpi_t)(UINT, UINT, PVOID, UINT, UINT);

/* GetProcAddress devolve FARPROC; passar por void (*)(void) evita o aviso de tipo de função incompatível. */
static void (*procurar_funcao(const wchar_t *dll, const char *nome))(void)
{
    HMODULE m = GetModuleHandleW(dll);
    if (!m)
        return NULL;
    return (void (*)(void))GetProcAddress(m, nome);
}

UINT dpi_sistema(void)
{
    static UINT dpi = 0;
    if (!dpi) {
        HDC dc = GetDC(NULL);
        dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSY) : 96;
        if (dc)
            ReleaseDC(NULL, dc);
        if (dpi < 48)
            dpi = 96;
    }
    return dpi;
}

UINT dpi_janela(HWND h)
{
    static int procurado = 0;
    static dpi_janela_t f = NULL;
    if (!procurado) {
        f = (dpi_janela_t)procurar_funcao(L"user32.dll", "GetDpiForWindow");   /* Windows 10 1607 ou mais novo */
        procurado = 1;
    }
    if (f && h) {
        UINT d = f(h);
        if (d >= 48)
            return d;
    }
    return dpi_sistema();
}

int px(int valor, UINT dpi)
{
    return MulDiv(valor, (int)dpi, 96);
}

HFONT fonte_sistema(UINT dpi)
{
    static int procurado = 0;
    static spi_dpi_t f = NULL;
    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (!procurado) {
        f = (spi_dpi_t)procurar_funcao(L"user32.dll", "SystemParametersInfoForDpi");
        procurado = 1;
    }
    if (f && f(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi)) {
        return CreateFontIndirectW(&ncm.lfMessageFont);
    }
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        LOGFONTW lf;
        memset(&lf, 0, sizeof(lf));
        lf.lfHeight = -px(12, dpi);
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy(lf.lfFaceName, L"Segoe UI");
        return CreateFontIndirectW(&lf);
    }
    /* A métrica vem no DPI do sistema: ajusta para o DPI do monitor da janela. */
    ncm.lfMessageFont.lfHeight = MulDiv(ncm.lfMessageFont.lfHeight, (int)dpi, (int)dpi_sistema());
    return CreateFontIndirectW(&ncm.lfMessageFont);
}

static BOOL CALLBACK por_fonte(HWND filho, LPARAM fonte)
{
    SendMessageW(filho, WM_SETFONT, (WPARAM)fonte, TRUE);
    return TRUE;
}

void fonte_aplicar(HWND pai, HFONT fonte)
{
    EnumChildWindows(pai, por_fonte, (LPARAM)fonte);
}

/* ======================== Mensagens ======================== */

void mensagem(HWND dono, const wchar_t *texto, UINT icone)
{
    MessageBoxW(dono, texto, TITULO_PROGRAMA, MB_OK | icone);
}

void mensagem8(HWND dono, const char *texto_utf8, UINT icone)
{
    wchar_t t[512];
    utf8_copiar(t, 512, texto_utf8);
    mensagem(dono, t, icone);
}

int perguntar(HWND dono, const wchar_t *texto)
{
    return MessageBoxW(dono, texto, TITULO_PROGRAMA, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

void centralizar(HWND h, HWND sobre)
{
    RECT r, a;
    MONITORINFO mi;
    HMONITOR mon;
    POINT p;
    int x, y, w, ht;
    GetWindowRect(h, &r);
    w = r.right - r.left;
    ht = r.bottom - r.top;
    if (sobre && IsWindowVisible(sobre) && !IsIconic(sobre)) {
        GetWindowRect(sobre, &a);
        mon = MonitorFromWindow(sobre, MONITOR_DEFAULTTONEAREST);
    } else {
        GetCursorPos(&p);
        mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
        a.left = a.top = a.right = a.bottom = 0;
    }
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi))
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    if (a.right <= a.left)
        a = mi.rcWork;
    x = a.left + ((a.right - a.left) - w) / 2;
    y = a.top + ((a.bottom - a.top) - ht) / 2;
    if (x + w > mi.rcWork.right)
        x = mi.rcWork.right - w;
    if (y + ht > mi.rcWork.bottom)
        y = mi.rcWork.bottom - ht;
    if (x < mi.rcWork.left)
        x = mi.rcWork.left;
    if (y < mi.rcWork.top)
        y = mi.rcWork.top;
    SetWindowPos(h, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
