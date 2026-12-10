/*
 * principal.c - BCFViewerAgente.exe (PROTOCOLO.md, "Agente: como roda").
 *
 *   sem argumentos     roda escondido (programa de janela sem janela), instância única, prioridade abaixo do normal
 *   --definir-senha    pede a senha duas vezes (console sem eco; entrada redirecionada: duas linhas) e grava
 *                      dados\senha.dat; sai com 0 se gravou
 *   --teste            como sem argumentos, mas escrevendo o registro também na saída padrão
 *
 * É um programa -mwindows: nos modos de console, a saída/entrada padrão redirecionada (cano ou arquivo) é usada
 * como está; senão liga um console (AttachConsole do processo pai ou AllocConsole) e reabre a entrada e a saída
 * padrão nele (CONIN$/CONOUT$, SetStdHandle).
 */
#include "agente.h"

#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../comum/bytes.h"
#include "../comum/senha.h"
#include "../terceiros/monocypher/monocypher.h"

#define CAMINHO_PROGRAMA_MAX 1100

HWND g_janela;
volatile LONG g_parar;
wchar_t g_pasta_programa[CAMINHO_PROGRAMA_MAX];
wchar_t g_caminho_senha[CAMINHO_PROGRAMA_MAX];
char g_nome_maquina[BCF_TEXTO_MAX * 4 + 1];

static wchar_t g_pasta_dados[CAMINHO_PROGRAMA_MAX], g_caminho_log[CAMINHO_PROGRAMA_MAX];
static HANDLE g_saida = INVALID_HANDLE_VALUE, g_entrada = INVALID_HANDLE_VALUE;
static int g_console_proprio;

/* ======================== Console ======================== */

static int redirecionado(HANDLE h)
{
    DWORD t;
    if (!h || h == INVALID_HANDLE_VALUE)
        return 0;
    t = GetFileType(h);
    return t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE;
}

static void console_preparar(int ler)
{
    HANDLE o = GetStdHandle(STD_OUTPUT_HANDLE), i = GetStdHandle(STD_INPUT_HANDLE);
    int o_red = redirecionado(o), i_red = redirecionado(i);
    if (!o_red || (ler && !i_red)) {
        if (ler && !i_red) {
            /* Para digitar a senha, um console próprio: no console de quem chamou, o cmd.exe (que não espera
             * programas de janela) disputaria o teclado. */
            if (AllocConsole())
                g_console_proprio = 1;
            else
                AttachConsole(ATTACH_PARENT_PROCESS);
        } else if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
            if (AllocConsole())
                g_console_proprio = 1;
        }
        if (!o_red) {
            o = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
            if (o != INVALID_HANDLE_VALUE) {
                SetStdHandle(STD_OUTPUT_HANDLE, o);
                freopen("CONOUT$", "w", stdout);
                if (!redirecionado(GetStdHandle(STD_ERROR_HANDLE))) {
                    SetStdHandle(STD_ERROR_HANDLE, o);
                    freopen("CONOUT$", "w", stderr);
                }
            }
        }
        if (ler && !i_red) {
            i = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
            if (i != INVALID_HANDLE_VALUE) {
                SetStdHandle(STD_INPUT_HANDLE, i);
                freopen("CONIN$", "r", stdin);
            }
        }
    }
    g_saida = o;
    g_entrada = i;
}

static void escrever(const char *utf8)
{
    saida_escrever(g_saida, utf8);
}

/* Uma linha da entrada redirecionada (UTF-8, sem o fim de linha). 0 = certo. */
static int ler_linha_arquivo(char *buf, size_t cap, size_t *n)
{
    size_t k = 0;
    int algum = 0, longa = 0;
    for (;;) {
        char c;
        DWORD lidos = 0;
        if (!ReadFile(g_entrada, &c, 1, &lidos, NULL) || lidos == 0)
            break;
        algum = 1;
        if (c == '\n')
            break;
        if (k + 1 < cap)
            buf[k++] = c;
        else
            longa = 1;
    }
    if (k > 0 && buf[k - 1] == '\r')
        k--;
    buf[k] = 0;
    *n = k;
    return algum && !longa ? 0 : -1;
}

