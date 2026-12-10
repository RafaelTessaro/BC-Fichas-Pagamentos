/*
 * e2e_viewer.c - teste de ponta a ponta da parte de rede do BCF Viewer (o programa do PC), no Windows (roda no
 * GitHub Actions, windows-latest, depois do e2e.exe, porque o agente usa a porta 5960 fixa).
 *
 * Liga o código de verdade do viewer (viewer/sessao_rede.c, viewer/arquivos.c, viewer/util.c), sem as janelas.
 * Este arquivo faz o papel de principal.c e area.c com um esboço dos poucos símbolos que essas partes pedem:
 *   - g_area: janela só de mensagens do teste; recebe WM_BCF_SESSAO e tira os eventos com sessao_tirar_eventos,
 *     como a janela da área de transferência faz, e pede a próxima tela depois de cada TELA, como a janela da
 *     sessão faz (assim o agente vê mensagens do PC e não fecha a sessão por falta delas);
 *   - k_procurar/k_guardar/k_esquecer/k_sal_visto: uma tabela pequena de K lembradas (por sal);
 *   - area_lista_da_geracao: a lista de "arquivos copiados no PC" do passo 11;
 *   - fechamento_vigiar: nada (o teste derruba sozinho quem não fecha).
 * Passos, contra o BCFViewerAgente.exe de verdade (copiado para uma pasta temporária) e contra um agente falso que
 * roda dentro do próprio teste:
 *    1  copia o agente e define a senha (duas linhas pela entrada padrão, --definir-senha)
 *    2  sobe o agente com --teste e espera a procura dizer "livre"
 *    3  sessao_conectar com a senha certa (lembrar): EV_CONECTOU com o tamanho da tela e a 1ª TELA cobre tudo
 *    4  sessao_fechar: EV_FIM e a procura volta a dizer "livre"; conectar de novo só com a K lembrada
 *    5  sessao_soltar de um arquivo grande e sessao_cancelar_envio no meio: nada chega na Área de Trabalho
 *    6  sessao_soltar: EV_ENVIO_FIM feito, "Área de Trabalho" e o arquivo lá com o conteúdo certo
 *    7  CF_HDROP posto pelo teste: EV_AREA_ARQUIVOS (geração do agente, sem o bit 31), sessao_pedir_colar,
 *       EV_COLAR_FIM e o conteúdo certo na pasta temporária do PC
 *    8  sessao_fechar: EV_FIM e a procura volta a dizer "livre"
 *    9  senha errada: EV_FIM com BCF_ERRO_SENHA ("Senha incorreta")
 *   10  agente falso pedindo Argon2 fora do padrão (8/1, 65536/2, 512 MiB, e 8/1 com o sal e a K da máquina de
 *       verdade, que o PC lembra): recusado sem mandar ENTRAR; controle com 65536/3: o ENTRAR chega
 *   11  agente falso manda PEDIR_ARQUIVOS duas vezes da mesma geração: a cópia vai inteira, sem TRANSF_CANCELAR
 *   12  encerra o agente
 * Cada passo imprime OK, FALHOU ou AVISO. Sai com 1 se algum FALHOU.
 *
 * Como no e2e.c: o que depende do ambiente (captura da tela, área de transferência) é conferido antes pelo próprio
 * teste ("controles"); se nem o teste consegue, o passo vira AVISO com o motivo, e não FALHOU.
 */
#include "../viewer/viewer.h"   /* antes de <windows.h> (winsock2) */

#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../comum/aleatorio.h"
#include "../comum/bytes.h"
#include "../comum/procura.h"
#include "../comum/senha.h"
#include "../comum/sessao.h"
#include "../terceiros/monocypher/monocypher.h"

#define IP_LOCAL        0x7F000001u   /* 127.0.0.1 */
#define SESSOES_MAX     8
#define TEXTO_FRACO     L"A máquina pediu parâmetros de senha fora do padrão do BCF Viewer: conexão recusada"
#define GRANDE_BYTES    (256u * 1024u * 1024u)   /* arquivo do passo 5 (criado sem escrever: SetEndOfFile) */

static int g_oks, g_falhas, g_avisos;

/* ======================== Saída ======================== */

static void relatar(const char *marca, int passo, const char *formato, va_list ap)
{
    printf("[%2d] %s: ", passo, marca);
    vprintf(formato, ap);
    printf("\n");
    fflush(stdout);
}

static void ok(int passo, const char *formato, ...) __attribute__((format(printf, 2, 3)));
static void falhou(int passo, const char *formato, ...) __attribute__((format(printf, 2, 3)));
static void aviso(int passo, const char *formato, ...) __attribute__((format(printf, 2, 3)));
static void info(const char *formato, ...) __attribute__((format(printf, 1, 2)));

static void ok(int passo, const char *formato, ...)
{
    va_list ap;
    va_start(ap, formato);
    relatar("OK", passo, formato, ap);
    va_end(ap);
    g_oks++;
}

static void falhou(int passo, const char *formato, ...)
{
    va_list ap;
    va_start(ap, formato);
    relatar("FALHOU", passo, formato, ap);
    va_end(ap);
    g_falhas++;
}

/* Limitação do ambiente (o próprio teste também não consegue): não conta como falha do viewer. */
static void aviso(int passo, const char *formato, ...)
{
    va_list ap;
    va_start(ap, formato);
    relatar("AVISO (limitação do ambiente, não do viewer)", passo, formato, ap);
    va_end(ap);
    g_avisos++;
}

static void info(const char *formato, ...)
{
    va_list ap;
    va_start(ap, formato);
    printf("     ");
    vprintf(formato, ap);
    printf("\n");
    fflush(stdout);
    va_end(ap);
}

/* Texto largo em UTF-8 para imprimir (4 buffers em rodízio). */
static const char *u8(const wchar_t *w)
{
    static char buf[4][600];
    static int i;
    char *b = buf[i++ & 3];
    if (!w)
        return "(nenhum)";
    utf16_copiar(b, sizeof(buf[0]), w);
    return b;
}

static void hex(const uint8_t *p, size_t n, char *saida)
{
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        saida[2 * i] = d[p[i] >> 4];
        saida[2 * i + 1] = d[p[i] & 15];
    }
    saida[2 * n] = 0;
}

/* ======================== Arquivos ======================== */

/* Junta até três pedaços (c pode ser NULL). 0 = coube. */
static int juntar3(wchar_t *d, size_t cap, const wchar_t *a, const wchar_t *b, const wchar_t *c)
{
    size_t n = wcslen(a) + wcslen(b) + (c ? wcslen(c) : 0);
    if (n >= cap) {
        d[0] = 0;
        return -1;
    }
    wcscpy(d, a);
    wcscat(d, b);
    if (c)
        wcscat(d, c);
    return 0;
}

/* d = antes + hx (ASCII) + depois. */
static void nome_com(wchar_t *d, size_t cap, const wchar_t *antes, const char *hx, const wchar_t *depois)
{
    wchar_t meio[16];
    size_t i;
    for (i = 0; hx[i] && i < 15; i++)
        meio[i] = (wchar_t)(unsigned char)hx[i];
    meio[i] = 0;
    juntar3(d, cap, antes, meio, depois);
}

