/*
 * mensagens.h - montar e ler cada mensagem do protocolo (PROTOCOLO.md, seções 1, 4, 5 e 6).
 *
 * Aperto de mão (sem cifra): OLÁ e DESAFIO. Depois, o "texto" de cada quadro cifrado: o primeiro byte é o tipo.
 *
 * Montar: msg_X_montar(saida, ...) escreve a mensagem em 'saida' (com o byte de tipo) e devolve quantos bytes
 * escreveu; 'saida' precisa de MSG_X_TAM / MSG_X_MAX bytes. Para mandar sem cópia, monte em
 * quadro + QUADRO_CABECALHO e chame quadro_enviar(s, quadro, tamanho) (ver sessao.h).
 *
 * Ler: msg_X_ler(t, n, ...) recebe o texto inteiro (t[0] = tipo) e confere tipo e limites antes de ler.
 *   BCF_OK             lido.
 *   BCF_ERRO_PROTOCOLO tipo errado, mensagem curta demais ou estrutura quebrada: feche a conexão.
 *   BCF_ERRO_LIMITE    estrutura certa mas um campo fora dos limites (seção 6): recuse a transferência/lista.
 *   BCF_ERRO_CAMINHO   caminho recusado por caminho_relativo_valido (seção 6): recuse (situação 4).
 * Bytes sobrando no fim de uma mensagem são ignorados (compatibilidade futura), menos no ENTRAR (conteúdo tem de
 * ser exato) e no TRANSF_DADOS (os dados são o resto da mensagem).
 */
#ifndef BCF_MENSAGENS_H
#define BCF_MENSAGENS_H

#include "bcf.h"
#include "bytes.h"

/* Tipo da mensagem (t[0]) ou -1 se vazia. */
int msg_tipo(const uint8_t *t, size_t n);

/* ======================== Aperto de mão (sem cifra) ======================== */

#define MSG_OLA_TAM        54
#define MSG_DESAFIO_FIXO   79   /* bytes até o tamanho do nome, inclusive */
#define MSG_DESAFIO_MAX    142  /* 79 + 63 (o PROTOCOLO.md diz "75 a 138": ver relatório) */

typedef struct msg_desafio {
    int situacao;               /* SITUACAO_* */
    uint32_t nb_blocks;         /* parâmetros e sal da senha (zerados se situação != 0) */
    uint32_t nb_passes;
    uint8_t sal[16];
    uint8_t e_a[32];            /* chave pública efêmera do agente */
    uint8_t n_a[16];
    char nome[BCF_TEXTO_MAX + 1];  /* nome da máquina (UTF-8) */
} msg_desafio;

/* OLÁ: "BCFV", versão 1, papel 1, e_v[32], n_v[16]. Devolve 54. */
size_t msg_ola_montar(uint8_t saida[MSG_OLA_TAM], const uint8_t e_v[32], const uint8_t n_v[16]);
/*
 * Lê um OLÁ (n >= 6 para olhar a versão). BCF_OK (e_v preenchido); BCF_ERRO_VERSAO (versão != 1: responda situação
 * 3); BCF_ERRO_PROTOCOLO (marca, papel ou tamanho errados: feche sem responder).
 */
int msg_ola_ler(const uint8_t *p, size_t n, uint8_t e_v[32]);

/* DESAFIO. Com situação != 0, os campos de chave (nb_blocks, nb_passes, sal, e_a, n_a) vão zerados. Nome cortado
 * em 63 bytes sem partir caractere. Devolve 79 + tamanho do nome. */
size_t msg_desafio_montar(uint8_t saida[MSG_DESAFIO_MAX], const msg_desafio *d);
/*
 * Lê um DESAFIO. Versão != 1: d->situacao = SITUACAO_VERSAO e BCF_OK (basta n >= 6). Senão confere tamanho exato,
 * situação 0..4, nome até 63 e, na situação 0, os parâmetros (nb_blocks 8..1048576, nb_passes 1..10).
 */
int msg_desafio_ler(const uint8_t *p, size_t n, msg_desafio *d);

/* ======================== Entrada ======================== */

#define MSG_ENTRAR_TAM      11
#define MSG_BEM_VINDO_MAX   73

