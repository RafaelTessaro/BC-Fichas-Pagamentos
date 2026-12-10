/*
 * tela.c - ladrilhos 64x64, mensagem TELA (codificar no agente, aplicar no viewer).
 */
#include <stdlib.h>
#include <string.h>

#include "../terceiros/miniz/miniz.h"
#include "bytes.h"
#include "mensagens.h"
#include "tela.h"

size_t tela_bytes(uint16_t largura, uint16_t altura)
{
    if (largura < 1 || largura > TELA_MAX || altura < 1 || altura > TELA_MAX)
        return 0;
    /* no máximo 8192 * 8192 * 4 = 256 MiB: cabe em size_t de 32 bits */
    return (size_t)largura * altura * 4u;
}

uint16_t tela_mouse_absoluto(uint16_t x, uint16_t largura)
{
    if (largura <= 1)
        return 0;
    if (x > largura - 1u)
        x = (uint16_t)(largura - 1u);
    return (uint16_t)((uint32_t)x * 65535u / (largura - 1u));
}

static size_t ladrilhos(uint16_t n)
{
    return ((size_t)n + TELA_LADRILHO - 1) / TELA_LADRILHO;
}

static void liberar_tela(tela_estado *e)
{
    free(e->anterior);
    free(e->pendente);
    free(e->rets);
    free(e->bgr);
    e->anterior = NULL;
    e->pendente = NULL;
    e->rets = NULL;
    e->bgr = NULL;
    e->n_rets = 0;
    e->largura = 0;
    e->altura = 0;
}

void tela_estado_iniciar(tela_estado *e)
{
    memset(e, 0, sizeof(*e));
}

void tela_estado_liberar(tela_estado *e)
{
    if (!e)
        return;
    liberar_tela(e);
    free(e->quadro);
    memset(e, 0, sizeof(*e));
}

void tela_pedir_inteira(tela_estado *e)
{
    if (e && e->pendente)
        memset(e->pendente, 1, ladrilhos(e->largura) * ladrilhos(e->altura));
}

static int ladrilho_diferente(const uint8_t *a, const uint8_t *b, uint16_t largura, size_t x0, size_t y0, size_t w,
                              size_t h)
{
    size_t passo = (size_t)largura * 4u;
    size_t ofs = (y0 * largura + x0) * 4u;
    for (size_t r = 0; r < h; r++, ofs += passo)
        if (memcmp(a + ofs, b + ofs, w * 4u) != 0)
            return 1;
    return 0;
}

int tela_comparar(tela_estado *e, const uint8_t *captura, uint16_t largura, uint16_t altura)
{
    size_t tx, ty, n = 0;
    if (!e || !captura || tela_bytes(largura, altura) == 0)
        return BCF_ERRO;
    tx = ladrilhos(largura);
    ty = ladrilhos(altura);
    if (largura != e->largura || altura != e->altura || !e->anterior) {
        /* Tela nova (ou tamanho novo): tudo pendente. */
        liberar_tela(e);
        e->anterior = calloc(tela_bytes(largura, altura), 1);
        e->pendente = malloc(tx * ty);
        e->rets = malloc(sizeof(tela_ret) * ((tx + 1) / 2) * ty);  /* no máximo ceil(tx/2) por fileira */
        e->bgr = malloc((size_t)largura * TELA_LADRILHO * 3u);
        if (!e->anterior || !e->pendente || !e->rets || !e->bgr) {
            liberar_tela(e);
            return BCF_ERRO_MEMORIA;
        }
        memset(e->pendente, 1, tx * ty);
        e->largura = largura;
        e->altura = altura;
        e->fileira_inicio = 0;
    }
    if (e->fileira_inicio >= ty)
        e->fileira_inicio = 0;

    for (size_t k = 0; k < ty; k++) {
        size_t fy = (e->fileira_inicio + k) % ty;
        size_t y0 = fy * TELA_LADRILHO;
        size_t h = altura - y0 < TELA_LADRILHO ? altura - y0 : TELA_LADRILHO;
        size_t comeco = 0;
        int correndo = 0;
        for (size_t fx = 0; fx <= tx; fx++) {
            int mudou = 0;
            if (fx < tx) {
                size_t x0 = fx * TELA_LADRILHO;
                size_t w = largura - x0 < TELA_LADRILHO ? largura - x0 : TELA_LADRILHO;
                mudou = e->pendente[fy * tx + fx] || ladrilho_diferente(e->anterior, captura, largura, x0, y0, w, h);
            }
            if (mudou && !correndo) {
                comeco = fx;
                correndo = 1;
            } else if (!mudou && correndo) {
                size_t fim = fx * TELA_LADRILHO < largura ? fx * TELA_LADRILHO : largura;
                tela_ret *r = &e->rets[n++];
                r->x = (uint16_t)(comeco * TELA_LADRILHO);
                r->y = (uint16_t)y0;
                r->l = (uint16_t)(fim - comeco * TELA_LADRILHO);
                r->a = (uint16_t)h;
                correndo = 0;
            }
        }
    }
    e->n_rets = n;
    return (int)n;
}

