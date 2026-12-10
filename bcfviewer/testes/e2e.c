/*
 * e2e.c - teste de ponta a ponta do BCF Viewer no Windows (roda no GitHub Actions, windows-latest).
 *
 * Faz o papel do BCF Viewer (o programa do PC) contra o BCFViewerAgente.exe de verdade, na mesma máquina, por
 * 127.0.0.1, usando a API de comum/. Passos:
 *    1  copia o agente para uma pasta temporária e define a senha (duas linhas pela entrada padrão); cria a pasta
 *       temp do agente com uma permissão a mais (Todos: leitura) para o passo 10 ver se ela fica para trás
 *    2  sobe o agente com --teste
 *    3  procura por UDP em 127.0.0.1
 *    4  com uma conexão muda aberta (de 127.0.0.2), a procura responde e o técnico entra com a senha certa
 *       (BEM-VINDO com o tamanho da tela); uma segunda conexão muda do mesmo endereço é fechada na hora
 *    5  tela inteira (decodifica no tamanho certo e cobre a tela toda); PEDIR_TELA 1 de novo traz a tela toda
 *    6  MOUSE -> GetCursorPos
 *    7  segunda conexão ao mesmo tempo recebe situação 4 e a primeira continua
 *    8  texto nos dois sentidos pela área de transferência (sem eco)
 *    9  copiar e colar arquivos do "PC" para a máquina (CF_HDROP sob demanda, vindo de <pasta do agente>\temp)
 *   10  soltar arquivo na Área de Trabalho (e "nome (2)" quando já existe), com as permissões da Área de Trabalho
 *   11  copiar arquivos na máquina e colar no "PC": AREA_ARQUIVOS, PEDIR_ARQUIVOS, a transferência inteira, geração
 *       antiga recusada, cancelamento no meio e pedido de novo
 *   12  CTRL_ALT_DEL abre o Gerenciador de Tarefas
 *   13  Shift apertado pelo PC é solto no TCHAU, e o texto que veio do PC sai da área de transferência da máquina
 *   14  OLÁ de outra versão recebe situação 3; sem senha.dat, situação 1
 *   15  senha errada recebe 0xFFFFFFFE; com 5 erradas, situação 2 (por último: conta tentativas)
 *   16  memória do agente parado (até 4 MB de memória privada)
 *   17  encerra o agente
 * Cada passo imprime OK, FALHOU ou AVISO. Sai com 1 se algum FALHOU.
 *
 * Runner do GitHub: o windows-latest entra sozinho numa sessão interativa (usuário runneradmin), então captura,
 * mouse e área de transferência devem funcionar. Para não confundir falha do agente com limitação do ambiente, o
 * teste primeiro faz ele mesmo as mesmas operações do Windows ("controles": BitBlt da tela, SetCursorPos,
 * pôr/ler texto na área de transferência). Se um controle falhar, o passo do agente que depende dele vira AVISO
 * (limitação do ambiente, com o motivo escrito), e não FALHOU: se nem o próprio teste consegue, não é defeito do
 * agente. Se o controle funcionar e o agente não, é FALHOU.
 */
#include "../comum/rede_win.h"  /* antes de <windows.h> */

#include <windows.h>
#include <aclapi.h>
#include <psapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../comum/aleatorio.h"
#include "../comum/bytes.h"
#include "../comum/enderecos.h"
#include "../comum/mensagens.h"
#include "../comum/procura.h"
#include "../comum/senha.h"
#include "../comum/sessao.h"
#include "../comum/tela.h"
#include "../comum/transf.h"
#include "../terceiros/monocypher/monocypher.h"

#define IP_LOCAL 0x7F000001u  /* 127.0.0.1 */
#define IP_MUDO  0x7F000002u  /* 127.0.0.2: outro endereço (o agente aceita 1 aperto de mão por endereço) */
#define WM_APP_POR_TEXTO (WM_APP + 10)
#define WM_APP_POR_HDROP (WM_APP + 11)

static int g_oks, g_falhas, g_avisos;
static wchar_t g_pasta[MAX_PATH + 64];       /* pasta do agente copiado */
static wchar_t g_temp_agente[MAX_PATH * 2];  /* <pasta do agente, nome longo>\temp\ */
static int g_temp_com_todos;                 /* a pasta temp foi criada com "Todos: leitura" */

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

/* Limitação do ambiente (o próprio teste também não consegue): não conta como falha do agente. */
static void aviso(int passo, const char *formato, ...)
{
    va_list ap;
    va_start(ap, formato);
    relatar("AVISO (limitação do ambiente, não do agente)", passo, formato, ap);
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

/* ======================== Texto e arquivos ======================== */

static void utf8_de(const wchar_t *w, char *saida, size_t cap)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, saida, (int)cap, NULL, NULL);
    if (n <= 0)
        saida[0] = 0;
    saida[cap - 1] = 0;
}

static wchar_t *largo_de(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc((size_t)n * sizeof(wchar_t)) : NULL;
    if (w)
        MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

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

static void hex(const uint8_t *p, size_t n, char *saida)
{
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        saida[2 * i] = d[p[i] >> 4];
        saida[2 * i + 1] = d[p[i] & 15];
    }
    saida[2 * n] = 0;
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

static int arquivo_igual(const wchar_t *caminho, const uint8_t *esperado, size_t n)
{
    size_t lidos;
    uint8_t *b = ler_arquivo(caminho, &lidos);
    int igual = b && lidos == n && memcmp(b, esperado, n) == 0;
    free(b);
    return igual;
}

/* ======================== Processos ======================== */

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
    CloseHandle(wr);  /* o agente vê o fim da entrada depois das linhas */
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

/* ======================== Ambiente (controles) ======================== */

typedef struct ambiente {
    int interativa;        /* estação de janelas visível */
    int desktop_entrada;   /* a área de trabalho que recebe a entrada é a "Default" */
    int captura;           /* o próprio teste consegue BitBlt da tela */
    int captura_preta;
    int cursor;            /* SetCursorPos/GetCursorPos funcionam */
    int area;              /* pôr e ler texto na área de transferência funciona */
    int largura, altura;
} ambiente;

static ambiente g_amb;
static HWND g_apoio;  /* janela do teste para ser dona da área de transferência (linha própria, que bombeia) */

static int area_por_texto(HWND dona, const wchar_t *texto)
{
    size_t n = wcslen(texto);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(wchar_t));
    wchar_t *w = h ? GlobalLock(h) : NULL;
    int certo = 0;
    if (!w) {
        if (h)
            GlobalFree(h);
        return 0;
    }
    memcpy(w, texto, (n + 1) * sizeof(wchar_t));
    GlobalUnlock(h);
    for (int i = 0; i < 20; i++) {
        if (OpenClipboard(dona)) {
            EmptyClipboard();
            certo = SetClipboardData(CF_UNICODETEXT, h) != NULL;
            CloseClipboard();
            break;
        }
        Sleep(25);
    }
    if (!certo)
        GlobalFree(h);
    return certo;
}

/* Texto da área de transferência (malloc) ou NULL. */
static wchar_t *area_ler_texto(void)
{
    wchar_t *r = NULL;
    for (int i = 0; i < 20; i++) {
        if (OpenClipboard(NULL)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            const wchar_t *w = h ? GlobalLock(h) : NULL;
            if (w) {
                size_t max = GlobalSize(h) / sizeof(wchar_t), n = 0;
                while (n < max && w[n])
                    n++;
                r = malloc((n + 1) * sizeof(wchar_t));
                if (r) {
                    memcpy(r, w, n * sizeof(wchar_t));
                    r[n] = 0;
                }
                GlobalUnlock(h);
            }
            CloseClipboard();
            break;
        }
        Sleep(25);
    }
    return r;
}

/* Põe um CF_HDROP com os caminhos de 'lista' (separados por zero, com zero duplo no fim), como o Explorador faz ao
 * copiar. */
static int area_por_hdrop(HWND dona, const wchar_t *lista)
{
    size_t n = 0;
    HGLOBAL h;
    DROPFILES *d;
    int certo = 0;
    while (lista[n] || lista[n + 1])
        n++;
    n += 2;
    h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + n * sizeof(wchar_t));
    d = h ? GlobalLock(h) : NULL;
    if (!d) {
        if (h)
            GlobalFree(h);
        return 0;
    }
    d->pFiles = sizeof(DROPFILES);
    d->fWide = TRUE;
    memcpy(d + 1, lista, n * sizeof(wchar_t));
    GlobalUnlock(h);
    for (int i = 0; i < 20; i++) {
        if (OpenClipboard(dona)) {
            EmptyClipboard();
            certo = SetClipboardData(CF_HDROP, h) != NULL;
            CloseClipboard();
            break;
        }
        Sleep(25);
    }
    if (!certo)
        GlobalFree(h);
    return certo;
}

static LRESULT CALLBACK apoio_proc(HWND j, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_APP_POR_TEXTO)
        return area_por_texto(j, (const wchar_t *)l);
    if (m == WM_APP_POR_HDROP)
        return area_por_hdrop(j, (const wchar_t *)l);
    return DefWindowProcW(j, m, w, l);
}

static DWORD WINAPI apoio_linha(void *evento)
{
    WNDCLASSW wc;
    MSG m;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = apoio_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"BCFViewerE2EApoio";
    RegisterClassW(&wc);
    g_apoio = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    SetEvent((HANDLE)evento);
    while (GetMessageW(&m, NULL, 0, 0) > 0)
        DispatchMessageW(&m);
    return 0;
}

static int por_texto(const wchar_t *texto)
{
    return g_apoio && SendMessageW(g_apoio, WM_APP_POR_TEXTO, 0, (LPARAM)texto) != 0;
}

static int por_hdrop(const wchar_t *lista)
{
    return g_apoio && SendMessageW(g_apoio, WM_APP_POR_HDROP, 0, (LPARAM)lista) != 0;
}

static int controle_captura(int *preta)
{
    int l = GetSystemMetrics(SM_CXSCREEN), a = GetSystemMetrics(SM_CYSCREEN), certo = 0;
    HDC tela, mem;
    HBITMAP dib;
    HGDIOBJ antigo;
    BITMAPINFO bi;
    void *bits = NULL;
    *preta = 1;
    if (l < 1 || a < 1)
        return 0;
    tela = GetDC(NULL);
    if (!tela)
        return 0;
    mem = CreateCompatibleDC(tela);
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = l;
    bi.bmiHeader.biHeight = -a;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dib = mem ? CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    if (dib && bits) {
        antigo = SelectObject(mem, dib);
        certo = BitBlt(mem, 0, 0, l, a, tela, 0, 0, SRCCOPY) != 0;
        GdiFlush();
        if (certo) {
            const uint8_t *p = bits;
            for (size_t i = 0; i < (size_t)l * a && *preta; i++)
                if (p[4 * i] | p[4 * i + 1] | p[4 * i + 2])
                    *preta = 0;
        }
        SelectObject(mem, antigo);
    }
    if (dib)
        DeleteObject(dib);
    if (mem)
        DeleteDC(mem);
    ReleaseDC(NULL, tela);
    return certo;
}

static int controle_cursor(void)
{
    POINT antes, depois;
    int x, certo;
    if (!GetCursorPos(&antes))
        return 0;
    x = antes.x == 40 ? 41 : 40;
    if (!SetCursorPos(x, 40))
        return 0;
    Sleep(50);
    certo = GetCursorPos(&depois) && depois.x == x && depois.y == 40;
    SetCursorPos(antes.x, antes.y);
    return certo;
}

