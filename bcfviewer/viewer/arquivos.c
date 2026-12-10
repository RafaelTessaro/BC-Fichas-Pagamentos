/*
 * arquivos.c - arquivos do PC para as transferências (seção 6 do PROTOCOLO.md):
 *   - lista dos arquivos copiados ou soltos (pastas abertas por dentro, limites, caminhos conferidos);
 *   - pastas temporárias %TEMP%\BCFViewer\<sessão>-<id>\ e a limpeza delas;
 *   - transf_disco (gravar o que chega da máquina) e transf_fonte (ler o que vai para a máquina);
 *   - CF_HDROP com os itens de primeiro nível de uma pasta.
 */
#include "viewer.h"

#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../comum/caminho.h"

#ifndef IO_REPARSE_TAG_MOUNT_POINT
#define IO_REPARSE_TAG_MOUNT_POINT 0xA0000003L
#endif
#ifndef IO_REPARSE_TAG_SYMLINK
#define IO_REPARSE_TAG_SYMLINK 0xA000000CL
#endif

#define FOLGA_DISCO       (100ull * 1024u * 1024u)   /* 100 MB além do total */
#define PEDACO_LEITURA    65536u                      /* bytes por TRANSF_DADOS (ver fonte_ler) */

/* ======================== Caminhos ======================== */

static wchar_t *juntar(const wchar_t *a, const wchar_t *sep, const wchar_t *b)
{
    size_t na = wcslen(a), ns = wcslen(sep), nb = wcslen(b);
    wchar_t *r = malloc((na + ns + nb + 1) * sizeof(wchar_t));
    if (!r)
        return NULL;
    memcpy(r, a, na * sizeof(wchar_t));
    memcpy(r + na, sep, ns * sizeof(wchar_t));
    memcpy(r + na + ns, b, (nb + 1) * sizeof(wchar_t));
    return r;
}

wchar_t *caminho_longo(const wchar_t *c)
{
    if (!c)
        return NULL;
    if (wcsncmp(c, L"\\\\?\\", 4) == 0)
        return juntar(c, L"", L"");
    if (c[0] == L'\\' && c[1] == L'\\')
        return juntar(L"\\\\?\\UNC", L"", c + 1);   /* \\servidor\pasta -> \\?\UNC\servidor\pasta */
    return juntar(L"\\\\?\\", L"", c);
}

