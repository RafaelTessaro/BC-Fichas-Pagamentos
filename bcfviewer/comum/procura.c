/*
 * procura.c - pacotes UDP da procura na rede.
 */
#include <string.h>

#include "bytes.h"
#include "procura.h"

size_t procura_pedido_montar(uint8_t saida[PROCURA_PEDIDO_TAM], const uint8_t n[8])
{
    memcpy(saida, "BCFV?", 5);
    saida[5] = BCF_VERSAO;
    memcpy(saida + 6, n, 8);
    return PROCURA_PEDIDO_TAM;
}

int procura_pedido_ler(const uint8_t *p, size_t tam, uint8_t n[8])
{
    if (!p || tam != PROCURA_PEDIDO_TAM || memcmp(p, "BCFV?", 5) != 0 || p[5] != BCF_VERSAO)
        return BCF_ERRO_PROTOCOLO;
    memcpy(n, p + 6, 8);
    return BCF_OK;
}

size_t procura_resposta_montar(uint8_t saida[PROCURA_RESPOSTA_MAX], const uint8_t n[8], uint16_t porta, int ocupada,
                               const char *nome)
{
    memcpy(saida, "BCFV!", 5);
    saida[5] = BCF_VERSAO;
    memcpy(saida + 6, n, 8);
    gravar_u16(saida + 14, porta);
    saida[16] = ocupada ? 1 : 0;
    return 17 + gravar_texto(saida + 17, nome);
}

int procura_resposta_ler(const uint8_t *p, size_t tam, const uint8_t n_esperado[8], procura_maquina *m)
{
    size_t tam_nome;
    if (!p || !m || tam < PROCURA_RESPOSTA_MIN || tam > PROCURA_RESPOSTA_MAX || memcmp(p, "BCFV!", 5) != 0
        || p[5] != BCF_VERSAO || memcmp(p + 6, n_esperado, 8) != 0)
        return BCF_ERRO_PROTOCOLO;
    tam_nome = p[17];
    if (tam_nome > BCF_TEXTO_MAX || tam != 18 + tam_nome || ler_u16(p + 14) == 0)
        return BCF_ERRO_PROTOCOLO;
    m->porta = ler_u16(p + 14);
    m->ocupada = p[16] != 0;
    memcpy(m->nome, p + 18, tam_nome);
    m->nome[tam_nome] = 0;
    return BCF_OK;
}
