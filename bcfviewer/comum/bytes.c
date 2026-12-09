/*
 * bytes.c - inteiros little-endian, leitor com limites e utilidades de UTF-8.
 */
#include <string.h>

#include "bytes.h"

uint16_t ler_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

uint32_t ler_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t ler_u64(const uint8_t *p)
{
    return (uint64_t)ler_u32(p) | ((uint64_t)ler_u32(p + 4) << 32);
}

void gravar_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

void gravar_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void gravar_u64(uint8_t *p, uint64_t v)
{
    gravar_u32(p, (uint32_t)v);
    gravar_u32(p + 4, (uint32_t)(v >> 32));
}

void leitor_iniciar(leitor *l, const uint8_t *p, size_t n)
{
    l->p = p;
    l->n = p ? n : 0;
    l->pos = 0;
    l->erro = 0;
}

size_t leitor_resto(const leitor *l)
{
    return l->n - l->pos;
}

const uint8_t *leitor_bytes(leitor *l, size_t n)
{
    const uint8_t *r;
    if (l->erro || n > l->n - l->pos) {
        l->erro = 1;
        return NULL;
    }
    r = l->p + l->pos;
    l->pos += n;
    return r;
}

uint8_t leitor_u8(leitor *l)
{
    const uint8_t *p = leitor_bytes(l, 1);
    return p ? p[0] : 0;
}

uint16_t leitor_u16(leitor *l)
{
    const uint8_t *p = leitor_bytes(l, 2);
    return p ? ler_u16(p) : 0;
}

uint32_t leitor_u32(leitor *l)
{
    const uint8_t *p = leitor_bytes(l, 4);
    return p ? ler_u32(p) : 0;
}

uint64_t leitor_u64(leitor *l)
{
    const uint8_t *p = leitor_bytes(l, 8);
    return p ? ler_u64(p) : 0;
}

void leitor_texto(leitor *l, char saida[BCF_TEXTO_MAX + 1])
{
    uint8_t n = leitor_u8(l);
    const uint8_t *p;
    saida[0] = 0;
    if (l->erro)
        return;
    if (n > BCF_TEXTO_MAX) {
        l->erro = 1;
        return;
    }
    p = leitor_bytes(l, n);
    if (!p)
        return;
    memcpy(saida, p, n);
    saida[n] = 0;
}

size_t gravar_texto(uint8_t *p, const char *texto)
{
    size_t n = texto ? strlen(texto) : 0;
    n = utf8_cortar(texto, n, BCF_TEXTO_MAX);
    p[0] = (uint8_t)n;
    if (n)
        memcpy(p + 1, texto, n);
    return 1 + n;
}

int utf8_valido(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        size_t extra;
        uint32_t cp, minimo;
        if (c < 0x80) {
            i++;
            continue;
        }
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
            cp = c & 0x1F;
            minimo = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
            cp = c & 0x0F;
            minimo = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
            cp = c & 0x07;
            minimo = 0x10000;
        } else {
            return 0;
        }
        if (extra > n - i - 1)
            return 0;
        for (size_t k = 1; k <= extra; k++) {
            uint8_t d = s[i + k];
            if ((d & 0xC0) != 0x80)
                return 0;
            cp = (cp << 6) | (d & 0x3F);
        }
        if (cp < minimo || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return 0;
        i += 1 + extra;
    }
    return 1;
}

size_t utf8_cortar(const char *s, size_t n, size_t max)
{
    size_t len;
    if (n <= max)
        return n;
    len = max;
    /* s[len] existe (len < n): recua enquanto ele for byte de continuação. */
    while (len > 0 && (((const uint8_t *)s)[len] & 0xC0) == 0x80)
        len--;
    return len;
}

size_t utf8_caracteres(const char *s, size_t n)
{
    size_t c = 0;
    for (size_t i = 0; i < n; i++)
        if ((((const uint8_t *)s)[i] & 0xC0) != 0x80)
            c++;
    return c;
}
