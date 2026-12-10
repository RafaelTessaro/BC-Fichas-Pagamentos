/*
 * area.c - linha principal do agente: janela só de mensagens (HWND_MESSAGE) que vigia a área de transferência
 * durante a sessão, põe nela o que vem do PC (texto e CF_HDROP sob demanda), atende WM_RENDERFORMAT esperando os
 * arquivos chegarem pela rede e escolhe a pasta de destino dos arquivos soltos (seção 6 do PROTOCOLO.md).
 *
 * A área de transferência e o COM ficam todos nesta linha (dona da janela). A rede manda pedidos pela fila
 * (WM_APP_FILA) e conclui o colar pelo estado de fila.c.
 */
#include "agente.h"

#include <shlobj.h>
#include <exdisp.h>
#include <shlwapi.h>
#include <oleauto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../comum/aleatorio.h"
#include "../comum/bytes.h"

#ifndef DROPEFFECT_COPY
#define DROPEFFECT_COPY 1
#endif

#define COLAR_TEMPO_MS (10u * 60u * 1000u)  /* espera máxima dos arquivos de um colar */
#define DESCARTE_MS    (2u * 60u * 1000u)   /* pasta de colar que saiu da área de transferência: apaga depois disso */
#define TIMER_DESCARTE 1                    /* a cada 30 s, enquanto houver pasta esperando para ser apagada */

#define AVISO_NOMES "Nenhum arquivo copiado pode ir: os nomes não são aceitos"

static uint32_t g_sessao;            /* sessão ativa (0 = nenhuma) */
static int g_vigiando;               /* AddClipboardFormatListener ligado */
static uint32_t g_geracao;           /* última geração de AREA_ARQUIVOS mandada */
static int g_geracao_pronta;
static int g_oferta;                 /* há um CF_HDROP sob demanda do PC na área de transferência */
static int g_oferta_renderizada;
static int g_texto_do_pc;            /* a área de transferência tem texto que veio do PC (sai no fim da sessão) */
static uint32_t g_oferta_geracao;
static int g_em_render;              /* dentro de WM_RENDERFORMAT, esperando a rede */
static int g_mudou_pendente;         /* mudou a área de transferência durante o colar */
static int g_na_fila;                /* processando a fila (contra reentrada pelo laço modal do COM) */
static int g_com;                    /* 0 = COM ainda não iniciado; 1 = iniciado; -1 = falhou */
static UINT g_cf_efeito;             /* formato "Preferred DropEffect" */

/* Pastas temporárias de colares entregues: ficam enquanto o CF_HDROP delas estiver na área de transferência e mais
 * 2 minutos depois de sair (o Explorador pode ainda estar copiando delas). */
typedef struct pasta_colar {
    wchar_t *caminho;
    uint64_t saiu;                   /* 0 = ainda na área de transferência; senão GetTickCount64 de quando saiu */
} pasta_colar;
static pasta_colar *g_pastas;
static int g_n_pastas, g_cap_pastas;

/* Copia texto UTF-8 para um texto curto (até 63 bytes) sem partir caractere. */
static void texto_curto(char destino[BCF_TEXTO_MAX + 1], const char *origem)
{
    size_t n = utf8_cortar(origem, strlen(origem), BCF_TEXTO_MAX);
    memcpy(destino, origem, n);
    destino[n] = 0;
}

static int abrir_area(void)
{
    /* Outro programa pode estar com ela aberta por um instante. */
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(g_janela))
            return 1;
        Sleep(15);
    }
    return 0;
}

static uint32_t proxima_geracao(void)
{
    if (!g_geracao_pronta) {
        /* Começa num número aleatório (só para não repetir de uma execução para a outra). */
        if (aleatorio(&g_geracao, sizeof(g_geracao)) != BCF_OK)
            g_geracao = GetTickCount();
        g_geracao_pronta = 1;
    }
    /* Os ids do agente têm o bit 31 desligado e nunca são 0; os do viewer, ligado (PROTOCOLO.md, seção 6): o
     * TRANSF_CANCELAR só traz o id e vai para o receptor e para o enviador, e assim nunca desfaz a transferência
     * do outro sentido. */
    g_geracao = (g_geracao + 1) & 0x7FFFFFFFu;
    if (g_geracao == 0)
        g_geracao = 1;
    return g_geracao;
}

