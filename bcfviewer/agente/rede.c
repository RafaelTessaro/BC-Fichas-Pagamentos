/*
 * rede.c - linha de execução da rede do agente (PROTOCOLO.md: sessão TCP, procura UDP, tela, mouse e teclado,
 * seção 6 do lado do agente).
 *
 * Espera sempre em select (rede_esperar): parado, só a escuta TCP, o UDP da procura e o soquete de acordar, sem
 * tempo limite (não gasta processador). Com sessão, também o soquete da sessão, com o tempo até a próxima captura
 * (no máximo 10 por segundo enquanto há PEDIR_TELA esperando) ou até os 60 s sem mensagens.
 * Só esta linha manda quadros da sessão; a principal pede pela fila (fila.c).
 */
#include "agente.h"

#include <stdlib.h>
#include <string.h>

#include "../comum/aleatorio.h"
#include "../comum/enderecos.h"
#include "../comum/procura.h"
#include "../comum/senha.h"
#include "../comum/sessao.h"
#include "../comum/tela.h"

#define TEMPO_APERTO_MS      5000u    /* aperto de mão: tempo máximo sem progresso */
#define TEMPO_SESSAO_MS      15000u   /* sessão: tempo máximo sem progresso ao mandar ou receber um quadro */
#define PRAZO_ENTRADA_MS     10000u   /* aperto de mão + entrada */
#define SESSAO_OCIOSA_MS     60000u   /* sem nenhuma mensagem do PC: fecha */
#define CAPTURA_INTERVALO_MS 100u     /* no máximo 10 capturas por segundo */
#define TELA_ESPERA_MS       1000u    /* PEDIR_TELA 0: responde em até 1 s (vazia se nada mudou) */
#define OCUPADAS_MAX         4        /* conexões "ocupada" sendo respondidas ao mesmo tempo */
#define REABRIR_MS           10000u   /* porta que não abriu: tenta de novo */

/* Estado da sessão (uma por vez; só esta linha mexe). */
typedef struct sessao_agente {
    sessao s;
    rede_canal canal;
    bcf_io io;
    SOCKET c;
    uint32_t ip;
    uint32_t num;                   /* número da sessão no processo */
    uint64_t ultimo;                /* hora da última mensagem do PC */
    const char *motivo;             /* por que a sessão acabou (registro) */
    /* tela */
    tela_estado te;
    captura cap;
    int pedido;                     /* há PEDIR_TELA esperando resposta */
    int captura_falhando;
    uint64_t pedido_desde, proxima_captura;
    /* mouse e teclado */
    entrada ent;
    /* arquivos */
    transf_receptor rec;
    transf_disco disco_fn;
    disco_temp disco;
    transf_enviador env;
    int env_mais;                   /* o enviador ainda tem mensagens para mandar */
    fonte_disco fonte;
    lista_arquivos *lista_atual;    /* última lista copiada pela pessoa (geração atual) */
    lista_arquivos *lista_enviando; /* lista que o enviador está usando */
    int colar_esperando;            /* mandamos PEDIR_ARQUIVOS e a principal espera */
    uint32_t colar_geracao;
} sessao_agente;

static sessao_agente S;
static SOCKET g_escuta = INVALID_SOCKET, g_udp = INVALID_SOCKET;
static tentativas g_tentativas;
static volatile LONG g_ocupadas;
static volatile LONG g_ha_sessao;
static uint32_t g_ultima_sessao;
static uint64_t g_reabrir_em;

/* ======================== Portas e procura ======================== */

static void abrir_portas(void)
{
    static int avisou_tcp, avisou_udp;
    if (g_escuta == INVALID_SOCKET) {
        g_escuta = rede_escutar(BCF_PORTA);
        if (g_escuta == INVALID_SOCKET && !avisou_tcp++)
            registro("Não foi possível escutar na porta TCP %u (outro programa?): tentando de novo", BCF_PORTA);
        else if (g_escuta != INVALID_SOCKET && avisou_tcp)
            registro("Porta TCP %u aberta", BCF_PORTA);
    }
    if (g_udp == INVALID_SOCKET) {
        g_udp = rede_udp_abrir(BCF_PORTA, 0);
        if (g_udp == INVALID_SOCKET && !avisou_udp++)
            registro("Não foi possível abrir a porta UDP %u da procura: tentando de novo", BCF_PORTA);
        else if (g_udp != INVALID_SOCKET && avisou_udp)
            registro("Porta UDP %u aberta", BCF_PORTA);
    }
    g_reabrir_em = rede_agora_ms() + REABRIR_MS;
}

