/*
 * testes_comum.c - testes de unidade de comum/ (Linux com gcc e Windows com mingw).
 *
 * Uso: testes_comum [pasta para arquivos temporários] (padrão: pasta atual). Sai com 0 se tudo passou.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../comum/aleatorio.h"
#include "../comum/bytes.h"
#include "../comum/caminho.h"
#include "../comum/enderecos.h"
#include "../comum/mensagens.h"
#include "../comum/procura.h"
#include "../comum/senha.h"
#include "../comum/sessao.h"
#include "../comum/tela.h"
#include "../comum/transf.h"
#include "../terceiros/miniz/miniz.h"
#include "../terceiros/monocypher/monocypher.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

/* ======================== Mini estrutura de testes ======================== */

static int total_conferidos = 0;
static int total_falhas = 0;

static int conferir(int ok, const char *expr, const char *arquivo, int linha)
{
    total_conferidos++;
    if (!ok) {
        total_falhas++;
        printf("FALHOU: %s:%d: %s\n", arquivo, linha, expr);
    }
    return ok;
}

#define CONFERIR(c) conferir((c) ? 1 : 0, #c, __FILE__, __LINE__)
#define IGUAL(a, b) conferir((a) == (b), #a " == " #b, __FILE__, __LINE__)

static const char *pasta_temporaria = ".";

/* Gerador previsível (xorshift64*) para imagens e dados de teste. */
static uint64_t semente = 0x9E3779B97F4A7C15ull;

static uint32_t sorteio(void)
{
    semente ^= semente >> 12;
    semente ^= semente << 25;
    semente ^= semente >> 27;
    return (uint32_t)((semente * 0x2545F4914F6CDD1Dull) >> 32);
}

static void sortear_bytes(uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        p[i] = (uint8_t)sorteio();
}

static void hex_para_bytes(const char *hex, uint8_t *saida, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        saida[i] = (uint8_t)v;
    }
}

static void imprimir_hex(const char *nome, const uint8_t *p, size_t n)
{
    printf("%s = ", nome);
    for (size_t i = 0; i < n; i++)
        printf("%02x", p[i]);
    printf("\n");
}

/* ======================== Linhas de execução e canos em memória ======================== */

#ifdef _WIN32
typedef CRITICAL_SECTION trava_t;
typedef CONDITION_VARIABLE cond_t;
static void trava_iniciar(trava_t *t) { InitializeCriticalSection(t); }
static void trava_fim(trava_t *t) { DeleteCriticalSection(t); }
static void travar(trava_t *t) { EnterCriticalSection(t); }
static void destravar(trava_t *t) { LeaveCriticalSection(t); }
static void cond_iniciar(cond_t *c) { InitializeConditionVariable(c); }
static void cond_fim(cond_t *c) { (void)c; }
static void cond_avisar(cond_t *c) { WakeAllConditionVariable(c); }
/* 0 = acordou, -1 = tempo */
static int cond_esperar(cond_t *c, trava_t *t, unsigned ms) { return SleepConditionVariableCS(c, t, ms) ? 0 : -1; }

typedef struct { void (*f)(void *); void *arg; HANDLE h; } linha_t;
static DWORD WINAPI linha_partida(LPVOID p)
{
    linha_t *l = p;
    l->f(l->arg);
    return 0;
}
static void linha_criar(linha_t *l, void (*f)(void *), void *arg)
{
    l->f = f;
    l->arg = arg;
    l->h = CreateThread(NULL, 0, linha_partida, l, 0, NULL);
}
static void linha_esperar(linha_t *l)
{
    WaitForSingleObject(l->h, INFINITE);
    CloseHandle(l->h);
}
#else
typedef pthread_mutex_t trava_t;
typedef pthread_cond_t cond_t;
static void trava_iniciar(trava_t *t) { pthread_mutex_init(t, NULL); }
static void trava_fim(trava_t *t) { pthread_mutex_destroy(t); }
static void travar(trava_t *t) { pthread_mutex_lock(t); }
static void destravar(trava_t *t) { pthread_mutex_unlock(t); }
static void cond_iniciar(cond_t *c) { pthread_cond_init(c, NULL); }
static void cond_fim(cond_t *c) { pthread_cond_destroy(c); }
static void cond_avisar(cond_t *c) { pthread_cond_broadcast(c); }
static int cond_esperar(cond_t *c, trava_t *t, unsigned ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000u;
    ts.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return pthread_cond_timedwait(c, t, &ts) == 0 ? 0 : -1;
}

typedef struct { void (*f)(void *); void *arg; pthread_t h; } linha_t;
static void *linha_partida(void *p)
{
    linha_t *l = p;
    l->f(l->arg);
    return NULL;
}
static void linha_criar(linha_t *l, void (*f)(void *), void *arg)
{
    l->f = f;
    l->arg = arg;
    pthread_create(&l->h, NULL, linha_partida, l);
}
static void linha_esperar(linha_t *l)
{
    pthread_join(l->h, NULL);
}
#endif

/* Cano: fila de bytes num sentido. receber espera até 'espera_ms' pelos bytes (0 = não espera). */
typedef struct cano {
    uint8_t *dados;
    size_t ini, fim, cap;
    int fechado;
    unsigned espera_ms;
    trava_t t;
    cond_t c;
} cano;

typedef struct ponta {
    cano *sai;
    cano *entra;
} ponta;

static void cano_iniciar(cano *c, unsigned espera_ms)
{
    memset(c, 0, sizeof(*c));
    c->espera_ms = espera_ms;
    trava_iniciar(&c->t);
    cond_iniciar(&c->c);
}

static void cano_fim(cano *c)
{
    free(c->dados);
    trava_fim(&c->t);
    cond_fim(&c->c);
}

static void cano_fechar(cano *c)
{
    travar(&c->t);
    c->fechado = 1;
    cond_avisar(&c->c);
    destravar(&c->t);
}

static size_t cano_tamanho(cano *c)
{
    size_t n;
    travar(&c->t);
    n = c->fim - c->ini;
    destravar(&c->t);
    return n;
}

static void cano_por(cano *c, const uint8_t *d, size_t n)
{
    travar(&c->t);
    if (c->fim + n > c->cap) {
        size_t cap = (c->fim + n) * 2 + 64;
        c->dados = realloc(c->dados, cap);
        c->cap = cap;
    }
    if (n)
        memcpy(c->dados + c->fim, d, n);
    c->fim += n;
    cond_avisar(&c->c);
    destravar(&c->t);
}

static int cano_enviar(void *ctx, const uint8_t *d, size_t n)
{
    ponta *p = ctx;
    if (p->sai->fechado)
        return -1;
    cano_por(p->sai, d, n);
    return 0;
}

static int cano_receber(void *ctx, uint8_t *d, size_t n)
{
    ponta *p = ctx;
    cano *c = p->entra;
    unsigned esperou = 0;
    travar(&c->t);
    while (c->fim - c->ini < n && !c->fechado && esperou < c->espera_ms) {
        if (cond_esperar(&c->c, &c->t, 100) != 0)
            esperou += 100;
    }
    if (c->fim - c->ini < n) {
        destravar(&c->t);
        return -1;
    }
    memcpy(d, c->dados + c->ini, n);
    c->ini += n;
    destravar(&c->t);
    return 0;
}

/* Par de canos ligando viewer (v) e agente (a). */
typedef struct ligacao {
    cano va, av;     /* viewer -> agente, agente -> viewer */
    ponta pv, pa;
    bcf_io iov, ioa;
} ligacao;

static void ligacao_iniciar(ligacao *l, unsigned espera_ms)
{
    cano_iniciar(&l->va, espera_ms);
    cano_iniciar(&l->av, espera_ms);
    l->pv.sai = &l->va;
    l->pv.entra = &l->av;
    l->pa.sai = &l->av;
    l->pa.entra = &l->va;
    l->iov.enviar = cano_enviar;
    l->iov.receber = cano_receber;
    l->iov.ctx = &l->pv;
    l->ioa.enviar = cano_enviar;
    l->ioa.receber = cano_receber;
    l->ioa.ctx = &l->pa;
}

static void ligacao_fim(ligacao *l)
{
    cano_fim(&l->va);
    cano_fim(&l->av);
}

/* ======================== bytes e UTF-8 ======================== */

static void teste_bytes(void)
{
    uint8_t b[8];
    leitor l;
    char texto[64];
    static const uint8_t dados[] = {1, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12, 3, 'a', 'b', 'c'};

    gravar_u16(b, 0x1234);
    CONFERIR(b[0] == 0x34 && b[1] == 0x12);
    IGUAL(ler_u16(b), 0x1234);
    gravar_u32(b, 0xA1B2C3D4u);
    CONFERIR(b[0] == 0xD4 && b[3] == 0xA1);
    IGUAL(ler_u32(b), 0xA1B2C3D4u);
    gravar_u64(b, 0x0102030405060708ull);
    CONFERIR(b[0] == 0x08 && b[7] == 0x01);
    IGUAL(ler_u64(b), 0x0102030405060708ull);

    leitor_iniciar(&l, dados, sizeof(dados));
    IGUAL(leitor_u8(&l), 1);
    IGUAL(leitor_u16(&l), 0x1234);
    IGUAL(leitor_u32(&l), 0x12345678u);
    leitor_texto(&l, texto);
    CONFERIR(!l.erro && strcmp(texto, "abc") == 0);
    IGUAL(leitor_resto(&l), 0);
    IGUAL(leitor_u8(&l), 0);
    CONFERIR(l.erro);
    /* depois do erro, tudo devolve 0/NULL */
    CONFERIR(leitor_bytes(&l, 0) == NULL);

    /* texto com tamanho > 63 é erro, mesmo havendo bytes */
    {
        uint8_t t[70];
        memset(t, 'x', sizeof(t));
        t[0] = 64;
        leitor_iniciar(&l, t, sizeof(t));
        leitor_texto(&l, texto);
        CONFERIR(l.erro);
        t[0] = 63;
        leitor_iniciar(&l, t, sizeof(t));
        leitor_texto(&l, texto);
        CONFERIR(!l.erro && strlen(texto) == 63);
        t[0] = 10;
        leitor_iniciar(&l, t, 5);
        leitor_texto(&l, texto);
        CONFERIR(l.erro);
    }
    /* leitor_bytes com tamanho enorme não transborda */
    leitor_iniciar(&l, dados, sizeof(dados));
    leitor_u8(&l);
    CONFERIR(leitor_bytes(&l, (size_t)-1) == NULL && l.erro);

    /* gravar_texto corta em 63 bytes sem partir caractere */
    {
        char longo[100];
        uint8_t saida[70];
        memset(longo, 'a', 62);
        strcpy(longo + 62, "\xc3\xa7z"); /* "ç" ocupa os bytes 62 e 63 */
        IGUAL(gravar_texto(saida, longo), 63);
        IGUAL(saida[0], 62);
        IGUAL(gravar_texto(saida, NULL), 1);
        IGUAL(saida[0], 0);
    }

    CONFERIR(utf8_valido((const uint8_t *)"", 0));
    CONFERIR(utf8_valido((const uint8_t *)"a\xc3\xa7\xe2\x82\xac\xf0\x9f\x98\x80", 10));
    CONFERIR(!utf8_valido((const uint8_t *)"\xff", 1));
    CONFERIR(!utf8_valido((const uint8_t *)"\xc0\xaf", 2));          /* forma longa */
    CONFERIR(!utf8_valido((const uint8_t *)"\xe0\x80\xaf", 3));      /* forma longa */
    CONFERIR(!utf8_valido((const uint8_t *)"\xed\xa0\x80", 3));      /* substituto */
    CONFERIR(!utf8_valido((const uint8_t *)"\xf4\x90\x80\x80", 4));  /* acima de U+10FFFF */
    CONFERIR(!utf8_valido((const uint8_t *)"\xe2\x82", 2));          /* cortado */
    CONFERIR(!utf8_valido((const uint8_t *)"\x80", 1));
    CONFERIR(!utf8_valido((const uint8_t *)"\xc3\x28", 2));
    IGUAL(utf8_cortar("ab\xc3\xa7", 4, 3), 2);
    IGUAL(utf8_cortar("ab\xc3\xa7", 4, 4), 4);
    IGUAL(utf8_cortar("\xf0\x9f\x98\x80", 4, 3), 0);
    IGUAL(utf8_caracteres("\xc3\xa7\xc3\xa3o", 5), 3);
}

static void teste_aleatorio(void)
{
    uint8_t a[64], b[64], zero[64];
    memset(zero, 0, sizeof(zero));
    CONFERIR(aleatorio(a, sizeof(a)) == BCF_OK);
    CONFERIR(aleatorio(b, sizeof(b)) == BCF_OK);
    CONFERIR(memcmp(a, b, sizeof(a)) != 0);
    CONFERIR(memcmp(a, zero, sizeof(a)) != 0);
    CONFERIR(aleatorio(a, 0) == BCF_OK);
}

/* ======================== Endereços ======================== */

static void teste_enderecos(void)
{
    static const struct {
        const char *texto;
        int interno;
    } casos[] = {
        {"10.0.0.0", 1},        {"10.255.255.255", 1},  {"9.255.255.255", 0},   {"11.0.0.0", 0},
        {"172.16.0.0", 1},      {"172.31.255.255", 1},  {"172.15.255.255", 0},  {"172.32.0.0", 0},
        {"192.168.0.0", 1},     {"192.168.255.255", 1}, {"192.167.255.255", 0}, {"192.169.0.0", 0},
        {"169.254.0.0", 1},     {"169.254.255.255", 1}, {"169.253.255.255", 0}, {"169.255.0.0", 0},
        {"127.0.0.0", 1},       {"127.255.255.255", 1}, {"126.255.255.255", 0}, {"128.0.0.0", 0},
        {"127.0.0.1", 1},       {"192.168.1.20", 1},    {"8.8.8.8", 0},         {"0.0.0.0", 0},
        {"255.255.255.255", 0}, {"100.64.0.1", 0},      {"224.0.0.1", 0},       {"1.1.1.1", 0},
        {"172.20.10.2", 1},     {"191.168.0.1", 0},     {" 10.1.2.3 ", 1},      {"010.000.000.001", 1},
    };
    static const char *invalidos[] = {
        "", "1.2.3", "1.2.3.4.5", "256.1.1.1", "1.2.3.256", "1.2.3.-1", "a.b.c.d", "1..2.3", "1.2.3.4 x",
        "0x7f.0.0.1", "1234.1.1.1", "192.168.0.1:5960", ".1.2.3", "1.2.3.", "1 .2.3.4", "+1.2.3.4", "1.2.3.4\x01",
    };
    char texto[ENDERECO_TEXTO_MAX];
    uint32_t ip;

    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        int ok = endereco_ler(casos[i].texto, &ip) == BCF_OK;
        if (!CONFERIR(ok) || !CONFERIR(endereco_interno(ip) == casos[i].interno))
            printf("  caso: %s\n", casos[i].texto);
    }
    for (size_t i = 0; i < sizeof(invalidos) / sizeof(invalidos[0]); i++)
        if (!CONFERIR(endereco_ler(invalidos[i], &ip) != BCF_OK))
            printf("  caso: '%s'\n", invalidos[i]);
    CONFERIR(endereco_ler(NULL, &ip) != BCF_OK);

    CONFERIR(endereco_ler("010.000.000.001", &ip) == BCF_OK && ip == 0x0A000001u);
    endereco_texto(0xC0A8010Au, texto);
    CONFERIR(strcmp(texto, "192.168.1.10") == 0);
    endereco_texto(0xFFFFFFFFu, texto);
    CONFERIR(strcmp(texto, "255.255.255.255") == 0);
    CONFERIR(endereco_ler(texto, &ip) == BCF_OK && ip == 0xFFFFFFFFu);

    IGUAL(endereco_broadcast(0xC0A8010Au, 24), 0xC0A801FFu);
    IGUAL(endereco_broadcast(0x0A010203u, 8), 0x0AFFFFFFu);
    IGUAL(endereco_broadcast(0xAC100504u, 12), 0xAC1FFFFFu);
    IGUAL(endereco_broadcast(0xC0A8010Au, 32), 0xC0A8010Au);
    IGUAL(endereco_broadcast(0xC0A8010Au, 0), 0xFFFFFFFFu);
    IGUAL(endereco_broadcast(0xC0A80181u, 25), 0xC0A801FFu);
}

/* ======================== Senha ======================== */

/* Vetor fixo de K: senha e sal fixos e parâmetros pequenos (SÓ NO TESTE). Calculado uma vez com senha_derivar_k,
 * conferido com o cálculo direto do Monocypher (abaixo) e fixado aqui. */
#define K_SENHA     "senha-de-teste-123"
#define K_NB_BLOCKS 8u
#define K_NB_PASSES 1u
#define K_ESPERADO  "35afc23e32590a54389352680dce67531ff3cb1812ebebb1afb0153010e10004"

static void sal_fixo(uint8_t sal[16])
{
    for (int i = 0; i < 16; i++)
        sal[i] = (uint8_t)i;
}

static void teste_senha_k(void)
{
    uint8_t sal[16], k[32], direto[32], esperado[32];
    crypto_argon2_config config = {CRYPTO_ARGON2_ID, K_NB_BLOCKS, K_NB_PASSES, 1};
    crypto_argon2_inputs entradas;
    crypto_argon2_extras extras;
    void *trabalho = malloc(K_NB_BLOCKS * 1024u);

    sal_fixo(sal);
    CONFERIR(senha_derivar_k(k, K_SENHA, strlen(K_SENHA), sal, K_NB_BLOCKS, K_NB_PASSES) == BCF_OK);

    entradas.pass = (const uint8_t *)K_SENHA;
    entradas.pass_size = (uint32_t)strlen(K_SENHA);
    entradas.salt = sal;
    entradas.salt_size = 16;
    extras.key = NULL;
    extras.key_size = 0;
    extras.ad = (const uint8_t *)"BCF Viewer senha v1";
    extras.ad_size = 19;
    crypto_argon2(direto, 32, trabalho, config, entradas, extras);
    free(trabalho);
    CONFERIR(memcmp(k, direto, 32) == 0);

    hex_para_bytes(K_ESPERADO, esperado, 32);
    if (!CONFERIR(memcmp(k, esperado, 32) == 0))
        imprimir_hex("  K calculado", k, 32);

    /* Vetor de teste da RFC 9106 (seção 5.3, Argon2id, com segredo e dados associados): confere de forma
     * independente que o crypto_argon2 do Monocypher é o Argon2id padrão. */
    {
        uint8_t senha[32], sal9106[16], segredo[8], ad[12], tag[32], tag_rfc[32];
        crypto_argon2_config c9106 = {CRYPTO_ARGON2_ID, 32, 3, 4};
        crypto_argon2_inputs e9106;
        crypto_argon2_extras x9106;
        void *area = malloc(32 * 1024);
        memset(senha, 1, sizeof(senha));
        memset(sal9106, 2, sizeof(sal9106));
        memset(segredo, 3, sizeof(segredo));
        memset(ad, 4, sizeof(ad));
        e9106.pass = senha;
        e9106.pass_size = 32;
        e9106.salt = sal9106;
        e9106.salt_size = 16;
        x9106.key = segredo;
        x9106.key_size = 8;
        x9106.ad = ad;
        x9106.ad_size = 12;
        crypto_argon2(tag, 32, area, c9106, e9106, x9106);
        free(area);
        hex_para_bytes("0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659", tag_rfc, 32);
        if (!CONFERIR(memcmp(tag, tag_rfc, 32) == 0))
            imprimir_hex("  RFC 9106 calculado", tag, 32);
    }

    /* Senha diferente, sal diferente ou parâmetros diferentes = K diferente. */
    {
        uint8_t outro[32];
        CONFERIR(senha_derivar_k(outro, "senha-de-teste-124", 18, sal, K_NB_BLOCKS, K_NB_PASSES) == BCF_OK);
        CONFERIR(memcmp(outro, k, 32) != 0);
        sal[0] ^= 1;
        CONFERIR(senha_derivar_k(outro, K_SENHA, strlen(K_SENHA), sal, K_NB_BLOCKS, K_NB_PASSES) == BCF_OK);
        CONFERIR(memcmp(outro, k, 32) != 0);
        sal[0] ^= 1;
        CONFERIR(senha_derivar_k(outro, K_SENHA, strlen(K_SENHA), sal, K_NB_BLOCKS, 2) == BCF_OK);
        CONFERIR(memcmp(outro, k, 32) != 0);
    }
    /* Parâmetros fora dos limites são recusados sem calcular. */
    CONFERIR(senha_derivar_k(k, K_SENHA, 3, sal, 7, 1) == BCF_ERRO);
    CONFERIR(senha_derivar_k(k, K_SENHA, 3, sal, 1048577u, 1) == BCF_ERRO);
    CONFERIR(senha_derivar_k(k, K_SENHA, 3, sal, 8, 0) == BCF_ERRO);
    CONFERIR(senha_derivar_k(k, K_SENHA, 3, sal, 8, 11) == BCF_ERRO);
    CONFERIR(senha_parametros_validos(8, 1) && senha_parametros_validos(1048576u, 10));
    CONFERIR(senha_parametros_validos(SENHA_NB_BLOCKS, SENHA_NB_PASSES));

    CONFERIR(!senha_aceitavel("1234567", 7));
    CONFERIR(senha_aceitavel("12345678", 8));
    CONFERIR(senha_aceitavel("\xc3\xa7\xc3\xa3\xc3\xb5\xc3\xa9\xc3\xad\xc3\xb3\xc3\xba\xc3\xa2", 16)); /* 8 letras */
    CONFERIR(!senha_aceitavel("\xc3\xa7\xc3\xa3\xc3\xb5\xc3\xa9\xc3\xad\xc3\xb3\xc3\xba", 14));        /* 7 letras */
    CONFERIR(!senha_aceitavel(NULL, 0));
}

