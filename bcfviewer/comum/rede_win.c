/*
 * rede_win.c - Winsock2 para o agente e o viewer (só Windows).
 */
#include "rede_win.h"

#include <iphlpapi.h>
#include <stdlib.h>
#include <string.h>

#include "aleatorio.h"
#include "enderecos.h"

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

int rede_iniciar(void)
{
    WSADATA w;
    return WSAStartup(MAKEWORD(2, 2), &w) == 0 ? BCF_OK : BCF_ERRO_REDE;
}

void rede_terminar(void)
{
    WSACleanup();
}

uint64_t rede_agora_ms(void)
{
    return (uint64_t)GetTickCount64();
}

void rede_fechar(SOCKET s)
{
    if (s != INVALID_SOCKET)
        closesocket(s);
}

static void montar_endereco(struct sockaddr_in *a, uint32_t ip, uint16_t porta)
{
    memset(a, 0, sizeof(*a));
    a->sin_family = AF_INET;
    a->sin_port = htons(porta);
    a->sin_addr.s_addr = htonl(ip);
}

/* Não bloqueante e sem atraso de Nagle (mensagens pequenas de mouse e teclado). */
static int preparar(SOCKET s)
{
    u_long nao_bloqueia = 1;
    BOOL sem_atraso = TRUE;
    if (ioctlsocket(s, FIONBIO, &nao_bloqueia) != 0)
        return -1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&sem_atraso, sizeof(sem_atraso));
    return 0;
}

/* Tempo que ainda dá para esperar: o menor entre tempo_ms e o que falta para o prazo (0 = sem prazo). */
static uint32_t espera_permitida(uint32_t tempo_ms, uint64_t prazo)
{
    uint64_t agora, falta;
    if (prazo == 0)
        return tempo_ms;
    agora = rede_agora_ms();
    if (agora >= prazo)
        return 0;
    falta = prazo - agora;
    return falta < tempo_ms ? (uint32_t)falta : tempo_ms;
}

/* select num socket: 1 pronto, 0 tempo, -1 erro. 'escrita' também olha exceções (falha de connect). */
static int esperar_um(SOCKET s, int escrita, uint32_t tempo_ms)
{
    fd_set f, e;
    struct timeval tv;
    int r;
    FD_ZERO(&f);
    FD_ZERO(&e);
    FD_SET(s, &f);
    FD_SET(s, &e);
    tv.tv_sec = (long)(tempo_ms / 1000u);
    tv.tv_usec = (long)((tempo_ms % 1000u) * 1000u);
    r = select(0, escrita ? NULL : &f, escrita ? &f : NULL, &e, tempo_ms == INFINITE ? NULL : &tv);
    if (r == SOCKET_ERROR)
        return -1;
    if (r == 0)
        return 0;
    if (FD_ISSET(s, &e))
        return -1;
    return 1;
}

static int enviar_ate(SOCKET s, const void *dados, size_t n, uint32_t tempo_ms, uint64_t prazo)
{
    const char *p = dados;
    while (n > 0) {
        int parte = n > 0x40000000u ? 0x40000000 : (int)n;
        int r = send(s, p, parte, 0);
        if (r > 0) {
            p += r;
            n -= (size_t)r;
            continue;
        }
        if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            if (esperar_um(s, 1, espera_permitida(tempo_ms, prazo)) != 1)
                return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static int receber_ate(SOCKET s, void *dados, size_t n, uint32_t tempo_ms, uint64_t prazo)
{
    char *p = dados;
    while (n > 0) {
        int parte = n > 0x40000000u ? 0x40000000 : (int)n;
        int r = recv(s, p, parte, 0);
        if (r > 0) {
            p += r;
            n -= (size_t)r;
            continue;
        }
        if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            if (esperar_um(s, 0, espera_permitida(tempo_ms, prazo)) != 1)
                return -1;
            continue;
        }
        return -1; /* 0 = o outro lado fechou */
    }
    return 0;
}

int rede_enviar_tudo(SOCKET s, const void *dados, size_t n, uint32_t tempo_ms)
{
    return enviar_ate(s, dados, n, tempo_ms, 0);
}

int rede_receber_tudo(SOCKET s, void *dados, size_t n, uint32_t tempo_ms)
{
    return receber_ate(s, dados, n, tempo_ms, 0);
}

SOCKET rede_conectar(uint32_t ip, uint16_t porta, uint32_t tempo_ms)
{
    struct sockaddr_in a;
    int erro = 0, tam = sizeof(erro);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    if (preparar(s) != 0)
        goto falhou;
    montar_endereco(&a, ip, porta);
    if (connect(s, (struct sockaddr *)&a, sizeof(a)) == 0)
        return s;
    if (WSAGetLastError() != WSAEWOULDBLOCK)
        goto falhou;
    if (esperar_um(s, 1, tempo_ms) != 1)
        goto falhou;
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&erro, &tam) != 0 || erro != 0)
        goto falhou;
    return s;