static int gravar_arquivo(const wchar_t *caminho, const void *dados, size_t n)
{
    HANDLE h = CreateFileW(caminho, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD escritos = 0;
    int certo;
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    certo = n == 0 || (WriteFile(h, dados, (DWORD)n, &escritos, NULL) && escritos == n);
    CloseHandle(h);
    return certo;
}

/* Arquivo de 'tamanho' bytes (zeros) sem escrever nada: o NTFS devolve zeros além do que foi escrito. */
static int criar_grande(const wchar_t *caminho, uint64_t tamanho)
{
    HANDLE h = CreateFileW(caminho, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER p;
    int certo;
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    p.QuadPart = (LONGLONG)tamanho;
    certo = SetFilePointerEx(h, p, NULL, FILE_BEGIN) && SetEndOfFile(h);
    CloseHandle(h);
    return certo;
}

/* Lê um arquivo inteiro (até 64 MB). NULL se não deu. */
static uint8_t *ler_arquivo(const wchar_t *caminho, size_t *n)
{
    HANDLE h = CreateFileW(caminho, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER tam;
    uint8_t *buf = NULL;
    DWORD lidos = 0;
    *n = 0;
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    if (GetFileSizeEx(h, &tam) && tam.QuadPart <= 64 * 1024 * 1024) {
        buf = malloc((size_t)tam.QuadPart + 1);
        if (buf && (!ReadFile(h, buf, (DWORD)tam.QuadPart, &lidos, NULL) || lidos != (DWORD)tam.QuadPart)) {
            free(buf);
            buf = NULL;
        }
        *n = lidos;
    }
    CloseHandle(h);
    return buf;
}

static int arquivo_igual(const wchar_t *caminho, const void *esperado, size_t n)
{
    size_t lidos;
    uint8_t *b = ler_arquivo(caminho, &lidos);
    int igual = b && lidos == n && memcmp(b, esperado, n) == 0;
    free(b);
    return igual;
}

static int existe(const wchar_t *caminho)
{
    return GetFileAttributesW(caminho) != INVALID_FILE_ATTRIBUTES;
}

/* ======================== Processos (como no e2e.c) ======================== */

static HANDLE herdavel(HANDLE h)
{
    HANDLE d = NULL;
    if (h && h != INVALID_HANDLE_VALUE
        && DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d, 0, TRUE, DUPLICATE_SAME_ACCESS))
        return d;
    return NULL;
}

static HANDLE nul_herdavel(DWORD acesso)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    return CreateFileW(L"NUL", acesso, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
}

static void montar_linha(wchar_t *cmd, size_t cap, const wchar_t *exe, const wchar_t *args)
{
    cmd[0] = 0;
    if (wcslen(exe) + wcslen(args) + 4 >= cap)
        return;
    wcscpy(cmd, L"\"");
    wcscat(cmd, exe);
    wcscat(cmd, L"\" ");
    wcscat(cmd, args);
}

/* Inicia exe com a entrada e a saída dadas (herdáveis), herdando só elas. Devolve o processo ou NULL. */
static HANDLE iniciar(const wchar_t *exe, const wchar_t *args, const wchar_t *pasta, HANDLE entrada, HANDLE saida,
                      DWORD *pid)
{
    wchar_t cmd[2048];
    STARTUPINFOEXW si;
    PROCESS_INFORMATION pi;
    SIZE_T tam = 0;
    HANDLE lista[2];
    DWORD n = 0;
    BOOL criou = FALSE;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = entrada;
    si.StartupInfo.hStdOutput = saida;
    si.StartupInfo.hStdError = saida;
    lista[n++] = entrada;
    if (saida != entrada)
        lista[n++] = saida;
    montar_linha(cmd, 2048, exe, args);
    /* Só as alças da entrada e da saída vão para o filho (nada de soquetes do teste). */
    if (!InitializeProcThreadAttributeList(NULL, 1, 0, &tam) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        si.lpAttributeList = malloc(tam);
        if (si.lpAttributeList && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &tam)) {
            if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, lista,
                                          n * sizeof(HANDLE), NULL, NULL))
                criou = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, pasta,
                                       &si.StartupInfo, &pi);
            DeleteProcThreadAttributeList(si.lpAttributeList);
        }
        free(si.lpAttributeList);
        si.lpAttributeList = NULL;
    }
    if (!criou) {
        si.StartupInfo.cb = sizeof(STARTUPINFOW);
        montar_linha(cmd, 2048, exe, args);
        criou = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, 0, NULL, pasta, &si.StartupInfo, &pi);
    }
    if (!criou)
        return NULL;
    CloseHandle(pi.hThread);
    if (pid)
        *pid = pi.dwProcessId;
    return pi.hProcess;
}

/* Roda o agente com --definir-senha, mandando 'linhas' pela entrada padrão. Devolve o código de saída ou -1. */
static long definir_senha(const wchar_t *exe, const wchar_t *pasta, const char *linhas)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE rd, wr, saida, p;
    DWORD escritos, codigo = 0;
    long r = -1;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        return -1;
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
    WriteFile(wr, linhas, (DWORD)strlen(linhas), &escritos, NULL);
    CloseHandle(wr);   /* o agente vê o fim da entrada depois das linhas */
    saida = herdavel(GetStdHandle(STD_OUTPUT_HANDLE));
    if (!saida)
        saida = nul_herdavel(GENERIC_WRITE);
    fflush(stdout);
    p = iniciar(exe, L"--definir-senha", pasta, rd, saida, NULL);
    CloseHandle(rd);
    CloseHandle(saida);
    if (!p)
        return -1;
    if (WaitForSingleObject(p, 120000) == WAIT_OBJECT_0 && GetExitCodeProcess(p, &codigo))
        r = (long)codigo;
    else
        TerminateProcess(p, 99);
    CloseHandle(p);
    return r;
}

/* ======================== Procura (UDP) ======================== */

/* Manda a procura para 127.0.0.1 e espera a resposta. 1 = respondeu (m); 0 = não respondeu. */
static int procurar(procura_maquina *m, uint32_t espera_ms)
{
    SOCKET u = rede_udp_abrir(0, 0);
    uint8_t n8[8], p[PROCURA_PEDIDO_TAM], r[256];
    size_t tam;
    uint32_t ip;
    uint16_t porta;
    uint64_t fim = rede_agora_ms() + espera_ms;
    int achou = 0;
    if (u == INVALID_SOCKET)
        return 0;
    aleatorio(n8, sizeof(n8));
    procura_pedido_montar(p, n8);
    rede_udp_enviar(u, IP_LOCAL, BCF_PORTA, p, sizeof(p));
    while (!achou) {
        uint64_t agora = rede_agora_ms();
        if (agora >= fim || rede_udp_receber(u, r, sizeof(r), &tam, &ip, &porta, (uint32_t)(fim - agora)) != 1)
            break;
        achou = ip == IP_LOCAL && procura_resposta_ler(r, tam, n8, m) == BCF_OK;
    }
    rede_fechar(u);
    return achou;
}

/* ocupada: 0 ou 1 = espera esse valor; -1 = qualquer resposta. */
static int esperar_procura(procura_maquina *m, HANDLE agente, uint32_t ms, int ocupada)
{
    uint64_t fim = rede_agora_ms() + ms;
    while (rede_agora_ms() < fim) {
        if (agente && WaitForSingleObject(agente, 0) == WAIT_OBJECT_0)
            return 0;
        if (procurar(m, 300) && (ocupada < 0 || m->ocupada == ocupada))
            return 1;
    }
    return 0;
}

/* ======================== Esboço do que principal.c e area.c dão ao resto do viewer ======================== */

HWND g_area = NULL;

static CRITICAL_SECTION g_trava_esboco;
static lista_pc *g_lista_pc = NULL;   /* "arquivos copiados no PC" (passo 11) */

static struct {
    int usada;
    uint8_t sal[16];
    uint8_t k[32];
} g_k[4];
static struct {
    int usado;
    uint32_t ip;
    uint8_t sal[16];
} g_sais[4];
static int g_k_guardadas = 0;

lista_pc *area_lista_da_geracao(uint32_t g)
{
    lista_pc *l = NULL;
    EnterCriticalSection(&g_trava_esboco);
    if (g_lista_pc && g_lista_pc->geracao == g)
        l = lista_pegar(g_lista_pc);
    LeaveCriticalSection(&g_trava_esboco);
    return l;
}

int k_procurar(const uint8_t sal[16], uint8_t k[32])
{
    int achou = 0;
    EnterCriticalSection(&g_trava_esboco);
    for (int i = 0; i < 4 && !achou; i++) {
        if (g_k[i].usada && memcmp(g_k[i].sal, sal, 16) == 0) {
            memcpy(k, g_k[i].k, 32);
            achou = 1;
        }
    }
    LeaveCriticalSection(&g_trava_esboco);
    return achou;
}

void k_guardar(const uint8_t sal[16], const uint8_t k[32])
{
    int lugar = 0;
    EnterCriticalSection(&g_trava_esboco);
    for (int i = 3; i >= 0; i--)
        if (!g_k[i].usada || memcmp(g_k[i].sal, sal, 16) == 0)
            lugar = i;
    g_k[lugar].usada = 1;
    memcpy(g_k[lugar].sal, sal, 16);
    memcpy(g_k[lugar].k, k, 32);
    g_k_guardadas++;
    LeaveCriticalSection(&g_trava_esboco);
}

void k_esquecer(const uint8_t sal[16])
{
    EnterCriticalSection(&g_trava_esboco);
    for (int i = 0; i < 4; i++)
        if (g_k[i].usada && memcmp(g_k[i].sal, sal, 16) == 0)
            crypto_wipe(&g_k[i], sizeof(g_k[i]));
    LeaveCriticalSection(&g_trava_esboco);
}

int k_sal_visto(uint32_t ip, const uint8_t sal[16])
{
    int r = K_SAL_NOVO, lugar = 0;
    EnterCriticalSection(&g_trava_esboco);
    for (int i = 3; i >= 0; i--)
        if (!g_sais[i].usado || g_sais[i].ip == ip)
            lugar = i;
    if (g_sais[lugar].usado && g_sais[lugar].ip == ip)
        r = memcmp(g_sais[lugar].sal, sal, 16) == 0 ? K_SAL_IGUAL : K_SAL_TROCADO;
    g_sais[lugar].usado = 1;
    g_sais[lugar].ip = ip;
    memcpy(g_sais[lugar].sal, sal, 16);
    LeaveCriticalSection(&g_trava_esboco);
    return r;
}