static void diagnosticar(void)
{
    HWINSTA ws = GetProcessWindowStation();
    USEROBJECTFLAGS f;
    HDESK d;
    DWORD tam = 0, sessao = 0;
    wchar_t nome[64] = L"?";
    char nome8[64], texto8[64];
    uint8_t aleat[6];
    char hx[13];
    wchar_t *texto, *lido = NULL;
    memset(&g_amb, 0, sizeof(g_amb));
    g_amb.interativa = ws && GetUserObjectInformationW(ws, UOI_FLAGS, &f, sizeof(f), &tam) && (f.dwFlags & WSF_VISIBLE);
    d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (d) {
        if (GetUserObjectInformationW(d, UOI_NAME, nome, sizeof(nome), &tam))
            g_amb.desktop_entrada = _wcsicmp(nome, L"Default") == 0;
        CloseDesktop(d);
        utf8_de(nome, nome8, sizeof(nome8));
    } else {
        snprintf(nome8, sizeof(nome8), "nenhuma (OpenInputDesktop: erro %lu)", (unsigned long)GetLastError());
    }
    ProcessIdToSessionId(GetCurrentProcessId(), &sessao);
    g_amb.largura = GetSystemMetrics(SM_CXSCREEN);
    g_amb.altura = GetSystemMetrics(SM_CYSCREEN);
    g_amb.captura = controle_captura(&g_amb.captura_preta);
    g_amb.cursor = controle_cursor();
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), hx);
    snprintf(texto8, sizeof(texto8), "controle do e2e %s", hx);
    texto = largo_de(texto8);
    if (texto && por_texto(texto))
        lido = area_ler_texto();
    g_amb.area = texto && lido && wcscmp(lido, texto) == 0;
    free(lido);
    free(texto);
    printf("Ambiente: sessão do Windows %lu; estação de janelas %s; área de trabalho da entrada: %s; tela %dx%d\n",
           (unsigned long)sessao, g_amb.interativa ? "visível (interativa)" : "INVISÍVEL (sem área de trabalho)",
           nome8, g_amb.largura, g_amb.altura);
    printf("Controles feitos pelo próprio teste: captura %s%s; cursor %s; área de transferência %s\n",
           g_amb.captura ? "funciona" : "NÃO funciona",
           g_amb.captura && g_amb.captura_preta ? " (imagem toda preta)" : "",
           g_amb.cursor ? "funciona" : "NÃO funciona", g_amb.area ? "funciona" : "NÃO funciona");
    if (!g_amb.captura || !g_amb.cursor || !g_amb.area)
        printf("(o que o próprio teste não consegue aqui vira AVISO nos passos do agente, não FALHOU)\n");
    fflush(stdout);
}

/* ======================== Cliente (papel do BCF Viewer) ======================== */

typedef struct cliente {
    SOCKET c;
    rede_canal canal;
    bcf_io io;
    sessao s;
    msg_desafio d;
    msg_bem_vindo bv;
    int ativo;                      /* entrou e a conexão está de pé */
    int textos;                     /* AREA_TEXTO recebidos fora de hora */
    uint64_t ms_desafio;            /* da conexão até o DESAFIO */
} cliente;

static void cliente_fechar(cliente *cl)
{
    sessao_limpar(&cl->s);
    rede_fechar(cl->c);
    cl->c = INVALID_SOCKET;
    cl->ativo = 0;
}

/*
 * Conecta em 127.0.0.1 e faz o aperto de mão. senha NULL: só lê o DESAFIO. Devolve o código de sessao_viewer_* e
 * deixa d (e bv, se entrou). k_usada (pode ser NULL) recebe a K calculada.
 */
static int cliente_conectar(cliente *cl, const char *senha, uint8_t k_usada[32], uint64_t *ms_entrar)
{
    uint8_t k[32];
    int r;
    /* O agente aceita um aperto de mão por endereço: logo depois de outra conexão de 127.0.0.1, a anterior pode
     * ainda estar terminando do lado dele e a nova é fechada na hora. Então tenta de novo por até 3 s. */
    for (int tentativa = 0;; tentativa++) {
        uint64_t t0 = rede_agora_ms();
        memset(cl, 0, sizeof(*cl));
        cl->c = rede_conectar(IP_LOCAL, BCF_PORTA, 5000);
        if (cl->c == INVALID_SOCKET)
            return BCF_ERRO_REDE;
        rede_canal_preparar(&cl->canal, cl->c, 10000, &cl->io);
        rede_canal_prazo(&cl->canal, 15000);
        r = sessao_viewer_iniciar(&cl->s, &cl->io, &cl->d);
        cl->ms_desafio = rede_agora_ms() - t0;
        if (r != BCF_ERRO_REDE || tentativa >= 15)
            break;
        cliente_fechar(cl);
        Sleep(200);
    }
    if (r != BCF_OK || cl->d.situacao != SITUACAO_PODE_ENTRAR || !senha)
        return r;
    r = senha_derivar_k(k, senha, strlen(senha), cl->d.sal, cl->d.nb_blocks, cl->d.nb_passes);
    if (r == BCF_OK) {
        uint64_t t0 = rede_agora_ms();
        rede_canal_prazo(&cl->canal, 15000);
        r = sessao_viewer_entrar(&cl->s, k, &cl->bv);
        if (ms_entrar)
            *ms_entrar = rede_agora_ms() - t0;
    }
    if (k_usada)
        memcpy(k_usada, k, 32);
    crypto_wipe(k, sizeof(k));
    rede_canal_prazo(&cl->canal, 0);
    if (r == BCF_OK)
        cl->ativo = 1;
    return r;
}

static int mandar(cliente *cl, const uint8_t *texto, size_t n)
{
    if (!cl->ativo || quadro_enviar_copia(&cl->s, texto, n) != BCF_OK) {
        cl->ativo = 0;
        return -1;
    }
    return 0;
}

/* Recebe até chegar uma mensagem do tipo a ou b (b = -1: só a). 1 = chegou; 0 = tempo; -1 = erro. */
static int receber_ate(cliente *cl, uint32_t ms, int a, int b, const uint8_t **t, size_t *n)
{
    uint64_t fim = rede_agora_ms() + ms;
    if (!cl->ativo)
        return -1;
    for (;;) {
        uint64_t agora = rede_agora_ms();
        int r;
        if (agora >= fim)
            return 0;
        r = rede_esperar_leitura(cl->c, (uint32_t)(fim - agora));
        if (r < 0) {
            cl->ativo = 0;
            return -1;
        }
        if (r == 0)
            return 0;
        if (quadro_receber(&cl->s, QUADRO_TEXTO_MAX, t, n) != BCF_OK) {
            cl->ativo = 0;
            return -1;
        }
        if ((*t)[0] == a || (*t)[0] == b)
            return 1;
        if ((*t)[0] == MSG_AREA_TEXTO)
            cl->textos++;
        if ((*t)[0] == MSG_AVISO) {
            char aviso_texto[BCF_TEXTO_MAX + 1];
            if (msg_aviso_ler(*t, *n, aviso_texto) == BCF_OK)
                info("AVISO do agente: %s", aviso_texto);
        }
    }
}

/* Recebe a próxima mensagem, seja qual for (AVISO também é mostrado). 1 = chegou; 0 = tempo; -1 = erro. */
static int receber_um(cliente *cl, uint32_t ms, const uint8_t **t, size_t *n)
{
    int r;
    if (!cl->ativo)
        return -1;
    r = rede_esperar_leitura(cl->c, ms);
    if (r < 0) {
        cl->ativo = 0;
        return -1;
    }
    if (r == 0)
        return 0;
    if (quadro_receber(&cl->s, QUADRO_TEXTO_MAX, t, n) != BCF_OK) {
        cl->ativo = 0;
        return -1;
    }
    if ((*t)[0] == MSG_AVISO) {
        char aviso_texto[BCF_TEXTO_MAX + 1];
        if (msg_aviso_ler(*t, *n, aviso_texto) == BCF_OK)
            info("AVISO do agente: %s", aviso_texto);
    }
    return 1;
}

/* Última linha do registro do agente (dados\agente.log) que contém 'trecho', ou "" se não houver. */
static void linha_do_registro(const char *trecho, char *saida, size_t cap)
{
    wchar_t caminho[MAX_PATH * 2];
    size_t n;
    uint8_t *b;
    char *achou = NULL, *p;
    saida[0] = 0;
    if (juntar3(caminho, MAX_PATH * 2, g_pasta, L"\\dados\\agente.log", NULL) != 0)
        return;
    b = ler_arquivo(caminho, &n);
    if (!b)
        return;
    b[n] = 0;
    for (p = (char *)b; (p = strstr(p, trecho)) != NULL; p++)
        achou = p;
    if (achou) {
        char *ini = achou, *fim = achou;
        while (ini > (char *)b && ini[-1] != '\n')
            ini--;
        while (*fim && *fim != '\r' && *fim != '\n')
            fim++;
        n = (size_t)(fim - ini) < cap - 1 ? (size_t)(fim - ini) : cap - 1;
        memcpy(saida, ini, n);
        saida[n] = 0;
    }
    free(b);
}

