/*
 * caminho.h - regras de caminho da seção 6 do PROTOCOLO.md (usadas pelos dois lados antes de criar qualquer
 * arquivo) e o nome alternativo "nome (2).ext" para quando o destino já existe.
 */
#ifndef BCF_CAMINHO_H
#define BCF_CAMINHO_H

#include "bcf.h"

/*
 * 1 se o caminho (UTF-8, n bytes, sem precisar de zero no fim) é aceito, senão 0. Recusa: vazio; mais de 1024
 * bytes; UTF-8 inválido; absoluto ('/' no início) ou com letra de unidade; mais de 32 partes; parte vazia ("a//b",
 * '/' no fim) ou com mais de 255 bytes; parte "." ou ".."; caractere de controle (U+0000-U+001F, U+007F-U+009F);
 * controle de direção do texto (U+200E, U+200F, U+202A-U+202E, U+2066-U+2069); qualquer um de < > : " \ | ? *;
 * parte que termina em ponto ou espaço; nome reservado do Windows (CON, PRN, AUX, NUL, COM0-COM9, LPT0-LPT9,
 * COM¹²³, LPT¹²³, CONIN$, CONOUT$), com ou sem extensão, sem diferença de maiúsculas.
 */
int caminho_relativo_valido(const char *utf8, size_t n);

/*
 * Nome alternativo para quando já existe um item com o mesmo nome no destino: "nome (2).ext", "nome (3).ext"...
 * (numero >= 2). Pasta ou nome sem extensão: "nome (2)". A extensão é o que vem depois do último ponto, se esse
 * ponto não for o primeiro caractere. 'nome' é uma parte só (sem '/'). Escreve em 'saida' (cap bytes, com zero no
 * fim). BCF_OK ou BCF_ERRO (não cabe, ou o resultado passaria de 255 bytes).
 */
int caminho_nome_alternativo(const char *nome, int pasta, unsigned numero, char *saida, size_t cap);

#endif
