/*
 * transf.c - recebedor e enviador de transferências de arquivos (sem disco nem rede).
 */
#include <stdlib.h>
#include <string.h>

#include "transf.h"

/* ======================== Eventos ======================== */

static void evento_zerar(transf_evento *ev)
{
    memset(ev, 0, sizeof(*ev));
    ev->tipo = TRANSF_EV_NADA;
}

static void copiar_texto(char destino[BCF_TEXTO_MAX + 1], const char *texto)
{
    size_t n = texto ? strlen(texto) : 0;
    n = utf8_cortar(texto, n, BCF_TEXTO_MAX);
    if (n)
        memcpy(destino, texto, n);
    destino[n] = 0;
}

/* ======================== Quem recebe ======================== */

void transf_receptor_iniciar(transf_receptor *r, const transf_disco *disco, int aceita_soltar)
{
    memset(r, 0, sizeof(*r));
    if (disco)
        r->disco = *disco;
    r->aceita_soltar = aceita_soltar ? 1 : 0;
}

/* Resposta de recusa/erro para um id (TRANSF_RESULTADO). */
static void responder(transf_evento *ev, uint32_t id, int situacao, const char *texto)
{
    ev->tipo = TRANSF_EV_FALHOU;
    ev->id = id;
    ev->situacao = situacao;
    copiar_texto(ev->texto, texto);
    ev->n_resposta = msg_transf_resultado_montar(ev->resposta + QUADRO_CABECALHO, id, situacao, ev->texto);
}

static void desfazer(transf_receptor *r)
{
    if (r->ativo && r->disco.desistir)
        r->disco.desistir(r->disco.ctx);
    r->ativo = 0;
    r->arquivo_aberto = 0;
    r->restante = 0;
}

/* A transferência ativa falhou: apaga o que gravou e responde. */
static void falhar(transf_receptor *r, transf_evento *ev, int situacao, const char *texto)
{
    uint32_t id = r->inicio.id;
    desfazer(r);
    responder(ev, id, situacao, texto);
}

static int situacao_disco(int s)
{
    if (s == 0)
        return TRANSF_FEITO;
    return s == TRANSF_SEM_ESPACO ? TRANSF_SEM_ESPACO : TRANSF_ERRO_GRAVAR;
}

static const char *texto_disco(int s)
{
    return s == TRANSF_SEM_ESPACO ? "Sem espaço no disco" : "Erro ao gravar";
}

static int receber_inicio(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev)
{
    msg_transf_inicio i;
    int lido = msg_transf_inicio_ler(t, n, &i), s;
    if (lido == BCF_ERRO_PROTOCOLO)
        return BCF_ERRO_PROTOCOLO;
    if (r->ativo) {
        if (i.id == r->inicio.id)
            falhar(r, ev, TRANSF_RECUSADO, "Transferência repetida");
        else
            responder(ev, i.id, TRANSF_RECUSADO, "Já há uma transferência em andamento");
        return BCF_OK;
    }
    if (lido != BCF_OK) {
        responder(ev, i.id, TRANSF_RECUSADO, "Arquivos demais ou grandes demais");
        return BCF_OK;
    }
    if (i.motivo == TRANSF_MOTIVO_SOLTAR && !r->aceita_soltar) {
        responder(ev, i.id, TRANSF_RECUSADO, "Soltar arquivos não é aceito deste lado");
        return BCF_OK;
    }
    if (!r->disco.comecar || !r->disco.criar_pasta || !r->disco.abrir || !r->disco.escrever || !r->disco.fechar
        || !r->disco.desistir) {
        responder(ev, i.id, TRANSF_ERRO_GRAVAR, "Erro ao gravar");
        return BCF_OK;
    }
    s = situacao_disco(r->disco.comecar(r->disco.ctx, i.id, i.total));
    if (s != TRANSF_FEITO) {
        responder(ev, i.id, s, texto_disco(s));
        return BCF_OK;
    }
    r->inicio = i;
    r->ativo = 1;
    r->proximo = 0;
    r->declarado = 0;
    r->recebido = 0;
    r->restante = 0;
    r->arquivo_aberto = 0;
    ev->tipo = TRANSF_EV_COMECOU;
    ev->id = i.id;
    return BCF_OK;
}