/* Monta o caminho de um arquivo de teste na pasta temporária. */
static void caminho_teste(bcf_char *saida, size_t cap, const char *nome)
{
    char c[1024];
    snprintf(c, sizeof(c), "%s/%s", pasta_temporaria, nome);
#ifdef _WIN32
    MultiByteToWideChar(CP_UTF8, 0, c, -1, saida, (int)cap);
#else
    snprintf(saida, cap, "%s", c);
#endif
}

static void gravar_bruto(const bcf_char *caminho, const uint8_t *d, size_t n)
{
#ifdef _WIN32
    FILE *f = _wfopen(caminho, L"wb");
#else
    FILE *f = fopen(caminho, "wb");
#endif
    if (!f)
        return;
    fwrite(d, 1, n, f);
    fclose(f);
}

static void apagar_arquivo(const bcf_char *caminho)
{
#ifdef _WIN32
    _wremove(caminho);
#else
    remove(caminho);
#endif
}

static void teste_senha_dat(void)
{
    senha_dados d, lido;
    uint8_t buf[SENHA_DAT_TAM], ruim[SENHA_DAT_TAM + 1];
    bcf_char caminho[1024];

    memset(&d, 0, sizeof(d));
    d.nb_blocks = 8;
    d.nb_passes = 1;
    sal_fixo(d.sal);
    sortear_bytes(d.k, 32);

    senha_dat_montar(buf, &d);
    CONFERIR(memcmp(buf, "BCFS", 4) == 0 && buf[4] == 1);
    CONFERIR(ler_u32(buf + 5) == 8 && ler_u32(buf + 9) == 1);
    CONFERIR(memcmp(buf + 13, d.sal, 16) == 0 && memcmp(buf + 29, d.k, 32) == 0);
    CONFERIR(senha_dat_ler(buf, sizeof(buf), &lido) == BCF_OK && memcmp(&lido, &d, sizeof(d)) == 0);

    caminho_teste(caminho, 1024, "bcfv_teste_senha.dat");
    apagar_arquivo(caminho);
    CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO); /* sem arquivo = sem senha definida */
    CONFERIR(senha_gravar(caminho, &d) == BCF_OK);
    memset(&lido, 0, sizeof(lido));
    CONFERIR(senha_ler(caminho, &lido) == BCF_OK && memcmp(&lido, &d, sizeof(d)) == 0);
    /* Trocar a senha: grava por cima. */
    d.k[0] ^= 0xFF;
    d.nb_blocks = SENHA_NB_BLOCKS;
    d.nb_passes = SENHA_NB_PASSES;
    CONFERIR(senha_gravar(caminho, &d) == BCF_OK);
    CONFERIR(senha_ler(caminho, &lido) == BCF_OK && memcmp(&lido, &d, sizeof(d)) == 0);
    {
        bcf_char tmp[1024];
        caminho_teste(tmp, 1024, "bcfv_teste_senha.dat.tmp");
        CONFERIR(senha_ler(tmp, &lido) == BCF_ERRO); /* o temporário não sobra */
    }

    /* Corrompidos: cada um = "sem senha definida". */
    senha_dat_montar(buf, &d);
    memcpy(ruim, buf, sizeof(buf));
    ruim[0] = 'X';
    gravar_bruto(caminho, ruim, SENHA_DAT_TAM);
    CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
    memcpy(ruim, buf, sizeof(buf));
    ruim[4] = 2;
    gravar_bruto(caminho, ruim, SENHA_DAT_TAM);
    CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
    gravar_bruto(caminho, buf, SENHA_DAT_TAM - 1);
    CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
    memcpy(ruim, buf, sizeof(buf));
    ruim[SENHA_DAT_TAM] = 0;
    gravar_bruto(caminho, ruim, SENHA_DAT_TAM + 1);
    CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
    gravar_bruto(caminho, buf, 0);
    CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
    {
        static const uint32_t blocos[] = {0, 7, 1048577u, 0xFFFFFFFFu};
        static const uint32_t passes[] = {0, 11, 0xFFFFFFFFu};
        for (size_t i = 0; i < sizeof(blocos) / sizeof(blocos[0]); i++) {
            memcpy(ruim, buf, sizeof(buf));
            gravar_u32(ruim + 5, blocos[i]);
            gravar_bruto(caminho, ruim, SENHA_DAT_TAM);
            CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
        }
        for (size_t i = 0; i < sizeof(passes) / sizeof(passes[0]); i++) {
            memcpy(ruim, buf, sizeof(buf));
            gravar_u32(ruim + 9, passes[i]);
            gravar_bruto(caminho, ruim, SENHA_DAT_TAM);
            CONFERIR(senha_ler(caminho, &lido) == BCF_ERRO);
        }
        /* limites aceitos */
        memcpy(ruim, buf, sizeof(buf));
        gravar_u32(ruim + 5, 1048576u);
        gravar_u32(ruim + 9, 10);
        gravar_bruto(caminho, ruim, SENHA_DAT_TAM);
        CONFERIR(senha_ler(caminho, &lido) == BCF_OK && lido.nb_blocks == 1048576u && lido.nb_passes == 10);
    }
    CONFERIR(senha_dat_ler(buf, SENHA_DAT_TAM + 1, &lido) == BCF_ERRO);
    apagar_arquivo(caminho);

    /* senha_gravar recusa parâmetros fora dos limites */
    d.nb_blocks = 7;
    CONFERIR(senha_gravar(caminho, &d) == BCF_ERRO);

    senha_apagar(&d);
    {
        senha_dados zero;
        memset(&zero, 0, sizeof(zero));
        CONFERIR(memcmp(&d, &zero, sizeof(d)) == 0);
    }
}

/* senha_criar com os parâmetros de verdade (64 MiB, 3 passadas): o caminho do --definir-senha. */
static void teste_senha_criar(void)
{
    senha_dados d;
    uint8_t k[32], zero[16];
    memset(zero, 0, sizeof(zero));
    CONFERIR(senha_criar(&d, "senha boa 123", 13) == BCF_OK);
    CONFERIR(d.nb_blocks == SENHA_NB_BLOCKS && d.nb_passes == SENHA_NB_PASSES);
    CONFERIR(memcmp(d.sal, zero, 16) != 0);
    CONFERIR(senha_derivar_k(k, "senha boa 123", 13, d.sal, d.nb_blocks, d.nb_passes) == BCF_OK);
    CONFERIR(memcmp(k, d.k, 32) == 0);
    senha_apagar(&d);
}

static void teste_tentativas(void)
{
    tentativas t;
    const uint64_t base = 1000000;
    tentativas_iniciar(&t);
    CONFERIR(!tentativas_bloqueado(&t, base));
    for (int i = 0; i < 4; i++)
        tentativas_falhou(&t, base + (uint64_t)i * 10000);
    CONFERIR(!tentativas_bloqueado(&t, base + 40000));
    tentativas_falhou(&t, base + 60000); /* 5 falhas em 1 minuto */
    CONFERIR(tentativas_bloqueado(&t, base + 60000));
    CONFERIR(tentativas_bloqueado(&t, base + 60000 + 299999));
    CONFERIR(!tentativas_bloqueado(&t, base + 60000 + 300000));
    /* depois de liberar, uma falha nova não bloqueia de novo (as 5 últimas não cabem em 5 minutos) */
    tentativas_falhou(&t, base + 60000 + 300001);
    CONFERIR(!tentativas_bloqueado(&t, base + 60000 + 300002));

    /* 5 falhas espalhadas em mais de 5 minutos: não bloqueia */
    tentativas_iniciar(&t);
    for (int i = 0; i < 5; i++)
        tentativas_falhou(&t, base + (uint64_t)i * 75001);
    CONFERIR(!tentativas_bloqueado(&t, base + 4 * 75001));
    /* 5 falhas em exatamente 5 minutos: bloqueia */
    tentativas_iniciar(&t);
    for (int i = 0; i < 5; i++)
        tentativas_falhou(&t, base + (uint64_t)i * 75000);
    CONFERIR(tentativas_bloqueado(&t, base + 300000));
    /* relógio "voltou": na dúvida, bloqueado */
    CONFERIR(tentativas_bloqueado(&t, base));

    /* tentativas_desfazer: tira só a falha daquela hora (a mais nova, se houver duas) e mantém a ordem */
    tentativas_iniciar(&t);
    for (int i = 0; i < 4; i++)
        tentativas_falhou(&t, base + (uint64_t)i * 1000);
    tentativas_falhou(&t, base + 5000);
    CONFERIR(tentativas_bloqueado(&t, base + 5000));
    tentativas_desfazer(&t, base + 2000);
    IGUAL(t.n, 4u);
    CONFERIR(!tentativas_bloqueado(&t, base + 5000));
    CONFERIR(t.horas[0] == base && t.horas[1] == base + 1000 && t.horas[2] == base + 3000
             && t.horas[3] == base + 5000);
    tentativas_desfazer(&t, base + 2000); /* não está mais lá: nada muda */
    IGUAL(t.n, 4u);
    tentativas_falhou(&t, base + 5000);
    IGUAL(t.n, 5u);
    tentativas_desfazer(&t, base + 5000);
    CONFERIR(t.n == 4u && t.horas[3] == base + 5000);
    tentativas_iniciar(&t);
    tentativas_desfazer(&t, base); /* lista vazia */
    IGUAL(t.n, 0u);
    /* Como o agente usa com conexões em paralelo: reserva ANTES do DESAFIO e desfaz quem não testou senha (entrou,
     * ou fechou sem ENTRAR). Com 5 em andamento ao mesmo tempo, a sexta já é recusada; quando uma delas acaba sem
     * palpite, libera. */
    tentativas_iniciar(&t);
    for (int i = 0; i < 5; i++) {
        CONFERIR(!tentativas_bloqueado(&t, base + (uint64_t)i));
        tentativas_falhou(&t, base + (uint64_t)i);
    }
    CONFERIR(tentativas_bloqueado(&t, base + 5));
    tentativas_desfazer(&t, base + 2);
    CONFERIR(!tentativas_bloqueado(&t, base + 6));
    /* PC que recebe o DESAFIO e fecha sem ENTRAR (a K lembrada não serve para este sal) muitas vezes seguidas: cada
     * reserva é desfeita, nunca bloqueia; e as erradas de verdade no meio continuam contando */
    tentativas_iniciar(&t);
    for (int i = 0; i < 20; i++) {
        CONFERIR(!tentativas_bloqueado(&t, base + (uint64_t)i * 10));
        tentativas_falhou(&t, base + (uint64_t)i * 10);
        if (i % 5 != 4)
            tentativas_desfazer(&t, base + (uint64_t)i * 10);
    }
    IGUAL(t.n, 4u);
    CONFERIR(!tentativas_bloqueado(&t, base + 200));
    tentativas_falhou(&t, base + 200); /* a quinta errada de verdade bloqueia */
    CONFERIR(tentativas_bloqueado(&t, base + 201));
    /* a falha desfeita já tinha saído da lista (vieram outras 5 depois): nada muda */
    tentativas_iniciar(&t);
    for (int i = 0; i < 6; i++)
        tentativas_falhou(&t, base + (uint64_t)i * 100);
    tentativas_desfazer(&t, base);
    CONFERIR(t.n == 5u && t.horas[0] == base + 100 && tentativas_bloqueado(&t, base + 500));
}

/* ======================== Aperto de mão ======================== */

#define NOME_MAQUINA "M\xc3\xa1quina-01"   /* "Máquina-01" */

typedef struct agente_teste {
    ligacao *lig;
    sessao s;
    int situacao;            /* situação a responder (se o OLÁ estiver certo) */
    senha_dados senha;
    int r_ola, r_resp, r_entrada, r_bem_vindo;
} agente_teste;

/* 1 = o agente de teste manda AVISO no lugar do BEM-VINDO. */
static int agente_aviso_no_lugar = 0;

/* O lado do agente, numa linha de execução (como o agente de verdade, mas sem a espera de 1 s). */
static void agente_linha(void *arg)
{
    agente_teste *a = arg;
    int situacao;
    a->r_resp = a->r_entrada = a->r_bem_vindo = 99;
    a->r_ola = sessao_agente_ler_ola(&a->s, &a->lig->ioa);
    if (a->r_ola != BCF_OK && a->r_ola != BCF_ERRO_VERSAO) {
        cano_fechar(&a->lig->av);
        return;
    }
    situacao = a->r_ola == BCF_ERRO_VERSAO ? SITUACAO_VERSAO : a->situacao;
    a->r_resp = sessao_agente_responder(&a->s, situacao, situacao == 0 ? &a->senha : NULL, NOME_MAQUINA);
    if (a->r_resp != BCF_OK || situacao != SITUACAO_PODE_ENTRAR) {
        cano_fechar(&a->lig->av);
        return;
    }
    a->r_entrada = sessao_agente_conferir_entrada(&a->s);
    if (a->r_entrada == BCF_ERRO_SENHA) {
        sessao_agente_recusar(&a->s);
        cano_fechar(&a->lig->av);
        return;
    }
    if (a->r_entrada == BCF_OK) {
        uint8_t q[QUADRO_CABECALHO + MSG_BEM_VINDO_MAX];
        msg_bem_vindo bv;
        bv.largura = 1366;
        bv.altura = 768;
        bv.flags = BEM_VINDO_ACEITA_ENTRADA;
        strcpy(bv.versao, "1.0.0");
        if (agente_aviso_no_lugar)
            a->r_bem_vindo = quadro_enviar(&a->s, q, msg_aviso_montar(q + QUADRO_CABECALHO, "oi"));
        else
            a->r_bem_vindo = quadro_enviar(&a->s, q, msg_bem_vindo_montar(q + QUADRO_CABECALHO, &bv));
    } else {
        cano_fechar(&a->lig->av);
    }
}

static void senha_de_teste(senha_dados *d)
{
    memset(d, 0, sizeof(*d));
    d->nb_blocks = K_NB_BLOCKS;
    d->nb_passes = K_NB_PASSES;
    sal_fixo(d->sal);
    senha_derivar_k(d->k, K_SENHA, strlen(K_SENHA), d->sal, d->nb_blocks, d->nb_passes);
}

/* Aperto de mão completo: viewer na linha principal, agente noutra. Devolve o resultado do sessao_viewer_entrar
 * (ou de sessao_viewer_iniciar, se falhar antes). */
static int aperto(ligacao *lig, sessao *v, agente_teste *a, int situacao, const char *senha_viewer, msg_desafio *d,
                  msg_bem_vindo *bv)
{
    linha_t linha;
    int r;
    memset(a, 0, sizeof(*a));
    a->lig = lig;
    a->situacao = situacao;
    senha_de_teste(&a->senha);
    linha_criar(&linha, agente_linha, a);
    r = sessao_viewer_iniciar(v, &lig->iov, d);
    if (r == BCF_OK && d->situacao == SITUACAO_PODE_ENTRAR) {
        uint8_t k[32];
        senha_derivar_k(k, senha_viewer, strlen(senha_viewer), d->sal, d->nb_blocks, d->nb_passes);
        r = sessao_viewer_entrar(v, k, bv);
        crypto_wipe(k, sizeof(k));
    }
    linha_esperar(&linha);
    return r;
}

/* Lê do cano os bytes de um quadro (L + resto) sem consumir. */
static size_t espiar_quadro(cano *c, uint8_t *saida, size_t cap)
{
    size_t n = cano_tamanho(c);
    if (n > cap)
        n = cap;
    memcpy(saida, c->dados + c->ini, n);
    return n;
}

