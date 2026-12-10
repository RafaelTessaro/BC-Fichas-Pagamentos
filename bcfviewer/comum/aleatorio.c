/*
 * aleatorio.c - números aleatórios do sistema.
 */
#include "aleatorio.h"

#ifdef _WIN32

#include <windows.h>
#include <bcrypt.h>
#include <string.h>

void *dll_do_sistema(const wchar_t *nome)
{
    wchar_t caminho[MAX_PATH + 64];
    size_t k = wcslen(nome);
    UINT n = GetSystemDirectoryW(caminho, MAX_PATH);
    if (n == 0 || n >= MAX_PATH || n + 1 + k >= sizeof(caminho) / sizeof(caminho[0]))
        return NULL;
    caminho[n] = L'\\';
    memcpy(caminho + n + 1, nome, (k + 1) * sizeof(wchar_t));
    /* Caminho completo com LOAD_WITH_ALTERED_SEARCH_PATH: as DLLs de que ela depende também são procuradas a partir
     * da pasta do sistema, e não da pasta do programa. */
    return LoadLibraryExW(caminho, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}

typedef LONG(WINAPI *fn_gerar)(BCRYPT_ALG_HANDLE alg, PUCHAR buf, ULONG n, ULONG flags);

/* BCryptGenRandom carregado de <system32>\bcrypt.dll na primeira vez (bcrypt.dll não é KnownDLL: importada do jeito
 * normal, uma bcrypt.dll posta ao lado do .exe seria carregada no lugar). Várias linhas podem chegar aqui juntas:
 * no pior caso cada uma carrega (a DLL fica com contagem maior) e todas acham a mesma função. Fica carregada. */
static fn_gerar gerador(void)
{
    static void *volatile g_gerar;
    void *f = g_gerar;
    if (!f) {
        HMODULE m = dll_do_sistema(L"bcrypt.dll");
        f = m ? (void *)GetProcAddress(m, "BCryptGenRandom") : NULL;
        if (!f)
            return NULL;
        InterlockedExchangePointer((void *volatile *)&g_gerar, f);
    }
    return (fn_gerar)f;
}

int aleatorio(void *buf, size_t n)
{
    uint8_t *p = buf;
    fn_gerar gerar = gerador();
    if (!gerar)
        return BCF_ERRO;
    while (n > 0) {
        ULONG parte = n > 0x10000000u ? 0x10000000u : (ULONG)n;
        if (!BCRYPT_SUCCESS(gerar(NULL, p, parte, BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
            return BCF_ERRO;
        p += parte;
        n -= parte;
    }
    return BCF_OK;
}

#else

#include <errno.h>
#include <fcntl.h>
#include <sys/random.h>
#include <unistd.h>

static int pelo_urandom(uint8_t *p, size_t n)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return BCF_ERRO;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            close(fd);
            return BCF_ERRO;
        }
        p += r;
        n -= (size_t)r;
    }
    close(fd);
    return BCF_OK;
}

int aleatorio(void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n > 0) {
        ssize_t r = getrandom(p, n > 33554431u ? 33554431u : n, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0 && errno == ENOSYS)
            return pelo_urandom(p, n);
        if (r <= 0)
            return BCF_ERRO;
        p += r;
        n -= (size_t)r;
    }
    return BCF_OK;
}

#endif
