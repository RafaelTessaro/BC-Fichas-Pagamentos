/*
 * bytes.h - inteiros little-endian, leitor com limites para dados vindos da rede e utilidades de UTF-8.
 */
#ifndef BCF_BYTES_H
#define BCF_BYTES_H

#include "bcf.h"

/* Inteiros little-endian (p não precisa estar alinhado). */
uint16_t ler_u16(const uint8_t *p);
uint32_t ler_u32(const uint8_t *p);
uint64_t ler_u64(const uint8_t *p);
void gravar_u16(uint8_t *p, uint16_t v);
void gravar_u32(uint8_t *p, uint32_t v);
void gravar_u64(uint8_t *p, uint64_t v);

/*
 * Leitor com limites: cada leitura confere se há bytes antes de ler. Ao faltar, marca 'erro' (que fica marcado) e
 * devolve 0/NULL; quem usa lê tudo e confere 'erro' uma vez no fim.
 */
typedef struct leitor {
    const uint8_t *p;
    size_t n;     /* bytes no total */
    size_t pos;   /* próximo byte a ler */
    int erro;     /* 1 = tentou ler além do fim */
} leitor;

void leitor_iniciar(leitor *l, const uint8_t *p, size_t n);
uint8_t leitor_u8(leitor *l);
uint16_t leitor_u16(leitor *l);
uint32_t leitor_u32(leitor *l);
uint64_t leitor_u64(leitor *l);
/* Ponteiro para os próximos n bytes (dentro do buffer) ou NULL se não houver n bytes. */
const uint8_t *leitor_bytes(leitor *l, size_t n);
/* Texto curto (1 byte de tamanho + até 63 bytes): copia para saida com zero no fim. Tamanho > 63 = erro. */
void leitor_texto(leitor *l, char saida[BCF_TEXTO_MAX + 1]);
/* Bytes que faltam ler. */
size_t leitor_resto(const leitor *l);

/*
 * Grava um texto curto (1 byte de tamanho + até 63 bytes). Texto maior é cortado sem partir um caractere UTF-8.
 * texto NULL = texto vazio. Devolve os bytes gravados (1 a 64).
 */
size_t gravar_texto(uint8_t *p, const char *texto);

/* 1 se os n bytes são UTF-8 válido (sem formas longas, sem substitutos D800-DFFF, até U+10FFFF), senão 0. */
int utf8_valido(const uint8_t *s, size_t n);
/* Maior tamanho <= max que não parte um caractere UTF-8 de s (s tem n bytes). */
size_t utf8_cortar(const char *s, size_t n, size_t max);
/* Quantidade de caracteres (pontos de código) em n bytes de UTF-8. */
size_t utf8_caracteres(const char *s, size_t n);

#endif