/* Uma linha digitada no console sem mostrar o que se digita. 0 = certo. */
static int ler_linha_console(char *buf, size_t cap, size_t *n)
{
    wchar_t pedaco[128], linha[512];
    size_t kl = 0;
    DWORD modo = 0, lidos;
    int fim = 0, longa = 0, leu = 0;
    GetConsoleMode(g_entrada, &modo);
    SetConsoleMode(g_entrada, (modo & ~(DWORD)ENABLE_ECHO_INPUT) | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
    while (!fim) {
        lidos = 0;
        if (!ReadConsoleW(g_entrada, pedaco, sizeof(pedaco) / sizeof(pedaco[0]), &lidos, NULL) || lidos == 0)
            break;
        leu = 1;
        for (DWORD j = 0; j < lidos; j++) {
            if (pedaco[j] == L'\n') {
                fim = 1;
                break;
            }
            if (pedaco[j] == L'\r')
                continue;
            if (kl + 1 < sizeof(linha) / sizeof(linha[0]))
                linha[kl++] = pedaco[j];
            else
                longa = 1;
        }
    }
    SetConsoleMode(g_entrada, modo);
    escrever("\r\n");
    linha[kl] = 0;
    *n = texto_utf8(linha, buf, cap);
    crypto_wipe(linha, sizeof(linha));
    crypto_wipe(pedaco, sizeof(pedaco));
    return leu && !longa ? 0 : -1;
}

static void esperar_enter(void)
{
    wchar_t c[16];
    DWORD lidos;
    escrever("Aperte Enter para fechar.");
    ReadConsoleW(g_entrada, c, 16, &lidos, NULL);
}

/* ======================== --definir-senha ======================== */

static int definir_senha(void)
{
    char s1[2048], s2[2048];
    size_t n1 = 0, n2 = 0;
    senha_dados sd;
    int r = 1, red;
    console_preparar(1);
    if (g_console_proprio)
        SetConsoleTitleW(L"BCF Viewer Agente - senha de acesso");
    if (!g_entrada || g_entrada == INVALID_HANDLE_VALUE) {
        escrever("Não há console nem entrada padrão para ler a senha.\r\n");
        return 1;
    }
    red = redirecionado(g_entrada);
    escrever("BCF Viewer Agente: escolha a senha do BCF Viewer (pelo menos 8 caracteres).\r\n");
    if (!red) {
        escrever("O que você digita NÃO aparece na tela: digite e aperte Enter.\r\n");
        escrever("Senha nova: ");
    }
    if ((red ? ler_linha_arquivo(s1, sizeof(s1), &n1) : ler_linha_console(s1, sizeof(s1), &n1)) != 0) {
        escrever("Não foi possível ler a senha. Nada foi gravado.\r\n");
        goto fim;
    }
    if (red && n1 >= 3 && memcmp(s1, "\xEF\xBB\xBF", 3) == 0) {  /* marca UTF-8 no começo da entrada */
        memmove(s1, s1 + 3, n1 - 2);
        n1 -= 3;
    }
    if (!red)
        escrever("Repita a senha: ");
    if ((red ? ler_linha_arquivo(s2, sizeof(s2), &n2) : ler_linha_console(s2, sizeof(s2), &n2)) != 0) {
        escrever("Não foi possível ler a senha repetida. Nada foi gravado.\r\n");
        goto fim;
    }
    if (n1 != n2 || memcmp(s1, s2, n1) != 0) {
        escrever("As duas senhas são diferentes. Nada foi gravado.\r\n");
        goto fim;
    }
    if (!utf8_valido((const uint8_t *)s1, n1)) {
        escrever("A senha veio com caracteres inválidos (a entrada precisa ser UTF-8). Nada foi gravado.\r\n");
        goto fim;
    }
    if (!senha_aceitavel(s1, n1)) {
        escrever("A senha precisa ter pelo menos 8 caracteres. Nada foi gravado.\r\n");
        goto fim;
    }
    escrever("Calculando a chave da senha (alguns segundos)...\r\n");
    CreateDirectoryW(g_pasta_dados, NULL);  /* pode já existir */
    if (senha_criar(&sd, s1, n1) != BCF_OK) {
        escrever("Faltou memória para calcular a chave da senha. Nada foi gravado.\r\n");
        goto fim;
    }
    if (senha_gravar(g_caminho_senha, &sd) != BCF_OK) {
        senha_apagar(&sd);
        escrever("Não foi possível gravar dados\\senha.dat (rode como administrador). Nada foi gravado.\r\n");
        goto fim;
    }
    senha_apagar(&sd);
    escrever("Senha gravada. O agente usa a senha nova a partir da próxima conexão.\r\n");
    registro_iniciar(g_caminho_log, INVALID_HANDLE_VALUE);
    registro("Senha do BCF Viewer definida (--definir-senha)");
    r = 0;
fim:
    crypto_wipe(s1, sizeof(s1));
    crypto_wipe(s2, sizeof(s2));
    if (g_console_proprio && !red)
        esperar_enter();
    return r;
}

/* ======================== Agente ======================== */

static BOOL WINAPI ao_ctrl_c(DWORD tipo)
{
    (void)tipo;
    InterlockedExchange(&g_parar, 1);
    PostMessageW(g_janela, WM_CLOSE, 0, 0);
    return TRUE;
}

static int rodar(int teste)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    HANDLE mutex, linha;
    WNDCLASSW wc;
    MSG m;
    if (teste) {
        console_preparar(0);
        SetConsoleCtrlHandler(ao_ctrl_c, TRUE);
    }
    CreateDirectoryW(g_pasta_dados, NULL);
    registro_iniciar(g_caminho_log, teste ? g_saida : INVALID_HANDLE_VALUE);

    mutex = CreateMutexW(NULL, FALSE, AGENTE_MUTEX);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        registro("Outro BCFViewerAgente já está rodando nesta sessão do Windows: este fecha");
        return 3;
    }
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    registro("Início do BCF Viewer Agente %s em %s%s", AGENTE_VERSAO, g_nome_maquina, teste ? " (modo de teste)" : "");

    if (rede_iniciar() != BCF_OK || fila_iniciar() != BCF_OK) {
        registro("Não foi possível iniciar a rede do Windows (Winsock)");
        return 1;
    }
    arquivos_iniciar();
    limpar_temporarias_velhas();

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = area_janela;
    wc.hInstance = inst;
    wc.lpszClassName = AGENTE_CLASSE;
    if (!RegisterClassW(&wc)) {
        registro("Não foi possível registrar a janela de mensagens");
        return 1;
    }
    /* Janela só de mensagens: não aparece, não recebe difusões; serve à área de transferência e à fila. */
    g_janela = CreateWindowExW(0, AGENTE_CLASSE, L"BCF Viewer Agente", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, inst, NULL);
    if (!g_janela) {
        registro("Não foi possível criar a janela de mensagens");
        return 1;
    }
    /* O agente roda elevado e o Explorador não: deixa passar pelo filtro de integridade (UIPI) só as mensagens da
     * área de transferência que vêm de programas de nível mais baixo (copiar e colar no Explorador). */
    {
        static const UINT msgs[] = {WM_CLIPBOARDUPDATE, WM_RENDERFORMAT, WM_RENDERALLFORMATS, WM_DESTROYCLIPBOARD};
        for (size_t i = 0; i < sizeof(msgs) / sizeof(msgs[0]); i++)
            ChangeWindowMessageFilterEx(g_janela, msgs[i], MSGFLT_ALLOW, NULL);
    }
    linha = CreateThread(NULL, 256 * 1024, rede_linha, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!linha) {
        registro("Não foi possível criar a linha de execução da rede");
        return 1;
    }

    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    InterlockedExchange(&g_parar, 1);
    fila_acordar();
    if (WaitForSingleObject(linha, 20000) != WAIT_OBJECT_0)
        registro("A linha da rede não terminou a tempo");
    CloseHandle(linha);
    area_terminar();
    rede_terminar();
    registro("Fim do BCF Viewer Agente");
    CloseHandle(mutex);
    return 0;
}