falhou:
    closesocket(s);
    return INVALID_SOCKET;
}

SOCKET rede_escutar(uint16_t porta)
{
    struct sockaddr_in a;
    BOOL exclusivo = TRUE;
    u_long nao_bloqueia = 1;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    /* Ninguém mais consegue escutar na mesma porta. */
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusivo, sizeof(exclusivo));
    montar_endereco(&a, INADDR_ANY, porta);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s, 4) != 0
        || ioctlsocket(s, FIONBIO, &nao_bloqueia) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

SOCKET rede_aceitar(SOCKET escuta, uint32_t *ip, uint16_t *porta)
{
    struct sockaddr_in a;
    int tam = sizeof(a);
    SOCKET s = accept(escuta, (struct sockaddr *)&a, &tam);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    if (a.sin_family != AF_INET || preparar(s) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    if (ip)
        *ip = ntohl(a.sin_addr.s_addr);
    if (porta)
        *porta = ntohs(a.sin_port);
    return s;
}

int rede_esperar(const SOCKET *socks, int n, uint32_t tempo_ms, int *prontos)
{
    fd_set f;
    struct timeval tv;
    int validos = 0, r;
    if (n < 0 || n > 16)
        return -1;
    FD_ZERO(&f);
    for (int i = 0; i < n; i++) {
        prontos[i] = 0;
        if (socks[i] != INVALID_SOCKET) {
            FD_SET(socks[i], &f);
            validos++;
        }
    }
    if (validos == 0) {
        /* select do Winsock recusa conjuntos vazios. */
        if (tempo_ms == INFINITE)
            return -1;
        Sleep(tempo_ms);
        return 0;
    }
    tv.tv_sec = (long)(tempo_ms / 1000u);
    tv.tv_usec = (long)((tempo_ms % 1000u) * 1000u);
    r = select(0, &f, NULL, NULL, tempo_ms == INFINITE ? NULL : &tv);
    if (r == SOCKET_ERROR)
        return -1;
    for (int i = 0; i < n; i++)
        if (socks[i] != INVALID_SOCKET && FD_ISSET(socks[i], &f))
            prontos[i] = 1;
    return r;
}

int rede_esperar_leitura(SOCKET s, uint32_t tempo_ms)
{
    int pronto = 0;
    int r = rede_esperar(&s, 1, tempo_ms, &pronto);
    return r < 0 ? -1 : pronto;
}

SOCKET rede_udp_abrir(uint16_t porta, int broadcast)
{
    struct sockaddr_in a;
    BOOL sim = TRUE, nao = FALSE;
    DWORD devolvidos = 0;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    if (porta != 0)
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&sim, sizeof(sim));
    if (broadcast)
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&sim, sizeof(sim));
    /* Sem isso, um "porta inalcançável" (ICMP) de um pacote mandado faz o próximo recvfrom falhar. */
    WSAIoctl(s, SIO_UDP_CONNRESET, &nao, sizeof(nao), NULL, 0, &devolvidos, NULL, NULL);
    montar_endereco(&a, INADDR_ANY, porta);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

int rede_udp_enviar(SOCKET s, uint32_t ip, uint16_t porta, const void *dados, size_t n)
{
    struct sockaddr_in a;
    if (n > 65507u)
        return -1;
    montar_endereco(&a, ip, porta);
    return sendto(s, dados, (int)n, 0, (struct sockaddr *)&a, sizeof(a)) == (int)n ? 0 : -1;
}