/* Conexão TCP de 127.0.0.2 que não manda nada (para ver que ela não prende o agente). INVALID_SOCKET se não deu. */
static SOCKET conexao_muda(void)
{
    struct sockaddr_in de, para;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return s;
    memset(&de, 0, sizeof(de));
    de.sin_family = AF_INET;
    de.sin_addr.s_addr = htonl(IP_MUDO);
    memset(&para, 0, sizeof(para));
    para.sin_family = AF_INET;
    para.sin_port = htons(BCF_PORTA);
    para.sin_addr.s_addr = htonl(IP_LOCAL);
    if (bind(s, (struct sockaddr *)&de, sizeof(de)) != 0 || connect(s, (struct sockaddr *)&para, sizeof(para)) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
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

/* ======================== Transferências (lado de quem manda) ======================== */

typedef struct fonte_mem {
    const uint8_t *const *dados;
    const size_t *tamanhos;
    uint32_t atual;
    size_t pos;
} fonte_mem;

static int fm_abrir(void *ctx, uint32_t i)
{
    fonte_mem *f = ctx;
    f->atual = i;
    f->pos = 0;
    return 0;
}

static int fm_ler(void *ctx, uint8_t *d, size_t max, size_t *lidos)
{
    fonte_mem *f = ctx;
    size_t resta = f->tamanhos[f->atual] - f->pos, n = resta < max ? resta : max;
    if (n)
        memcpy(d, f->dados[f->atual] + f->pos, n);
    f->pos += n;
    *lidos = n;
    return 0;
}

static void fm_fechar(void *ctx)
{
    (void)ctx;
}

/* Manda uma transferência inteira e espera TRANSF_RESULTADO. Devolve a situação (0..4) ou -1. */
static int transferir(cliente *cl, uint32_t id, uint8_t motivo, uint16_t x, uint16_t y, const transf_item *itens,
                      uint32_t n, const uint8_t *const *dados, const size_t *tamanhos, char texto[BCF_TEXTO_MAX + 1])
{
    transf_enviador env;
    transf_fonte f;
    fonte_mem fm = {dados, tamanhos, 0, 0};
    transf_evento ev;
    uint8_t *q;
    size_t nq;
    const uint8_t *t;
    size_t nt;
    int r = -1;
    texto[0] = 0;
    f.ctx = &fm;
    f.abrir = fm_abrir;
    f.ler = fm_ler;
    f.fechar = fm_fechar;
    transf_enviador_iniciar(&env);
    if (transf_enviador_comecar(&env, &f, id, motivo, x, y, itens, n) != BCF_OK)
        goto fim;
    while (transf_enviador_proxima(&env, &q, &nq) == 1)
        if (!cl->ativo || quadro_enviar(&cl->s, q, nq) != BCF_OK) {
            cl->ativo = 0;
            goto fim;
        }
    for (;;) {
        int k = receber_ate(cl, 20000, MSG_TRANSF_RESULTADO, MSG_TRANSF_CANCELAR, &t, &nt);
        if (k != 1)
            goto fim;
        if (transf_enviador_mensagem(&env, t, nt, &ev) != BCF_OK)
            goto fim;
        if (ev.tipo == TRANSF_EV_TERMINOU) {
            r = ev.situacao;
            break;
        }
        if (ev.tipo == TRANSF_EV_CANCELADA) {
            r = TRANSF_CANCELADO;
            break;
        }
    }
    memcpy(texto, ev.texto, BCF_TEXTO_MAX + 1);
fim:
    transf_enviador_liberar(&env);
    return r;
}

/* ======================== Passo 5: tela ======================== */

/* Marca os ladrilhos cobertos pelos retângulos da TELA. Devolve a quantidade de retângulos ou -1. */
static int cobrir(const uint8_t *t, size_t n, uint16_t l, uint16_t a, uint8_t *cobertos)
{
    leitor r;
    size_t tx = ((size_t)l + 63) / 64;
    uint16_t q;
    leitor_iniciar(&r, t, n);
    leitor_u8(&r);
    leitor_u16(&r);
    leitor_u16(&r);
    q = leitor_u16(&r);
    for (uint16_t i = 0; i < q && !r.erro; i++) {
        uint16_t x = leitor_u16(&r), y = leitor_u16(&r), w = leitor_u16(&r), h = leitor_u16(&r);
        uint32_t tam;
        leitor_u8(&r);
        tam = leitor_u32(&r);
        leitor_bytes(&r, tam);
        if (r.erro || w == 0 || h == 0 || (uint32_t)x + w > l || (uint32_t)y + h > a)
            return -1;
        for (size_t ty = y / 64u; ty <= (size_t)(y + h - 1) / 64u; ty++)
            for (size_t i2 = x / 64u; i2 <= (size_t)(x + w - 1) / 64u; i2++)
                cobertos[ty * tx + i2] = 1;
    }
    return r.erro ? -1 : q;
}

/*
 * Pede a tela inteira (PEDIR_TELA 1) e depois só as mudanças (0), até cobrir todos os ladrilhos (até 6 TELAs).
 * *quadro é alocado na primeira vez. Devolve quantos ladrilhos foram cobertos (*total = todos), ou -1 se a TELA não
 * chegou ou veio errada (já relatado como FALHOU no passo).
 */
static long pedir_tela_inteira(cliente *cl, int passo, uint8_t **quadro, uint16_t *l, uint16_t *a, int *rets,
                               int *mensagens, size_t *total)
{
    uint8_t pedido[MSG_PEDIR_TELA_TAM], *cobertos = NULL;
    const uint8_t *t;
    size_t nt, cob = 0, nl = 0;
    uint16_t q = 0;
    *rets = *mensagens = 0;
    *total = 0;
    for (int rodada = 0; rodada < 6; rodada++) {
        int r;
        mandar(cl, pedido, msg_pedir_tela_montar(pedido, rodada == 0));
        r = receber_ate(cl, 5000, MSG_TELA, -1, &t, &nt);
        if (r != 1) {
            falhou(passo, "a TELA não chegou em 5 s (%s)", r == 0 ? "tempo esgotado" : "a conexão caiu");
            goto erro;
        }
        (*mensagens)++;
        if (msg_tela_ler_cabecalho(t, nt, l, a, &q) != BCF_OK) {
            falhou(passo, "cabeçalho da TELA inválido");
            goto erro;
        }
        if (!*quadro) {
            if (*l != cl->bv.largura || *a != cl->bv.altura) {
                falhou(passo, "TELA de %ux%u, mas o BEM-VINDO disse %ux%u", *l, *a, cl->bv.largura, cl->bv.altura);
                goto erro;
            }
            *quadro = calloc(tela_bytes(*l, *a), 1);
        }
        if (!cobertos) {
            nl = ((size_t)*l + 63) / 64 * (((size_t)*a + 63) / 64);
            cobertos = calloc(nl, 1);
        }
        if (!*quadro || !cobertos) {
            falhou(passo, "faltou memória no teste");
            goto erro;
        }
        if (tela_aplicar_retangulos(*quadro, *l, *a, t, nt) != BCF_OK) {
            falhou(passo, "a TELA não decodifica (tela_aplicar_retangulos recusou)");
            goto erro;
        }
        *rets += q;
        if (cobrir(t, nt, *l, *a, cobertos) < 0) {
            falhou(passo, "retângulo fora da tela");
            goto erro;
        }
        cob = 0;
        for (size_t i = 0; i < nl; i++)
            cob += cobertos[i];
        if (cob == nl)
            break;
        if (q == 0 && rodada == 0)
            break;  /* captura falhou no agente: a TELA veio vazia depois de 1 s */
    }
    free(cobertos);
    *total = nl;
    return (long)cob;
erro:
    free(cobertos);
    return -1;
}

static void passo_tela(cliente *cl)
{
    uint8_t *quadro = NULL;
    uint16_t l = 0, a = 0;
    size_t total = 0;
    int rets = 0, mensagens = 0, preta = 1;
    long cob;
    uint64_t t0 = rede_agora_ms();
    if (!cl->ativo) {
        falhou(5, "sem sessão (o passo 4 falhou)");
        return;
    }
    cob = pedir_tela_inteira(cl, 5, &quadro, &l, &a, &rets, &mensagens, &total);
    if (cob < 0)
        goto fim;
    for (size_t i = 0; i < (size_t)l * a && preta; i++)
        if (quadro[4 * i] | quadro[4 * i + 1] | quadro[4 * i + 2])
            preta = 0;
    if (rets == 0) {
        if (!g_amb.captura)
            aviso(5, "o agente mandou TELA vazia (a captura falhou), e o próprio teste também não consegue capturar "
                     "a tela aqui (sessão sem área de trabalho visível)");
        else
            falhou(5, "o agente mandou TELA vazia (captura falhou), mas o próprio teste consegue capturar a tela");
        goto fim;
    }
    if ((size_t)cob != total) {
        falhou(5, "a tela inteira não veio: %ld de %lu ladrilhos em %d mensagens", cob, (unsigned long)total,
               mensagens);
        goto fim;
    }
    ok(5, "tela inteira %ux%u decodificada: %d retângulo(s) em %d mensagem(ns), %lu ms%s", l, a, rets, mensagens,
       (unsigned long)(rede_agora_ms() - t0), preta ? " (imagem toda preta)" : "");

    /* PEDIR_TELA 1 de novo (o "Atualizar a tela" do PC): mesmo com a tela parada, vem toda outra vez. */
    t0 = rede_agora_ms();
    cob = pedir_tela_inteira(cl, 5, &quadro, &l, &a, &rets, &mensagens, &total);
    if (cob >= 0 && (size_t)cob == total)
        ok(5, "PEDIR_TELA 1 depois da primeira TELA trouxe a tela inteira de novo: %d retângulo(s) em %d "
              "mensagem(ns), %lu ms", rets, mensagens, (unsigned long)(rede_agora_ms() - t0));
    else if (cob >= 0)
        falhou(5, "PEDIR_TELA 1 depois da primeira TELA trouxe só %ld de %lu ladrilhos", cob, (unsigned long)total);
fim:
    free(quadro);
}

/* ======================== Passo 6: mouse ======================== */

static int mouse_em(cliente *cl, uint16_t x, uint16_t y, POINT *visto)
{
    uint8_t m[MSG_MOUSE_TAM];
    msg_mouse mm = {x, y, 0, 0};
    uint64_t fim;
    mandar(cl, m, msg_mouse_montar(m, &mm));
    fim = rede_agora_ms() + 3000;
    visto->x = visto->y = -1;
    while (rede_agora_ms() < fim) {
        Sleep(50);
        if (GetCursorPos(visto) && labs(visto->x - x) <= 1 && labs(visto->y - y) <= 1)
            return 1;
    }
    return 0;
}

static void passo_mouse(cliente *cl)
{
    uint16_t x1, y1, x2, y2;
    POINT p1, p2;
    int r1, r2;
    if (!cl->ativo) {
        falhou(6, "sem sessão (o passo 4 falhou)");
        return;
    }
    x1 = (uint16_t)(cl->bv.largura / 2 + 13);
    y1 = (uint16_t)(cl->bv.altura / 2 + 7);
    x2 = (uint16_t)(cl->bv.largura / 3);
    y2 = (uint16_t)(cl->bv.altura / 4);
    r1 = mouse_em(cl, x1, y1, &p1);
    r2 = mouse_em(cl, x2, y2, &p2);
    if (r1 && r2)
        ok(6, "MOUSE levou o cursor a (%u, %u) e (%u, %u) (GetCursorPos confere, tolerância 1 pixel)", x1, y1, x2, y2);
    else if (!g_amb.cursor || !g_amb.desktop_entrada)
        aviso(6, "o cursor não foi para (%u, %u)/(%u, %u) (visto (%ld, %ld)/(%ld, %ld)), e o próprio teste também "
                 "não controla o cursor nesta sessão (sem área de trabalho de entrada)",
              x1, y1, x2, y2, p1.x, p1.y, p2.x, p2.y);
    else
        falhou(6, "pedido (%u, %u) e (%u, %u), GetCursorPos deu (%ld, %ld) e (%ld, %ld)", x1, y1, x2, y2, p1.x, p1.y,
               p2.x, p2.y);
}

/* ======================== Passo 7: segunda conexão ======================== */

static void passo_ocupada(cliente *cl, const char *nome_esperado)
{
    cliente c2;
    procura_maquina m;
    uint8_t pedido[MSG_PEDIR_TELA_TAM];
    const uint8_t *t;
    size_t nt;
    uint64_t t0;
    int r, ocupada_udp;
    if (!cl->ativo) {
        falhou(7, "sem sessão (o passo 4 falhou)");
        return;
    }
    t0 = rede_agora_ms();
    r = cliente_conectar(&c2, NULL, NULL, NULL);
    if (r != BCF_OK)
        falhou(7, "a segunda conexão não recebeu DESAFIO: %s", bcf_texto_erro(r));
    else if (c2.d.situacao != SITUACAO_OCUPADA)
        falhou(7, "a segunda conexão recebeu situação %d (esperada 4)", c2.d.situacao);
    else if (strcmp(c2.d.nome, nome_esperado) != 0)
        falhou(7, "nome no DESAFIO: '%s' (esperado '%s')", c2.d.nome, nome_esperado);
    else
        ok(7, "segunda conexão ao mesmo tempo recebeu situação 4 (\"%s\") em %lu ms",
           bcf_texto_situacao(c2.d.situacao), (unsigned long)(rede_agora_ms() - t0));
    cliente_fechar(&c2);
    ocupada_udp = procurar(&m, 1500) ? m.ocupada : -1;
    if (ocupada_udp != 1)
        falhou(7, "a procura durante a sessão devia dizer ocupada = 1 (veio %d)", ocupada_udp);
    /* A primeira continua: pede a tela de novo e tem de responder em até ~1 s. */
    t0 = rede_agora_ms();
    mandar(cl, pedido, msg_pedir_tela_montar(pedido, 0));
    r = receber_ate(cl, 4000, MSG_TELA, -1, &t, &nt);
    if (r == 1)
        ok(7, "a primeira sessão continua funcionando (TELA em %lu ms; procura diz ocupada)",
           (unsigned long)(rede_agora_ms() - t0));
    else
        falhou(7, "a primeira sessão parou de responder depois da segunda conexão");
}

/* ======================== Passo 8: texto ======================== */

static void passo_texto(cliente *cl)
{
    uint8_t aleat[6], *msg;
    char hx[13], texto8[160];
    wchar_t *esperado, *lido = NULL;
    const uint8_t *t;
    size_t nt, n8;
    const char *recebido;
    size_t nrec;
    uint64_t fim;
    int r, achou = 0;
    if (!cl->ativo) {
        falhou(8, "sem sessão (o passo 4 falhou)");
        return;
    }
    /* PC -> máquina */
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), hx);
    snprintf(texto8, sizeof(texto8), "BCF Viewer e2e: ação, coração e “aspas” — %s", hx);
    n8 = strlen(texto8);
    esperado = largo_de(texto8);
    msg = malloc(MSG_AREA_TEXTO_CABECALHO + n8);
    if (!esperado || !msg) {
        falhou(8, "faltou memória no teste");
        free(esperado);
        free(msg);
        return;
    }
    mandar(cl, msg, msg_area_texto_montar(msg, texto8, n8));
    fim = rede_agora_ms() + 5000;
    while (!achou && rede_agora_ms() < fim) {
        Sleep(100);
        free(lido);
        lido = area_ler_texto();
        achou = lido && wcscmp(lido, esperado) == 0;
    }
    if (achou)
        ok(8, "AREA_TEXTO do PC chegou na área de transferência da máquina (com acentos)");
    else if (!g_amb.area)
        aviso(8, "o texto não apareceu na área de transferência, e o próprio teste também não consegue usar a área "
                 "de transferência nesta sessão");
    else
        falhou(8, "o texto mandado não apareceu na área de transferência do Windows em 5 s");
    /* O agente não pode devolver o que ele mesmo escreveu (eco). */
    cl->textos = 0;
    r = receber_ate(cl, 1200, MSG_AREA_TEXTO, -1, &t, &nt);
    if (r == 1)
        falhou(8, "o agente mandou AREA_TEXTO de volta (eco do que ele mesmo escreveu)");
    else if (r < 0)
        falhou(8, "a conexão caiu");
    else if (achou)
        ok(8, "sem eco: o agente não devolveu o texto que ele mesmo pôs");
    free(lido);
    free(esperado);
    free(msg);

    /* máquina -> PC */
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), hx);
    snprintf(texto8, sizeof(texto8), "copiado na máquina: São João %s", hx);
    esperado = largo_de(texto8);
    if (!esperado || !por_texto(esperado)) {
        if (!g_amb.area)
            aviso(8, "o teste não conseguiu pôr texto na área de transferência (limitação desta sessão)");
        else
            falhou(8, "o teste não conseguiu pôr texto na área de transferência");
        free(esperado);
        return;
    }
    free(esperado);
    achou = 0;
    fim = rede_agora_ms() + 5000;
    while (!achou) {
        uint64_t agora = rede_agora_ms();
        if (agora >= fim)
            break;
        r = receber_ate(cl, (uint32_t)(fim - agora), MSG_AREA_TEXTO, -1, &t, &nt);
        if (r != 1)
            break;
        achou = msg_area_texto_ler(t, nt, &recebido, &nrec) == BCF_OK && nrec == strlen(texto8)
            && memcmp(recebido, texto8, nrec) == 0;
    }
    if (achou)
        ok(8, "texto posto na área de transferência da máquina chegou ao PC como AREA_TEXTO");
    else if (!g_amb.area)
        aviso(8, "não chegou AREA_TEXTO, mas a área de transferência não funciona nesta sessão nem para o teste");
    else
        falhou(8, "o texto posto na área de transferência não chegou como AREA_TEXTO em 5 s");
}