static void teste_aperto_certo(void)
{
    ligacao lig;
    sessao v;
    agente_teste a;
    msg_desafio d;
    msg_bem_vindo bv;
    const uint8_t *t;
    size_t n;
    uint8_t q[QUADRO_CABECALHO + 128];
    int r;

    ligacao_iniciar(&lig, 5000);
    r = aperto(&lig, &v, &a, SITUACAO_PODE_ENTRAR, K_SENHA, &d, &bv);
    IGUAL(r, BCF_OK);
    IGUAL(a.r_ola, BCF_OK);
    IGUAL(a.r_resp, BCF_OK);
    IGUAL(a.r_entrada, BCF_OK);
    IGUAL(a.r_bem_vindo, BCF_OK);
    IGUAL(d.situacao, SITUACAO_PODE_ENTRAR);
    CONFERIR(strcmp(d.nome, NOME_MAQUINA) == 0);
    CONFERIR(d.nb_blocks == K_NB_BLOCKS && d.nb_passes == K_NB_PASSES && memcmp(d.sal, a.senha.sal, 16) == 0);
    CONFERIR(bv.largura == 1366 && bv.altura == 768 && bv.flags == BEM_VINDO_ACEITA_ENTRADA);
    CONFERIR(strcmp(bv.versao, "1.0.0") == 0);
    /* As duas pontas chegaram às mesmas chaves, cada uma na sua direção. */
    CONFERIR(memcmp(v.chave_env, a.s.chave_rec, 32) == 0 && memcmp(v.chave_rec, a.s.chave_env, 32) == 0);
    CONFERIR(memcmp(v.chave_env, v.chave_rec, 32) != 0);
    /* Os segredos do aperto de mão foram apagados. */
    {
        uint8_t zero[64];
        memset(zero, 0, sizeof(zero));
        CONFERIR(memcmp(v.dh, zero, 32) == 0 && memcmp(v.th, zero, 64) == 0);
        CONFERIR(memcmp(a.s.dh, zero, 32) == 0 && memcmp(a.s.th, zero, 64) == 0);
    }
    /* Resumo th e chaves conferidos com o cálculo direto (bytes como trafegaram). */
    {
        uint8_t junto[MSG_OLA_TAM + MSG_DESAFIO_MAX], th1[64], th2[64];
        memcpy(junto, v.ola, MSG_OLA_TAM);
        memcpy(junto + MSG_OLA_TAM, v.desafio, v.n_desafio);
        crypto_blake2b(th1, 64, junto, MSG_OLA_TAM + v.n_desafio);
        sessao_resumo(v.ola, MSG_OLA_TAM, v.desafio, v.n_desafio, th2);
        CONFERIR(memcmp(th1, th2, 64) == 0);
        CONFERIR(memcmp(v.ola, a.s.ola, MSG_OLA_TAM) == 0);
        CONFERIR(v.n_desafio == a.s.n_desafio && memcmp(v.desafio, a.s.desafio, v.n_desafio) == 0);
        IGUAL(v.n_desafio, (size_t)MSG_DESAFIO_FIXO + strlen(NOME_MAQUINA));
    }
    {
        uint8_t k[32], dh[32], th[64], msg[14 + 32 + 64], direto[64], k_va[32], k_av[32];
        sortear_bytes(k, 32);
        sortear_bytes(dh, 32);
        sortear_bytes(th, 64);
        memcpy(msg, "BCFV chaves v1", 14);
        memcpy(msg + 14, dh, 32);
        memcpy(msg + 46, th, 64);
        crypto_blake2b_keyed(direto, 64, k, 32, msg, sizeof(msg));
        sessao_calcular_chaves(k, dh, th, k_va, k_av);
        CONFERIR(memcmp(direto, k_va, 32) == 0 && memcmp(direto + 32, k_av, 32) == 0);
    }
    /* Contadores: ENTRAR e BEM-VINDO já foram. */
    CONFERIR(v.cont_env == 1 && v.cont_rec == 1 && a.s.cont_env == 1 && a.s.cont_rec == 1);

    /* Formato do quadro conferido à mão: L, mac, cifrado com nonce = contador. */
    {
        uint8_t bruto[64], nonce[24], claro[8];
        size_t nb;
        IGUAL(quadro_enviar(&v, q, msg_pedir_tela_montar(q + QUADRO_CABECALHO, 1)), BCF_OK);
        nb = espiar_quadro(&lig.va, bruto, sizeof(bruto));
        IGUAL(nb, QUADRO_CABECALHO + MSG_PEDIR_TELA_TAM);
        IGUAL(ler_u32(bruto), 16u + MSG_PEDIR_TELA_TAM);
        memset(nonce, 0, sizeof(nonce));
        nonce[0] = 1; /* segundo quadro do viewer */
        CONFERIR(crypto_aead_unlock(claro, bruto + 4, a.s.chave_rec, nonce, bruto, 4, bruto + 20, 2) == 0);
        CONFERIR(claro[0] == MSG_PEDIR_TELA && claro[1] == 1);
    }
    IGUAL(quadro_receber(&a.s, QUADRO_TEXTO_MAX, &t, &n), BCF_OK);
    CONFERIR(n == 2 && t[0] == MSG_PEDIR_TELA && t[1] == 1);
    CONFERIR(v.cont_env == 2 && a.s.cont_rec == 2);

    /* Vários quadros nos dois sentidos, de tamanhos variados (inclusive grande, com cópia). */
    for (int i = 0; i < 20; i++) {
        uint8_t texto[3000];
        size_t tam = 1 + (sorteio() % sizeof(texto));
        sortear_bytes(texto, tam);
        texto[0] = MSG_AVISO;
        IGUAL(quadro_enviar_copia(&a.s, texto, tam), BCF_OK);
        if (!CONFERIR(quadro_receber(&v, QUADRO_TEXTO_MAX, &t, &n) == BCF_OK))
            break;
        CONFERIR(n == tam && memcmp(t, texto, tam) == 0);
    }
    CONFERIR(a.s.cont_env == 21 && v.cont_rec == 21);

    /* Quadro repetido (reenvio dos mesmos bytes) é recusado: o contador já passou. */
    {
        uint8_t bruto[64];
        size_t nb;
        msg_mouse m = {100, 200, MOUSE_ESQUERDO, -120};
        IGUAL(quadro_enviar(&v, q, msg_mouse_montar(q + QUADRO_CABECALHO, &m)), BCF_OK);
        nb = espiar_quadro(&lig.va, bruto, sizeof(bruto));
        IGUAL(quadro_receber(&a.s, QUADRO_TEXTO_MAX, &t, &n), BCF_OK);
        {
            msg_mouse lido;
            CONFERIR(msg_mouse_ler(t, n, &lido) == BCF_OK && lido.x == 100 && lido.y == 200 && lido.roda == -120);
        }
        cano_por(&lig.va, bruto, nb);
        IGUAL(quadro_receber(&a.s, QUADRO_TEXTO_MAX, &t, &n), BCF_ERRO_PROTOCOLO);
        CONFERIR(a.s.quebrada);
        /* sessão quebrada não manda nem recebe mais */
        IGUAL(quadro_enviar(&a.s, q, msg_aviso_montar(q + QUADRO_CABECALHO, "x")), BCF_ERRO);
    }
    sessao_limpar(&v);
    sessao_limpar(&a.s);
    senha_apagar(&a.senha);
    ligacao_fim(&lig);
}

/* Quadro adulterado em cada parte (tamanho, mac, cifrado) é recusado. */
static void teste_quadro_adulterado(void)
{
    for (int parte = 0; parte < 4; parte++) {
        ligacao lig;
        sessao v;
        agente_teste a;
        msg_desafio d;
        msg_bem_vindo bv;
        const uint8_t *t;
        size_t n;
        uint8_t q[QUADRO_CABECALHO + 16];
        msg_tecla k = {0x41, 0x1E, 0};

        ligacao_iniciar(&lig, 5000);
        if (!CONFERIR(aperto(&lig, &v, &a, 0, K_SENHA, &d, &bv) == BCF_OK))
            break;
        IGUAL(quadro_enviar(&v, q, msg_tecla_montar(q + QUADRO_CABECALHO, &k)), BCF_OK);
        lig.va.espera_ms = 0;
        switch (parte) {
        case 0: lig.va.dados[lig.va.ini + 4] ^= 0x01; break;                   /* mac */
        case 1: lig.va.dados[lig.va.ini + QUADRO_CABECALHO + 3] ^= 0x80; break; /* cifrado */
        case 2: lig.va.dados[lig.va.ini] += 1; break;                          /* L (ad) muda: falta byte */
        case 3: lig.va.dados[lig.va.ini] -= 1; break;                          /* L menor */
        }
        IGUAL(quadro_receber(&a.s, QUADRO_TEXTO_MAX, &t, &n), parte == 2 ? BCF_ERRO_REDE : BCF_ERRO_PROTOCOLO);
        CONFERIR(a.s.quebrada);
        sessao_limpar(&v);
        sessao_limpar(&a.s);
        senha_apagar(&a.senha);
        ligacao_fim(&lig);
    }

    /* Tamanhos L fora dos limites e acima do máximo pedido. */
    {
        static const uint32_t tamanhos[] = {0, 16, QUADRO_L_MAX + 1u, 0xFFFFFFFFu, QUADRO_SENHA_ERRADA, 16 + 101};
        for (size_t i = 0; i < sizeof(tamanhos) / sizeof(tamanhos[0]); i++) {
            ligacao lig;
            sessao v;
            agente_teste a;
            msg_desafio d;
            msg_bem_vindo bv;
            const uint8_t *t;
            size_t n;
            uint8_t cab[4];
            ligacao_iniciar(&lig, 5000);
            if (!CONFERIR(aperto(&lig, &v, &a, 0, K_SENHA, &d, &bv) == BCF_OK))
                break;
            lig.av.espera_ms = 0;
            gravar_u32(cab, tamanhos[i]);
            cano_por(&lig.av, cab, 4);
            /* 0xFFFFFFFE depois da entrada não é "senha errada": é tamanho inválido. */
            IGUAL(quadro_receber(&v, 100, &t, &n), BCF_ERRO_PROTOCOLO);
            sessao_limpar(&v);
            sessao_limpar(&a.s);
            senha_apagar(&a.senha);
            ligacao_fim(&lig);
        }
    }
}

static void teste_aperto_senha_errada(void)
{
    ligacao lig;
    sessao v;
    agente_teste a;
    msg_desafio d;
    msg_bem_vindo bv;
    uint8_t fe[4];

    ligacao_iniciar(&lig, 5000);
    IGUAL(aperto(&lig, &v, &a, 0, "senha-errada", &d, &bv), BCF_ERRO_SENHA);
    IGUAL(a.r_entrada, BCF_ERRO_SENHA);
    CONFERIR(v.quebrada);
    sessao_limpar(&v);
    sessao_limpar(&a.s);
    ligacao_fim(&lig);

    /* Os 4 bytes que o agente põe no fio (lig.av) depois de uma senha errada são FE FF FF FF, e nada mais: o lado do
     * viewer é feito à mão para os bytes ficarem no cano sem ninguém ler. */
    {
        uint8_t k[32], k_va[32], k_av[32], q[QUADRO_CABECALHO + MSG_ENTRAR_TAM], nonce[24];
        linha_t linha;
        memset(&a, 0, sizeof(a));
        ligacao_iniciar(&lig, 5000);
        a.lig = &lig;
        a.situacao = 0;
        senha_de_teste(&a.senha);
        linha_criar(&linha, agente_linha, &a);
        IGUAL(sessao_viewer_iniciar(&v, &lig.iov, &d), BCF_OK);
        IGUAL(cano_tamanho(&lig.av), 0); /* o DESAFIO já foi lido */
        senha_derivar_k(k, "outra-senha-errada", 18, d.sal, d.nb_blocks, d.nb_passes);
        sessao_calcular_chaves(k, v.dh, v.th, k_va, k_av);
        msg_entrar_montar(q + QUADRO_CABECALHO);
        gravar_u32(q, 16 + MSG_ENTRAR_TAM);
        memset(nonce, 0, sizeof(nonce));
        crypto_aead_lock(q + QUADRO_CABECALHO, q + 4, k_va, nonce, q, 4, q + QUADRO_CABECALHO, MSG_ENTRAR_TAM);
        cano_por(&lig.va, q, sizeof(q));
        linha_esperar(&linha);
        IGUAL(a.r_entrada, BCF_ERRO_SENHA);
        IGUAL(cano_tamanho(&lig.av), 4);
        memset(fe, 0, sizeof(fe));
        espiar_quadro(&lig.av, fe, sizeof(fe));
        CONFERIR(fe[0] == 0xFE && fe[1] == 0xFF && fe[2] == 0xFF && fe[3] == 0xFF);
        crypto_wipe(k, sizeof(k));
        sessao_limpar(&v);
        sessao_limpar(&a.s);
        senha_apagar(&a.senha);
        ligacao_fim(&lig);
    }

    /* Agente: primeiro quadro decifra mas o conteúdo é diferente de ENTRAR "BCF Viewer" = senha errada. */
    {
        uint8_t k[32], k_va[32], k_av[32], q[QUADRO_CABECALHO + 11], nonce[24];
        linha_t linha;
        memset(&a, 0, sizeof(a));
        ligacao_iniciar(&lig, 5000);
        a.lig = &lig;
        a.situacao = 0;
        senha_de_teste(&a.senha);
        linha_criar(&linha, agente_linha, &a);
        IGUAL(sessao_viewer_iniciar(&v, &lig.iov, &d), BCF_OK);
        senha_derivar_k(k, K_SENHA, strlen(K_SENHA), d.sal, d.nb_blocks, d.nb_passes);
        sessao_calcular_chaves(k, v.dh, v.th, k_va, k_av);
        msg_entrar_montar(q + QUADRO_CABECALHO);
        q[QUADRO_CABECALHO + 10] = 'R'; /* "BCF VieweR" */
        gravar_u32(q, 16 + 11);
        memset(nonce, 0, sizeof(nonce));
        crypto_aead_lock(q + 20, q + 4, k_va, nonce, q, 4, q + 20, 11);
        cano_por(&lig.va, q, sizeof(q));
        linha_esperar(&linha);
        IGUAL(a.r_entrada, BCF_ERRO_SENHA);
        sessao_limpar(&v);
        sessao_limpar(&a.s);
        ligacao_fim(&lig);
    }

    /* Agente: primeiro quadro grande demais = erro de protocolo (não conta como senha errada). */
    {
        uint8_t ola[MSG_OLA_TAM], e[32], nn[16], cab[4];
        memset(&a, 0, sizeof(a));
        ligacao_iniciar(&lig, 0);
        a.lig = &lig;
        senha_de_teste(&a.senha);
        sortear_bytes(e, 32);
        sortear_bytes(nn, 16);
        msg_ola_montar(ola, e, nn);
        cano_por(&lig.va, ola, sizeof(ola));
        IGUAL(sessao_agente_ler_ola(&a.s, &lig.ioa), BCF_OK);
        IGUAL(sessao_agente_responder(&a.s, 0, &a.senha, "x"), BCF_OK);
        gravar_u32(cab, 16 + 65);
        cano_por(&lig.va, cab, 4);
        IGUAL(sessao_agente_conferir_entrada(&a.s), BCF_ERRO_PROTOCOLO);
        sessao_limpar(&a.s);
        ligacao_fim(&lig);
    }
}

/* Viewer lendo cada situação != 0 e a versão diferente. */
static void teste_aperto_situacoes(void)
{
    for (int sit = 1; sit <= 4; sit++) {
        ligacao lig;
        sessao v;
        agente_teste a;
        msg_desafio d;
        msg_bem_vindo bv;
        ligacao_iniciar(&lig, 5000);
        IGUAL(aperto(&lig, &v, &a, sit, K_SENHA, &d, &bv), BCF_OK);
        IGUAL(d.situacao, sit);
        CONFERIR(strcmp(d.nome, NOME_MAQUINA) == 0);
        IGUAL(a.r_resp, BCF_OK);
        /* campos de chave zerados no fio */
        {
            uint8_t zero[72];
            memset(zero, 0, sizeof(zero));
            CONFERIR(memcmp(v.desafio + 6, zero, 72) == 0);
            IGUAL(v.n_desafio, (size_t)MSG_DESAFIO_FIXO + strlen(NOME_MAQUINA));
        }
        /* sem situação 0 não dá para entrar */
        {
            uint8_t k[32] = {0};
            IGUAL(sessao_viewer_entrar(&v, k, &bv), BCF_ERRO);
        }
        sessao_limpar(&v);
        sessao_limpar(&a.s);
        senha_apagar(&a.senha);
        ligacao_fim(&lig);
    }

    /* OLÁ de outra versão: o agente responde situação 3 (sem ler o resto). */
    {
        ligacao lig;
        sessao ag;
        msg_desafio d;
        uint8_t ola[MSG_OLA_TAM], e[32] = {9}, nn[16] = {7};
        msg_ola_montar(ola, e, nn);
        ola[4] = 2;
        ligacao_iniciar(&lig, 0);
        cano_por(&lig.va, ola, 6);
        IGUAL(sessao_agente_ler_ola(&ag, &lig.ioa), BCF_ERRO_VERSAO);
        IGUAL(sessao_agente_responder(&ag, SITUACAO_PODE_ENTRAR, NULL, "x"), BCF_ERRO); /* não pode entrar */
        IGUAL(sessao_agente_responder(&ag, SITUACAO_VERSAO, NULL, "PC"), BCF_OK);
        lig.av.espera_ms = 0;
        IGUAL(msg_desafio_ler(lig.av.dados + lig.av.ini, cano_tamanho(&lig.av), &d), BCF_OK);
        CONFERIR(d.situacao == SITUACAO_VERSAO && strcmp(d.nome, "PC") == 0);
        sessao_limpar(&ag);
        ligacao_fim(&lig);
    }

    /* DESAFIO de outra versão: o viewer entende como situação 3. */
    {
        ligacao lig;
        sessao v;
        msg_desafio d;
        uint8_t des[6] = {'B', 'C', 'F', 'V', 2, 0};
        ligacao_iniciar(&lig, 0);
        cano_por(&lig.av, des, sizeof(des));
        IGUAL(sessao_viewer_iniciar(&v, &lig.iov, &d), BCF_OK);
        IGUAL(d.situacao, SITUACAO_VERSAO);
        sessao_limpar(&v);
        ligacao_fim(&lig);
    }
}

/* DESAFIO montado à mão, para os testes do viewer com dados hostis. */
static size_t desafio_feito(uint8_t *saida, int situacao, uint32_t blocos, uint32_t passes, const uint8_t e_a[32])
{
    msg_desafio d;
    memset(&d, 0, sizeof(d));
    d.situacao = situacao;
    d.nb_blocks = blocos;
    d.nb_passes = passes;
    sal_fixo(d.sal);
    memcpy(d.e_a, e_a, 32);
    strcpy(d.nome, "Caixa");
    return msg_desafio_montar(saida, &d);
}

static int viewer_com_desafio(const uint8_t *des, size_t n, msg_desafio *d)
{
    ligacao lig;
    sessao v;
    int r;
    ligacao_iniciar(&lig, 0);
    cano_por(&lig.av, des, n);
    r = sessao_viewer_iniciar(&v, &lig.iov, d);
    IGUAL(cano_tamanho(&lig.va), MSG_OLA_TAM); /* mandou o OLÁ */
    sessao_limpar(&v);
    ligacao_fim(&lig);
    return r;
}

static void teste_aperto_hostil(void)
{
    uint8_t des[MSG_DESAFIO_MAX + 8], e_a[32], zero[32], um[32];
    msg_desafio d;
    size_t n;

    memset(zero, 0, sizeof(zero));
    memset(um, 0, sizeof(um));
    um[0] = 1;
    sortear_bytes(e_a, 32);

    /* referência: válido */
    n = desafio_feito(des, 0, 8, 1, e_a);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_OK);

    /* dh todo zero (pontos de ordem baixa 0 e 1): aborta */
    n = desafio_feito(des, 0, 8, 1, zero);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 8, 1, um);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);

    /* parâmetros fora dos limites (evita alocar memória demais no viewer) */
    n = desafio_feito(des, 0, 7, 1, e_a);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 1048577u, 1, e_a);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 8, 0, e_a);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 8, 11, e_a);
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);

    /* situação desconhecida, marca errada, nome com tamanho 64, curto */
    n = desafio_feito(des, 0, 8, 1, e_a);
    des[5] = 5;
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 8, 1, e_a);
    des[0] = 'X';
    IGUAL(viewer_com_desafio(des, n, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 8, 1, e_a);
    des[78] = 64;
    memset(des + 79, 'a', 64);
    IGUAL(viewer_com_desafio(des, 79 + 64, &d), BCF_ERRO_PROTOCOLO);
    n = desafio_feito(des, 0, 8, 1, e_a);
    IGUAL(viewer_com_desafio(des, n - 1, &d), BCF_ERRO_REDE); /* faltou byte: a conexão "fechou" */
    IGUAL(viewer_com_desafio(des, 0, &d), BCF_ERRO_REDE);

    /* Agente: OLÁ com marca ou papel errados = fecha sem responder; curto = erro de rede. */
    {
        uint8_t ola[MSG_OLA_TAM], e[32], nn[16];
        sortear_bytes(e, 32);
        sortear_bytes(nn, 16);
        for (int caso = 0; caso < 5; caso++) {
            ligacao lig;
            sessao ag;
            senha_dados sd;
            size_t tam = MSG_OLA_TAM;
            int esperado = BCF_ERRO_PROTOCOLO;
            msg_ola_montar(ola, caso == 3 ? zero : (caso == 4 ? um : e), nn);
            if (caso == 0)
                ola[1] = 'X';
            if (caso == 1)
                ola[5] = 2; /* papel de agente */
            if (caso == 2) {
                tam = 30;
                esperado = BCF_ERRO_REDE;
            }
            ligacao_iniciar(&lig, 0);
            cano_por(&lig.va, ola, tam);
            if (caso >= 3) {
                /* e_v de ordem baixa: OLÁ bem formado, mas dh dá zero ao responder; nada é mandado */
                senha_de_teste(&sd);
                IGUAL(sessao_agente_ler_ola(&ag, &lig.ioa), BCF_OK);
                IGUAL(sessao_agente_responder(&ag, 0, &sd, "x"), BCF_ERRO_PROTOCOLO);
                IGUAL(cano_tamanho(&lig.av), 0);
                senha_apagar(&sd);
            } else {
                IGUAL(sessao_agente_ler_ola(&ag, &lig.ioa), esperado);
                IGUAL(sessao_agente_responder(&ag, SITUACAO_OCUPADA, NULL, "x"), BCF_ERRO);
                IGUAL(cano_tamanho(&lig.av), 0);
            }
            sessao_limpar(&ag);
            ligacao_fim(&lig);
        }
    }
    /* Responder situação 0 sem senha é erro de quem chama. */
    {
        ligacao lig;
        sessao ag;
        uint8_t ola[MSG_OLA_TAM];
        msg_ola_montar(ola, e_a, e_a);
        ligacao_iniciar(&lig, 0);
        cano_por(&lig.va, ola, sizeof(ola));
        IGUAL(sessao_agente_ler_ola(&ag, &lig.ioa), BCF_OK);
        IGUAL(sessao_agente_responder(&ag, 0, NULL, "x"), BCF_ERRO);
        IGUAL(sessao_agente_responder(&ag, 7, NULL, "x"), BCF_ERRO);
        sessao_limpar(&ag);
        ligacao_fim(&lig);
    }
    /* Viewer: primeiro quadro que não é BEM-VINDO = protocolo. */
    {
        ligacao lig;
        sessao v;
        agente_teste a;
        msg_desafio d2;
        msg_bem_vindo bv;
        ligacao_iniciar(&lig, 5000);
        agente_aviso_no_lugar = 1;
        IGUAL(aperto(&lig, &v, &a, 0, K_SENHA, &d2, &bv), BCF_ERRO_PROTOCOLO);
        agente_aviso_no_lugar = 0;
        IGUAL(a.r_entrada, BCF_OK);
        sessao_limpar(&v);
        sessao_limpar(&a.s);
        senha_apagar(&a.senha);
        ligacao_fim(&lig);
    }
}