typedef struct msg_bem_vindo {
    uint16_t largura;           /* 1..8192 */
    uint16_t altura;            /* 1..8192 */
    uint32_t flags;             /* BEM_VINDO_ACEITA_ENTRADA */
    char versao[BCF_TEXTO_MAX + 1];
} msg_bem_vindo;

size_t msg_entrar_montar(uint8_t saida[MSG_ENTRAR_TAM]);
/* 1 se o texto é exatamente ENTRAR + "BCF Viewer", senão 0. */
int msg_entrar_conferir(const uint8_t *t, size_t n);

size_t msg_bem_vindo_montar(uint8_t saida[MSG_BEM_VINDO_MAX], const msg_bem_vindo *b);
int msg_bem_vindo_ler(const uint8_t *t, size_t n, msg_bem_vindo *b);

/* ======================== Viewer -> agente ======================== */

#define MSG_PEDIR_TELA_TAM  2
#define MSG_MOUSE_TAM       8
#define MSG_TECLA_TAM       6
#define MSG_SIMPLES_TAM     1   /* CTRL_ALT_DEL, TCHAU */

typedef struct msg_mouse {
    uint16_t x, y;              /* pixels da tela do agente */
    uint8_t botoes;             /* MOUSE_ESQUERDO | MOUSE_DIREITO | MOUSE_MEIO */
    int16_t roda;               /* múltiplos de 120 */
} msg_mouse;

typedef struct msg_tecla {
    uint16_t vk, scan;
    uint8_t flags;              /* TECLA_SOLTOU | TECLA_ESTENDIDA */
} msg_tecla;

size_t msg_pedir_tela_montar(uint8_t saida[MSG_PEDIR_TELA_TAM], int inteira);
/* *inteira = 1 (tela inteira) ou 0 (só o que mudou). Outro valor = BCF_ERRO_PROTOCOLO. */
int msg_pedir_tela_ler(const uint8_t *t, size_t n, int *inteira);
size_t msg_mouse_montar(uint8_t saida[MSG_MOUSE_TAM], const msg_mouse *m);
int msg_mouse_ler(const uint8_t *t, size_t n, msg_mouse *m);
size_t msg_tecla_montar(uint8_t saida[MSG_TECLA_TAM], const msg_tecla *k);
int msg_tecla_ler(const uint8_t *t, size_t n, msg_tecla *k);
/* Mensagem só com o tipo (MSG_CTRL_ALT_DEL ou MSG_TCHAU). Devolve 1. */
size_t msg_simples_montar(uint8_t saida[MSG_SIMPLES_TAM], uint8_t tipo);

/* ======================== Agente -> viewer ======================== */

#define MSG_AVISO_MAX           65
#define MSG_TELA_CABECALHO      7
#define MSG_TELA_RET_CABECALHO  13

size_t msg_aviso_montar(uint8_t saida[MSG_AVISO_MAX], const char *texto);
int msg_aviso_ler(const uint8_t *t, size_t n, char texto[BCF_TEXTO_MAX + 1]);

/* TELA sem retângulos (por exemplo, quando a captura falhou). Devolve 7. A TELA com retângulos é montada por
 * tela_codificar_retangulos (tela.h). */
size_t msg_tela_vazia_montar(uint8_t saida[MSG_TELA_CABECALHO], uint16_t largura, uint16_t altura);
/* Cabeçalho da TELA: tamanho 1..8192 x 1..8192 (senão BCF_ERRO_PROTOCOLO) e quantidade de retângulos. O viewer usa
 * para saber se o tamanho mudou antes de chamar tela_aplicar_retangulos. */
int msg_tela_ler_cabecalho(const uint8_t *t, size_t n, uint16_t *largura, uint16_t *altura, uint16_t *quantidade);

/* ======================== Área de transferência e arquivos (seção 6) ======================== */