void fechamento_vigiar(void)
{
}

/* ======================== Sessões do teste ======================== */

typedef struct teste_sessao {
    sessao_v *sv;
    evento_v *ini, *fim;            /* eventos que o teste ainda não olhou */
    int telas;                      /* TELAs aplicadas */
    int conectada;                  /* entre EV_CONECTOU e EV_FIM */
    andamento_v andam;              /* último andamento */
} teste_sessao;

static teste_sessao *g_ts[SESSOES_MAX];

/* Tira os eventos da sessão (linha principal, como area.c + sessao_janela.c). */
static void tirar(teste_sessao *ts)
{
    int tela_nova = 0;
    evento_v *e = sessao_tirar_eventos(ts->sv, &tela_nova, &ts->andam);
    while (e) {
        evento_v *p = e->prox;
        e->prox = NULL;
        if (e->tipo == EV_CONECTOU) {
            ts->conectada = 1;
            ts->sv->estado = EST_CONECTADO;
        } else if (e->tipo == EV_FIM) {
            ts->conectada = 0;
            ts->sv->estado = EST_DESCONECTADO;
        } else if (e->tipo == EV_AVISO) {
            info("AVISO da máquina: %s", u8(e->texto));
        }
        if (ts->fim)
            ts->fim->prox = e;
        else
            ts->ini = e;
        ts->fim = e;
        e = p;
    }
    if (tela_nova) {
        ts->telas += tela_nova;
        if (ts->conectada && !ts->sv->fechando) {
            /* Como a janela da sessão: depois de cada TELA, pede a próxima (só o que mudou). */
            uint8_t t[MSG_PEDIR_TELA_TAM];
            sessao_mandar(ts->sv, t, msg_pedir_tela_montar(t, 0));
        }
    }
}

