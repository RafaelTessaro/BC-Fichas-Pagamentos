/*
 * sessao_rede.c - uma sessão = uma conexão com uma máquina: as duas linhas de rede, a fila de saída e os eventos
 * para a linha principal.
 *
 * Linha leitora: conecta (rede_conectar), faz o aperto de mão, calcula K (Argon2, ou usa a K lembrada), entra e
 * depois fica SEMPRE recebendo quadros: aplica as TELAs no quadro da sessão, trata área de transferência e
 * transferências e responde pondo mensagens na fila de saída. Nunca espera um envio.
 * Linha de envio: a única que chama quadro_enviar. Esvazia a fila de saída (mensagens da janela e respostas da
 * leitora) e, entre uma volta e outra, manda o próximo pedaço da transferência em andamento (TRANSF_DADOS
 * intercalados com tela, mouse e teclado).
 *
 * Fim: a leitora termina (TCHAU mandado e conexão fechada, ou erro), para a linha de envio, espera ela acabar, fecha
 * o socket, desfaz as transferências e manda EV_FIM. A linha principal libera a sessão depois disso.
 */
#include "viewer.h"

#include <stdlib.h>
#include <string.h>

#include "../comum/bytes.h"
#include "../comum/enderecos.h"
#include "../comum/senha.h"
#include "../comum/tela.h"
#include "../terceiros/monocypher/monocypher.h"

#define TEMPO_CONECTAR_MS   5000u    /* conectar o TCP */
#define TEMPO_ENTRADA_MS    10000u   /* aperto de mão e entrada (o agente espera 1 s na senha errada) */
#define TEMPO_SESSAO_MS     15000u   /* sem progresso ao mandar/receber durante a sessão = caiu */

/* Parâmetros do Argon2 aceitos no DESAFIO. O DESAFIO não é autenticado: um agente falso (ou alguém no meio) que
 * pedisse Argon2 barato (8 blocos, 1 passada) conseguiria testar senhas fora da rede milhares de vezes mais rápido
 * com o ENTRAR que recebe. Abaixo do padrão do agente (64 MiB, 3 passadas) o PC recusa sem derivar nada; acima de
 * 256 MiB também (o PC não gasta memória à toa por pedido de quem nem provou nada). */
#define ARGON_BLOCOS_MIN    SENHA_NB_BLOCKS       /* 65536 = 64 MiB */
#define ARGON_BLOCOS_MAX    262144u               /* 256 MiB */
#define ARGON_PASSADAS_MIN  SENHA_NB_PASSES       /* 3 */
#define ARGON_PASSADAS_MAX  SENHA_NB_PASSES_MAX   /* 10 */
#define TEXTO_ARGON_FRACO   "A máquina pediu parâmetros de senha fora do padrão do BCF Viewer: conexão recusada"

static uint32_t g_ultimo_id = 0;     /* só a linha principal cria sessões */

/* ======================== Criar e liberar ======================== */

sessao_v *sessao_nova(uint32_t ip, uint16_t porta, const wchar_t *nome)
{
    sessao_v *sv = calloc(1, sizeof(*sv));
    char e8[ENDERECO_TEXTO_MAX];
    if (!sv)
        return NULL;
    sv->ev_envio = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!sv->ev_envio) {
        free(sv);
        return NULL;
    }
    if (++g_ultimo_id == 0)
        ++g_ultimo_id;
    sv->id = g_ultimo_id;
    sv->numero = sessao_numero_novo();
    sv->ip = ip;
    sv->porta = porta ? porta : BCF_PORTA;
    endereco_texto(ip, e8);
    utf8_copiar(sv->endereco, sizeof(sv->endereco) / sizeof(sv->endereco[0]), e8);
    wcsncpy(sv->nome, (nome && nome[0]) ? nome : sv->endereco, sizeof(sv->nome) / sizeof(sv->nome[0]) - 1);
    InitializeCriticalSection(&sv->trava);
    InitializeCriticalSection(&sv->trava_quadro);
    InitializeCriticalSection(&sv->trava_tela);
    InitializeCriticalSection(&sv->trava_transf);
    sv->sock = INVALID_SOCKET;
    sv->estado = EST_DESCONECTADO;
    sv->ui.ajustar = 1;
    transf_enviador_iniciar(&sv->env);
    fonte_preparar(&sv->fonte, &sv->fonte_ctx);
    disco_preparar(&sv->disco, &sv->disco_ctx, sv->numero);
    return sv;
}

static void apagar_senha(sessao_v *sv)
{
    if (sv->senha8) {
        crypto_wipe(sv->senha8, sv->n_senha8);
        free(sv->senha8);
    }
    sv->senha8 = NULL;
    sv->n_senha8 = 0;
}

void evento_liberar(evento_v *e)
{
    while (e) {
        evento_v *p = e->prox;
        free(e->texto);
        free(e);
        e = p;
    }
}

static void fila_esvaziar(sessao_v *sv)
{
    envio *e = sv->saida_ini;
    while (e) {
        envio *p = e->prox;
        free(e);
        e = p;
    }
    sv->saida_ini = sv->saida_fim = NULL;
}