static int receber_item(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev)
{
    uint32_t id, indice;
    transf_item item;
    char caminho[CAMINHO_MAX + 1];
    int lido = msg_transf_item_ler(t, n, &id, &indice, &item, caminho), s;
    if (lido == BCF_ERRO_PROTOCOLO)
        return BCF_ERRO_PROTOCOLO;
    if (!r->ativo || id != r->inicio.id)
        return BCF_OK;
    if (lido == BCF_ERRO_CAMINHO) {
        falhar(r, ev, TRANSF_RECUSADO, "Nome de arquivo não permitido");
        return BCF_OK;
    }
    if (lido != BCF_OK) {
        falhar(r, ev, TRANSF_RECUSADO, "Item fora dos limites");
        return BCF_OK;
    }
    if (r->arquivo_aberto || indice != r->proximo || r->proximo >= r->inicio.quantidade) {
        falhar(r, ev, TRANSF_CANCELADO, "Itens fora de ordem ou tamanhos errados");
        return BCF_OK;
    }
    /* item.tamanho <= 4 GiB e declarado <= 4 GiB: a soma não transborda. */
    if (item.tamanho > r->inicio.total - r->declarado) {
        falhar(r, ev, TRANSF_CANCELADO, "Total da transferência errado");
        return BCF_OK;
    }
    r->declarado += item.tamanho;
    r->proximo++;
    if (item.flags & ITEM_PASTA) {
        s = situacao_disco(r->disco.criar_pasta(r->disco.ctx, caminho));
    } else {
        s = situacao_disco(r->disco.abrir(r->disco.ctx, caminho, item.tamanho));
        if (s == TRANSF_FEITO) {
            r->arquivo_aberto = 1;
            r->restante = item.tamanho;
            if (item.tamanho == 0) {
                r->arquivo_aberto = 0;
                s = situacao_disco(r->disco.fechar(r->disco.ctx));
            }
        }
    }
    if (s != TRANSF_FEITO) {
        falhar(r, ev, s, texto_disco(s));
        return BCF_OK;
    }
    ev->tipo = TRANSF_EV_ANDAMENTO;
    ev->id = id;
    return BCF_OK;
}

static int receber_dados(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev)
{
    uint32_t id;
    const uint8_t *dados;
    size_t n_dados;
    int lido = msg_transf_dados_ler(t, n, &id, &dados, &n_dados), s;
    if (lido == BCF_ERRO_PROTOCOLO)
        return BCF_ERRO_PROTOCOLO;
    if (!r->ativo || id != r->inicio.id)
        return BCF_OK;
    if (lido != BCF_OK) {
        falhar(r, ev, TRANSF_RECUSADO, "Pedaço de dados grande demais");
        return BCF_OK;
    }
    if (!r->arquivo_aberto || n_dados > r->restante) {
        falhar(r, ev, TRANSF_CANCELADO, "Tamanhos errados na transferência");
        return BCF_OK;
    }
    s = situacao_disco(r->disco.escrever(r->disco.ctx, dados, n_dados));
    if (s == TRANSF_FEITO) {
        r->restante -= n_dados;
        r->recebido += n_dados;
        if (r->restante == 0) {
            r->arquivo_aberto = 0;
            s = situacao_disco(r->disco.fechar(r->disco.ctx));
        }
    }
    if (s != TRANSF_FEITO) {
        falhar(r, ev, s, texto_disco(s));
        return BCF_OK;
    }
    ev->tipo = TRANSF_EV_ANDAMENTO;
    ev->id = id;
    return BCF_OK;
}