/* ======================== Passo 9: copiar e colar arquivos ======================== */

static struct {
    int certo;
    DWORD erro;
    int n;
    wchar_t caminhos[8][1024];
} g_colado;

/* Linha separada: pede o CF_HDROP como um programa que cola (o agente só entrega depois de receber pela rede). */
static DWORD WINAPI colar_linha(void *p)
{
    (void)p;
    for (int i = 0; i < 40; i++) {
        if (OpenClipboard(NULL)) {
            HDROP h = GetClipboardData(CF_HDROP);
            if (h) {
                UINT n = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0);
                for (UINT k = 0; k < n && g_colado.n < 8; k++)
                    if (DragQueryFileW(h, k, g_colado.caminhos[g_colado.n], 1024))
                        g_colado.n++;
                g_colado.certo = 1;
            } else {
                g_colado.erro = GetLastError();
            }
            CloseClipboard();
            return 0;
        }
        Sleep(25);
    }
    g_colado.erro = GetLastError();
    return 0;
}

static const wchar_t *ultimo_nome(const wchar_t *c)
{
    const wchar_t *n = c;
    for (const wchar_t *p = c; *p; p++)
        if (*p == L'\\' && p[1])
            n = p + 1;
    return n;
}

static void passo_arquivos(cliente *cl)
{
    static const char um[] = "Primeiro arquivo do teste e2e do BCF Viewer\r\n";
    static const char dentro[] = "Arquivo dentro da pasta (ação)\r\n";
    const uint32_t G = 0x80E2E001u;   /* ids do viewer têm o bit 31 ligado */
    uint8_t *dois = malloc(300000), *q = NULL;
    const uint8_t *dados[4];
    size_t tamanhos[4], nq, nt;
    transf_item itens[4] = {
        {sizeof(um) - 1, 0, "um.txt"},
        {300000, 0, "dois.bin"},
        {0, ITEM_PASTA, "pasta-ação"},
        {sizeof(dentro) - 1, 0, "pasta-ação/dentro.txt"},
    };
    const uint8_t *t;
    char texto[BCF_TEXTO_MAX + 1], nome8[512];
    HANDLE linha = NULL;
    UINT cf_efeito = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    DWORD efeito = 0;
    uint32_t g;
    uint64_t fim;
    int r, conferidos = 0, tem_hdrop = 0;
    memset(&g_colado, 0, sizeof(g_colado));
    if (!cl->ativo) {
        falhou(9, "sem sessão (o passo 4 falhou)");
        free(dois);
        return;
    }
    if (!dois) {
        falhou(9, "faltou memória no teste");
        return;
    }
    aleatorio(dois, 300000);
    dados[0] = (const uint8_t *)um;
    dados[1] = dois;
    dados[2] = NULL;
    dados[3] = (const uint8_t *)dentro;
    for (int i = 0; i < 4; i++)
        tamanhos[i] = (size_t)itens[i].tamanho;

    if (msg_area_arquivos_montar(G, itens, 4, &q, &nq) != BCF_OK || quadro_enviar(&cl->s, q, nq) != BCF_OK) {
        free(q);
        falhou(9, "não foi possível mandar AREA_ARQUIVOS");
        goto fim;
    }
    free(q);
    /* A máquina põe o CF_HDROP sob demanda e o "Preferred DropEffect" = cópia. */
    fim = rede_agora_ms() + 5000;
    while (!tem_hdrop && rede_agora_ms() < fim) {
        Sleep(100);
        tem_hdrop = IsClipboardFormatAvailable(CF_HDROP);
    }
    if (!tem_hdrop) {
        if (!g_amb.area)
            aviso(9, "CF_HDROP não apareceu, mas a área de transferência não funciona nesta sessão nem para o teste");
        else
            falhou(9, "depois de AREA_ARQUIVOS, a área de transferência não passou a ter CF_HDROP");
        goto fim;
    }
    if (OpenClipboard(NULL)) {
        HANDLE h = GetClipboardData(cf_efeito);
        const DWORD *e = h ? GlobalLock(h) : NULL;
        if (e) {
            efeito = *e;
            GlobalUnlock(h);
        }
        CloseClipboard();
    }
    if (efeito == 1)
        ok(9, "CF_HDROP sob demanda posto, com Preferred DropEffect = DROPEFFECT_COPY");
    else
        falhou(9, "Preferred DropEffect = %lu (esperado 1, cópia)", (unsigned long)efeito);

    /* "Colar": outra linha pede o CF_HDROP; o agente pede os arquivos (PEDIR_ARQUIVOS) e o teste manda. */
    linha = CreateThread(NULL, 0, colar_linha, NULL, 0, NULL);
    if (!linha) {
        falhou(9, "CreateThread falhou");
        goto fim;
    }
    r = receber_ate(cl, 10000, MSG_PEDIR_ARQUIVOS, -1, &t, &nt);
    if (r != 1 || msg_pedir_arquivos_ler(t, nt, &g) != BCF_OK) {
        falhou(9, "o agente não mandou PEDIR_ARQUIVOS depois do GetClipboardData(CF_HDROP)");
        goto fim;
    }
    if (g != G) {
        falhou(9, "PEDIR_ARQUIVOS da geração %lu (esperada %lu)", (unsigned long)g, (unsigned long)G);
        goto fim;
    }
    r = transferir(cl, G, TRANSF_MOTIVO_COLAR, 0, 0, itens, 4, dados, tamanhos, texto);
    if (r != TRANSF_FEITO) {
        falhou(9, "transferência para o colar: situação %d (%s)", r, r >= 0 ? texto : "sem resposta");
        goto fim;
    }
    if (WaitForSingleObject(linha, 20000) != WAIT_OBJECT_0) {
        falhou(9, "GetClipboardData(CF_HDROP) não voltou em 20 s depois da transferência");
        goto fim;
    }
    if (!g_colado.certo) {
        falhou(9, "GetClipboardData(CF_HDROP) devolveu nada (erro %lu)", (unsigned long)g_colado.erro);
        goto fim;
    }
    if (g_colado.n != 3) {
        falhou(9, "o CF_HDROP entregue tem %d itens (esperados 3: um.txt, dois.bin, pasta-ação)", g_colado.n);
        goto fim;
    }
    for (int i = 0; i < g_colado.n; i++) {
        wchar_t sub[1100];
        utf8_de(ultimo_nome(g_colado.caminhos[i]), nome8, sizeof(nome8));
        if (strcmp(nome8, "um.txt") == 0) {
            conferidos += arquivo_igual(g_colado.caminhos[i], dados[0], tamanhos[0]);
        } else if (strcmp(nome8, "dois.bin") == 0) {
            conferidos += arquivo_igual(g_colado.caminhos[i], dados[1], tamanhos[1]);
        } else if (strcmp(nome8, "pasta-ação") == 0) {
            DWORD a = GetFileAttributesW(g_colado.caminhos[i]);
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)
                && wcslen(g_colado.caminhos[i]) + 16 < 1100) {
                wcscpy(sub, g_colado.caminhos[i]);
                wcscat(sub, L"\\dentro.txt");
                conferidos += arquivo_igual(sub, dados[3], tamanhos[3]);
            }
        }
    }
    utf8_de(g_colado.caminhos[0], nome8, sizeof(nome8));
    if (conferidos == 3)
        ok(9, "colar: PEDIR_ARQUIVOS respondido pela rede e os 3 itens (2 arquivos e 1 pasta com arquivo) estão "
              "certos na pasta temporária (%s)", nome8);
    else
        falhou(9, "colar: só %d de 3 itens com o conteúdo certo (primeiro: %s)", conferidos, nome8);
    /* A pasta temporária do agente é a dele (<pasta do agente>\temp), não o %TEMP% do usuário. */
    if (g_temp_agente[0] && _wcsnicmp(g_colado.caminhos[0], g_temp_agente, wcslen(g_temp_agente)) == 0)
        ok(9, "a pasta temporária do colar fica em <pasta do agente>\\temp");
    else
        falhou(9, "a pasta temporária do colar (%s) não está em <pasta do agente>\\temp", nome8);
fim:
    if (linha) {
        if (WaitForSingleObject(linha, 0) != WAIT_OBJECT_0)
            info("(a linha que colava ficou presa em GetClipboardData; ela acaba com o agente)");
        CloseHandle(linha);
    }
    free(dois);
}

/* ======================== Passo 10: soltar ======================== */

/* 1 = a lista de acesso do arquivo tem uma entrada para Todos (S-1-1-0); 0 = não tem; -1 = não deu para ler.
 * *protegida = a lista não herda da pasta (SE_DACL_PROTECTED). */
static int acesso_de_todos(wchar_t *caminho, int *protegida)
{
    BYTE todos[SECURITY_MAX_SID_SIZE];
    DWORD tam = sizeof(todos), rev = 0;
    PACL dacl = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    SECURITY_DESCRIPTOR_CONTROL ctl = 0;
    int tem = 0;
    *protegida = 0;
    if (!CreateWellKnownSid(WinWorldSid, NULL, todos, &tam))
        return -1;
    if (GetNamedSecurityInfoW(caminho, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd)
        != ERROR_SUCCESS)
        return -1;
    if (GetSecurityDescriptorControl(sd, &ctl, &rev))
        *protegida = (ctl & SE_DACL_PROTECTED) != 0;
    for (DWORD i = 0; dacl && i < dacl->AceCount; i++) {
        ACE_HEADER *h = NULL;
        if (GetAce(dacl, i, (void **)&h) && h->AceType == ACCESS_ALLOWED_ACE_TYPE
            && EqualSid((PSID) & ((ACCESS_ALLOWED_ACE *)h)->SidStart, todos))
            tem = 1;
    }
    LocalFree(sd);
    return tem;
}

/* Ponto da tela em cima da Área de Trabalho (ou, se não houver, de algo que não seja uma pasta do Explorador). */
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
            utf8_de(classe, classe8, cap);
        } else if (!achou_outro && wcscmp(classe, L"CabinetWClass") != 0) {
            escolhido = candidatos[i];
            achou_outro = 1;
            utf8_de(classe, classe8, cap);
        }
    }
    return escolhido;
}

