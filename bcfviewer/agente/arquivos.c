/*
 * arquivos.c - disco do agente (seção 6 do PROTOCOLO.md):
 *   - pastas temporárias %TEMP%\BCFViewer\<sessão>-<id>\ (gravação do que chega, limpeza);
 *   - lista dos arquivos copiados pela pessoa (pastas abertas por dentro) e leitura deles para mandar;
 *   - mover os itens soltos para a pasta de destino, com "nome (2).ext" quando o nome já existe.
 * Todos os caminhos de trabalho usam o prefixo \\?\ (sem o limite de 260 caracteres); os caminhos que chegam pela
 * rede já passaram por caminho_relativo_valido (transf.c / mensagens.c).
 */
#include "agente.h"

#include <stdlib.h>
#include <string.h>

#include "../comum/caminho.h"

#define FOLGA_DISCO  (100ull * 1024u * 1024u)  /* 100 MB além do total */
#define VINTE_E_QUATRO_HORAS_FT (24ull * 3600u * 10000000u)  /* em unidades de 100 ns (FILETIME) */

static wchar_t g_base[1100];         /* \\?\...\Temp\BCFViewer */
static wchar_t g_base_normal[1100];  /* ...\Temp\BCFViewer */

static int eh_ponto(const wchar_t *n)
{
    return n[0] == L'.' && (n[1] == 0 || (n[1] == L'.' && n[2] == 0));
}