/* Um pacote da procura: responde só para a origem, e só se ela for da rede interna. */
static void responder_procura(void)
{
    uint8_t p[128], r[PROCURA_RESPOSTA_MAX], n8[8];
    size_t tam = 0, nr;
    uint32_t ip = 0;
    uint16_t porta = 0;
    if (rede_udp_receber(g_udp, p, sizeof(p), &tam, &ip, &porta, 0) != 1 || tam == 0)
        return;
    if (!endereco_interno(ip) || porta == 0 || procura_pedido_ler(p, tam, n8) != BCF_OK)
        return;
    nr = procura_resposta_montar(r, n8, BCF_PORTA, g_ha_sessao != 0, g_nome_maquina);
    rede_udp_enviar(g_udp, ip, porta, r, nr);
}

/* Fecha devagar: avisa o fim (FIN) e descarta o que o outro lado ainda mandar por até meio segundo, para a última
 * resposta não se perder num RST. */
static void fechar_com_calma(SOCKET c)
{
    char lixo[256];
    uint64_t fim = rede_agora_ms() + 500u;
    shutdown(c, SD_SEND);
    for (;;) {
        uint64_t agora = rede_agora_ms();
        if (agora >= fim || rede_esperar_leitura(c, (uint32_t)(fim - agora)) != 1)
            break;
        if (recv(c, lixo, sizeof(lixo), 0) <= 0)
            break;
    }
    rede_fechar(c);
}

/* ======================== Conexão enquanto há sessão: "ocupada" ======================== */

typedef struct ocupada {
    SOCKET c;
    uint32_t ip;
} ocupada;

/* Linha curta: lê o OLÁ (até 10 s) e responde situação 4 (ou 3, versão diferente) sem atrasar a sessão ativa. */
static DWORD WINAPI atender_ocupada(void *p)
{
    ocupada o = *(ocupada *)p;
    sessao s;
    rede_canal canal;
    bcf_io io;
    char end[ENDERECO_TEXTO_MAX];
    int r;
    free(p);
    memset(&s, 0, sizeof(s));
    endereco_texto(o.ip, end);
    rede_canal_preparar(&canal, o.c, TEMPO_APERTO_MS, &io);
    rede_canal_prazo(&canal, PRAZO_ENTRADA_MS);
    r = sessao_agente_ler_ola(&s, &io);
    if (r == BCF_OK || r == BCF_ERRO_VERSAO) {
        int situacao = r == BCF_ERRO_VERSAO ? SITUACAO_VERSAO : SITUACAO_OCUPADA;
        sessao_agente_responder(&s, situacao, NULL, g_nome_maquina);
        registro("Conexão de %s recusada: %s", end, bcf_texto_situacao(situacao));
    }
    sessao_limpar(&s);
    fechar_com_calma(o.c);
    InterlockedDecrement(&g_ocupadas);
    return 0;
}

static void aceitar_ocupada(void)
{
    uint32_t ip = 0;
    uint16_t porta = 0;
    ocupada *o = NULL;
    HANDLE h;
    SOCKET c = rede_aceitar(g_escuta, &ip, &porta);
    if (c == INVALID_SOCKET)
        return;
    if (!endereco_interno(ip)) {
        rede_fechar(c);
        return;
    }
    if (InterlockedIncrement(&g_ocupadas) > OCUPADAS_MAX || (o = malloc(sizeof(*o))) == NULL) {
        InterlockedDecrement(&g_ocupadas);
        rede_fechar(c);
        return;
    }
    o->c = c;
    o->ip = ip;
    h = CreateThread(NULL, 64 * 1024, atender_ocupada, o, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!h) {
        free(o);
        rede_fechar(c);
        InterlockedDecrement(&g_ocupadas);
        return;
    }
    CloseHandle(h);
}