static int receber_fim(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev)
{
    uint32_t id;
    if (msg_transf_fim_ler(t, n, &id) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    if (!r->ativo || id != r->inicio.id)
        return BCF_OK;
    if (r->arquivo_aberto || r->proximo != r->inicio.quantidade || r->declarado != r->inicio.total
        || r->recebido != r->inicio.total) {
        falhar(r, ev, TRANSF_CANCELADO, "Transferência incompleta");
        return BCF_OK;
    }
    r->ativo = 0;
    ev->tipo = TRANSF_EV_TERMINOU;
    ev->id = id;
    ev->situacao = TRANSF_FEITO;
    return BCF_OK;
}

static int receber_cancelar(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev)
{
    uint32_t id;
    if (msg_transf_cancelar_ler(t, n, &id, ev->texto) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    if (r->ativo && id == r->inicio.id)
        desfazer(r);
    ev->tipo = TRANSF_EV_CANCELADA;
    ev->id = id;
    return BCF_OK;
}

int transf_receptor_mensagem(transf_receptor *r, const uint8_t *t, size_t n, transf_evento *ev)
{
    int resultado;
    if (!r || !ev)
        return BCF_ERRO;
    evento_zerar(ev);
    switch (msg_tipo(t, n)) {
    case MSG_TRANSF_INICIO: resultado = receber_inicio(r, t, n, ev); break;
    case MSG_TRANSF_ITEM: resultado = receber_item(r, t, n, ev); break;
    case MSG_TRANSF_DADOS: resultado = receber_dados(r, t, n, ev); break;
    case MSG_TRANSF_FIM: resultado = receber_fim(r, t, n, ev); break;
    case MSG_TRANSF_CANCELAR: resultado = receber_cancelar(r, t, n, ev); break;
    default: return BCF_OK;
    }
    if (resultado != BCF_OK) {
        desfazer(r);
        evento_zerar(ev);
    }
    return resultado;
}

void transf_receptor_cancelar(transf_receptor *r, const char *texto, transf_evento *ev)
{
    evento_zerar(ev);
    if (!r || !r->ativo)
        return;
    desfazer(r);
    ev->tipo = TRANSF_EV_CANCELADA;
    ev->id = r->inicio.id;
    copiar_texto(ev->texto, texto);
    ev->n_resposta = msg_transf_cancelar_montar(ev->resposta + QUADRO_CABECALHO, ev->id, ev->texto);
}

void transf_receptor_encerrar(transf_receptor *r)
{
    if (r)
        desfazer(r);
}

/* ======================== Quem manda ======================== */

#define ENV_PARADO     0
#define ENV_INICIO     1
#define ENV_ITEM       2
#define ENV_DADOS      3
#define ENV_FIM        4
#define ENV_ESPERANDO  5  /* mandou o FIM, espera TRANSF_RESULTADO */

void transf_enviador_iniciar(transf_enviador *e)
{
    memset(e, 0, sizeof(*e));
}

static void fechar_fonte(transf_enviador *e)
{
    if (e->aberto && e->fonte.fechar)
        e->fonte.fechar(e->fonte.ctx);
    e->aberto = 0;
}

int transf_enviador_comecar(transf_enviador *e, const transf_fonte *fonte, uint32_t id, uint8_t motivo, uint16_t x,
                            uint16_t y, const transf_item *itens, uint32_t quantidade)
{
    uint64_t total;
    int r;
    if (!e || !fonte || !fonte->abrir || !fonte->ler || !fonte->fechar || e->etapa != ENV_PARADO
        || motivo > TRANSF_MOTIVO_SOLTAR)
        return BCF_ERRO;
    r = transf_lista_conferir(itens, quantidade, &total);
    if (r != BCF_OK)
        return r;
    if (!e->buf) {
        e->buf = malloc(QUADRO_CABECALHO + MSG_TRANSF_DADOS_MAX);
        if (!e->buf)
            return BCF_ERRO_MEMORIA;
    }
    e->fonte = *fonte;
    e->itens = itens;
    e->inicio.id = id;
    e->inicio.motivo = motivo;
    e->inicio.x = motivo == TRANSF_MOTIVO_COLAR ? 0 : x;
    e->inicio.y = motivo == TRANSF_MOTIVO_COLAR ? 0 : y;
    e->inicio.quantidade = quantidade;
    e->inicio.total = total;
    e->indice = 0;
    e->restante = 0;
    e->enviado = 0;
    e->aberto = 0;
    e->erro_leitura = 0;
    e->etapa = ENV_INICIO;
    return BCF_OK;
}

/* Passa ao próximo item (ou ao FIM). */
static void avancar(transf_enviador *e)
{
    e->indice++;
    e->etapa = e->indice < e->inicio.quantidade ? ENV_ITEM : ENV_FIM;
}

/* A leitura falhou: para e devolve um TRANSF_CANCELAR. */
static int falha_leitura(transf_enviador *e, uint8_t **quadro, size_t *n_texto)
{
    fechar_fonte(e);
    e->etapa = ENV_PARADO;
    e->erro_leitura = 1;
    *n_texto = msg_transf_cancelar_montar(e->buf + QUADRO_CABECALHO, e->inicio.id, "Erro ao ler o arquivo");
    *quadro = e->buf;
    return 1;
}

int transf_enviador_proxima(transf_enviador *e, uint8_t **quadro, size_t *n_texto)
{
    uint8_t *t;
    if (!e || !quadro || !n_texto || !e->buf)
        return 0;
    t = e->buf + QUADRO_CABECALHO;
    switch (e->etapa) {
    case ENV_INICIO:
        *n_texto = msg_transf_inicio_montar(t, &e->inicio);
        e->indice = 0;
        e->etapa = e->inicio.quantidade > 0 ? ENV_ITEM : ENV_FIM;
        break;
    case ENV_ITEM: {
        const transf_item *item = &e->itens[e->indice];
        *n_texto = msg_transf_item_montar(t, e->inicio.id, e->indice, item);
        if (!(item->flags & ITEM_PASTA) && item->tamanho > 0) {
            if (e->fonte.abrir(e->fonte.ctx, e->indice) != 0)
                return falha_leitura(e, quadro, n_texto);
            e->aberto = 1;
            e->restante = item->tamanho;
            e->etapa = ENV_DADOS;
        } else {
            avancar(e);
        }
        break;
    }
    case ENV_DADOS: {
        size_t max = e->restante < TRANSF_DADOS_MAX ? (size_t)e->restante : TRANSF_DADOS_MAX, lidos = 0;
        uint8_t *dados = t + MSG_TRANSF_DADOS_CABECALHO;
        if (e->fonte.ler(e->fonte.ctx, dados, max, &lidos) != 0 || lidos == 0 || lidos > max)
            return falha_leitura(e, quadro, n_texto);
        *n_texto = msg_transf_dados_montar(t, e->inicio.id, dados, lidos);
        e->restante -= lidos;
        e->enviado += lidos;
        if (e->restante == 0) {
            fechar_fonte(e);
            avancar(e);
        }
        break;
    }
    case ENV_FIM:
        *n_texto = msg_transf_fim_montar(t, e->inicio.id);
        e->etapa = ENV_ESPERANDO;
        break;
    default:
        return 0;
    }
    *quadro = e->buf;
    return 1;
}

int transf_enviador_mensagem(transf_enviador *e, const uint8_t *t, size_t n, transf_evento *ev)
{
    uint32_t id;
    int situacao;
    if (!e || !ev)
        return BCF_ERRO;
    evento_zerar(ev);
    if (msg_tipo(t, n) == MSG_TRANSF_RESULTADO) {
        if (msg_transf_resultado_ler(t, n, &id, &situacao, ev->texto) != BCF_OK)
            return BCF_ERRO_PROTOCOLO;
        if (e->etapa == ENV_PARADO || id != e->inicio.id) {
            ev->texto[0] = 0;
            return BCF_OK;
        }
        fechar_fonte(e);
        e->etapa = ENV_PARADO;
        ev->tipo = TRANSF_EV_TERMINOU;
        ev->id = id;
        ev->situacao = situacao;
        return BCF_OK;
    }
    if (msg_tipo(t, n) == MSG_TRANSF_CANCELAR) {
        if (msg_transf_cancelar_ler(t, n, &id, ev->texto) != BCF_OK)
            return BCF_ERRO_PROTOCOLO;
        if (e->etapa == ENV_PARADO || id != e->inicio.id) {
            ev->texto[0] = 0;
            return BCF_OK;
        }
        fechar_fonte(e);
        e->etapa = ENV_PARADO;
        ev->tipo = TRANSF_EV_CANCELADA;
        ev->id = id;
        return BCF_OK;
    }
    return BCF_OK;
}

void transf_enviador_cancelar(transf_enviador *e, const char *texto, transf_evento *ev)
{
    evento_zerar(ev);
    if (!e || e->etapa == ENV_PARADO)
        return;
    fechar_fonte(e);
    e->etapa = ENV_PARADO;
    ev->tipo = TRANSF_EV_CANCELADA;
    ev->id = e->inicio.id;
    copiar_texto(ev->texto, texto);
    ev->n_resposta = msg_transf_cancelar_montar(ev->resposta + QUADRO_CABECALHO, ev->id, ev->texto);
}

int transf_enviador_tem_mais(const transf_enviador *e)
{
    return e && e->etapa != ENV_PARADO && e->etapa != ENV_ESPERANDO;
}

int transf_enviador_ativo(const transf_enviador *e)
{
    return e && e->etapa != ENV_PARADO;
}

void transf_enviador_liberar(transf_enviador *e)
{
    if (!e)
        return;
    fechar_fonte(e);
    free(e->buf);
    memset(e, 0, sizeof(*e));
}
