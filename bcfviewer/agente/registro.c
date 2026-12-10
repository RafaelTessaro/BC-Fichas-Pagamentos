/*
 * registro.c - registro curto em dados\agente.log (até 256 KB; passou disso, o atual vira agente.log.1 e recomeça)
 * e conversões de texto.
 *
 * Só entram fatos (início, conexões, entradas, senhas erradas, fim de sessão, arquivos): nunca a senha nem chaves.
 */
#include "agente.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../comum/bytes.h"

#define REGISTRO_MAX (256u * 1024u)

static CRITICAL_SECTION g_trava;
static int g_iniciado;
static wchar_t g_caminho[1100];
static wchar_t g_caminho_velho[1104];  /* agente.log.1 */
static HANDLE g_saida = INVALID_HANDLE_VALUE;

size_t texto_utf8(const wchar_t *w, char *saida, size_t cap)
{
    int n;
    size_t tam;
    if (!saida || cap == 0)
        return 0;
    saida[0] = 0;
    if (!w || !w[0])
        return 0;
    n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0)
        return 0;
    if ((size_t)n <= cap) {
        WideCharToMultiByte(CP_UTF8, 0, w, -1, saida, n, NULL, NULL);
        return (size_t)n - 1;
    }
    /* Não cabe: converte para um buffer próprio e corta sem partir caractere. */
    {
        char *t = malloc((size_t)n);
        if (!t)
            return 0;
        WideCharToMultiByte(CP_UTF8, 0, w, -1, t, n, NULL, NULL);
        tam = utf8_cortar(t, (size_t)n - 1, cap - 1);
        memcpy(saida, t, tam);
        saida[tam] = 0;
        free(t);
    }
    return tam;
}

wchar_t *texto_utf16(const char *s, size_t n)
{
    int nw = 0;
    wchar_t *w;
    if (n > 0x7FFFFFFFu)
        return NULL;
    if (n > 0) {
        nw = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, NULL, 0);
        if (nw <= 0)
            return NULL;
    }
    w = malloc(((size_t)nw + 1) * sizeof(wchar_t));
    if (!w)
        return NULL;
    if (nw > 0)
        MultiByteToWideChar(CP_UTF8, 0, s, (int)n, w, nw);
    w[nw] = 0;
    return w;
}

void saida_escrever(HANDLE saida, const char *utf8)
{
    DWORD modo, escritos;
    size_t n;
    if (saida == INVALID_HANDLE_VALUE || saida == NULL || !utf8)
        return;
    n = strlen(utf8);
    if (n == 0 || n > 0x7FFFFFFFu)
        return;
    if (GetConsoleMode(saida, &modo)) {
        /* Console de verdade: em UTF-16, para os acentos aparecerem certos. */
        wchar_t *w = texto_utf16(utf8, n);
        if (w) {
            WriteConsoleW(saida, w, (DWORD)wcslen(w), &escritos, NULL);
            free(w);
        }
        return;
    }
    WriteFile(saida, utf8, (DWORD)n, &escritos, NULL);
}

void registro_iniciar(const wchar_t *caminho, HANDLE saida)
{
    if (!g_iniciado) {
        InitializeCriticalSection(&g_trava);
        g_iniciado = 1;
    }
    g_caminho[0] = 0;
    g_caminho_velho[0] = 0;
    if (caminho && wcslen(caminho) < sizeof(g_caminho) / sizeof(g_caminho[0])) {
        wcscpy(g_caminho, caminho);
        wcscpy(g_caminho_velho, caminho);
        wcscat(g_caminho_velho, L".1");
    }
    g_saida = saida;
}

static void gravar_no_arquivo(const char *linha, size_t n)
{
    LARGE_INTEGER tam;
    DWORD escritos;
    HANDLE h;
    if (!g_caminho[0])
        return;
    h = CreateFileW(g_caminho, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSizeEx(h, &tam) && tam.QuadPart + (LONGLONG)n > (LONGLONG)REGISTRO_MAX) {
        /* Passou de 256 KB: o atual vira agente.log.1 (o anterior a ele sai) e recomeça do zero. Assim encher o
         * registro de propósito não apaga na hora as senhas erradas de pouco antes. */
        CloseHandle(h);
        MoveFileExW(g_caminho, g_caminho_velho, MOVEFILE_REPLACE_EXISTING);
        h = CreateFileW(g_caminho, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE)
            return;
    }
    WriteFile(h, linha, (DWORD)n, &escritos, NULL);
    CloseHandle(h);
}

/* Tira do fim um caractere UTF-8 incompleto (quando vsnprintf cortou no meio dele). */
static size_t sem_caractere_partido(const char *s, size_t n)
{
    size_t i = n, falta;
    uint8_t c;
    while (i > 0 && (((const uint8_t *)s)[i - 1] & 0xC0) == 0x80)
        i--;
    if (i == 0)
        return n;
    c = ((const uint8_t *)s)[i - 1];
    falta = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    return n - (i - 1) < falta ? i - 1 : n;
}

void registro(const char *formato, ...)
{
    char linha[640];
    SYSTEMTIME t;
    va_list ap;
    int n, m;
    if (!g_iniciado)
        return;
    GetLocalTime(&t);
    n = snprintf(linha, sizeof(linha), "%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour,
                 t.wMinute, t.wSecond);
    if (n < 0)
        return;
    va_start(ap, formato);
    m = vsnprintf(linha + n, sizeof(linha) - (size_t)n - 2, formato, ap);
    va_end(ap);
    if (m < 0)
        m = 0;
    n += m;
    if ((size_t)n > sizeof(linha) - 3) {
        /* vsnprintf cortou: o que ficou tem sizeof - 3 bytes; não deixa caractere partido no fim. */
        n = (int)sem_caractere_partido(linha, sizeof(linha) - 3);
    }
    linha[n++] = '\r';
    linha[n++] = '\n';
    linha[n] = 0;
    EnterCriticalSection(&g_trava);
    gravar_no_arquivo(linha, (size_t)n);
    saida_escrever(g_saida, linha);
    LeaveCriticalSection(&g_trava);
}