static void pastas_guardar(wchar_t *caminho)
{
    if (g_n_pastas == g_cap_pastas) {
        int cap = g_cap_pastas ? g_cap_pastas * 2 : 4;
        pasta_colar *p = realloc(g_pastas, (size_t)cap * sizeof(*p));
        if (!p) {
            apagar_arvore(caminho);
            free(caminho);
            return;
        }
        g_pastas = p;
        g_cap_pastas = cap;
    }
    g_pastas[g_n_pastas].caminho = caminho;
    g_pastas[g_n_pastas].saiu = 0;
    g_n_pastas++;
}

/* Apaga as pastas que saíram da área de transferência há 2 minutos ou mais. O timer para quando não sobra nenhuma
 * esperando. */
static void pastas_limpar_vencidas(void)
{
    uint64_t agora = GetTickCount64();
    int j = 0, esperando = 0;
    for (int i = 0; i < g_n_pastas; i++) {
        if (g_pastas[i].saiu && agora - g_pastas[i].saiu >= DESCARTE_MS) {
            apagar_arvore(g_pastas[i].caminho);
            free(g_pastas[i].caminho);
        } else {
            esperando += g_pastas[i].saiu != 0;
            g_pastas[j++] = g_pastas[i];
        }
    }
    g_n_pastas = j;
    if (!esperando)
        KillTimer(g_janela, TIMER_DESCARTE);
}

/* ======================== Mandar para o PC ======================== */

static void mandar_aviso(const char *texto)
{
    item_fila *it = item_novo(R_ENVIAR, g_sessao);
    uint8_t *q = malloc(QUADRO_CABECALHO + MSG_AVISO_MAX);
    if (!it || !q) {
        free(q);
        item_liberar(it);
        return;
    }
    it->n = msg_aviso_montar(q + QUADRO_CABECALHO, texto);
    it->dados = q;
    fila_para_rede(it);
}