static LRESULT CALLBACK area_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_BCF_SESSAO) {
        for (int i = 0; i < SESSOES_MAX; i++)
            if (g_ts[i] && g_ts[i]->sv->id == (uint32_t)w)
                tirar(g_ts[i]);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

/* Processa as mensagens da linha principal por até ms. */
static void bombear(uint32_t ms)
{
    MSG m;
    MsgWaitForMultipleObjects(0, NULL, FALSE, ms, QS_ALLINPUT);
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static void bombear_por(uint32_t ms)
{
    uint64_t fim = GetTickCount64() + ms;
    while (GetTickCount64() < fim)
        bombear(50);
}

/*
 * Espera um evento do tipo 'tipo' por até ms, processando as mensagens. EV_FIM (sempre o último) volta no lugar de
 * qualquer outro tipo. Os eventos de outros tipos que vierem antes são jogados fora. NULL = passou o tempo.
 * Libere com evento_liberar.
 */
static evento_v *esperar(teste_sessao *ts, int tipo, uint32_t ms)
{
    uint64_t fim = GetTickCount64() + ms;
    for (;;) {
        while (ts->ini) {
            evento_v *e = ts->ini;
            ts->ini = e->prox;
            if (!ts->ini)
                ts->fim = NULL;
            e->prox = NULL;
            if (e->tipo == tipo || e->tipo == EV_FIM)
                return e;
            evento_liberar(e);
        }
        if (GetTickCount64() >= fim)
            return NULL;
        bombear(50);
    }
}

static teste_sessao *ts_nova(uint32_t ip, uint16_t porta, const wchar_t *nome)
{
    teste_sessao *ts = calloc(1, sizeof(*ts));
    if (!ts)
        return NULL;
    ts->sv = sessao_nova(ip, porta, nome);
    if (!ts->sv) {
        free(ts);
        return NULL;
    }
    for (int i = 0; i < SESSOES_MAX; i++) {
        if (!g_ts[i]) {
            g_ts[i] = ts;
            return ts;
        }
    }
    sessao_liberar(ts->sv);
    free(ts);
    return NULL;
}

/* Começa a conexão. senha NULL = usar a K lembrada. */
static int ts_conectar(teste_sessao *ts, const char *senha, int lembrar)
{
    char *s8 = NULL;
    size_t n = 0;
    if (ts->sv->linha_leitora) {
        info("(a conexão anterior desta sessão ainda não terminou: não dá para conectar de novo)");
        return BCF_ERRO;
    }
    if (senha) {
        n = strlen(senha);
        s8 = malloc(n + 1);
        if (!s8)
            return BCF_ERRO_MEMORIA;
        memcpy(s8, senha, n + 1);
    }
    ts->telas = 0;
    return sessao_conectar(ts->sv, s8, n, lembrar);
}

/* Depois do EV_FIM: espera a linha leitora (como tratar_fim em sessao_janela.c). 0 = não terminou. */
static int ts_juntar(teste_sessao *ts)
{
    if (ts->sv->linha_leitora) {
        if (WaitForSingleObject(ts->sv->linha_leitora, 15000) != WAIT_OBJECT_0) {
            info("(a linha leitora não terminou em 15 s)");
            return 0;
        }
        CloseHandle(ts->sv->linha_leitora);
        ts->sv->linha_leitora = NULL;
    }
    return 1;
}

/* Fecha (se preciso), espera o EV_FIM e libera tudo. Uma sessão cuja linha não termina fica (o processo acaba com
 * ela): liberar com a linha rodando derrubaria o teste. */
static void ts_liberar(teste_sessao *ts)
{
    int acabou;
    if (!ts)
        return;
    if (ts->sv->linha_leitora) {
        evento_v *e;
        sessao_fechar(ts->sv);
        e = esperar(ts, EV_FIM, 5000);
        if (!e) {
            sessao_derrubar(ts->sv);
            e = esperar(ts, EV_FIM, 5000);
        }
        evento_liberar(e);
    }
    acabou = ts_juntar(ts);
    for (int i = 0; i < SESSOES_MAX; i++)
        if (g_ts[i] == ts)
            g_ts[i] = NULL;
    if (!acabou)
        return;
    evento_liberar(ts->ini);
    sessao_liberar(ts->sv);
    free(ts);
}

/* sessao_fechar e espera o EV_FIM. Devolve o evento (ou NULL). */
static evento_v *ts_fechar(teste_sessao *ts)
{
    evento_v *e;
    sessao_fechar(ts->sv);
    e = esperar(ts, EV_FIM, 5000);
    if (!e) {
        info("(a sessão não acabou 5 s depois do TCHAU: derrubando, como o fechamento_vigiar do programa)");
        sessao_derrubar(ts->sv);
        e = esperar(ts, EV_FIM, 5000);
    }
    ts_juntar(ts);
    return e;
}

/* ======================== Controles do ambiente ======================== */

static int g_ctl_captura, g_ctl_area;

static int controle_captura(void)
{
    int l = GetSystemMetrics(SM_CXSCREEN), a = GetSystemMetrics(SM_CYSCREEN), certo = 0;
    HDC tela = GetDC(NULL), mem = tela ? CreateCompatibleDC(tela) : NULL;
    HBITMAP bmp = mem ? CreateCompatibleBitmap(tela, l > 0 ? l : 1, a > 0 ? a : 1) : NULL;
    if (bmp) {
        HGDIOBJ antigo = SelectObject(mem, bmp);
        certo = BitBlt(mem, 0, 0, l, a, tela, 0, 0, SRCCOPY) != 0;
        SelectObject(mem, antigo);
        DeleteObject(bmp);
    }
    if (mem)
        DeleteDC(mem);
    if (tela)
        ReleaseDC(NULL, tela);
    return certo;
}

static int abrir_area(void)
{
    for (int i = 0; i < 40; i++) {
        if (OpenClipboard(g_area))
            return 1;
        Sleep(25);
    }
    return 0;
}

/* Põe um HGLOBAL na área de transferência (dona: a janela do teste). 1 = pôs. */
static int area_por(UINT formato, HGLOBAL h)
{
    int certo = 0;
    if (abrir_area()) {
        EmptyClipboard();
        certo = SetClipboardData(formato, h) != NULL;
        CloseClipboard();
    }
    if (!certo)
        GlobalFree(h);
    return certo;
}

static void area_esvaziar(void)
{
    if (abrir_area()) {
        EmptyClipboard();
        CloseClipboard();
    }
}

static int controle_area(void)
{
    static const wchar_t texto[] = L"controle do e2e_viewer";
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, sizeof(texto));
    wchar_t *w = h ? GlobalLock(h) : NULL;
    int certo = 0;
    if (!w) {
        if (h)
            GlobalFree(h);
        return 0;
    }
    memcpy(w, texto, sizeof(texto));
    GlobalUnlock(h);
    if (!area_por(CF_UNICODETEXT, h))
        return 0;
    if (abrir_area()) {
        HANDLE d = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *lido = d ? GlobalLock(d) : NULL;
        if (lido) {
            certo = wcsncmp(lido, texto, GlobalSize(d) / sizeof(wchar_t)) == 0;
            GlobalUnlock(d);
        }
        CloseClipboard();
    }
    area_esvaziar();
    return certo;
}

/* ======================== Passo 3: entrar ======================== */

static void passo_entrar(teste_sessao *ts, const char *senha, const char *nome, evento_v **conectou)
{
    evento_v *e;
    int l = GetSystemMetrics(SM_CXSCREEN), a = GetSystemMetrics(SM_CYSCREEN);
    char nome_lido[BCF_TEXTO_MAX * 4 + 1];
    RECT suja, tudo;
    uint64_t fim;
    *conectou = NULL;
    if (ts_conectar(ts, senha, 1) != BCF_OK) {
        falhou(3, "sessao_conectar não começou");
        return;
    }
    e = esperar(ts, EV_CONECTOU, 30000);
    if (!e || e->tipo != EV_CONECTOU) {
        falhou(3, "sem EV_CONECTOU: %s (código %d)", e ? u8(e->texto) : "passou 30 s", e ? e->codigo : 0);
        if (e)
            ts_juntar(ts);
        evento_liberar(e);
        return;
    }
    *conectou = e;
    utf16_copiar(nome_lido, sizeof(nome_lido), e->texto);
    if (e->largura == l && e->altura == a && (e->flags & BEM_VINDO_ACEITA_ENTRADA) && strcmp(nome_lido, nome) == 0
        && g_k_guardadas == 1)
        ok(3, "EV_CONECTOU: %ux%u (igual a GetSystemMetrics), aceita mouse e teclado, máquina '%s', K guardada "
              "(lembrar)", e->largura, e->altura, nome_lido);
    else
        falhou(3, "EV_CONECTOU %ux%u flags %lu máquina '%s', K guardadas %d (esperado %dx%d, bit 0, '%s', 1)",
               e->largura, e->altura, (unsigned long)e->flags, nome_lido, g_k_guardadas, l, a, nome);
    /* A primeira TELA (pedida inteira por sessao_ativa) tem de cobrir a tela toda. tela_suja junta a área de todas
     * as TELAs aplicadas (aqui ninguém a esvazia, porque não há janela copiando o quadro). */
    SetRect(&tudo, 0, 0, e->largura, e->altura);
    fim = GetTickCount64() + 15000;
    for (;;) {
        EnterCriticalSection(&ts->sv->trava_tela);
        suja = ts->sv->tela_suja;
        LeaveCriticalSection(&ts->sv->trava_tela);
        if ((ts->telas > 0 && EqualRect(&suja, &tudo)) || !ts->conectada || GetTickCount64() >= fim)
            break;
        bombear(50);
    }
    if (ts->telas > 0 && EqualRect(&suja, &tudo))
        ok(3, "a primeira TELA cobriu a tela toda (%ld x %ld) e o teste já recebeu %d TELA(s)", suja.right,
           suja.bottom, ts->telas);
    else if (!g_ctl_captura)
        aviso(3, "TELA não cobriu a tela (%d recebidas), mas nem o próprio teste consegue capturar a tela aqui",
              ts->telas);
    else
        falhou(3, "TELA: %d recebidas, área desenhada (%ld,%ld)-(%ld,%ld), esperado (0,0)-(%u,%u)", ts->telas,
               suja.left, suja.top, suja.right, suja.bottom, e->largura, e->altura);
}

/* ======================== Passos 5 e 6: soltar arquivos na janela ======================== */

/* Ponto da tela em cima da Área de Trabalho (ou de algo que não seja uma pasta do Explorador). */
static POINT ponto_da_area_de_trabalho(int l, int a, char *classe8, size_t cap)
{
    POINT candidatos[6] = {{l - 40, a / 2}, {40, a / 2}, {l / 2, 40}, {l - 40, 40}, {l / 2, a / 2}, {40, 40}};
    POINT escolhido = candidatos[0];
    int achou_desktop = 0, achou_outro = 0;
    snprintf(classe8, cap, "?");
    for (int i = 0; i < 6 && !achou_desktop; i++) {
        HWND w = WindowFromPoint(candidatos[i]);
        HWND raiz = w ? GetAncestor(w, GA_ROOT) : NULL;
        wchar_t classe[64] = L"(nenhuma janela)";
        if (raiz)
            GetClassNameW(raiz, classe, 64);
        if (wcscmp(classe, L"Progman") == 0 || wcscmp(classe, L"WorkerW") == 0) {
            escolhido = candidatos[i];
            achou_desktop = 1;
            utf16_copiar(classe8, cap, classe);
        } else if (!achou_outro && wcscmp(classe, L"CabinetWClass") != 0) {
            escolhido = candidatos[i];
            achou_outro = 1;
            utf16_copiar(classe8, cap, classe);
        }
    }
    return escolhido;
}

static lista_pc *lista_de_um(const wchar_t *caminho)
{
    wchar_t *c[1];
    int demais = 0;
    uint32_t pulados = 0;
    c[0] = (wchar_t *)caminho;
    return lista_montar(c, 1, &demais, &pulados);
}

static void passo_cancelar_envio(teste_sessao *ts, const wchar_t *tmp, const wchar_t *desktop, POINT pt,
                                 const char *hx)
{
    wchar_t nome[80], origem[MAX_PATH + 100], destino[MAX_PATH + 100];
    lista_pc *l;
    evento_v *e;
    uint64_t fim;
    int r, cancelou;
    nome_com(nome, 80, L"bcfv-e2e-viewer-grande-", hx, L".bin");
    if (juntar3(origem, MAX_PATH + 100, tmp, L"\\", nome) != 0 || juntar3(destino, MAX_PATH + 100, desktop, L"\\",
                                                                          nome) != 0) {
        falhou(5, "caminho longo demais");
        return;
    }
    if (!criar_grande(origem, GRANDE_BYTES)) {
        falhou(5, "o teste não criou o arquivo grande (erro %lu)", (unsigned long)GetLastError());
        return;
    }
    l = lista_de_um(origem);
    if (!l) {
        falhou(5, "lista_montar do arquivo grande devolveu NULL");
        DeleteFileW(origem);
        return;
    }
    memset(&ts->andam, 0, sizeof(ts->andam));
    r = sessao_soltar(ts->sv, l, (uint16_t)pt.x, (uint16_t)pt.y);
    lista_soltar(l);   /* a sessão ficou com a referência dela */
    if (r != BCF_OK) {
        falhou(5, "sessao_soltar devolveu %d", r);
        DeleteFileW(origem);
        return;
    }
    /* Espera o primeiro pedaço sair (andamento > 0) e cancela no meio. */
    fim = GetTickCount64() + 15000;
    while (ts->andam.env_feito == 0 && ts->conectada && GetTickCount64() < fim)
        bombear(5);
    info("cancelando com %llu de %llu bytes mandados", (unsigned long long)ts->andam.env_feito,
         (unsigned long long)ts->andam.env_total);
    cancelou = sessao_cancelar_envio(ts->sv);
    /* Nada de EV_ENVIO_FIM "feito" depois disso, e o arquivo não pode aparecer na Área de Trabalho. */
    e = esperar(ts, EV_ENVIO_FIM, 3000);
    if (!cancelou)
        falhou(5, "sessao_cancelar_envio disse que não havia envio em andamento (%llu de %llu bytes)",
               (unsigned long long)ts->andam.env_feito, (unsigned long long)ts->andam.env_total);
    else if (e && e->tipo == EV_ENVIO_FIM && e->codigo == TRANSF_FEITO)
        falhou(5, "depois de cancelar chegou EV_ENVIO_FIM feito (%s)", u8(e->texto));
    else if (e && e->tipo == EV_FIM)
        falhou(5, "a sessão caiu depois de cancelar: %s (código %d)", u8(e->texto), e->codigo);
    else if (existe(destino))
        falhou(5, "o arquivo cancelado apareceu na Área de Trabalho");
    else
        ok(5, "envio de %u MB cancelado no meio: nada chegou na Área de Trabalho e a sessão continua",
           GRANDE_BYTES / (1024u * 1024u));
    evento_liberar(e);
    DeleteFileW(destino);
    DeleteFileW(origem);
}

static void passo_soltar(teste_sessao *ts, const wchar_t *tmp, const wchar_t *desktop, POINT pt, const char *hx)
{
    wchar_t nome[80], origem[MAX_PATH + 100], destino[MAX_PATH + 100];
    char conteudo[160];
    lista_pc *l;
    evento_v *e;
    int r;
    nome_com(nome, 80, L"bcfv-e2e-viewer-soltar-", hx, L".txt");
    snprintf(conteudo, sizeof(conteudo), "Arquivo solto pelo e2e_viewer do BCF Viewer (%s)\r\n", hx);
    if (juntar3(origem, MAX_PATH + 100, tmp, L"\\", nome) != 0 || juntar3(destino, MAX_PATH + 100, desktop, L"\\",
                                                                          nome) != 0) {
        falhou(6, "caminho longo demais");
        return;
    }
    if (!gravar_arquivo(origem, conteudo, strlen(conteudo))) {
        falhou(6, "o teste não gravou o arquivo a soltar");
        return;
    }
    l = lista_de_um(origem);
    r = l ? sessao_soltar(ts->sv, l, (uint16_t)pt.x, (uint16_t)pt.y) : BCF_ERRO;
    lista_soltar(l);
    if (r != BCF_OK) {
        falhou(6, "sessao_soltar devolveu %d (depois do cancelamento do passo 5?)", r);
        DeleteFileW(origem);
        return;
    }
    e = esperar(ts, EV_ENVIO_FIM, 30000);
    if (!e || e->tipo != EV_ENVIO_FIM)
        falhou(6, "sem EV_ENVIO_FIM: %s", e ? u8(e->texto) : "passou 30 s");
    else if (e->codigo != TRANSF_FEITO || e->motivo != TRANSF_MOTIVO_SOLTAR || e->arquivos != 1 || e->pastas != 0)
        falhou(6, "EV_ENVIO_FIM código %d motivo %d, %lu arquivo(s) e %lu pasta(s): %s", e->codigo, e->motivo,
               (unsigned long)e->arquivos, (unsigned long)e->pastas, u8(e->texto));
    else if (!e->texto || wcscmp(e->texto, L"Área de Trabalho") != 0)
        falhou(6, "EV_ENVIO_FIM feito, mas o destino veio '%s' (esperado 'Área de Trabalho')", u8(e->texto));
    else if (!arquivo_igual(destino, conteudo, strlen(conteudo)))
        falhou(6, "EV_ENVIO_FIM feito, mas o arquivo não está na Área de Trabalho com o conteúdo certo");
    else
        ok(6, "sessao_soltar: EV_ENVIO_FIM feito para a '%s' e o arquivo está lá (%s)", u8(e->texto), u8(nome));
    evento_liberar(e);
    DeleteFileW(destino);
    DeleteFileW(origem);
}

/* ======================== Passo 7: arquivos copiados na máquina, colados no PC ======================== */

/* CF_HDROP (DROPFILES largo) com os caminhos. */
static HGLOBAL hdrop(const wchar_t *const *caminhos, int n)
{
    size_t chars = 1;
    HGLOBAL g;
    DROPFILES *df;
    wchar_t *p;
    for (int i = 0; i < n; i++)
        chars += wcslen(caminhos[i]) + 1;
    g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + chars * sizeof(wchar_t));
    df = g ? GlobalLock(g) : NULL;
    if (!df) {
        if (g)
            GlobalFree(g);
        return NULL;
    }
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    p = (wchar_t *)((BYTE *)df + sizeof(DROPFILES));
    for (int i = 0; i < n; i++) {
        wcscpy(p, caminhos[i]);
        p += wcslen(caminhos[i]) + 1;
    }
    *p = 0;
    GlobalUnlock(g);
    return g;
}