/* ======================== Mensagens ======================== */

static void teste_mensagens_basicas(void)
{
    uint8_t b[512];
    size_t n;

    /* ENTRAR */
    IGUAL(msg_entrar_montar(b), MSG_ENTRAR_TAM);
    CONFERIR(b[0] == MSG_ENTRAR && memcmp(b + 1, "BCF Viewer", 10) == 0);
    CONFERIR(msg_entrar_conferir(b, MSG_ENTRAR_TAM));
    CONFERIR(!msg_entrar_conferir(b, MSG_ENTRAR_TAM - 1));
    b[MSG_ENTRAR_TAM] = 0;
    CONFERIR(!msg_entrar_conferir(b, MSG_ENTRAR_TAM + 1));
    b[3] = 'f';
    CONFERIR(!msg_entrar_conferir(b, MSG_ENTRAR_TAM));

    /* BEM-VINDO */
    {
        msg_bem_vindo bv = {1920, 1080, BEM_VINDO_ACEITA_ENTRADA, "1.2.3"}, lido;
        n = msg_bem_vindo_montar(b, &bv);
        IGUAL(n, 9u + 1u + 5u);
        CONFERIR(msg_bem_vindo_ler(b, n, &lido) == BCF_OK && lido.largura == 1920 && lido.altura == 1080);
        CONFERIR(lido.flags == 1 && strcmp(lido.versao, "1.2.3") == 0);
        for (size_t k = 0; k < n; k++)
            CONFERIR(msg_bem_vindo_ler(b, k, &lido) == BCF_ERRO_PROTOCOLO);
        b[n] = 0x77; /* byte a mais: ignorado */
        IGUAL(msg_bem_vindo_ler(b, n + 1, &lido), BCF_OK);
        bv.largura = 0;
        n = msg_bem_vindo_montar(b, &bv);
        IGUAL(msg_bem_vindo_ler(b, n, &lido), BCF_ERRO_PROTOCOLO);
        bv.largura = 8193;
        n = msg_bem_vindo_montar(b, &bv);
        IGUAL(msg_bem_vindo_ler(b, n, &lido), BCF_ERRO_PROTOCOLO);
        bv.largura = 8192;
        bv.altura = 8192;
        memset(bv.versao, 'v', 63);
        bv.versao[63] = 0;
        n = msg_bem_vindo_montar(b, &bv);
        IGUAL(n, (size_t)MSG_BEM_VINDO_MAX);
        CONFERIR(msg_bem_vindo_ler(b, n, &lido) == BCF_OK && strlen(lido.versao) == 63);
        b[0] = MSG_AVISO;
        IGUAL(msg_bem_vindo_ler(b, n, &lido), BCF_ERRO_PROTOCOLO);
    }

    /* PEDIR_TELA */
    {
        int inteira = -1;
        IGUAL(msg_pedir_tela_montar(b, 0), 2);
        CONFERIR(msg_pedir_tela_ler(b, 2, &inteira) == BCF_OK && inteira == 0);
        msg_pedir_tela_montar(b, 5);
        CONFERIR(msg_pedir_tela_ler(b, 2, &inteira) == BCF_OK && inteira == 1);
        IGUAL(msg_pedir_tela_ler(b, 1, &inteira), BCF_ERRO_PROTOCOLO);
        b[1] = 2;
        IGUAL(msg_pedir_tela_ler(b, 2, &inteira), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_pedir_tela_ler(b, 0, &inteira), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_pedir_tela_ler(NULL, 2, &inteira), BCF_ERRO_PROTOCOLO);
    }

    /* MOUSE e TECLA */
    {
        msg_mouse m = {65535, 0, MOUSE_DIREITO | MOUSE_MEIO, -32768}, ml;
        msg_tecla k = {0x2E, 0x53, TECLA_SOLTOU | TECLA_ESTENDIDA}, kl;
        n = msg_mouse_montar(b, &m);
        IGUAL(n, MSG_MOUSE_TAM);
        CONFERIR(msg_mouse_ler(b, n, &ml) == BCF_OK && ml.x == 65535 && ml.y == 0 && ml.botoes == 6);
        IGUAL(ml.roda, -32768);
        m.roda = 360;
        msg_mouse_montar(b, &m);
        CONFERIR(msg_mouse_ler(b, n, &ml) == BCF_OK && ml.roda == 360);
        IGUAL(msg_mouse_ler(b, n - 1, &ml), BCF_ERRO_PROTOCOLO);
        n = msg_tecla_montar(b, &k);
        IGUAL(n, MSG_TECLA_TAM);
        CONFERIR(msg_tecla_ler(b, n, &kl) == BCF_OK && kl.vk == 0x2E && kl.scan == 0x53 && kl.flags == 3);
        IGUAL(msg_tecla_ler(b, n - 1, &kl), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_mouse_ler(b, n, &ml), BCF_ERRO_PROTOCOLO); /* tipo errado */
    }

    IGUAL(msg_simples_montar(b, MSG_TCHAU), 1);
    IGUAL(b[0], MSG_TCHAU);
    IGUAL(msg_tipo(b, 1), MSG_TCHAU);
    IGUAL(msg_tipo(b, 0), -1);

    /* AVISO */
    {
        char texto[64];
        n = msg_aviso_montar(b, BCF_TEXTO_ARQUIVOS_DEMAIS);
        CONFERIR(msg_aviso_ler(b, n, texto) == BCF_OK && strcmp(texto, BCF_TEXTO_ARQUIVOS_DEMAIS) == 0);
        IGUAL(msg_aviso_ler(b, n - 1, texto), BCF_ERRO_PROTOCOLO);
        b[1] = 64;
        memset(b + 2, 'a', 64);
        IGUAL(msg_aviso_ler(b, 66, texto), BCF_ERRO_PROTOCOLO);
        n = msg_aviso_montar(b, "");
        CONFERIR(n == 2 && msg_aviso_ler(b, n, texto) == BCF_OK && texto[0] == 0);
    }

    /* TELA: cabeçalho */
    {
        uint16_t l, a, q;
        n = msg_tela_vazia_montar(b, 800, 600);
        IGUAL(n, 7);
        CONFERIR(msg_tela_ler_cabecalho(b, n, &l, &a, &q) == BCF_OK && l == 800 && a == 600 && q == 0);
        IGUAL(msg_tela_ler_cabecalho(b, 6, &l, &a, &q), BCF_ERRO_PROTOCOLO);
        msg_tela_vazia_montar(b, 8193, 600);
        IGUAL(msg_tela_ler_cabecalho(b, 7, &l, &a, &q), BCF_ERRO_PROTOCOLO);
        msg_tela_vazia_montar(b, 800, 0);
        IGUAL(msg_tela_ler_cabecalho(b, 7, &l, &a, &q), BCF_ERRO_PROTOCOLO);
        msg_tela_vazia_montar(b, 8192, 8192);
        IGUAL(msg_tela_ler_cabecalho(b, 7, &l, &a, &q), BCF_OK);
    }

    /* OLÁ e DESAFIO */
    {
        uint8_t e[32], nn[16], ev[32];
        msg_desafio d, lido;
        sortear_bytes(e, 32);
        sortear_bytes(nn, 16);
        IGUAL(msg_ola_montar(b, e, nn), MSG_OLA_TAM);
        CONFERIR(memcmp(b, "BCFV\x01\x01", 6) == 0);
        CONFERIR(msg_ola_ler(b, MSG_OLA_TAM, ev) == BCF_OK && memcmp(ev, e, 32) == 0);
        IGUAL(msg_ola_ler(b, MSG_OLA_TAM - 1, ev), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_ola_ler(b, MSG_OLA_TAM + 1, ev), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_ola_ler(b, 5, ev), BCF_ERRO_PROTOCOLO);

        memset(&d, 0, sizeof(d));
        d.situacao = 0;
        d.nb_blocks = SENHA_NB_BLOCKS;
        d.nb_passes = SENHA_NB_PASSES;
        sortear_bytes(d.sal, 16);
        sortear_bytes(d.e_a, 32);
        sortear_bytes(d.n_a, 16);
        memset(d.nome, 'N', 63);
        d.nome[63] = 0;
        n = msg_desafio_montar(b, &d);
        IGUAL(n, (size_t)MSG_DESAFIO_MAX);
        CONFERIR(msg_desafio_ler(b, n, &lido) == BCF_OK && memcmp(&lido, &d, sizeof(d)) == 0);
        IGUAL(msg_desafio_ler(b, n + 1, &lido), BCF_ERRO_PROTOCOLO);
        d.nome[0] = 0;
        n = msg_desafio_montar(b, &d);
        IGUAL(n, (size_t)MSG_DESAFIO_FIXO);
        CONFERIR(msg_desafio_ler(b, n, &lido) == BCF_OK && lido.nome[0] == 0);
        /* situação != 0: campos de chave zerados mesmo se vierem preenchidos */
        d.situacao = SITUACAO_OCUPADA;
        n = msg_desafio_montar(b, &d);
        CONFERIR(msg_desafio_ler(b, n, &lido) == BCF_OK && lido.situacao == 4 && lido.nb_blocks == 0);
        {
            uint8_t zero[72];
            memset(zero, 0, sizeof(zero));
            CONFERIR(memcmp(b + 6, zero, 72) == 0);
        }
    }
}

/* ======================== Tela ======================== */

static uint8_t *imagem_nova(uint16_t l, uint16_t a)
{
    return calloc(tela_bytes(l, a), 1);
}

static void imagem_aleatoria(uint8_t *img, uint16_t l, uint16_t a)
{
    sortear_bytes(img, tela_bytes(l, a));
}

/* Interface: fundo chapado, janelas de cores chapadas e um pouco de "texto". */
static void imagem_interface(uint8_t *img, uint16_t l, uint16_t a)
{
    size_t total = (size_t)l * a;
    for (size_t i = 0; i < total; i++) {
        img[i * 4] = 0xF0;
        img[i * 4 + 1] = 0xE8;
        img[i * 4 + 2] = 0xE0;
        img[i * 4 + 3] = 0;
    }
    for (int j = 0; j < 6; j++) {
        uint32_t x0 = sorteio() % l, y0 = sorteio() % a, w = 1 + sorteio() % 300, h = 1 + sorteio() % 200;
        uint8_t c0 = (uint8_t)sorteio(), c1 = (uint8_t)sorteio(), c2 = (uint8_t)sorteio();
        for (uint32_t y = y0; y < y0 + h && y < a; y++)
            for (uint32_t x = x0; x < x0 + w && x < l; x++) {
                uint8_t *p = img + ((size_t)y * l + x) * 4;
                p[0] = c0;
                p[1] = c1;
                p[2] = c2;
                if (((x * 7 + y * 13) % 23) == 0) /* "letras" */
                    p[0] = p[1] = p[2] = 0;
            }
    }
}

/* Muda um retângulo (com cor aleatória por pixel ou chapada). */
static void mudar(uint8_t *img, uint16_t l, uint16_t a, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, int chapado)
{
    uint8_t c = (uint8_t)sorteio();
    for (uint32_t y = y0; y < y0 + h && y < a; y++)
        for (uint32_t x = x0; x < x0 + w && x < l; x++) {
            uint8_t *p = img + ((size_t)y * l + x) * 4;
            if (chapado) {
                p[0] = c;
                p[1] = (uint8_t)(c + 1);
                p[2] = (uint8_t)(c + 2);
            } else {
                p[0] = (uint8_t)sorteio();
                p[1] = (uint8_t)sorteio();
                p[2] = (uint8_t)sorteio();
            }
        }
}

/* Compara só B, G, R (o X da captura pode ser qualquer coisa; o viewer grava 0). */
static int iguais_bgr(const uint8_t *a, const uint8_t *b, uint16_t l, uint16_t h)
{
    size_t total = (size_t)l * h;
    for (size_t i = 0; i < total; i++)
        if (a[i * 4] != b[i * 4] || a[i * 4 + 1] != b[i * 4 + 1] || a[i * 4 + 2] != b[i * 4 + 2])
            return 0;
    return 1;
}

/* Um "viewer" de teste: quadro BGRX do tamanho da última TELA. */
typedef struct viewer_tela {
    uint8_t *quadro;
    uint16_t l, a;
} viewer_tela;

static int viewer_aplicar(viewer_tela *vt, const uint8_t *t, size_t n)
{
    uint16_t l, a, q;
    int r = msg_tela_ler_cabecalho(t, n, &l, &a, &q);
    if (r != BCF_OK)
        return r;
    if (l != vt->l || a != vt->a) {
        free(vt->quadro);
        vt->quadro = imagem_nova(l, a);
        vt->l = l;
        vt->a = a;
    }
    return tela_aplicar_retangulos(vt->quadro, l, a, t, n);
}

/* Agente manda (comparar + codificar), viewer aplica; devolve a quantidade de retângulos ou -1. */
static int mandar_tela(tela_estado *te, viewer_tela *vt, const uint8_t *img, uint16_t l, uint16_t a, size_t limite)
{
    uint8_t *quadro;
    size_t n_texto, cod;
    int n = tela_comparar(te, img, l, a);
    if (n < 0)
        return -1;
    if (tela_codificar_retangulos(te, img, limite, &quadro, &n_texto, &cod) != BCF_OK)
        return -1;
    if (limite >= QUADRO_TEXTO_MAX && cod != (size_t)n)
        return -1;
    if (cod > 1 && n_texto > limite)
        return -1;
    if (viewer_aplicar(vt, quadro + QUADRO_CABECALHO, n_texto) != BCF_OK)
        return -1;
    return (int)cod;
}

static void teste_tela_basico(void)
{
    static const uint16_t tamanhos[][2] = {{1, 1}, {63, 65}, {64, 64}, {65, 63}, {127, 129}, {200, 150},
                                           {1, 300}, {300, 1}, {1366, 768}};
    for (size_t i = 0; i < sizeof(tamanhos) / sizeof(tamanhos[0]); i++) {
        uint16_t l = tamanhos[i][0], a = tamanhos[i][1];
        tela_estado te;
        viewer_tela vt = {NULL, 0, 0};
        uint8_t *img = imagem_nova(l, a);
        size_t tx = (l + 63u) / 64u, ty = (a + 63u) / 64u;
        int n;

        tela_estado_iniciar(&te);
        if (i % 2)
            imagem_aleatoria(img, l, a);
        else
            imagem_interface(img, l, a);
        /* primeira: tela toda (uma fileira de ladrilhos vira um retângulo) */
        n = mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX);
        CONFERIR(n == (int)ty);
        CONFERIR(vt.quadro && iguais_bgr(vt.quadro, img, l, a));
        /* sem mudança: 0 retângulos e a TELA vazia */
        IGUAL(mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX), 0);
        CONFERIR(iguais_bgr(vt.quadro, img, l, a));
        /* mudanças em vários lugares e tamanhos */
        for (int rodada = 0; rodada < 12; rodada++) {
            int k = 1 + (int)(sorteio() % 4);
            for (int j = 0; j < k; j++) {
                uint32_t x = sorteio() % l, y = sorteio() % a;
                uint32_t w = 1 + sorteio() % (rodada % 3 == 0 ? 3 : 150), h = 1 + sorteio() % (rodada % 2 ? 2 : 90);
                mudar(img, l, a, x, y, w, h, rodada % 2);
            }
            n = mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX);
            CONFERIR(n >= 1);
            if (!CONFERIR(iguais_bgr(vt.quadro, img, l, a)))
                printf("  tela %ux%u rodada %d\n", l, a, rodada);
        }
        /* pedir a tela inteira: tudo de novo, mesmo sem mudança */
        tela_pedir_inteira(&te);
        IGUAL(mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX), (int)ty);
        CONFERIR(iguais_bgr(vt.quadro, img, l, a));
        /* só o byte X mudou: manda (compara 4 bytes), imagem continua certa */
        img[3] ^= 0xFF;
        IGUAL(mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX), 1);
        CONFERIR(iguais_bgr(vt.quadro, img, l, a));
        (void)tx;
        tela_estado_liberar(&te);
        free(vt.quadro);
        free(img);
    }
}

