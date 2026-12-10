/*
 * senha.c - chave da senha (Argon2id), senha.dat e tentativas erradas.
 */
#include <stdlib.h>
#include <string.h>

#include "../terceiros/monocypher/monocypher.h"
#include "aleatorio.h"
#include "bytes.h"
#include "senha.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#endif

static const char SENHA_AD[] = "BCF Viewer senha v1";  /* 19 bytes, sem o zero */

int senha_parametros_validos(uint32_t nb_blocks, uint32_t nb_passes)
{
    return nb_blocks >= SENHA_NB_BLOCKS_MIN && nb_blocks <= SENHA_NB_BLOCKS_MAX && nb_passes >= SENHA_NB_PASSES_MIN
        && nb_passes <= SENHA_NB_PASSES_MAX;
}

int senha_derivar_k(uint8_t k[32], const char *senha, size_t n, const uint8_t sal[16], uint32_t nb_blocks,
                    uint32_t nb_passes)
{
    crypto_argon2_config config;
    crypto_argon2_inputs entradas;
    crypto_argon2_extras extras;
    void *trabalho;

    if (!k || !sal || (!senha && n) || n > 0xFFFFFFFFu || !senha_parametros_validos(nb_blocks, nb_passes))
        return BCF_ERRO;
    /* nb_blocks <= 2^20, então nb_blocks * 1024 <= 2^30 cabe em size_t de 32 bits. */
    trabalho = malloc((size_t)nb_blocks * 1024u);
    if (!trabalho)
        return BCF_ERRO_MEMORIA;

    config.algorithm = CRYPTO_ARGON2_ID;
    config.nb_blocks = nb_blocks;
    config.nb_passes = nb_passes;
    config.nb_lanes = 1;
    entradas.pass = (const uint8_t *)senha;
    entradas.pass_size = (uint32_t)n;
    entradas.salt = sal;
    entradas.salt_size = 16;
    extras.key = NULL;
    extras.key_size = 0;
    extras.ad = (const uint8_t *)SENHA_AD;
    extras.ad_size = (uint32_t)(sizeof(SENHA_AD) - 1);

    /* O Monocypher apaga a área de trabalho no fim do crypto_argon2. */
    crypto_argon2(k, 32, trabalho, config, entradas, extras);
    free(trabalho);
    return BCF_OK;
}

int senha_criar(senha_dados *d, const char *senha, size_t n)
{
    int r;
    if (!d)
        return BCF_ERRO;
    memset(d, 0, sizeof(*d));
    d->nb_blocks = SENHA_NB_BLOCKS;
    d->nb_passes = SENHA_NB_PASSES;
    if (aleatorio(d->sal, sizeof(d->sal)) != BCF_OK)
        return BCF_ERRO;
    r = senha_derivar_k(d->k, senha, n, d->sal, d->nb_blocks, d->nb_passes);
    if (r != BCF_OK)
        senha_apagar(d);
    return r;
}

int senha_aceitavel(const char *senha, size_t n)
{
    return senha && utf8_caracteres(senha, n) >= SENHA_MIN_CARACTERES;
}

void senha_dat_montar(uint8_t saida[SENHA_DAT_TAM], const senha_dados *d)
{
    memcpy(saida, "BCFS", 4);
    saida[4] = 1;
    gravar_u32(saida + 5, d->nb_blocks);
    gravar_u32(saida + 9, d->nb_passes);
    memcpy(saida + 13, d->sal, 16);
    memcpy(saida + 29, d->k, 32);
}

int senha_dat_ler(const uint8_t *buf, size_t n, senha_dados *d)
{
    senha_dados t;
    if (!buf || !d || n != SENHA_DAT_TAM || memcmp(buf, "BCFS", 4) != 0 || buf[4] != 1)
        return BCF_ERRO;
    t.nb_blocks = ler_u32(buf + 5);
    t.nb_passes = ler_u32(buf + 9);
    if (!senha_parametros_validos(t.nb_blocks, t.nb_passes))
        return BCF_ERRO;
    memcpy(t.sal, buf + 13, 16);
    memcpy(t.k, buf + 29, 32);
    *d = t;
    crypto_wipe(&t, sizeof(t));
    return BCF_OK;
}

void senha_apagar(senha_dados *d)
{
    if (d)
        crypto_wipe(d, sizeof(*d));
}

#ifdef _WIN32