static void passo_colar(teste_sessao *ts, const wchar_t *tmp, const char *hx)
{
    static const char um[] = "Primeiro arquivo copiado na máquina (e2e_viewer)\r\n";
    static const char dentro[] = "Arquivo dentro da pasta (ação)\r\n";
    wchar_t pasta[MAX_PATH + 100], c_um[MAX_PATH + 150], c_dois[MAX_PATH + 150], c_sub[MAX_PATH + 150],
        c_dentro[MAX_PATH + 200], nome_pasta[80], recebido[MAX_PATH + 300], base[MAX_PATH + 100];
    const wchar_t *topo[3];
    uint8_t *dois = malloc(300000);
    uint64_t total = (sizeof(um) - 1) + 300000 + (sizeof(dentro) - 1);
    evento_v *e = NULL;
    HGLOBAL h;
    uint32_t g;
    int certos = 0;
    if (!dois) {
        falhou(7, "faltou memória no teste");
        return;
    }
    aleatorio(dois, 300000);
    nome_com(nome_pasta, 80, L"bcfv-e2e-viewer-colar-", hx, NULL);
    juntar3(pasta, MAX_PATH + 100, tmp, L"\\", nome_pasta);
    juntar3(c_um, MAX_PATH + 150, pasta, L"\\um.txt", NULL);
    juntar3(c_dois, MAX_PATH + 150, pasta, L"\\dois.bin", NULL);
    juntar3(c_sub, MAX_PATH + 150, pasta, L"\\pasta-ação", NULL);
    juntar3(c_dentro, MAX_PATH + 200, c_sub, L"\\dentro.txt", NULL);
    if (!CreateDirectoryW(pasta, NULL) || !gravar_arquivo(c_um, um, sizeof(um) - 1)
        || !gravar_arquivo(c_dois, dois, 300000) || !CreateDirectoryW(c_sub, NULL)
        || !gravar_arquivo(c_dentro, dentro, sizeof(dentro) - 1)) {
        falhou(7, "o teste não montou a pasta com os arquivos (erro %lu)", (unsigned long)GetLastError());
        goto fim;
    }
    topo[0] = c_um;
    topo[1] = c_dois;
    topo[2] = c_sub;
    h = hdrop(topo, 3);
    if (!h || !area_por(CF_HDROP, h)) {
        if (!g_ctl_area)
            aviso(7, "não foi possível pôr CF_HDROP na área de transferência (nem o controle de texto funcionou)");
        else
            falhou(7, "o teste não conseguiu pôr CF_HDROP na área de transferência");
        goto fim;
    }
    /* O agente vê a mudança e manda AREA_ARQUIVOS: 2 arquivos, a pasta e o arquivo de dentro. */
    e = esperar(ts, EV_AREA_ARQUIVOS, 10000);
    if (!e || e->tipo != EV_AREA_ARQUIVOS) {
        if (!g_ctl_area)
            aviso(7, "sem EV_AREA_ARQUIVOS, mas a área de transferência não funciona nesta sessão nem para o teste");
        else
            falhou(7, "sem EV_AREA_ARQUIVOS 10 s depois de pôr o CF_HDROP: %s", e ? u8(e->texto) : "nada chegou");
        goto fim;
    }
    g = e->id;
    if (g == 0 || (g & 0x80000000u) || e->quantidade != 4 || e->total != total) {
        falhou(7, "EV_AREA_ARQUIVOS geração 0x%08lx, %lu itens, %llu bytes (esperado geração do agente, sem o bit "
                  "31; 4 itens; %llu bytes)",
               (unsigned long)g, (unsigned long)e->quantidade, (unsigned long long)e->total,
               (unsigned long long)total);
        goto fim;
    }
    ok(7, "EV_AREA_ARQUIVOS: geração 0x%08lx do agente, 4 itens, %llu bytes", (unsigned long)g,
       (unsigned long long)e->total);
    evento_liberar(e);
    /* Colar no PC: a janela da área pede os arquivos da geração e espera o fim. */
    sessao_pedir_colar(ts->sv, g);
    e = esperar(ts, EV_COLAR_FIM, 30000);
    if (!e || e->tipo != EV_COLAR_FIM || e->id != g || e->codigo != 1) {
        falhou(7, "colar: %s (id 0x%08lx, código %d)", e ? u8(e->texto) : "sem EV_COLAR_FIM em 30 s",
               e ? (unsigned long)e->id : 0ul, e ? e->codigo : 0);
        goto fim;
    }
    if (pasta_transf(base, MAX_PATH + 100, ts->sv->numero, g) != 0) {
        falhou(7, "pasta_transf falhou");
        goto fim;
    }
    juntar3(recebido, MAX_PATH + 300, base, L"\\um.txt", NULL);
    certos += arquivo_igual(recebido, um, sizeof(um) - 1);
    juntar3(recebido, MAX_PATH + 300, base, L"\\dois.bin", NULL);
    certos += arquivo_igual(recebido, dois, 300000);
    juntar3(recebido, MAX_PATH + 300, base, L"\\pasta-ação\\dentro.txt", NULL);
    certos += arquivo_igual(recebido, dentro, sizeof(dentro) - 1);
    if (certos == 3)
        ok(7, "sessao_pedir_colar: EV_COLAR_FIM e os 3 arquivos (um deles numa pasta) certos em %s", u8(base));
    else
        falhou(7, "EV_COLAR_FIM certo, mas só %d de 3 arquivos com o conteúdo certo em %s", certos, u8(base));
    apagar_pasta(base);
fim:
    evento_liberar(e);
    area_esvaziar();
    apagar_pasta(pasta);
    free(dois);
}

/* ======================== Agente falso (passos 10 e 11) ======================== */

