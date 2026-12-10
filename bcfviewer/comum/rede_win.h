/*
 * rede_win.h - Winsock2 para o agente e o viewer (só Windows). Endereços IPv4 em ordem do computador (enderecos.h).
 *
 * Os sockets TCP ficam NÃO bloqueantes por dentro, mas as funções se comportam como bloqueantes com tempo limite:
 * enviar_tudo/receber_tudo esperam com select até 'tempo_ms' sem progresso (e até o prazo do canal, se houver).
 * Ligar com a sessão: rede_canal c; bcf_io io; rede_canal_preparar(&c, s, 15000, &io); sessao_...(&sessao, &io).
 */
#ifndef BCF_REDE_WIN_H
#define BCF_REDE_WIN_H

#ifndef _WIN32
#error "rede_win.h é só para Windows"
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "bcf.h"
#include "sessao.h"

/* WSAStartup 2.2. BCF_OK ou BCF_ERRO_REDE. Chame uma vez no começo do programa. */
int rede_iniciar(void);
void rede_terminar(void);

/* Relógio monotônico em milissegundos (GetTickCount64). */
uint64_t rede_agora_ms(void);

/* ---- TCP ---- */

/* Conecta em ip:porta em até tempo_ms. Devolve o socket pronto (não bloqueante, TCP_NODELAY) ou INVALID_SOCKET.
 * Não confere se o endereço é interno: o viewer confere antes com endereco_interno. */
SOCKET rede_conectar(uint32_t ip, uint16_t porta, uint32_t tempo_ms);
/* Socket TCP escutando em 0.0.0.0:porta (agente). INVALID_SOCKET se falhar. */
SOCKET rede_escutar(uint16_t porta);
/* Aceita uma conexão (chame quando rede_esperar disser que a escuta está pronta). Devolve o socket pronto e o
 * endereço/porta de origem, ou INVALID_SOCKET. O agente fecha na hora se !endereco_interno(*ip). */
SOCKET rede_aceitar(SOCKET escuta, uint32_t *ip, uint16_t *porta);
/* Manda/recebe exatamente n bytes. 0 = certo; -1 = erro, conexão fechada ou tempo_ms sem progresso. */
int rede_enviar_tudo(SOCKET s, const void *dados, size_t n, uint32_t tempo_ms);
int rede_receber_tudo(SOCKET s, void *dados, size_t n, uint32_t tempo_ms);
void rede_fechar(SOCKET s);

/* ---- Espera (select) ---- */

/* Espera até tempo_ms algum dos n sockets (n <= 16) ficar pronto para ler (ou com conexão para aceitar).
 * prontos[i] = 1 se o socket i ficou pronto. Devolve quantos ficaram prontos (0 = tempo), ou -1 se falhou.
 * Sockets INVALID_SOCKET na lista são pulados. tempo_ms = INFINITE espera para sempre. */
int rede_esperar(const SOCKET *socks, int n, uint32_t tempo_ms, int *prontos);
/* Atalho para um socket só: 1 pronto, 0 tempo, -1 erro. */
int rede_esperar_leitura(SOCKET s, uint32_t tempo_ms);

/* ---- UDP (procura) ---- */

/* Socket UDP em 0.0.0.0:porta (porta 0 = qualquer), com SO_BROADCAST se 'broadcast'. INVALID_SOCKET se falhar. */
SOCKET rede_udp_abrir(uint16_t porta, int broadcast);
/* Manda um pacote. 0 ou -1. */
int rede_udp_enviar(SOCKET s, uint32_t ip, uint16_t porta, const void *dados, size_t n);
/* Espera até tempo_ms por um pacote. 1 = recebeu (*n bytes, de *ip:*porta; pacote maior que max é descartado e
 * devolve 0 bytes); 0 = tempo; -1 = erro. */
int rede_udp_receber(SOCKET s, void *dados, size_t max, size_t *n, uint32_t *ip, uint16_t *porta, uint32_t tempo_ms);

/* Endereços de broadcast (endereço | máscara invertida) das placas IPv4 ligadas (GetAdaptersAddresses, de
 * <system32>\iphlpapi.dll carregada com dll_do_sistema; sem a de loopback), sem repetir. Devolve quantos escreveu
 * em lista (até max). */
int rede_broadcasts(uint32_t *lista, int max);

/* ---- Ligação com a sessão (bcf_io) ---- */

typedef struct rede_canal {
    SOCKET s;
    uint32_t tempo_ms;   /* tempo máximo sem progresso em cada envio/recebimento */
    uint64_t prazo;      /* 0 = sem prazo; senão rede_agora_ms() limite (ex.: os 10 s do aperto de mão) */
} rede_canal;

/* Prepara o canal e o bcf_io que usa ele (io->ctx = c). */
void rede_canal_preparar(rede_canal *c, SOCKET s, uint32_t tempo_ms, bcf_io *io);
/* Prazo absoluto a partir de agora (ms); 0 tira o prazo. */
void rede_canal_prazo(rede_canal *c, uint32_t ms);

#endif
