/*
 * rede.c - linha de execução da rede do agente (PROTOCOLO.md: sessão TCP, procura UDP, tela, mouse e teclado,
 * seção 6 do lado do agente) e as linhas curtas do aperto de mão.
 *
 * A linha da rede espera sempre em select (rede_esperar): parada, só a escuta TCP, o UDP da procura e o soquete de
 * acordar, sem tempo limite (não gasta processador). Com sessão, também o soquete da sessão, com o tempo até a
 * próxima captura (enquanto há PEDIR_TELA esperando: a cada 100 ms, ou a cada 250 ms com a tela parada há 2 s) ou
 * até os 20 s sem mensagens. Ela nunca fala com uma conexão nova: aceita e passa para uma linha curta do aperto de
 * mão (OLÁ, DESAFIO, ENTRAR; até 10 s), e assim continua respondendo à procura e à sessão enquanto isso.
 * Só esta linha manda quadros da sessão; a principal pede pela fila (fila.c).
 *
 * Uma sessão por vez: g_ha_sessao vai de 0 a 1 só por InterlockedCompareExchange, na linha do aperto de mão, depois
 * do ENTRAR certo e antes do BEM-VINDO (quem perde a disputa fecha); volta a 0 no fim da sessão, nesta linha.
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
#include "../terceiros/monocypher/monocypher.h"

#define TEMPO_APERTO_MS      5000u    /* aperto de mão: tempo máximo sem progresso */
#define TEMPO_SESSAO_MS      15000u   /* sessão: tempo máximo sem progresso ao mandar ou receber um quadro */
#define PRAZO_ENTRADA_MS     10000u   /* aperto de mão + entrada */
#define SESSAO_OCIOSA_MS     20000u   /* sem mensagem do PC (que pede tela ao menos 1 vez por segundo): fecha */
#define CAPTURA_INTERVALO_MS 100u     /* tela mudando: no máximo 10 capturas por segundo */
#define CAPTURA_PARADA_MS    250u     /* tela parada (sem mudança, mouse nem tecla) há TELA_PARADA_MS: 4 por segundo */
#define TELA_PARADA_MS       2000u
#define TELA_ESPERA_MS       1000u    /* PEDIR_TELA 0: responde em até 1 s (vazia se nada mudou) */
#define APERTOS_MAX          4        /* apertos de mão ao mesmo tempo (e só 1 por endereço) */
#define APERTO_PILHA         (128u * 1024u)  /* pilha reservada de cada linha do aperto de mão */
#define REABRIR_MS           10000u   /* porta que não abriu: tenta de novo */

#define AVISO_TELA_SUMIU  "Tela bloqueada ou pergunta do Windows (UAC): use o UltraVNC"
#define AVISO_TELA_VOLTOU "A tela da máquina voltou a aparecer"

