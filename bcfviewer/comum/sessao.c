/*
 * sessao.c - aperto de mão e quadros cifrados.
 */
#include <stdlib.h>
#include <string.h>

#include "../terceiros/monocypher/monocypher.h"
#include "aleatorio.h"
#include "bytes.h"
#include "sessao.h"

/* Etapas do aperto de mão. */
#define ETAPA_NADA     0
#define ETAPA_OLA      1  /* agente: OLÁ lido */
#define ETAPA_DESAFIO  2  /* viewer: DESAFIO com situação 0 lido (dh e th prontos) */
#define ETAPA_ENTRADA  3  /* chaves prontas, falta a entrada (ENTRAR / BEM-VINDO) */
#define ETAPA_SESSAO   4  /* entrou: mensagens liberadas */
#define ETAPA_FIM      5  /* respondeu situação != 0: só resta fechar */

static const char ROTULO_CHAVES[] = "BCFV chaves v1";  /* 14 bytes, sem o zero */

#define CONTADOR_LIMITE ((uint64_t)1 << 63)

void sessao_resumo(const uint8_t *ola, size_t n_ola, const uint8_t *desafio, size_t n_desafio, uint8_t th[64])
{
    crypto_blake2b_ctx c;
    crypto_blake2b_init(&c, 64);
    crypto_blake2b_update(&c, ola, n_ola);
    crypto_blake2b_update(&c, desafio, n_desafio);
    crypto_blake2b_final(&c, th);
}

void sessao_calcular_chaves(const uint8_t k[32], const uint8_t dh[32], const uint8_t th[64], uint8_t k_va[32],
                            uint8_t k_av[32])
{
    crypto_blake2b_ctx c;
    uint8_t chaves[64];
    crypto_blake2b_keyed_init(&c, 64, k, 32);
    crypto_blake2b_update(&c, (const uint8_t *)ROTULO_CHAVES, sizeof(ROTULO_CHAVES) - 1);
    crypto_blake2b_update(&c, dh, 32);
    crypto_blake2b_update(&c, th, 64);
    crypto_blake2b_final(&c, chaves);
    memcpy(k_va, chaves, 32);
    memcpy(k_av, chaves + 32, 32);
    crypto_wipe(chaves, sizeof(chaves));
    crypto_wipe(&c, sizeof(c));
}

static int tudo_zero(const uint8_t *p, size_t n)
{
    uint8_t a = 0;
    for (size_t i = 0; i < n; i++)
        a |= p[i];
    return a == 0;
}

static int falhar(sessao *s, int r)
{
    s->quebrada = 1;
    /* Depois da entrada dh e th já estão zerados (e uma linha pode estar mandando enquanto outra recebe). */
    if (s->etapa != ETAPA_SESSAO) {
        crypto_wipe(s->dh, sizeof(s->dh));
        crypto_wipe(s->th, sizeof(s->th));
    }
    return r;
}

static int enviar(sessao *s, const uint8_t *p, size_t n)
{
    if (n > 0 && s->io.enviar(s->io.ctx, p, n) != 0)
        return falhar(s, BCF_ERRO_REDE);
    return BCF_OK;
}

static int receber(sessao *s, uint8_t *p, size_t n)
{
    if (n > 0 && s->io.receber(s->io.ctx, p, n) != 0)
        return falhar(s, BCF_ERRO_REDE);
    return BCF_OK;
}

static void nonce_do_contador(uint8_t nonce[24], uint64_t contador)
{
    memset(nonce, 0, 24);
    gravar_u64(nonce, contador);
}

/* ======================== Quadros ======================== */

static int enviar_quadro(sessao *s, uint8_t *quadro, size_t n_texto)
{
    uint8_t nonce[24];
    uint32_t L;
    if (s->quebrada || s->cont_env >= CONTADOR_LIMITE || n_texto < 1 || n_texto > QUADRO_TEXTO_MAX)
        return BCF_ERRO;
    L = (uint32_t)(16u + n_texto);
    gravar_u32(quadro, L);
    nonce_do_contador(nonce, s->cont_env);
    crypto_aead_lock(quadro + QUADRO_CABECALHO, quadro + 4, s->chave_env, nonce, quadro, 4,
                     quadro + QUADRO_CABECALHO, n_texto);
    s->cont_env++;
    return enviar(s, quadro, QUADRO_CABECALHO + n_texto);
}

