/*
 * tela_win.c - captura da tela (GDI), repetição do mouse e do teclado (SendInput) e o Gerenciador de Tarefas
 * (pedido CTRL_ALT_DEL do PC) no agente.
 *
 * O processo é ciente de DPI (manifesto dpiAware true/pm): GetSystemMetrics, BitBlt, SendInput e WindowFromPoint
 * trabalham em pixels de verdade da tela principal.
 */
#include "agente.h"

#include <string.h>

#include "../comum/tela.h"

void tela_tamanho(uint16_t *largura, uint16_t *altura)
{
    int l = GetSystemMetrics(SM_CXSCREEN), a = GetSystemMetrics(SM_CYSCREEN);
    if (l < 1)
        l = 1;
    if (a < 1)
        a = 1;
    if (l > TELA_MAX)
        l = TELA_MAX;
    if (a > TELA_MAX)
        a = TELA_MAX;
    *largura = (uint16_t)l;
    *altura = (uint16_t)a;
}

void captura_iniciar(captura *c)
{
    memset(c, 0, sizeof(*c));
}

void captura_liberar(captura *c)
{
    if (c->mem && c->antigo)
        SelectObject(c->mem, c->antigo);
    if (c->dib)
        DeleteObject(c->dib);
    if (c->mem)
        DeleteDC(c->mem);
    memset(c, 0, sizeof(*c));
}

/* DIB de 32 bits de cima para baixo (biHeight negativo), do tamanho da tela. */
static int preparar(captura *c, uint16_t l, uint16_t a)
{
    BITMAPINFO bi;
    void *bits = NULL;
    captura_liberar(c);
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = l;
    bi.bmiHeader.biHeight = -(LONG)a;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    c->mem = CreateCompatibleDC(NULL);
    if (!c->mem)
        return BCF_ERRO;
    c->dib = CreateDIBSection(c->mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!c->dib || !bits) {
        captura_liberar(c);
        return BCF_ERRO_MEMORIA;
    }
    c->antigo = SelectObject(c->mem, c->dib);
    c->bits = bits;
    c->largura = l;
    c->altura = a;
    return BCF_OK;
}

int captura_fazer(captura *c)
{
    uint16_t l, a;
    HDC tela;
    BOOL ok;
    tela_tamanho(&l, &a);
    if (!c->dib || l != c->largura || a != c->altura) {
        int r = preparar(c, l, a);
        if (r != BCF_OK)
            return r;
    }
    tela = GetDC(NULL);
    if (!tela)
        return BCF_ERRO;
    /* Sem CAPTUREBLT: janelas em camadas ficam de fora, mas o cursor não pisca e é bem mais leve. */
    ok = BitBlt(c->mem, 0, 0, l, a, tela, 0, 0, SRCCOPY);
    ReleaseDC(NULL, tela);
    GdiFlush();  /* os bits da DIB só valem depois de o GDI terminar */
    return ok ? BCF_OK : BCF_ERRO;
}

/* ======================== Mouse e teclado ======================== */

void entrada_iniciar(entrada *e)
{
    memset(e, 0, sizeof(*e));
}

static const struct {
    uint8_t bit;
    DWORD desce, sobe;
} BOTOES[3] = {
    {MOUSE_ESQUERDO, MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP},
    {MOUSE_DIREITO, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP},
    {MOUSE_MEIO, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP},
};