/* ======================== Sessão: mandar ======================== */

static int enviar(uint8_t *quadro, size_t n_texto)
{
    if (n_texto == 0)
        return 0;
    if (quadro_enviar(&S.s, quadro, n_texto) != BCF_OK) {
        S.motivo = "a conexão caiu";
        return -1;
    }
    return 0;
}

static int protocolo(void)
{
    S.motivo = "mensagem fora do protocolo";
    return -1;
}

static int enviar_resultado(uint32_t id, int situacao, const char *texto)
{
    uint8_t q[QUADRO_CABECALHO + MSG_TRANSF_RESULTADO_MAX];
    return enviar(q, msg_transf_resultado_montar(q + QUADRO_CABECALHO, id, situacao, texto));
}

/* ======================== Sessão: arquivos ======================== */

static void listas_arrumar(void)
{
    if (S.lista_enviando && !transf_enviador_ativo(&S.env)) {
        if (S.lista_enviando != S.lista_atual)
            lista_liberar(S.lista_enviando);
        S.lista_enviando = NULL;
        S.env_mais = 0;
    }
}

/* PEDIR_ARQUIVOS: o PC colou a nossa lista. */
static int atender_pedido(uint32_t geracao)
{
    uint8_t q[QUADRO_CABECALHO + MSG_TRANSF_CANCELAR_MAX];
    const char *texto;
    if (transf_enviador_ativo(&S.env)) {
        if (S.env.inicio.id == geracao)
            return 0;  /* já está mandando esta mesma lista */
        texto = "Já há uma cópia em andamento";
    } else if (S.lista_atual && S.lista_atual->geracao == geracao) {
        transf_fonte f;
        int r;
        fonte_preparar(&f, &S.fonte, S.lista_atual);
        r = transf_enviador_comecar(&S.env, &f, geracao, TRANSF_MOTIVO_COLAR, 0, 0, S.lista_atual->itens,
                                    S.lista_atual->n);
        if (r == BCF_OK) {
            S.lista_enviando = S.lista_atual;
            S.env_mais = 1;
            registro("Mandando ao PC os arquivos copiados: %lu item(ns), %lu KB", (unsigned long)S.lista_atual->n,
                     (unsigned long)((S.lista_atual->total + 1023u) / 1024u));
            return 0;
        }
        texto = "Não foi possível mandar os arquivos";
    } else {
        texto = "A lista de arquivos mudou";
    }
    return enviar(q, msg_transf_cancelar_montar(q + QUADRO_CABECALHO, geracao, texto));
}

static int enviar_pedaco(void)
{
    uint8_t *q;
    size_t n;
    if (transf_enviador_proxima(&S.env, &q, &n) != 1) {
        S.env_mais = 0;  /* mandou o fim: agora só espera TRANSF_RESULTADO */
        return 0;
    }
    if (S.env.erro_leitura) {
        S.env_mais = 0;
        registro("Cópia para o PC cancelada: erro ao ler um arquivo");
    }
    return enviar(q, n);
}

/* Transferência recebida terminou e foi conferida. */
static int terminou(uint32_t id)
{
    msg_transf_inicio ini = S.rec.inicio;
    wchar_t *pasta = disco_entregar(&S.disco);
    item_fila *it;
    if (ini.motivo == TRANSF_MOTIVO_COLAR) {
        int aceito = 0;
        if (S.colar_esperando && id == S.colar_geracao) {
            S.colar_esperando = 0;
            aceito = pasta && colar_concluir(id, 1, pasta);
        }
        if (!aceito && pasta)
            apagar_arvore(pasta);
        free(pasta);
        registro(aceito ? "Arquivos do PC recebidos para colar: %lu item(ns)"
                        : "Arquivos do PC chegaram depois de o colar ser cancelado: %lu item(ns) descartados",
                 (unsigned long)ini.quantidade);
        return enviar_resultado(id, aceito ? TRANSF_FEITO : TRANSF_CANCELADO,
                                aceito ? "Área de transferência" : "O colar foi cancelado");
    }
    /* Soltar: a principal escolhe a pasta pelo ponto, move e devolve o TRANSF_RESULTADO pela fila. */
    it = pasta ? item_novo(P_SOLTAR, S.num) : NULL;
    if (!it) {
        if (pasta)
            apagar_arvore(pasta);
        free(pasta);
        return enviar_resultado(id, TRANSF_ERRO_GRAVAR, "Erro ao gravar");
    }
    it->a = id;
    it->x = ini.x;
    it->y = ini.y;
    it->pasta = pasta;
    registro("Arquivos soltos recebidos do PC: %lu item(ns), %lu KB, no ponto (%u, %u)",
             (unsigned long)ini.quantidade, (unsigned long)((ini.total + 1023u) / 1024u), ini.x, ini.y);
    fila_para_principal(it);
    return 0;
}