/* Recebe um quadro. *mac_ruim = 1 quando o problema foi só a decifragem (o agente conta como senha errada). */
static int receber_quadro(sessao *s, size_t max_texto, const uint8_t **texto, size_t *n_texto, int *mac_ruim)
{
    uint8_t cab[4], nonce[24];
    uint32_t L;
    int r;

    *mac_ruim = 0;
    if (s->quebrada || s->cont_rec >= CONTADOR_LIMITE)
        return BCF_ERRO;
    if (max_texto > QUADRO_TEXTO_MAX)
        max_texto = QUADRO_TEXTO_MAX;
    r = receber(s, cab, 4);
    if (r != BCF_OK)
        return r;
    L = ler_u32(cab);
    if (s->papel == SESSAO_VIEWER && s->cont_rec == 0 && L == QUADRO_SENHA_ERRADA)
        return falhar(s, BCF_ERRO_SENHA);
    if (L < QUADRO_L_MIN || L > QUADRO_L_MAX || (size_t)(L - 16u) > max_texto)
        return falhar(s, BCF_ERRO_PROTOCOLO);
    if (s->cap < L) {
        if (s->buf) {
            crypto_wipe(s->buf, s->cap);
            free(s->buf);
        }
        s->cap = L < 256u ? 256u : L;
        s->buf = malloc(s->cap);
        if (!s->buf) {
            s->cap = 0;
            return falhar(s, BCF_ERRO_MEMORIA);
        }
    }
    r = receber(s, s->buf, L);
    if (r != BCF_OK)
        return r;
    nonce_do_contador(nonce, s->cont_rec);
    if (crypto_aead_unlock(s->buf + 16, s->buf, s->chave_rec, nonce, cab, 4, s->buf + 16, L - 16u) != 0) {
        *mac_ruim = 1;
        return falhar(s, BCF_ERRO_PROTOCOLO);
    }
    s->cont_rec++;
    *texto = s->buf + 16;
    *n_texto = L - 16u;
    return BCF_OK;
}

int quadro_enviar(sessao *s, uint8_t *quadro, size_t n_texto)
{
    if (!s || !quadro || s->etapa != ETAPA_SESSAO)
        return BCF_ERRO;
    return enviar_quadro(s, quadro, n_texto);
}

int quadro_enviar_copia(sessao *s, const uint8_t *texto, size_t n_texto)
{
    uint8_t pequeno[QUADRO_CABECALHO + 256];
    uint8_t *q = pequeno;
    int r;
    if (!s || !texto || n_texto < 1 || n_texto > QUADRO_TEXTO_MAX)
        return BCF_ERRO;
    if (n_texto > 256) {
        q = malloc(QUADRO_CABECALHO + n_texto);
        if (!q)
            return BCF_ERRO_MEMORIA;
    }
    memcpy(q + QUADRO_CABECALHO, texto, n_texto);
    r = quadro_enviar(s, q, n_texto);
    if (q != pequeno)
        free(q);
    return r;
}

int quadro_receber(sessao *s, size_t max_texto, const uint8_t **texto, size_t *n_texto)
{
    int mac_ruim;
    if (!s || !texto || !n_texto || s->etapa != ETAPA_SESSAO)
        return BCF_ERRO;
    return receber_quadro(s, max_texto, texto, n_texto, &mac_ruim);
}

void sessao_limpar(sessao *s)
{
    if (!s)
        return;
    if (s->buf) {
        crypto_wipe(s->buf, s->cap);
        free(s->buf);
    }
    crypto_wipe(s, sizeof(*s));
}

/* ======================== Viewer ======================== */