static void mandar_texto(void)
{
    HANDLE h;
    const wchar_t *w;
    uint8_t *q = NULL;
    int n8 = 0;
    item_fila *it;
    if (!abrir_area())
        return;
    h = GetClipboardData(CF_UNICODETEXT);
    w = h ? GlobalLock(h) : NULL;
    if (w) {
        size_t max = GlobalSize(h) / sizeof(wchar_t), nw = 0;
        while (nw < max && w[nw])
            nw++;
        if (nw > 0 && nw <= 0x7FFFFFFFu)
            n8 = WideCharToMultiByte(CP_UTF8, 0, w, (int)nw, NULL, 0, NULL, NULL);
        if (n8 >= 0 && (size_t)n8 <= AREA_TEXTO_MAX) {
            q = malloc(QUADRO_CABECALHO + MSG_AREA_TEXTO_CABECALHO + (size_t)n8 + 1);
            if (q && n8 > 0)
                WideCharToMultiByte(CP_UTF8, 0, w, (int)nw, (char *)q + QUADRO_CABECALHO + MSG_AREA_TEXTO_CABECALHO,
                                    n8, NULL, NULL);
        } else {
            registro("Texto copiado com mais de 1 MiB: não foi mandado ao PC");
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    if (!q)
        return;
    it = item_novo(R_ENVIAR, g_sessao);
    if (!it) {
        free(q);
        return;
    }
    it->n = msg_area_texto_montar(q + QUADRO_CABECALHO,
                                  (const char *)q + QUADRO_CABECALHO + MSG_AREA_TEXTO_CABECALHO, (size_t)n8);
    it->dados = q;
    if (it->n == 0)
        item_liberar(it);
    else
        fila_para_rede(it);
}

/* A cópia nova não pode ir (demais, nomes recusados, faltou memória): manda AREA_ARQUIVOS com quantidade 0 numa
 * geração nova. O PC tira a oferta anterior da área de transferência dele, e a linha da rede esquece a lista antiga
 * (um PEDIR_ARQUIVOS dela recebe TRANSF_CANCELAR). Senão o PC continuaria colando a cópia de antes. */
static void mandar_lista_vazia(void)
{
    uint8_t *q = NULL;
    size_t nq = 0;
    item_fila *it;
    if (msg_area_arquivos_montar(proxima_geracao(), NULL, 0, &q, &nq) != BCF_OK)
        return;
    it = item_novo(R_LISTA, g_sessao);
    if (!it) {
        free(q);
        return;
    }
    it->dados = q;
    it->n = nq;
    fila_para_rede(it);
}

static void mandar_arquivos(void)
{
    HDROP h;
    UINT n;
    uint32_t k = 0;
    wchar_t **topo = NULL;
    lista_arquivos *l;
    uint8_t *q;
    size_t nq;
    int erro = BCF_OK, r;
    item_fila *it;
    if (!abrir_area())
        return;
    h = GetClipboardData(CF_HDROP);
    n = h ? DragQueryFileW(h, 0xFFFFFFFF, NULL, 0) : 0;
    if (n > TRANSF_ITENS_MAX)
        erro = BCF_ERRO_LIMITE;
    else if (n > 0)
        topo = calloc(n, sizeof(*topo));
    for (UINT i = 0; topo && i < n; i++) {
        UINT len = DragQueryFileW(h, i, NULL, 0);
        if (len == 0)
            continue;
        topo[k] = malloc(((size_t)len + 1) * sizeof(wchar_t));
        if (topo[k] && DragQueryFileW(h, i, topo[k], len + 1) > 0)
            k++;
        else {
            free(topo[k]);
            topo[k] = NULL;
        }
    }
    CloseClipboard();
    if (erro == BCF_ERRO_LIMITE) {
        registro("Arquivos copiados: mais de 10 000 itens, não foram oferecidos ao PC");
        mandar_lista_vazia();
        mandar_aviso(BCF_TEXTO_ARQUIVOS_DEMAIS);
        return;
    }
    if (!topo) {
        mandar_lista_vazia();
        return;
    }
    /* Abre as pastas por dentro (pode demorar um pouco em pastas grandes). */
    l = lista_montar(topo, k, &erro);
    for (uint32_t i = 0; i < k; i++)
        free(topo[i]);
    free(topo);
    if (erro == BCF_ERRO_LIMITE) {
        registro("Arquivos copiados: mais de 10 000 itens ou de 4 GiB, não foram oferecidos ao PC");
        mandar_lista_vazia();
        mandar_aviso(BCF_TEXTO_ARQUIVOS_DEMAIS);
        return;
    }
    if (!l || l->n == 0) {
        if (l)
            registro("Arquivos copiados: nenhum com nome que dê para mandar, nada foi oferecido ao PC");
        mandar_lista_vazia();
        if (l)
            mandar_aviso(AVISO_NOMES);
        lista_liberar(l);
        return;
    }
    l->geracao = proxima_geracao();
    r = msg_area_arquivos_montar(l->geracao, l->itens, l->n, &q, &nq);
    if (r != BCF_OK) {
        mandar_lista_vazia();
        if (r == BCF_ERRO_LIMITE)
            mandar_aviso(BCF_TEXTO_ARQUIVOS_DEMAIS);
        lista_liberar(l);
        return;
    }
    it = item_novo(R_LISTA, g_sessao);
    if (!it) {
        free(q);
        lista_liberar(l);
        mandar_lista_vazia();
        return;
    }
    registro("Arquivos copiados na máquina e oferecidos ao PC: %lu item(ns), %lu KB (geração %lu)",
             (unsigned long)l->n, (unsigned long)((l->total + 1023u) / 1024u), (unsigned long)l->geracao);
    it->lista = l;
    it->dados = q;
    it->n = nq;
    fila_para_rede(it);
}

/* WM_CLIPBOARDUPDATE: só durante a sessão e só quando foi outro programa que mudou. */
static void area_mudou(void)
{
    if (!g_vigiando || !g_sessao)
        return;
    if (g_em_render) {
        g_mudou_pendente = 1;
        return;
    }
    if (GetClipboardOwner() == g_janela)
        return;  /* eco do que o próprio agente escreveu */
    if (IsClipboardFormatAvailable(CF_HDROP))
        mandar_arquivos();
    else if (IsClipboardFormatAvailable(CF_UNICODETEXT))
        mandar_texto();
}

/* ======================== Receber do PC ======================== */

static void por_texto(const uint8_t *s, size_t n)
{
    int nw = 0;
    HGLOBAL h;
    wchar_t *w;
    if (n > 0) {
        nw = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, NULL, 0);
        if (nw <= 0)
            return;
    }
    h = GlobalAlloc(GMEM_MOVEABLE, ((size_t)nw + 1) * sizeof(wchar_t));
    if (!h)
        return;
    w = GlobalLock(h);
    if (!w) {
        GlobalFree(h);
        return;
    }
    if (nw > 0)
        MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, w, nw);
    w[nw] = 0;
    GlobalUnlock(h);
    if (!abrir_area()) {
        GlobalFree(h);
        registro("Texto do PC: a área de transferência está ocupada por outro programa");
        return;
    }
    EmptyClipboard();  /* se a área era nossa, chega WM_DESTROYCLIPBOARD agora (g_texto_do_pc = 0) */
    if (!SetClipboardData(CF_UNICODETEXT, h))
        GlobalFree(h);
    else
        g_texto_do_pc = 1;
    CloseClipboard();
}