void sessao_liberar(sessao_v *sv)
{
    if (!sv)
        return;
    apagar_senha(sv);
    fila_esvaziar(sv);
    evento_liberar(sv->ev_ini);
    sv->ev_ini = sv->ev_fim = NULL;
    transf_enviador_liberar(&sv->env);
    lista_soltar(sv->env_lista);
    free(sv->tela);
    if (sv->ev_envio)
        CloseHandle(sv->ev_envio);
    DeleteCriticalSection(&sv->trava);
    DeleteCriticalSection(&sv->trava_quadro);
    DeleteCriticalSection(&sv->trava_tela);
    DeleteCriticalSection(&sv->trava_transf);
    free(sv);
}

/* ======================== Eventos para a linha principal ======================== */

/* Com 'trava' segurada: avisa a linha principal (um aviso por vez; ela tira tudo de uma vez). */
static void avisar_travado(sessao_v *sv)
{
    if (sv->notificado || !g_area)
        return;   /* sem g_area: o programa está fechando */
    if (PostMessageW(g_area, WM_BCF_SESSAO, (WPARAM)sv->id, 0))
        sv->notificado = 1;
}

/* Copia o evento para a fila (o texto passa a ser da fila). */
static void evento_por(sessao_v *sv, const evento_v *modelo)
{
    evento_v *e = malloc(sizeof(*e));
    if (!e) {
        free(modelo->texto);
        return;
    }
    *e = *modelo;
    e->prox = NULL;
    EnterCriticalSection(&sv->trava);
    if (sv->ev_fim)
        sv->ev_fim->prox = e;
    else
        sv->ev_ini = e;
    sv->ev_fim = e;
    avisar_travado(sv);
    LeaveCriticalSection(&sv->trava);
}

static wchar_t *texto8(const char *s)
{
    return s ? utf8_para_utf16(s, strlen(s)) : NULL;
}

evento_v *sessao_tirar_eventos(sessao_v *sv, int *tela_nova, andamento_v *andam)
{
    evento_v *e;
    EnterCriticalSection(&sv->trava);
    e = sv->ev_ini;
    sv->ev_ini = sv->ev_fim = NULL;
    if (tela_nova)
        *tela_nova = sv->tela_nova;
    sv->tela_nova = 0;
    if (andam) {
        andam->rec_ativo = sv->rec_ativo;
        andam->rec_feito = sv->rec_feito;
        andam->rec_total = sv->rec_total;
        andam->env_ativo = sv->env_ativo;
        andam->env_feito = sv->env_feito;
        andam->env_total = sv->env_total;
    }
    sv->notificado = 0;
    LeaveCriticalSection(&sv->trava);
    return e;
}

/* ======================== Fila de saída ======================== */

int sessao_mandar(sessao_v *sv, const uint8_t *texto, size_t n)
{
    envio *e;
    int aceitou = 0;
    if (!sv || !texto || n == 0 || n > QUADRO_TEXTO_MAX)
        return BCF_ERRO;
    e = malloc(sizeof(envio) + QUADRO_CABECALHO + n);
    if (!e)
        return BCF_ERRO_MEMORIA;
    e->prox = NULL;
    e->n = n;
    memcpy(e->q + QUADRO_CABECALHO, texto, n);
    EnterCriticalSection(&sv->trava);
    if (sv->envio_aberto) {
        if (sv->saida_fim)
            sv->saida_fim->prox = e;
        else
            sv->saida_ini = e;
        sv->saida_fim = e;
        aceitou = 1;
    }
    LeaveCriticalSection(&sv->trava);
    if (!aceitou) {
        free(e);
        return BCF_ERRO;
    }
    SetEvent(sv->ev_envio);
    return BCF_OK;
}

int sessao_mandar_mouse(sessao_v *sv, const msg_mouse *m)
{
    uint8_t t[MSG_MOUSE_TAM];
    int juntou = 0;
    if (m->roda == 0) {
        EnterCriticalSection(&sv->trava);
        if (sv->envio_aberto && sv->saida_fim && sv->saida_fim->n == MSG_MOUSE_TAM) {
            uint8_t *u = sv->saida_fim->q + QUADRO_CABECALHO;   /* tipo, x, y, botões, roda */
            if (u[0] == MSG_MOUSE && u[5] == m->botoes && ler_u16(u + 6) == 0) {
                gravar_u16(u + 1, m->x);
                gravar_u16(u + 3, m->y);
                juntou = 1;
            }
        }
        LeaveCriticalSection(&sv->trava);
    }
    if (juntou)
        return BCF_OK;
    return sessao_mandar(sv, t, msg_mouse_montar(t, m));
}

void sessao_derrubar(sessao_v *sv)
{
    EnterCriticalSection(&sv->trava);
    if (sv->sock != INVALID_SOCKET)
        shutdown(sv->sock, SD_BOTH);
    LeaveCriticalSection(&sv->trava);
}