int sessao_viewer_iniciar(sessao *s, const bcf_io *io, msg_desafio *d)
{
    uint8_t segredo[32], e_v[32], n_v[16];
    size_t tam_nome;
    int r;

    if (!s || !io || !io->enviar || !io->receber || !d)
        return BCF_ERRO;
    memset(s, 0, sizeof(*s));
    memset(d, 0, sizeof(*d));
    s->io = *io;
    s->papel = SESSAO_VIEWER;

    if (aleatorio(segredo, sizeof(segredo)) != BCF_OK || aleatorio(n_v, sizeof(n_v)) != BCF_OK) {
        crypto_wipe(segredo, sizeof(segredo));
        return falhar(s, BCF_ERRO);
    }
    crypto_x25519_public_key(e_v, segredo);
    msg_ola_montar(s->ola, e_v, n_v);
    r = enviar(s, s->ola, MSG_OLA_TAM);
    if (r == BCF_OK)
        r = receber(s, s->desafio, 6);  /* marca, versão, situação */
    if (r != BCF_OK)
        goto fim;
    if (memcmp(s->desafio, "BCFV", 4) != 0) {
        r = falhar(s, BCF_ERRO_PROTOCOLO);
        goto fim;
    }
    if (s->desafio[4] != BCF_VERSAO) {
        /* Outra versão: o resto pode ter outro formato; não lê mais. */
        r = msg_desafio_ler(s->desafio, 6, d);
        s->etapa = ETAPA_FIM;
        goto fim;
    }
    r = receber(s, s->desafio + 6, MSG_DESAFIO_FIXO - 6);
    if (r != BCF_OK)
        goto fim;
    tam_nome = s->desafio[MSG_DESAFIO_FIXO - 1];
    if (tam_nome > BCF_TEXTO_MAX) {
        r = falhar(s, BCF_ERRO_PROTOCOLO);
        goto fim;
    }
    r = receber(s, s->desafio + MSG_DESAFIO_FIXO, tam_nome);
    if (r != BCF_OK)
        goto fim;
    s->n_desafio = MSG_DESAFIO_FIXO + tam_nome;
    if (msg_desafio_ler(s->desafio, s->n_desafio, d) != BCF_OK) {
        r = falhar(s, BCF_ERRO_PROTOCOLO);
        goto fim;
    }
    if (d->situacao != SITUACAO_PODE_ENTRAR) {
        s->etapa = ETAPA_FIM;
        goto fim;
    }
    crypto_x25519(s->dh, segredo, d->e_a);
    if (tudo_zero(s->dh, sizeof(s->dh))) {
        r = falhar(s, BCF_ERRO_PROTOCOLO);
        goto fim;
    }
    sessao_resumo(s->ola, MSG_OLA_TAM, s->desafio, s->n_desafio, s->th);
    s->etapa = ETAPA_DESAFIO;
fim:
    crypto_wipe(segredo, sizeof(segredo));
    return r;
}

int sessao_viewer_entrar(sessao *s, const uint8_t k[32], msg_bem_vindo *bv)
{
    uint8_t q[QUADRO_CABECALHO + MSG_ENTRAR_TAM];
    const uint8_t *t;
    size_t n;
    int r, mac_ruim;

    if (!s || !k || !bv || s->papel != SESSAO_VIEWER || s->etapa != ETAPA_DESAFIO || s->quebrada)
        return BCF_ERRO;
    sessao_calcular_chaves(k, s->dh, s->th, s->chave_env, s->chave_rec);
    crypto_wipe(s->dh, sizeof(s->dh));
    crypto_wipe(s->th, sizeof(s->th));
    s->etapa = ETAPA_ENTRADA;

    msg_entrar_montar(q + QUADRO_CABECALHO);
    r = enviar_quadro(s, q, MSG_ENTRAR_TAM);
    if (r != BCF_OK)
        return r;
    /* BEM-VINDO tem até 73 bytes; folga para bytes a mais de versões futuras. */
    r = receber_quadro(s, 4096, &t, &n, &mac_ruim);
    if (r != BCF_OK)
        return r;
    if (msg_bem_vindo_ler(t, n, bv) != BCF_OK)
        return falhar(s, BCF_ERRO_PROTOCOLO);
    s->etapa = ETAPA_SESSAO;
    return BCF_OK;
}

/* ======================== Agente ======================== */

int sessao_agente_ler_ola(sessao *s, const bcf_io *io)
{
    uint8_t e_v[32];
    int r;
    if (!s || !io || !io->enviar || !io->receber)
        return BCF_ERRO;
    memset(s, 0, sizeof(*s));
    s->io = *io;
    s->papel = SESSAO_AGENTE;

    r = receber(s, s->ola, 6);
    if (r != BCF_OK)
        return r;
    r = msg_ola_ler(s->ola, 6, e_v);
    if (r == BCF_ERRO_VERSAO) {
        s->versao_outra = 1;
        s->etapa = ETAPA_OLA;
        return r;
    }
    /* Com 6 bytes, msg_ola_ler só pode dar marca/papel errados (PROTOCOLO) ou "tamanho" (falta o resto). */
    if (memcmp(s->ola, "BCFV", 4) != 0 || s->ola[5] != 1)
        return falhar(s, BCF_ERRO_PROTOCOLO);
    r = receber(s, s->ola + 6, MSG_OLA_TAM - 6);
    if (r != BCF_OK)
        return r;
    if (msg_ola_ler(s->ola, MSG_OLA_TAM, e_v) != BCF_OK)
        return falhar(s, BCF_ERRO_PROTOCOLO);
    s->etapa = ETAPA_OLA;
    return BCF_OK;
}