int senha_ler(const bcf_char *caminho, senha_dados *d)
{
    uint8_t buf[SENHA_DAT_TAM + 1];
    DWORD lidos = 0;
    BOOL ok;
    int r;
    HANDLE h = CreateFileW(caminho, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return BCF_ERRO;
    /* Pede um byte a mais: se vier, o arquivo é longo demais. */
    ok = ReadFile(h, buf, sizeof(buf), &lidos, NULL);
    CloseHandle(h);
    r = ok ? senha_dat_ler(buf, lidos, d) : BCF_ERRO;
    crypto_wipe(buf, sizeof(buf));
    return r;
}

int senha_gravar(const bcf_char *caminho, const senha_dados *d)
{
    uint8_t buf[SENHA_DAT_TAM];
    size_t n = wcslen(caminho);
    wchar_t *tmp;
    HANDLE h;
    DWORD escritos = 0;
    BOOL ok;

    if (!d || !senha_parametros_validos(d->nb_blocks, d->nb_passes))
        return BCF_ERRO;
    tmp = malloc((n + 5) * sizeof(wchar_t));
    if (!tmp)
        return BCF_ERRO;
    memcpy(tmp, caminho, n * sizeof(wchar_t));
    memcpy(tmp + n, L".tmp", 5 * sizeof(wchar_t));

    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        free(tmp);
        return BCF_ERRO;
    }
    senha_dat_montar(buf, d);
    ok = WriteFile(h, buf, sizeof(buf), &escritos, NULL) && escritos == sizeof(buf) && FlushFileBuffers(h);
    crypto_wipe(buf, sizeof(buf));
    CloseHandle(h);
    if (ok)
        ok = MoveFileExW(tmp, caminho, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok)
        DeleteFileW(tmp);
    free(tmp);
    return ok ? BCF_OK : BCF_ERRO;
}

#else

int senha_ler(const bcf_char *caminho, senha_dados *d)
{
    uint8_t buf[SENHA_DAT_TAM + 1];
    size_t lidos;
    int r;
    FILE *f = fopen(caminho, "rb");
    if (!f)
        return BCF_ERRO;
    lidos = fread(buf, 1, sizeof(buf), f);
    r = ferror(f) ? BCF_ERRO : senha_dat_ler(buf, lidos, d);
    fclose(f);
    crypto_wipe(buf, sizeof(buf));
    return r;
}

int senha_gravar(const bcf_char *caminho, const senha_dados *d)
{
    uint8_t buf[SENHA_DAT_TAM];
    size_t n = strlen(caminho);
    char *tmp;
    int fd, ok;

    if (!d || !senha_parametros_validos(d->nb_blocks, d->nb_passes))
        return BCF_ERRO;
    tmp = malloc(n + 5);
    if (!tmp)
        return BCF_ERRO;
    memcpy(tmp, caminho, n);
    memcpy(tmp + n, ".tmp", 5);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        free(tmp);
        return BCF_ERRO;
    }
    senha_dat_montar(buf, d);
    ok = write(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf) && fsync(fd) == 0;
    crypto_wipe(buf, sizeof(buf));
    ok = (close(fd) == 0) && ok;
    if (ok)
        ok = rename(tmp, caminho) == 0;
    if (!ok)
        unlink(tmp);
    free(tmp);
    return ok ? BCF_OK : BCF_ERRO;
}

#endif

void tentativas_iniciar(tentativas *t)
{
    memset(t, 0, sizeof(*t));
}

void tentativas_falhou(tentativas *t, uint64_t agora_ms)
{
    if (t->n < TENTATIVAS_MAX) {
        t->horas[t->n++] = agora_ms;
        return;
    }
    memmove(t->horas, t->horas + 1, (TENTATIVAS_MAX - 1) * sizeof(t->horas[0]));
    t->horas[TENTATIVAS_MAX - 1] = agora_ms;
}

void tentativas_desfazer(tentativas *t, uint64_t hora_ms)
{
    for (unsigned i = t->n; i-- > 0;) {
        if (t->horas[i] == hora_ms) {
            memmove(t->horas + i, t->horas + i + 1, (t->n - 1 - i) * sizeof(t->horas[0]));
            t->n--;
            t->horas[t->n] = 0;
            return;
        }
    }
}

int tentativas_bloqueado(const tentativas *t, uint64_t agora_ms)
{
    uint64_t primeira, ultima;
    if (t->n < TENTATIVAS_MAX)
        return 0;
    primeira = t->horas[0];
    ultima = t->horas[TENTATIVAS_MAX - 1];
    if (ultima < primeira || ultima - primeira > TENTATIVAS_JANELA_MS)
        return 0;
    /* Relógio voltou (não deveria, é monotônico): na dúvida, bloqueia. */
    if (agora_ms < ultima)
        return 1;
    return agora_ms - ultima < TENTATIVAS_JANELA_MS;
}
