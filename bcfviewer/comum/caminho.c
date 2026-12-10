/*
 * caminho.c - regras de caminho da seção 6 do PROTOCOLO.md.
 */
#include <stdio.h>
#include <string.h>

#include "bytes.h"
#include "caminho.h"

static int letra_igual(uint8_t a, char b)
{
    if (a >= 'a' && a <= 'z')
        a = (uint8_t)(a - 'a' + 'A');
    return a == (uint8_t)b;
}

static int base_igual(const uint8_t *p, size_t n, const char *nome)
{
    size_t k = strlen(nome);
    if (n != k)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!letra_igual(p[i], nome[i]))
            return 0;
    return 1;
}

/* Nome reservado do Windows, com ou sem extensão (o que vem antes do primeiro ponto, sem os espaços do fim). */
static int reservado(const uint8_t *p, size_t n)
{
    static const char *const nomes[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    size_t b = 0;
    while (b < n && p[b] != '.')
        b++;
    while (b > 0 && p[b - 1] == ' ')
        b--;
    for (size_t i = 0; i < sizeof(nomes) / sizeof(nomes[0]); i++)
        if (base_igual(p, b, nomes[i]))
            return 1;
    if (b >= 4 && (base_igual(p, 3, "COM") || base_igual(p, 3, "LPT"))) {
        /* COM0-COM9, LPT0-LPT9 */
        if (b == 4 && p[3] >= '0' && p[3] <= '9')
            return 1;
        /* COM¹ COM² COM³ LPT¹ LPT² LPT³ (UTF-8: C2 B9, C2 B2, C2 B3) */
        if (b == 5 && p[3] == 0xC2 && (p[4] == 0xB9 || p[4] == 0xB2 || p[4] == 0xB3))
            return 1;
    }
    return 0;
}

int caminho_relativo_valido(const char *utf8, size_t n)
{
    const uint8_t *s = (const uint8_t *)utf8;
    size_t inicio = 0;
    unsigned partes = 0;

    if (!utf8 || n == 0 || n > CAMINHO_MAX || !utf8_valido(s, n))
        return 0;
    /* Absoluto ou com letra de unidade ("C:", que também cai na regra do ':'). */
    if (s[0] == '/' || (n >= 2 && s[1] == ':'))
        return 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c < 0x20 || c == 0x7F)
            return 0;
        /* Controles C1 (U+0080-U+009F): C2 80 .. C2 9F. O UTF-8 já foi validado, então s[i + 1] existe. */
        if (c == 0xC2 && s[i + 1] >= 0x80 && s[i + 1] <= 0x9F)
            return 0;
        /* Controles de direção do texto (com U+202E, "fatura<U+202E>fdp.exe" aparece como "faturaexe.pdf"):
         * U+200E e U+200F (E2 80 8E/8F), U+202A-U+202E (E2 80 AA-AE) e U+2066-U+2069 (E2 81 A6-A9). Com E2 válido
         * vêm sempre mais 2 bytes. */
        if (c == 0xE2
            && ((s[i + 1] == 0x80 && (s[i + 2] == 0x8E || s[i + 2] == 0x8F || (s[i + 2] >= 0xAA && s[i + 2] <= 0xAE)))
                || (s[i + 1] == 0x81 && s[i + 2] >= 0xA6 && s[i + 2] <= 0xA9)))
            return 0;
        switch (c) {
        case '<': case '>': case ':': case '"': case '\\': case '|': case '?': case '*':
            return 0;
        default:
            break;
        }
    }
    for (size_t i = 0; i <= n; i++) {
        size_t tam;
        if (i < n && s[i] != '/')
            continue;
        tam = i - inicio;
        if (tam == 0 || tam > CAMINHO_PARTE_MAX || ++partes > CAMINHO_PARTES_MAX)
            return 0;
        /* Termina em ponto ou espaço (isso também recusa "." e ".."). */
        if (s[i - 1] == '.' || s[i - 1] == ' ')
            return 0;
        if (reservado(s + inicio, tam))
            return 0;
        inicio = i + 1;
    }
    return 1;
}

int caminho_nome_alternativo(const char *nome, int pasta, unsigned numero, char *saida, size_t cap)
{
    size_t n, base;
    const char *ponto = NULL;
    int r;
    if (!nome || !saida || cap == 0 || numero < 2)
        return BCF_ERRO;
    n = strlen(nome);
    if (!pasta)
        ponto = strrchr(nome, '.');
    base = (ponto && ponto != nome) ? (size_t)(ponto - nome) : n;
    if (base > 0x7FFFFFFF)
        return BCF_ERRO;
    r = snprintf(saida, cap, "%.*s (%u)%s", (int)base, nome, numero, nome + base);
    if (r < 0 || (size_t)r >= cap || (size_t)r > CAMINHO_PARTE_MAX) {
        saida[0] = 0;
        return BCF_ERRO;
    }
    return BCF_OK;
}