void sessao_fechar(sessao_v *sv)
{
    uint8_t t[MSG_SIMPLES_TAM];
    int aberto;
    if (sv->fechando)
        return;
    sv->fechando = 1;
    sv->fechando_desde = GetTickCount64();
    EnterCriticalSection(&sv->trava);
    sv->pedido_fechar = 1;
    aberto = sv->envio_aberto;
    LeaveCriticalSection(&sv->trava);
    if (!aberto || sessao_mandar(sv, t, msg_simples_montar(t, MSG_TCHAU)) != BCF_OK)
        sessao_derrubar(sv);   /* ainda entrando: derruba o aperto de mão */
    fechamento_vigiar();
}

/* ======================== Pedidos da janela ======================== */

void sessao_pedir_colar(sessao_v *sv, uint32_t g)
{
    uint8_t t[MSG_PEDIR_ARQUIVOS_TAM];
    EnterCriticalSection(&sv->trava);
    sv->colar_esperando = 1;
    sv->colar_id = g;
    sv->rec_ativo = 0;
    sv->rec_feito = sv->rec_total = 0;
    LeaveCriticalSection(&sv->trava);
    sessao_mandar(sv, t, msg_pedir_arquivos_montar(t, g));
}

void sessao_cancelar_colar(sessao_v *sv, uint32_t g)
{
    EnterCriticalSection(&sv->trava);
    if (sv->colar_esperando && sv->colar_id == g)
        sv->colar_esperando = 0;
    sv->colar_cancelar = 1;
    sv->colar_cancelar_id = g;
    sv->rec_ativo = 0;
    LeaveCriticalSection(&sv->trava);
}

int sessao_soltar(sessao_v *sv, lista_pc *l, uint16_t x, uint16_t y)
{
    int aberto, r;
    EnterCriticalSection(&sv->trava);
    aberto = sv->envio_aberto;
    LeaveCriticalSection(&sv->trava);
    if (!aberto || !l)
        return BCF_ERRO;
    EnterCriticalSection(&sv->trava_transf);
    if (transf_enviador_ativo(&sv->env)) {
        r = BCF_ERRO;
    } else {
        /* Faixa própria para os ids de "soltar" (ver g_geracao em area.c). */
        if (++sv->ui.soltar_id < 0xC0000001u)   /* também quando dá a volta em 0xFFFFFFFF */
            sv->ui.soltar_id = 0xC0000001u;
        sv->fonte_ctx.lista = l;
        r = transf_enviador_comecar(&sv->env, &sv->fonte, sv->ui.soltar_id, TRANSF_MOTIVO_SOLTAR, x, y, l->itens, l->n);
        if (r == BCF_OK) {
            sv->env_lista = lista_pegar(l);
            sv->env_motivo = TRANSF_MOTIVO_SOLTAR;
        } else {
            sv->fonte_ctx.lista = NULL;
        }
    }
    LeaveCriticalSection(&sv->trava_transf);
    if (r == BCF_OK) {
        EnterCriticalSection(&sv->trava);
        sv->env_ativo = 1;
        sv->env_feito = 0;
        sv->env_total = l->total;
        LeaveCriticalSection(&sv->trava);
        SetEvent(sv->ev_envio);
    }
    return r;
}

int sessao_cancelar_envio(sessao_v *sv)
{
    transf_evento ev;
    lista_pc *solta = NULL;
    EnterCriticalSection(&sv->trava_transf);
    transf_enviador_cancelar(&sv->env, "Cancelado no PC", &ev);
    if (ev.tipo == TRANSF_EV_CANCELADA) {
        solta = sv->env_lista;
        sv->env_lista = NULL;
        sv->fonte_ctx.lista = NULL;
    }
    LeaveCriticalSection(&sv->trava_transf);
    if (ev.n_resposta > 0)
        sessao_mandar(sv, ev.resposta + QUADRO_CABECALHO, ev.n_resposta);
    EnterCriticalSection(&sv->trava);
    sv->env_ativo = 0;
    LeaveCriticalSection(&sv->trava);
    lista_soltar(solta);
    return ev.tipo == TRANSF_EV_CANCELADA;
}

/* ======================== Linha de envio ======================== */

static int enviar_quadro(sessao_v *sv, uint8_t *q, size_t n)
{
    int r;
    EnterCriticalSection(&sv->trava_quadro);
    r = quadro_enviar(&sv->s, q, n);
    LeaveCriticalSection(&sv->trava_quadro);
    return r;
}