/* Estado da sessão (uma por vez; só esta linha mexe). */
typedef struct sessao_agente {
    sessao s;
    rede_canal canal;               /* s.io.ctx = &canal */
    SOCKET c;
    uint32_t ip;
    uint32_t num;                   /* número da sessão no processo */
    uint64_t ultimo;                /* hora da última mensagem do PC (ou da última TELA que acabou de sair) */
    const char *motivo;             /* por que a sessão acabou (registro) */
    /* tela */
    tela_estado te;
    captura cap;
    int pedido;                     /* há PEDIR_TELA esperando resposta */
    int captura_falhando;           /* a última captura falhou (e o PC já recebeu o AVISO) */
    uint64_t pedido_desde;
    uint64_t ultima_captura;        /* hora da última tentativa de captura */
    uint64_t ultima_mudanca;        /* hora da última mudança na tela, MOUSE ou TECLA */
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
static volatile LONG g_ha_sessao;   /* 1 = há uma sessão (ou uma acabou de entrar e vai começar) */
static uint32_t g_ultima_sessao;
static uint64_t g_reabrir_em;

/* Sob g_trava (linha da rede e linhas do aperto de mão): tentativas erradas e endereços com aperto em andamento. */
static CRITICAL_SECTION g_trava;
static tentativas g_tentativas;
static uint32_t g_apertos[APERTOS_MAX];
static int g_n_apertos;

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

/* ======================== Aperto de mão (linhas curtas) ======================== */

void conexao_liberar(conexao *cx)
{
    if (!cx)
        return;
    sessao_limpar(&cx->s);
    rede_fechar(cx->c);
    crypto_wipe(cx, sizeof(*cx));
    free(cx);
}

/* O aperto de mão deste endereço acabou: libera o lugar dele. */
static void aperto_acabou(uint32_t ip)
{
    EnterCriticalSection(&g_trava);
    for (int i = 0; i < g_n_apertos; i++) {
        if (g_apertos[i] == ip) {
            g_apertos[i] = g_apertos[--g_n_apertos];
            break;
        }
    }
    LeaveCriticalSection(&g_trava);
}

/*
 * Situação a responder ao OLÁ. Com SITUACAO_PODE_ENTRAR, *sd tem a senha (apague depois) e a tentativa JÁ FOI
 * RESERVADA (contada como errada na hora *hora), na mesma trava que conferiu o bloqueio: assim, várias conexões em
 * paralelo nunca têm mais chances do que o limite deixa. Ela só fica contada se chegar um primeiro quadro que não
 * é o ENTRAR certo; em todos os outros casos (entrou, ou fechou sem testar senha nenhuma) é desfeita.
 */
static int decidir(int versao_outra, senha_dados *sd, uint64_t *hora)
{
    int situacao, tem_senha;
    if (versao_outra)
        return SITUACAO_VERSAO;
    if (g_ha_sessao)
        return SITUACAO_OCUPADA;
    tem_senha = senha_ler(g_caminho_senha, sd) == BCF_OK;  /* relida a cada conexão */
    EnterCriticalSection(&g_trava);
    *hora = rede_agora_ms();
    if (tentativas_bloqueado(&g_tentativas, *hora)) {
        situacao = SITUACAO_TENTATIVAS;
    } else if (!tem_senha) {
        situacao = SITUACAO_SEM_SENHA;
    } else {
        tentativas_falhou(&g_tentativas, *hora);
        situacao = SITUACAO_PODE_ENTRAR;
    }
    LeaveCriticalSection(&g_trava);
    if (situacao != SITUACAO_PODE_ENTRAR)
        senha_apagar(sd);
    return situacao;
}

/* Linha curta de uma conexão nova: OLÁ, DESAFIO e ENTRAR (até 10 s). Entrou: passa a conexão à linha da rede. */
static DWORD WINAPI aperto_linha(void *p)
{
    conexao *cx = p;
    senha_dados sd;
    char end[ENDERECO_TEXTO_MAX];
    uint32_t ip = cx->ip;
    uint64_t hora = 0;
    item_fila *it;
    int r, situacao;

    memset(&sd, 0, sizeof(sd));
    endereco_texto(ip, end);
    rede_canal_preparar(&cx->canal, cx->c, TEMPO_APERTO_MS, &cx->io);
    rede_canal_prazo(&cx->canal, PRAZO_ENTRADA_MS);

    r = sessao_agente_ler_ola(&cx->s, &cx->io);
    if (r != BCF_OK && r != BCF_ERRO_VERSAO) {
        registro("Conexão de %s fechada: não mandou um OLÁ válido", end);
        goto fechar;
    }
    situacao = decidir(r == BCF_ERRO_VERSAO, &sd, &hora);
    r = sessao_agente_responder(&cx->s, situacao, situacao == SITUACAO_PODE_ENTRAR ? &sd : NULL, g_nome_maquina);
    senha_apagar(&sd);
    if (situacao != SITUACAO_PODE_ENTRAR) {
        registro("Conexão de %s recusada: %s", end, bcf_texto_situacao(situacao));
        goto fechar_calma;
    }
    if (r != BCF_OK) {
        registro("Conexão de %s fechada no DESAFIO: %s", end, bcf_texto_erro(r));
    } else {
        r = sessao_agente_conferir_entrada(&cx->s);
        if (r == BCF_ERRO_SENHA) {
            /* Chegou um primeiro quadro inteiro e ele não é o ENTRAR certo: foi um palpite de senha, fica contado. */
            registro("Senha errada de %s", end);
            Sleep(1000);  /* espera 1 s antes de responder (PROTOCOLO.md, Entrada) */
            sessao_agente_recusar(&cx->s);
            goto fechar_calma;
        }
        if (r != BCF_OK)
            registro("Conexão de %s fechada sem tentar a senha: %s", end, bcf_texto_erro(r));
    }
    /* Entrou, ou fechou (ou estourou o tempo, ou mandou um tamanho fora) sem nenhum quadro para decifrar: nenhuma
     * senha foi testada e a tentativa reservada em decidir() volta. O PC fecha assim, sem ENTRAR, quando a senha
     * lembrada não serve para o sal desta máquina: isso não pode levar ao bloqueio. */
    EnterCriticalSection(&g_trava);
    tentativas_desfazer(&g_tentativas, hora);
    LeaveCriticalSection(&g_trava);
    if (r != BCF_OK)
        goto fechar;
    /* Uma sessão por vez: a disputa é aqui, antes do BEM-VINDO; quem perde (outra entrou no mesmo instante) fecha. */
    if (g_parar) {
        registro("Conexão de %s fechada: o agente vai fechar", end);
        goto fechar;
    }
    if (InterlockedCompareExchange(&g_ha_sessao, 1, 0) != 0) {
        registro("Conexão de %s fechada: outra sessão começou no mesmo instante", end);
        goto fechar;
    }
    it = item_novo(R_SESSAO, 0);
    if (!it) {
        InterlockedExchange(&g_ha_sessao, 0);
        registro("Conexão de %s fechada: faltou memória", end);
        goto fechar;
    }
    rede_canal_prazo(&cx->canal, 0);
    cx->canal.tempo_ms = TEMPO_SESSAO_MS;
    it->conexao = cx;
    aperto_acabou(ip);
    fila_para_rede(it);  /* daqui em diante a conexão (soquete e chaves) é da linha da rede */
    return 0;

fechar_calma:
    sessao_limpar(&cx->s);
    fechar_com_calma(cx->c);
    cx->c = INVALID_SOCKET;
fechar:
    conexao_liberar(cx);
    aperto_acabou(ip);
    return 0;
}

/* Conexão TCP nova (com ou sem sessão): vai para uma linha curta do aperto de mão. Fora da rede interna, com 4
 * apertos em andamento ou já com um deste endereço: fecha na hora (sem registro, que uma enxurrada não o encha). */
static void aceitar(void)
{
    uint32_t ip = 0;
    uint16_t porta = 0;
    conexao *cx;
    HANDLE h;
    int livre;
    SOCKET c = rede_aceitar(g_escuta, &ip, &porta);
    if (c == INVALID_SOCKET)
        return;
    if (!endereco_interno(ip)) {
        char end[ENDERECO_TEXTO_MAX];
        endereco_texto(ip, end);
        registro("Conexão de %s fechada: fora da rede interna", end);
        rede_fechar(c);
        return;
    }
    EnterCriticalSection(&g_trava);
    livre = g_n_apertos < APERTOS_MAX;
    for (int i = 0; livre && i < g_n_apertos; i++)
        livre = g_apertos[i] != ip;
    if (livre)
        g_apertos[g_n_apertos++] = ip;
    LeaveCriticalSection(&g_trava);
    if (!livre) {
        rede_fechar(c);
        return;
    }
    cx = calloc(1, sizeof(*cx));
    if (cx) {
        cx->c = c;
        cx->ip = ip;
        h = CreateThread(NULL, APERTO_PILHA, aperto_linha, cx, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (h) {
            CloseHandle(h);
            return;
        }
        free(cx);
    }
    rede_fechar(c);
    aperto_acabou(ip);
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
        S.ultima_mudanca = S.ultimo;  /* a tela deve mudar: volta a capturar a cada 100 ms */
        return 0;
    }
    case MSG_TECLA: {
        msg_tecla k;
        if (msg_tecla_ler(t, n, &k) != BCF_OK)
            return protocolo();
        entrada_tecla(&S.ent, &k);
        S.ultima_mudanca = S.ultimo;
        return 0;
    }
    case MSG_CTRL_ALT_DEL:
        entrada_gerenciador();  /* abre o Gerenciador de Tarefas (SendSAS não funciona fora de um serviço) */
        S.ultima_mudanca = S.ultimo;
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

/* Hora da próxima captura: 100 ms depois da última, ou 250 ms com a tela parada (sem mudança, MOUSE nem TECLA) há
 * 2 s, para a tela parada não custar 10 capturas por segundo. */
static uint64_t proxima_captura(uint64_t agora)
{
    uint32_t intervalo = agora - S.ultima_mudanca >= TELA_PARADA_MS ? CAPTURA_PARADA_MS : CAPTURA_INTERVALO_MS;
    return S.ultima_captura + intervalo;
}

static int mandar_aviso(const char *texto)
{
    uint8_t q[QUADRO_CABECALHO + MSG_AVISO_MAX];
    return enviar(q, msg_aviso_montar(q + QUADRO_CABECALHO, texto));
}

static int tela_tentar(void)
{
    uint64_t agora = rede_agora_ms();
    uint8_t *q;
    size_t nq;
    int r;
    if (agora < proxima_captura(agora))
        return 0;
    S.ultima_captura = agora;
    r = captura_fazer(&S.cap);
    if (r == BCF_OK) {
        int nr = tela_comparar(&S.te, S.cap.bits, S.cap.largura, S.cap.altura);
        if (S.captura_falhando) {
            S.captura_falhando = 0;
            registro("Captura da tela voltou a funcionar");
            if (mandar_aviso(AVISO_TELA_VOLTOU) != 0)
                return -1;
        }
        if (nr > 0)
            S.ultima_mudanca = agora;
        if (nr == 0 && agora - S.pedido_desde < TELA_ESPERA_MS)
            return 0;  /* nada mudou ainda: tenta de novo na próxima captura */
        if (nr >= 0) {
            r = tela_codificar_retangulos(&S.te, S.cap.bits, TELA_LIMITE_PADRAO, &q, &nq, NULL);
            if (r == BCF_OK) {
                S.pedido = 0;
                if (enviar(q, nq) != 0)
                    return -1;
                /* Uma TELA grande numa rede lenta pode levar segundos para sair, e o PC só pede a próxima depois de
                 * recebê-la: o tempo sem mensagens dele conta a partir daqui. */
                S.ultimo = rede_agora_ms();
                return 0;
            }
        }
        registro("Tela: faltou memória para comparar ou codificar");
    } else if (!S.captura_falhando) {
        /* Tela de bloqueio ou pergunta do UAC (área de trabalho segura): o PC ficaria com a imagem parada sem saber
         * por quê. Avisa uma vez; quando voltar, avisa de novo. */
        S.captura_falhando = 1;
        registro("Captura da tela falhou (tela de bloqueio ou UAC?): tentando de novo");
        if (mandar_aviso(AVISO_TELA_SUMIU) != 0)
            return -1;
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
        /* De outra sessão (inclusive um R_SESSAO, que não chega com sessão ativa: g_ha_sessao já era 1). */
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

/* Sem sessão: descarta o que for de sessões passadas e devolve a conexão que acabou de entrar (R_SESSAO), se houver.
 * O resto da fila fica para depois. */
static item_fila *processar_fila_parado(void)
{
    item_fila *it;
    while ((it = fila_rede_tirar()) != NULL) {
        if (it->tipo == R_SESSAO)
            return it;
        descartar(it);
    }
    return NULL;
}

/* ======================== Sessão: laço ======================== */

static uint32_t calcular_espera(void)
{
    uint64_t agora = rede_agora_ms(), ate = S.ultimo + SESSAO_OCIOSA_MS;
    uint32_t espera = ate > agora ? (uint32_t)(ate - agora) + 1u : 0;
    if (S.env_mais)
        return 0;  /* mandando arquivos: só olha se chegou algo e segue */
    if (S.pedido) {
        uint64_t prox = proxima_captura(agora);
        uint32_t ate_captura = prox > agora ? (uint32_t)(prox - agora) : 0;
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
    it = item_novo(P_ACABOU, S.num);
    fila_para_principal(it);
    registro("Fim da sessão %lu com %s: %s", (unsigned long)S.num, end, S.motivo ? S.motivo : "?");
    /* Por último: a partir daqui uma linha do aperto de mão pode conquistar a sessão e mandar outro R_SESSAO, que
     * esta linha pega já parada. */
    InterlockedExchange(&g_ha_sessao, 0);
}

/* Sessão de uma conexão que entrou (vinda de uma linha do aperto de mão, com g_ha_sessao já em 1). Manda o
 * BEM-VINDO, roda até acabar e fecha tudo. 'cx' é liberada aqui. */
static void sessao_rodar(conexao *cx)
{
    uint8_t q[QUADRO_CABECALHO + MSG_BEM_VINDO_MAX];
    msg_bem_vindo bv;
    char end[ENDERECO_TEXTO_MAX];
    item_fila *it;

    memset(&S, 0, sizeof(S));
    S.c = cx->c;
    S.ip = cx->ip;
    S.canal = cx->canal;
    S.s = cx->s;                  /* chaves, contadores e o buffer (malloc) passam a ser de S */
    S.s.io.ctx = &S.canal;        /* o canal mudou de lugar */
    crypto_wipe(cx, sizeof(*cx));
    free(cx);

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
    endereco_texto(S.ip, end);
    registro("Entrou: %s (sessão %lu, tela %ux%u)", end, (unsigned long)S.num, bv.largura, bv.altura);
    it = item_novo(P_COMECOU, S.num);
    fila_para_principal(it);
    S.ultimo = S.ultima_mudanca = rede_agora_ms();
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
            aceitar();  /* uma linha do aperto de mão responde "ocupada" */
        if (prontos[0] && receber_mensagem() != 0)
            break;
        if (S.pedido && tela_tentar() != 0)
            break;
        if (S.env_mais && enviar_pedaco() != 0)
            break;
        listas_arrumar();
        if (rede_agora_ms() - S.ultimo > SESSAO_OCIOSA_MS) {
            S.motivo = "20 s sem mensagens do PC";
            break;
        }
    }
    sessao_encerrar();
}

/* ======================== Linha da rede ======================== */

DWORD WINAPI rede_linha(void *parametro)
{
    uint16_t base = 0;
    item_fila *it;
    (void)parametro;
    InitializeCriticalSection(&g_trava);  /* antes de qualquer linha do aperto de mão; nunca é apagada */
    tentativas_iniciar(&g_tentativas);
    /* Números de sessão começam num ponto aleatório: as pastas <pasta do agente>\temp\<sessão>-<id> de uma execução
     * anterior (ainda no CF_HDROP de algum colar) quase nunca coincidem. */
    if (aleatorio(&base, sizeof(base)) != BCF_OK)
        base = (uint16_t)GetTickCount();
    g_ultima_sessao = base;
    abrir_portas();

    while (!g_parar) {
        SOCKET socks[3];
        int prontos[3], r;
        uint32_t espera = INFINITE;
        item_fila *nova;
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
        nova = processar_fila_parado();
        if (prontos[1])
            responder_procura();
        if (prontos[0])
            aceitar();
        if (nova) {
            conexao *cx = nova->conexao;
            nova->conexao = NULL;
            item_liberar(nova);
            sessao_rodar(cx);  /* volta quando a sessão acabar */
        }
        if ((g_escuta == INVALID_SOCKET || g_udp == INVALID_SOCKET) && rede_agora_ms() >= g_reabrir_em)
            abrir_portas();
    }
    /* Fechando: o que sobrou na fila (inclusive uma conexão que acabou de entrar) é descartado. */
    while ((it = fila_rede_tirar()) != NULL)
        descartar(it);
    rede_fechar(g_escuta);
    rede_fechar(g_udp);
    g_escuta = g_udp = INVALID_SOCKET;
    return 0;
}
