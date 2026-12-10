/*
 * transf.h - transferência de arquivos (seção 6 do PROTOCOLO.md), sem nada de disco nem de rede:
 *
 *   transf_receptor  acompanha uma transferência recebida (TRANSF_INICIO, ITEM, DADOS, FIM, CANCELAR), confere
 *                    ordem, quantidade, tamanhos que fecham exatamente e total, valida cada caminho e chama as
 *                    funções de disco de quem usa (transf_disco). Diz o que responder (transf_evento).
 *   transf_enviador  gera a sequência INICIO, ITEM, DADOS..., FIM a partir de uma lista de itens e de funções de
 *                    leitura (transf_fonte), uma mensagem por vez (para intercalar com tela, mouse e teclado).
 *
 * Roteamento das mensagens recebidas (depois da entrada):
 *   0x53..0x56            -> transf_receptor_mensagem
 *   0x57 TRANSF_CANCELAR  -> transf_receptor_mensagem E transf_enviador_mensagem (cada um age se o id for o seu;
 *                            o receptor também avisa, para quem espera a resposta de um PEDIR_ARQUIVOS)
 *   0x58 TRANSF_RESULTADO -> transf_enviador_mensagem
 *
 * Nenhuma das estruturas é segura para duas linhas de execução ao mesmo tempo.
 */
#ifndef BCF_TRANSF_H
#define BCF_TRANSF_H

#include "bcf.h"
#include "mensagens.h"

/* ======================== Eventos ======================== */

#define TRANSF_EV_NADA       0  /* nada a fazer (mensagem de outra transferência é ignorada assim) */
#define TRANSF_EV_COMECOU    1  /* receptor: INICIO aceito (r->inicio tem id, motivo, x, y, quantidade, total) */
#define TRANSF_EV_ANDAMENTO  2  /* receptor: gravou um item ou dados (andamento = r->recebido / r->inicio.total) */
#define TRANSF_EV_TERMINOU   3  /* receptor: tudo gravado e conferido; entregue os itens e mande TRANSF_RESULTADO
                                   (msg_transf_resultado_montar). enviador: chegou TRANSF_RESULTADO (ev.situacao) */
#define TRANSF_EV_FALHOU     4  /* receptor: recusou ou cancelou; o que gravou já foi apagado; mande ev.resposta */
#define TRANSF_EV_CANCELADA  5  /* chegou TRANSF_CANCELAR para ev.id (texto em ev.texto) */

typedef struct transf_evento {
    int tipo;                       /* TRANSF_EV_* */
    uint32_t id;
    int situacao;                   /* FALHOU e TERMINOU do enviador: TRANSF_FEITO..TRANSF_RECUSADO */
    char texto[BCF_TEXTO_MAX + 1];
    size_t n_resposta;              /* > 0: mande quadro_enviar(s, ev.resposta, ev.n_resposta) */
    uint8_t resposta[QUADRO_CABECALHO + MSG_TRANSF_RESULTADO_MAX];
} transf_evento;

/* ======================== Quem recebe ======================== */

/*
 * Funções de disco de quem recebe. Cada uma devolve 0 (certo) ou a situação do problema: TRANSF_SEM_ESPACO ou
 * TRANSF_ERRO_GRAVAR (outro valor conta como TRANSF_ERRO_GRAVAR). Os caminhos já foram validados por
 * caminho_relativo_valido e usam '/' (troque por '\' no Windows) e são relativos à pasta temporária.
 */
typedef struct transf_disco {
    void *ctx;
    /* Cria a pasta temporária própria (no agente, <pasta do agente>\temp\<sessão>-<id>\; no viewer,
     * %TEMP%\BCFViewer\<sessão>-<id>\) e confere o espaço livre (total + 100 MB). Se falhar, deixa nada para trás
     * (desistir não é chamada). */
    int (*comecar)(void *ctx, uint32_t id, uint64_t total);
    int (*criar_pasta)(void *ctx, const char *caminho);
    /* Cria um arquivo NOVO (CREATE_NEW: nome repetido = erro) e deixa aberto para escrever. */
    int (*abrir)(void *ctx, const char *caminho, uint64_t tamanho);
    int (*escrever)(void *ctx, const uint8_t *dados, size_t n);
    /* Fecha o arquivo aberto (todos os bytes dele chegaram). */
    int (*fechar)(void *ctx);
    /* Desistiu: fecha o arquivo aberto, se houver, e apaga tudo o que gravou nesta transferência. */
    void (*desistir)(void *ctx);
} transf_disco;

typedef struct transf_receptor {
    transf_disco disco;
    int aceita_soltar;              /* 1 no agente (aceita motivo 1); 0 no viewer */
    int ativo;                      /* 1 = há uma transferência recebendo */
    msg_transf_inicio inicio;       /* da transferência atual (ou da última) */
    uint32_t proximo;               /* índice do próximo TRANSF_ITEM esperado */
    uint64_t declarado;             /* soma dos tamanhos dos itens já anunciados */
    uint64_t recebido;              /* bytes de dados já gravados */
    uint64_t restante;              /* bytes que faltam do arquivo aberto */
    int arquivo_aberto;
} transf_receptor;

void transf_receptor_iniciar(transf_receptor *r, const transf_disco *disco, int aceita_soltar);