#define FALSO_FRACO     1   /* manda o DESAFIO e espera a conexão fechar sem nenhum quadro */
#define FALSO_CONTROLE  2   /* manda o DESAFIO e espera o ENTRAR (recusa com FE FF FF FF) */
#define FALSO_COMPLETO  3   /* entra de verdade e pede a mesma geração duas vezes */

typedef struct falso {
    SOCKET escuta;
    int modo;
    senha_dados sd;                 /* parâmetros, sal e K que o falso anuncia */
    uint32_t geracao;               /* COMPLETO */
    /* resultado */
    int r_entrada;                  /* sessao_agente_conferir_entrada (BCF_ERRO_REDE = fechou sem mandar nada) */
    int inicios, fins, cancelou, tchau;
    uint64_t bytes;
    char erro[120];
} falso;

static void falso_sessao(falso *f, sessao *s)
{
    msg_bem_vindo bv;
    uint8_t b[MSG_BEM_VINDO_MAX], p[MSG_PEDIR_ARQUIVOS_TAM], r[MSG_TRANSF_RESULTADO_MAX];
    uint64_t fim = rede_agora_ms() + 30000;
    memset(&bv, 0, sizeof(bv));
    bv.largura = 640;
    bv.altura = 480;
    bv.flags = BEM_VINDO_ACEITA_ENTRADA;
    strcpy(bv.versao, "falso");
    if (quadro_enviar_copia(s, b, msg_bem_vindo_montar(b, &bv)) != BCF_OK) {
        snprintf(f->erro, sizeof(f->erro), "BEM-VINDO não foi");
        return;
    }
    /* Dois PEDIR_ARQUIVOS seguidos da mesma geração, antes de ler qualquer coisa: o segundo chega com a cópia
     * em andamento no PC. */
    msg_pedir_arquivos_montar(p, f->geracao);
    if (quadro_enviar_copia(s, p, sizeof(p)) != BCF_OK || quadro_enviar_copia(s, p, sizeof(p)) != BCF_OK) {
        snprintf(f->erro, sizeof(f->erro), "PEDIR_ARQUIVOS não foi");
        return;
    }
    while (rede_agora_ms() < fim) {
        const uint8_t *t;
        size_t n;
        uint32_t id = 0;
        if (quadro_receber(s, QUADRO_TEXTO_MAX, &t, &n) != BCF_OK)
            return;
        switch (t[0]) {
        case MSG_TRANSF_INICIO: {
            msg_transf_inicio i;
            if (msg_transf_inicio_ler(t, n, &i) == BCF_OK && i.id == f->geracao)
                f->inicios++;
            break;
        }
        case MSG_TRANSF_DADOS: {
            const uint8_t *d;
            size_t nd;
            if (msg_transf_dados_ler(t, n, &id, &d, &nd) == BCF_OK && id == f->geracao)
                f->bytes += nd;
            break;
        }
        case MSG_TRANSF_FIM:
            if (msg_transf_fim_ler(t, n, &id) == BCF_OK && id == f->geracao) {
                f->fins++;
                quadro_enviar_copia(s, r, msg_transf_resultado_montar(r, id, TRANSF_FEITO, "Máquina falsa"));
            }
            break;
        case MSG_TRANSF_CANCELAR: {
            char texto[BCF_TEXTO_MAX + 1];
            if (msg_transf_cancelar_ler(t, n, &id, texto) == BCF_OK && id == f->geracao) {
                f->cancelou++;
                snprintf(f->erro, sizeof(f->erro), "TRANSF_CANCELAR: %s", texto);
            }
            break;
        }
        case MSG_TCHAU:
            f->tchau = 1;
            return;
        default:
            break;   /* PEDIR_TELA e o resto: o falso não manda tela */
        }
    }
}

static DWORD WINAPI falso_linha(void *p)
{
    falso *f = p;
    SOCKET c = INVALID_SOCKET;
    uint32_t ip;
    uint16_t porta;
    rede_canal canal;
    bcf_io io;
    sessao s;
    memset(&s, 0, sizeof(s));
    f->r_entrada = 1;   /* não chegou lá */
    if (rede_esperar_leitura(f->escuta, 20000) != 1
        || (c = rede_aceitar(f->escuta, &ip, &porta)) == INVALID_SOCKET) {
        snprintf(f->erro, sizeof(f->erro), "o PC não conectou no agente falso");
        return 0;
    }
    rede_canal_preparar(&canal, c, 10000, &io);
    if (sessao_agente_ler_ola(&s, &io) != BCF_OK) {
        snprintf(f->erro, sizeof(f->erro), "OLÁ não chegou");
        goto fim;
    }
    if (sessao_agente_responder(&s, SITUACAO_PODE_ENTRAR, &f->sd, "agente-falso") != BCF_OK) {
        snprintf(f->erro, sizeof(f->erro), "DESAFIO não foi");
        goto fim;
    }
    f->r_entrada = sessao_agente_conferir_entrada(&s);
    if (f->modo == FALSO_CONTROLE && f->r_entrada == BCF_ERRO_SENHA)
        sessao_agente_recusar(&s);
    if (f->modo == FALSO_COMPLETO && f->r_entrada == BCF_OK)
        falso_sessao(f, &s);
fim:
    sessao_limpar(&s);
    rede_fechar(c);
    return 0;
}

/* Espera a linha do agente falso e libera f; se ela não terminar, f fica (a linha ainda usa). */
static void falso_esperar(HANDLE linha, falso *f)
{
    if (linha && WaitForSingleObject(linha, 45000) != WAIT_OBJECT_0) {
        info("(a linha do agente falso não terminou em 45 s)");
        CloseHandle(linha);
        return;
    }
    if (linha)
        CloseHandle(linha);
    crypto_wipe(&f->sd, sizeof(f->sd));
    free(f);
}

/* Escuta numa porta livre entre 5961 e 5999. */
static SOCKET falso_escutar(uint16_t *porta)
{
    for (uint16_t p = 5961; p < 6000; p++) {
        SOCKET s = rede_escutar(p);
        if (s != INVALID_SOCKET) {
            *porta = p;
            return s;
        }
    }
    return INVALID_SOCKET;
}

/*
 * Um caso do passo 10: o falso anuncia (blocos, passadas, sal, k); o PC conecta com a senha (NULL = K lembrada).
 * esperado_entrar: 1 = o ENTRAR tem de chegar (controle); 0 = o PC tem de recusar sem mandar nada.
 */
static void caso_argon(SOCKET escuta, uint16_t porta, const char *descricao, uint32_t blocos, uint32_t passadas,
                       const senha_dados *base, const char *senha, int esperado_entrar)
{
    falso *pf = calloc(1, sizeof(falso)), f;
    HANDLE linha;
    teste_sessao *ts;
    evento_v *e;
    uint64_t t0;
    if (!pf) {
        falhou(10, "%s: faltou memória no teste", descricao);
        return;
    }
    pf->escuta = escuta;
    pf->modo = esperado_entrar ? FALSO_CONTROLE : FALSO_FRACO;
    if (base) {
        pf->sd = *base;
    } else {
        aleatorio(pf->sd.sal, sizeof(pf->sd.sal));
        aleatorio(pf->sd.k, sizeof(pf->sd.k));
    }
    pf->sd.nb_blocks = blocos;
    pf->sd.nb_passes = passadas;
    linha = CreateThread(NULL, 0, falso_linha, pf, 0, NULL);
    ts = linha ? ts_nova(IP_LOCAL, porta, L"agente-falso") : NULL;
    if (!ts) {
        falhou(10, "%s: o teste não começou (linha ou sessão)", descricao);
        if (linha) {
            falso_esperar(linha, pf);   /* sem conexão, o falso desiste em 20 s */
        } else {
            free(pf);
        }
        return;
    }
    t0 = GetTickCount64();
    ts_conectar(ts, senha, 0);
    e = esperar(ts, EV_FIM, 30000);
    if (e)
        ts_juntar(ts);
    if (WaitForSingleObject(linha, 45000) != WAIT_OBJECT_0) {
        falhou(10, "%s: o agente falso não terminou em 45 s", descricao);
        evento_liberar(e);
        ts_liberar(ts);
        falso_esperar(linha, pf);
        return;
    }
    f = *pf;   /* cópia do resultado (a linha já terminou) */
    falso_esperar(linha, pf);
    if (!e) {
        falhou(10, "%s: o PC não terminou em 30 s", descricao);
    } else if (esperado_entrar) {
        if (f.r_entrada == BCF_ERRO_SENHA && e->codigo == BCF_ERRO_SENHA && !e->entrou)
            ok(10, "%s: o ENTRAR chegou ao agente falso e o PC mostrou '%s' (o falso funciona)", descricao,
               u8(e->texto));
        else
            falhou(10, "%s: no falso conferir_entrada = %d (%s); no PC código %d '%s'", descricao, f.r_entrada,
                   f.erro, e->codigo, u8(e->texto));
    } else {
        if (f.r_entrada == BCF_ERRO_REDE && e->codigo == BCF_ERRO_PROTOCOLO && !e->entrou && e->texto
            && wcscmp(e->texto, TEXTO_FRACO) == 0)
            ok(10, "%s: recusado em %lu ms sem mandar ENTRAR: '%s'", descricao,
               (unsigned long)(GetTickCount64() - t0), u8(e->texto));
        else
            falhou(10, "%s: no falso conferir_entrada = %d (%s; %d = fechou sem mandar nada); no PC código %d '%s'",
                   descricao, f.r_entrada,
                   f.r_entrada == BCF_OK ? "O FALSO ENTROU COM A K LEMBRADA" : (f.erro[0] ? f.erro : "-"),
                   BCF_ERRO_REDE, e->codigo, u8(e->texto));
    }
    evento_liberar(e);
    ts_liberar(ts);
    crypto_wipe(&f, sizeof(f));
}

