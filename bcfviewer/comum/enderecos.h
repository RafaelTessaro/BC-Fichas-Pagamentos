/*
 * enderecos.h - endereços IPv4 da rede interna.
 *
 * Endereços são uint32_t na ORDEM DO COMPUTADOR: a.b.c.d = (a << 24) | (b << 16) | (c << 8) | d
 * (no Winsock: ntohl(sin_addr.s_addr); rede_win.h já faz a troca).
 */
#ifndef BCF_ENDERECOS_H
#define BCF_ENDERECOS_H

#include "bcf.h"

#define ENDERECO_TEXTO_MAX 16  /* "255.255.255.255" + zero */

/* 1 se o endereço é interno: 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, 169.254.0.0/16 ou 127.0.0.0/8. */
int endereco_interno(uint32_t ip);

/*
 * Lê "a.b.c.d" (decimal, 1 a 3 dígitos por parte, cada uma até 255; espaços nas pontas são aceitos).
 * BCF_OK ou BCF_ERRO (nada mais é aceito: nem nome, nem porta, nem octal/hexadecimal).
 */
int endereco_ler(const char *texto, uint32_t *ip);

/* Escreve "a.b.c.d" com zero no fim. */
void endereco_texto(uint32_t ip, char saida[ENDERECO_TEXTO_MAX]);

/* Endereço de broadcast da placa: ip | máscara invertida (prefixo 0..32; 32 devolve o próprio ip). */
uint32_t endereco_broadcast(uint32_t ip, unsigned prefixo);

#endif