static int igual_sem_caixa(const wchar_t *a, const wchar_t *b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

static void u64_texto(wchar_t *s, uint64_t v)
{
    wchar_t tmp[24];
    int n = 0;
    do {
        tmp[n++] = (wchar_t)(L'0' + (int)(v % 10));
        v /= 10;
    } while (v);
    while (n)
        *s++ = tmp[--n];
    *s = 0;
}

/* ======================== Lista de arquivos ======================== */

typedef struct montador {
    transf_item *itens;
    wchar_t **completos;
    uint32_t n, cap;
    uint64_t total;
    int demais;
    int sem_memoria;
    uint32_t pulados;
} montador;

/* Acrescenta um item (copia rel8 e completo). */
static void montador_por(montador *m, const char *rel8, uint64_t tamanho, int pasta, const wchar_t *completo)
{
    char *r;
    wchar_t *c;
    if (m->demais || m->sem_memoria)
        return;
    if (m->n >= TRANSF_ITENS_MAX || tamanho > TRANSF_TOTAL_MAX - m->total) {
        m->demais = 1;
        return;
    }
    if (m->n == m->cap) {
        uint32_t cap = m->cap ? m->cap * 2 : 64;
        transf_item *ni = realloc(m->itens, cap * sizeof(*ni));
        wchar_t **nc;
        if (!ni) {
            m->sem_memoria = 1;
            return;
        }
        m->itens = ni;
        nc = realloc(m->completos, cap * sizeof(*nc));
        if (!nc) {
            m->sem_memoria = 1;
            return;
        }
        m->completos = nc;
        m->cap = cap;
    }
    r = malloc(strlen(rel8) + 1);
    c = juntar(completo, L"", L"");
    if (!r || !c) {
        free(r);
        free(c);
        m->sem_memoria = 1;
        return;
    }
    strcpy(r, rel8);
    m->itens[m->n].caminho = r;
    m->itens[m->n].tamanho = pasta ? 0 : tamanho;
    m->itens[m->n].flags = pasta ? ITEM_PASTA : 0;
    m->completos[m->n] = c;
    m->n++;
    m->total += pasta ? 0 : tamanho;
}

/* Abre a pasta (caminho completo com \\?\) por dentro; rel8 é o caminho relativo dela. */
static void andar(montador *m, const wchar_t *pasta, const char *rel8)
{
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t *busca = juntar(pasta, L"\\", L"*");
    size_t nrel = strlen(rel8);
    if (!busca) {
        m->sem_memoria = 1;
        return;
    }
    h = FindFirstFileExW(busca, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    free(busca);
    if (h == INVALID_HANDLE_VALUE)
        return;   /* pasta vazia ou sem permissão: vai vazia */
    do {
        char nome8[CAMINHO_PARTE_MAX * 3 + 4];
        char *rel;
        wchar_t *completo;
        size_t n8;
        int pasta_filha;
        if (m->demais || m->sem_memoria)
            break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        pasta_filha = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (pasta_filha && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            && (fd.dwReserved0 == (DWORD)IO_REPARSE_TAG_MOUNT_POINT
                || fd.dwReserved0 == (DWORD)IO_REPARSE_TAG_SYMLINK)) {
            m->pulados++;   /* junção ou link de pasta: poderia dar volta infinita */
            continue;
        }
        n8 = (size_t)WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, nome8, (int)sizeof(nome8), NULL, NULL);
        if (n8 <= 1) {
            m->pulados++;
            continue;
        }
        n8--;   /* sem o zero */
        rel = malloc(nrel + 1 + n8 + 1);
        if (!rel) {
            m->sem_memoria = 1;
            break;
        }
        memcpy(rel, rel8, nrel);
        rel[nrel] = '/';
        memcpy(rel + nrel + 1, nome8, n8 + 1);
        if (!caminho_relativo_valido(rel, nrel + 1 + n8)) {
            m->pulados++;
            free(rel);
            continue;
        }
        completo = juntar(pasta, L"\\", fd.cFileName);
        if (!completo) {
            free(rel);
            m->sem_memoria = 1;
            break;
        }
        montador_por(m, rel, ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow, pasta_filha, completo);
        if (pasta_filha)
            andar(m, completo, rel);
        free(completo);
        free(rel);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void montador_liberar(montador *m)
{
    for (uint32_t i = 0; i < m->n; i++) {
        free((char *)m->itens[i].caminho);
        free(m->completos[i]);
    }
    free(m->itens);
    free(m->completos);
    memset(m, 0, sizeof(*m));
}

/* Último pedaço do caminho ("C:\a\b.txt" -> "b.txt"), sem barra no fim. Escreve em 'nome'. */
static int nome_final(const wchar_t *caminho, wchar_t *nome, size_t cap)
{
    size_t n = wcslen(caminho), ini;
    while (n > 0 && (caminho[n - 1] == L'\\' || caminho[n - 1] == L'/'))
        n--;
    ini = n;
    while (ini > 0 && caminho[ini - 1] != L'\\' && caminho[ini - 1] != L'/')
        ini--;
    if (n == ini || n - ini >= cap || (n - ini == 2 && caminho[ini + 1] == L':'))
        return -1;
    memcpy(nome, caminho + ini, (n - ini) * sizeof(wchar_t));
    nome[n - ini] = 0;
    return 0;
}

lista_pc *lista_montar(wchar_t *const *caminhos, uint32_t n, int *demais, uint32_t *pulados)
{
    montador m;
    wchar_t **topo = NULL;   /* nomes de primeiro nível já usados (para "nome (2)") */
    uint32_t n_topo = 0, arquivos = 0, pastas = 0;
    lista_pc *l = NULL;

    memset(&m, 0, sizeof(m));
    if (demais)
        *demais = 0;
    if (pulados)
        *pulados = 0;
    if (n > 0)
        topo = calloc(n, sizeof(*topo));
    if (n > 0 && !topo)
        return NULL;

    for (uint32_t i = 0; i < n && !m.demais && !m.sem_memoria; i++) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        wchar_t nome[CAMINHO_PARTE_MAX + 2], nome_usado[CAMINHO_PARTE_MAX + 2];
        char nome8[CAMINHO_PARTE_MAX + 1];
        wchar_t *longo;
        int pasta, repetido;
        unsigned numero = 2;

        longo = caminho_longo(caminhos[i]);
        if (!longo) {
            m.sem_memoria = 1;
            break;
        }
        if (nome_final(caminhos[i], nome, CAMINHO_PARTE_MAX + 1) != 0
            || !GetFileAttributesExW(longo, GetFileExInfoStandard, &a)) {
            m.pulados++;
            free(longo);
            continue;
        }
        pasta = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        utf16_copiar(nome8, sizeof(nome8), nome);
        /* Nome que não cabe em 255 bytes UTF-8 (cortado) ou inválido: fica de fora. */
        {
            wchar_t volta[CAMINHO_PARTE_MAX + 2];
            utf8_copiar(volta, CAMINHO_PARTE_MAX + 2, nome8);
            if (wcscmp(volta, nome) != 0 || !caminho_relativo_valido(nome8, strlen(nome8))) {
                m.pulados++;
                free(longo);
                continue;
            }
        }
        wcscpy(nome_usado, nome);
        do {
            repetido = 0;
            for (uint32_t j = 0; j < n_topo; j++)
                if (igual_sem_caixa(topo[j], nome_usado))
                    repetido = 1;
            if (repetido) {
                char alt[CAMINHO_PARTE_MAX + 1];
                char base8[CAMINHO_PARTE_MAX + 1];
                utf16_copiar(base8, sizeof(base8), nome);
                if (caminho_nome_alternativo(base8, pasta, numero++, alt, sizeof(alt)) != BCF_OK || numero > 1000) {
                    nome8[0] = 0;
                    break;
                }
                strcpy(nome8, alt);
                utf8_copiar(nome_usado, CAMINHO_PARTE_MAX + 2, nome8);
            }
        } while (repetido);
        if (!nome8[0] || !caminho_relativo_valido(nome8, strlen(nome8))) {
            m.pulados++;
            free(longo);
            continue;
        }
        topo[n_topo] = juntar(nome_usado, L"", L"");
        if (!topo[n_topo]) {
            free(longo);
            m.sem_memoria = 1;
            break;
        }
        n_topo++;
        montador_por(&m, nome8, ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow, pasta, longo);
        if (pasta) {
            pastas++;
            andar(&m, longo, nome8);
        } else {
            arquivos++;
        }
        free(longo);
    }

    for (uint32_t j = 0; j < n_topo; j++)
        free(topo[j]);
    free(topo);
    if (pulados)
        *pulados = m.pulados;
    if (m.demais || m.sem_memoria || m.n == 0) {
        if (demais)
            *demais = m.demais;
        montador_liberar(&m);
        return NULL;
    }
    l = calloc(1, sizeof(*l));
    if (!l) {
        montador_liberar(&m);
        return NULL;
    }
    l->refs = 1;
    l->n = m.n;
    l->total = m.total;
    l->itens = m.itens;
    l->completos = m.completos;
    l->topo_arquivos = arquivos;
    l->topo_pastas = pastas;
    return l;
}

lista_pc *lista_pegar(lista_pc *l)
{
    if (l)
        InterlockedIncrement(&l->refs);
    return l;
}

void lista_soltar(lista_pc *l)
{
    if (!l || InterlockedDecrement(&l->refs) != 0)
        return;
    for (uint32_t i = 0; i < l->n; i++) {
        free((char *)l->itens[i].caminho);
        free(l->completos[i]);
    }
    free(l->itens);
    free(l->completos);
    free(l);
}

void lista_resumo(wchar_t *s, size_t cap, uint32_t arquivos, uint32_t pastas)
{
    if (pastas == 0)
        formatar(s, cap, arquivos == 1 ? L"1 arquivo copiado" : L"%u arquivos copiados", arquivos);
    else if (arquivos == 0)
        formatar(s, cap, pastas == 1 ? L"1 pasta copiada" : L"%u pastas copiadas", pastas);
    else
        formatar(s, cap, L"%u itens copiados", arquivos + pastas);
}

/* ======================== Pastas temporárias ======================== */

uint64_t sessao_numero_novo(void)
{
    static LONG contador = 0;
    LONG c = InterlockedIncrement(&contador);
    return (uint64_t)GetCurrentProcessId() * 10000u + (uint64_t)(c % 10000);
}

int pasta_base(wchar_t *s, size_t cap)
{
    wchar_t tmp[MAX_PATH + 2];
    DWORD n = GetTempPathW(MAX_PATH + 1, tmp), m;
    if (n == 0 || n > MAX_PATH)
        return -1;
    m = GetFullPathNameW(tmp, (DWORD)cap, s, NULL);
    if (m == 0 || m >= cap || m + 12 >= cap)
        return -1;
    if (s[m - 1] != L'\\')
        s[m++] = L'\\';
    wcscpy(s + m, L"BCFViewer");
    return 0;
}

int pasta_transf(wchar_t *s, size_t cap, uint64_t sessao, uint32_t id)
{
    wchar_t num[24], idt[24];
    size_t n;
    if (pasta_base(s, cap) != 0)
        return -1;
    u64_texto(num, sessao);
    u64_texto(idt, id);
    n = wcslen(s);
    if (n + 1 + wcslen(num) + 1 + wcslen(idt) + 1 > cap)
        return -1;
    s[n] = L'\\';
    wcscpy(s + n + 1, num);
    wcscat(s, L"-");
    wcscat(s, idt);
    return 0;
}

/* Apaga a árvore (caminho já com \\?\). */
static void apagar_arvore(const wchar_t *longo, int profundidade)
{
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t *busca;
    if (profundidade > 64)
        return;
    busca = juntar(longo, L"\\", L"*");
    if (!busca)
        return;
    h = FindFirstFileExW(busca, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    free(busca);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t *filho;
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            filho = juntar(longo, L"\\", fd.cFileName);
            if (!filho)
                continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                    RemoveDirectoryW(filho);   /* só o link, nunca o que ele aponta */
                else
                    apagar_arvore(filho, profundidade + 1);
            } else {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(filho, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(filho);
            }
            free(filho);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(longo);
}

void apagar_pasta(const wchar_t *pasta)
{
    wchar_t *longo;
    if (!pasta || !pasta[0])
        return;
    longo = caminho_longo(pasta);
    if (!longo)
        return;
    apagar_arvore(longo, 0);
    free(longo);
}

/* Lê "<número>-<número>" (nome das pastas temporárias). 0 ou -1. */
static int nome_de_transf(const wchar_t *nome, uint64_t *sessao)
{
    uint64_t v = 0;
    const wchar_t *p = nome;
    int digitos = 0;
    while (*p >= L'0' && *p <= L'9' && digitos < 19) {
        v = v * 10 + (uint64_t)(*p - L'0');
        p++;
        digitos++;
    }
    if (!digitos || *p != L'-')
        return -1;
    p++;
    if (!(*p >= L'0' && *p <= L'9'))
        return -1;
    while (*p >= L'0' && *p <= L'9')
        p++;
    if (*p)
        return -1;
    *sessao = v;
    return 0;
}

void pastas_limpar(int modo, uint64_t sessao, const wchar_t *exceto)
{
    wchar_t base[MAX_PATH + 32];
    wchar_t *busca, **apagar = NULL;
    size_t n = 0, cap = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h;
    ULARGE_INTEGER agora;
    FILETIME ft;
    uint64_t pid = GetCurrentProcessId();

    if (pasta_base(base, MAX_PATH + 32) != 0)
        return;
    busca = juntar(base, L"\\", L"*");
    if (!busca)
        return;
    GetSystemTimeAsFileTime(&ft);
    agora.LowPart = ft.dwLowDateTime;
    agora.HighPart = ft.dwHighDateTime;
    h = FindFirstFileExW(busca, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    free(busca);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        uint64_t num;
        int sim = 0;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || nome_de_transf(fd.cFileName, &num) != 0)
            continue;
        if (modo == LIMPAR_ANTIGAS) {
            ULARGE_INTEGER t;
            t.LowPart = fd.ftLastWriteTime.dwLowDateTime;
            t.HighPart = fd.ftLastWriteTime.dwHighDateTime;
            sim = agora.QuadPart > t.QuadPart && agora.QuadPart - t.QuadPart > 24ull * 3600u * 10000000u;
        } else if (modo == LIMPAR_SESSAO) {
            sim = num == sessao;
        } else {
            sim = num / 10000u == pid;
        }
        if (!sim)
            continue;
        if (n == cap) {
            size_t nc = cap ? cap * 2 : 16;
            wchar_t **novo = realloc(apagar, nc * sizeof(*novo));
            if (!novo)
                break;
            apagar = novo;
            cap = nc;
        }
        apagar[n] = juntar(base, L"\\", fd.cFileName);
        if (apagar[n])
            n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (size_t i = 0; i < n; i++) {
        if (!exceto || !igual_sem_caixa(apagar[i], exceto))
            apagar_pasta(apagar[i]);
        free(apagar[i]);
    }
    free(apagar);
}

/* ======================== CF_HDROP ======================== */

HGLOBAL hdrop_da_pasta(const wchar_t *pasta)
{
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t *longo = caminho_longo(pasta), *busca, *buf = NULL;
    size_t usado = 0, cap = 0, np = wcslen(pasta);
    HGLOBAL g = NULL;
    if (!longo)
        return NULL;
    busca = juntar(longo, L"\\", L"*");
    free(longo);
    if (!busca)
        return NULL;
    h = FindFirstFileExW(busca, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    free(busca);
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    do {
        size_t nn, preciso;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        nn = wcslen(fd.cFileName);
        preciso = usado + np + 1 + nn + 1 + 1;
        if (preciso > cap) {
            size_t nc = cap ? cap * 2 : 1024;
            wchar_t *novo;
            while (nc < preciso)
                nc *= 2;
            novo = realloc(buf, nc * sizeof(wchar_t));
            if (!novo) {
                usado = 0;
                break;
            }
            buf = novo;
            cap = nc;
        }
        memcpy(buf + usado, pasta, np * sizeof(wchar_t));
        buf[usado + np] = L'\\';
        memcpy(buf + usado + np + 1, fd.cFileName, (nn + 1) * sizeof(wchar_t));
        usado += np + 1 + nn + 1;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (usado > 0) {
        size_t bytes = (usado + 1) * sizeof(wchar_t);
        g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + bytes);
        if (g) {
            DROPFILES *df = GlobalLock(g);
            if (df) {
                df->pFiles = sizeof(DROPFILES);
                df->fWide = TRUE;
                buf[usado] = 0;   /* lista termina com dois zeros */
                memcpy((BYTE *)df + sizeof(DROPFILES), buf, bytes);
                GlobalUnlock(g);
            } else {
                GlobalFree(g);
                g = NULL;
            }
        }
    }
    free(buf);
    return g;
}

/* ======================== Disco de quem recebe ======================== */

/* \\?\<pasta>\<caminho com '\'> (malloc). */
static wchar_t *caminho_no_disco(disco_ctx *d, const char *caminho8)
{
    wchar_t *rel = utf8_para_utf16(caminho8, strlen(caminho8)), *junto, *longo;
    if (!rel)
        return NULL;
    for (wchar_t *p = rel; *p; p++)
        if (*p == L'/')
            *p = L'\\';
    junto = juntar(d->pasta, L"\\", rel);
    free(rel);
    if (!junto)
        return NULL;
    longo = caminho_longo(junto);
    free(junto);
    return longo;
}

static int erro_disco(DWORD e)
{
    return (e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL) ? TRANSF_SEM_ESPACO : TRANSF_ERRO_GRAVAR;
}

static int disco_comecar(void *ctx, uint32_t id, uint64_t total)
{
    disco_ctx *d = ctx;
    wchar_t base[MAX_PATH + 32], *longo;
    ULARGE_INTEGER livre;
    BOOL criou;
    if (pasta_base(base, MAX_PATH + 32) != 0
        || pasta_transf(d->pasta, sizeof(d->pasta) / sizeof(d->pasta[0]), d->sessao, id) != 0) {
        d->pasta[0] = 0;
        return TRANSF_ERRO_GRAVAR;
    }
    longo = caminho_longo(base);
    if (longo) {
        CreateDirectoryW(longo, NULL);   /* pode já existir */
        free(longo);
    }
    longo = caminho_longo(d->pasta);
    if (!longo) {
        d->pasta[0] = 0;
        return TRANSF_ERRO_GRAVAR;
    }
    if (GetFileAttributesW(longo) != INVALID_FILE_ATTRIBUTES)
        apagar_pasta(d->pasta);   /* sobra de uma execução antiga com o mesmo número */
    criou = CreateDirectoryW(longo, NULL);
    if (!criou) {
        free(longo);
        d->pasta[0] = 0;
        return TRANSF_ERRO_GRAVAR;
    }
    if (GetDiskFreeSpaceExW(longo, &livre, NULL, NULL) && livre.QuadPart < total + FOLGA_DISCO) {
        RemoveDirectoryW(longo);
        free(longo);
        d->pasta[0] = 0;
        return TRANSF_SEM_ESPACO;
    }
    free(longo);
    return 0;
}

static int disco_criar_pasta(void *ctx, const char *caminho)
{
    wchar_t *c = caminho_no_disco(ctx, caminho);
    int r;
    if (!c)
        return TRANSF_ERRO_GRAVAR;
    r = CreateDirectoryW(c, NULL) ? 0 : erro_disco(GetLastError());
    free(c);
    return r;
}

static int disco_abrir(void *ctx, const char *caminho, uint64_t tamanho)
{
    disco_ctx *d = ctx;
    wchar_t *c = caminho_no_disco(d, caminho);
    (void)tamanho;
    if (!c)
        return TRANSF_ERRO_GRAVAR;
    d->h = CreateFileW(c, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    free(c);
    return d->h == INVALID_HANDLE_VALUE ? erro_disco(GetLastError()) : 0;
}

static int disco_escrever(void *ctx, const uint8_t *dados, size_t n)
{
    disco_ctx *d = ctx;
    while (n > 0) {
        DWORD parte = n > 0x40000000u ? 0x40000000u : (DWORD)n, escritos = 0;
        if (!WriteFile(d->h, dados, parte, &escritos, NULL) || escritos == 0)
            return erro_disco(GetLastError());
        dados += escritos;
        n -= escritos;
    }
    return 0;
}

static int disco_fechar(void *ctx)
{
    disco_ctx *d = ctx;
    BOOL ok = TRUE;
    if (d->h != INVALID_HANDLE_VALUE)
        ok = CloseHandle(d->h);
    d->h = INVALID_HANDLE_VALUE;
    return ok ? 0 : TRANSF_ERRO_GRAVAR;
}

static void disco_desistir(void *ctx)
{
    disco_ctx *d = ctx;
    if (d->h != INVALID_HANDLE_VALUE)
        CloseHandle(d->h);
    d->h = INVALID_HANDLE_VALUE;
    apagar_pasta(d->pasta);
    d->pasta[0] = 0;
}

void disco_preparar(transf_disco *t, disco_ctx *ctx, uint64_t sessao)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->sessao = sessao;
    ctx->h = INVALID_HANDLE_VALUE;
    t->ctx = ctx;
    t->comecar = disco_comecar;
    t->criar_pasta = disco_criar_pasta;
    t->abrir = disco_abrir;
    t->escrever = disco_escrever;
    t->fechar = disco_fechar;
    t->desistir = disco_desistir;
}

/* ======================== Leitura de quem manda ======================== */

static int fonte_abrir(void *ctx, uint32_t indice)
{
    fonte_ctx *f = ctx;
    if (!f->lista || indice >= f->lista->n)
        return -1;
    f->h = CreateFileW(f->lista->completos[indice], GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    return f->h == INVALID_HANDLE_VALUE ? -1 : 0;
}

/*
 * Lê no máximo 64 KiB por vez (o protocolo deixa até 256 KiB): pedaços menores intercalam melhor com as mensagens
 * de tela, mouse e teclado e deixam a linha de envio menos tempo presa num envio só.
 */
static int fonte_ler(void *ctx, uint8_t *dados, size_t max, size_t *lidos)
{
    fonte_ctx *f = ctx;
    DWORD pedir = max > PEDACO_LEITURA ? PEDACO_LEITURA : (DWORD)max, r = 0;
    if (f->h == INVALID_HANDLE_VALUE || !ReadFile(f->h, dados, pedir, &r, NULL))
        return -1;
    *lidos = r;
    return 0;
}

static void fonte_fechar(void *ctx)
{
    fonte_ctx *f = ctx;
    if (f->h != INVALID_HANDLE_VALUE)
        CloseHandle(f->h);
    f->h = INVALID_HANDLE_VALUE;
}

void fonte_preparar(transf_fonte *t, fonte_ctx *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->h = INVALID_HANDLE_VALUE;
    t->ctx = ctx;
    t->abrir = fonte_abrir;
    t->ler = fonte_ler;
    t->fechar = fonte_fechar;
}