/* Escreve o número em decimal e devolve o fim (com zero). */
static wchar_t *escrever_numero(wchar_t *p, unsigned long v)
{
    wchar_t t[12];
    int n = 0;
    do {
        t[n++] = (wchar_t)(L'0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        *p++ = t[--n];
    *p = 0;
    return p;
}

int caminho_prefixado(const wchar_t *normal, wchar_t *saida, size_t cap)
{
    DWORD n;
    wchar_t *cheio;
    size_t k;
    int r = -1;
    if (!normal || !normal[0] || cap < 8)
        return -1;
    if (wcsncmp(normal, L"\\\\?\\", 4) == 0) {
        if (wcslen(normal) >= cap)
            return -1;
        wcscpy(saida, normal);
        return 0;
    }
    n = GetFullPathNameW(normal, 0, NULL, NULL);
    if (n == 0 || n > CAMINHO_LONGO)
        return -1;
    cheio = malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!cheio)
        return -1;
    if (GetFullPathNameW(normal, n + 1, cheio, NULL) == 0)
        goto fim;
    k = wcslen(cheio);
    if (cheio[0] == L'\\' && cheio[1] == L'\\') {
        /* \\servidor\pasta -> \\?\UNC\servidor\pasta */
        if (k + 7 >= cap)
            goto fim;
        wcscpy(saida, L"\\\\?\\UNC\\");
        wcscat(saida, cheio + 2);
    } else {
        if (k + 4 >= cap)
            goto fim;
        wcscpy(saida, L"\\\\?\\");
        wcscat(saida, cheio);
    }
    r = 0;
fim:
    free(cheio);
    return r;
}

void caminho_normal(const wchar_t *prefixado, wchar_t *saida, size_t cap)
{
    const wchar_t *resto = prefixado;
    const wchar_t *inicio = L"";
    if (cap == 0)
        return;
    if (wcsncmp(prefixado, L"\\\\?\\UNC\\", 8) == 0) {
        inicio = L"\\\\";
        resto = prefixado + 8;
    } else if (wcsncmp(prefixado, L"\\\\?\\", 4) == 0) {
        resto = prefixado + 4;
    }
    if (wcslen(inicio) + wcslen(resto) >= cap) {
        saida[0] = 0;
        return;
    }
    wcscpy(saida, inicio);
    wcscat(saida, resto);
}

void arquivos_iniciar(void)
{
    wchar_t temp[MAX_PATH + 16], longo[MAX_PATH + 16];
    DWORD n = GetTempPathW(MAX_PATH + 1, temp), m;
    g_base[0] = 0;
    g_base_normal[0] = 0;
    if (n == 0 || n > MAX_PATH)
        return;
    /* Nomes curtos (RUNNER~1) viram os nomes de verdade, que aparecem nos caminhos do CF_HDROP. */
    m = GetLongPathNameW(temp, longo, MAX_PATH + 1);
    if (m > 0 && m <= MAX_PATH) {
        wcscpy(temp, longo);
        n = m;
    }
    if (temp[n - 1] != L'\\')
        temp[n++] = L'\\';
    wcscpy(temp + n, L"BCFViewer");
    if (caminho_prefixado(temp, g_base, sizeof(g_base) / sizeof(g_base[0])) != 0) {
        g_base[0] = 0;
        return;
    }
    caminho_normal(g_base, g_base_normal, sizeof(g_base_normal) / sizeof(g_base_normal[0]));
}

/* ======================== Lista de nomes de uma pasta ======================== */

typedef struct nomes {
    size_t n, cap;
    wchar_t **v;
    DWORD *atributos;
} nomes;

static void nomes_liberar(nomes *ns)
{
    for (size_t i = 0; i < ns->n; i++)
        free(ns->v[i]);
    free(ns->v);
    free(ns->atributos);
    memset(ns, 0, sizeof(*ns));
}

/* Lê os nomes da pasta buf (com \\?\, nb caracteres; buf tem CAMINHO_LONGO). 0 = certo. */
static int nomes_ler(wchar_t *buf, size_t nb, nomes *ns)
{
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int r = 0;
    memset(ns, 0, sizeof(*ns));
    if (nb + 3 >= CAMINHO_LONGO)
        return -1;
    wcscpy(buf + nb, L"\\*");
    h = FindFirstFileExW(buf, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    buf[nb] = 0;
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    do {
        if (eh_ponto(fd.cFileName))
            continue;
        if (ns->n == ns->cap) {
            size_t cap = ns->cap ? ns->cap * 2 : 16;
            wchar_t **v = realloc(ns->v, cap * sizeof(*v));
            DWORD *a;
            if (!v) {
                r = -1;
                break;
            }
            ns->v = v;
            a = realloc(ns->atributos, cap * sizeof(*a));
            if (!a) {
                r = -1;
                break;
            }
            ns->atributos = a;
            ns->cap = cap;
        }
        ns->v[ns->n] = _wcsdup(fd.cFileName);
        if (!ns->v[ns->n]) {
            r = -1;
            break;
        }
        ns->atributos[ns->n++] = fd.dwFileAttributes;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (r != 0)
        nomes_liberar(ns);
    return r;
}

/* Põe "\nome" no fim de buf (nb caracteres). Devolve o tamanho novo ou 0 se não couber. */
static size_t juntar(wchar_t *buf, size_t nb, const wchar_t *nome)
{
    size_t k = wcslen(nome);
    if (nb + 1 + k >= CAMINHO_LONGO)
        return 0;
    buf[nb] = L'\\';
    memcpy(buf + nb + 1, nome, (k + 1) * sizeof(wchar_t));
    return nb + 1 + k;
}

/* ======================== Apagar ======================== */

static void apagar_rec(wchar_t *buf, size_t nb, DWORD atributos, int profundidade)
{
    if (atributos & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesW(buf, atributos & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    if (!(atributos & FILE_ATTRIBUTE_DIRECTORY)) {
        DeleteFileW(buf);
        return;
    }
    /* Ponto de junção ou atalho de pasta: apaga só o próprio, nunca o que fica do outro lado. */
    if (!(atributos & FILE_ATTRIBUTE_REPARSE_POINT) && profundidade < 64) {
        nomes ns;
        if (nomes_ler(buf, nb, &ns) == 0) {
            for (size_t i = 0; i < ns.n; i++) {
                size_t k = juntar(buf, nb, ns.v[i]);
                if (k) {
                    apagar_rec(buf, k, ns.atributos[i], profundidade + 1);
                    buf[nb] = 0;
                }
            }
            nomes_liberar(&ns);
        }
    }
    RemoveDirectoryW(buf);
}

void apagar_arvore(const wchar_t *caminho)
{
    wchar_t *buf;
    DWORD a;
    if (!caminho || !caminho[0])
        return;
    buf = malloc(CAMINHO_LONGO * sizeof(wchar_t));
    if (!buf)
        return;
    if (caminho_prefixado(caminho, buf, CAMINHO_LONGO) == 0) {
        a = GetFileAttributesW(buf);
        if (a != INVALID_FILE_ATTRIBUTES)
            apagar_rec(buf, wcslen(buf), a, 0);
    }
    free(buf);
}

void limpar_temporarias_velhas(void)
{
    WIN32_FIND_DATAW fd;
    HANDLE h;
    FILETIME agora;
    ULARGE_INTEGER limite, quando;
    wchar_t *buf;
    size_t nb;
    unsigned apagadas = 0;
    if (!g_base[0])
        return;
    buf = malloc(CAMINHO_LONGO * sizeof(wchar_t));
    if (!buf)
        return;
    GetSystemTimeAsFileTime(&agora);
    limite.LowPart = agora.dwLowDateTime;
    limite.HighPart = agora.dwHighDateTime;
    limite.QuadPart -= VINTE_E_QUATRO_HORAS_FT;
    wcscpy(buf, g_base);
    nb = wcslen(buf);
    wcscpy(buf + nb, L"\\*");
    h = FindFirstFileExW(buf, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    buf[nb] = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            size_t k;
            if (eh_ponto(fd.cFileName) || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            quando.LowPart = fd.ftLastWriteTime.dwLowDateTime;
            quando.HighPart = fd.ftLastWriteTime.dwHighDateTime;
            if (quando.QuadPart >= limite.QuadPart)
                continue;
            k = juntar(buf, nb, fd.cFileName);
            if (k) {
                apagar_rec(buf, k, fd.dwFileAttributes, 0);
                buf[nb] = 0;
                apagadas++;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (apagadas)
        registro("Pastas temporárias com mais de 24 horas apagadas: %u", apagadas);
    free(buf);
}

void limpar_temporarias_da_sessao(uint32_t sessao, wchar_t *const *manter, int n_manter)
{
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t *buf, *normal;
    size_t nb;
    if (!g_base[0])
        return;
    buf = malloc(CAMINHO_LONGO * sizeof(wchar_t));
    normal = malloc(CAMINHO_LONGO * sizeof(wchar_t));
    if (!buf || !normal)
        goto fim;
    wcscpy(buf, g_base);
    nb = wcslen(buf);
    /* \\?\...\BCFViewer\<sessao>-* */
    buf[nb] = L'\\';
    wcscpy(escrever_numero(buf + nb + 1, sessao), L"-*");
    h = FindFirstFileExW(buf, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    buf[nb] = 0;
    if (h == INVALID_HANDLE_VALUE)
        goto fim;
    do {
        size_t k;
        int fica = 0;
        if (eh_ponto(fd.cFileName) || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        k = juntar(buf, nb, fd.cFileName);
        if (!k)
            continue;
        caminho_normal(buf, normal, CAMINHO_LONGO);
        for (int i = 0; i < n_manter && !fica; i++)
            fica = manter[i] && CompareStringOrdinal(manter[i], -1, normal, -1, TRUE) == CSTR_EQUAL;
        if (!fica)
            apagar_rec(buf, k, fd.dwFileAttributes, 0);
        buf[nb] = 0;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
fim:
    free(buf);
    free(normal);
}

/* ======================== Lista dos arquivos copiados ======================== */

void lista_liberar(lista_arquivos *l)
{
    if (!l)
        return;
    for (uint32_t i = 0; i < l->n; i++) {
        free((char *)l->itens[i].caminho);
        free(l->completos[i]);
    }
    free(l->itens);
    free(l->completos);
    free(l);
}

static int lista_por(lista_arquivos *l, const char *rel, uint8_t flags, uint64_t tamanho, const wchar_t *completo)
{
    char *c;
    wchar_t *w = NULL;
    if (l->n == l->cap) {
        uint32_t cap = l->cap ? l->cap * 2 : 64;
        transf_item *it = realloc(l->itens, cap * sizeof(*it));
        wchar_t **cs;
        if (!it)
            return BCF_ERRO_MEMORIA;
        l->itens = it;
        cs = realloc(l->completos, cap * sizeof(*cs));
        if (!cs)
            return BCF_ERRO_MEMORIA;
        l->completos = cs;
        l->cap = cap;
    }
    c = _strdup(rel);
    if (completo)
        w = _wcsdup(completo);
    if (!c || (completo && !w)) {
        free(c);
        free(w);
        return BCF_ERRO_MEMORIA;
    }
    l->itens[l->n].tamanho = tamanho;
    l->itens[l->n].flags = flags;
    l->itens[l->n].caminho = c;
    l->completos[l->n] = w;
    l->n++;
    l->total += tamanho;
    if (l->n > TRANSF_ITENS_MAX || l->total > TRANSF_TOTAL_MAX)
        return BCF_ERRO_LIMITE;
    return BCF_OK;
}

typedef struct percurso {
    lista_arquivos *l;
    wchar_t *buf;                   /* caminho completo com \\?\ (CAMINHO_LONGO) */
    char rel[CAMINHO_MAX + 1];      /* caminho relativo UTF-8 com '/' */
    unsigned recusados;
} percurso;

static int percorrer(percurso *p, size_t nb, size_t nr, int profundidade);

static int por_item(percurso *p, size_t nb, size_t nr, DWORD atributos, uint64_t tamanho, int profundidade)
{
    if (atributos & FILE_ATTRIBUTE_DIRECTORY) {
        int r = lista_por(p->l, p->rel, ITEM_PASTA, 0, NULL);
        /* Pasta que é ponto de junção: vai vazia (não segue o atalho, para não dar voltas). */
        if (r != BCF_OK || (atributos & FILE_ATTRIBUTE_REPARSE_POINT))
            return r;
        return percorrer(p, nb, nr, profundidade + 1);
    }
    return lista_por(p->l, p->rel, 0, tamanho, p->buf);
}

static int percorrer(percurso *p, size_t nb, size_t nr, int profundidade)
{
    nomes ns;
    int r = BCF_OK;
    char nome[CAMINHO_PARTE_MAX * 3 + 1];
    /* O caminho relativo tem no máximo 32 partes: mais fundo que isso nunca seria aceito. */
    if (profundidade > (int)CAMINHO_PARTES_MAX)
        return BCF_OK;
    if (nomes_ler(p->buf, nb, &ns) != 0)
        return BCF_OK;  /* sem acesso: a pasta vai vazia */
    for (size_t i = 0; i < ns.n && r == BCF_OK; i++) {
        WIN32_FILE_ATTRIBUTE_DATA fad;
        size_t kn = texto_utf8(ns.v[i], nome, sizeof(nome)), k;
        uint64_t tamanho = 0;
        if (kn == 0 || nr + 1 + kn > CAMINHO_MAX) {
            p->recusados++;
            continue;
        }
        p->rel[nr] = '/';
        memcpy(p->rel + nr + 1, nome, kn + 1);
        k = juntar(p->buf, nb, ns.v[i]);
        if (!k || !caminho_relativo_valido(p->rel, nr + 1 + kn)) {
            p->recusados++;
        } else {
            if (!(ns.atributos[i] & FILE_ATTRIBUTE_DIRECTORY)
                && GetFileAttributesExW(p->buf, GetFileExInfoStandard, &fad))
                tamanho = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
            r = por_item(p, k, nr + 1 + kn, ns.atributos[i], tamanho, profundidade);
        }
        p->buf[nb] = 0;
        p->rel[nr] = 0;
    }
    nomes_liberar(&ns);
    return r;
}

/* Nome do último pedaço de um caminho do Windows. */
static const wchar_t *ultimo_nome(const wchar_t *c)
{
    const wchar_t *n = c;
    for (const wchar_t *p = c; *p; p++)
        if ((*p == L'\\' || *p == L'/') && p[1])
            n = p + 1;
    return n;
}

lista_arquivos *lista_montar(wchar_t *const *topo, uint32_t n_topo, int *erro)
{
    percurso p;
    lista_arquivos *l;
    *erro = BCF_OK;
    memset(&p, 0, sizeof(p));
    l = calloc(1, sizeof(*l));
    p.buf = malloc(CAMINHO_LONGO * sizeof(wchar_t));
    if (!l || !p.buf) {
        free(l);
        free(p.buf);
        *erro = BCF_ERRO_MEMORIA;
        return NULL;
    }
    p.l = l;
    for (uint32_t i = 0; i < n_topo; i++) {
        WIN32_FILE_ATTRIBUTE_DATA fad;
        const wchar_t *nome = ultimo_nome(topo[i]);
        size_t kn = texto_utf8(nome, p.rel, sizeof(p.rel)), nb;
        int repetido = 0, r;
        if (kn == 0 || !caminho_relativo_valido(p.rel, kn)) {
            p.recusados++;
            continue;
        }
        /* Dois itens de primeiro nível com o mesmo nome (resultado de pesquisa): só o primeiro vai. */
        for (uint32_t j = 0; j < i && n_topo <= 1000 && !repetido; j++)
            repetido = CompareStringOrdinal(ultimo_nome(topo[j]), -1, nome, -1, TRUE) == CSTR_EQUAL;
        if (repetido || caminho_prefixado(topo[i], p.buf, CAMINHO_LONGO) != 0
            || !GetFileAttributesExW(p.buf, GetFileExInfoStandard, &fad)) {
            p.recusados++;
            continue;
        }
        nb = wcslen(p.buf);
        r = por_item(&p, nb, kn, fad.dwFileAttributes, ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow, 0);
        if (r != BCF_OK) {
            *erro = r;
            lista_liberar(l);
            l = NULL;
            break;
        }
    }
    free(p.buf);
    if (p.recusados)
        registro("Área de transferência: %u item(ns) com nome que não dá para mandar ficaram de fora", p.recusados);
    return l;
}

/* ======================== Leitura (enviador) ======================== */

static int fonte_abrir(void *ctx, uint32_t indice)
{
    fonte_disco *f = ctx;
    if (!f->lista || indice >= f->lista->n || !f->lista->completos[indice])
        return -1;
    f->h = CreateFileW(f->lista->completos[indice], GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    return f->h == INVALID_HANDLE_VALUE ? -1 : 0;
}

static int fonte_ler(void *ctx, uint8_t *dados, size_t max, size_t *lidos)
{
    fonte_disco *f = ctx;
    DWORD n = 0;
    *lidos = 0;
    if (f->h == INVALID_HANDLE_VALUE || !ReadFile(f->h, dados, (DWORD)max, &n, NULL))
        return -1;
    *lidos = n;
    return 0;
}

static void fonte_fechar(void *ctx)
{
    fonte_disco *f = ctx;
    if (f->h != INVALID_HANDLE_VALUE)
        CloseHandle(f->h);
    f->h = INVALID_HANDLE_VALUE;
}

void fonte_preparar(transf_fonte *f, fonte_disco *ctx, lista_arquivos *lista)
{
    ctx->lista = lista;
    ctx->h = INVALID_HANDLE_VALUE;
    f->ctx = ctx;
    f->abrir = fonte_abrir;
    f->ler = fonte_ler;
    f->fechar = fonte_fechar;
}

/* ======================== Gravação (receptor) ======================== */

static int erro_disco(void)
{
    DWORD e = GetLastError();
    return e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL ? TRANSF_SEM_ESPACO : TRANSF_ERRO_GRAVAR;
}

/* caminho = pasta da transferência + '\' + caminho relativo (com '\'). 0 = certo. */
static int montar(disco_temp *d, const char *rel)
{
    size_t cap = sizeof(d->caminho) / sizeof(d->caminho[0]);
    wchar_t *p = d->caminho + d->n_pasta + 1;
    int n;
    if (d->n_pasta + 2 >= cap)
        return -1;
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rel, -1, p, (int)(cap - d->n_pasta - 1));
    if (n <= 1)
        return -1;
    d->caminho[d->n_pasta] = L'\\';
    for (; *p; p++)
        if (*p == L'/')
            *p = L'\\';
    return 0;
}

static void desmontar(disco_temp *d)
{
    d->caminho[d->n_pasta] = 0;
}

static int disco_comecar(void *ctx, uint32_t id, uint64_t total)
{
    disco_temp *d = ctx;
    ULARGE_INTEGER livre;
    wchar_t normal[1200];
    size_t nb;
    if (!g_base[0] || wcslen(g_base) + 40 >= sizeof(d->caminho) / sizeof(d->caminho[0]))
        return TRANSF_ERRO_GRAVAR;
    CreateDirectoryW(g_base, NULL);  /* pode já existir */
    wcscpy(d->caminho, g_base);
    nb = wcslen(d->caminho);
    /* <sessão>-<id>; se sobrou uma de outra vez com o mesmo nome, <sessão>-<id>-2, -3... */
    for (unsigned k = 1;; k++) {
        wchar_t *p = d->caminho + nb;
        *p++ = L'\\';
        p = escrever_numero(p, d->sessao);
        *p++ = L'-';
        p = escrever_numero(p, id);
        if (k > 1) {
            *p++ = L'-';
            escrever_numero(p, k);
        }
        if (CreateDirectoryW(d->caminho, NULL))
            break;
        if (GetLastError() != ERROR_ALREADY_EXISTS || k >= 100)
            return TRANSF_ERRO_GRAVAR;
    }
    d->n_pasta = wcslen(d->caminho);
    d->h = INVALID_HANDLE_VALUE;
    d->ativa = 1;
    caminho_normal(d->caminho, normal, sizeof(normal) / sizeof(normal[0]));
    if (GetDiskFreeSpaceExW(normal, &livre, NULL, NULL) && livre.QuadPart < total + FOLGA_DISCO) {
        RemoveDirectoryW(d->caminho);
        d->ativa = 0;
        return TRANSF_SEM_ESPACO;
    }
    return 0;
}

static int disco_criar_pasta(void *ctx, const char *caminho)
{
    disco_temp *d = ctx;
    int r = 0;
    DWORD a;
    if (!d->ativa || montar(d, caminho) != 0)
        return TRANSF_ERRO_GRAVAR;
    if (!CreateDirectoryW(d->caminho, NULL)) {
        a = GetFileAttributesW(d->caminho);
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY))
            r = TRANSF_ERRO_GRAVAR;
    }
    desmontar(d);
    return r;
}

static int disco_abrir(void *ctx, const char *caminho, uint64_t tamanho)
{
    disco_temp *d = ctx;
    int r = 0;
    (void)tamanho;
    if (!d->ativa || d->h != INVALID_HANDLE_VALUE || montar(d, caminho) != 0)
        return TRANSF_ERRO_GRAVAR;
    d->h = CreateFileW(d->caminho, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (d->h == INVALID_HANDLE_VALUE)
        r = erro_disco();
    desmontar(d);
    return r;
}

static int disco_escrever(void *ctx, const uint8_t *dados, size_t n)
{
    disco_temp *d = ctx;
    while (n > 0) {
        DWORD escritos = 0, parte = n > 0x100000u ? 0x100000u : (DWORD)n;
        if (d->h == INVALID_HANDLE_VALUE)
            return TRANSF_ERRO_GRAVAR;
        if (!WriteFile(d->h, dados, parte, &escritos, NULL) || escritos == 0)
            return erro_disco();
        dados += escritos;
        n -= escritos;
    }
    return 0;
}

static int disco_fechar(void *ctx)
{
    disco_temp *d = ctx;
    BOOL ok;
    if (d->h == INVALID_HANDLE_VALUE)
        return TRANSF_ERRO_GRAVAR;
    ok = CloseHandle(d->h);
    d->h = INVALID_HANDLE_VALUE;
    return ok ? 0 : TRANSF_ERRO_GRAVAR;
}

static void disco_desistir(void *ctx)
{
    disco_temp *d = ctx;
    if (d->h != INVALID_HANDLE_VALUE)
        CloseHandle(d->h);
    d->h = INVALID_HANDLE_VALUE;
    if (d->ativa) {
        desmontar(d);
        apagar_arvore(d->caminho);
    }
    d->ativa = 0;
}

void disco_preparar(transf_disco *t, disco_temp *ctx, uint32_t sessao)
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

wchar_t *disco_entregar(disco_temp *d)
{
    wchar_t *normal;
    if (d->h != INVALID_HANDLE_VALUE)
        CloseHandle(d->h);
    d->h = INVALID_HANDLE_VALUE;
    desmontar(d);
    d->ativa = 0;
    normal = malloc(sizeof(d->caminho));
    if (normal)
        caminho_normal(d->caminho, normal, sizeof(d->caminho) / sizeof(d->caminho[0]));
    return normal;
}

/* ======================== Mover para o destino (soltar) ======================== */

/* Move uma pasta para outro disco: cria a de destino e move o conteúdo, item por item. 0 = tudo certo. */
static int mover_pasta_copiando(wchar_t *de, size_t nde, wchar_t *para, size_t npara, int profundidade)
{
    nomes ns;
    int falhas = 0;
    if (!CreateDirectoryW(para, NULL))
        return GetLastError() == ERROR_ALREADY_EXISTS ? 1 : -1;
    if (profundidade > 64 || nomes_ler(de, nde, &ns) != 0)
        return -1;
    for (size_t i = 0; i < ns.n; i++) {
        size_t a = juntar(de, nde, ns.v[i]), b = juntar(para, npara, ns.v[i]);
        if (!a || !b) {
            falhas++;
        } else if (ns.atributos[i] & FILE_ATTRIBUTE_DIRECTORY) {
            if (ns.atributos[i] & FILE_ATTRIBUTE_REPARSE_POINT)
                falhas += !CreateDirectoryW(para, NULL);
            else
                falhas += mover_pasta_copiando(de, a, para, b, profundidade + 1) != 0;
        } else {
            falhas += !MoveFileExW(de, para, MOVEFILE_COPY_ALLOWED);
        }
        de[nde] = 0;
        para[npara] = 0;
    }
    nomes_liberar(&ns);
    RemoveDirectoryW(de);
    return falhas ? -1 : 0;
}

/* 0 = moveu; 1 = já existe um item com esse nome no destino; -1 = erro. */
static int tentar_mover(wchar_t *de, size_t nde, wchar_t *para, size_t npara, int pasta)
{
    DWORD e;
    if (MoveFileExW(de, para, MOVEFILE_COPY_ALLOWED))
        return 0;
    e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS || GetFileAttributesW(para) != INVALID_FILE_ATTRIBUTES)
        return 1;
    /* MoveFileExW não move pasta de um disco para outro. */
    if (pasta)
        return mover_pasta_copiando(de, nde, para, npara, 0);
    return -1;
}

int mover_itens(const wchar_t *origem, const wchar_t *destino, unsigned *movidos)
{
    wchar_t *de = malloc(CAMINHO_LONGO * sizeof(wchar_t)), *para = malloc(CAMINHO_LONGO * sizeof(wchar_t));
    nomes ns;
    size_t nde, npara;
    int falhas = 0;
    *movidos = 0;
    memset(&ns, 0, sizeof(ns));
    if (!de || !para || caminho_prefixado(origem, de, CAMINHO_LONGO) != 0
        || caminho_prefixado(destino, para, CAMINHO_LONGO) != 0) {
        falhas = 1;
        goto fim;
    }
    nde = wcslen(de);
    npara = wcslen(para);
    /* Primeiro a lista de nomes, depois os movimentos (não mexe na pasta enquanto lê). */
    if (nomes_ler(de, nde, &ns) != 0) {
        falhas = 1;
        goto fim;
    }
    for (size_t i = 0; i < ns.n; i++) {
        int pasta = (ns.atributos[i] & FILE_ATTRIBUTE_DIRECTORY) != 0, r = -1;
        char nome8[CAMINHO_PARTE_MAX * 3 + 1], alt[CAMINHO_PARTE_MAX * 3 + 1];
        size_t a = juntar(de, nde, ns.v[i]);
        texto_utf8(ns.v[i], nome8, sizeof(nome8));
        for (unsigned numero = 1; a && numero < 10000; numero++) {
            wchar_t *nome_w = NULL;
            size_t b;
            if (numero == 1) {
                b = juntar(para, npara, ns.v[i]);
            } else {
                /* "nome (2).ext", "nome (3).ext"... */
                if (caminho_nome_alternativo(nome8, pasta, numero, alt, sizeof(alt)) != BCF_OK)
                    break;
                nome_w = texto_utf16(alt, strlen(alt));
                b = nome_w ? juntar(para, npara, nome_w) : 0;
                free(nome_w);
            }
            if (!b)
                break;
            r = tentar_mover(de, a, para, b, pasta);
            para[npara] = 0;
            if (r != 1)
                break;
        }
        de[nde] = 0;
        if (r == 0)
            (*movidos)++;
        else
            falhas++;
    }
fim:
    nomes_liberar(&ns);
    free(de);
    free(para);
    return falhas ? TRANSF_ERRO_GRAVAR : TRANSF_FEITO;
}