static void passo_argon(const senha_dados *real, const char *senha)
{
    uint16_t porta = 0;
    SOCKET escuta = falso_escutar(&porta);
    if (escuta == INVALID_SOCKET) {
        falhou(10, "o agente falso não conseguiu escutar em nenhuma porta de 5961 a 5999");
        return;
    }
    info("agente falso escutando na porta %u", porta);
    caso_argon(escuta, porta, "Argon2 8 blocos, 1 passada", 8, 1, NULL, senha, 0);
    caso_argon(escuta, porta, "Argon2 65536 blocos, 2 passadas", 65536, 2, NULL, senha, 0);
    caso_argon(escuta, porta, "Argon2 512 MiB (524288 blocos), 3 passadas", 524288, 3, NULL, senha, 0);
    if (real)
        caso_argon(escuta, porta, "8 blocos, 1 passada com o sal da máquina e a K lembrada (sem senha)", 8, 1, real,
                   NULL, 0);
    caso_argon(escuta, porta, "controle: 65536 blocos, 3 passadas", 65536, 3, NULL, senha, 1);
    rede_fechar(escuta);
}

/* Passo 11: PEDIR_ARQUIVOS repetido da geração que o PC já está mandando. */
static void passo_pedir_repetido(const wchar_t *tmp, const char *hx)
{
    static const char senha[] = "senha-do-agente-falso-e2e";
    const uint32_t G = 0x80B90001u;
    wchar_t nome[80], origem[MAX_PATH + 100];
    uint8_t *dados = malloc(700000);
    uint16_t porta = 0;
    SOCKET escuta = INVALID_SOCKET;
    HANDLE linha = NULL;
    teste_sessao *ts = NULL;
    lista_pc *l = NULL;
    evento_v *e = NULL;
    falso *f = calloc(1, sizeof(falso));
    int terminou = 0;
    if (!dados || !f) {
        falhou(11, "faltou memória no teste");
        free(dados);
        free(f);
        return;
    }
    aleatorio(dados, 700000);
    nome_com(nome, 80, L"bcfv-e2e-viewer-pedir-", hx, L".bin");
    if (juntar3(origem, MAX_PATH + 100, tmp, L"\\", nome) != 0 || !gravar_arquivo(origem, dados, 700000)
        || !(l = lista_de_um(origem))) {
        falhou(11, "o teste não montou a lista de arquivos do PC");
        goto fim;
    }
    l->geracao = G;
    EnterCriticalSection(&g_trava_esboco);
    g_lista_pc = l;
    LeaveCriticalSection(&g_trava_esboco);
    escuta = falso_escutar(&porta);
    if (escuta == INVALID_SOCKET || senha_criar(&f->sd, senha, strlen(senha)) != BCF_OK) {
        falhou(11, "o agente falso não começou");
        goto fim;
    }
    f->escuta = escuta;
    f->modo = FALSO_COMPLETO;
    f->geracao = G;
    linha = CreateThread(NULL, 0, falso_linha, f, 0, NULL);
    ts = linha ? ts_nova(IP_LOCAL, porta, L"agente-falso") : NULL;
    if (!ts || ts_conectar(ts, senha, 0) != BCF_OK) {
        falhou(11, "o teste não começou a sessão");
        goto fim;
    }
    e = esperar(ts, EV_CONECTOU, 30000);
    if (!e || e->tipo != EV_CONECTOU) {
        falhou(11, "o PC não entrou no agente falso: %s (código %d)", e ? u8(e->texto) : "passou 30 s",
               e ? e->codigo : 0);
        goto fim;
    }
    evento_liberar(e);
    e = esperar(ts, EV_ENVIO_FIM, 30000);
    if (!e || e->tipo != EV_ENVIO_FIM || e->codigo != TRANSF_FEITO || e->motivo != TRANSF_MOTIVO_COLAR)
        falhou(11, "sem EV_ENVIO_FIM feito: %s (código %d)", e ? u8(e->texto) : "passou 30 s", e ? e->codigo : 0);
    evento_liberar(e);
    e = ts_fechar(ts);
    terminou = WaitForSingleObject(linha, 45000) == WAIT_OBJECT_0;
    if (!terminou)
        falhou(11, "o agente falso não terminou em 45 s depois do TCHAU");
    else if (f->cancelou)
        falhou(11, "o PC respondeu o PEDIR_ARQUIVOS repetido com TRANSF_CANCELAR da cópia em andamento (%s)", f->erro);
    else if (f->inicios != 1 || f->fins != 1 || f->bytes != 700000)
        falhou(11, "o agente falso viu %d TRANSF_INICIO, %d TRANSF_FIM e %llu bytes (esperado 1, 1, 700000)%s%s",
               f->inicios, f->fins, (unsigned long long)f->bytes, f->erro[0] ? ": " : "", f->erro);
    else
        ok(11, "PEDIR_ARQUIVOS repetido ignorado: uma cópia só, inteira (700000 bytes), sem TRANSF_CANCELAR%s",
           f->tchau ? ", e o TCHAU chegou" : "");
fim:
    evento_liberar(e);
    ts_liberar(ts);
    if (escuta != INVALID_SOCKET)
        rede_fechar(escuta);   /* destrava o falso, se ainda esperava conexão */
    falso_esperar(linha, f);
    EnterCriticalSection(&g_trava_esboco);
    g_lista_pc = NULL;
    LeaveCriticalSection(&g_trava_esboco);
    lista_soltar(l);
    DeleteFileW(origem);
    free(dados);
}

/* ======================== Principal ======================== */

static int criar_area(void)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = area_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"BCFViewerE2EArea";
    if (!RegisterClassW(&wc))
        return -1;
    g_area = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    return g_area ? 0 : -1;
}