/* Garante 'precisa' bytes no buffer da mensagem (mantendo o que já foi escrito). */
static int garantir(tela_estado *e, size_t precisa)
{
    uint8_t *novo;
    size_t cap;
    if (precisa <= e->cap_quadro)
        return BCF_OK;
    cap = precisa + precisa / 4u;
    novo = realloc(e->quadro, cap);
    if (!novo)
        return BCF_ERRO_MEMORIA;
    e->quadro = novo;
    e->cap_quadro = cap;
    return BCF_OK;
}

/* Copia o retângulo para BGR (3 bytes por pixel). Devolve 1 se ele tem uma cor só. */
static int extrair_bgr(uint8_t *bgr, const uint8_t *captura, uint16_t largura, const tela_ret *r)
{
    const uint8_t *p0 = captura + ((size_t)r->y * largura + r->x) * 4u;
    uint8_t b = p0[0], g = p0[1], v = p0[2];
    int solida = 1;
    uint8_t *d = bgr;
    for (size_t lin = 0; lin < r->a; lin++) {
        const uint8_t *p = captura + (((size_t)r->y + lin) * largura + r->x) * 4u;
        for (size_t c = 0; c < r->l; c++, p += 4, d += 3) {
            d[0] = p[0];
            d[1] = p[1];
            d[2] = p[2];
            if (p[0] != b || p[1] != g || p[2] != v)
                solida = 0;
        }
    }
    return solida;
}

/* O retângulo foi mandado: vira "última tela mandada" e deixa de estar pendente. */
static void marcar_mandado(tela_estado *e, const uint8_t *captura, const tela_ret *r)
{
    size_t tx = ladrilhos(e->largura);
    size_t passo = (size_t)e->largura * 4u;
    size_t ofs = ((size_t)r->y * e->largura + r->x) * 4u;
    for (size_t lin = 0; lin < r->a; lin++, ofs += passo)
        memcpy(e->anterior + ofs, captura + ofs, (size_t)r->l * 4u);
    for (size_t fx = r->x / TELA_LADRILHO; fx <= ((size_t)r->x + r->l - 1u) / TELA_LADRILHO; fx++)
        e->pendente[(size_t)(r->y / TELA_LADRILHO) * tx + fx] = 0;
}

