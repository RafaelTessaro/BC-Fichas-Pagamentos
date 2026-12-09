/*
 * tela.h - ladrilhos 64x64: achar mudanças, codificar a mensagem TELA (agente) e aplicá-la (viewer).
 *
 * FORMATO DE PIXEL (os dois lados): BGRX de 32 bits, de cima para baixo, sem folga no fim da linha.
 *   Pixel (x, y) começa no byte (y * largura + x) * 4: [0] = azul, [1] = verde, [2] = vermelho, [3] = X.
 *   É exatamente o DIB de 32 bits de cima para baixo do Windows (BITMAPINFOHEADER com biBitCount = 32,
 *   biHeight = -altura, BI_RGB), como sai de CreateDIBSection + BitBlt no agente e como entra em StretchDIBits no
 *   viewer. O byte X é ignorado ao codificar (só B, G, R vão pela rede) e o viewer grava 0 nele. Ao comparar, o
 *   agente compara os 4 bytes (se X variasse à toa, só mandaria a mais; a imagem chega certa do mesmo jeito).
 *
 * Agente (uma 'tela_estado' por sessão):
 *   tela_estado_iniciar(&te);
 *   ao receber PEDIR_TELA: se inteira, tela_pedir_inteira(&te);
 *     repete (até 10 por segundo, por até 1 s): captura; n = tela_comparar(&te, bits, l, a); se n > 0, para;
 *     tela_codificar_retangulos(&te, bits, limite, &quadro, &n_texto, NULL);
 *     quadro_enviar(&s, quadro, n_texto);
 *   (com 0 retângulos depois de 1 s, tela_codificar_retangulos monta a TELA vazia do mesmo jeito)
 *   fim da sessão: tela_estado_liberar(&te).
 *
 * Viewer: msg_tela_ler_cabecalho(t, n, &l, &a, &q); se (l, a) mudou, recria o quadro de l x a (preto);
 *   tela_aplicar_retangulos(bits, l, a, t, n); desenha; manda PEDIR_TELA 0.
 */
#ifndef BCF_TELA_H
#define BCF_TELA_H

#include "bcf.h"

/* Limite padrão sugerido para uma TELA (texto do quadro), em bytes. */
#define TELA_LIMITE_PADRAO (4u * 1024u * 1024u)

typedef struct tela_ret {
    uint16_t x, y, l, a;
} tela_ret;

typedef struct tela_estado {
    uint16_t largura, altura;   /* tamanho da última tela mandada (0 = nenhuma ainda) */
    uint8_t *anterior;          /* última tela mandada, BGRX (largura * altura * 4) */
    uint8_t *pendente;          /* 1 byte por ladrilho: 1 = mandar mesmo sem mudança */
    tela_ret *rets;             /* retângulos achados por tela_comparar */
    size_t n_rets;
    uint8_t *bgr;               /* trabalho: pixels BGR de um retângulo (até largura * 64 * 3) */
    uint8_t *quadro;            /* mensagem TELA montada, depois de QUADRO_CABECALHO bytes de folga */
    size_t cap_quadro;
    uint16_t fileira_inicio;    /* fileira por onde começar (revezamento quando o limite corta) */
} tela_estado;

void tela_estado_iniciar(tela_estado *e);
void tela_estado_liberar(tela_estado *e);

/* Marca a tela toda para ir na próxima TELA (PEDIR_TELA com 1). */
void tela_pedir_inteira(tela_estado *e);

/*
 * Compara a captura (BGRX, largura x altura, 1..8192 cada) com a última tela mandada e monta a lista de retângulos:
 * ladrilhos 64x64 mudados (ou pendentes) vizinhos na mesma fileira viram um retângulo só. Se o tamanho mudou, a
 * tela toda fica pendente. Devolve a quantidade de retângulos (>= 0), BCF_ERRO (tamanho inválido) ou
 * BCF_ERRO_MEMORIA.
 */
int tela_comparar(tela_estado *e, const uint8_t *captura, uint16_t largura, uint16_t altura);

/*
 * Monta a mensagem TELA com os retângulos de tela_comparar, na ordem, até 'limite' bytes de texto (o primeiro
 * retângulo sempre entra; no máximo QUADRO_TEXTO_MAX). Cada retângulo vai como cor sólida (código 1) se tiver uma
 * cor só, senão BGR comprimido com mz_compress2 nível 1 (código 0). Os retângulos que entraram são copiados para a
 * "última tela mandada"; os que não couberam continuam diferentes e vão na próxima. 'captura' tem de ser a mesma
 * passada a tela_comparar. *quadro aponta para o buffer interno (folga de QUADRO_CABECALHO + texto); mande com
 * quadro_enviar(s, *quadro, *n_texto). Com 0 retângulos, monta a TELA vazia. *codificados (pode ser NULL) recebe
 * quantos retângulos entraram. BCF_OK, BCF_ERRO ou BCF_ERRO_MEMORIA.
 */
int tela_codificar_retangulos(tela_estado *e, const uint8_t *captura, size_t limite, uint8_t **quadro,
                              size_t *n_texto, size_t *codificados);

/*
 * Viewer: aplica a mensagem TELA (t, n; t[0] = MSG_TELA) no quadro BGRX de largura x altura, que tem de ser o
 * tamanho que a TELA traz (msg_tela_ler_cabecalho). Recusa (BCF_ERRO_PROTOCOLO: feche a conexão) tamanho fora de
 * 1..8192 ou diferente, retângulo vazio ou fora da tela, codificação desconhecida, dados maiores que a mensagem,
 * cor sólida com tamanho != 3, zlib quebrado, tamanho descomprimido diferente de l * a * 3 e bytes sobrando depois
 * do zlib. Pode ter desenhado parte antes de achar o erro. BCF_OK, BCF_ERRO_PROTOCOLO ou BCF_ERRO_MEMORIA.
 */
int tela_aplicar_retangulos(uint8_t *quadro, uint16_t largura, uint16_t altura, const uint8_t *t, size_t n);

/* Bytes de um quadro BGRX (largura * altura * 4), ou 0 se o tamanho estiver fora de 1..8192. */
size_t tela_bytes(uint16_t largura, uint16_t altura);

/* Agente: coordenada absoluta do SendInput, x * 65535 / (largura - 1) (x além da tela fica na borda; largura 1 dá
 * 0). Serve para y com a altura. */
uint16_t tela_mouse_absoluto(uint16_t x, uint16_t largura);

#endif