int main(void)
{
    wchar_t exe_teste[1024], origem[1100], pasta[MAX_PATH + 64], agente_exe[MAX_PATH + 100], senha_dat[MAX_PATH + 100];
    wchar_t nome_w[256], num[16], tmp[MAX_PATH + 64];
    char nome[256], senha[40], linhas[128], hx[9], classe8[64];
    uint8_t aleat[12];
    DWORD n, pid = 0, codigo = 0, tam;
    HANDLE agente = NULL, saida, entrada;
    PWSTR desktop = NULL;
    procura_maquina m;
    senha_dados real;
    teste_sessao *ts = NULL;
    evento_v *e = NULL, *conectou = NULL;
    POINT pt = {0, 0};
    long r;

    setvbuf(stdout, NULL, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);
    SetProcessDPIAware();
    memset(&real, 0, sizeof(real));
    tmp[0] = 0;
    InitializeCriticalSection(&g_trava_esboco);
    if (rede_iniciar() != BCF_OK || criar_area() != 0) {
        printf("Winsock ou a janela do teste não iniciou\n");
        return 1;
    }
    printf("Teste de ponta a ponta da parte de rede do BCF Viewer (sessao_rede.c de verdade; o agente também)\n");
    g_ctl_captura = controle_captura();
    g_ctl_area = controle_area();
    printf("Controles feitos pelo próprio teste: captura %s; área de transferência %s\n",
           g_ctl_captura ? "funciona" : "NÃO funciona", g_ctl_area ? "funciona" : "NÃO funciona");

    /* Nome esperado da máquina (o mesmo que o agente usa). */
    tam = 256;
    if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, nome_w, &tam) || !nome_w[0]) {
        tam = 256;
        GetComputerNameW(nome_w, &tam);
    }
    utf16_copiar(nome, sizeof(nome), nome_w);
    nome[utf8_cortar(nome, strlen(nome), BCF_TEXTO_MAX)] = 0;
    aleatorio(aleat, 4);
    hex(aleat, 4, hx);
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), senha);   /* senha aleatória de 24 caracteres, nova a cada teste */

    /* ---- 1: copiar o agente e definir a senha ---- */
    n = GetModuleFileNameW(NULL, exe_teste, 1024);
    while (n > 0 && exe_teste[n - 1] != L'\\')
        n--;
    exe_teste[n] = 0;
    juntar3(origem, 1100, exe_teste, L"BCFViewerAgente.exe", NULL);
    n = GetTempPathW(MAX_PATH, pasta);
    if (n == 0 || n >= MAX_PATH) {
        falhou(1, "GetTempPathW falhou");
        goto fim;
    }
    _ultow((unsigned long)GetCurrentProcessId(), num, 10);
    juntar3(pasta + n, 64, L"bcfv-e2e-viewer-", num, NULL);
    CreateDirectoryW(pasta, NULL);
    juntar3(tmp, MAX_PATH + 64, pasta, L"\\arquivos-do-teste", NULL);   /* arquivos do "PC" */
    CreateDirectoryW(tmp, NULL);
    juntar3(agente_exe, MAX_PATH + 100, pasta, L"\\BCFViewerAgente.exe", NULL);
    juntar3(senha_dat, MAX_PATH + 100, pasta, L"\\dados\\senha.dat", NULL);
    if (!CopyFileW(origem, agente_exe, FALSE)) {
        falhou(1, "não foi possível copiar %s (erro %lu)", u8(origem), (unsigned long)GetLastError());
        goto agente_fora;
    }
    info("pasta do agente: %s (registro em dados\\agente.log)", u8(pasta));
    snprintf(linhas, sizeof(linhas), "%s\r\n%s\r\n", senha, senha);
    r = definir_senha(agente_exe, pasta, linhas);
    if (r != 0 || senha_ler(senha_dat, &real) != BCF_OK) {
        falhou(1, "--definir-senha saiu com %ld e senha.dat %s", r, existe(senha_dat) ? "inválido" : "não existe");
        goto agente_fora;
    }
    ok(1, "agente copiado e senha definida (nb_blocks %lu, nb_passes %lu)", (unsigned long)real.nb_blocks,
       (unsigned long)real.nb_passes);

    /* ---- 2: subir o agente ---- */
    saida = herdavel(GetStdHandle(STD_OUTPUT_HANDLE));
    if (!saida)
        saida = nul_herdavel(GENERIC_WRITE);
    entrada = nul_herdavel(GENERIC_READ);
    agente = iniciar(agente_exe, L"--teste", pasta, entrada, saida, &pid);
    CloseHandle(saida);
    CloseHandle(entrada);
    if (!agente) {
        falhou(2, "não foi possível iniciar o agente (erro %lu)", (unsigned long)GetLastError());
        goto agente_fora;
    }
    if (!esperar_procura(&m, agente, 15000, 0)) {
        if (WaitForSingleObject(agente, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(agente, &codigo))
            falhou(2, "o agente fechou sozinho (código %lu)", (unsigned long)codigo);
        else
            falhou(2, "o agente não respondeu 'livre' à procura em 15 s");
        goto agente_fora;
    }
    ok(2, "agente rodando com --teste (processo %lu), procura diz '%s', livre", (unsigned long)pid, m.nome);

    /* ---- 3: entrar com a senha certa ---- */
    ts = ts_nova(IP_LOCAL, BCF_PORTA, NULL);
    if (!ts) {
        falhou(3, "sessao_nova falhou");
        goto agente_fora;
    }
    passo_entrar(ts, senha, nome, &conectou);
    if (!conectou)
        goto agente_fora;

    /* ---- 4: fechar, procura livre, entrar com a K lembrada ---- */
    e = ts_fechar(ts);
    if (!e || !e->entrou || e->codigo != BCF_OK)
        falhou(4, "sessao_fechar: %s (entrou %d, código %d)", e ? "EV_FIM errado" : "sem EV_FIM", e ? e->entrou : 0,
               e ? e->codigo : 0);
    else if (!esperar_procura(&m, agente, 5000, 0))
        falhou(4, "depois do TCHAU a procura não voltou a dizer 'livre' em 5 s");
    else
        ok(4, "sessao_fechar: EV_FIM (entrou, código 0) e a procura voltou a dizer 'livre'");
    evento_liberar(e);
    e = NULL;
    ts_conectar(ts, NULL, 0);
    e = esperar(ts, EV_CONECTOU, 30000);
    if (!e || e->tipo != EV_CONECTOU) {
        falhou(4, "com a K lembrada (sem senha) não entrou: %s (código %d, pedir_senha %d)",
               e ? u8(e->texto) : "passou 30 s", e ? e->codigo : 0, e ? e->pedir_senha : 0);
        if (e)
            ts_juntar(ts);
        evento_liberar(e);
        e = NULL;
        goto agente_fora;
    }
    ok(4, "entrou de novo só com a K lembrada (procurada pelo sal), sem a senha");
    evento_liberar(e);
    e = NULL;
    bombear_por(500);

    /* ---- 5 e 6: soltar arquivos ---- */
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desktop)) || !desktop) {
        falhou(5, "o teste não achou a Área de Trabalho (SHGetKnownFolderPath)");
    } else {
        pt = ponto_da_area_de_trabalho(conectou->largura, conectou->altura, classe8, sizeof(classe8));
        info("soltando em (%ld, %ld), janela embaixo: %s", pt.x, pt.y, classe8);
        passo_cancelar_envio(ts, tmp, desktop, pt, hx);
        passo_soltar(ts, tmp, desktop, pt, hx);
    }

    /* ---- 7: copiar na máquina e colar no PC ---- */
    passo_colar(ts, tmp, hx);

    /* ---- 8: fechar ---- */
    e = ts_fechar(ts);
    if (!e || !e->entrou || e->codigo != BCF_OK)
        falhou(8, "sessao_fechar: %s (entrou %d, código %d: %s)", e ? "EV_FIM errado" : "sem EV_FIM",
               e ? e->entrou : 0, e ? e->codigo : 0, e ? u8(e->texto) : "-");
    else if (!esperar_procura(&m, agente, 5000, 0))
        falhou(8, "depois do TCHAU a procura não voltou a dizer 'livre' em 5 s");
    else
        ok(8, "sessao_fechar: EV_FIM e a procura voltou a dizer 'livre'");
    evento_liberar(e);
    e = NULL;

    /* ---- 9: senha errada (conta uma tentativa no agente) ---- */
    {
        char errada[48];
        snprintf(errada, sizeof(errada), "errada-%s", senha);
        ts_conectar(ts, errada, 0);
        e = esperar(ts, EV_FIM, 30000);
        ts_juntar(ts);
        if (e && !e->entrou && e->codigo == BCF_ERRO_SENHA && !e->pedir_senha && e->texto
            && wcscmp(e->texto, L"Senha incorreta") == 0)
            ok(9, "senha errada: EV_FIM com BCF_ERRO_SENHA ('%s')", u8(e->texto));
        else
            falhou(9, "senha errada: %s (entrou %d, código %d, pedir_senha %d: '%s')", e ? "EV_FIM" : "sem EV_FIM",
                   e ? e->entrou : 0, e ? e->codigo : 0, e ? e->pedir_senha : 0, e ? u8(e->texto) : "-");
        evento_liberar(e);
        e = NULL;
    }

agente_fora:
    /* ---- 10 e 11: agente falso ---- */
    ts_liberar(ts);
    ts = NULL;
    passo_argon(real.nb_blocks ? &real : NULL, senha);
    passo_pedir_repetido(tmp, hx);

fim:
    /* ---- 12: encerrar o agente ---- */
    if (agente) {
        HWND janela = FindWindowExW(HWND_MESSAGE, NULL, L"BCFViewerAgente", NULL);
        if (janela)
            PostMessageW(janela, WM_CLOSE, 0, 0);
        if (janela && WaitForSingleObject(agente, 15000) == WAIT_OBJECT_0 && GetExitCodeProcess(agente, &codigo)
            && codigo == 0) {
            ok(12, "agente encerrado (WM_CLOSE na janela de mensagens, saiu com 0)");
        } else {
            TerminateProcess(agente, 99);
            WaitForSingleObject(agente, 5000);
            falhou(12, "o agente não fechou sozinho (%s); foi terminado à força",
                   janela ? "não saiu com 0 em 15 s" : "janela de mensagens não encontrada");
        }
        CloseHandle(agente);
    }
    ts_liberar(ts);
    evento_liberar(conectou);
    if (desktop)
        CoTaskMemFree(desktop);
    senha_apagar(&real);
    crypto_wipe(g_k, sizeof(g_k));
    crypto_wipe(senha, sizeof(senha));
    pastas_limpar(LIMPAR_PROCESSO, 0, NULL);
    if (tmp[0])
        apagar_pasta(tmp);
    printf("\nResultado: %d OK, %d FALHOU, %d AVISO\n", g_oks, g_falhas, g_avisos);
    rede_terminar();
    return g_falhas ? 1 : 0;
}