/* Formato registrado com um DWORD (a área de transferência já está aberta). */
static void por_dword(const wchar_t *formato, DWORD valor)
{
    UINT cf = RegisterClipboardFormatW(formato);
    HGLOBAL h = cf ? GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD)) : NULL;
    DWORD *p = h ? GlobalLock(h) : NULL;
    if (!p) {
        if (h)
            GlobalFree(h);
        return;
    }
    *p = valor;
    GlobalUnlock(h);
    if (!SetClipboardData(cf, h))
        GlobalFree(h);
}

static void por_oferta(uint32_t geracao, uint32_t quantidade)
{
    HGLOBAL h;
    DWORD *efeito;
    if (quantidade == 0) {
        /* "Não há mais arquivos": tira a oferta antiga, se ela ainda estiver lá e não tiver sido usada. */
        if (g_oferta && !g_oferta_renderizada && GetClipboardOwner() == g_janela && abrir_area()) {
            EmptyClipboard();
            CloseClipboard();
        }
        g_oferta = 0;
        return;
    }
    if (!g_cf_efeito)
        g_cf_efeito = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    h = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (!h)
        return;
    efeito = GlobalLock(h);
    if (!efeito) {
        GlobalFree(h);
        return;
    }
    *efeito = DROPEFFECT_COPY;
    GlobalUnlock(h);
    if (!abrir_area()) {
        GlobalFree(h);
        registro("Arquivos do PC: a área de transferência está ocupada por outro programa");
        return;
    }
    EmptyClipboard();  /* se a área era nossa, chega WM_DESTROYCLIPBOARD agora */
    SetClipboardData(CF_HDROP, NULL);  /* sob demanda: só quando alguém colar (WM_RENDERFORMAT) */
    if (!g_cf_efeito || !SetClipboardData(g_cf_efeito, h))
        GlobalFree(h);
    /* Windows 10 1809 ou mais novo: fora do histórico e da nuvem, para ninguém pedir os arquivos sem colar. */
    por_dword(L"CanIncludeInClipboardHistory", 0);
    por_dword(L"CanUploadToCloudClipboard", 0);
    CloseClipboard();
    g_oferta = 1;
    g_oferta_renderizada = 0;
    g_oferta_geracao = geracao;
}