static DWORD WINAPI linha_envio(LPVOID p)
{
    sessao_v *sv = p;
    DWORD espera = INFINITE;
    int erro = 0, tchau = 0;

    for (;;) {
        uint8_t *q = NULL;
        size_t n = 0;
        int tem, mais;
        uint64_t feito, total;
        lista_pc *solta = NULL;
        int motivo = 0;

        WaitForSingleObject(sv->ev_envio, espera);
        /* 1. Fila de saída inteira (mouse, teclado, PEDIR_TELA, respostas): nunca fica atrás de mais de um pedaço. */
        for (;;) {
            envio *e;
            int parar;
            EnterCriticalSection(&sv->trava);
            e = sv->saida_ini;
            if (e) {
                sv->saida_ini = e->prox;
                if (!sv->saida_ini)
                    sv->saida_fim = NULL;
            }
            parar = sv->parar_envio;
            LeaveCriticalSection(&sv->trava);
            if (parar) {
                free(e);
                goto fim;
            }
            if (!e)
                break;
            tchau = e->q[QUADRO_CABECALHO] == MSG_TCHAU;
            erro = enviar_quadro(sv, e->q, e->n) != BCF_OK;
            free(e);
            if (erro || tchau)
                goto fim;
        }
        /* 2. Um pedaço da transferência em andamento. */
        EnterCriticalSection(&sv->trava_transf);
        tem = transf_enviador_tem_mais(&sv->env) ? transf_enviador_proxima(&sv->env, &q, &n) : 0;
        mais = transf_enviador_tem_mais(&sv->env);   /* 0 = parado ou só esperando o TRANSF_RESULTADO */
        feito = sv->env.enviado;
        total = sv->env.inicio.total;
        if (tem && sv->env.erro_leitura && sv->env_lista) {
            solta = sv->env_lista;   /* a leitura falhou: q é um TRANSF_CANCELAR e o enviador parou */
            sv->env_lista = NULL;
            sv->fonte_ctx.lista = NULL;
            motivo = sv->env_motivo;
        }
        LeaveCriticalSection(&sv->trava_transf);
        if (!tem) {
            espera = INFINITE;
            continue;
        }
        /* O buffer q é do enviador, mas só transf_enviador_proxima (desta linha) escreve nele. */
        if (enviar_quadro(sv, q, n) != BCF_OK) {
            erro = 1;
            lista_soltar(solta);
            goto fim;
        }
        if (solta) {
            evento_v ev;
            memset(&ev, 0, sizeof(ev));
            ev.tipo = EV_ENVIO_FIM;
            ev.codigo = TRANSF_CANCELADO;
            ev.motivo = motivo;
            ev.texto = texto8("Erro ao ler um arquivo do PC");
            ev.arquivos = solta->topo_arquivos;
            ev.pastas = solta->topo_pastas;
            EnterCriticalSection(&sv->trava);
            sv->env_ativo = 0;
            LeaveCriticalSection(&sv->trava);
            evento_por(sv, &ev);
            lista_soltar(solta);
        } else {
            EnterCriticalSection(&sv->trava);
            sv->env_feito = feito;
            sv->env_total = total;
            avisar_travado(sv);
            LeaveCriticalSection(&sv->trava);
        }
        espera = mais ? 0 : INFINITE;   /* esperando o resultado: dorme até a fila ou um novo envio acordar */
    }
fim:
    EnterCriticalSection(&sv->trava);
    if (erro)
        sv->erro_envio = 1;
    if (sv->sock != INVALID_SOCKET)
        shutdown(sv->sock, erro ? SD_BOTH : SD_SEND);   /* depois do TCHAU: FIN; o agente fecha e a leitora acaba */
    LeaveCriticalSection(&sv->trava);
    return 0;
}

/* ======================== Linha leitora: entrada ======================== */

/* Texto do erro durante a entrada. */
static const char *texto_entrada(int r)
{
    return r == BCF_ERRO_REDE ? BCF_TEXTO_NAO_CONECTOU : bcf_texto_erro(r);
}

/* 1 se os parâmetros do Argon2 pedidos no DESAFIO estão no padrão do BCF Viewer (ver ARGON_*). */
static int argon_aceitavel(uint32_t nb_blocks, uint32_t nb_passes)
{
    return nb_blocks >= ARGON_BLOCOS_MIN && nb_blocks <= ARGON_BLOCOS_MAX && nb_passes >= ARGON_PASSADAS_MIN
           && nb_passes <= ARGON_PASSADAS_MAX;
}

/*
 * Conecta e entra. Preenche fim (código, texto, pedir_senha) se falhar. nome8 recebe o nome que a máquina mandou.
 */