static void passo_soltar(cliente *cl)
{
    uint8_t aleat[4];
    char hx[9], nome[64], nome2[64], conteudo[128], classe8[64], texto[BCF_TEXTO_MAX + 1];
    wchar_t *nome_w = NULL, *nome2_w = NULL, c1[MAX_PATH * 2], c2[MAX_PATH * 2];
    PWSTR desktop = NULL;
    transf_item item;
    const uint8_t *dados[1];
    size_t tamanhos[1];
    POINT pt;
    int r1, r2;
    if (!cl->ativo) {
        falhou(10, "sem sessão (o passo 4 falhou)");
        return;
    }
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desktop)) || !desktop) {
        falhou(10, "o teste não achou a Área de Trabalho (SHGetKnownFolderPath)");
        return;
    }
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), hx);
    snprintf(nome, sizeof(nome), "bcfv-e2e-soltar-%s.txt", hx);
    snprintf(nome2, sizeof(nome2), "bcfv-e2e-soltar-%s (2).txt", hx);
    snprintf(conteudo, sizeof(conteudo), "Arquivo solto pelo teste e2e do BCF Viewer (%s)\r\n", hx);
    nome_w = largo_de(nome);
    nome2_w = largo_de(nome2);
    c1[0] = c2[0] = 0;
    if (!nome_w || !nome2_w || juntar3(c1, MAX_PATH * 2, desktop, L"\\", nome_w) != 0
        || juntar3(c2, MAX_PATH * 2, desktop, L"\\", nome2_w) != 0) {
        falhou(10, "caminho da Área de Trabalho longo demais");
        goto fim;
    }
    item.tamanho = strlen(conteudo);
    item.flags = 0;
    item.caminho = nome;
    dados[0] = (const uint8_t *)conteudo;
    tamanhos[0] = strlen(conteudo);
    pt = ponto_da_area_de_trabalho(cl->bv.largura, cl->bv.altura, classe8, sizeof(classe8));
    info("soltando em (%ld, %ld), janela embaixo: %s", pt.x, pt.y, classe8);

    r1 = transferir(cl, 0xC0005001u, TRANSF_MOTIVO_SOLTAR, (uint16_t)pt.x, (uint16_t)pt.y, &item, 1, dados, tamanhos,
                    texto);
    if (r1 != TRANSF_FEITO)
        falhou(10, "soltar: situação %d (%s)", r1, r1 >= 0 ? texto : "sem resposta");
    else if (strcmp(texto, "Área de Trabalho") != 0)
        falhou(10, "soltar: TRANSF_RESULTADO disse '%s' (esperado 'Área de Trabalho')", texto);
    else if (!arquivo_igual(c1, dados[0], tamanhos[0]))
        falhou(10, "TRANSF_RESULTADO certo, mas o arquivo não está na Área de Trabalho com o conteúdo certo");
    else
        ok(10, "arquivo solto apareceu na Área de Trabalho (%s)", nome);
    /* Permissões: o arquivo veio da pasta temp do agente (criada no passo 1 com "Todos: leitura") e tem de ficar só
     * com as que herda da Área de Trabalho, como um arquivo novo criado nela. */
    if (r1 == TRANSF_FEITO) {
        wchar_t ref[MAX_PATH * 2];
        int prot = 0, prot_ref = 0, tem, tem_ref = -1;
        HANDLE h;
        if (juntar3(ref, MAX_PATH * 2, desktop, L"\\bcfv-e2e-referencia-", nome_w) == 0
            && (h = CreateFileW(ref, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL)) != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            tem_ref = acesso_de_todos(ref, &prot_ref);
            DeleteFileW(ref);
        }
        tem = acesso_de_todos(c1, &prot);
        if (tem < 0 || tem_ref < 0)
            falhou(10, "não deu para ler as permissões do arquivo solto ou do de referência");
        else if (prot || tem != tem_ref)
            falhou(10, "o arquivo solto ficou com as permissões da pasta temp do agente (%s%s), não com as da Área "
                       "de Trabalho", tem ? "tem 'Todos: leitura'" : "sem 'Todos'", prot ? ", sem herança" : "");
        else if (!g_temp_com_todos)
            aviso(10, "o arquivo solto herda as permissões da Área de Trabalho, mas a pasta temp do agente não pôde "
                      "ser criada com 'Todos: leitura' (a diferença não aparece)");
        else
            ok(10, "o arquivo solto ficou só com as permissões herdadas da Área de Trabalho (as da pasta temp do "
                   "agente não foram junto)");
    }

    /* De novo, com o mesmo nome: tem de virar "nome (2).txt". */
    r2 = transferir(cl, 0xC0005002u, TRANSF_MOTIVO_SOLTAR, (uint16_t)pt.x, (uint16_t)pt.y, &item, 1, dados, tamanhos,
                    texto);
    if (r1 == TRANSF_FEITO) {
        if (r2 == TRANSF_FEITO && arquivo_igual(c2, dados[0], tamanhos[0]) && arquivo_igual(c1, dados[0], tamanhos[0]))
            ok(10, "o mesmo nome de novo virou \"bcfv-e2e-soltar-%s (2).txt\" sem apagar o primeiro", hx);
        else
            falhou(10, "soltar com nome repetido: situação %d (%s), \"(2)\" %s", r2, r2 >= 0 ? texto : "sem resposta",
                   GetFileAttributesW(c2) != INVALID_FILE_ATTRIBUTES ? "existe" : "não existe");
    }
fim:
    if (desktop) {
        /* Limpa a Área de Trabalho do runner. */
        if (c1[0])
            DeleteFileW(c1);
        if (c2[0])
            DeleteFileW(c2);
        CoTaskMemFree(desktop);
    }
    free(nome_w);
    free(nome2_w);
}

/* ======================== Passo 11: arquivos da máquina para o PC ======================== */

#define DT_MAX 8

/* Disco em memória do lado do "PC" (transf_disco do receptor). */
typedef struct disco_teste {
    int n, aberto, comecou, desistiu;
    char nome[DT_MAX][CAMINHO_MAX + 1];
    int pasta[DT_MAX];
    uint8_t *dados[DT_MAX];
    size_t tam[DT_MAX], esperado[DT_MAX];
} disco_teste;

static void dt_esvaziar(disco_teste *d)
{
    for (int i = 0; i < d->n; i++)
        free(d->dados[i]);
    d->n = 0;
    d->aberto = -1;
}

static int dt_novo(disco_teste *d, const char *c, int pasta, uint64_t tamanho)
{
    if (d->n >= DT_MAX || tamanho > 64u * 1024u * 1024u)
        return -1;
    snprintf(d->nome[d->n], sizeof(d->nome[0]), "%s", c);
    d->pasta[d->n] = pasta;
    d->tam[d->n] = 0;
    d->esperado[d->n] = (size_t)tamanho;
    d->dados[d->n] = pasta ? NULL : malloc(tamanho ? (size_t)tamanho : 1);
    if (!pasta && !d->dados[d->n])
        return -1;
    return d->n++;
}

static int dt_comecar(void *ctx, uint32_t id, uint64_t total)
{
    disco_teste *d = ctx;
    (void)id;
    (void)total;
    dt_esvaziar(d);
    d->comecou++;
    return 0;
}

static int dt_criar_pasta(void *ctx, const char *c)
{
    return dt_novo(ctx, c, 1, 0) < 0 ? TRANSF_ERRO_GRAVAR : 0;
}

static int dt_abrir(void *ctx, const char *c, uint64_t tamanho)
{
    disco_teste *d = ctx;
    int i = dt_novo(d, c, 0, tamanho);
    if (i < 0)
        return TRANSF_ERRO_GRAVAR;
    d->aberto = i;
    return 0;
}

static int dt_escrever(void *ctx, const uint8_t *p, size_t n)
{
    disco_teste *d = ctx;
    if (d->aberto < 0 || d->tam[d->aberto] + n > d->esperado[d->aberto])
        return TRANSF_ERRO_GRAVAR;
    memcpy(d->dados[d->aberto] + d->tam[d->aberto], p, n);
    d->tam[d->aberto] += n;
    return 0;
}

static int dt_fechar(void *ctx)
{
    ((disco_teste *)ctx)->aberto = -1;
    return 0;
}

static void dt_desistir(void *ctx)
{
    disco_teste *d = ctx;
    dt_esvaziar(d);
    d->desistiu++;
}

/*
 * Manda PEDIR_ARQUIVOS(g) e recebe a transferência inteira no disco de teste (como o viewer, sem aceitar soltar);
 * no fim responde TRANSF_RESULTADO FEITO. 1 = terminou; 0 = veio TRANSF_CANCELAR(g) (texto em 'motivo');
 * -1 = erro (em 'motivo').
 */
static int receber_copia(cliente *cl, uint32_t g, disco_teste *dt, char *motivo, size_t cap)
{
    transf_receptor rec;
    transf_disco td;
    uint8_t p[MSG_PEDIR_ARQUIVOS_TAM], res[MSG_TRANSF_RESULTADO_MAX];
    uint64_t fim = rede_agora_ms() + 60000;
    td.ctx = dt;
    td.comecar = dt_comecar;
    td.criar_pasta = dt_criar_pasta;
    td.abrir = dt_abrir;
    td.escrever = dt_escrever;
    td.fechar = dt_fechar;
    td.desistir = dt_desistir;
    transf_receptor_iniciar(&rec, &td, 0);
    snprintf(motivo, cap, "?");
    if (mandar(cl, p, msg_pedir_arquivos_montar(p, g)) != 0) {
        snprintf(motivo, cap, "a conexão caiu");
        return -1;
    }
    for (;;) {
        const uint8_t *t;
        size_t n;
        transf_evento ev;
        uint64_t agora = rede_agora_ms();
        int r = agora < fim ? receber_um(cl, (uint32_t)(fim - agora), &t, &n) : 0;
        if (r <= 0) {
            snprintf(motivo, cap, "%s", r == 0 ? "tempo esgotado (60 s)" : "a conexão caiu");
            transf_receptor_encerrar(&rec);
            return -1;
        }
        if (t[0] < MSG_TRANSF_INICIO || t[0] > MSG_TRANSF_CANCELAR)
            continue;
        if (transf_receptor_mensagem(&rec, t, n, &ev) != BCF_OK) {
            snprintf(motivo, cap, "mensagem de transferência fora do protocolo (tipo 0x%02x)", t[0]);
            return -1;
        }
        if (ev.n_resposta && quadro_enviar(&cl->s, ev.resposta, ev.n_resposta) != BCF_OK)
            cl->ativo = 0;
        if (ev.tipo == TRANSF_EV_TERMINOU) {
            mandar(cl, res, msg_transf_resultado_montar(res, g, TRANSF_FEITO, "e2e"));
            return 1;
        }
        if (ev.tipo == TRANSF_EV_FALHOU) {
            snprintf(motivo, cap, "o teste recusou a transferência: %s", ev.texto);
            return -1;
        }
        if (ev.tipo == TRANSF_EV_CANCELADA && ev.id == g) {
            snprintf(motivo, cap, "%s", ev.texto);
            return 0;
        }
    }
}

/* Confere o que chegou: os 4 itens na ordem certa (pastas abertas logo depois delas) e o conteúdo. */
static int copia_certa(const disco_teste *dt, const char *const *nomes, const int *pastas, const uint8_t *const *dados,
                       const size_t *tamanhos, char *erro, size_t cap)
{
    if (dt->n != 4) {
        snprintf(erro, cap, "chegaram %d itens (esperados 4)", dt->n);
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        if (strcmp(dt->nome[i], nomes[i]) != 0 || dt->pasta[i] != pastas[i]) {
            snprintf(erro, cap, "item %d: '%s'%s (esperado '%s'%s)", i, dt->nome[i], dt->pasta[i] ? " (pasta)" : "",
                     nomes[i], pastas[i] ? " (pasta)" : "");
            return 0;
        }
        if (!pastas[i] && (dt->tam[i] != tamanhos[i] || memcmp(dt->dados[i], dados[i], tamanhos[i]) != 0)) {
            snprintf(erro, cap, "conteúdo de '%s' diferente (%lu bytes, esperados %lu)", nomes[i],
                     (unsigned long)dt->tam[i], (unsigned long)tamanhos[i]);
            return 0;
        }
    }
    return 1;
}