static int tratar_receptor(transf_evento *ev)
{
    if (ev->n_resposta && enviar(ev->resposta, ev->n_resposta) != 0)
        return -1;
    switch (ev->tipo) {
    case TRANSF_EV_COMECOU:
        if (S.rec.inicio.motivo == TRANSF_MOTIVO_COLAR && !(S.colar_esperando && ev->id == S.colar_geracao)) {
            /* Ninguém pediu (ou o colar já foi cancelado): não grava nada. */
            transf_evento ev2;
            transf_receptor_cancelar(&S.rec, "Cópia não pedida", &ev2);
            return ev2.n_resposta ? enviar(ev2.resposta, ev2.n_resposta) : 0;
        }
        break;
    case TRANSF_EV_TERMINOU:
        return terminou(ev->id);
    case TRANSF_EV_FALHOU:
    case TRANSF_EV_CANCELADA:
        if (ev->tipo == TRANSF_EV_FALHOU)
            registro("Transferência %lu do PC recusada: %s", (unsigned long)ev->id, ev->texto);
        if (S.colar_esperando && ev->id == S.colar_geracao) {
            S.colar_esperando = 0;
            colar_concluir(ev->id, 0, NULL);
        }
        break;
    default:
        break;
    }
    return 0;
}

static int tratar_enviador(const transf_evento *ev)
{
    if (ev->tipo == TRANSF_EV_TERMINOU)
        registro("Arquivos mandados ao PC: %s %s", bcf_texto_transf(ev->situacao), ev->texto);
    else if (ev->tipo == TRANSF_EV_CANCELADA)
        registro("Cópia para o PC cancelada pelo PC: %s", ev->texto);
    if (ev->tipo != TRANSF_EV_NADA)
        S.env_mais = 0;
    return 0;
}

/* ======================== Sessão: receber ======================== */