#define MSG_AREA_TEXTO_CABECALHO    5
#define MSG_PEDIR_ARQUIVOS_TAM      5
#define MSG_TRANSF_INICIO_TAM       22
#define MSG_TRANSF_ITEM_MAX         (20 + CAMINHO_MAX)
#define MSG_TRANSF_DADOS_CABECALHO  5
#define MSG_TRANSF_DADOS_MAX        (MSG_TRANSF_DADOS_CABECALHO + TRANSF_DADOS_MAX)
#define MSG_TRANSF_FIM_TAM          5
#define MSG_TRANSF_CANCELAR_MAX     69
#define MSG_TRANSF_RESULTADO_MAX    70

/* Um item de uma lista de arquivos (AREA_ARQUIVOS, TRANSF_ITEM). */
typedef struct transf_item {
    uint64_t tamanho;           /* bytes do arquivo; 0 para pasta */
    uint8_t flags;              /* ITEM_PASTA */
    const char *caminho;        /* relativo, '/' entre as partes, UTF-8 com zero no fim */
} transf_item;

/*
 * Confere uma lista antes de mandar: até 10 000 itens, total até 4 GiB, pasta com tamanho 0, flags conhecidas e
 * caminhos válidos. BCF_OK (e *total = soma), BCF_ERRO_LIMITE (avise com AVISO "Arquivos demais para copiar pelo
 * BCF Viewer") ou BCF_ERRO_CAMINHO.
 */
int transf_lista_conferir(const transf_item *itens, uint32_t quantidade, uint64_t *total);

/* AREA_TEXTO: tamanho u32 + texto UTF-8. 'texto' pode já estar em saida + 5 (não copia de novo). Devolve 5 + n,
 * ou 0 se n > 1 MiB (não mande). */
size_t msg_area_texto_montar(uint8_t *saida, const char *texto, size_t n);
/* *texto aponta para dentro de t (sem zero no fim). Tamanho > 1 MiB = BCF_ERRO_LIMITE. */
int msg_area_texto_ler(const uint8_t *t, size_t n, const char **texto, size_t *n_texto);

/*
 * AREA_ARQUIVOS: confere a lista (transf_lista_conferir), aloca um quadro com QUADRO_CABECALHO de folga e monta a
 * mensagem depois da folga. Mande com quadro_enviar(s, *quadro, *n_texto) e depois free(*quadro).
 * quantidade 0 = "não há mais arquivos". BCF_OK, BCF_ERRO_LIMITE, BCF_ERRO_CAMINHO ou BCF_ERRO_MEMORIA.
 */
int msg_area_arquivos_montar(uint32_t geracao, const transf_item *itens, uint32_t quantidade, uint8_t **quadro,
                             size_t *n_texto);

/* Leitura de AREA_ARQUIVOS sem copiar a lista: msg_area_arquivos_ler confere tudo numa passada e depois
 * msg_area_arquivos_proximo entrega os itens, um por vez (caminho copiado para a->caminho). */
typedef struct msg_area_arquivos {
    uint32_t geracao;
    uint32_t quantidade;
    uint64_t total;
    /* uso interno do percurso */
    leitor l;
    uint32_t entregues;
    char caminho[CAMINHO_MAX + 1];
} msg_area_arquivos;

/* BCF_OK, BCF_ERRO_PROTOCOLO (curta, quantidade mentirosa: feche), BCF_ERRO_LIMITE (mais de 10 000 itens, total
 * acima de 4 GiB ou diferente da soma, pasta com tamanho, flags desconhecidas) ou BCF_ERRO_CAMINHO (estes dois:
 * ignore a lista). */
int msg_area_arquivos_ler(const uint8_t *t, size_t n, msg_area_arquivos *a);
/* 1 = entregou o próximo item (item->caminho aponta para a->caminho, válido até a próxima chamada); 0 = acabou. */
int msg_area_arquivos_proximo(msg_area_arquivos *a, transf_item *item);

size_t msg_pedir_arquivos_montar(uint8_t saida[MSG_PEDIR_ARQUIVOS_TAM], uint32_t geracao);
int msg_pedir_arquivos_ler(const uint8_t *t, size_t n, uint32_t *geracao);

