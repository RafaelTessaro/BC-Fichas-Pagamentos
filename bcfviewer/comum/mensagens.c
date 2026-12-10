/*
 * mensagens.c - montar e ler cada mensagem do protocolo.
 */
#include <stdlib.h>
#include <string.h>

#include "caminho.h"
#include "mensagens.h"
#include "senha.h"

static const uint8_t ENTRAR_TEXTO[MSG_ENTRAR_TAM] = {MSG_ENTRAR, 'B', 'C', 'F', ' ', 'V', 'i', 'e', 'w', 'e', 'r'};

int msg_tipo(const uint8_t *t, size_t n)
{
    return (t && n > 0) ? t[0] : -1;
}

/* Começa a leitura de uma mensagem do tipo esperado (já pulando o byte de tipo). */
static int comecar(leitor *l, const uint8_t *t, size_t n, uint8_t tipo)
{
    if (!t || n < 1 || t[0] != tipo)
        return BCF_ERRO_PROTOCOLO;
    leitor_iniciar(l, t + 1, n - 1);
    return BCF_OK;
}

/* ======================== Aperto de mão ======================== */

size_t msg_ola_montar(uint8_t saida[MSG_OLA_TAM], const uint8_t e_v[32], const uint8_t n_v[16])
{
    memcpy(saida, "BCFV", 4);
    saida[4] = BCF_VERSAO;
    saida[5] = 1; /* papel: viewer */
    memcpy(saida + 6, e_v, 32);
    memcpy(saida + 38, n_v, 16);
    return MSG_OLA_TAM;
}

int msg_ola_ler(const uint8_t *p, size_t n, uint8_t e_v[32])
{
    if (!p || n < 6 || memcmp(p, "BCFV", 4) != 0)
        return BCF_ERRO_PROTOCOLO;
    if (p[4] != BCF_VERSAO)
        return BCF_ERRO_VERSAO;
    if (p[5] != 1 || n != MSG_OLA_TAM)
        return BCF_ERRO_PROTOCOLO;
    memcpy(e_v, p + 6, 32);
    return BCF_OK;
}

size_t msg_desafio_montar(uint8_t saida[MSG_DESAFIO_MAX], const msg_desafio *d)
{
    memset(saida, 0, MSG_DESAFIO_FIXO);
    memcpy(saida, "BCFV", 4);
    saida[4] = BCF_VERSAO;
    saida[5] = (uint8_t)d->situacao;
    if (d->situacao == SITUACAO_PODE_ENTRAR) {
        gravar_u32(saida + 6, d->nb_blocks);
        gravar_u32(saida + 10, d->nb_passes);
        memcpy(saida + 14, d->sal, 16);
        memcpy(saida + 30, d->e_a, 32);
        memcpy(saida + 62, d->n_a, 16);
    }
    return 78 + gravar_texto(saida + 78, d->nome);
}

int msg_desafio_ler(const uint8_t *p, size_t n, msg_desafio *d)
{
    size_t tam_nome;
    if (!p || !d || n < 6 || memcmp(p, "BCFV", 4) != 0)
        return BCF_ERRO_PROTOCOLO;
    memset(d, 0, sizeof(*d));
    if (p[4] != BCF_VERSAO) {
        d->situacao = SITUACAO_VERSAO;
        return BCF_OK;
    }
    if (n < MSG_DESAFIO_FIXO || p[5] > SITUACAO_OCUPADA)
        return BCF_ERRO_PROTOCOLO;
    tam_nome = p[78];
    if (tam_nome > BCF_TEXTO_MAX || n != MSG_DESAFIO_FIXO + tam_nome)
        return BCF_ERRO_PROTOCOLO;
    d->situacao = p[5];
    memcpy(d->nome, p + 79, tam_nome);
    d->nome[tam_nome] = 0;
    if (d->situacao != SITUACAO_PODE_ENTRAR)
        return BCF_OK;
    d->nb_blocks = ler_u32(p + 6);
    d->nb_passes = ler_u32(p + 10);
    if (!senha_parametros_validos(d->nb_blocks, d->nb_passes))
        return BCF_ERRO_PROTOCOLO;
    memcpy(d->sal, p + 14, 16);
    memcpy(d->e_a, p + 30, 32);
    memcpy(d->n_a, p + 62, 16);
    return BCF_OK;
}

/* ======================== Entrada ======================== */