/* CF_HDROP com os itens de primeiro nível da pasta (caminho normal), ou NULL. */
static HGLOBAL hdrop_da_pasta(const wchar_t *pasta)
{
    WIN32_FIND_DATAW fd;
    HANDLE f;
    size_t np = wcslen(pasta), total = 0, usados = 0;
    wchar_t *busca, *p = NULL;
    HGLOBAL h = NULL;
    DROPFILES *d;
    busca = malloc((np + 3) * sizeof(wchar_t));
    if (!busca)
        return NULL;
    wcscpy(busca, pasta);
    wcscat(busca, L"\\*");
    for (int passo = 0; passo < 2; passo++) {
        f = FindFirstFileExW(busca, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
        if (f == INVALID_HANDLE_VALUE)
            break;
        do {
            size_t k;
            if (fd.cFileName[0] == L'.' && (!fd.cFileName[1] || (fd.cFileName[1] == L'.' && !fd.cFileName[2])))
                continue;
            k = np + 1 + wcslen(fd.cFileName) + 1;
            if (passo == 0) {
                total += k;
            } else if (p && usados + k < total) {
                memcpy(p + usados, pasta, np * sizeof(wchar_t));
                p[usados + np] = L'\\';
                wcscpy(p + usados + np + 1, fd.cFileName);
                usados += k;
            }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
        if (passo == 0) {
            if (total == 0)
                break;
            total += 1;  /* zero duplo no fim */
            h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + total * sizeof(wchar_t));
            d = h ? GlobalLock(h) : NULL;
            if (!d) {
                if (h)
                    GlobalFree(h);
                h = NULL;
                break;
            }
            d->pFiles = sizeof(DROPFILES);
            d->fWide = TRUE;
            p = (wchar_t *)(d + 1);
        }
    }
    if (h) {
        GlobalUnlock(h);
        if (usados == 0) {
            GlobalFree(h);
            h = NULL;
        }
    }
    free(busca);
    return h;
}

/*
 * WM_RENDERFORMAT(CF_HDROP): alguém colou. Pede os arquivos ao PC (pela linha da rede) e espera, processando as
 * mensagens desta linha (MsgWaitForMultipleObjects), até 10 minutos. Deu certo: entrega o CF_HDROP; senão, nada (o
 * colar falha sem travar). A área de transferência já está aberta por quem colou: não chamar OpenClipboard aqui.
 */
static void renderizar(void)
{
    HANDLE ev = colar_evento();
    uint64_t fim;
    uint32_t g;
    int estado = COLAR_ESPERANDO, sair = 0;
    wchar_t *pasta = NULL;
    item_fila *it;
    if (!g_oferta || g_oferta_renderizada || g_em_render || !g_sessao)
        return;
    g = g_oferta_geracao;
    it = item_novo(R_PEDIR, g_sessao);
    if (!it)
        return;
    it->a = g;
    g_em_render = 1;
    colar_preparar(g);
    fila_para_rede(it);
    registro("Colar na máquina: pedindo os arquivos ao PC (geração %lu)", (unsigned long)g);
    fim = GetTickCount64() + COLAR_TEMPO_MS;
    for (;;) {
        uint64_t agora;
        DWORD w;
        MSG m;
        estado = colar_ver(&pasta);
        if (estado != COLAR_ESPERANDO)
            break;
        agora = GetTickCount64();
        if (agora >= fim || sair) {
            colar_desistir();
            /* A resposta pode ter chegado bem agora. */
            estado = colar_ver(&pasta);
            if (estado == COLAR_PRONTO)
                break;
            estado = COLAR_FALHOU;
            it = item_novo(R_DESISTIR_COLAR, g_sessao);
            if (it) {
                it->a = g;
                fila_para_rede(it);
            }
            registro(sair ? "Colar cancelado: o agente vai fechar" : "Colar cancelado: passaram 10 minutos");
            break;
        }
        w = MsgWaitForMultipleObjectsEx(1, &ev, (DWORD)(fim - agora), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (w == WAIT_OBJECT_0 + 1) {
            while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
                if (m.message == WM_QUIT) {
                    sair = 1;
                    break;
                }
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        } else if (w == WAIT_FAILED) {
            sair = 1;
        }
    }
    if (estado == COLAR_PRONTO && pasta) {
        HGLOBAL h = hdrop_da_pasta(pasta);
        if (h && SetClipboardData(CF_HDROP, h)) {
            g_oferta_renderizada = 1;
            registro("Colar na máquina: arquivos do PC entregues");
            pastas_guardar(pasta);
            pasta = NULL;
        } else {
            if (h)
                GlobalFree(h);
            registro("Colar na máquina: não foi possível entregar os arquivos");
            apagar_arvore(pasta);
        }
    } else if (estado == COLAR_FALHOU && !sair) {
        registro("Colar na máquina: os arquivos não vieram");
    }
    free(pasta);
    g_em_render = 0;
    if (sair)
        PostQuitMessage(0);
    PostMessageW(g_janela, WM_APP_FILA, 0, 0);
    if (g_mudou_pendente) {
        g_mudou_pendente = 0;
        PostMessageW(g_janela, WM_APP_MUDOU, 0, 0);
    }
}

/* WM_RENDERALLFORMATS (a janela vai ser destruída com a oferta ainda sob demanda): tira a oferta, que não poderia
 * mais ser atendida. */
static void renderizar_tudo(void)
{
    if (!g_oferta || g_oferta_renderizada)
        return;
    if (OpenClipboard(g_janela)) {
        if (GetClipboardOwner() == g_janela)
            EmptyClipboard();
        CloseClipboard();
    }
    g_oferta = 0;
}

/* WM_DESTROYCLIPBOARD: o que era nosso saiu da área de transferência. As pastas dos colares entregues vão embora
 * daqui a 2 minutos (o Explorador pode ainda estar copiando delas: um colar grande continua depois que a área de
 * transferência muda). */
static void area_destruida(void)
{
    uint64_t agora = GetTickCount64();
    int marcou = 0;
    g_texto_do_pc = 0;
    g_oferta = 0;
    g_oferta_renderizada = 0;
    for (int i = 0; i < g_n_pastas; i++) {
        if (!g_pastas[i].saiu) {
            g_pastas[i].saiu = agora;
            marcou = 1;
        }
    }
    if (marcou)
        SetTimer(g_janela, TIMER_DESCARTE, 30000, NULL);
}

/* ======================== Soltar: pasta de destino ======================== */

/* Pasta aberta na janela do Explorador 'raiz' (IShellWindows, comparando HWND e lendo LocationURL), ou NULL. */
static wchar_t *pasta_do_explorador(HWND raiz)
{
    IShellWindows *sw = NULL;
    long n = 0;
    wchar_t *achou = NULL;
    if (g_com == 0) {
        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        g_com = SUCCEEDED(hr) ? 1 : -1;
    }
    if (g_com != 1)
        return NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellWindows, NULL, CLSCTX_ALL, &IID_IShellWindows, (void **)&sw)) || !sw)
        return NULL;
    if (FAILED(sw->lpVtbl->get_Count(sw, &n)))
        n = 0;
    for (long i = 0; i < n && !achou; i++) {
        VARIANT v;
        IDispatch *d = NULL;
        IWebBrowserApp *wb = NULL;
        VariantInit(&v);
        V_VT(&v) = VT_I4;
        V_I4(&v) = i;
        if (FAILED(sw->lpVtbl->Item(sw, v, &d)) || !d)
            continue;
        if (SUCCEEDED(d->lpVtbl->QueryInterface(d, &IID_IWebBrowserApp, (void **)&wb)) && wb) {
            SHANDLE_PTR h = 0;
            if (SUCCEEDED(wb->lpVtbl->get_HWND(wb, &h)) && (HWND)(LONG_PTR)h == raiz) {
                BSTR url = NULL;
                if (SUCCEEDED(wb->lpVtbl->get_LocationURL(wb, &url)) && url && url[0]) {
                    wchar_t caminho[MAX_PATH * 4];
                    DWORD tam = sizeof(caminho) / sizeof(caminho[0]);
                    if (SUCCEEDED(PathCreateFromUrlW(url, caminho, &tam, 0)))
                        achou = _wcsdup(caminho);
                }
                SysFreeString(url);
            }
            wb->lpVtbl->Release(wb);
        }
        d->lpVtbl->Release(d);
    }
    sw->lpVtbl->Release(sw);
    return achou;
}

