/*
 * sessao.h - aperto de mão (OLÁ, DESAFIO, chaves, ENTRAR) e quadros cifrados (XChaCha20-Poly1305).
 *
 * A E/S vem de fora (bcf_io): no Windows, rede_canal_io (rede_win.h) com socket e tempo limite; nos testes, canos
 * em memória. Depois da entrada, UMA linha de execução pode ficar em quadro_receber enquanto outra chama
 * quadro_enviar (usam chaves, contadores e buffers separados); dois quadro_enviar ao mesmo tempo, não: se mais de
 * uma linha manda (agente: área de transferência + rede), proteja quadro_enviar com uma trava (CRITICAL_SECTION).
 *
 * Viewer:
 *   sessao_viewer_iniciar(&s, &io, &d)      manda OLÁ, lê DESAFIO (olhe d.situacao; 0 = pode entrar)
 *   senha_derivar_k(k, senha, n, d.sal, d.nb_blocks, d.nb_passes)   (ou K lembrado para (endereço, sal))
 *   sessao_viewer_entrar(&s, k, &bv)        manda ENTRAR, lê BEM-VINDO (BCF_ERRO_SENHA = "Senha incorreta")
 *   ... quadro_enviar / quadro_receber ...
 *   sessao_limpar(&s)
 *
 * Agente:
 *   sessao_agente_ler_ola(&s, &io)          BCF_ERRO_VERSAO = responda situação 3; outro erro = feche calado
 *   sessao_agente_responder(&s, situacao, &senha, nome)   (situação != 0: depois feche)
 *   sessao_agente_conferir_entrada(&s)      BCF_ERRO_SENHA: conte a falha, espere 1 s, sessao_agente_recusar, feche
 *   (o agente de verdade reserva a tentativa antes do DESAFIO e só a mantém no BCF_ERRO_SENHA: ver senha.h)
 *   monte BEM-VINDO e quadro_enviar; ... laço de mensagens ...
 *   sessao_limpar(&s)
 */
#ifndef BCF_SESSAO_H
#define BCF_SESSAO_H

#include "bcf.h"
#include "mensagens.h"
#include "senha.h"

/* Funções de E/S. Cada uma devolve 0 se mandou/recebeu exatamente n bytes, ou -1 (erro, conexão fechada ou tempo
 * esgotado). receber só volta quando tiver os n bytes (ou falhar). */
typedef struct bcf_io {
    int (*enviar)(void *ctx, const uint8_t *dados, size_t n);
    int (*receber)(void *ctx, uint8_t *dados, size_t n);
    void *ctx;
} bcf_io;

#define SESSAO_VIEWER 1
#define SESSAO_AGENTE 2

typedef struct sessao {
    bcf_io io;
    int papel;                      /* SESSAO_VIEWER ou SESSAO_AGENTE */
    int etapa;                      /* onde o aperto de mão está (uso interno) */
    int versao_outra;               /* agente: OLÁ de outra versão (só pode responder situação 3) */
    int quebrada;                   /* 1 = houve erro: a conexão tem de ser fechada */
    uint8_t ola[MSG_OLA_TAM];
    uint8_t desafio[MSG_DESAFIO_MAX];
    size_t n_desafio;
    uint8_t dh[32];                 /* segredos do aperto de mão (apagados ao calcular as chaves) */
    uint8_t th[64];
    uint8_t chave_env[32];          /* viewer: k_va; agente: k_av */
    uint8_t chave_rec[32];          /* viewer: k_av; agente: k_va */
    uint64_t cont_env;              /* contadores de quadros (nonce) */
    uint64_t cont_rec;
    uint8_t *buf;                   /* quadro recebido (decifrado no lugar) */
    size_t cap;
} sessao;

/* ---- Viewer ---- */

/*
 * Zera s, guarda io, gera o par efêmero, manda OLÁ e lê o DESAFIO (em d). Com d->situacao == 0 também calcula dh
 * (dh todo zero = BCF_ERRO_PROTOCOLO) e o resumo th. Com situação != 0 (ou versão diferente: situação 3), mostre
 * bcf_texto_situacao e feche. BCF_OK, BCF_ERRO (aleatório), BCF_ERRO_REDE ou BCF_ERRO_PROTOCOLO.
 */
int sessao_viewer_iniciar(sessao *s, const bcf_io *io, msg_desafio *d);

/*
 * Depois de sessao_viewer_iniciar com situação 0: calcula as chaves com K (32 bytes), manda ENTRAR e lê o primeiro
 * quadro, que tem de ser BEM-VINDO (em bv). BCF_OK; BCF_ERRO_SENHA (o agente mandou 0xFFFFFFFE: "Senha
 * incorreta"); BCF_ERRO_REDE; BCF_ERRO_PROTOCOLO. Quem chama apaga K quando não precisar mais.
 */