static int gravar_arquivo(const wchar_t *caminho, const void *dados, size_t n)
{
    DWORD escritos = 0;
    HANDLE h = CreateFileW(caminho, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    BOOL certo;
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    certo = WriteFile(h, dados, (DWORD)n, &escritos, NULL) && escritos == n;
    CloseHandle(h);
    return certo;
}

static void passo_da_maquina(cliente *cl)
{
    static const char primeiro[] = "Copiado na máquina, colado no PC (e2e)\r\n";
    static const char dentro[] = "Arquivo dentro da subpasta\r\n";
    const size_t TAM_SEGUNDO = 4u * 1024u * 1024u;  /* 16 pedaços de 256 KiB: dá para cancelar no meio */
    const char *nomes[4] = {"primeiro.txt", "segundo.bin", "sub-ção", "sub-ção/dentro.txt"};
    const int pastas[4] = {0, 0, 1, 0};
    const uint8_t *dados[4];
    size_t tamanhos[4];
    uint8_t *segundo = malloc(TAM_SEGUNDO), b[MSG_TRANSF_CANCELAR_MAX];
    wchar_t base[MAX_PATH * 2], c[MAX_PATH * 2], sub[MAX_PATH * 2], lista[MAX_PATH * 6];
    msg_area_arquivos aa;
    transf_item item;
    disco_teste dt;
    char motivo[200], nome8[CAMINHO_MAX + 1];
    const uint8_t *t;
    size_t nt, pos = 0;
    uint32_t g = 0;
    uint64_t total = 0, fim;
    int r, achou = 0, ordem = 1, depois = 0, antes = 0, tela = 0;
    memset(&dt, 0, sizeof(dt));
    dt.aberto = -1;
    if (!cl->ativo) {
        falhou(11, "sem sessão (o passo 4 falhou)");
        free(segundo);
        return;
    }
    if (!segundo) {
        falhou(11, "faltou memória no teste");
        return;
    }
    aleatorio(segundo, TAM_SEGUNDO);
    dados[0] = (const uint8_t *)primeiro;
    dados[1] = segundo;
    dados[2] = NULL;
    dados[3] = (const uint8_t *)dentro;
    tamanhos[0] = sizeof(primeiro) - 1;
    tamanhos[1] = TAM_SEGUNDO;
    tamanhos[2] = 0;
    tamanhos[3] = sizeof(dentro) - 1;
    for (int i = 0; i < 4; i++)
        total += tamanhos[i];

    /* Pasta com 2 arquivos e 1 subpasta (com 1 arquivo), copiada "no Explorador" (CF_HDROP com os 3 itens). */
    if (juntar3(base, MAX_PATH * 2, g_pasta, L"\\copiar", NULL) != 0 || juntar3(sub, MAX_PATH * 2, base,
        L"\\sub-ção", NULL) != 0) {
        falhou(11, "caminho longo demais");
        goto fim;
    }
    CreateDirectoryW(base, NULL);
    CreateDirectoryW(sub, NULL);
    juntar3(c, MAX_PATH * 2, base, L"\\primeiro.txt", NULL);
    r = gravar_arquivo(c, primeiro, tamanhos[0]);
    wcscpy(lista + pos, c);
    pos += wcslen(c) + 1;
    juntar3(c, MAX_PATH * 2, base, L"\\segundo.bin", NULL);
    r = r && gravar_arquivo(c, segundo, TAM_SEGUNDO);
    wcscpy(lista + pos, c);
    pos += wcslen(c) + 1;
    wcscpy(lista + pos, sub);
    pos += wcslen(sub) + 1;
    lista[pos] = 0;
    juntar3(c, MAX_PATH * 2, sub, L"\\dentro.txt", NULL);
    r = r && gravar_arquivo(c, dentro, tamanhos[3]);
    if (!r) {
        falhou(11, "o teste não conseguiu gravar os arquivos de exemplo");
        goto fim;
    }
    if (!por_hdrop(lista)) {
        if (!g_amb.area)
            aviso(11, "o teste não conseguiu pôr CF_HDROP na área de transferência (limitação desta sessão)");
        else
            falhou(11, "o teste não conseguiu pôr CF_HDROP na área de transferência");
        goto fim;
    }

    /* A máquina oferece a lista: AREA_ARQUIVOS com geração do agente (bit 31 desligado, nunca 0). */
    fim = rede_agora_ms() + 8000;
    while (!achou) {
        uint64_t agora = rede_agora_ms();
        if (agora >= fim || receber_ate(cl, (uint32_t)(fim - agora), MSG_AREA_ARQUIVOS, -1, &t, &nt) != 1)
            break;
        achou = msg_area_arquivos_ler(t, nt, &aa) == BCF_OK;
    }
    if (!achou) {
        if (!g_amb.area)
            aviso(11, "não chegou AREA_ARQUIVOS, mas a área de transferência não funciona nesta sessão nem para o "
                      "teste");
        else
            falhou(11, "o CF_HDROP posto na área de transferência não chegou ao PC como AREA_ARQUIVOS em 8 s");
        goto fim;
    }
    g = aa.geracao;
    for (int i = 0; i < 4 && msg_area_arquivos_proximo(&aa, &item) == 1; i++)
        ordem &= strcmp(item.caminho, nomes[i]) == 0 && ((item.flags & ITEM_PASTA) != 0) == pastas[i];
    if (g == 0 || (g & 0x80000000u) || aa.quantidade != 4 || aa.total != total || !ordem)
        falhou(11, "AREA_ARQUIVOS: geração %lu, %lu itens, total %lu (esperado: geração do agente, 4 itens na ordem, "
                   "total %lu)", (unsigned long)g, (unsigned long)aa.quantidade, (unsigned long)aa.total,
               (unsigned long)total);
    else
        ok(11, "AREA_ARQUIVOS da máquina: geração %lu (do agente), 4 itens na ordem, total %lu bytes",
           (unsigned long)g, (unsigned long)total);

    /* Colar no PC: PEDIR_ARQUIVOS(g) e a transferência inteira. */
    r = receber_copia(cl, g, &dt, motivo, sizeof(motivo));
    if (r != 1) {
        falhou(11, "PEDIR_ARQUIVOS(%lu): %s %s", (unsigned long)g, r == 0 ? "cancelado:" : "", motivo);
        goto fim;
    }
    if (copia_certa(&dt, nomes, pastas, dados, tamanhos, motivo, sizeof(motivo)))
        ok(11, "PEDIR_ARQUIVOS: os 4 itens (2 arquivos, 1 subpasta com arquivo, %lu KB) chegaram na ordem e certos",
           (unsigned long)(total / 1024u));
    else
        falhou(11, "transferência da máquina: %s", motivo);

    /* Geração antiga: TRANSF_CANCELAR dela. */
    r = receber_copia(cl, g - 1u, &dt, motivo, sizeof(motivo));
    if (r == 0)
        ok(11, "PEDIR_ARQUIVOS de geração antiga recebeu TRANSF_CANCELAR (\"%s\")", motivo);
    else
        falhou(11, "PEDIR_ARQUIVOS de geração antiga: %s", r == 1 ? "a transferência veio" : motivo);

    /* Cancelar no meio: PEDIR(g) e TRANSF_CANCELAR(g) logo depois do primeiro TRANSF_DADOS; depois disso (e da TELA
     * que vem atrás do cancelamento) não pode chegar mais nada de g. */
    {
        uint8_t p[MSG_PEDIR_ARQUIVOS_TAM], pt[MSG_PEDIR_TELA_TAM];
        int viu_dados = 0;
        mandar(cl, p, msg_pedir_arquivos_montar(p, g));
        fim = rede_agora_ms() + 10000;
        while (!viu_dados && rede_agora_ms() < fim) {
            if (receber_um(cl, 1000, &t, &nt) < 0)
                break;
            viu_dados = t[0] == MSG_TRANSF_DADOS && nt >= 5 && ler_u32(t + 1) == g;
        }
        if (!viu_dados) {
            falhou(11, "depois do PEDIR_ARQUIVOS não veio TRANSF_DADOS");
            goto fim;
        }
        mandar(cl, b, msg_transf_cancelar_montar(b, g, "Cancelado pelo teste"));
        mandar(cl, pt, msg_pedir_tela_montar(pt, 0));
        /* Até a TELA (no máximo 8 s) e mais 1,5 s depois dela. */
        fim = rede_agora_ms() + 8000;
        for (;;) {
            uint64_t agora = rede_agora_ms();
            if (agora >= fim || receber_um(cl, (uint32_t)(fim - agora), &t, &nt) != 1)
                break;
            if (t[0] == MSG_TELA && !tela) {
                tela = 1;
                fim = rede_agora_ms() + 1500;
            } else if (t[0] >= MSG_TRANSF_INICIO && t[0] <= MSG_TRANSF_FIM && nt >= 5 && ler_u32(t + 1) == g) {
                if (tela)
                    depois++;
                else
                    antes++;
            }
        }
        if (!tela)
            falhou(11, "depois do TRANSF_CANCELAR, a TELA pedida não veio");
        else if (depois)
            falhou(11, "chegaram %d mensagens da transferência cancelada depois do cancelamento", depois);
        else
            ok(11, "TRANSF_CANCELAR no meio parou a cópia (%d mensagens já a caminho, nenhuma depois)", antes);
    }
    /* E um PEDIR(g) depois do cancelamento funciona. */
    r = receber_copia(cl, g, &dt, motivo, sizeof(motivo));
    if (r == 1 && copia_certa(&dt, nomes, pastas, dados, tamanhos, motivo, sizeof(motivo)))
        ok(11, "PEDIR_ARQUIVOS de novo depois do cancelamento: os 4 itens chegaram certos");
    else
        falhou(11, "PEDIR_ARQUIVOS de novo depois do cancelamento: %s", r == 0 ? "cancelado" : motivo);
    utf8_de(base, nome8, sizeof(nome8));
    info("pasta copiada: %s", nome8);
fim:
    dt_esvaziar(&dt);
    free(segundo);
}

/* ======================== Passo 12: Gerenciador de Tarefas ======================== */

/* Processos taskmgr.exe rodando agora (até max). */
static int taskmgrs(DWORD *pids, int max)
{
    PROCESSENTRY32W pe;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int n = 0;
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(h, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"taskmgr.exe") == 0 && n < max)
                pids[n++] = pe.th32ProcessID;
        } while (Process32NextW(h, &pe));
    }
    CloseHandle(h);
    return n;
}

static void passo_gerenciador(cliente *cl)
{
    DWORD antes[32], agora_pids[32], novo = 0;
    int na, nd;
    char linha[512];
    uint8_t m[MSG_SIMPLES_TAM];
    uint64_t fim;
    if (!cl->ativo) {
        falhou(12, "sem sessão (o passo 4 falhou)");
        return;
    }
    na = taskmgrs(antes, 32);
    mandar(cl, m, msg_simples_montar(m, MSG_CTRL_ALT_DEL));
    fim = rede_agora_ms() + 8000;
    while (!novo && rede_agora_ms() < fim) {
        Sleep(200);
        nd = taskmgrs(agora_pids, 32);
        for (int i = 0; i < nd && !novo; i++) {
            int velho = 0;
            for (int j = 0; j < na; j++)
                velho |= antes[j] == agora_pids[i];
            if (!velho)
                novo = agora_pids[i];
        }
    }
    linha_do_registro("Gerenciador de Tarefas", linha, sizeof(linha));
    if (novo) {
        HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, novo);
        ok(12, "CTRL_ALT_DEL abriu o Gerenciador de Tarefas (taskmgr.exe, processo %lu)", (unsigned long)novo);
        if (p && TerminateProcess(p, 0)) {
            WaitForSingleObject(p, 5000);
            info("Gerenciador de Tarefas fechado pelo teste");
        } else {
            info("não foi possível fechar o Gerenciador de Tarefas (erro %lu)", (unsigned long)GetLastError());
        }
        if (p)
            CloseHandle(p);
    } else if (linha[0]) {
        aviso(12, "nenhum taskmgr.exe novo apareceu em 8 s; o agente registrou: %s", linha);
    } else {
        falhou(12, "CTRL_ALT_DEL: nenhum taskmgr.exe novo e nada sobre o Gerenciador de Tarefas no registro do agente");
    }
}

