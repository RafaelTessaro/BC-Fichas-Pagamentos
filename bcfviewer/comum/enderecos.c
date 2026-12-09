/*
 * enderecos.c - endereços IPv4 da rede interna.
 */
#include <stdio.h>

#include "enderecos.h"

int endereco_interno(uint32_t ip)
{
    return (ip >> 24) == 10u                      /* 10.0.0.0/8 */
        || (ip & 0xFFF00000u) == 0xAC100000u      /* 172.16.0.0/12 */
        || (ip & 0xFFFF0000u) == 0xC0A80000u      /* 192.168.0.0/16 */
        || (ip & 0xFFFF0000u) == 0xA9FE0000u      /* 169.254.0.0/16 */
        || (ip >> 24) == 127u;                    /* 127.0.0.0/8 */
}

static int espaco(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int endereco_ler(const char *texto, uint32_t *ip)
{
    const char *p = texto;
    uint32_t r = 0;
    if (!texto || !ip)
        return BCF_ERRO;
    while (espaco(*p))
        p++;
    for (int parte = 0; parte < 4; parte++) {
        unsigned v = 0, digitos = 0;
        if (parte > 0) {
            if (*p != '.')
                return BCF_ERRO;
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            if (++digitos > 3)
                return BCF_ERRO;
            v = v * 10u + (unsigned)(*p - '0');
            p++;
        }
        if (digitos == 0 || v > 255u)
            return BCF_ERRO;
        r = (r << 8) | v;
    }
    while (espaco(*p))
        p++;
    if (*p != 0)
        return BCF_ERRO;
    *ip = r;
    return BCF_OK;
}

void endereco_texto(uint32_t ip, char saida[ENDERECO_TEXTO_MAX])
{
    snprintf(saida, ENDERECO_TEXTO_MAX, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 255u),
             (unsigned)((ip >> 8) & 255u), (unsigned)(ip & 255u));
}

uint32_t endereco_broadcast(uint32_t ip, unsigned prefixo)
{
    uint32_t mascara;
    if (prefixo >= 32u)
        return ip;
    mascara = prefixo == 0 ? 0u : 0xFFFFFFFFu << (32u - prefixo);
    return ip | ~mascara;
}