static int entrar(sessao_v *sv, msg_bem_vindo *bv, char nome8[BCF_TEXTO_MAX + 1], evento_v *fim)
{
    msg_desafio d;
    uint8_t k[32];
    const char *texto = NULL;
    int r, usou_lembrada = 0, cancelado, sal_visto;
    SOCKET c;

    nome8[0] = 0;
    c = rede_conectar(sv->ip, sv->porta, TEMPO_CONECTAR_MS);
    if (c == INVALID_SOCKET) {
        r = BCF_ERRO_REDE;
        texto = BCF_TEXTO_NAO_CONECTOU;
        goto fim;
    }
    EnterCriticalSection(&sv->trava);
    sv->sock = c;
    cancelado = sv->pedido_fechar;
    LeaveCriticalSection(&sv->trava);
    if (cancelado) {
        r = BCF_ERRO_REDE;
        goto fim;
    }
    rede_canal_preparar(&sv->canal, c, TEMPO_CONECTAR_MS, &sv->io);
    rede_canal_prazo(&sv->canal, TEMPO_ENTRADA_MS);

    r = sessao_viewer_iniciar(&sv->s, &sv->io, &d);
    if (r != BCF_OK) {
        texto = texto_entrada(r);
        goto fim;
    }
    memcpy(nome8, d.nome, sizeof(d.nome));
    if (d.situacao != SITUACAO_PODE_ENTRAR) {
        r = BCF_ERRO;
        texto = bcf_texto_situacao(d.situacao);
        goto fim;
    }
    /* B1: confere os parâmetros ANTES de tocar na senha ou na K lembrada: recusado, nada derivado dela sai. */
    if (!argon_aceitavel(d.nb_blocks, d.nb_passes)) {
        r = BCF_ERRO_PROTOCOLO;
        texto = TEXTO_ARGON_FRACO;
        goto fim;
    }
    sal_visto = k_sal_visto(sv->ip, d.sal);
    if (sv->senha8) {
        r = senha_derivar_k(k, sv->senha8, sv->n_senha8, d.sal, d.nb_blocks, d.nb_passes);
        apagar_senha(sv);
        if (r != BCF_OK) {
            crypto_wipe(k, sizeof(k));
            texto = bcf_texto_erro(r);
            goto fim;
        }
    } else if (k_procurar(d.sal, k)) {
        usou_lembrada = 1;
    } else {
        /* Não há K lembrada para o sal desta máquina: ou a senha dela foi trocada (o sal mudou) ou é uma máquina que
         * não foi clonada das outras. Nada foi mandado além do OLÁ (o agente conta a conexão que fecha sem entrar
         * como uma tentativa errada: uma só, e só na primeira vez que se vê o sal desta máquina); a linha principal
         * pede a senha. */
        fim->pedir_senha = sal_visto == K_SAL_TROCADO ? 2 : 1;
        r = BCF_ERRO_SENHA;
        texto = sal_visto == K_SAL_TROCADO ? "A senha desta máquina foi trocada" : "Falta a senha desta máquina";
        goto fim;
    }
    r = sessao_viewer_entrar(&sv->s, k, bv);
    if (r == BCF_OK && sv->lembrar && !usou_lembrada)
        k_guardar(d.sal, k);
    if (r == BCF_ERRO_SENHA && usou_lembrada)
        k_esquecer(d.sal);
    crypto_wipe(k, sizeof(k));
    crypto_wipe(&d, sizeof(d));
    if (r != BCF_OK) {
        texto = texto_entrada(r);
        goto fim;
    }
    rede_canal_prazo(&sv->canal, 0);
    sv->canal.tempo_ms = TEMPO_SESSAO_MS;
fim:
    apagar_senha(sv);
    fim->codigo = r;
    if (texto)
        fim->texto = texto8(texto);
    return r;
}

/* ======================== Linha leitora: mensagens ======================== */

/* Junta a área dos retângulos de uma TELA já conferida (por tela_aplicar_retangulos) em r. */
static void unir_retangulos(const uint8_t *t, size_t n, RECT *r)
{
    leitor l;
    uint16_t q = ler_u16(t + 5);
    leitor_iniciar(&l, t + MSG_TELA_CABECALHO, n - MSG_TELA_CABECALHO);
    for (uint16_t i = 0; i < q; i++) {
        RECT c;
        uint16_t x = leitor_u16(&l), y = leitor_u16(&l), w = leitor_u16(&l), h = leitor_u16(&l);
        uint32_t tam;
        leitor_u8(&l);
        tam = leitor_u32(&l);
        if (!leitor_bytes(&l, tam) || l.erro)
            break;
        SetRect(&c, x, y, x + w, y + h);
        UnionRect(r, r, &c);
    }
}