size_t msg_entrar_montar(uint8_t saida[MSG_ENTRAR_TAM])
{
    memcpy(saida, ENTRAR_TEXTO, MSG_ENTRAR_TAM);
    return MSG_ENTRAR_TAM;
}

int msg_entrar_conferir(const uint8_t *t, size_t n)
{
    return t && n == MSG_ENTRAR_TAM && memcmp(t, ENTRAR_TEXTO, MSG_ENTRAR_TAM) == 0;
}

size_t msg_bem_vindo_montar(uint8_t saida[MSG_BEM_VINDO_MAX], const msg_bem_vindo *b)
{
    saida[0] = MSG_BEM_VINDO;
    gravar_u16(saida + 1, b->largura);
    gravar_u16(saida + 3, b->altura);
    gravar_u32(saida + 5, b->flags);
    return 9 + gravar_texto(saida + 9, b->versao);
}

int msg_bem_vindo_ler(const uint8_t *t, size_t n, msg_bem_vindo *b)
{
    leitor l;
    if (comecar(&l, t, n, MSG_BEM_VINDO) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    b->largura = leitor_u16(&l);
    b->altura = leitor_u16(&l);
    b->flags = leitor_u32(&l);
    leitor_texto(&l, b->versao);
    if (l.erro || b->largura < 1 || b->largura > TELA_MAX || b->altura < 1 || b->altura > TELA_MAX)
        return BCF_ERRO_PROTOCOLO;
    return BCF_OK;
}

/* ======================== Viewer -> agente ======================== */

size_t msg_pedir_tela_montar(uint8_t saida[MSG_PEDIR_TELA_TAM], int inteira)
{
    saida[0] = MSG_PEDIR_TELA;
    saida[1] = inteira ? 1 : 0;
    return MSG_PEDIR_TELA_TAM;
}

int msg_pedir_tela_ler(const uint8_t *t, size_t n, int *inteira)
{
    leitor l;
    uint8_t v;
    if (comecar(&l, t, n, MSG_PEDIR_TELA) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    v = leitor_u8(&l);
    if (l.erro || v > 1)
        return BCF_ERRO_PROTOCOLO;
    *inteira = v;
    return BCF_OK;
}

size_t msg_mouse_montar(uint8_t saida[MSG_MOUSE_TAM], const msg_mouse *m)
{
    saida[0] = MSG_MOUSE;
    gravar_u16(saida + 1, m->x);
    gravar_u16(saida + 3, m->y);
    saida[5] = m->botoes;
    gravar_u16(saida + 6, (uint16_t)m->roda);
    return MSG_MOUSE_TAM;
}

int msg_mouse_ler(const uint8_t *t, size_t n, msg_mouse *m)
{
    leitor l;
    uint16_t roda;
    if (comecar(&l, t, n, MSG_MOUSE) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    m->x = leitor_u16(&l);
    m->y = leitor_u16(&l);
    m->botoes = leitor_u8(&l);
    roda = leitor_u16(&l);
    /* i16 em complemento de dois, sem depender de conversão definida pela implementação. */
    m->roda = roda < 0x8000u ? (int16_t)roda : (int16_t)(-(int32_t)(0x10000u - roda));
    return l.erro ? BCF_ERRO_PROTOCOLO : BCF_OK;
}

size_t msg_tecla_montar(uint8_t saida[MSG_TECLA_TAM], const msg_tecla *k)
{
    saida[0] = MSG_TECLA;
    gravar_u16(saida + 1, k->vk);
    gravar_u16(saida + 3, k->scan);
    saida[5] = k->flags;
    return MSG_TECLA_TAM;
}

int msg_tecla_ler(const uint8_t *t, size_t n, msg_tecla *k)
{
    leitor l;
    if (comecar(&l, t, n, MSG_TECLA) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    k->vk = leitor_u16(&l);
    k->scan = leitor_u16(&l);
    k->flags = leitor_u8(&l);
    return l.erro ? BCF_ERRO_PROTOCOLO : BCF_OK;
}

size_t msg_simples_montar(uint8_t saida[MSG_SIMPLES_TAM], uint8_t tipo)
{
    saida[0] = tipo;
    return MSG_SIMPLES_TAM;
}

/* ======================== Agente -> viewer ======================== */

size_t msg_aviso_montar(uint8_t saida[MSG_AVISO_MAX], const char *texto)
{
    saida[0] = MSG_AVISO;
    return 1 + gravar_texto(saida + 1, texto);
}

int msg_aviso_ler(const uint8_t *t, size_t n, char texto[BCF_TEXTO_MAX + 1])
{
    leitor l;
    texto[0] = 0;
    if (comecar(&l, t, n, MSG_AVISO) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    leitor_texto(&l, texto);
    return l.erro ? BCF_ERRO_PROTOCOLO : BCF_OK;
}

size_t msg_tela_vazia_montar(uint8_t saida[MSG_TELA_CABECALHO], uint16_t largura, uint16_t altura)
{
    saida[0] = MSG_TELA;
    gravar_u16(saida + 1, largura);
    gravar_u16(saida + 3, altura);
    gravar_u16(saida + 5, 0);
    return MSG_TELA_CABECALHO;
}

int msg_tela_ler_cabecalho(const uint8_t *t, size_t n, uint16_t *largura, uint16_t *altura, uint16_t *quantidade)
{
    leitor l;
    uint16_t la, al, q;
    if (comecar(&l, t, n, MSG_TELA) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    la = leitor_u16(&l);
    al = leitor_u16(&l);
    q = leitor_u16(&l);
    if (l.erro || la < 1 || la > TELA_MAX || al < 1 || al > TELA_MAX)
        return BCF_ERRO_PROTOCOLO;
    *largura = la;
    *altura = al;
    *quantidade = q;
    return BCF_OK;
}

/* ======================== Seção 6 ======================== */

/* Confere um item (flags, tamanho, caminho). */
static int conferir_item(uint64_t tamanho, uint8_t flags, const char *caminho, size_t n)
{
    if (flags & ~ITEM_PASTA)
        return BCF_ERRO_LIMITE;
    if ((flags & ITEM_PASTA) && tamanho != 0)
        return BCF_ERRO_LIMITE;
    if (tamanho > TRANSF_TOTAL_MAX)
        return BCF_ERRO_LIMITE;
    if (!caminho_relativo_valido(caminho, n))
        return BCF_ERRO_CAMINHO;
    return BCF_OK;
}

int transf_lista_conferir(const transf_item *itens, uint32_t quantidade, uint64_t *total)
{
    uint64_t soma = 0;
    if (quantidade > TRANSF_ITENS_MAX || (quantidade > 0 && !itens))
        return BCF_ERRO_LIMITE;
    for (uint32_t i = 0; i < quantidade; i++) {
        int r;
        if (!itens[i].caminho)
            return BCF_ERRO_CAMINHO;
        r = conferir_item(itens[i].tamanho, itens[i].flags, itens[i].caminho, strlen(itens[i].caminho));
        if (r != BCF_OK)
            return r;
        /* cada tamanho <= 4 GiB e no máximo 10 000 itens: a soma não transborda u64. */
        soma += itens[i].tamanho;
        if (soma > TRANSF_TOTAL_MAX)
            return BCF_ERRO_LIMITE;
    }
    if (total)
        *total = soma;
    return BCF_OK;
}

size_t msg_area_texto_montar(uint8_t *saida, const char *texto, size_t n)
{
    if (n > AREA_TEXTO_MAX || (n > 0 && !texto))
        return 0;
    if (n > 0 && texto != (const char *)saida + MSG_AREA_TEXTO_CABECALHO)
        memmove(saida + MSG_AREA_TEXTO_CABECALHO, texto, n);
    saida[0] = MSG_AREA_TEXTO;
    gravar_u32(saida + 1, (uint32_t)n);
    return MSG_AREA_TEXTO_CABECALHO + n;
}

int msg_area_texto_ler(const uint8_t *t, size_t n, const char **texto, size_t *n_texto)
{
    leitor l;
    uint32_t tam;
    const uint8_t *p;
    if (comecar(&l, t, n, MSG_AREA_TEXTO) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    tam = leitor_u32(&l);
    if (l.erro)
        return BCF_ERRO_PROTOCOLO;
    if (tam > AREA_TEXTO_MAX)
        return BCF_ERRO_LIMITE;
    p = leitor_bytes(&l, tam);
    if (!p)
        return BCF_ERRO_PROTOCOLO;
    *texto = (const char *)p;
    *n_texto = tam;
    return BCF_OK;
}

int msg_area_arquivos_montar(uint32_t geracao, const transf_item *itens, uint32_t quantidade, uint8_t **quadro,
                             size_t *n_texto)
{
    uint64_t total;
    size_t tam = 17, pos;
    uint8_t *q;
    int r = transf_lista_conferir(itens, quantidade, &total);
    if (r != BCF_OK)
        return r;
    /* Caminhos conferidos (até 1024 bytes cada, até 10 000 itens): no máximo ~10,4 MB, cabe em size_t. */
    for (uint32_t i = 0; i < quantidade; i++)
        tam += 11 + strlen(itens[i].caminho);
    q = malloc(QUADRO_CABECALHO + tam);
    if (!q)
        return BCF_ERRO_MEMORIA;
    pos = QUADRO_CABECALHO;
    q[pos] = MSG_AREA_ARQUIVOS;
    gravar_u32(q + pos + 1, geracao);
    gravar_u32(q + pos + 5, quantidade);
    gravar_u64(q + pos + 9, total);
    pos += 17;
    for (uint32_t i = 0; i < quantidade; i++) {
        size_t c = strlen(itens[i].caminho);
        gravar_u64(q + pos, itens[i].tamanho);
        q[pos + 8] = itens[i].flags;
        gravar_u16(q + pos + 9, (uint16_t)c);
        memcpy(q + pos + 11, itens[i].caminho, c);
        pos += 11 + c;
    }
    *quadro = q;
    *n_texto = tam;
    return BCF_OK;
}

int msg_area_arquivos_ler(const uint8_t *t, size_t n, msg_area_arquivos *a)
{
    leitor l;
    uint64_t soma = 0;
    int semantica = BCF_OK; /* primeiro erro de conteúdo (limite ou caminho) achado */
    if (comecar(&l, t, n, MSG_AREA_ARQUIVOS) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    memset(a, 0, sizeof(*a));
    a->geracao = leitor_u32(&l);
    a->quantidade = leitor_u32(&l);
    a->total = leitor_u64(&l);
    if (l.erro)
        return BCF_ERRO_PROTOCOLO;
    if (a->quantidade > TRANSF_ITENS_MAX || a->total > TRANSF_TOTAL_MAX)
        return BCF_ERRO_LIMITE;
    a->l = l; /* o percurso recomeça daqui */
    for (uint32_t i = 0; i < a->quantidade; i++) {
        uint64_t tamanho = leitor_u64(&l);
        uint8_t flags = leitor_u8(&l);
        uint16_t c = leitor_u16(&l);
        const uint8_t *caminho = leitor_bytes(&l, c);
        if (l.erro)
            return BCF_ERRO_PROTOCOLO;
        if (semantica == BCF_OK) {
            semantica = conferir_item(tamanho, flags, (const char *)caminho, c);
            soma += tamanho; /* <= 10 000 * 4 GiB: não transborda */
        }
    }
    if (semantica != BCF_OK)
        return semantica;
    if (soma != a->total)
        return BCF_ERRO_LIMITE;
    return BCF_OK;
}

int msg_area_arquivos_proximo(msg_area_arquivos *a, transf_item *item)
{
    uint16_t c;
    const uint8_t *p;
    if (a->entregues >= a->quantidade)
        return 0;
    item->tamanho = leitor_u64(&a->l);
    item->flags = leitor_u8(&a->l);
    c = leitor_u16(&a->l);
    p = leitor_bytes(&a->l, c);
    /* Já conferido em msg_area_arquivos_ler; a checagem fica por segurança (uso sem ler antes). */
    if (a->l.erro || c > CAMINHO_MAX)
        return 0;
    memcpy(a->caminho, p, c);
    a->caminho[c] = 0;
    item->caminho = a->caminho;
    a->entregues++;
    return 1;
}

size_t msg_pedir_arquivos_montar(uint8_t saida[MSG_PEDIR_ARQUIVOS_TAM], uint32_t geracao)
{
    saida[0] = MSG_PEDIR_ARQUIVOS;
    gravar_u32(saida + 1, geracao);
    return MSG_PEDIR_ARQUIVOS_TAM;
}

int msg_pedir_arquivos_ler(const uint8_t *t, size_t n, uint32_t *geracao)
{
    leitor l;
    if (comecar(&l, t, n, MSG_PEDIR_ARQUIVOS) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    *geracao = leitor_u32(&l);
    return l.erro ? BCF_ERRO_PROTOCOLO : BCF_OK;
}

size_t msg_transf_inicio_montar(uint8_t saida[MSG_TRANSF_INICIO_TAM], const msg_transf_inicio *i)
{
    saida[0] = MSG_TRANSF_INICIO;
    gravar_u32(saida + 1, i->id);
    saida[5] = i->motivo;
    gravar_u16(saida + 6, i->x);
    gravar_u16(saida + 8, i->y);
    gravar_u32(saida + 10, i->quantidade);
    gravar_u64(saida + 14, i->total);
    return MSG_TRANSF_INICIO_TAM;
}

int msg_transf_inicio_ler(const uint8_t *t, size_t n, msg_transf_inicio *i)
{
    leitor l;
    if (comecar(&l, t, n, MSG_TRANSF_INICIO) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    i->id = leitor_u32(&l);
    i->motivo = leitor_u8(&l);
    i->x = leitor_u16(&l);
    i->y = leitor_u16(&l);
    i->quantidade = leitor_u32(&l);
    i->total = leitor_u64(&l);
    if (l.erro)
        return BCF_ERRO_PROTOCOLO;
    if (i->motivo > TRANSF_MOTIVO_SOLTAR || (i->motivo == TRANSF_MOTIVO_COLAR && (i->x != 0 || i->y != 0))
        || i->quantidade > TRANSF_ITENS_MAX || i->total > TRANSF_TOTAL_MAX)
        return BCF_ERRO_LIMITE;
    return BCF_OK;
}

size_t msg_transf_item_montar(uint8_t saida[MSG_TRANSF_ITEM_MAX], uint32_t id, uint32_t indice,
                              const transf_item *item)
{
    size_t c = item->caminho ? strlen(item->caminho) : 0;
    if (c > CAMINHO_MAX)
        return 0;
    saida[0] = MSG_TRANSF_ITEM;
    gravar_u32(saida + 1, id);
    gravar_u32(saida + 5, indice);
    gravar_u64(saida + 9, item->tamanho);
    saida[17] = item->flags;
    gravar_u16(saida + 18, (uint16_t)c);
    if (c)
        memcpy(saida + 20, item->caminho, c);
    return 20 + c;
}

int msg_transf_item_ler(const uint8_t *t, size_t n, uint32_t *id, uint32_t *indice, transf_item *item,
                        char caminho[CAMINHO_MAX + 1])
{
    leitor l;
    uint16_t c;
    const uint8_t *p;
    if (comecar(&l, t, n, MSG_TRANSF_ITEM) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    *id = leitor_u32(&l);
    *indice = leitor_u32(&l);
    item->tamanho = leitor_u64(&l);
    item->flags = leitor_u8(&l);
    c = leitor_u16(&l);
    p = leitor_bytes(&l, c);
    caminho[0] = 0;
    item->caminho = caminho;
    if (l.erro)
        return BCF_ERRO_PROTOCOLO;
    if (c > CAMINHO_MAX)
        return BCF_ERRO_CAMINHO;
    memcpy(caminho, p, c);
    caminho[c] = 0;
    return conferir_item(item->tamanho, item->flags, caminho, c);
}

size_t msg_transf_dados_montar(uint8_t *saida, uint32_t id, const uint8_t *dados, size_t n)
{
    if (n < 1 || n > TRANSF_DADOS_MAX || !dados)
        return 0;
    if (dados != saida + MSG_TRANSF_DADOS_CABECALHO)
        memmove(saida + MSG_TRANSF_DADOS_CABECALHO, dados, n);
    saida[0] = MSG_TRANSF_DADOS;
    gravar_u32(saida + 1, id);
    return MSG_TRANSF_DADOS_CABECALHO + n;
}

int msg_transf_dados_ler(const uint8_t *t, size_t n, uint32_t *id, const uint8_t **dados, size_t *n_dados)
{
    leitor l;
    if (comecar(&l, t, n, MSG_TRANSF_DADOS) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    *id = leitor_u32(&l);
    if (l.erro || leitor_resto(&l) < 1)
        return BCF_ERRO_PROTOCOLO;
    *n_dados = leitor_resto(&l);
    *dados = l.p + l.pos;
    if (*n_dados > TRANSF_DADOS_MAX)
        return BCF_ERRO_LIMITE;
    return BCF_OK;
}

size_t msg_transf_fim_montar(uint8_t saida[MSG_TRANSF_FIM_TAM], uint32_t id)
{
    saida[0] = MSG_TRANSF_FIM;
    gravar_u32(saida + 1, id);
    return MSG_TRANSF_FIM_TAM;
}

int msg_transf_fim_ler(const uint8_t *t, size_t n, uint32_t *id)
{
    leitor l;
    if (comecar(&l, t, n, MSG_TRANSF_FIM) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    *id = leitor_u32(&l);
    return l.erro ? BCF_ERRO_PROTOCOLO : BCF_OK;
}

size_t msg_transf_cancelar_montar(uint8_t saida[MSG_TRANSF_CANCELAR_MAX], uint32_t id, const char *texto)
{
    saida[0] = MSG_TRANSF_CANCELAR;
    gravar_u32(saida + 1, id);
    return 5 + gravar_texto(saida + 5, texto);
}

int msg_transf_cancelar_ler(const uint8_t *t, size_t n, uint32_t *id, char texto[BCF_TEXTO_MAX + 1])
{
    leitor l;
    texto[0] = 0;
    if (comecar(&l, t, n, MSG_TRANSF_CANCELAR) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    *id = leitor_u32(&l);
    leitor_texto(&l, texto);
    return l.erro ? BCF_ERRO_PROTOCOLO : BCF_OK;
}

size_t msg_transf_resultado_montar(uint8_t saida[MSG_TRANSF_RESULTADO_MAX], uint32_t id, int situacao,
                                   const char *texto)
{
    saida[0] = MSG_TRANSF_RESULTADO;
    gravar_u32(saida + 1, id);
    saida[5] = (uint8_t)situacao;
    return 6 + gravar_texto(saida + 6, texto);
}

int msg_transf_resultado_ler(const uint8_t *t, size_t n, uint32_t *id, int *situacao, char texto[BCF_TEXTO_MAX + 1])
{
    leitor l;
    uint8_t s;
    texto[0] = 0;
    if (comecar(&l, t, n, MSG_TRANSF_RESULTADO) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    *id = leitor_u32(&l);
    s = leitor_u8(&l);
    leitor_texto(&l, texto);
    if (l.erro || s > TRANSF_RECUSADO)
        return BCF_ERRO_PROTOCOLO;
    *situacao = s;
    return BCF_OK;
}

/* ======================== Textos ======================== */

const char *bcf_texto_erro(int codigo)
{
    switch (codigo) {
    case BCF_OK: return "Tudo certo";
    case BCF_ERRO_REDE: return "A conexão caiu";
    case BCF_ERRO_PROTOCOLO: return "O outro lado respondeu fora do protocolo do BCF Viewer";
    case BCF_ERRO_SENHA: return "Senha incorreta";
    case BCF_ERRO_MEMORIA: return "Faltou memória";
    case BCF_ERRO_VERSAO: return "Versão diferente do BCF Viewer";
    case BCF_ERRO_LIMITE: return "Fora dos limites do BCF Viewer";
    case BCF_ERRO_CAMINHO: return "Nome de arquivo não permitido";
    default: return "Erro";
    }
}

const char *bcf_texto_situacao(int situacao)
{
    switch (situacao) {
    case SITUACAO_PODE_ENTRAR: return "Pode entrar";
    case SITUACAO_SEM_SENHA: return "A máquina ainda não tem a senha do BCF Viewer: rode o trocar-senha.cmd nela";
    case SITUACAO_TENTATIVAS: return "Muitas tentativas erradas: espere 5 minutos e tente de novo";
    case SITUACAO_VERSAO:
        return "A máquina tem outra versão do BCF Viewer: use o programa do PC do mesmo pacote do agente";
    case SITUACAO_OCUPADA:
        return "A máquina já está sendo acessada por outro PC. Se foi a sua conexão que caiu agora, espere meio "
               "minuto e tente de novo";
    default: return "Situação desconhecida";
    }
}

const char *bcf_texto_transf(int situacao)
{
    switch (situacao) {
    case TRANSF_FEITO: return "Feito";
    case TRANSF_CANCELADO: return "Cancelado";
    case TRANSF_SEM_ESPACO: return "Sem espaço no disco";
    case TRANSF_ERRO_GRAVAR: return "Erro ao gravar";
    case TRANSF_RECUSADO: return "Recusado";
    default: return "Situação desconhecida";
    }
}