int tela_codificar_retangulos(tela_estado *e, const uint8_t *captura, size_t limite, uint8_t **quadro,
                              size_t *n_texto, size_t *codificados)
{
    size_t pos, cont = 0;
    int cortou = 0;
    uint8_t *t;

    if (!e || !captura || !quadro || !n_texto || !e->anterior)
        return BCF_ERRO;
    if (limite > QUADRO_TEXTO_MAX)
        limite = QUADRO_TEXTO_MAX;
    if (garantir(e, QUADRO_CABECALHO + MSG_TELA_CABECALHO) != BCF_OK)
        return BCF_ERRO_MEMORIA;
    pos = QUADRO_CABECALHO + MSG_TELA_CABECALHO;

    for (size_t i = 0; i < e->n_rets; i++) {
        const tela_ret *r = &e->rets[i];
        size_t bruto = (size_t)r->l * r->a * 3u;  /* até 8192 * 64 * 3 */
        size_t tam_dados;
        uint8_t codif;
        if (extrair_bgr(e->bgr, captura, e->largura, r)) {
            if (garantir(e, pos + MSG_TELA_RET_CABECALHO + 3u) != BCF_OK)
                return BCF_ERRO_MEMORIA;
            memcpy(e->quadro + pos + MSG_TELA_RET_CABECALHO, e->bgr, 3);
            tam_dados = 3;
            codif = TELA_CODIF_SOLIDA;
        } else {
            mz_ulong maximo = mz_compressBound((mz_ulong)bruto), saida = maximo;
            if (garantir(e, pos + MSG_TELA_RET_CABECALHO + (size_t)maximo) != BCF_OK)
                return BCF_ERRO_MEMORIA;
            if (mz_compress2(e->quadro + pos + MSG_TELA_RET_CABECALHO, &saida, e->bgr, (mz_ulong)bruto, 1) != MZ_OK)
                return BCF_ERRO;
            tam_dados = (size_t)saida;
            codif = TELA_CODIF_ZLIB;
        }
        if (cont > 0 && (pos - QUADRO_CABECALHO) + MSG_TELA_RET_CABECALHO + tam_dados > limite) {
            /* Não coube: fica para a próxima TELA, que começa por esta fileira. */
            e->fileira_inicio = (uint16_t)(r->y / TELA_LADRILHO);
            cortou = 1;
            break;
        }
        t = e->quadro + pos;
        gravar_u16(t, r->x);
        gravar_u16(t + 2, r->y);
        gravar_u16(t + 4, r->l);
        gravar_u16(t + 6, r->a);
        t[8] = codif;
        gravar_u32(t + 9, (uint32_t)tam_dados);
        pos += MSG_TELA_RET_CABECALHO + tam_dados;
        cont++;
    }
    /* Só agora (a mensagem ficou pronta): os que entraram viram "última tela mandada". Numa falha acima nada foi
     * marcado e tudo continua pendente para a próxima TELA. */
    for (size_t i = 0; i < cont; i++)
        marcar_mandado(e, captura, &e->rets[i]);
    if (!cortou)
        e->fileira_inicio = 0;

    t = e->quadro + QUADRO_CABECALHO;
    t[0] = MSG_TELA;
    gravar_u16(t + 1, e->largura);
    gravar_u16(t + 3, e->altura);
    gravar_u16(t + 5, (uint16_t)cont);
    *quadro = e->quadro;
    *n_texto = pos - QUADRO_CABECALHO;
    if (codificados)
        *codificados = cont;
    return BCF_OK;
}

static void pintar_linha_bgr(uint8_t *destino, const uint8_t *bgr, size_t w)
{
    for (size_t c = 0; c < w; c++, destino += 4, bgr += 3) {
        destino[0] = bgr[0];
        destino[1] = bgr[1];
        destino[2] = bgr[2];
        destino[3] = 0;
    }
}

