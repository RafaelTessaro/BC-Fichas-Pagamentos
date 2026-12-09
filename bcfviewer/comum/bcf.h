/*
 * bcf.h - constantes do protocolo do BCF Viewer (PROTOCOLO.md) e códigos de volta comuns.
 *
 * Todo o código de comum/ é C portátil: compila com gcc no Linux (testes) e com i686-w64-mingw32-gcc.
 * Convenção de volta das funções que podem falhar: BCF_OK (0) ou um código negativo abaixo.
 */
#ifndef BCF_H
#define BCF_H

#include <stddef.h>
#include <stdint.h>

/* ---- Geral ---- */
#define BCF_VERSAO        1        /* versão do protocolo (OLÁ, DESAFIO, procura) */
#define BCF_PORTA         5960     /* TCP para a sessão, UDP para a procura */
#define BCF_TEXTO_MAX     63       /* textos curtos: 1 byte de tamanho + até 63 bytes UTF-8 */

/* ---- Códigos de volta ---- */
#define BCF_OK              0
#define BCF_ERRO           -1  /* erro geral: parâmetro inválido, arquivo, aleatório indisponível */
#define BCF_ERRO_REDE      -2  /* mandar ou receber falhou: conexão caiu ou tempo esgotado */
#define BCF_ERRO_PROTOCOLO -3  /* o outro lado mandou algo fora do protocolo: feche a conexão */
#define BCF_ERRO_SENHA     -4  /* senha incorreta */
#define BCF_ERRO_MEMORIA   -5  /* faltou memória */
#define BCF_ERRO_VERSAO    -6  /* OLÁ de outra versão: o agente responde situação 3 */
#define BCF_ERRO_LIMITE    -7  /* campo fora dos limites (quantidade, total, tamanho, flags...) */
#define BCF_ERRO_CAMINHO   -8  /* caminho de arquivo recusado por caminho_relativo_valido */

/* ---- Situações do DESAFIO ---- */
#define SITUACAO_PODE_ENTRAR  0
#define SITUACAO_SEM_SENHA    1
#define SITUACAO_TENTATIVAS   2  /* muitas tentativas erradas, espere */
#define SITUACAO_VERSAO       3  /* versão incompatível */
#define SITUACAO_OCUPADA      4  /* a máquina já está sendo acessada */

/* ---- Quadros cifrados ---- */
#define QUADRO_CABECALHO     20u          /* 4 (L) + 16 (mac): folga que vem antes do texto */
#define QUADRO_L_MIN         17u
#define QUADRO_L_MAX         16777216u    /* 16 MiB */
#define QUADRO_TEXTO_MAX     (QUADRO_L_MAX - 16u)
#define QUADRO_SENHA_ERRADA  0xFFFFFFFEu  /* mandado sem cifra no lugar do primeiro L */

/* ---- Tipos de mensagem (primeiro byte do texto de um quadro) ---- */
#define MSG_ENTRAR           0x01
#define MSG_BEM_VINDO        0x02
#define MSG_PEDIR_TELA       0x10
#define MSG_MOUSE            0x11
#define MSG_TECLA            0x12
#define MSG_CTRL_ALT_DEL     0x13
#define MSG_TCHAU            0x1F
#define MSG_TELA             0x20
#define MSG_AVISO            0x21
#define MSG_AREA_TEXTO       0x50
#define MSG_AREA_ARQUIVOS    0x51
#define MSG_PEDIR_ARQUIVOS   0x52
#define MSG_TRANSF_INICIO    0x53
#define MSG_TRANSF_ITEM      0x54
#define MSG_TRANSF_DADOS     0x55
#define MSG_TRANSF_FIM       0x56
#define MSG_TRANSF_CANCELAR  0x57
#define MSG_TRANSF_RESULTADO 0x58

/* ---- Flags ---- */
#define BEM_VINDO_ACEITA_ENTRADA  0x00000001u  /* bit 0: aceita mouse e teclado */
#define MOUSE_ESQUERDO            0x01
#define MOUSE_DIREITO             0x02
#define MOUSE_MEIO                0x04
#define TECLA_SOLTOU              0x01
#define TECLA_ESTENDIDA           0x02
#define ITEM_PASTA                0x01

/* ---- Tela ---- */
#define TELA_LADRILHO        64
#define TELA_MAX             8192         /* largura e altura máximas */
#define TELA_CODIF_ZLIB      0
#define TELA_CODIF_SOLIDA    1

/* ---- Área de transferência e arquivos (seção 6) ---- */
#define AREA_TEXTO_MAX       1048576u               /* 1 MiB */
#define TRANSF_ITENS_MAX     10000u
#define TRANSF_TOTAL_MAX     4294967296ull          /* 4 GiB */
#define TRANSF_DADOS_MAX     262144u                /* bytes por TRANSF_DADOS */
#define CAMINHO_MAX          1024u                  /* bytes de um caminho */
#define CAMINHO_PARTES_MAX   32u
#define CAMINHO_PARTE_MAX    255u

#define TRANSF_MOTIVO_COLAR  0  /* resposta a PEDIR_ARQUIVOS (id = geração) */
#define TRANSF_MOTIVO_SOLTAR 1  /* arquivos arrastados e soltos (só do viewer para o agente) */

/* Situação do TRANSF_RESULTADO */
#define TRANSF_FEITO         0
#define TRANSF_CANCELADO     1
#define TRANSF_SEM_ESPACO    2
#define TRANSF_ERRO_GRAVAR   3
#define TRANSF_RECUSADO      4

#endif