typedef struct msg_transf_inicio {
    uint32_t id;
    uint8_t motivo;             /* TRANSF_MOTIVO_COLAR (id = geração) ou TRANSF_MOTIVO_SOLTAR */
    uint16_t x, y;              /* onde soltou (pixels da tela do agente); 0 no motivo 0 */
    uint32_t quantidade;        /* 0..10 000 */
    uint64_t total;             /* até 4 GiB */
} msg_transf_inicio;

size_t msg_transf_inicio_montar(uint8_t saida[MSG_TRANSF_INICIO_TAM], const msg_transf_inicio *i);
/* BCF_ERRO_LIMITE: motivo desconhecido, x/y != 0 no motivo 0, mais de 10 000 itens ou mais de 4 GiB
 * (os campos vêm preenchidos mesmo assim, para responder com o id certo). */
int msg_transf_inicio_ler(const uint8_t *t, size_t n, msg_transf_inicio *i);

/* TRANSF_ITEM. Devolve 0 se o caminho passar de 1024 bytes. */
size_t msg_transf_item_montar(uint8_t saida[MSG_TRANSF_ITEM_MAX], uint32_t id, uint32_t indice,
                              const transf_item *item);
/* item->caminho aponta para 'caminho'. BCF_ERRO_LIMITE (flags desconhecidas, pasta com tamanho) e
 * BCF_ERRO_CAMINHO vêm com id e índice preenchidos. */
int msg_transf_item_ler(const uint8_t *t, size_t n, uint32_t *id, uint32_t *indice, transf_item *item,
                        char caminho[CAMINHO_MAX + 1]);

/* TRANSF_DADOS: id + 1 a 262 144 bytes. 'dados' pode já estar em saida + 5. Devolve 5 + n, ou 0 se n fora de
 * 1..262144. */
size_t msg_transf_dados_montar(uint8_t *saida, uint32_t id, const uint8_t *dados, size_t n);
/* *dados aponta para dentro de t. Sem dados = BCF_ERRO_PROTOCOLO; mais de 262 144 = BCF_ERRO_LIMITE (id lido). */
int msg_transf_dados_ler(const uint8_t *t, size_t n, uint32_t *id, const uint8_t **dados, size_t *n_dados);

size_t msg_transf_fim_montar(uint8_t saida[MSG_TRANSF_FIM_TAM], uint32_t id);
int msg_transf_fim_ler(const uint8_t *t, size_t n, uint32_t *id);

size_t msg_transf_cancelar_montar(uint8_t saida[MSG_TRANSF_CANCELAR_MAX], uint32_t id, const char *texto);
int msg_transf_cancelar_ler(const uint8_t *t, size_t n, uint32_t *id, char texto[BCF_TEXTO_MAX + 1]);

size_t msg_transf_resultado_montar(uint8_t saida[MSG_TRANSF_RESULTADO_MAX], uint32_t id, int situacao,
                                   const char *texto);
/* situação 0..4 (TRANSF_FEITO...TRANSF_RECUSADO); outra = BCF_ERRO_PROTOCOLO. */
int msg_transf_resultado_ler(const uint8_t *t, size_t n, uint32_t *id, int *situacao, char texto[BCF_TEXTO_MAX + 1]);

/* ======================== Textos para a pessoa (UTF-8) ======================== */

#define BCF_TEXTO_FORA_DA_REDE   "Endereço fora da rede interna: o BCF Viewer só funciona na rede local"
#define BCF_TEXTO_NAO_CONECTOU \
    "A máquina não respondeu. Confira se ela está ligada e na mesma rede (Wi-Fi) que este PC, e se o endereço " \
    "está certo"
/* Vai também num AVISO: cabe em 63 bytes. */
#define BCF_TEXTO_ARQUIVOS_DEMAIS "Demais para copiar de uma vez (máximo 10 000 arquivos e 4 GB)"

/* Texto de um código BCF_* (ex.: BCF_ERRO_SENHA -> "Senha incorreta", BCF_ERRO_REDE -> "A conexão caiu"). */
const char *bcf_texto_erro(int codigo);
/* Texto de uma situação do DESAFIO (SITUACAO_*). */
const char *bcf_texto_situacao(int situacao);
/* Texto de uma situação do TRANSF_RESULTADO (TRANSF_*). */
const char *bcf_texto_transf(int situacao);

#endif