int rede_udp_receber(SOCKET s, void *dados, size_t max, size_t *n, uint32_t *ip, uint16_t *porta, uint32_t tempo_ms)
{
    struct sockaddr_in a;
    int tam = sizeof(a), r;
    *n = 0;
    r = rede_esperar_leitura(s, tempo_ms);
    if (r <= 0)
        return r;
    memset(&a, 0, sizeof(a));
    r = recvfrom(s, dados, max > 65535u ? 65535 : (int)max, 0, (struct sockaddr *)&a, &tam);
    if (r == SOCKET_ERROR) {
        int e = WSAGetLastError();
        /* Pacote grande demais (descartado) ou aviso de ICMP: conta como pacote vazio. */
        if (e == WSAEMSGSIZE || e == WSAECONNRESET)
            return 1;
        return -1;
    }
    if (a.sin_family != AF_INET)
        return 1;
    *n = (size_t)r;
    if (ip)
        *ip = ntohl(a.sin_addr.s_addr);
    if (porta)
        *porta = ntohs(a.sin_port);
    return 1;
}

typedef ULONG(WINAPI *fn_placas)(ULONG familia, ULONG flags, PVOID reservado, PIP_ADAPTER_ADDRESSES placas,
                                  PULONG tam);

int rede_broadcasts(uint32_t *lista, int max)
{
    ULONG tam = 16384;
    IP_ADAPTER_ADDRESSES *placas = NULL, *p;
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    int n = 0;
    /* GetAdaptersAddresses de <system32>\iphlpapi.dll (não é KnownDLL: importada do jeito normal, uma iphlpapi.dll
     * posta ao lado do .exe seria carregada no lugar). Carregada só durante a procura. */
    HMODULE m = dll_do_sistema(L"iphlpapi.dll");
    void *f = m ? (void *)GetProcAddress(m, "GetAdaptersAddresses") : NULL;
    fn_placas obter = (fn_placas)f;
    if (!obter) {
        if (m)
            FreeLibrary(m);
        return 0;
    }

    for (int tentativa = 0; tentativa < 3 && r == ERROR_BUFFER_OVERFLOW; tentativa++) {
        free(placas);
        placas = malloc(tam);
        r = placas ? obter(AF_INET, flags, NULL, placas, &tam) : ERROR_NOT_ENOUGH_MEMORY;
    }
    FreeLibrary(m);
    if (r != NO_ERROR) {
        free(placas);
        return 0;
    }
    for (p = placas; p && n < max; p = p->Next) {
        if (p->OperStatus != IfOperStatusUp || p->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = p->FirstUnicastAddress; u && n < max; u = u->Next) {
            const struct sockaddr_in *sa = (const struct sockaddr_in *)u->Address.lpSockaddr;
            uint32_t b;
            int repetido = 0;
            if (!sa || sa->sin_family != AF_INET || u->OnLinkPrefixLength >= 31)
                continue;
            b = endereco_broadcast(ntohl(sa->sin_addr.s_addr), u->OnLinkPrefixLength);
            for (int i = 0; i < n; i++)
                repetido |= lista[i] == b;
            if (!repetido)
                lista[n++] = b;
        }
    }
    free(placas);
    return n;
}

static int canal_enviar(void *ctx, const uint8_t *dados, size_t n)
{
    rede_canal *c = ctx;
    return enviar_ate(c->s, dados, n, c->tempo_ms, c->prazo);
}

static int canal_receber(void *ctx, uint8_t *dados, size_t n)
{
    rede_canal *c = ctx;
    return receber_ate(c->s, dados, n, c->tempo_ms, c->prazo);
}

void rede_canal_preparar(rede_canal *c, SOCKET s, uint32_t tempo_ms, bcf_io *io)
{
    c->s = s;
    c->tempo_ms = tempo_ms;
    c->prazo = 0;
    io->enviar = canal_enviar;
    io->receber = canal_receber;
    io->ctx = c;
}

void rede_canal_prazo(rede_canal *c, uint32_t ms)
{
    c->prazo = ms ? rede_agora_ms() + ms : 0;
}