/*
 * Trata uma mensagem recebida (t[0] = tipo; tipos fora de 0x53..0x57 dão TRANSF_EV_NADA). Mensagens de outro id
 * (por exemplo, pedaços que ainda chegam depois de uma recusa) são ignoradas. Uma segunda TRANSF_INICIO enquanto há
 * uma ativa é recusada (TRANSF_RESULTADO 4 para o id novo; se for o mesmo id, a ativa é desfeita).
 * Itens fora de ordem, quantidade, tamanhos ou total que não fecham: TRANSF_RESULTADO 1 (cancelado). Caminho
 * inválido, flags/limites, motivo 1 não aceito: TRANSF_RESULTADO 4 (recusado). Erro de disco: a situação devolvida.
 * BCF_OK (veja ev) ou BCF_ERRO_PROTOCOLO (mensagem quebrada: a ativa foi desfeita; feche a conexão).
 */
int transf_receptor_mensagem(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev);

/* A pessoa cancelou (ou passou o tempo limite): desfaz a ativa e prepara TRANSF_CANCELAR(id, texto) em ev. Sem
 * transferência ativa: TRANSF_EV_NADA. */
void transf_receptor_cancelar(transf_receptor *r, const char *texto, transf_evento *ev);

/* A sessão acabou: desfaz a transferência ativa, se houver (nada a mandar). */
void transf_receptor_encerrar(transf_receptor *r);

/* ======================== Quem manda ======================== */

typedef struct transf_fonte {
    void *ctx;
    /* Abre para ler o arquivo do item 'indice' (só é chamada para arquivos com tamanho > 0). 0 ou -1. */
    int (*abrir)(void *ctx, uint32_t indice);
    /* Lê até max (> 0) bytes do arquivo aberto. 0 (com *lidos de 0 a max; 0 = acabou) ou -1. */
    int (*ler)(void *ctx, uint8_t *dados, size_t max, size_t *lidos);
    void (*fechar)(void *ctx);
} transf_fonte;

typedef struct transf_enviador {
    transf_fonte fonte;
    msg_transf_inicio inicio;
    const transf_item *itens;       /* lista de quem chama: tem de durar até a transferência acabar */
    int etapa;                      /* uso interno */
    uint32_t indice;                /* item atual */
    uint64_t restante;              /* bytes que faltam do item atual */
    uint64_t enviado;               /* andamento: enviado / inicio.total */
    int aberto;                     /* fonte aberta */
    int erro_leitura;               /* 1 = parou porque a leitura falhou (mandou TRANSF_CANCELAR) */
    uint8_t *buf;                   /* QUADRO_CABECALHO + MSG_TRANSF_DADOS_MAX bytes */
} transf_enviador;

void transf_enviador_iniciar(transf_enviador *e);

/*
 * Começa a mandar: confere a lista (transf_lista_conferir) e prepara a sequência. id: a geração no motivo 0
 * (resposta a PEDIR_ARQUIVOS) ou um número novo no motivo 1 (x, y = onde soltou, em pixels da tela do agente).
 * As pastas têm de vir antes dos itens de dentro. BCF_OK; BCF_ERRO (já há uma em andamento, parâmetros);
 * BCF_ERRO_LIMITE; BCF_ERRO_CAMINHO; BCF_ERRO_MEMORIA.
 */
int transf_enviador_comecar(transf_enviador *e, const transf_fonte *fonte, uint32_t id, uint8_t motivo, uint16_t x,
                            uint16_t y, const transf_item *itens, uint32_t quantidade);

/*
 * Próxima mensagem da sequência. 1 = mande quadro_enviar(s, *quadro, *n_texto) (buffer interno, válido até a
 * próxima chamada); 0 = nada a mandar agora (já mandou TRANSF_FIM e espera TRANSF_RESULTADO, ou está parado).
 * Se a leitura falhar, a mensagem devolvida é um TRANSF_CANCELAR, e->erro_leitura = 1 e o enviador para.
 * Chame uma vez por volta do laço (entre as mensagens de tela).
 */
int transf_enviador_proxima(transf_enviador *e, uint8_t **quadro, size_t *n_texto);

/* Trata TRANSF_RESULTADO e TRANSF_CANCELAR do id em andamento (para e fecha a fonte): ev TERMINOU (ev.situacao,
 * ev.texto) ou CANCELADA. Outros tipos ou ids: TRANSF_EV_NADA. BCF_OK ou BCF_ERRO_PROTOCOLO (mensagem quebrada). */
int transf_enviador_mensagem(transf_enviador *e, const uint8_t *t, size_t n, transf_evento *ev);

/* A pessoa cancelou o envio: para, fecha a fonte e prepara TRANSF_CANCELAR(id, texto) em ev (se estava ativo). */
void transf_enviador_cancelar(transf_enviador *e, const char *texto, transf_evento *ev);

/* 1 enquanto a transferência não acabou (não chegou resultado nem cancelamento). */
int transf_enviador_ativo(const transf_enviador *e);
/* 1 = ainda há mensagem para mandar (de TRANSF_INICIO a TRANSF_FIM); 0 = parado ou só esperando o TRANSF_RESULTADO.
   Use esta (e não transf_enviador_ativo) para decidir se o laço espera sem prazo: esperando o resultado não há o que
   mandar, e um laço que não espera giraria o processador a 100%. */
int transf_enviador_tem_mais(const transf_enviador *e);

/* Fecha a fonte, se aberta, e libera o buffer (use no fim da sessão). */
void transf_enviador_liberar(transf_enviador *e);

#endif