/* Descomprime direto no quadro, linha a linha, exigindo exatamente w * h * 3 bytes e nada depois. */
static int inflar(mz_stream *z, const uint8_t *dados, uint32_t tam, uint8_t *quadro, uint16_t largura, uint16_t x,
                  uint16_t y, uint16_t w, uint16_t h, uint8_t *linha)
{
    int terminou = 0;
    z->next_in = dados;
    z->avail_in = tam;
    for (size_t lin = 0; lin < h; lin++) {
        z->next_out = linha;
        z->avail_out = (unsigned)w * 3u;
        while (z->avail_out > 0) {
            unsigned antes_in = z->avail_in, antes_out = z->avail_out;
            int s;
            if (terminou)
                return BCF_ERRO_PROTOCOLO;  /* acabou antes de l * a * 3 */
            s = mz_inflate(z, MZ_NO_FLUSH);
            if (s == MZ_STREAM_END)
                terminou = 1;
            else if (s != MZ_OK || (z->avail_in == antes_in && z->avail_out == antes_out))
                return BCF_ERRO_PROTOCOLO;
        }
        pintar_linha_bgr(quadro + (((size_t)y + lin) * largura + x) * 4u, linha, w);
    }
    if (!terminou) {
        /* Tem de acabar aqui: sem mais nenhum byte descomprimido. */
        uint8_t sobra;
        int s;
        z->next_out = &sobra;
        z->avail_out = 1;
        s = mz_inflate(z, MZ_NO_FLUSH);
        if (s != MZ_STREAM_END || z->avail_out != 1)
            return BCF_ERRO_PROTOCOLO;
    }
    if (z->avail_in != 0)
        return BCF_ERRO_PROTOCOLO;  /* lixo depois do zlib */
    return BCF_OK;
}

int tela_aplicar_retangulos(uint8_t *quadro, uint16_t largura, uint16_t altura, const uint8_t *t, size_t n)
{
    leitor l;
    uint16_t la, al, q;
    uint64_t area = 0;
    mz_stream z;
    int z_iniciado = 0, r = BCF_OK;
    uint8_t *linha = NULL;

    if (!quadro || msg_tela_ler_cabecalho(t, n, &la, &al, &q) != BCF_OK || la != largura || al != altura)
        return BCF_ERRO_PROTOCOLO;
    leitor_iniciar(&l, t + MSG_TELA_CABECALHO, n - MSG_TELA_CABECALHO);
    for (uint16_t i = 0; i < q && r == BCF_OK; i++) {
        uint16_t x = leitor_u16(&l), y = leitor_u16(&l), w = leitor_u16(&l), h = leitor_u16(&l);
        uint8_t codif = leitor_u8(&l);
        uint32_t tam = leitor_u32(&l);
        const uint8_t *dados = leitor_bytes(&l, tam);
        area += (uint64_t)w * h;  /* o agente nunca sobrepõe retângulos: mais que 2 telas de pixels é abuso */
        if (l.erro || w == 0 || h == 0 || (uint32_t)x + w > largura || (uint32_t)y + h > altura
            || area > 2u * (uint64_t)largura * altura) {
            r = BCF_ERRO_PROTOCOLO;
        } else if (codif == TELA_CODIF_SOLIDA) {
            if (tam != 3) {
                r = BCF_ERRO_PROTOCOLO;
                break;
            }
            for (size_t lin = 0; lin < h; lin++) {
                uint8_t *d = quadro + (((size_t)y + lin) * largura + x) * 4u;
                for (size_t c = 0; c < w; c++, d += 4) {
                    d[0] = dados[0];
                    d[1] = dados[1];
                    d[2] = dados[2];
                    d[3] = 0;
                }
            }
        } else if (codif == TELA_CODIF_ZLIB) {
            if (!linha) {
                linha = malloc((size_t)largura * 3u);
                if (!linha) {
                    r = BCF_ERRO_MEMORIA;
                    break;
                }
            }
            if (!z_iniciado) {
                memset(&z, 0, sizeof(z));
                if (mz_inflateInit(&z) != MZ_OK) {
                    r = BCF_ERRO_MEMORIA;
                    break;
                }
                z_iniciado = 1;
            } else if (mz_inflateReset(&z) != MZ_OK) {
                r = BCF_ERRO_PROTOCOLO;
                break;
            }
            r = inflar(&z, dados, tam, quadro, largura, x, y, w, h, linha);
        } else {
            r = BCF_ERRO_PROTOCOLO;
        }
    }
    if (z_iniciado)
        mz_inflateEnd(&z);
    free(linha);
    return r;
}