/* Nome da pasta para mostrar (último pedaço; a raiz de um disco fica inteira, "D:\"). */
static void nome_da_pasta(const wchar_t *pasta, char nome[BCF_TEXTO_MAX + 1])
{
    wchar_t t[MAX_PATH * 4];
    size_t n = wcslen(pasta);
    const wchar_t *ultimo;
    if (n >= sizeof(t) / sizeof(t[0])) {
        strcpy(nome, "pasta");
        return;
    }
    wcscpy(t, pasta);
    while (n > 3 && t[n - 1] == L'\\')
        t[--n] = 0;
    ultimo = t;
    for (size_t i = 0; i + 1 < n; i++)
        if (t[i] == L'\\')
            ultimo = t + i + 1;
    texto_utf8(ultimo, nome, BCF_TEXTO_MAX + 1);
    if (!nome[0])
        strcpy(nome, "pasta");
}

/* Pasta de destino de arquivos soltos no ponto (x, y) da tela: a pasta da janela do Explorador embaixo do ponto,
 * ou a Área de Trabalho do usuário para qualquer outra coisa. */
static wchar_t *achar_destino(uint16_t x, uint16_t y, char nome[BCF_TEXTO_MAX + 1])
{
    POINT pt;
    HWND w, raiz = NULL;
    wchar_t classe[64];
    PWSTR p = NULL;
    wchar_t *destino = NULL;
    pt.x = x;
    pt.y = y;
    w = WindowFromPoint(pt);
    if (w)
        raiz = GetAncestor(w, GA_ROOT);
    if (raiz && GetClassNameW(raiz, classe, 64) > 0 && wcscmp(classe, L"CabinetWClass") == 0) {
        wchar_t *pasta = pasta_do_explorador(raiz);
        DWORD a = pasta ? GetFileAttributesW(pasta) : INVALID_FILE_ATTRIBUTES;
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
            nome_da_pasta(pasta, nome);
            return pasta;
        }
        free(pasta);
    }
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &p)) && p)
        destino = _wcsdup(p);
    CoTaskMemFree(p);
    strcpy(nome, "Área de Trabalho");
    return destino;
}