static void teste_tela_ladrilhos(void)
{
    const uint16_t l = 300, a = 200; /* 5 x 4 ladrilhos; borda de 44 x 8 */
    tela_estado te;
    viewer_tela vt = {NULL, 0, 0};
    uint8_t *img = imagem_nova(l, a);
    int n;

    tela_estado_iniciar(&te);
    imagem_aleatoria(img, l, a);
    CONFERIR(mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX) == 4);

    /* Um pixel em cada canto de ladrilho: retângulo exato do ladrilho. */
    {
        static const uint16_t pontos[][2] = {{0, 0}, {63, 63}, {64, 0}, {64, 64}, {299, 199}, {256, 192}, {255, 191}};
        static const uint16_t esperado[][4] = {{0, 0, 64, 64},     {0, 0, 64, 64},    {64, 0, 64, 64},
                                               {64, 64, 64, 64},   {256, 192, 44, 8}, {256, 192, 44, 8},
                                               {192, 128, 64, 64}};
        for (size_t i = 0; i < sizeof(pontos) / sizeof(pontos[0]); i++) {
            img[((size_t)pontos[i][1] * l + pontos[i][0]) * 4 + 1] ^= 0x55;
            n = tela_comparar(&te, img, l, a);
            CONFERIR(n == 1);
            CONFERIR(te.rets[0].x == esperado[i][0] && te.rets[0].y == esperado[i][1]);
            CONFERIR(te.rets[0].l == esperado[i][2] && te.rets[0].a == esperado[i][3]);
            CONFERIR(mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX) == 1);
            CONFERIR(iguais_bgr(vt.quadro, img, l, a));
        }
    }
    /* Vizinhos na mesma fileira viram um retângulo só: ladrilhos 0, 1 e 3 da fileira 0 -> 2 retângulos. */
    img[(10 * l + 10) * 4] ^= 1;
    img[(10 * l + 70) * 4] ^= 1;
    img[(10 * l + 200) * 4] ^= 1;
    /* e um na fileira 2 */
    img[(150 * l + 299) * 4] ^= 1;
    n = tela_comparar(&te, img, l, a);
    IGUAL(n, 3);
    CONFERIR(te.rets[0].x == 0 && te.rets[0].y == 0 && te.rets[0].l == 128 && te.rets[0].a == 64);
    CONFERIR(te.rets[1].x == 192 && te.rets[1].y == 0 && te.rets[1].l == 64 && te.rets[1].a == 64);
    CONFERIR(te.rets[2].x == 256 && te.rets[2].y == 128 && te.rets[2].l == 44 && te.rets[2].a == 64);
    CONFERIR(mandar_tela(&te, &vt, img, l, a, QUADRO_TEXTO_MAX) == 3);
    CONFERIR(iguais_bgr(vt.quadro, img, l, a));

    /* Retângulo sólido: código 1 com 3 bytes. */
    {
        uint8_t *quadro, *t;
        size_t n_texto, cod;
        mudar(img, l, a, 64, 64, 128, 64, 1); /* ladrilhos (1,1) e (2,1) inteiros de uma cor */
        IGUAL(tela_comparar(&te, img, l, a), 1);
        IGUAL(tela_codificar_retangulos(&te, img, QUADRO_TEXTO_MAX, &quadro, &n_texto, &cod), BCF_OK);
        t = quadro + QUADRO_CABECALHO;
        IGUAL(n_texto, (size_t)MSG_TELA_CABECALHO + MSG_TELA_RET_CABECALHO + 3);
        IGUAL(t[7 + 8], TELA_CODIF_SOLIDA);
        IGUAL(ler_u32(t + 7 + 9), 3);
        IGUAL(ler_u16(t + 7 + 4), 128);
        CONFERIR(viewer_aplicar(&vt, t, n_texto) == BCF_OK && iguais_bgr(vt.quadro, img, l, a));
    }

    /* Mudou o tamanho da tela: TELA com o tamanho novo e a tela toda. */
    {
        uint16_t l2 = 129, a2 = 65;
        uint8_t *img2 = imagem_nova(l2, a2);
        imagem_interface(img2, l2, a2);
        IGUAL(mandar_tela(&te, &vt, img2, l2, a2, QUADRO_TEXTO_MAX), 2);
        CONFERIR(vt.l == l2 && vt.a == a2 && iguais_bgr(vt.quadro, img2, l2, a2));
        free(img2);
    }
    /* Tamanhos inválidos. */
    IGUAL(tela_comparar(&te, img, 0, 10), BCF_ERRO);
    IGUAL(tela_comparar(&te, img, 8193, 10), BCF_ERRO);
    IGUAL(tela_bytes(8192, 8192), (size_t)8192 * 8192 * 4);
    IGUAL(tela_bytes(8193, 1), 0);
    IGUAL(tela_bytes(0, 1), 0);

    tela_estado_liberar(&te);
    free(vt.quadro);
    free(img);

    IGUAL(tela_mouse_absoluto(0, 1366), 0);
    IGUAL(tela_mouse_absoluto(1365, 1366), 65535);
    IGUAL(tela_mouse_absoluto(5000, 1366), 65535);
    IGUAL(tela_mouse_absoluto(683, 1367), 32767);
    IGUAL(tela_mouse_absoluto(0, 1), 0);
    IGUAL(tela_mouse_absoluto(7, 0), 0);
}

/* Com limite pequeno, cada TELA leva parte e as próximas completam. */
static void teste_tela_limite(void)
{
    const uint16_t l = 700, a = 500;
    tela_estado te;
    viewer_tela vt = {NULL, 0, 0};
    uint8_t *img = imagem_nova(l, a);
    int voltas = 0, n;

    tela_estado_iniciar(&te);
    imagem_aleatoria(img, l, a);
    do {
        n = mandar_tela(&te, &vt, img, l, a, 50000);
        CONFERIR(n >= 0);
        voltas++;
    } while (n > 0 && voltas < 100);
    CONFERIR(voltas > 3 && voltas < 100);
    CONFERIR(iguais_bgr(vt.quadro, img, l, a));

    /* Com mudanças contínuas no alto, as fileiras de baixo também chegam (revezamento). */
    mudar(img, l, a, 0, 0, l, a, 0);
    for (voltas = 0; voltas < 60; voltas++) {
        mudar(img, l, a, 0, 0, l, 64, 0);
        n = mandar_tela(&te, &vt, img, l, a, 300000);
        CONFERIR(n >= 1);
    }
    n = tela_comparar(&te, img, l, a);
    CONFERIR(n >= 0);
    /* depois de muitas voltas, só a primeira fileira pode estar diferente */
    for (int i = 0; i < n; i++)
        CONFERIR(te.rets[i].y == 0);
    tela_estado_liberar(&te);
    free(vt.quadro);
    free(img);
}

/* Monta uma TELA à mão: cabeçalho + retângulos já com dados. */
typedef struct tela_feita {
    uint8_t *t;
    size_t n, cap;
} tela_feita;

static void tf_comecar(tela_feita *tf, uint16_t l, uint16_t a, uint16_t q)
{
    tf->cap = 1 << 20;
    tf->t = malloc(tf->cap);
    tf->n = msg_tela_vazia_montar(tf->t, l, a);
    gravar_u16(tf->t + 5, q);
}

static void tf_ret(tela_feita *tf, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t cod, const uint8_t *d,
                   uint32_t tam)
{
    uint8_t *p = tf->t + tf->n;
    gravar_u16(p, x);
    gravar_u16(p + 2, y);
    gravar_u16(p + 4, w);
    gravar_u16(p + 6, h);
    p[8] = cod;
    gravar_u32(p + 9, tam);
    memcpy(p + 13, d, tam);
    tf->n += 13 + tam;
}

static size_t comprimir(const uint8_t *src, size_t n, uint8_t *dst, size_t cap)
{
    mz_ulong saida = (mz_ulong)cap;
    if (mz_compress2(dst, &saida, src, (mz_ulong)n, 1) != MZ_OK)
        return 0;
    return (size_t)saida;
}

static void teste_tela_hostil(void)
{
    const uint16_t l = 100, a = 80;
    uint8_t *quadro = imagem_nova(l, a);
    uint8_t bgr[30 * 20 * 3 + 3], z[8192], cor[3] = {1, 2, 3};
    size_t nz;
    tela_feita tf;

    sortear_bytes(bgr, sizeof(bgr));
    nz = comprimir(bgr, 30 * 20 * 3, z, sizeof(z));
    CONFERIR(nz > 0);

    /* referência válida: zlib + sólido */
    tf_comecar(&tf, l, a, 2);
    tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, z, (uint32_t)nz);
    tf_ret(&tf, 0, 0, 100, 80, TELA_CODIF_SOLIDA, cor, 3);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_OK);
    CONFERIR(quadro[0] == 1 && quadro[1] == 2 && quadro[2] == 3 && quadro[3] == 0);
    /* bytes sobrando depois do último retângulo: ignorados */
    tf.t[tf.n] = 0xEE;
    IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n + 1), BCF_OK);
    /* cortada em qualquer ponto: recusada, sem travar */
    for (size_t k = 0; k < tf.n; k++)
        if (!CONFERIR(tela_aplicar_retangulos(quadro, l, a, tf.t, k) == BCF_ERRO_PROTOCOLO))
            printf("  corte em %u\n", (unsigned)k);
    /* quantidade mentirosa (a mais) */
    gravar_u16(tf.t + 5, 3);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    gravar_u16(tf.t + 5, 65535);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    /* tamanho da TELA diferente do quadro do viewer */
    gravar_u16(tf.t + 5, 2);
    IGUAL(tela_aplicar_retangulos(quadro, l, (uint16_t)(a - 1), tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    IGUAL(tela_aplicar_retangulos(NULL, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    free(tf.t);

    /* tela maior que 8192 */
    tf_comecar(&tf, 8193, 10, 0);
    IGUAL(tela_aplicar_retangulos(quadro, 8193, 10, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    free(tf.t);

    /* fora da tela, vazio, codificação desconhecida, sólido com tamanho errado */
    {
        static const uint16_t rets[][4] = {{71, 60, 30, 20}, {70, 61, 30, 20}, {65535, 0, 2, 1}, {0, 65535, 1, 2},
                                           {0, 0, 0, 5},     {0, 0, 5, 0},     {100, 0, 1, 1},   {0, 80, 1, 1}};
        for (size_t i = 0; i < sizeof(rets) / sizeof(rets[0]); i++) {
            tf_comecar(&tf, l, a, 1);
            tf_ret(&tf, rets[i][0], rets[i][1], rets[i][2], rets[i][3], TELA_CODIF_SOLIDA, cor, 3);
            IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
            free(tf.t);
        }
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 0, 0, 1, 1, 2, cor, 3);
        IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
        free(tf.t);
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 0, 0, 1, 1, TELA_CODIF_SOLIDA, bgr, 4);
        IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
        free(tf.t);
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 0, 0, 1, 1, TELA_CODIF_SOLIDA, bgr, 2);
        IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
        free(tf.t);
    }
    /* tamanho dos dados maior que a mensagem */
    tf_comecar(&tf, l, a, 1);
    tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, z, (uint32_t)nz);
    gravar_u32(tf.t + 7 + 9, (uint32_t)nz + 1);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    gravar_u32(tf.t + 7 + 9, 0xFFFFFFFFu);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
    free(tf.t);

    /* zlib quebrado: cada byte trocado é recusado (ou, raramente, dá certo só se o resultado bater exato) */
    for (size_t i = 0; i < nz; i++) {
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, z, (uint32_t)nz);
        tf.t[7 + 13 + i] ^= 0x5A;
        CONFERIR(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n) == BCF_ERRO_PROTOCOLO);
        free(tf.t);
    }
    /* zlib vazio, cortado, com lixo depois */
    {
        uint8_t zz[8192 + 8];
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, z, 0);
        IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
        free(tf.t);
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, z, (uint32_t)nz - 1);
        IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
        free(tf.t);
        memcpy(zz, z, nz);
        zz[nz] = 0;
        tf_comecar(&tf, l, a, 1);
        tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, zz, (uint32_t)nz + 1);
        IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
        free(tf.t);
    }
    /* tamanho descomprimido diferente de l * a * 3 (um a menos, um a mais, bem maior) */
    {
        uint8_t zz[8192];
        size_t m;
        static const size_t tamanhos[] = {30 * 20 * 3 - 1, 30 * 20 * 3 + 1, 30 * 20 * 3 - 3, 1};
        for (size_t i = 0; i < sizeof(tamanhos) / sizeof(tamanhos[0]); i++) {
            m = comprimir(bgr, tamanhos[i], zz, sizeof(zz));
            tf_comecar(&tf, l, a, 1);
            tf_ret(&tf, 70, 60, 30, 20, TELA_CODIF_ZLIB, zz, (uint32_t)m);
            IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
            free(tf.t);
        }
        /* "bomba": 100 KB de zeros para um retângulo de 1 x 1 */
        {
            uint8_t *zeros = calloc(100000, 1);
            m = comprimir(zeros, 100000, zz, sizeof(zz));
            tf_comecar(&tf, l, a, 1);
            tf_ret(&tf, 0, 0, 1, 1, TELA_CODIF_ZLIB, zz, (uint32_t)m);
            IGUAL(tela_aplicar_retangulos(quadro, l, a, tf.t, tf.n), BCF_ERRO_PROTOCOLO);
            free(tf.t);
            free(zeros);
        }
    }
    /* lixo aleatório com cabeçalho certo: nunca trava nem passa dos limites */
    for (int i = 0; i < 2000; i++) {
        uint8_t lixo[300];
        size_t tam = 7 + sorteio() % (sizeof(lixo) - 7);
        sortear_bytes(lixo, tam);
        msg_tela_vazia_montar(lixo, l, a);
        gravar_u16(lixo + 5, (uint16_t)(1 + sorteio() % 4));
        if (i % 2) {
            /* retângulo plausível para ir mais fundo */
            gravar_u16(lixo + 7, (uint16_t)(sorteio() % l));
            gravar_u16(lixo + 9, (uint16_t)(sorteio() % a));
            gravar_u16(lixo + 11, 1);
            gravar_u16(lixo + 13, 1);
            lixo[15] = (uint8_t)(sorteio() % 2);
            gravar_u32(lixo + 16, (uint32_t)(sorteio() % 300));
        }
        tela_aplicar_retangulos(quadro, l, a, lixo, tam);
    }
    free(quadro);
}

/* TELA válida no formato, mas com 65 535 retângulos sólidos da tela inteira (1 MB de mensagem): sem o limite de área
 * (2 telas), o viewer ficaria uns 2 minutos pintando. Tem de ser recusada logo. */
static void teste_tela_bomba(void)
{
    const uint16_t l = 1920, a = 1080;
    const unsigned q = 65535;
    size_t n = MSG_TELA_CABECALHO + (size_t)q * (MSG_TELA_RET_CABECALHO + 3);
    uint8_t *t = malloc(n), *quadro = imagem_nova(l, a);
    clock_t t0;
    double segundos;
    if (!CONFERIR(t && quadro)) {
        free(t);
        free(quadro);
        return;
    }
    msg_tela_vazia_montar(t, l, a);
    gravar_u16(t + 5, (uint16_t)q);
    for (unsigned i = 0; i < q; i++) {
        uint8_t *p = t + MSG_TELA_CABECALHO + (size_t)i * (MSG_TELA_RET_CABECALHO + 3);
        gravar_u16(p, 0);
        gravar_u16(p + 2, 0);
        gravar_u16(p + 4, l);
        gravar_u16(p + 6, a);
        p[8] = TELA_CODIF_SOLIDA;
        gravar_u32(p + 9, 3);
        p[13] = (uint8_t)i;
        p[14] = 1;
        p[15] = 2;
    }
    t0 = clock();
    IGUAL(tela_aplicar_retangulos(quadro, l, a, t, n), BCF_ERRO_PROTOCOLO);
    segundos = (double)(clock() - t0) / CLOCKS_PER_SEC;
    if (!CONFERIR(segundos < 2.0))
        printf("  tela-bomba levou %.1f s\n", segundos);
    /* o limite é de 2 telas de pixels: 2 retângulos da tela inteira passam, 3 não */
    gravar_u16(t + 5, 2);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, t, MSG_TELA_CABECALHO + 2 * (MSG_TELA_RET_CABECALHO + 3)), BCF_OK);
    CONFERIR(quadro[0] == 1 && quadro[1] == 1 && quadro[2] == 2);
    gravar_u16(t + 5, 3);
    IGUAL(tela_aplicar_retangulos(quadro, l, a, t, MSG_TELA_CABECALHO + 3 * (MSG_TELA_RET_CABECALHO + 3)),
          BCF_ERRO_PROTOCOLO);
    free(t);
    free(quadro);
}

/* ======================== Procura ======================== */

static void teste_procura(void)
{
    uint8_t n[8], outro[8], p[PROCURA_RESPOSTA_MAX + 2], lido[8];
    procura_maquina m;
    size_t t;

    sortear_bytes(n, 8);
    memcpy(outro, n, 8);
    outro[7] ^= 1;

    IGUAL(procura_pedido_montar(p, n), PROCURA_PEDIDO_TAM);
    CONFERIR(memcmp(p, "BCFV?\x01", 6) == 0);
    CONFERIR(procura_pedido_ler(p, PROCURA_PEDIDO_TAM, lido) == BCF_OK && memcmp(lido, n, 8) == 0);
    IGUAL(procura_pedido_ler(p, PROCURA_PEDIDO_TAM - 1, lido), BCF_ERRO_PROTOCOLO);
    IGUAL(procura_pedido_ler(p, PROCURA_PEDIDO_TAM + 1, lido), BCF_ERRO_PROTOCOLO);
    IGUAL(procura_pedido_ler(p, 0, lido), BCF_ERRO_PROTOCOLO);
    p[5] = 2;
    IGUAL(procura_pedido_ler(p, PROCURA_PEDIDO_TAM, lido), BCF_ERRO_PROTOCOLO);
    procura_pedido_montar(p, n);
    p[4] = '!';
    IGUAL(procura_pedido_ler(p, PROCURA_PEDIDO_TAM, lido), BCF_ERRO_PROTOCOLO);

    t = procura_resposta_montar(p, n, BCF_PORTA, 1, "Caixa 1 \xe2\x80\x93 P\xc3\xa1tio");
    IGUAL(t, 18u + 18u);
    CONFERIR(procura_resposta_ler(p, t, n, &m) == BCF_OK && m.porta == BCF_PORTA && m.ocupada == 1);
    CONFERIR(strcmp(m.nome, "Caixa 1 \xe2\x80\x93 P\xc3\xa1tio") == 0);
    IGUAL(procura_resposta_ler(p, t, outro, &m), BCF_ERRO_PROTOCOLO);   /* n diferente */
    IGUAL(procura_resposta_ler(p, t - 1, n, &m), BCF_ERRO_PROTOCOLO);   /* curto */
    IGUAL(procura_resposta_ler(p, t + 1, n, &m), BCF_ERRO_PROTOCOLO);   /* sobra */
    IGUAL(procura_resposta_ler(p, 17, n, &m), BCF_ERRO_PROTOCOLO);
    IGUAL(procura_resposta_ler(p, 5, n, &m), BCF_ERRO_PROTOCOLO);
    t = procura_resposta_montar(p, n, 0, 0, "x");
    IGUAL(procura_resposta_ler(p, t, n, &m), BCF_ERRO_PROTOCOLO);       /* porta 0 */
    t = procura_resposta_montar(p, n, 6000, 0, "");
    CONFERIR(t == PROCURA_RESPOSTA_MIN && procura_resposta_ler(p, t, n, &m) == BCF_OK && m.ocupada == 0);
    CONFERIR(m.porta == 6000 && m.nome[0] == 0);
    {
        char longo[100];
        memset(longo, 'n', 99);
        longo[99] = 0;
        t = procura_resposta_montar(p, n, 1, 0, longo);
        CONFERIR(t == PROCURA_RESPOSTA_MAX && procura_resposta_ler(p, t, n, &m) == BCF_OK && strlen(m.nome) == 63);
        p[17] = 64;
        p[t] = 'n';
        IGUAL(procura_resposta_ler(p, t + 1, n, &m), BCF_ERRO_PROTOCOLO); /* nome de 64 */
    }
    t = procura_resposta_montar(p, n, 1, 0, "a");
    p[5] = 2;
    IGUAL(procura_resposta_ler(p, t, n, &m), BCF_ERRO_PROTOCOLO);
    t = procura_resposta_montar(p, n, 1, 0, "a");
    p[0] = 'b';
    IGUAL(procura_resposta_ler(p, t, n, &m), BCF_ERRO_PROTOCOLO);
    /* procura_resposta lendo um pedido (marca errada) */
    t = procura_pedido_montar(p, n);
    IGUAL(procura_resposta_ler(p, t, n, &m), BCF_ERRO_PROTOCOLO);
}

/* ======================== Caminhos ======================== */