static int receber_mensagem(void)
{
    static msg_area_arquivos lista;  /* 1 KB: fora da pilha */
    const uint8_t *t;
    size_t n;
    item_fila *it;
    transf_evento ev, ev2;
    int r = quadro_receber(&S.s, QUADRO_TEXTO_MAX, &t, &n);
    if (r != BCF_OK) {
        S.motivo = r == BCF_ERRO_REDE ? "a conexão caiu" : "mensagem fora do protocolo";
        return -1;
    }
    S.ultimo = rede_agora_ms();
    switch (t[0]) {
    case MSG_PEDIR_TELA: {
        int inteira;
        if (msg_pedir_tela_ler(t, n, &inteira) != BCF_OK)
            return protocolo();
        if (inteira)
            tela_pedir_inteira(&S.te);
        if (!S.pedido) {
            S.pedido = 1;
            S.pedido_desde = S.ultimo;
        }
        return 0;
    }
    case MSG_MOUSE: {
        msg_mouse m;
        if (msg_mouse_ler(t, n, &m) != BCF_OK)
            return protocolo();
        entrada_mouse(&S.ent, &m);
        return 0;
    }
    case MSG_TECLA: {
        msg_tecla k;
        if (msg_tecla_ler(t, n, &k) != BCF_OK)
            return protocolo();
        entrada_tecla(&S.ent, &k);
        return 0;
    }
    case MSG_CTRL_ALT_DEL:
        entrada_sas();
        return 0;
    case MSG_TCHAU:
        S.motivo = "o PC desconectou";
        return -1;
    case MSG_AREA_TEXTO: {
        const char *texto;
        size_t nt;
        r = msg_area_texto_ler(t, n, &texto, &nt);
        if (r == BCF_ERRO_LIMITE)
            return 0;
        if (r != BCF_OK)
            return protocolo();
        it = item_novo(P_TEXTO, S.num);
        if (it && (it->dados = malloc(nt ? nt : 1)) != NULL) {
            memcpy(it->dados, texto, nt);
            it->n = nt;
            fila_para_principal(it);
        } else {
            item_liberar(it);
        }
        return 0;
    }
    case MSG_AREA_ARQUIVOS:
        r = msg_area_arquivos_ler(t, n, &lista);
        if (r == BCF_ERRO_LIMITE || r == BCF_ERRO_CAMINHO) {
            registro("Lista de arquivos do PC ignorada: %s", bcf_texto_erro(r));
            return 0;
        }
        if (r != BCF_OK)
            return protocolo();
        it = item_novo(P_ARQUIVOS, S.num);
        if (it) {
            it->a = lista.geracao;
            it->b = lista.quantidade;
            fila_para_principal(it);
        }
        registro("PC copiou arquivos: %lu item(ns), %lu KB (geração %lu)", (unsigned long)lista.quantidade,
                 (unsigned long)((lista.total + 1023u) / 1024u), (unsigned long)lista.geracao);
        return 0;
    case MSG_PEDIR_ARQUIVOS: {
        uint32_t g;
        if (msg_pedir_arquivos_ler(t, n, &g) != BCF_OK)
            return protocolo();
        return atender_pedido(g);
    }
    case MSG_TRANSF_INICIO:
    case MSG_TRANSF_ITEM:
    case MSG_TRANSF_DADOS:
    case MSG_TRANSF_FIM:
        if (transf_receptor_mensagem(&S.rec, t, n, &ev) != BCF_OK)
            return protocolo();
        return tratar_receptor(&ev);
    case MSG_TRANSF_CANCELAR:
        /* Vale para os dois lados: o que recebemos e o que mandamos (cada um confere o id). */
        if (transf_receptor_mensagem(&S.rec, t, n, &ev) != BCF_OK)
            return protocolo();
        if (tratar_receptor(&ev) != 0)
            return -1;
        if (transf_enviador_mensagem(&S.env, t, n, &ev2) != BCF_OK)
            return protocolo();
        return tratar_enviador(&ev2);
    case MSG_TRANSF_RESULTADO:
        if (transf_enviador_mensagem(&S.env, t, n, &ev2) != BCF_OK)
            return protocolo();
        return tratar_enviador(&ev2);
    default:
        return 0;  /* tipo desconhecido: ignora (compatibilidade futura) */
    }
}

/* ======================== Sessão: tela ======================== */

static int tela_tentar(void)
{
    uint64_t agora = rede_agora_ms();
    uint8_t *q;
    size_t nq;
    int r;
    if (agora < S.proxima_captura)
        return 0;
    S.proxima_captura = agora + CAPTURA_INTERVALO_MS;
    r = captura_fazer(&S.cap);
    if (r == BCF_OK) {
        int nr = tela_comparar(&S.te, S.cap.bits, S.cap.largura, S.cap.altura);
        if (S.captura_falhando) {
            S.captura_falhando = 0;
            registro("Captura da tela voltou a funcionar");
        }
        if (nr == 0 && agora - S.pedido_desde < TELA_ESPERA_MS)
            return 0;  /* nada mudou ainda: tenta de novo daqui a 100 ms */
        if (nr >= 0) {
            r = tela_codificar_retangulos(&S.te, S.cap.bits, TELA_LIMITE_PADRAO, &q, &nq, NULL);
            if (r == BCF_OK) {
                S.pedido = 0;
                return enviar(q, nq);
            }
        }
        registro("Tela: faltou memória para comparar ou codificar");
    } else if (!S.captura_falhando) {
        S.captura_falhando = 1;
        registro("Captura da tela falhou (tela de bloqueio ou UAC?): tentando de novo");
    }
    /* Captura falhou: depois de 1 s responde TELA vazia (com o último tamanho), para o PC pedir de novo. */
    if (agora - S.pedido_desde >= TELA_ESPERA_MS) {
        uint8_t v[QUADRO_CABECALHO + MSG_TELA_CABECALHO];
        uint16_t l = S.te.largura, a = S.te.altura;
        if (!l || !a)
            tela_tamanho(&l, &a);
        S.pedido = 0;
        return enviar(v, msg_tela_vazia_montar(v + QUADRO_CABECALHO, l, a));
    }
    return 0;
}