static void soltar_concluir(item_fila *it)
{
    char nome[BCF_TEXTO_MAX + 1], texto[160];
    unsigned movidos = 0;
    int situacao = TRANSF_ERRO_GRAVAR;
    wchar_t *destino;
    item_fila *r;
    if (!it->pasta)
        return;
    destino = achar_destino(it->x, it->y, nome);
    if (destino)
        situacao = mover_itens(it->pasta, destino, &movidos);
    apagar_arvore(it->pasta);  /* o que não deu para mover */
    if (situacao == TRANSF_FEITO) {
        registro("Arquivos soltos: %u item(ns) movidos para %s", movidos, nome);
        texto_curto(texto, nome);
    } else {
        registro("Arquivos soltos: erro ao mover para %s (%u item(ns) movidos)", nome, movidos);
        snprintf(texto, sizeof(texto), "Erro ao gravar em %s", nome);
        texto[sizeof(texto) - 1] = 0;
    }
    free(destino);
    r = item_novo(R_RESULTADO, it->sessao);
    if (!r)
        return;
    r->a = it->a;
    r->b = (uint32_t)situacao;
    texto_curto(r->texto, texto);
    fila_para_rede(r);
}

/* ======================== Sessão e fila ======================== */

static void sessao_comecou(uint32_t sessao)
{
    g_sessao = sessao;
    g_mudou_pendente = 0;
    if (!g_vigiando && AddClipboardFormatListener(g_janela))
        g_vigiando = 1;
}