/* ======================== Passo 13: tecla e texto no fim da sessão ======================== */

/* Mandado pelo PC: Shift apertado e um texto. TCHAU: o agente solta o Shift e tira o texto da área de transferência. */
static void passo_tchau(cliente *cl)
{
    msg_tecla k = {VK_SHIFT, 0x2A, 0};
    uint8_t tb[MSG_TECLA_TAM], tchau[MSG_SIMPLES_TAM], aleat[6], *msg = NULL;
    char hx[13], texto8[96];
    wchar_t *texto = NULL, *lido = NULL;
    size_t n8;
    int apertou = 0, soltou = 0, texto_chegou = 0, texto_saiu = 0;
    if (!cl->ativo) {
        falhou(13, "sem sessão (o passo 4 falhou)");
        return;
    }
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), hx);
    snprintf(texto8, sizeof(texto8), "texto do PC que não pode ficar na máquina %s", hx);
    n8 = strlen(texto8);
    texto = largo_de(texto8);
    msg = malloc(MSG_AREA_TEXTO_CABECALHO + n8);
    if (texto && msg) {
        mandar(cl, msg, msg_area_texto_montar(msg, texto8, n8));
        for (int i = 0; i < 50 && !texto_chegou; i++) {
            Sleep(100);
            free(lido);
            lido = area_ler_texto();
            texto_chegou = lido && wcscmp(lido, texto) == 0;
        }
    }
    mandar(cl, tb, msg_tecla_montar(tb, &k));
    for (int i = 0; i < 30 && !apertou; i++) {
        Sleep(100);
        apertou = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    }
    mandar(cl, tchau, msg_simples_montar(tchau, MSG_TCHAU));
    cliente_fechar(cl);
    for (int i = 0; i < 50 && (!soltou || (texto_chegou && !texto_saiu)); i++) {
        Sleep(100);
        soltou = (GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0;
        if (texto_chegou) {
            free(lido);
            lido = area_ler_texto();
            texto_saiu = !lido || wcscmp(lido, texto) != 0;
        }
    }
    if (apertou && soltou)
        ok(13, "TECLA Shift apertada chegou (GetAsyncKeyState) e o TCHAU a soltou");
    else if (!apertou && (!g_amb.cursor || !g_amb.desktop_entrada))
        aviso(13, "o Shift mandado não apareceu em GetAsyncKeyState, e esta sessão não tem área de trabalho de "
                  "entrada");
    else if (!apertou)
        falhou(13, "TECLA Shift apertada não apareceu em GetAsyncKeyState em 3 s");
    else
        falhou(13, "depois do TCHAU o Shift continuou apertado");
    if (!soltou) {
        /* Não deixa o runner com o Shift preso. */
        INPUT in;
        memset(&in, 0, sizeof(in));
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = VK_SHIFT;
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &in, sizeof(in));
    }
    if (texto_chegou && texto_saiu)
        ok(13, "o texto que veio do PC saiu da área de transferência da máquina no fim da sessão");
    else if (texto_chegou)
        falhou(13, "o texto que veio do PC continuou na área de transferência da máquina depois do TCHAU");
    else if (!g_amb.area)
        aviso(13, "o texto do PC não apareceu na área de transferência (que não funciona nesta sessão)");
    else
        falhou(13, "o texto mandado pelo PC não apareceu na área de transferência da máquina em 5 s");
    free(lido);
    free(texto);
    free(msg);
}

/* ======================== Passo 14: situações do DESAFIO ======================== */

/* Manda um OLÁ (n bytes, montado à mão) e lê o DESAFIO. BCF_OK com d preenchido, ou erro. */
static int desafio_de(const uint8_t *ola, size_t n, msg_desafio *d)
{
    uint8_t des[MSG_DESAFIO_MAX];
    size_t tam;
    int r = BCF_ERRO_REDE;
    for (int tentativa = 0; tentativa < 15 && r == BCF_ERRO_REDE; tentativa++) {
        SOCKET c;
        if (tentativa)
            Sleep(200);  /* a conexão anterior deste endereço ainda terminando no agente: tenta de novo */
        c = rede_conectar(IP_LOCAL, BCF_PORTA, 5000);
        if (c == INVALID_SOCKET)
            return BCF_ERRO_REDE;
        if (rede_enviar_tudo(c, ola, n, 5000) == 0 && rede_receber_tudo(c, des, MSG_DESAFIO_FIXO, 5000) == 0) {
            tam = des[MSG_DESAFIO_FIXO - 1];
            r = tam <= BCF_TEXTO_MAX && rede_receber_tudo(c, des + MSG_DESAFIO_FIXO, tam, 5000) == 0
                ? msg_desafio_ler(des, MSG_DESAFIO_FIXO + tam, d) : BCF_ERRO_PROTOCOLO;
        }
        rede_fechar(c);
    }
    return r;
}

static void passo_situacoes(const wchar_t *senha_dat)
{
    uint8_t ola[MSG_OLA_TAM], e[32], nn[16];
    wchar_t guardado[MAX_PATH + 120];
    msg_desafio d;
    cliente c;
    int r;
    aleatorio(e, sizeof(e));
    aleatorio(nn, sizeof(nn));
    msg_ola_montar(ola, e, nn);
    ola[4] = 2;  /* versão 2: o agente lê só os 6 primeiros bytes e responde */
    memset(&d, 0, sizeof(d));
    r = desafio_de(ola, 6, &d);
    if (r == BCF_OK && d.situacao == SITUACAO_VERSAO)
        ok(14, "OLÁ de outra versão recebeu situação 3 (\"%s\")", bcf_texto_situacao(d.situacao));
    else
        falhou(14, "OLÁ de outra versão: %s, situação %d (esperada 3)", bcf_texto_erro(r), d.situacao);

    /* Sem senha.dat: situação 1 (o agente relê o arquivo a cada conexão). Depois volta. */
    juntar3(guardado, MAX_PATH + 120, senha_dat, L".e2e", NULL);
    if (!MoveFileExW(senha_dat, guardado, MOVEFILE_REPLACE_EXISTING)) {
        falhou(14, "o teste não conseguiu tirar o senha.dat do lugar (erro %lu)", (unsigned long)GetLastError());
        return;
    }
    r = cliente_conectar(&c, NULL, NULL, NULL);
    if (r == BCF_OK && c.d.situacao == SITUACAO_SEM_SENHA)
        ok(14, "sem senha.dat, o OLÁ recebeu situação 1 (\"%s\")", bcf_texto_situacao(c.d.situacao));
    else
        falhou(14, "sem senha.dat: %s, situação %d (esperada 1)", bcf_texto_erro(r), c.d.situacao);
    cliente_fechar(&c);
    if (!MoveFileExW(guardado, senha_dat, MOVEFILE_REPLACE_EXISTING)) {
        falhou(14, "o teste não conseguiu devolver o senha.dat (erro %lu)", (unsigned long)GetLastError());
        return;
    }

    /* O PC recebe o DESAFIO e fecha sem ENTRAR (faz isso quando a senha lembrada não serve para o sal da máquina):
     * não é palpite de senha e não pode levar ao bloqueio. 6 vezes seguidas, e a sétima ainda recebe situação 0. */
    {
        int zeros = 0;
        for (int i = 0; i < 7; i++) {
            r = cliente_conectar(&c, NULL, NULL, NULL);
            zeros += r == BCF_OK && c.d.situacao == SITUACAO_PODE_ENTRAR;
            cliente_fechar(&c);
        }
        if (zeros == 7)
            ok(14, "6 conexões que receberam o DESAFIO e fecharam sem ENTRAR não contaram como senha errada (a "
                   "sétima ainda recebeu situação 0)");
        else
            falhou(14, "conexões que fecham sem ENTRAR contaram como senha errada: só %d de 7 receberam situação 0",
                   zeros);
    }
}

/* ======================== Principal ======================== */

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