static void teste_caminho(void)
{
    static const char *validos[] = {
        "a", "a.txt", "pasta/arquivo.txt", "\xc3\x81rea de Trabalho/relat\xc3\xb3rio final.pdf", "a/b/c/d",
        ".gitignore", "a..b", "nome com espa\xc3\xa7o.txt", "CONSOLE.txt", "COM10", "LPT10.txt", "com", "con-fig",
        "AUXILIAR", "NULO.txt", "COMA", "a/conx.d/b", "\xe6\x97\xa5\xe6\x9c\xac/\xe3\x83\x95.txt",
        "\xf0\x9f\x98\x80.png", "COM\xc2\xb9x", "COM\xc2\xb4", " a", "a b", "_", "-", "a.b.c", "x/.y",
        "#$%&'()+,;=@[]^`{}~!", "LPT", "PRNX", "CO", "CON_", "foo/COMX/bar", "a\xc2\xa0" /* NBSP no fim */,
        "\xc2\xa0", "\xe2\x80\x8b",
        /* vizinhos dos controles de direção (U+200D, U+2010, U+2029, U+202F, U+2065, U+206A, U+2081): aceitos */
        "a\xe2\x80\x8d" "b", "a\xe2\x80\x90" "b", "a\xe2\x80\xa9" "b", "a\xe2\x80\xaf" "b", "a\xe2\x81\xa5" "b",
        "a\xe2\x81\xaa" "b", "a\xe2\x82\x81" "b",
        "1/2/3/4/5/6/7/8/9/10/11/12/13/14/15/16/17/18/19/20/21/22/23/24/25/26/27/28/29/30/31/32",
    };
    static const char *invalidos[] = {
        "/a", "/", "a/", "a//b", "C:/x", "c:", "C:x", "\\a", "a\\b", ".", "..", "./a", "a/./b", "../a", "a/..",
        "a/../b", "a.", "a ", "a/b./c", "a /b", " ", "a<b", "a>b", "a:b", "a\"b", "a|b", "a?b", "a*b", "a\x01" "b",
        "a\x1f" "b", "a\x7f" "b", "a\xc2\x80" "b", "a\xc2\x9f" "b", "\ta", "a\n", "CON", "con", "Con.txt", "PRN",
        "prn.log", "AUX", "aux.c", "NUL", "nul.tar.gz", "COM1", "com9.txt", "COM0", "LPT1", "lpt9", "LPT0.x",
        "COM\xc2\xb9", "lpt\xc2\xb2.txt", "LPT\xc2\xb3", "CONIN$", "conout$.txt", "pasta/CON", "pasta/nul.txt/x",
        "CON .txt", "con  ", "a/con.d/b", "\xff", "a\xc3", "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80",
        "\xe2\x82", "\x80", "a/b/", "//", "a/ /b", "1/2/3/4/5/6/7/8/9/10/11/12/13/14/15/16/17/18/19/20/21/22/23/24/"
        "25/26/27/28/29/30/31/32/33",
        /* controles de direção do texto: U+202E ("fatura\u202Efdp.exe" aparece como "faturaexe.pdf"), U+200E,
         * U+200F, U+202A-U+202D, U+2066-U+2069, em qualquer parte */
        "fatura\xe2\x80\xae" "fdp.exe", "\xe2\x80\x8e" "a", "a\xe2\x80\x8f", "a\xe2\x80\xaa" "b", "a\xe2\x80\xab" "b",
        "a\xe2\x80\xac" "b", "a\xe2\x80\xad" "b", "a\xe2\x81\xa6" "b", "a\xe2\x81\xa7" "b", "a\xe2\x81\xa8" "b",
        "a\xe2\x81\xa9" "b", "pasta/a\xe2\x80\xae" "b.txt",
    };
    char grande[1100];

    for (size_t i = 0; i < sizeof(validos) / sizeof(validos[0]); i++)
        if (!CONFERIR(caminho_relativo_valido(validos[i], strlen(validos[i]))))
            printf("  deveria aceitar: '%s'\n", validos[i]);
    for (size_t i = 0; i < sizeof(invalidos) / sizeof(invalidos[0]); i++)
        if (!CONFERIR(!caminho_relativo_valido(invalidos[i], strlen(invalidos[i]))))
            printf("  deveria recusar: '%s'\n", invalidos[i]);
    CONFERIR(!caminho_relativo_valido("", 0));
    CONFERIR(!caminho_relativo_valido(NULL, 0));
    CONFERIR(!caminho_relativo_valido("a\0b", 3)); /* zero no meio (é controle) */
    CONFERIR(caminho_relativo_valido("abc", 2));   /* só olha os n bytes */

    /* parte de 255 bytes: aceita; 256: recusa */
    memset(grande, 'x', 256);
    CONFERIR(caminho_relativo_valido(grande, 255));
    CONFERIR(!caminho_relativo_valido(grande, 256));
    /* caminho de 1024 bytes: 255/255/255/254/1 = 1020 + 4 barras; 1025: recusa */
    memset(grande, 'y', sizeof(grande));
    grande[255] = '/';
    grande[511] = '/';
    grande[767] = '/';
    grande[1022] = '/';
    CONFERIR(caminho_relativo_valido(grande, 1024));
    CONFERIR(!caminho_relativo_valido(grande, 1025));
    /* 1025 bytes com partes curtas também recusa (limite total) */
    for (int i = 0; i < 1025; i++)
        grande[i] = (i % 40 == 39) ? '/' : 'z';
    CONFERIR(!caminho_relativo_valido(grande, 1025));

    /* nome alternativo */
    {
        char s[300];
        CONFERIR(caminho_nome_alternativo("foto.jpg", 0, 2, s, sizeof(s)) == BCF_OK && !strcmp(s, "foto (2).jpg"));
        CONFERIR(caminho_nome_alternativo("pasta", 1, 3, s, sizeof(s)) == BCF_OK && !strcmp(s, "pasta (3)"));
        CONFERIR(caminho_nome_alternativo("a.b", 1, 2, s, sizeof(s)) == BCF_OK && !strcmp(s, "a.b (2)"));
        CONFERIR(caminho_nome_alternativo(".bashrc", 0, 2, s, sizeof(s)) == BCF_OK && !strcmp(s, ".bashrc (2)"));
        CONFERIR(caminho_nome_alternativo("arquivo.tar.gz", 0, 10, s, sizeof(s)) == BCF_OK
                 && !strcmp(s, "arquivo.tar (10).gz"));
        CONFERIR(caminho_nome_alternativo("semext", 0, 2, s, sizeof(s)) == BCF_OK && !strcmp(s, "semext (2)"));
        CONFERIR(caminho_relativo_valido(s, strlen(s)));
        CONFERIR(caminho_nome_alternativo("a", 0, 1, s, sizeof(s)) == BCF_ERRO);
        CONFERIR(caminho_nome_alternativo("abcdef", 0, 2, s, 8) == BCF_ERRO);
        memset(grande, 'q', 255);
        grande[255] = 0;
        CONFERIR(caminho_nome_alternativo(grande, 0, 2, s, sizeof(s)) == BCF_ERRO);
        grande[251] = 0;
        CONFERIR(caminho_nome_alternativo(grande, 0, 2, s, sizeof(s)) == BCF_OK && strlen(s) == 255);
    }
}

/* ======================== Mensagens da seção 6 ======================== */

static void teste_mensagens_area(void)
{
    uint8_t b[2048];
    size_t n;

    /* AREA_TEXTO */
    {
        const char *t;
        size_t nt;
        uint8_t *grande = malloc(MSG_AREA_TEXTO_CABECALHO + AREA_TEXTO_MAX + 1);
        n = msg_area_texto_montar(b, "ol\xc3\xa1", 4);
        IGUAL(n, 9);
        CONFERIR(msg_area_texto_ler(b, n, &t, &nt) == BCF_OK && nt == 4 && memcmp(t, "ol\xc3\xa1", 4) == 0);
        IGUAL(msg_area_texto_ler(b, n - 1, &t, &nt), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_area_texto_ler(b, 4, &t, &nt), BCF_ERRO_PROTOCOLO);
        n = msg_area_texto_montar(b, "", 0);
        CONFERIR(n == 5 && msg_area_texto_ler(b, n, &t, &nt) == BCF_OK && nt == 0);
        /* 1 MiB exato passa; 1 MiB + 1 não é montado e é recusado na leitura */
        memset(grande + MSG_AREA_TEXTO_CABECALHO, 'x', AREA_TEXTO_MAX + 1);
        n = msg_area_texto_montar(grande, (const char *)grande + MSG_AREA_TEXTO_CABECALHO, AREA_TEXTO_MAX);
        CONFERIR(n == MSG_AREA_TEXTO_CABECALHO + AREA_TEXTO_MAX);
        CONFERIR(msg_area_texto_ler(grande, n, &t, &nt) == BCF_OK && nt == AREA_TEXTO_MAX);
        IGUAL(msg_area_texto_montar(grande, (const char *)grande + 5, AREA_TEXTO_MAX + 1), 0);
        gravar_u32(grande + 1, AREA_TEXTO_MAX + 1);
        IGUAL(msg_area_texto_ler(grande, MSG_AREA_TEXTO_CABECALHO + AREA_TEXTO_MAX + 1, &t, &nt), BCF_ERRO_LIMITE);
        gravar_u32(grande + 1, 0xFFFFFFFFu);
        IGUAL(msg_area_texto_ler(grande, 100, &t, &nt), BCF_ERRO_LIMITE);
        free(grande);
    }

    /* PEDIR_ARQUIVOS, FIM */
    {
        uint32_t g;
        IGUAL(msg_pedir_arquivos_montar(b, 0xDEADBEEFu), 5);
        CONFERIR(msg_pedir_arquivos_ler(b, 5, &g) == BCF_OK && g == 0xDEADBEEFu);
        IGUAL(msg_pedir_arquivos_ler(b, 4, &g), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_transf_fim_montar(b, 77), 5);
        CONFERIR(msg_transf_fim_ler(b, 5, &g) == BCF_OK && g == 77);
        IGUAL(msg_transf_fim_ler(b, 3, &g), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_pedir_arquivos_ler(b, 5, &g), BCF_ERRO_PROTOCOLO); /* tipo errado */
    }

    /* TRANSF_INICIO */
    {
        msg_transf_inicio i = {42, TRANSF_MOTIVO_SOLTAR, 640, 480, 3, 123456789ull}, l;
        IGUAL(msg_transf_inicio_montar(b, &i), MSG_TRANSF_INICIO_TAM);
        CONFERIR(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l) == BCF_OK && l.id == 42 && l.motivo == 1);
        CONFERIR(l.x == 640 && l.y == 480 && l.quantidade == 3 && l.total == 123456789ull);
        IGUAL(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM - 1, &l), BCF_ERRO_PROTOCOLO);
        i.motivo = 2;
        msg_transf_inicio_montar(b, &i);
        CONFERIR(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l) == BCF_ERRO_LIMITE && l.id == 42);
        i.motivo = TRANSF_MOTIVO_COLAR;
        msg_transf_inicio_montar(b, &i);
        IGUAL(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l), BCF_ERRO_LIMITE); /* x, y no motivo 0 */
        i.x = i.y = 0;
        msg_transf_inicio_montar(b, &i);
        IGUAL(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l), BCF_OK);
        i.quantidade = TRANSF_ITENS_MAX;
        i.total = TRANSF_TOTAL_MAX;
        msg_transf_inicio_montar(b, &i);
        IGUAL(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l), BCF_OK);
        i.quantidade = TRANSF_ITENS_MAX + 1;
        msg_transf_inicio_montar(b, &i);
        IGUAL(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l), BCF_ERRO_LIMITE);
        i.quantidade = 1;
        i.total = TRANSF_TOTAL_MAX + 1;
        msg_transf_inicio_montar(b, &i);
        IGUAL(msg_transf_inicio_ler(b, MSG_TRANSF_INICIO_TAM, &l), BCF_ERRO_LIMITE);
    }

    /* TRANSF_ITEM */
    {
        transf_item it = {1000, 0, "pasta/arquivo.txt"}, lido;
        char cam[CAMINHO_MAX + 1];
        uint32_t id, indice;
        n = msg_transf_item_montar(b, 5, 9, &it);
        IGUAL(n, 20u + 17u);
        CONFERIR(msg_transf_item_ler(b, n, &id, &indice, &lido, cam) == BCF_OK && id == 5 && indice == 9);
        CONFERIR(lido.tamanho == 1000 && lido.flags == 0 && strcmp(lido.caminho, "pasta/arquivo.txt") == 0);
        for (size_t k = 0; k < n; k++)
            CONFERIR(msg_transf_item_ler(b, k, &id, &indice, &lido, cam) == BCF_ERRO_PROTOCOLO);
        it.flags = 2;
        n = msg_transf_item_montar(b, 5, 9, &it);
        IGUAL(msg_transf_item_ler(b, n, &id, &indice, &lido, cam), BCF_ERRO_LIMITE);
        it.flags = ITEM_PASTA; /* pasta com tamanho */
        n = msg_transf_item_montar(b, 5, 9, &it);
        IGUAL(msg_transf_item_ler(b, n, &id, &indice, &lido, cam), BCF_ERRO_LIMITE);
        it.tamanho = 0;
        n = msg_transf_item_montar(b, 5, 9, &it);
        IGUAL(msg_transf_item_ler(b, n, &id, &indice, &lido, cam), BCF_OK);
        it.caminho = "../fora";
        n = msg_transf_item_montar(b, 6, 9, &it);
        CONFERIR(msg_transf_item_ler(b, n, &id, &indice, &lido, cam) == BCF_ERRO_CAMINHO && id == 6);
        it.caminho = "";
        n = msg_transf_item_montar(b, 6, 9, &it);
        IGUAL(msg_transf_item_ler(b, n, &id, &indice, &lido, cam), BCF_ERRO_CAMINHO);
        it.tamanho = TRANSF_TOTAL_MAX + 1;
        it.flags = 0;
        it.caminho = "a";
        n = msg_transf_item_montar(b, 6, 9, &it);
        IGUAL(msg_transf_item_ler(b, n, &id, &indice, &lido, cam), BCF_ERRO_LIMITE);
        /* caminho com tamanho 1025 (os bytes estão lá): recusado como caminho */
        memset(b + 20, 'a', 1025);
        gravar_u16(b + 18, 1025);
        b[17] = 0;
        gravar_u64(b + 9, 1);
        IGUAL(msg_transf_item_ler(b, 20 + 1025, &id, &indice, &lido, cam), BCF_ERRO_CAMINHO);
        gravar_u16(b + 18, 1024);
        for (int k = 100; k < 1024; k += 100)
            b[20 + k] = '/';
        IGUAL(msg_transf_item_ler(b, 20 + 1024, &id, &indice, &lido, cam), BCF_OK);
        gravar_u16(b + 18, 1030); /* mais do que há na mensagem */
        IGUAL(msg_transf_item_ler(b, 20 + 1025, &id, &indice, &lido, cam), BCF_ERRO_PROTOCOLO);
        {
            char longo[1100];
            memset(longo, 'a', 1025);
            longo[1025] = 0;
            it.caminho = longo;
            IGUAL(msg_transf_item_montar(b, 1, 1, &it), 0);
        }
    }

    /* TRANSF_DADOS */
    {
        uint8_t *g = malloc(MSG_TRANSF_DADOS_MAX + 10);
        const uint8_t *d;
        size_t nd;
        uint32_t id;
        sortear_bytes(g + 5, TRANSF_DADOS_MAX + 1);
        n = msg_transf_dados_montar(g, 3, g + 5, TRANSF_DADOS_MAX);
        IGUAL(n, (size_t)MSG_TRANSF_DADOS_MAX);
        CONFERIR(msg_transf_dados_ler(g, n, &id, &d, &nd) == BCF_OK && id == 3 && nd == TRANSF_DADOS_MAX);
        CONFERIR(d == g + 5);
        IGUAL(msg_transf_dados_ler(g, n + 1, &id, &d, &nd), BCF_ERRO_LIMITE);
        IGUAL(msg_transf_dados_ler(g, 5, &id, &d, &nd), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_transf_dados_ler(g, 4, &id, &d, &nd), BCF_ERRO_PROTOCOLO);
        IGUAL(msg_transf_dados_montar(g, 3, g + 5, 0), 0);
        IGUAL(msg_transf_dados_montar(g, 3, g + 5, TRANSF_DADOS_MAX + 1), 0);
        n = msg_transf_dados_montar(b, 4, (const uint8_t *)"abc", 3);
        CONFERIR(n == 8 && msg_transf_dados_ler(b, n, &id, &d, &nd) == BCF_OK && nd == 3 && !memcmp(d, "abc", 3));
        free(g);
    }

    /* TRANSF_CANCELAR e TRANSF_RESULTADO */
    {
        uint32_t id;
        int sit;
        char texto[64];
        n = msg_transf_cancelar_montar(b, 8, "Cancelado pela pessoa");
        CONFERIR(msg_transf_cancelar_ler(b, n, &id, texto) == BCF_OK && id == 8);
        CONFERIR(strcmp(texto, "Cancelado pela pessoa") == 0);
        IGUAL(msg_transf_cancelar_ler(b, n - 1, &id, texto), BCF_ERRO_PROTOCOLO);
        n = msg_transf_resultado_montar(b, 9, TRANSF_FEITO, "\xc3\x81rea de Trabalho");
        CONFERIR(msg_transf_resultado_ler(b, n, &id, &sit, texto) == BCF_OK && id == 9 && sit == 0);
        CONFERIR(strcmp(texto, "\xc3\x81rea de Trabalho") == 0);
        IGUAL(msg_transf_resultado_ler(b, n - 1, &id, &sit, texto), BCF_ERRO_PROTOCOLO);
        n = msg_transf_resultado_montar(b, 9, 5, "x");
        IGUAL(msg_transf_resultado_ler(b, n, &id, &sit, texto), BCF_ERRO_PROTOCOLO);
        n = msg_transf_resultado_montar(b, 9, TRANSF_RECUSADO, NULL);
        CONFERIR(msg_transf_resultado_ler(b, n, &id, &sit, texto) == BCF_OK && sit == 4 && texto[0] == 0);
    }
}

static void teste_area_arquivos(void)
{
    transf_item itens[4] = {
        {0, ITEM_PASTA, "Fotos"},
        {123456, 0, "Fotos/festa.jpg"},
        {0, 0, "vazio.txt"},
        {7, 0, "notas.txt"},
    };
    uint8_t *q;
    size_t n;
    msg_area_arquivos a;
    transf_item it;
    int cont = 0;

    IGUAL(msg_area_arquivos_montar(17, itens, 4, &q, &n), BCF_OK);
    CONFERIR(q[QUADRO_CABECALHO] == MSG_AREA_ARQUIVOS);
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_OK);
    CONFERIR(a.geracao == 17 && a.quantidade == 4 && a.total == 123463);
    while (msg_area_arquivos_proximo(&a, &it)) {
        CONFERIR(it.tamanho == itens[cont].tamanho && it.flags == itens[cont].flags);
        CONFERIR(strcmp(it.caminho, itens[cont].caminho) == 0);
        cont++;
    }
    IGUAL(cont, 4);
    /* cortada em qualquer ponto: protocolo */
    for (size_t k = 0; k < n; k++)
        CONFERIR(msg_area_arquivos_ler(q + QUADRO_CABECALHO, k, &a) == BCF_ERRO_PROTOCOLO);
    /* quantidade mentirosa: a mais = curta (protocolo); a menos = sobra ignorada, mas o total não fecha */
    gravar_u32(q + QUADRO_CABECALHO + 5, 5);
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_ERRO_PROTOCOLO);
    gravar_u32(q + QUADRO_CABECALHO + 5, 3);
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_ERRO_LIMITE);
    gravar_u32(q + QUADRO_CABECALHO + 5, 10001);
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_ERRO_LIMITE);
    gravar_u32(q + QUADRO_CABECALHO + 5, 4);
    /* total diferente da soma */
    gravar_u64(q + QUADRO_CABECALHO + 9, 123464);
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_ERRO_LIMITE);
    gravar_u64(q + QUADRO_CABECALHO + 9, TRANSF_TOTAL_MAX + 1);
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_ERRO_LIMITE);
    gravar_u64(q + QUADRO_CABECALHO + 9, 123463);
    /* caminho inválido no meio (".." no lugar de "Fo") */
    q[QUADRO_CABECALHO + 17 + 11] = '.';
    q[QUADRO_CABECALHO + 17 + 12] = '.';
    q[QUADRO_CABECALHO + 17 + 13] = '/';
    IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_ERRO_CAMINHO);
    free(q);

    /* quantidade 0 = não há mais arquivos */
    IGUAL(msg_area_arquivos_montar(18, NULL, 0, &q, &n), BCF_OK);
    CONFERIR(n == 17 && msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a) == BCF_OK && a.quantidade == 0);
    CONFERIR(!msg_area_arquivos_proximo(&a, &it));
    free(q);

    /* limites ao montar */
    {
        transf_item *muitos = malloc(sizeof(transf_item) * (TRANSF_ITENS_MAX + 1));
        for (uint32_t i = 0; i <= TRANSF_ITENS_MAX; i++) {
            muitos[i].tamanho = 1;
            muitos[i].flags = 0;
            muitos[i].caminho = "arquivo-com-nome.txt";
        }
        IGUAL(msg_area_arquivos_montar(1, muitos, TRANSF_ITENS_MAX + 1, &q, &n), BCF_ERRO_LIMITE);
        IGUAL(msg_area_arquivos_montar(1, muitos, TRANSF_ITENS_MAX, &q, &n), BCF_OK);
        IGUAL(msg_area_arquivos_ler(q + QUADRO_CABECALHO, n, &a), BCF_OK);
        IGUAL(a.quantidade, TRANSF_ITENS_MAX);
        free(q);
        muitos[0].tamanho = 3ull << 30;
        muitos[1].tamanho = 3ull << 30;
        IGUAL(msg_area_arquivos_montar(1, muitos, 2, &q, &n), BCF_ERRO_LIMITE);
        muitos[1].tamanho = 1ull << 30; /* 4 GiB exatos */
        IGUAL(msg_area_arquivos_montar(1, muitos, 2, &q, &n), BCF_OK);
        free(q);
        muitos[1].caminho = "a/../b";
        IGUAL(msg_area_arquivos_montar(1, muitos, 2, &q, &n), BCF_ERRO_CAMINHO);
        muitos[1].caminho = "b";
        muitos[1].flags = ITEM_PASTA;
        IGUAL(msg_area_arquivos_montar(1, muitos, 2, &q, &n), BCF_ERRO_LIMITE);
        muitos[1].caminho = NULL;
        IGUAL(msg_area_arquivos_montar(1, muitos, 2, &q, &n), BCF_ERRO_CAMINHO);
        free(muitos);
    }
}