static void sessao_acabou(uint32_t sessao)
{
    wchar_t **manter;
    if (sessao != g_sessao)
        return;
    if (g_vigiando)
        RemoveClipboardFormatListener(g_janela);
    g_vigiando = 0;
    g_sessao = 0;
    g_mudou_pendente = 0;
    /* Oferta do PC ainda sob demanda (sem sessão não dá mais para atender) ou texto que veio do PC (não fica na
     * máquina depois que o técnico sai): sai da área de transferência. */
    if (((g_oferta && !g_oferta_renderizada) || g_texto_do_pc) && GetClipboardOwner() == g_janela && abrir_area()) {
        EmptyClipboard();
        CloseClipboard();
    }
    g_oferta = 0;
    g_texto_do_pc = 0;
    /* Pastas temporárias desta sessão, menos as dos colares que ainda estão na área de transferência. */
    manter = g_n_pastas ? malloc((size_t)g_n_pastas * sizeof(*manter)) : NULL;
    for (int i = 0; manter && i < g_n_pastas; i++)
        manter[i] = g_pastas[i].caminho;
    limpar_temporarias_da_sessao(sessao, manter, manter ? g_n_pastas : 0);
    free(manter);
}

static void processar_fila(void)
{
    item_fila *it;
    if (g_em_render || g_na_fila)
        return;  /* depois do colar (ou na volta de fora) a fila é olhada de novo */
    g_na_fila = 1;
    while (!g_em_render && (it = fila_principal_tirar()) != NULL) {
        switch (it->tipo) {
        case P_COMECOU:
            sessao_comecou(it->sessao);
            break;
        case P_ACABOU:
            sessao_acabou(it->sessao);
            break;
        case P_TEXTO:
            if (it->sessao == g_sessao)
                por_texto(it->dados, it->n);
            break;
        case P_ARQUIVOS:
            if (it->sessao == g_sessao)
                por_oferta(it->a, it->b);
            break;
        case P_SOLTAR:
            /* Mesmo se a sessão já acabou: os arquivos chegaram inteiros e a pessoa os soltou. */
            soltar_concluir(it);
            break;
        default:
            break;
        }
        item_liberar(it);
    }
    g_na_fila = 0;
}

LRESULT CALLBACK area_janela(HWND janela, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLIPBOARDUPDATE:
    case WM_APP_MUDOU:
        area_mudou();
        return 0;
    case WM_RENDERFORMAT:
        if (wp == CF_HDROP)
            renderizar();
        return 0;
    case WM_RENDERALLFORMATS:
        renderizar_tudo();
        return 0;
    case WM_DESTROYCLIPBOARD:
        area_destruida();
        return 0;
    case WM_APP_FILA:
        processar_fila();
        return 0;
    case WM_TIMER:
        if (wp == TIMER_DESCARTE)
            pastas_limpar_vencidas();
        return 0;
    case WM_CLOSE:
        DestroyWindow(janela);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(janela, msg, wp, lp);
}

void area_terminar(void)
{
    pastas_limpar_vencidas();
    /* As outras pastas de colar continuam: o CF_HDROP entregue fica na área de transferência depois que o agente
     * fecha, ou saiu dela há menos de 2 minutos. Vão embora na limpeza de 24 horas. */
    for (int i = 0; i < g_n_pastas; i++)
        free(g_pastas[i].caminho);
    free(g_pastas);
    g_pastas = NULL;
    g_n_pastas = g_cap_pastas = 0;
    if (g_com == 1)
        CoUninitialize();
    g_com = 0;
}