static int tratar_tela(sessao_v *sv, const uint8_t *t, size_t n)
{
    uint16_t l, a, q;
    int r;
    if (msg_tela_ler_cabecalho(t, n, &l, &a, &q) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    EnterCriticalSection(&sv->trava_tela);
    if (!sv->tela || l != sv->tela_l || a != sv->tela_a) {
        uint8_t *novo = calloc(tela_bytes(l, a), 1);   /* preto */
        if (!novo) {
            LeaveCriticalSection(&sv->trava_tela);
            return BCF_ERRO_MEMORIA;
        }
        free(sv->tela);
        sv->tela = novo;
        sv->tela_l = l;
        sv->tela_a = a;
        SetRect(&sv->tela_suja, 0, 0, l, a);
    }
    r = tela_aplicar_retangulos(sv->tela, l, a, t, n);
    if (r == BCF_OK && q > 0)
        unir_retangulos(t, n, &sv->tela_suja);
    LeaveCriticalSection(&sv->trava_tela);
    if (r != BCF_OK)
        return r;
    EnterCriticalSection(&sv->trava);
    sv->tela_nova++;
    avisar_travado(sv);
    LeaveCriticalSection(&sv->trava);
    return BCF_OK;
}

static void mandar_resposta(sessao_v *sv, const transf_evento *ev)
{
    if (ev->n_resposta > 0)
        sessao_mandar(sv, ev->resposta + QUADRO_CABECALHO, ev->n_resposta);
}

/* Fim de um recebimento pedido ao colar (só se for o que a janela espera). */
static void colar_acabou(sessao_v *sv, uint32_t id, int deu_certo, const char *texto)
{
    evento_v ev;
    int nosso;
    EnterCriticalSection(&sv->trava);
    nosso = sv->colar_esperando && sv->colar_id == id;
    if (nosso) {
        sv->colar_esperando = 0;
        sv->rec_ativo = 0;
    }
    LeaveCriticalSection(&sv->trava);
    if (!nosso)
        return;
    memset(&ev, 0, sizeof(ev));
    ev.tipo = EV_COLAR_FIM;
    ev.id = id;
    ev.codigo = deu_certo;
    ev.texto = texto8(texto);
    evento_por(sv, &ev);
}

static int tratar_receptor(sessao_v *sv, const uint8_t *t, size_t n)
{
    transf_evento ev, ev2;
    int r = transf_receptor_mensagem(&sv->rec, t, n, &ev), aceito;
    if (r != BCF_OK)
        return r;
    mandar_resposta(sv, &ev);
    switch (ev.tipo) {
    case TRANSF_EV_COMECOU:
        EnterCriticalSection(&sv->trava);
        aceito = sv->colar_esperando && sv->colar_id == ev.id && sv->rec.inicio.motivo == TRANSF_MOTIVO_COLAR;
        if (aceito) {
            sv->rec_ativo = 1;
            sv->rec_feito = 0;
            sv->rec_total = sv->rec.inicio.total;
            avisar_travado(sv);
        }
        LeaveCriticalSection(&sv->trava);
        if (!aceito) {
            /* Transferência que o PC não pediu (ou já desistiu dela). */
            transf_receptor_cancelar(&sv->rec, "Cópia não pedida pelo PC", &ev2);
            mandar_resposta(sv, &ev2);
        }
        break;
    case TRANSF_EV_ANDAMENTO:
        EnterCriticalSection(&sv->trava);
        sv->rec_feito = sv->rec.recebido;
        sv->rec_total = sv->rec.inicio.total;
        avisar_travado(sv);
        LeaveCriticalSection(&sv->trava);
        break;
    case TRANSF_EV_TERMINOU: {
        uint8_t res[MSG_TRANSF_RESULTADO_MAX];
        sessao_mandar(sv, res, msg_transf_resultado_montar(res, ev.id, TRANSF_FEITO, "Área de transferência do PC"));
        colar_acabou(sv, ev.id, 1, NULL);
        break;
    }
    case TRANSF_EV_FALHOU:
    case TRANSF_EV_CANCELADA:
        colar_acabou(sv, ev.id, 0, ev.texto);
        break;
    default:
        break;
    }
    return BCF_OK;
}

static int tratar_enviador(sessao_v *sv, const uint8_t *t, size_t n)
{
    transf_evento ev;
    lista_pc *solta = NULL;
    int motivo = 0, r;
    EnterCriticalSection(&sv->trava_transf);
    r = transf_enviador_mensagem(&sv->env, t, n, &ev);
    if (r == BCF_OK && (ev.tipo == TRANSF_EV_TERMINOU || ev.tipo == TRANSF_EV_CANCELADA)) {
        solta = sv->env_lista;
        sv->env_lista = NULL;
        sv->fonte_ctx.lista = NULL;
        motivo = sv->env_motivo;
    }
    LeaveCriticalSection(&sv->trava_transf);
    if (r != BCF_OK)
        return r;
    if (ev.tipo == TRANSF_EV_TERMINOU || ev.tipo == TRANSF_EV_CANCELADA) {
        evento_v e;
        memset(&e, 0, sizeof(e));
        e.tipo = EV_ENVIO_FIM;
        e.codigo = ev.tipo == TRANSF_EV_TERMINOU ? ev.situacao : TRANSF_CANCELADO;
        e.motivo = motivo;
        e.texto = texto8(ev.texto);
        if (solta) {
            e.arquivos = solta->topo_arquivos;
            e.pastas = solta->topo_pastas;
        }
        EnterCriticalSection(&sv->trava);
        sv->env_ativo = 0;
        LeaveCriticalSection(&sv->trava);
        evento_por(sv, &e);
        lista_soltar(solta);
    }
    return BCF_OK;
}

/* A máquina colou arquivos que o PC copiou: manda a lista da geração pedida (motivo 0). */
static int tratar_pedir_arquivos(sessao_v *sv, const uint8_t *t, size_t n)
{
    uint32_t g;
    lista_pc *l;
    const char *recusa = NULL;
    uint64_t total = 0;
    int r;
    if (msg_pedir_arquivos_ler(t, n, &g) != BCF_OK)
        return BCF_ERRO_PROTOCOLO;
    l = area_lista_da_geracao(g);
    EnterCriticalSection(&sv->trava_transf);
    if (transf_enviador_ativo(&sv->env) && sv->env.inicio.id == g) {
        /* PEDIR repetido da geração que já está indo: a transferência em andamento é a resposta. Responder
         * TRANSF_CANCELAR(g) desfaria a transferência no agente e deixaria o nosso enviador esperando para sempre
         * um TRANSF_RESULTADO (o agente faz igual: agente/rede.c). */
        LeaveCriticalSection(&sv->trava_transf);
        lista_soltar(l);
        return BCF_OK;
    }
    if (!l) {
        recusa = "A lista de arquivos mudou";
    } else if (transf_enviador_ativo(&sv->env)) {
        recusa = "Espere a cópia anterior terminar";
    } else {
        sv->fonte_ctx.lista = l;
        r = transf_enviador_comecar(&sv->env, &sv->fonte, g, TRANSF_MOTIVO_COLAR, 0, 0, l->itens, l->n);
        if (r == BCF_OK) {
            sv->env_lista = l;   /* fica com a referência */
            sv->env_motivo = TRANSF_MOTIVO_COLAR;
            total = sv->env.inicio.total;
            l = NULL;
        } else {
            sv->fonte_ctx.lista = NULL;
            recusa = bcf_texto_erro(r);
        }
    }
    LeaveCriticalSection(&sv->trava_transf);
    if (recusa) {
        uint8_t c[MSG_TRANSF_CANCELAR_MAX];
        lista_soltar(l);
        sessao_mandar(sv, c, msg_transf_cancelar_montar(c, g, recusa));
    } else {
        evento_v ev;
        EnterCriticalSection(&sv->trava);
        sv->env_ativo = 1;
        sv->env_feito = 0;
        sv->env_total = total;
        LeaveCriticalSection(&sv->trava);
        memset(&ev, 0, sizeof(ev));
        ev.tipo = EV_ENVIO_INICIO;
        evento_por(sv, &ev);
        SetEvent(sv->ev_envio);
    }
    return BCF_OK;
}

static int tratar(sessao_v *sv, const uint8_t *t, size_t n)
{
    evento_v ev;
    int r;
    memset(&ev, 0, sizeof(ev));
    switch (t[0]) {
    case MSG_TELA:
        return tratar_tela(sv, t, n);
    case MSG_AVISO: {
        char texto[BCF_TEXTO_MAX + 1];
        if (msg_aviso_ler(t, n, texto) != BCF_OK)
            return BCF_ERRO_PROTOCOLO;
        ev.tipo = EV_AVISO;
        ev.texto = texto8(texto);
        evento_por(sv, &ev);
        return BCF_OK;
    }
    case MSG_AREA_TEXTO: {
        const char *texto;
        size_t nt;
        r = msg_area_texto_ler(t, n, &texto, &nt);
        if (r == BCF_ERRO_PROTOCOLO)
            return r;
        if (r == BCF_OK) {
            ev.tipo = EV_AREA_TEXTO;
            ev.texto = utf8_para_utf16(texto, nt);
            if (ev.texto)
                evento_por(sv, &ev);
        }
        return BCF_OK;   /* maior que 1 MiB: ignora */
    }
    case MSG_AREA_ARQUIVOS: {
        msg_area_arquivos a;
        r = msg_area_arquivos_ler(t, n, &a);
        if (r == BCF_ERRO_PROTOCOLO)
            return r;
        if (r == BCF_OK) {
            ev.tipo = EV_AREA_ARQUIVOS;
            ev.id = a.geracao;
            ev.quantidade = a.quantidade;
            ev.total = a.total;
            evento_por(sv, &ev);
        }
        return BCF_OK;   /* limites ou caminho recusado: ignora a lista */
    }
    case MSG_PEDIR_ARQUIVOS:
        return tratar_pedir_arquivos(sv, t, n);
    case MSG_TRANSF_INICIO:
    case MSG_TRANSF_ITEM:
    case MSG_TRANSF_DADOS:
    case MSG_TRANSF_FIM:
        return tratar_receptor(sv, t, n);
    case MSG_TRANSF_CANCELAR:
        r = tratar_receptor(sv, t, n);
        return r != BCF_OK ? r : tratar_enviador(sv, t, n);
    case MSG_TRANSF_RESULTADO:
        return tratar_enviador(sv, t, n);
    default:
        return BCF_OK;   /* tipo desconhecido: ignora */
    }
}

/* Pedidos da janela que só a leitora pode cumprir (o receptor é só dela). */
static void tratar_pedidos(sessao_v *sv)
{
    int cancelar;
    uint32_t id;
    EnterCriticalSection(&sv->trava);
    cancelar = sv->colar_cancelar;
    id = sv->colar_cancelar_id;
    sv->colar_cancelar = 0;
    LeaveCriticalSection(&sv->trava);
    if (cancelar && sv->rec.ativo && sv->rec.inicio.id == id) {
        transf_evento ev;
        transf_receptor_cancelar(&sv->rec, "Cancelado no PC", &ev);
        mandar_resposta(sv, &ev);
    }
}

/* Depois de entrar: prepara, cria a linha de envio e recebe até acabar. BCF_OK = fechada pela pessoa. */
static int sessao_ativa(sessao_v *sv, const msg_bem_vindo *bv, const char *nome8)
{
    uint8_t t[MSG_PEDIR_TELA_TAM];
    evento_v ev;
    int r, fechar;

    EnterCriticalSection(&sv->trava_tela);
    free(sv->tela);
    sv->tela = calloc(tela_bytes(bv->largura, bv->altura), 1);
    sv->tela_l = bv->largura;
    sv->tela_a = bv->altura;
    SetRectEmpty(&sv->tela_suja);
    LeaveCriticalSection(&sv->trava_tela);
    if (!sv->tela)
        return BCF_ERRO_MEMORIA;

    EnterCriticalSection(&sv->trava);
    fechar = sv->pedido_fechar;
    if (!fechar)
        sv->envio_aberto = 1;
    LeaveCriticalSection(&sv->trava);
    if (fechar)
        return BCF_OK;
    sessao_mandar(sv, t, msg_pedir_tela_montar(t, 1));   /* a primeira tela vem inteira */
    sv->linha_envio = CreateThread(NULL, 0, linha_envio, sv, 0, NULL);
    if (!sv->linha_envio)
        return BCF_ERRO_MEMORIA;

    memset(&ev, 0, sizeof(ev));
    ev.tipo = EV_CONECTOU;
    ev.largura = bv->largura;
    ev.altura = bv->altura;
    ev.flags = bv->flags;
    ev.texto = texto8(nome8);
    evento_por(sv, &ev);

    for (;;) {
        const uint8_t *m;
        size_t n;
        r = quadro_receber(&sv->s, QUADRO_TEXTO_MAX, &m, &n);
        if (r != BCF_OK)
            break;
        r = tratar(sv, m, n);
        if (r != BCF_OK)
            break;
        tratar_pedidos(sv);
    }
    EnterCriticalSection(&sv->trava);
    fechar = sv->pedido_fechar;
    LeaveCriticalSection(&sv->trava);
    return fechar ? BCF_OK : r;
}

/* Fim das linhas: para a de envio, fecha o socket e desfaz tudo o que estava em andamento. */
static void encerrar(sessao_v *sv)
{
    SOCKET c;
    lista_pc *solta;
    EnterCriticalSection(&sv->trava);
    sv->parar_envio = 1;
    sv->envio_aberto = 0;
    if (sv->sock != INVALID_SOCKET)
        shutdown(sv->sock, SD_BOTH);   /* destrava a linha de envio, se estiver esperando a rede */
    LeaveCriticalSection(&sv->trava);
    SetEvent(sv->ev_envio);
    if (sv->linha_envio) {
        WaitForSingleObject(sv->linha_envio, INFINITE);
        CloseHandle(sv->linha_envio);
        sv->linha_envio = NULL;
    }
    EnterCriticalSection(&sv->trava);
    c = sv->sock;
    sv->sock = INVALID_SOCKET;
    fila_esvaziar(sv);
    sv->rec_ativo = 0;
    sv->env_ativo = 0;
    sv->colar_esperando = 0;
    sv->colar_cancelar = 0;
    LeaveCriticalSection(&sv->trava);
    rede_fechar(c);
    transf_receptor_encerrar(&sv->rec);   /* apaga o que estava sendo recebido */
    EnterCriticalSection(&sv->trava_transf);
    transf_enviador_liberar(&sv->env);
    transf_enviador_iniciar(&sv->env);
    solta = sv->env_lista;
    sv->env_lista = NULL;
    sv->fonte_ctx.lista = NULL;
    LeaveCriticalSection(&sv->trava_transf);
    lista_soltar(solta);
    sessao_limpar(&sv->s);
    apagar_senha(sv);
}

static DWORD WINAPI linha_leitora(LPVOID p)
{
    sessao_v *sv = p;
    evento_v fim;
    msg_bem_vindo bv;
    char nome8[BCF_TEXTO_MAX + 1];

    memset(&fim, 0, sizeof(fim));
    fim.tipo = EV_FIM;
    if (entrar(sv, &bv, nome8, &fim) == BCF_OK) {
        fim.entrou = 1;
        fim.codigo = sessao_ativa(sv, &bv, nome8);
    }
    encerrar(sv);
    evento_por(sv, &fim);   /* último evento: depois disso a linha só retorna */
    return 0;
}

int sessao_conectar(sessao_v *sv, char *senha8, size_t n_senha8, int lembrar)
{
    EnterCriticalSection(&sv->trava);
    sv->envio_aberto = 0;
    sv->parar_envio = 0;
    sv->pedido_fechar = 0;
    sv->erro_envio = 0;
    sv->colar_esperando = 0;
    sv->colar_cancelar = 0;
    sv->rec_ativo = 0;
    sv->env_ativo = 0;
    sv->tela_nova = 0;
    LeaveCriticalSection(&sv->trava);
    ResetEvent(sv->ev_envio);
    memset(&sv->s, 0, sizeof(sv->s));
    transf_receptor_iniciar(&sv->rec, &sv->disco, 0);   /* o viewer não aceita "soltar" (motivo 1) */
    apagar_senha(sv);
    sv->senha8 = senha8;
    sv->n_senha8 = n_senha8;
    sv->lembrar = lembrar;
    sv->fechando = 0;
    sv->estado = EST_CONECTANDO;
    sv->linha_leitora = CreateThread(NULL, 0, linha_leitora, sv, 0, NULL);
    if (!sv->linha_leitora) {
        apagar_senha(sv);
        sv->estado = EST_DESCONECTADO;
        return BCF_ERRO;
    }
    return BCF_OK;
}