/* ======================== Transferência ======================== */

#define DISCO_MAX 16

typedef struct disco_mem {
    int comecou, desistiu, abertos, fechados;
    uint32_t id;
    uint64_t total;
    int n;
    char nome[DISCO_MAX][CAMINHO_MAX + 1];
    int pasta[DISCO_MAX];
    uint8_t *conteudo[DISCO_MAX];
    size_t tam[DISCO_MAX], cap[DISCO_MAX];
    int aberto;               /* índice do arquivo aberto ou -1 */
    int resposta_comecar;     /* devolvido por comecar */
    int falhar_escrita;       /* devolvido por escrever (0 = certo) */
} disco_mem;

static int dm_comecar(void *ctx, uint32_t id, uint64_t total)
{
    disco_mem *d = ctx;
    d->id = id;
    d->total = total;
    if (d->resposta_comecar)
        return d->resposta_comecar;
    d->comecou++;
    return 0;
}

static int dm_criar_pasta(void *ctx, const char *caminho)
{
    disco_mem *d = ctx;
    if (d->n >= DISCO_MAX)
        return TRANSF_ERRO_GRAVAR;
    strcpy(d->nome[d->n], caminho);
    d->pasta[d->n] = 1;
    d->n++;
    return 0;
}

static int dm_abrir(void *ctx, const char *caminho, uint64_t tamanho)
{
    disco_mem *d = ctx;
    if (d->n >= DISCO_MAX || d->aberto >= 0)
        return TRANSF_ERRO_GRAVAR;
    strcpy(d->nome[d->n], caminho);
    d->pasta[d->n] = 0;
    d->cap[d->n] = (size_t)tamanho;
    d->conteudo[d->n] = malloc(tamanho ? (size_t)tamanho : 1);
    d->tam[d->n] = 0;
    d->aberto = d->n++;
    d->abertos++;
    return 0;
}

static int dm_escrever(void *ctx, const uint8_t *dados, size_t n)
{
    disco_mem *d = ctx;
    int i = d->aberto;
    if (d->falhar_escrita)
        return d->falhar_escrita;
    if (i < 0 || d->tam[i] + n > d->cap[i])
        return TRANSF_ERRO_GRAVAR;
    memcpy(d->conteudo[i] + d->tam[i], dados, n);
    d->tam[i] += n;
    return 0;
}

static int dm_fechar(void *ctx)
{
    disco_mem *d = ctx;
    if (d->aberto < 0)
        return TRANSF_ERRO_GRAVAR;
    d->aberto = -1;
    d->fechados++;
    return 0;
}

static void dm_limpar_itens(disco_mem *d)
{
    for (int i = 0; i < d->n; i++)
        free(d->conteudo[i]);
    d->n = 0;
    d->aberto = -1;
    memset(d->conteudo, 0, sizeof(d->conteudo));
}

static void dm_desistir(void *ctx)
{
    disco_mem *d = ctx;
    d->desistiu++;
    dm_limpar_itens(d);
}

static void dm_iniciar(disco_mem *d, transf_disco *td)
{
    memset(d, 0, sizeof(*d));
    d->aberto = -1;
    td->ctx = d;
    td->comecar = dm_comecar;
    td->criar_pasta = dm_criar_pasta;
    td->abrir = dm_abrir;
    td->escrever = dm_escrever;
    td->fechar = dm_fechar;
    td->desistir = dm_desistir;
}

/* Fonte em memória: o conteúdo de cada item; lê em pedaços de até 'pedaco' bytes; pode falhar no meio. */
typedef struct fonte_mem {
    const uint8_t *conteudo[DISCO_MAX];
    size_t tam[DISCO_MAX];
    int aberto;
    size_t pos;
    size_t pedaco;
    size_t falhar_apos;      /* 0 = nunca; senão a leitura devolve fim do arquivo depois de tantos bytes */
    int abriu, fechou;
} fonte_mem;

static int fm_abrir(void *ctx, uint32_t indice)
{
    fonte_mem *f = ctx;
    if (f->aberto >= 0 || indice >= DISCO_MAX)
        return -1;
    f->aberto = (int)indice;
    f->pos = 0;
    f->abriu++;
    return 0;
}

static int fm_ler(void *ctx, uint8_t *dados, size_t max, size_t *lidos)
{
    fonte_mem *f = ctx;
    size_t resto, n;
    if (f->aberto < 0)
        return -1;
    resto = f->tam[f->aberto] - f->pos;
    if (f->falhar_apos && f->pos >= f->falhar_apos)
        resto = 0;
    n = resto < max ? resto : max;
    if (f->pedaco && n > f->pedaco)
        n = f->pedaco;
    memcpy(dados, f->conteudo[f->aberto] + f->pos, n);
    f->pos += n;
    *lidos = n;
    return 0;
}

static void fm_fechar(void *ctx)
{
    fonte_mem *f = ctx;
    f->aberto = -1;
    f->fechou++;
}

static void fm_iniciar(fonte_mem *f, transf_fonte *tf)
{
    memset(f, 0, sizeof(*f));
    f->aberto = -1;
    tf->ctx = f;
    tf->abrir = fm_abrir;
    tf->ler = fm_ler;
    tf->fechar = fm_fechar;
}

/* Passa todas as mensagens do enviador para o receptor; guarda a sequência de tipos. */
static int transferir(transf_enviador *e, transf_receptor *r, transf_evento *ultimo, uint8_t *tipos, int max_tipos)
{
    uint8_t *q;
    size_t n;
    int k = 0;
    memset(ultimo, 0, sizeof(*ultimo));
    while (transf_enviador_proxima(e, &q, &n) == 1) {
        transf_evento ev;
        if (k < max_tipos)
            tipos[k] = q[QUADRO_CABECALHO];
        k++;
        if (transf_receptor_mensagem(r, q + QUADRO_CABECALHO, n, &ev) != BCF_OK)
            return -1;
        if (ev.tipo != TRANSF_EV_NADA && ev.tipo != TRANSF_EV_ANDAMENTO)
            *ultimo = ev;
        if (k > 10000)
            return -1;
    }
    return k;
}

static void teste_transf_ida_e_volta(void)
{
    static uint8_t grande[300000];
    static const uint8_t pequeno[5] = {1, 2, 3, 4, 5};
    transf_item itens[5] = {
        {0, ITEM_PASTA, "docs"},
        {sizeof(grande), 0, "docs/a.bin"},
        {0, 0, "docs/vazio.txt"},
        {sizeof(pequeno), 0, "b.bin"},
        {0, ITEM_PASTA, "outra"},
    };
    static const uint8_t sequencia[] = {MSG_TRANSF_INICIO, MSG_TRANSF_ITEM, MSG_TRANSF_ITEM, MSG_TRANSF_DADOS,
                                        MSG_TRANSF_DADOS, MSG_TRANSF_ITEM, MSG_TRANSF_ITEM, MSG_TRANSF_DADOS,
                                        MSG_TRANSF_ITEM, MSG_TRANSF_FIM};
    disco_mem dm;
    transf_disco td;
    fonte_mem fm;
    transf_fonte tf;
    transf_enviador e;
    transf_receptor r;
    transf_evento ev;
    uint8_t tipos[32];
    int k;

    sortear_bytes(grande, sizeof(grande));
    dm_iniciar(&dm, &td);
    fm_iniciar(&fm, &tf);
    fm.conteudo[1] = grande;
    fm.tam[1] = sizeof(grande);
    fm.conteudo[3] = pequeno;
    fm.tam[3] = sizeof(pequeno);

    transf_enviador_iniciar(&e);
    transf_receptor_iniciar(&r, &td, 1);
    IGUAL(transf_enviador_comecar(&e, &tf, 7, TRANSF_MOTIVO_SOLTAR, 10, 20, itens, 5), BCF_OK);
    CONFERIR(transf_enviador_ativo(&e));
    CONFERIR(transf_enviador_tem_mais(&e));
    IGUAL(transf_enviador_comecar(&e, &tf, 8, TRANSF_MOTIVO_SOLTAR, 10, 20, itens, 5), BCF_ERRO); /* uma por vez */
    k = transferir(&e, &r, &ev, tipos, 32);
    IGUAL(k, (int)sizeof(sequencia));
    CONFERIR(memcmp(tipos, sequencia, sizeof(sequencia)) == 0);
    IGUAL(ev.tipo, TRANSF_EV_TERMINOU);
    IGUAL(ev.id, 7);
    CONFERIR(!r.ativo && r.inicio.motivo == TRANSF_MOTIVO_SOLTAR && r.inicio.x == 10 && r.inicio.y == 20);
    CONFERIR(r.recebido == sizeof(grande) + sizeof(pequeno) && r.inicio.total == r.recebido);
    CONFERIR(e.enviado == r.recebido);
    IGUAL(dm.n, 5);
    CONFERIR(dm.pasta[0] && strcmp(dm.nome[0], "docs") == 0);
    CONFERIR(!dm.pasta[1] && dm.tam[1] == sizeof(grande) && memcmp(dm.conteudo[1], grande, sizeof(grande)) == 0);
    CONFERIR(!dm.pasta[2] && dm.tam[2] == 0 && strcmp(dm.nome[2], "docs/vazio.txt") == 0);
    CONFERIR(dm.tam[3] == 5 && memcmp(dm.conteudo[3], pequeno, 5) == 0);
    CONFERIR(dm.pasta[4]);
    CONFERIR(dm.abertos == 3 && dm.fechados == 3 && dm.desistiu == 0 && dm.comecou == 1 && dm.total == r.recebido);
    CONFERIR(fm.abriu == 2 && fm.fechou == 2);
    /* ainda esperando o resultado: ativo, mas sem nada para mandar (o laço pode esperar sem prazo) */
    CONFERIR(transf_enviador_ativo(&e));
    CONFERIR(!transf_enviador_tem_mais(&e));
    {
        uint8_t res[MSG_TRANSF_RESULTADO_MAX];
        size_t n = msg_transf_resultado_montar(res, 99, TRANSF_FEITO, "x");
        IGUAL(transf_enviador_mensagem(&e, res, n, &ev), BCF_OK); /* outro id: ignora */
        IGUAL(ev.tipo, TRANSF_EV_NADA);
        n = msg_transf_resultado_montar(res, 7, TRANSF_FEITO, "\xc3\x81rea de Trabalho");
        IGUAL(transf_enviador_mensagem(&e, res, n, &ev), BCF_OK);
        CONFERIR(ev.tipo == TRANSF_EV_TERMINOU && ev.situacao == TRANSF_FEITO && ev.id == 7);
        CONFERIR(strcmp(ev.texto, "\xc3\x81rea de Trabalho") == 0);
        CONFERIR(!transf_enviador_ativo(&e));
        CONFERIR(!transf_enviador_tem_mais(&e));
        IGUAL(transf_enviador_mensagem(&e, res, 3, &ev), BCF_ERRO_PROTOCOLO);
    }
    dm_limpar_itens(&dm);

    /* De novo, com leitura em pedaços pequenos (muitos TRANSF_DADOS) e motivo 0 (x, y zerados). */
    fm.pedaco = 1000;
    IGUAL(transf_enviador_comecar(&e, &tf, 8, TRANSF_MOTIVO_COLAR, 10, 20, itens, 5), BCF_OK);
    k = transferir(&e, &r, &ev, tipos, 32);
    /* INICIO + 5 ITEM + 300 + 1 DADOS + FIM */
    CONFERIR(k == 1 + 5 + 301 + 1 && ev.tipo == TRANSF_EV_TERMINOU && ev.id == 8);
    CONFERIR(r.inicio.motivo == 0 && r.inicio.x == 0 && r.inicio.y == 0);
    CONFERIR(memcmp(dm.conteudo[1], grande, sizeof(grande)) == 0);
    dm_limpar_itens(&dm);

    /* Viewer não aceita motivo 1: recusa, nada é gravado, o resto é ignorado. */
    transf_receptor_iniciar(&r, &td, 0);
    transf_enviador_liberar(&e);
    transf_enviador_iniciar(&e);
    IGUAL(transf_enviador_comecar(&e, &tf, 9, TRANSF_MOTIVO_SOLTAR, 1, 1, itens, 5), BCF_OK);
    {
        uint8_t *q;
        size_t n;
        int falhas = 0;
        uint32_t id;
        int sit;
        char texto[64];
        while (transf_enviador_proxima(&e, &q, &n) == 1) {
            IGUAL(transf_receptor_mensagem(&r, q + QUADRO_CABECALHO, n, &ev), BCF_OK);
            if (ev.tipo == TRANSF_EV_FALHOU) {
                falhas++;
                CONFERIR(ev.n_resposta > 0 && ev.situacao == TRANSF_RECUSADO && ev.id == 9);
                CONFERIR(msg_transf_resultado_ler(ev.resposta + QUADRO_CABECALHO, ev.n_resposta, &id, &sit, texto)
                         == BCF_OK && id == 9 && sit == TRANSF_RECUSADO);
                /* o enviador recebe o resultado e para (evento de saída separado do de entrada) */
                {
                    transf_evento ev2;
                    IGUAL(transf_enviador_mensagem(&e, ev.resposta + QUADRO_CABECALHO, ev.n_resposta, &ev2),
                          BCF_OK);
                    CONFERIR(ev2.tipo == TRANSF_EV_TERMINOU && ev2.situacao == TRANSF_RECUSADO);
                }
            } else {
                IGUAL(ev.tipo, TRANSF_EV_NADA);
            }
        }
        IGUAL(falhas, 1);
        CONFERIR(dm.comecou == 2 && dm.n == 0 && !transf_enviador_ativo(&e));
    }
    transf_enviador_liberar(&e);
    dm_limpar_itens(&dm);
}

/* Receptor com mensagens montadas à mão. */
typedef struct roteiro {
    transf_receptor r;
    disco_mem dm;
    transf_disco td;
    transf_evento ev;
} roteiro;

static void rt_iniciar(roteiro *rt)
{
    dm_iniciar(&rt->dm, &rt->td);
    transf_receptor_iniciar(&rt->r, &rt->td, 1);
}

static int rt_inicio(roteiro *rt, uint32_t id, uint32_t q, uint64_t total)
{
    uint8_t b[MSG_TRANSF_INICIO_TAM];
    msg_transf_inicio i = {id, TRANSF_MOTIVO_SOLTAR, 1, 2, q, total};
    msg_transf_inicio_montar(b, &i);
    return transf_receptor_mensagem(&rt->r, b, sizeof(b), &rt->ev);
}

static int rt_item(roteiro *rt, uint32_t id, uint32_t indice, uint64_t tam, uint8_t flags, const char *c)
{
    uint8_t b[MSG_TRANSF_ITEM_MAX];
    transf_item it = {tam, flags, c};
    size_t n = msg_transf_item_montar(b, id, indice, &it);
    return transf_receptor_mensagem(&rt->r, b, n, &rt->ev);
}

static int rt_dados(roteiro *rt, uint32_t id, size_t n)
{
    static uint8_t b[MSG_TRANSF_DADOS_MAX + 16];
    size_t m;
    memset(b + 5, 0xAB, n);
    m = n ? msg_transf_dados_montar(b, id, b + 5, n) : 0;
    if (!m) {
        /* monta à mão (0 ou mais que o máximo) */
        b[0] = MSG_TRANSF_DADOS;
        gravar_u32(b + 1, id);
        m = 5 + n;
    }
    return transf_receptor_mensagem(&rt->r, b, m, &rt->ev);
}

static int rt_fim(roteiro *rt, uint32_t id)
{
    uint8_t b[MSG_TRANSF_FIM_TAM];
    msg_transf_fim_montar(b, id);
    return transf_receptor_mensagem(&rt->r, b, sizeof(b), &rt->ev);
}

static int rt_cancelar(roteiro *rt, uint32_t id)
{
    uint8_t b[MSG_TRANSF_CANCELAR_MAX];
    size_t n = msg_transf_cancelar_montar(b, id, "parou");
    return transf_receptor_mensagem(&rt->r, b, n, &rt->ev);
}

/* Confere que o último evento foi FALHOU com a situação e que o que foi gravado sumiu. */
static int rt_falhou(roteiro *rt, uint32_t id, int situacao)
{
    uint32_t rid;
    int rs;
    char texto[64];
    return rt->ev.tipo == TRANSF_EV_FALHOU && rt->ev.id == id && rt->ev.situacao == situacao && !rt->r.ativo
        && msg_transf_resultado_ler(rt->ev.resposta + QUADRO_CABECALHO, rt->ev.n_resposta, &rid, &rs, texto)
               == BCF_OK
        && rid == id && rs == situacao && rt->dm.n == 0;
}