int sessao_agente_responder(sessao *s, int situacao, const senha_dados *senha, const char *nome)
{
    msg_desafio d;
    uint8_t segredo[32];
    size_t n_nome;
    int r;

    if (!s || s->papel != SESSAO_AGENTE || s->etapa != ETAPA_OLA || s->quebrada || situacao < SITUACAO_PODE_ENTRAR
        || situacao > SITUACAO_OCUPADA)
        return BCF_ERRO;
    if (s->versao_outra && situacao == SITUACAO_PODE_ENTRAR)
        return BCF_ERRO;
    memset(&d, 0, sizeof(d));
    d.situacao = situacao;
    n_nome = nome ? strlen(nome) : 0;
    n_nome = utf8_cortar(nome, n_nome, BCF_TEXTO_MAX);
    if (n_nome)
        memcpy(d.nome, nome, n_nome);
    d.nome[n_nome] = 0;

    if (situacao != SITUACAO_PODE_ENTRAR) {
        s->n_desafio = msg_desafio_montar(s->desafio, &d);
        s->etapa = ETAPA_FIM;
        return enviar(s, s->desafio, s->n_desafio);
    }

    if (!senha || !senha_parametros_validos(senha->nb_blocks, senha->nb_passes))
        return BCF_ERRO;
    d.nb_blocks = senha->nb_blocks;
    d.nb_passes = senha->nb_passes;
    memcpy(d.sal, senha->sal, 16);
    if (aleatorio(segredo, sizeof(segredo)) != BCF_OK || aleatorio(d.n_a, sizeof(d.n_a)) != BCF_OK) {
        crypto_wipe(segredo, sizeof(segredo));
        return falhar(s, BCF_ERRO);
    }
    crypto_x25519_public_key(d.e_a, segredo);
    crypto_x25519(s->dh, segredo, s->ola + 6);
    crypto_wipe(segredo, sizeof(segredo));
    if (tudo_zero(s->dh, sizeof(s->dh)))
        return falhar(s, BCF_ERRO_PROTOCOLO);  /* nada foi mandado */

    s->n_desafio = msg_desafio_montar(s->desafio, &d);
    sessao_resumo(s->ola, MSG_OLA_TAM, s->desafio, s->n_desafio, s->th);
    /* O agente recebe com k_va e manda com k_av. */
    sessao_calcular_chaves(senha->k, s->dh, s->th, s->chave_rec, s->chave_env);
    crypto_wipe(s->dh, sizeof(s->dh));
    crypto_wipe(s->th, sizeof(s->th));
    s->etapa = ETAPA_ENTRADA;
    r = enviar(s, s->desafio, s->n_desafio);
    return r;
}

int sessao_agente_conferir_entrada(sessao *s)
{
    const uint8_t *t;
    size_t n;
    int r, mac_ruim;
    if (!s || s->papel != SESSAO_AGENTE || s->etapa != ETAPA_ENTRADA || s->quebrada)
        return BCF_ERRO;
    r = receber_quadro(s, 64, &t, &n, &mac_ruim);
    if (r != BCF_OK)
        return mac_ruim ? BCF_ERRO_SENHA : r;
    if (!msg_entrar_conferir(t, n))
        return falhar(s, BCF_ERRO_SENHA);
    s->etapa = ETAPA_SESSAO;
    return BCF_OK;
}

int sessao_agente_recusar(sessao *s)
{
    uint8_t fe[4];
    if (!s || s->papel != SESSAO_AGENTE)
        return BCF_ERRO;
    gravar_u32(fe, QUADRO_SENHA_ERRADA);
    if (s->io.enviar(s->io.ctx, fe, 4) != 0)
        return BCF_ERRO_REDE;
    return BCF_OK;
}