void entrada_mouse(entrada *e, const msg_mouse *m)
{
    INPUT in[5];
    UINT n = 0;
    uint16_t l, a;
    uint8_t botoes = m->botoes & (MOUSE_ESQUERDO | MOUSE_DIREITO | MOUSE_MEIO);
    tela_tamanho(&l, &a);
    memset(in, 0, sizeof(in));
    /* Posição absoluta: dx = x * 65535 / (largura - 1), o mesmo para y. */
    in[n].type = INPUT_MOUSE;
    in[n].mi.dx = tela_mouse_absoluto(m->x, l);
    in[n].mi.dy = tela_mouse_absoluto(m->y, a);
    in[n].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    n++;
    /* Botões que mudaram desde a última mensagem. */
    for (int i = 0; i < 3; i++) {
        if (!((botoes ^ e->botoes) & BOTOES[i].bit))
            continue;
        in[n].type = INPUT_MOUSE;
        in[n].mi.dwFlags = (botoes & BOTOES[i].bit) ? BOTOES[i].desce : BOTOES[i].sobe;
        n++;
    }
    if (m->roda != 0) {
        in[n].type = INPUT_MOUSE;
        in[n].mi.dwFlags = MOUSEEVENTF_WHEEL;
        in[n].mi.mouseData = (DWORD)(LONG)m->roda;
        n++;
    }
    e->botoes = botoes;
    SendInput(n, in, sizeof(INPUT));
}

static void mandar_tecla(uint16_t vk, uint16_t scan, int soltou, int estendida)
{
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = scan;
    in.ki.dwFlags = (soltou ? KEYEVENTF_KEYUP : 0) | (estendida ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof(INPUT));
}

void entrada_tecla(entrada *e, const msg_tecla *k)
{
    int soltou = (k->flags & TECLA_SOLTOU) != 0, estendida = (k->flags & TECLA_ESTENDIDA) != 0;
    mandar_tecla(k->vk, k->scan, soltou, estendida);
    if (k->vk < 256) {
        e->teclas[k->vk] = soltou ? 0 : (uint8_t)(estendida ? 3 : 1);
        e->scan[k->vk] = k->scan;
    }
}

void entrada_soltar_tudo(entrada *e)
{
    for (int vk = 0; vk < 256; vk++)
        if (e->teclas[vk])
            mandar_tecla((uint16_t)vk, e->scan[vk], 1, e->teclas[vk] == 3);
    if (e->botoes) {
        INPUT in[3];
        UINT n = 0;
        memset(in, 0, sizeof(in));
        for (int i = 0; i < 3; i++) {
            if (!(e->botoes & BOTOES[i].bit))
                continue;
            in[n].type = INPUT_MOUSE;
            in[n].mi.dwFlags = BOTOES[i].sobe;
            n++;
        }
        SendInput(n, in, sizeof(INPUT));
    }
    entrada_iniciar(e);
}

/* <system32>\taskmgr.exe; num agente de 32 bits num Windows de 64 bits, o de 64 bits (Sysnative), que é o que o
 * próprio Windows abre. 0 = certo. */
static int caminho_taskmgr(wchar_t *caminho, size_t cap)
{
    BOOL wow64 = FALSE;
    UINT n;
    if (IsWow64Process(GetCurrentProcess(), &wow64) && wow64) {
        n = GetWindowsDirectoryW(caminho, (UINT)cap);
        if (n == 0 || n + 24 >= cap)
            return -1;
        wcscpy(caminho + n, L"\\Sysnative\\taskmgr.exe");
        if (GetFileAttributesW(caminho) != INVALID_FILE_ATTRIBUTES)
            return 0;
    }
    n = GetSystemDirectoryW(caminho, (UINT)cap);
    if (n == 0 || n + 14 >= cap)
        return -1;
    wcscpy(caminho + n, L"\\taskmgr.exe");
    return 0;
}

void entrada_gerenciador(void)
{
    wchar_t caminho[MAX_PATH + 32];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    /* Caminho completo da pasta do sistema: nunca um taskmgr.exe da pasta atual ou do PATH. */
    if (caminho_taskmgr(caminho, sizeof(caminho) / sizeof(caminho[0])) != 0) {
        registro("Gerenciador de Tarefas (pedido do PC): pasta do sistema não encontrada");
        return;
    }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    /* Prioridade normal (o agente roda abaixo do normal e o filho herdaria). Com o agente elevado, ele abre sem
     * pergunta do UAC e mostra todos os programas. */
    if (!CreateProcessW(caminho, NULL, NULL, NULL, FALSE, NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi)) {
        registro("Gerenciador de Tarefas (pedido do PC): não abriu (erro %lu)", (unsigned long)GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    registro("Gerenciador de Tarefas aberto (pedido do PC)");
}