static void teste_transf_receptor(void)
{
    roteiro rt;

    /* transferência vazia */
    rt_iniciar(&rt);
    IGUAL(rt_inicio(&rt, 1, 0, 0), BCF_OK);
    IGUAL(rt.ev.tipo, TRANSF_EV_COMECOU);
    IGUAL(rt_fim(&rt, 1), BCF_OK);
    IGUAL(rt.ev.tipo, TRANSF_EV_TERMINOU);

    /* caminho inválido: recusado (4), o que gravou é apagado */
    rt_iniciar(&rt);
    rt_inicio(&rt, 2, 2, 0);
    IGUAL(rt_item(&rt, 2, 0, 0, ITEM_PASTA, "ok"), BCF_OK);
    IGUAL(rt.dm.n, 1);
    IGUAL(rt_item(&rt, 2, 1, 0, 0, "../x"), BCF_OK);
    CONFERIR(rt_falhou(&rt, 2, TRANSF_RECUSADO) && rt.dm.desistiu == 1);
    /* depois da recusa, pedaços atrasados do mesmo id são ignorados */
    IGUAL(rt_item(&rt, 2, 1, 0, 0, "y"), BCF_OK);
    IGUAL(rt.ev.tipo, TRANSF_EV_NADA);
    IGUAL(rt_fim(&rt, 2), BCF_OK);
    IGUAL(rt.ev.tipo, TRANSF_EV_NADA);
    {
        static const char *ruins[] = {"CON", "a\\b", "C:/x", "/abs", "a/", "x:y", "nul.txt"};
        for (size_t i = 0; i < sizeof(ruins) / sizeof(ruins[0]); i++) {
            rt_iniciar(&rt);
            rt_inicio(&rt, 3, 1, 0);
            IGUAL(rt_item(&rt, 3, 0, 0, 0, ruins[i]), BCF_OK);
            CONFERIR(rt_falhou(&rt, 3, TRANSF_RECUSADO));
        }
    }

    /* fora de ordem */
    rt_iniciar(&rt);
    rt_inicio(&rt, 4, 2, 0);
    IGUAL(rt_item(&rt, 4, 1, 0, 0, "a"), BCF_OK);
    CONFERIR(rt_falhou(&rt, 4, TRANSF_CANCELADO));
    /* item além da quantidade */
    rt_iniciar(&rt);
    rt_inicio(&rt, 5, 1, 0);
    rt_item(&rt, 5, 0, 0, 0, "a");
    IGUAL(rt_item(&rt, 5, 1, 0, 0, "b"), BCF_OK);
    CONFERIR(rt_falhou(&rt, 5, TRANSF_CANCELADO));
    /* dados a mais que o item */
    rt_iniciar(&rt);
    rt_inicio(&rt, 6, 1, 10);
    rt_item(&rt, 6, 0, 10, 0, "a");
    IGUAL(rt_dados(&rt, 6, 11), BCF_OK);
    CONFERIR(rt_falhou(&rt, 6, TRANSF_CANCELADO) && rt.dm.desistiu == 1);
    /* item novo antes de terminar o anterior */
    rt_iniciar(&rt);
    rt_inicio(&rt, 7, 2, 20);
    rt_item(&rt, 7, 0, 10, 0, "a");
    rt_dados(&rt, 7, 5);
    IGUAL(rt_item(&rt, 7, 1, 10, 0, "b"), BCF_OK);
    CONFERIR(rt_falhou(&rt, 7, TRANSF_CANCELADO));
    /* FIM com arquivo incompleto */
    rt_iniciar(&rt);
    rt_inicio(&rt, 8, 1, 10);
    rt_item(&rt, 8, 0, 10, 0, "a");
    rt_dados(&rt, 8, 5);
    IGUAL(rt_fim(&rt, 8), BCF_OK);
    CONFERIR(rt_falhou(&rt, 8, TRANSF_CANCELADO));
    /* FIM com itens faltando */
    rt_iniciar(&rt);
    rt_inicio(&rt, 9, 2, 0);
    rt_item(&rt, 9, 0, 0, 0, "a");
    IGUAL(rt_fim(&rt, 9), BCF_OK);
    CONFERIR(rt_falhou(&rt, 9, TRANSF_CANCELADO));
    /* total: item maior que o total anunciado; soma menor que o total */
    rt_iniciar(&rt);
    rt_inicio(&rt, 10, 1, 10);
    IGUAL(rt_item(&rt, 10, 0, 11, 0, "a"), BCF_OK);
    CONFERIR(rt_falhou(&rt, 10, TRANSF_CANCELADO));
    rt_iniciar(&rt);
    rt_inicio(&rt, 11, 1, 10);
    rt_item(&rt, 11, 0, 5, 0, "a");
    rt_dados(&rt, 11, 5);
    IGUAL(rt_fim(&rt, 11), BCF_OK);
    CONFERIR(rt_falhou(&rt, 11, TRANSF_CANCELADO));
    /* dados sem arquivo aberto (depois de pasta) */
    rt_iniciar(&rt);
    rt_inicio(&rt, 12, 1, 0);
    rt_item(&rt, 12, 0, 0, ITEM_PASTA, "p");
    IGUAL(rt_dados(&rt, 12, 1), BCF_OK);
    CONFERIR(rt_falhou(&rt, 12, TRANSF_CANCELADO));
    /* pedaço grande demais: recusado; pedaço vazio: protocolo (feche) e o gravado é apagado */
    rt_iniciar(&rt);
    rt_inicio(&rt, 13, 1, 1000000);
    rt_item(&rt, 13, 0, 1000000, 0, "a");
    IGUAL(rt_dados(&rt, 13, TRANSF_DADOS_MAX + 1), BCF_OK);
    CONFERIR(rt_falhou(&rt, 13, TRANSF_RECUSADO));
    rt_iniciar(&rt);
    rt_inicio(&rt, 14, 1, 10);
    rt_item(&rt, 14, 0, 10, 0, "a");
    IGUAL(rt_dados(&rt, 14, 0), BCF_ERRO_PROTOCOLO);
    CONFERIR(!rt.r.ativo && rt.dm.desistiu == 1 && rt.dm.n == 0);
    /* INICIO curto: protocolo */
    rt_iniciar(&rt);
    {
        uint8_t b[MSG_TRANSF_INICIO_TAM];
        msg_transf_inicio i = {1, 0, 0, 0, 1, 1};
        msg_transf_inicio_montar(b, &i);
        IGUAL(transf_receptor_mensagem(&rt.r, b, sizeof(b) - 1, &rt.ev), BCF_ERRO_PROTOCOLO);
        /* limites: recusa */
        i.quantidade = TRANSF_ITENS_MAX + 1;
        msg_transf_inicio_montar(b, &i);
        IGUAL(transf_receptor_mensagem(&rt.r, b, sizeof(b), &rt.ev), BCF_OK);
        CONFERIR(rt_falhou(&rt, 1, TRANSF_RECUSADO) && rt.dm.comecou == 0);
    }

    /* erros de disco */
    rt_iniciar(&rt);
    rt.dm.resposta_comecar = TRANSF_SEM_ESPACO;
    IGUAL(rt_inicio(&rt, 15, 1, 10), BCF_OK);
    CONFERIR(rt_falhou(&rt, 15, TRANSF_SEM_ESPACO) && rt.dm.desistiu == 0);
    rt_iniciar(&rt);
    rt_inicio(&rt, 16, 1, 10);
    rt_item(&rt, 16, 0, 10, 0, "a");
    rt.dm.falhar_escrita = TRANSF_ERRO_GRAVAR;
    IGUAL(rt_dados(&rt, 16, 4), BCF_OK);
    CONFERIR(rt_falhou(&rt, 16, TRANSF_ERRO_GRAVAR) && rt.dm.desistiu == 1);
    rt_iniciar(&rt);
    rt_inicio(&rt, 17, 1, 10);
    rt_item(&rt, 17, 0, 10, 0, "a");
    rt.dm.falhar_escrita = 99; /* valor estranho conta como erro ao gravar */
    rt_dados(&rt, 17, 4);
    CONFERIR(rt_falhou(&rt, 17, TRANSF_ERRO_GRAVAR));
    /* nome repetido: o disco recusa (CREATE_NEW) */
    rt_iniciar(&rt);
    rt_inicio(&rt, 18, 2, 0);
    rt_item(&rt, 18, 0, 0, 0, "a");
    rt.dm.aberto = 0; /* simula o disco recusando o segundo */
    IGUAL(rt_item(&rt, 18, 1, 0, 0, "a"), BCF_OK);
    CONFERIR(rt_falhou(&rt, 18, TRANSF_ERRO_GRAVAR));

    /* segunda INICIO com outra ativa: a nova é recusada, a ativa continua */
    rt_iniciar(&rt);
    rt_inicio(&rt, 20, 1, 3);
    rt_item(&rt, 20, 0, 3, 0, "a");
    IGUAL(rt_inicio(&rt, 21, 1, 3), BCF_OK);
    CONFERIR(rt.ev.tipo == TRANSF_EV_FALHOU && rt.ev.id == 21 && rt.ev.situacao == TRANSF_RECUSADO);
    CONFERIR(rt.r.ativo && rt.r.inicio.id == 20);
    IGUAL(rt_dados(&rt, 21, 3), BCF_OK); /* da outra: ignorado */
    IGUAL(rt.ev.tipo, TRANSF_EV_NADA);
    rt_dados(&rt, 20, 3);
    IGUAL(rt_fim(&rt, 20), BCF_OK);
    IGUAL(rt.ev.tipo, TRANSF_EV_TERMINOU);
    dm_limpar_itens(&rt.dm);
    /* mesma id de novo enquanto ativa: desfaz */
    rt_iniciar(&rt);
    rt_inicio(&rt, 22, 1, 3);
    IGUAL(rt_inicio(&rt, 22, 1, 3), BCF_OK);
    CONFERIR(rt_falhou(&rt, 22, TRANSF_RECUSADO) && rt.dm.desistiu == 1);

    /* TRANSF_CANCELAR do outro lado: da ativa = desfaz; de outra = só avisa */
    rt_iniciar(&rt);
    rt_inicio(&rt, 30, 1, 3);
    rt_item(&rt, 30, 0, 3, 0, "a");
    IGUAL(rt_cancelar(&rt, 31), BCF_OK);
    CONFERIR(rt.ev.tipo == TRANSF_EV_CANCELADA && rt.ev.id == 31 && rt.r.ativo && rt.ev.n_resposta == 0);
    IGUAL(rt_cancelar(&rt, 30), BCF_OK);
    CONFERIR(rt.ev.tipo == TRANSF_EV_CANCELADA && rt.ev.id == 30 && !rt.r.ativo && rt.dm.desistiu == 1);
    CONFERIR(strcmp(rt.ev.texto, "parou") == 0 && rt.dm.n == 0);
    IGUAL(rt_dados(&rt, 30, 3), BCF_OK);
    IGUAL(rt.ev.tipo, TRANSF_EV_NADA);

    /* a pessoa cancela: TRANSF_CANCELAR pronto para mandar */
    rt_iniciar(&rt);
    rt_inicio(&rt, 40, 1, 3);
    transf_receptor_cancelar(&rt.r, "Cancelado", &rt.ev);
    {
        uint32_t id;
        char texto[64];
        CONFERIR(rt.ev.n_resposta > 0 && rt.dm.desistiu == 1 && !rt.r.ativo);
        CONFERIR(msg_transf_cancelar_ler(rt.ev.resposta + QUADRO_CABECALHO, rt.ev.n_resposta, &id, texto) == BCF_OK);
        CONFERIR(id == 40 && strcmp(texto, "Cancelado") == 0);
    }
    transf_receptor_cancelar(&rt.r, "x", &rt.ev);
    CONFERIR(rt.ev.tipo == TRANSF_EV_NADA && rt.ev.n_resposta == 0);
    /* sessão caiu */
    rt_iniciar(&rt);
    rt_inicio(&rt, 41, 1, 3);
    rt_item(&rt, 41, 0, 3, 0, "a");
    transf_receptor_encerrar(&rt.r);
    CONFERIR(!rt.r.ativo && rt.dm.desistiu == 1 && rt.dm.n == 0);
    /* outros tipos: nada */
    {
        uint8_t b[2] = {MSG_PEDIR_TELA, 0};
        IGUAL(transf_receptor_mensagem(&rt.r, b, 2, &rt.ev), BCF_OK);
        IGUAL(rt.ev.tipo, TRANSF_EV_NADA);
    }
}

static void teste_transf_enviador(void)
{
    static const uint8_t conteudo[100] = {1};
    transf_item itens[2] = {{100, 0, "a.bin"}, {100, 0, "b.bin"}};
    fonte_mem fm;
    transf_fonte tf;
    transf_enviador e;
    transf_evento ev;
    uint8_t *q;
    size_t n;
    uint32_t id;
    char texto[64];

    fm_iniciar(&fm, &tf);
    fm.conteudo[0] = fm.conteudo[1] = conteudo;
    fm.tam[0] = fm.tam[1] = 100;
    fm.falhar_apos = 40; /* o arquivo "encolheu": fim antes da hora */
    fm.pedaco = 30;
    transf_enviador_iniciar(&e);
    IGUAL(transf_enviador_comecar(&e, &tf, 50, 0, 0, 0, itens, 2), BCF_OK);
    {
        int voltas = 0, cancelou = 0;
        while (transf_enviador_proxima(&e, &q, &n) == 1 && voltas++ < 20) {
            if (q[QUADRO_CABECALHO] == MSG_TRANSF_CANCELAR) {
                cancelou = 1;
                CONFERIR(msg_transf_cancelar_ler(q + QUADRO_CABECALHO, n, &id, texto) == BCF_OK && id == 50);
            }
        }
        CONFERIR(cancelou && e.erro_leitura && !transf_enviador_ativo(&e) && fm.fechou == fm.abriu);
    }

    /* o outro lado cancela no meio */
    fm_iniciar(&fm, &tf);
    fm.conteudo[0] = fm.conteudo[1] = conteudo;
    fm.tam[0] = fm.tam[1] = 100;
    fm.pedaco = 10;
    IGUAL(transf_enviador_comecar(&e, &tf, 51, 0, 0, 0, itens, 2), BCF_OK);
    for (int i = 0; i < 4; i++)
        IGUAL(transf_enviador_proxima(&e, &q, &n), 1);
    {
        uint8_t b[MSG_TRANSF_CANCELAR_MAX];
        size_t m = msg_transf_cancelar_montar(b, 52, "outro");
        IGUAL(transf_enviador_mensagem(&e, b, m, &ev), BCF_OK);
        CONFERIR(ev.tipo == TRANSF_EV_NADA && transf_enviador_ativo(&e));
        m = msg_transf_cancelar_montar(b, 51, "Cancelado no PC");
        IGUAL(transf_enviador_mensagem(&e, b, m, &ev), BCF_OK);
        CONFERIR(ev.tipo == TRANSF_EV_CANCELADA && ev.id == 51 && strcmp(ev.texto, "Cancelado no PC") == 0);
        CONFERIR(!transf_enviador_ativo(&e) && fm.aberto == -1);
        IGUAL(transf_enviador_proxima(&e, &q, &n), 0);
        IGUAL(transf_enviador_mensagem(&e, b, 2, &ev), BCF_ERRO_PROTOCOLO);
    }

    /* a pessoa cancela o envio */
    IGUAL(transf_enviador_comecar(&e, &tf, 53, 0, 0, 0, itens, 2), BCF_OK);
    IGUAL(transf_enviador_proxima(&e, &q, &n), 1);
    transf_enviador_cancelar(&e, "Parei", &ev);
    CONFERIR(ev.n_resposta > 0 && !transf_enviador_ativo(&e));
    CONFERIR(msg_transf_cancelar_ler(ev.resposta + QUADRO_CABECALHO, ev.n_resposta, &id, texto) == BCF_OK);
    CONFERIR(id == 53 && strcmp(texto, "Parei") == 0);
    transf_enviador_cancelar(&e, "de novo", &ev);
    IGUAL(ev.n_resposta, 0);

    /* listas recusadas */
    itens[1].caminho = "a/../b";
    IGUAL(transf_enviador_comecar(&e, &tf, 54, 0, 0, 0, itens, 2), BCF_ERRO_CAMINHO);
    itens[1].caminho = "b";
    itens[1].tamanho = TRANSF_TOTAL_MAX;
    IGUAL(transf_enviador_comecar(&e, &tf, 54, 0, 0, 0, itens, 2), BCF_ERRO_LIMITE);
    IGUAL(transf_enviador_comecar(&e, &tf, 54, 2, 0, 0, itens, 1), BCF_ERRO); /* motivo desconhecido */
    IGUAL(transf_enviador_proxima(&e, &q, &n), 0);
    transf_enviador_liberar(&e);
}

/* TRANSF_CANCELAR vai para o receptor E para o enviador do mesmo lado (como no agente e no viewer): com os dois
 * ativos ao mesmo tempo, só desfaz a transferência daquele id; a do outro sentido continua. */
static void teste_transf_cancelar_dois_sentidos(void)
{
    static const uint8_t conteudo[100] = {7};
    transf_item itens[1] = {{100, 0, "a.bin"}};
    const uint32_t ID_REC = 5, ID_ENV = 0xC0000001u;
    for (int caso = 0; caso < 2; caso++) {
        roteiro rt;
        fonte_mem fm;
        transf_fonte tf;
        transf_enviador e;
        transf_evento ev_env;
        uint8_t b[MSG_TRANSF_CANCELAR_MAX], *q;
        size_t m, nq;
        uint32_t cancelado = caso == 0 ? ID_REC : ID_ENV;

        rt_iniciar(&rt);
        IGUAL(rt_inicio(&rt, ID_REC, 1, 3), BCF_OK);
        IGUAL(rt_item(&rt, ID_REC, 0, 3, 0, "x.txt"), BCF_OK);
        fm_iniciar(&fm, &tf);
        fm.conteudo[0] = conteudo;
        fm.tam[0] = 100;
        fm.pedaco = 10;
        transf_enviador_iniciar(&e);
        IGUAL(transf_enviador_comecar(&e, &tf, ID_ENV, TRANSF_MOTIVO_SOLTAR, 1, 1, itens, 1), BCF_OK);
        for (int i = 0; i < 3; i++)
            IGUAL(transf_enviador_proxima(&e, &q, &nq), 1);
        CONFERIR(rt.r.ativo && transf_enviador_ativo(&e));

        /* o lado recebe TRANSF_CANCELAR(cancelado) e passa para os dois, como o agente faz */
        m = msg_transf_cancelar_montar(b, cancelado, "parou");
        IGUAL(transf_receptor_mensagem(&rt.r, b, m, &rt.ev), BCF_OK);
        IGUAL(transf_enviador_mensagem(&e, b, m, &ev_env), BCF_OK);
        if (caso == 0) {
            /* era do receptor: só ele é desfeito */
            CONFERIR(rt.ev.tipo == TRANSF_EV_CANCELADA && rt.ev.id == ID_REC && !rt.r.ativo);
            CONFERIR(rt.dm.desistiu == 1 && rt.dm.n == 0);
            CONFERIR(ev_env.tipo == TRANSF_EV_NADA && transf_enviador_ativo(&e) && fm.aberto >= 0);
            IGUAL(transf_enviador_proxima(&e, &q, &nq), 1); /* o envio segue */
        } else {
            /* era do enviador: só ele para */
            CONFERIR(ev_env.tipo == TRANSF_EV_CANCELADA && ev_env.id == ID_ENV && !transf_enviador_ativo(&e));
            CONFERIR(fm.aberto == -1);
            CONFERIR(rt.ev.tipo != TRANSF_EV_FALHOU && rt.r.ativo && rt.dm.desistiu == 0 && rt.ev.n_resposta == 0);
            IGUAL(rt_dados(&rt, ID_REC, 3), BCF_OK); /* o recebimento segue */
            IGUAL(rt_fim(&rt, ID_REC), BCF_OK);
            IGUAL(rt.ev.tipo, TRANSF_EV_TERMINOU);
        }
        transf_enviador_liberar(&e);
        transf_receptor_encerrar(&rt.r);
        dm_limpar_itens(&rt.dm);
    }
}

/* ======================== Textos ======================== */

static void teste_textos(void)
{
    CONFERIR(strcmp(bcf_texto_erro(BCF_ERRO_SENHA), "Senha incorreta") == 0);
    CONFERIR(strcmp(bcf_texto_erro(BCF_ERRO_REDE), "A conexão caiu") == 0);
    CONFERIR(strlen(bcf_texto_erro(12345)) > 0);
    for (int s = 0; s <= 5; s++)
        CONFERIR(strlen(bcf_texto_situacao(s)) > 0 && strlen(bcf_texto_transf(s)) > 0);
    CONFERIR(utf8_valido((const uint8_t *)BCF_TEXTO_FORA_DA_REDE, strlen(BCF_TEXTO_FORA_DA_REDE)));
    CONFERIR(strlen(BCF_TEXTO_ARQUIVOS_DEMAIS) <= BCF_TEXTO_MAX);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        pasta_temporaria = argv[1];
    setvbuf(stdout, NULL, _IONBF, 0);

    teste_bytes();
    teste_aleatorio();
    teste_enderecos();
    teste_senha_k();
    teste_senha_dat();
    teste_senha_criar();
    teste_tentativas();
    teste_mensagens_basicas();
    teste_aperto_certo();
    teste_quadro_adulterado();
    teste_aperto_senha_errada();
    teste_aperto_situacoes();
    teste_aperto_hostil();
    teste_tela_basico();
    teste_tela_ladrilhos();
    teste_tela_limite();
    teste_tela_hostil();
    teste_tela_bomba();
    teste_procura();
    teste_caminho();
    teste_mensagens_area();
    teste_area_arquivos();
    teste_transf_ida_e_volta();
    teste_transf_receptor();
    teste_transf_enviador();
    teste_transf_cancelar_dois_sentidos();
    teste_textos();

    printf("%d verificações, %d falhas\n", total_conferidos, total_falhas);
    return total_falhas ? 1 : 0;
}