/* ======================== Sessão: fila da principal ======================== */

/* Item que não pertence à sessão atual: descarta (e avisa o colar que esperava). */
static void descartar(item_fila *it)
{
    if (it->tipo == R_PEDIR)
        colar_concluir(it->a, 0, NULL);
    item_liberar(it);
}

static int processar_fila_sessao(void)
{
    item_fila *it;
    int r = 0;
    while (r == 0 && (it = fila_rede_tirar()) != NULL) {
        if (it->sessao != S.num) {
            descartar(it);
            continue;
        }
        switch (it->tipo) {
        case R_ENVIAR:
            if (it->dados)
                r = enviar(it->dados, it->n);
            break;
        case R_LISTA:
            if (S.lista_atual && S.lista_atual != S.lista_enviando)
                lista_liberar(S.lista_atual);
            S.lista_atual = it->lista;
            it->lista = NULL;
            if (it->dados)
                r = enviar(it->dados, it->n);
            break;
        case R_PEDIR: {
            uint8_t q[QUADRO_CABECALHO + MSG_PEDIR_ARQUIVOS_TAM];
            if (S.colar_esperando && S.colar_geracao != it->a)
                colar_concluir(S.colar_geracao, 0, NULL);
            S.colar_esperando = 1;
            S.colar_geracao = it->a;
            r = enviar(q, msg_pedir_arquivos_montar(q + QUADRO_CABECALHO, it->a));
            break;
        }
        case R_DESISTIR_COLAR:
            if (S.colar_esperando && S.colar_geracao == it->a)
                S.colar_esperando = 0;
            if (S.rec.ativo && S.rec.inicio.id == it->a && S.rec.inicio.motivo == TRANSF_MOTIVO_COLAR) {
                transf_evento ev;
                transf_receptor_cancelar(&S.rec, "Tempo esgotado", &ev);
                if (ev.n_resposta)
                    r = enviar(ev.resposta, ev.n_resposta);
            }
            break;
        case R_RESULTADO:
            r = enviar_resultado(it->a, (int)it->b, it->texto);
            break;
        default:
            break;
        }
        item_liberar(it);
    }
    return r;
}

static void processar_fila_parado(void)
{
    item_fila *it;
    while ((it = fila_rede_tirar()) != NULL)
        descartar(it);
}

/* ======================== Sessão: laço ======================== */

static uint32_t calcular_espera(void)
{
    uint64_t agora = rede_agora_ms(), ate = S.ultimo + SESSAO_OCIOSA_MS;
    uint32_t espera = ate > agora ? (uint32_t)(ate - agora) + 1u : 0;
    if (S.env_mais)
        return 0;  /* mandando arquivos: só olha se chegou algo e segue */
    if (S.pedido) {
        uint32_t ate_captura = S.proxima_captura > agora ? (uint32_t)(S.proxima_captura - agora) : 0;
        if (ate_captura < espera)
            espera = ate_captura;
    }
    if (fila_acorda_soquete() == INVALID_SOCKET && espera > 50)
        espera = 50;
    return espera;
}

static void sessao_encerrar(void)
{
    char end[ENDERECO_TEXTO_MAX];
    item_fila *it;
    endereco_texto(S.ip, end);
    transf_receptor_encerrar(&S.rec);  /* apaga o que estava recebendo */
    transf_enviador_liberar(&S.env);
    if (S.colar_esperando)
        colar_concluir(S.colar_geracao, 0, NULL);
    S.colar_esperando = 0;
    if (S.lista_enviando && S.lista_enviando != S.lista_atual)
        lista_liberar(S.lista_enviando);
    lista_liberar(S.lista_atual);
    S.lista_atual = S.lista_enviando = NULL;
    entrada_soltar_tudo(&S.ent);
    tela_estado_liberar(&S.te);  /* parado, não guarda imagens */
    captura_liberar(&S.cap);
    sessao_limpar(&S.s);
    rede_fechar(S.c);
    S.c = INVALID_SOCKET;
    InterlockedExchange(&g_ha_sessao, 0);
    it = item_novo(P_ACABOU, S.num);
    fila_para_principal(it);
    registro("Fim da sessão %lu com %s: %s", (unsigned long)S.num, end, S.motivo ? S.motivo : "?");
}