int main(void)
{
    wchar_t exe_teste[1024], origem[1100], pasta[MAX_PATH + 64], agente_exe[MAX_PATH + 100], senha_dat[MAX_PATH + 100];
    wchar_t nome_w[256], args[16], num[16];
    char nome[256], senha[40], linhas[128], log8[MAX_PATH * 3];
    uint8_t aleat[12], k_usada[32];
    DWORD n, pid = 0, codigo = 0, tam;
    HANDLE agente = NULL, saida, entrada, pronto;
    procura_maquina m;
    cliente cl;
    senha_dados sd;
    SOCKET muda;
    long r;
    int rr;

    setvbuf(stdout, NULL, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);
    SetProcessDPIAware();
    memset(&cl, 0, sizeof(cl));
    cl.c = INVALID_SOCKET;
    if (rede_iniciar() != BCF_OK) {
        printf("Winsock não iniciou\n");
        return 1;
    }
    pronto = CreateEventW(NULL, TRUE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, apoio_linha, pronto, 0, NULL));
    WaitForSingleObject(pronto, 5000);
    printf("Teste de ponta a ponta do BCF Viewer (o teste faz o papel do PC; o agente é o de verdade)\n");
    diagnosticar();

    /* Nome esperado da máquina (o mesmo que o agente usa). */
    tam = 256;
    if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, nome_w, &tam) || !nome_w[0]) {
        tam = 256;
        GetComputerNameW(nome_w, &tam);
    }
    utf8_de(nome_w, nome, sizeof(nome));
    nome[utf8_cortar(nome, strlen(nome), BCF_TEXTO_MAX)] = 0;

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
    juntar3(pasta + n, 64, L"bcfv-e2e-", num, NULL);
    CreateDirectoryW(pasta, NULL);
    juntar3(agente_exe, MAX_PATH + 100, pasta, L"\\BCFViewerAgente.exe", NULL);
    juntar3(senha_dat, MAX_PATH + 100, pasta, L"\\dados\\senha.dat", NULL);
    if (!CopyFileW(origem, agente_exe, FALSE)) {
        utf8_de(origem, log8, sizeof(log8));
        falhou(1, "não foi possível copiar %s (erro %lu)", log8, (unsigned long)GetLastError());
        goto fim;
    }
    wcscpy(g_pasta, pasta);
    {
        /* <pasta do agente>\temp (a base das pastas temporárias dele), com uma permissão que a Área de Trabalho não
         * tem: "Todos: leitura". No passo 10 o arquivo solto não pode levá-la junto. */
        wchar_t longo[MAX_PATH * 2], temp[MAX_PATH * 2];
        PSECURITY_DESCRIPTOR sd = NULL;
        SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
        DWORD m = GetLongPathNameW(pasta, longo, MAX_PATH * 2);
        juntar3(g_temp_agente, MAX_PATH * 2, m > 0 && m < MAX_PATH * 2 ? longo : pasta, L"\\temp\\", NULL);
        juntar3(temp, MAX_PATH * 2, pasta, L"\\temp", NULL);
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;AU)(A;OICI;FR;;;WD)", SDDL_REVISION_1, &sd, NULL)) {
            sa.lpSecurityDescriptor = sd;
            g_temp_com_todos = CreateDirectoryW(temp, &sa) != 0;
            LocalFree(sd);
        }
        if (!g_temp_com_todos)
            info("a pasta temp do agente não foi criada com 'Todos: leitura' (erro %lu)",
                 (unsigned long)GetLastError());
    }
    utf8_de(pasta, log8, sizeof(log8));
    info("pasta do agente: %s (registro em dados\\agente.log)", log8);
    aleatorio(aleat, sizeof(aleat));
    hex(aleat, sizeof(aleat), senha);  /* senha aleatória de 24 caracteres, nova a cada teste */

    r = definir_senha(agente_exe, pasta, "curta12\r\ncurta12\r\n");
    if (r < 0) {
        falhou(1, "o agente não rodou com --definir-senha (erro %lu)", (unsigned long)GetLastError());
        goto fim;
    }
    if (r == 0 || GetFileAttributesW(senha_dat) != INVALID_FILE_ATTRIBUTES)
        falhou(1, "senha de 7 caracteres devia ser recusada (saiu com %ld)", r);
    else
        ok(1, "senha com menos de 8 caracteres recusada (saiu com %ld, nada gravado)", r);
    snprintf(linhas, sizeof(linhas), "%s\nOutraSenhaDiferente\n", senha);
    r = definir_senha(agente_exe, pasta, linhas);
    if (r <= 0 || GetFileAttributesW(senha_dat) != INVALID_FILE_ATTRIBUTES)
        falhou(1, "senhas diferentes deviam ser recusadas (saiu com %ld)", r);
    else
        ok(1, "duas senhas diferentes recusadas (saiu com %ld)", r);
    snprintf(linhas, sizeof(linhas), "%s\r\n%s\r\n", senha, senha);
    r = definir_senha(agente_exe, pasta, linhas);
    memset(&sd, 0, sizeof(sd));
    if (r != 0 || senha_ler(senha_dat, &sd) != BCF_OK) {
        falhou(1, "--definir-senha com duas linhas iguais saiu com %ld e senha.dat %s", r,
               GetFileAttributesW(senha_dat) != INVALID_FILE_ATTRIBUTES ? "inválido" : "não existe");
        goto fim;
    }
    ok(1, "--definir-senha gravou dados\\senha.dat (61 bytes, nb_blocks %lu, nb_passes %lu)",
       (unsigned long)sd.nb_blocks, (unsigned long)sd.nb_passes);

    /* ---- 2: subir o agente com --teste ---- */
    saida = herdavel(GetStdHandle(STD_OUTPUT_HANDLE));
    if (!saida)
        saida = nul_herdavel(GENERIC_WRITE);
    entrada = nul_herdavel(GENERIC_READ);
    wcscpy(args, L"--teste");
    agente = iniciar(agente_exe, args, pasta, entrada, saida, &pid);
    CloseHandle(saida);
    CloseHandle(entrada);
    if (!agente) {
        falhou(2, "não foi possível iniciar o agente (erro %lu)", (unsigned long)GetLastError());
        goto fim;
    }
    if (!esperar_procura(&m, agente, 15000, -1)) {
        if (WaitForSingleObject(agente, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(agente, &codigo))
            falhou(2, "o agente fechou sozinho (código %lu)", (unsigned long)codigo);
        else
            falhou(2, "o agente não respondeu à procura em 15 s");
        goto fim;
    }
    ok(2, "agente rodando com --teste (processo %lu)", (unsigned long)pid);

    /* ---- 3: procura UDP ---- */
    if (!procurar(&m, 1500))
        falhou(3, "sem resposta à procura em 127.0.0.1:%u", BCF_PORTA);
    else if (m.porta != BCF_PORTA || m.ocupada != 0 || strcmp(m.nome, nome) != 0)
        falhou(3, "resposta da procura: porta %u, ocupada %d, nome '%s' (esperado %u, 0, '%s')", m.porta, m.ocupada,
               m.nome, BCF_PORTA, nome);
    else
        ok(3, "procura respondida: '%s', porta %u, livre", m.nome, m.porta);
    {
        /* Pedido de outra versão: o agente fica calado. */
        SOCKET u = rede_udp_abrir(0, 0);
        uint8_t p[PROCURA_PEDIDO_TAM], resp[128], n8[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        size_t nr;
        uint32_t ip;
        uint16_t porta;
        procura_pedido_montar(p, n8);
        p[5] = 2;
        rede_udp_enviar(u, IP_LOCAL, BCF_PORTA, p, sizeof(p));
        if (rede_udp_receber(u, resp, sizeof(resp), &nr, &ip, &porta, 500) == 1 && nr > 0)
            falhou(3, "o agente respondeu a uma procura de outra versão");
        else
            ok(3, "procura de outra versão ignorada");
        rede_fechar(u);
    }

    /* ---- 4: com uma conexão muda aberta, a procura responde e o técnico entra com a senha certa ---- */
    muda = conexao_muda();
    if (muda == INVALID_SOCKET) {
        aviso(4, "não deu para abrir uma conexão de 127.0.0.2 (erro %d): a parte da conexão muda fica de fora",
              WSAGetLastError());
    } else {
        SOCKET muda2 = conexao_muda();
        uint64_t t0 = rede_agora_ms();
        int fechou = muda2 != INVALID_SOCKET && rede_esperar_leitura(muda2, 2000) == 1;
        if (fechou) {
            char lixo[8];
            fechou = recv(muda2, lixo, sizeof(lixo), 0) <= 0;
        }
        if (fechou)
            ok(4, "segunda conexão do mesmo endereço (127.0.0.2) com outra ainda no aperto de mão: fechada na hora "
                  "(%lu ms)", (unsigned long)(rede_agora_ms() - t0));
        else
            falhou(4, "a segunda conexão de 127.0.0.2 não foi fechada (o agente aceita 1 aperto de mão por endereço)");
        rede_fechar(muda2);
        t0 = rede_agora_ms();
        if (procurar(&m, 1500))
            ok(4, "com uma conexão muda aberta, a procura respondeu em %lu ms", (unsigned long)(rede_agora_ms() - t0));
        else
            falhou(4, "com uma conexão muda aberta, a procura não respondeu em 1,5 s (a linha da rede ficou presa)");
    }
    rr = cliente_conectar(&cl, senha, k_usada, NULL);
    if (muda != INVALID_SOCKET) {
        if (rr == BCF_OK && cl.ms_desafio < 2000)
            ok(4, "com uma conexão muda aberta, o DESAFIO do técnico veio em %lu ms", (unsigned long)cl.ms_desafio);
        else if (rr == BCF_OK)
            falhou(4, "com uma conexão muda aberta, o DESAFIO do técnico demorou %lu ms (a conexão muda prendeu a "
                      "linha da rede)", (unsigned long)cl.ms_desafio);
        rede_fechar(muda);
    }
    if (rr != BCF_OK || cl.d.situacao != SITUACAO_PODE_ENTRAR) {
        falhou(4, "não entrou: %s (situação %d)", bcf_texto_erro(rr), cl.d.situacao);
    } else {
        uint16_t l = (uint16_t)g_amb.largura, a = (uint16_t)g_amb.altura;
        int k_igual = crypto_verify32(k_usada, sd.k) == 0;
        if (cl.bv.largura == l && cl.bv.altura == a && (cl.bv.flags & BEM_VINDO_ACEITA_ENTRADA)
            && strcmp(cl.bv.versao, "1.0.0") == 0 && strcmp(cl.d.nome, nome) == 0 && k_igual)
            ok(4, "entrou: BEM-VINDO %ux%u (igual a GetSystemMetrics, ciente de DPI), aceita mouse e teclado, "
                  "versão %s, máquina '%s'", cl.bv.largura, cl.bv.altura, cl.bv.versao, cl.d.nome);
        else
            falhou(4, "BEM-VINDO %ux%u flags %lu versão '%s' nome '%s' (esperado %ux%u, 1, '1.0.0', '%s'; K %s)",
                   cl.bv.largura, cl.bv.altura, (unsigned long)cl.bv.flags, cl.bv.versao, cl.d.nome, l, a, nome,
                   k_igual ? "igual" : "DIFERENTE do senha.dat");
    }
    crypto_wipe(k_usada, sizeof(k_usada));
    senha_apagar(&sd);

    /* ---- 5 a 10: com a sessão aberta ---- */
    passo_tela(&cl);
    passo_mouse(&cl);
    passo_ocupada(&cl, nome);
    passo_texto(&cl);
    passo_arquivos(&cl);
    passo_soltar(&cl);
    passo_da_maquina(&cl);
    passo_gerenciador(&cl);

    /* ---- 13: Shift e texto do PC; TCHAU; o agente fica livre ---- */
    passo_tchau(&cl);
    cliente_fechar(&cl);
    if (!esperar_procura(&m, agente, 5000, 0))
        falhou(13, "depois do TCHAU a procura não voltou a dizer 'livre' em 5 s");

    /* ---- 14: outra versão, sem senha.dat, e conexões que fecham sem ENTRAR ---- */
    passo_situacoes(senha_dat);

    /* ---- 15: senha errada; com 5 erradas, situação 2 (por último: conta tentativas) ---- */
    {
        char errada[48];
        uint64_t ms = 0;
        int erradas = 0;
        snprintf(errada, sizeof(errada), "errada-%s", senha);
        rr = cliente_conectar(&cl, errada, NULL, &ms);
        if (rr == BCF_ERRO_SENHA && ms >= 900)
            ok(15, "senha errada recebeu 0xFFFFFFFE (\"%s\") depois de %lu ms", bcf_texto_erro(rr), (unsigned long)ms);
        else if (rr == BCF_ERRO_SENHA)
            falhou(15, "senha errada recusada, mas sem esperar 1 s (%lu ms)", (unsigned long)ms);
        else
            falhou(15, "senha errada deu %s (situação %d), esperado 'Senha incorreta'", bcf_texto_erro(rr),
                   cl.d.situacao);
        cliente_fechar(&cl);
        /* Mais 4 erradas (5 em 5 minutos): o OLÁ seguinte recebe situação 2, mesmo de quem tem a senha certa. */
        for (int i = 0; i < 4; i++) {
            rr = cliente_conectar(&cl, errada, NULL, NULL);
            erradas += rr == BCF_ERRO_SENHA;
            cliente_fechar(&cl);
        }
        rr = cliente_conectar(&cl, NULL, NULL, NULL);
        if (erradas == 4 && rr == BCF_OK && cl.d.situacao == SITUACAO_TENTATIVAS)
            ok(15, "depois de 5 senhas erradas, o OLÁ seguinte recebeu situação 2 (\"%s\")",
               bcf_texto_situacao(cl.d.situacao));
        else
            falhou(15, "depois de 5 senhas erradas (%d das 4 últimas recusadas como erradas), o OLÁ recebeu %s, "
                       "situação %d (esperada 2)", erradas, bcf_texto_erro(rr), cl.d.situacao);
        cliente_fechar(&cl);
    }

    /* ---- 16: memória do agente parado ---- */
    Sleep(2000);
    {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        PROCESS_MEMORY_COUNTERS_EX pmc;
        memset(&pmc, 0, sizeof(pmc));
        pmc.cb = sizeof(pmc);
        if (h && GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc))) {
            if (pmc.PrivateUsage <= 4u * 1024u * 1024u)
                ok(16, "memória do agente parado: conjunto de trabalho %lu KB (pico %lu KB), memória privada %lu KB",
                   (unsigned long)(pmc.WorkingSetSize / 1024), (unsigned long)(pmc.PeakWorkingSetSize / 1024),
                   (unsigned long)(pmc.PrivateUsage / 1024));
            else
                falhou(16, "memória privada do agente parado: %lu KB (limite 4096 KB; conjunto de trabalho %lu KB)",
                       (unsigned long)(pmc.PrivateUsage / 1024), (unsigned long)(pmc.WorkingSetSize / 1024));
        } else {
            falhou(16, "GetProcessMemoryInfo falhou (erro %lu)", (unsigned long)GetLastError());
        }
        if (h)
            CloseHandle(h);
    }

fim:
    /* ---- 17: encerrar o agente ---- */
    if (agente) {
        HWND janela = FindWindowExW(HWND_MESSAGE, NULL, L"BCFViewerAgente", NULL);
        if (janela)
            PostMessageW(janela, WM_CLOSE, 0, 0);
        if (janela && WaitForSingleObject(agente, 15000) == WAIT_OBJECT_0 && GetExitCodeProcess(agente, &codigo)
            && codigo == 0) {
            ok(17, "agente encerrado (WM_CLOSE na janela de mensagens, saiu com 0)");
        } else {
            TerminateProcess(agente, 99);
            WaitForSingleObject(agente, 5000);
            falhou(17, "o agente não fechou sozinho (%s); foi terminado à força",
                   janela ? "não saiu com 0 em 15 s" : "janela de mensagens não encontrada");
        }
        CloseHandle(agente);
    }
    printf("\nResultado: %d OK, %d FALHOU, %d AVISO\n", g_oks, g_falhas, g_avisos);
    rede_terminar();
    return g_falhas ? 1 : 0;
}
