/*
 * procura.h - pacotes UDP da procura na rede (porta 5960).
 *
 * Viewer: aleatorio(n, 8); procura_pedido_montar(p, n); manda para 255.255.255.255 e para o broadcast de cada
 *   placa (rede_broadcasts); junta as respostas por 1,5 s com procura_resposta_ler(..., n, &m), ignorando as de
 *   endereço repetido e as de endereço que não seja interno.
 * Agente: ao receber um pacote de endereço interno, procura_pedido_ler; se BCF_OK, responde só para a origem com
 *   procura_resposta_montar (porta TCP, ocupado, nome da máquina).
 */
#ifndef BCF_PROCURA_H
#define BCF_PROCURA_H

#include "bcf.h"

#define PROCURA_PEDIDO_TAM    14   /* "BCFV?", versão, n[8] */
#define PROCURA_RESPOSTA_MIN  18   /* "BCFV!", versão, n[8], porta u16, ocupado u8, nome (1 + 0) */
#define PROCURA_RESPOSTA_MAX  81   /* nome com 63 bytes */

typedef struct procura_maquina {
    uint16_t porta;                 /* porta TCP da sessão (1..65535) */
    int ocupada;                    /* 1 = já há uma sessão */
    char nome[BCF_TEXTO_MAX + 1];   /* nome da máquina (UTF-8) */
} procura_maquina;

/* Monta o pedido. Devolve 14. */
size_t procura_pedido_montar(uint8_t saida[PROCURA_PEDIDO_TAM], const uint8_t n[8]);
/* Agente: BCF_OK (n preenchido) só se o pacote tem exatamente 14 bytes, marca "BCFV?" e versão 1; senão
 * BCF_ERRO_PROTOCOLO (ignore o pacote). */
int procura_pedido_ler(const uint8_t *p, size_t tam, uint8_t n[8]);

/* Monta a resposta (nome cortado em 63 bytes sem partir caractere). Devolve o tamanho (18 a 81). */
size_t procura_resposta_montar(uint8_t saida[PROCURA_RESPOSTA_MAX], const uint8_t n[8], uint16_t porta, int ocupada,
                               const char *nome);
/* Viewer: BCF_OK só com marca "BCFV!", versão 1, o mesmo n do pedido, porta != 0, nome até 63 e tamanho exato;
 * senão BCF_ERRO_PROTOCOLO (ignore). */
int procura_resposta_ler(const uint8_t *p, size_t tam, const uint8_t n_esperado[8], procura_maquina *m);

#endif