static void sessao_rodar(void)
{
    uint8_t q[QUADRO_CABECALHO + MSG_BEM_VINDO_MAX];
    msg_bem_vindo bv;
    char end[ENDERECO_TEXTO_MAX];
    item_fila *it;

    S.num = ++g_ultima_sessao;
    if (S.num == 0)
        S.num = ++g_ultima_sessao;
    S.motivo = NULL;
    tela_estado_iniciar(&S.te);
    captura_iniciar(&S.cap);
    entrada_iniciar(&S.ent);
    disco_preparar(&S.disco_fn, &S.disco, S.num);
    transf_receptor_iniciar(&S.rec, &S.disco_fn, 1);
    transf_enviador_iniciar(&S.env);
    S.fonte.h = INVALID_HANDLE_VALUE;

    memset(&bv, 0, sizeof(bv));
    tela_tamanho(&bv.largura, &bv.altura);
    bv.flags = BEM_VINDO_ACEITA_ENTRADA;
    strcpy(bv.versao, AGENTE_VERSAO);
    InterlockedExchange(&g_ha_sessao, 1);
    endereco_texto(S.ip, end);
    registro("Entrou: %s (sessão %lu, tela %ux%u)", end, (unsigned long)S.num, bv.largura, bv.altura);
    it = item_novo(P_COMECOU, S.num);
    fila_para_principal(it);
    S.ultimo = rede_agora_ms();
    if (enviar(q, msg_bem_vindo_montar(q + QUADRO_CABECALHO, &bv)) != 0) {
        sessao_encerrar();
        return;
    }

    for (;;) {
        SOCKET socks[4];
        int prontos[4], r;
        socks[0] = S.c;
        socks[1] = g_escuta;
        socks[2] = g_udp;
        socks[3] = fila_acorda_soquete();
        r = rede_esperar(socks, 4, calcular_espera(), prontos);
        if (g_parar) {
            S.motivo = "o agente vai fechar";
            break;
        }
        if (r < 0) {
            S.motivo = "erro ao esperar a rede";
            break;
        }
        if (prontos[3])
            fila_acorda_drenar();
        if (processar_fila_sessao() != 0)
            break;
        if (prontos[2])
            responder_procura();
        if (prontos[1])
            aceitar_ocupada();
        if (prontos[0] && receber_mensagem() != 0)
            break;
        if (S.pedido && tela_tentar() != 0)
            break;
        if (S.env_mais && enviar_pedaco() != 0)
            break;
        listas_arrumar();
        if (rede_agora_ms() - S.ultimo > SESSAO_OCIOSA_MS) {
            S.motivo = "60 s sem mensagens do PC";
            break;
        }
    }
    sessao_encerrar();
}

/* ======================== Conexão nova (sem sessão) ======================== */