int sessao_viewer_entrar(sessao *s, const uint8_t k[32], msg_bem_vindo *bv);

/* ---- Agente ---- */

/*
 * Zera s, guarda io e lê o OLÁ (6 bytes, confere, e o resto). BCF_OK; BCF_ERRO_VERSAO (responda situação 3 com
 * sessao_agente_responder); BCF_ERRO_PROTOCOLO (marca ou papel errados) ou BCF_ERRO_REDE: feche sem responder.
 */
int sessao_agente_ler_ola(sessao *s, const bcf_io *io);

/*
 * Monta e manda o DESAFIO. situacao: SITUACAO_*; com SITUACAO_PODE_ENTRAR, 'senha' (de senha_ler) é obrigatória:
 * gera o par efêmero, calcula dh (todo zero = BCF_ERRO_PROTOCOLO e nada é mandado), th e as chaves. 'nome' (UTF-8)
 * é cortado em 63 bytes. Com situação != 0, 'senha' pode ser NULL e, depois de mandar, feche a conexão.
 * BCF_OK, BCF_ERRO (parâmetros, aleatório), BCF_ERRO_REDE ou BCF_ERRO_PROTOCOLO.
 */
int sessao_agente_responder(sessao *s, int situacao, const senha_dados *senha, const char *nome);

/*
 * Lê o primeiro quadro (até 64 bytes de texto) e confere ENTRAR "BCF Viewer". BCF_OK = senha certa (mande
 * BEM-VINDO). BCF_ERRO_SENHA = falhou ao decifrar ou conteúdo diferente: tentativas_falhou, espere 1 s,
 * sessao_agente_recusar e feche. BCF_ERRO_REDE / BCF_ERRO_PROTOCOLO (tamanho fora): feche (não conta como falha).
 */
int sessao_agente_conferir_entrada(sessao *s);

/* Manda os 4 bytes FE FF FF FF (sem cifra). BCF_OK ou BCF_ERRO_REDE. */
int sessao_agente_recusar(sessao *s);

/* ---- Os dois lados, depois da entrada ---- */

/*
 * Manda um quadro. 'quadro' tem QUADRO_CABECALHO + n_texto bytes: os 20 primeiros são de folga (L e mac) e o texto
 * da mensagem vem depois (quadro + QUADRO_CABECALHO). O texto é cifrado NO LUGAR (fica ilegível depois).
 * n_texto: 1 a QUADRO_TEXTO_MAX. BCF_OK, BCF_ERRO (parâmetros, sessão sem chaves ou quebrada, contador no fim) ou
 * BCF_ERRO_REDE.
 */
int quadro_enviar(sessao *s, uint8_t *quadro, size_t n_texto);

/* Mesma coisa, copiando o texto para um buffer próprio (bom para mensagens pequenas; aloca se passar de 256). */
int quadro_enviar_copia(sessao *s, const uint8_t *texto, size_t n_texto);

/*
 * Recebe um quadro e decifra. *texto aponta para o buffer da sessão (válido até a próxima chamada) e *n_texto >= 1;
 * (*texto)[0] é o tipo. max_texto: maior texto aceito (até QUADRO_TEXTO_MAX; maior que isso = BCF_ERRO_PROTOCOLO
 * sem ler o resto). BCF_OK, BCF_ERRO_REDE, BCF_ERRO_PROTOCOLO (L fora de 17..16 MiB, mac errado) ou, só no viewer e
 * só no primeiro quadro, BCF_ERRO_SENHA (0xFFFFFFFE).
 */
int quadro_receber(sessao *s, size_t max_texto, const uint8_t **texto, size_t *n_texto);

/* Apaga chaves e segredos e libera o buffer. Não fecha a conexão (isso é de quem chama). */
void sessao_limpar(sessao *s);

/* ---- Partes puras (usadas acima; expostas para testes) ---- */

/* chaves = BLAKE2b-64 com chave K de ("BCFV chaves v1" || dh || th); k_va = chaves[0..32), k_av = [32..64). */
void sessao_calcular_chaves(const uint8_t k[32], const uint8_t dh[32], const uint8_t th[64], uint8_t k_va[32],
                            uint8_t k_av[32]);
/* th = BLAKE2b-64(OLÁ || DESAFIO). */
void sessao_resumo(const uint8_t *ola, size_t n_ola, const uint8_t *desafio, size_t n_desafio, uint8_t th[64]);

#endif