static int ajuda(void)
{
    console_preparar(0);
    escrever("BCF Viewer Agente " AGENTE_VERSAO "\r\n"
             "  BCFViewerAgente.exe                    roda escondido (acesso remoto pela rede interna)\r\n"
             "  BCFViewerAgente.exe --definir-senha    define ou troca a senha de acesso\r\n"
             "  BCFViewerAgente.exe --teste            roda mostrando o que acontece\r\n");
    return 2;
}

/* <pasta do exe>, <pasta do exe>\dados, dados\senha.dat e dados\agente.log. 0 = certo. */
static int preparar_caminhos(void)
{
    wchar_t exe[1024];
    DWORD n = GetModuleFileNameW(NULL, exe, 1024);
    if (n == 0 || n >= 1024)
        return -1;
    while (n > 0 && exe[n - 1] != L'\\')
        n--;
    if (n == 0)
        return -1;
    exe[n - 1] = 0;
    if (wcslen(exe) + 24 >= CAMINHO_PROGRAMA_MAX)
        return -1;
    wcscpy(g_pasta_programa, exe);
    wcscpy(g_pasta_dados, exe);
    wcscat(g_pasta_dados, L"\\dados");
    wcscpy(g_caminho_senha, g_pasta_dados);
    wcscat(g_caminho_senha, L"\\senha.dat");
    wcscpy(g_caminho_log, g_pasta_dados);
    wcscat(g_caminho_log, L"\\agente.log");
    return 0;
}

static void preparar_nome(void)
{
    wchar_t w[256];
    DWORD n = 256;
    if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, w, &n) || !w[0]) {
        n = 256;
        if (!GetComputerNameW(w, &n))
            wcscpy(w, L"máquina");
    }
    texto_utf8(w, g_nome_maquina, sizeof(g_nome_maquina));
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE anterior, LPSTR linha_comando, int mostrar)
{
    enum { NORMAL, DEFINIR_SENHA, TESTE, AJUDA } modo = NORMAL;
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    (void)inst;
    (void)anterior;
    (void)linha_comando;
    (void)mostrar;
    if (argv && argc == 2) {
        if (wcscmp(argv[1], L"--definir-senha") == 0)
            modo = DEFINIR_SENHA;
        else if (wcscmp(argv[1], L"--teste") == 0)
            modo = TESTE;
        else
            modo = AJUDA;
    } else if (argv && argc > 2) {
        modo = AJUDA;
    }
    if (argv)
        LocalFree(argv);
    if (preparar_caminhos() != 0)
        return 1;
    preparar_nome();
    switch (modo) {
    case DEFINIR_SENHA:
        return definir_senha();
    case TESTE:
        return rodar(1);
    case AJUDA:
        return ajuda();
    default:
        return rodar(0);
    }
}