static void atender_conexao(SOCKET c, uint32_t ip)
{
    senha_dados sd;
    char end[ENDERECO_TEXTO_MAX];
    int r, situacao;

    memset(&S, 0, sizeof(S));
    S.c = c;
    S.ip = ip;
    endereco_texto(ip, end);
    registro("Conexão de %s", end);
    rede_canal_preparar(&S.canal, c, TEMPO_APERTO_MS, &S.io);
    rede_canal_prazo(&S.canal, PRAZO_ENTRADA_MS);

    r = sessao_agente_ler_ola(&S.s, &S.io);
    if (r != BCF_OK && r != BCF_ERRO_VERSAO) {
        registro("Conexão de %s fechada: não mandou um OLÁ válido", end);
        goto fechar;
    }
    memset(&sd, 0, sizeof(sd));
    if (r == BCF_ERRO_VERSAO)
        situacao = SITUACAO_VERSAO;
    else if (tentativas_bloqueado(&g_tentativas, rede_agora_ms()))
        situacao = SITUACAO_TENTATIVAS;
    else if (senha_ler(g_caminho_senha, &sd) != BCF_OK)  /* relida a cada conexão */
        situacao = SITUACAO_SEM_SENHA;
    else
        situacao = SITUACAO_PODE_ENTRAR;
    r = sessao_agente_responder(&S.s, situacao, situacao == SITUACAO_PODE_ENTRAR ? &sd : NULL, g_nome_maquina);
    senha_apagar(&sd);
    if (r != BCF_OK || situacao != SITUACAO_PODE_ENTRAR) {
        if (situacao != SITUACAO_PODE_ENTRAR)
            registro("Conexão de %s recusada: %s", end, bcf_texto_situacao(situacao));
        goto fechar_calma;
    }

    r = sessao_agente_conferir_entrada(&S.s);
    if (r == BCF_ERRO_SENHA) {
        tentativas_falhou(&g_tentativas, rede_agora_ms());
        registro("Senha errada de %s", end);
        Sleep(1000);  /* espera 1 s antes de responder (PROTOCOLO.md, Entrada) */
        sessao_agente_recusar(&S.s);
        goto fechar_calma;
    }
    if (r != BCF_OK) {
        registro("Conexão de %s fechada durante a entrada: %s", end, bcf_texto_erro(r));
        goto fechar;
    }
    rede_canal_prazo(&S.canal, 0);
    S.canal.tempo_ms = TEMPO_SESSAO_MS;
    sessao_rodar();  /* fecha tudo no fim */
    return;

fechar_calma:
    sessao_limpar(&S.s);
    fechar_com_calma(c);
    return;
fechar:
    sessao_limpar(&S.s);
    rede_fechar(c);
}

/* ======================== Linha da rede ======================== */

DWORD WINAPI rede_linha(void *parametro)
{
    uint16_t base = 0;
    (void)parametro;
    tentativas_iniciar(&g_tentativas);
    /* Números de sessão começam num ponto aleatório: as pastas %TEMP%\BCFViewer\<sessão>-<id> de uma execução
     * anterior (ainda no CF_HDROP de algum colar) quase nunca coincidem. */
    if (aleatorio(&base, sizeof(base)) != BCF_OK)
        base = (uint16_t)GetTickCount();
    g_ultima_sessao = base;
    abrir_portas();

    while (!g_parar) {
        SOCKET socks[3];
        int prontos[3], r;
        uint32_t espera = INFINITE;
        socks[0] = g_escuta;
        socks[1] = g_udp;
        socks[2] = fila_acorda_soquete();
        if (g_escuta == INVALID_SOCKET || g_udp == INVALID_SOCKET) {
            uint64_t agora = rede_agora_ms();
            espera = g_reabrir_em > agora ? (uint32_t)(g_reabrir_em - agora) : 0;
        }
        if (socks[2] == INVALID_SOCKET && espera > 50)
            espera = 50;
        r = rede_esperar(socks, 3, espera, prontos);
        if (g_parar)
            break;
        if (r < 0) {
            /* Não deveria acontecer com soquetes válidos; evita girar sem parar. */
            Sleep(200);
            continue;
        }
        if (prontos[2])
            fila_acorda_drenar();
        processar_fila_parado();
        if (prontos[1])
            responder_procura();
        if (prontos[0]) {
            uint32_t ip = 0;
            uint16_t porta = 0;
            SOCKET c = rede_aceitar(g_escuta, &ip, &porta);
            if (c != INVALID_SOCKET) {
                if (endereco_interno(ip)) {
                    atender_conexao(c, ip);
                } else {
                    char end[ENDERECO_TEXTO_MAX];
                    endereco_texto(ip, end);
                    registro("Conexão de %s fechada: fora da rede interna", end);
                    rede_fechar(c);
                }
            }
        }
        if ((g_escuta == INVALID_SOCKET || g_udp == INVALID_SOCKET) && rede_agora_ms() >= g_reabrir_em)
            abrir_portas();
    }
    rede_fechar(g_escuta);
    rede_fechar(g_udp);
    g_escuta = g_udp = INVALID_SOCKET;
    return 0;
}
