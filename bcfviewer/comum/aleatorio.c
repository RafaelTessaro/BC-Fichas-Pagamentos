/*
 * aleatorio.c - números aleatórios do sistema.
 */
#include "aleatorio.h"

#ifdef _WIN32

#include <windows.h>
#include <bcrypt.h>

int aleatorio(void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n > 0) {
        ULONG parte = n > 0x10000000u ? 0x10000000u : (ULONG)n;
        if (!BCRYPT_SUCCESS(BCryptGenRandom(NULL, p, parte, BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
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
