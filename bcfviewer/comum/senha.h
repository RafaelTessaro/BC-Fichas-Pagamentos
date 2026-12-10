/*
 * senha.h - senha própria do BCF Viewer: chave da senha K (Argon2id), arquivo senha.dat e tentativas erradas.
 *
 * senha.dat (61 bytes): "BCFS", versão 1, nb_blocks u32, nb_passes u32, sal[16], K[32].
 * K = Argon2id(senha UTF-8, sal, nb_blocks, nb_passes, 1 lane), ad = "BCF Viewer senha v1", sem key, 32 bytes.
 */
#ifndef BCF_SENHA_H
#define BCF_SENHA_H

#include "bcf.h"

#define SENHA_DAT_TAM         61
#define SENHA_NB_BLOCKS       65536u    /* 64 MiB: padrão ao criar */
#define SENHA_NB_PASSES       3u
#define SENHA_NB_BLOCKS_MIN   8u        /* limites aceitos ao ler senha.dat e o DESAFIO */
#define SENHA_NB_BLOCKS_MAX   1048576u
#define SENHA_NB_PASSES_MIN   1u
#define SENHA_NB_PASSES_MAX   10u
#define SENHA_MIN_CARACTERES  8

/* Caminho de arquivo: UTF-16 no Windows (wchar_t, L"..."), char no Linux. Use BCF_T("texto") para literais. */
#ifdef _WIN32
#include <wchar.h>
typedef wchar_t bcf_char;
#define BCF_T(s) L##s
#else
typedef char bcf_char;
#define BCF_T(s) s
#endif

typedef struct senha_dados {
    uint32_t nb_blocks;
    uint32_t nb_passes;
    uint8_t sal[16];
    uint8_t k[32];      /* segredo: apague com senha_apagar quando não precisar mais */
} senha_dados;

/* 1 se nb_blocks está em 8..1048576 e nb_passes em 1..10. */
int senha_parametros_validos(uint32_t nb_blocks, uint32_t nb_passes);

/*
 * Calcula K (Argon2id) da senha em UTF-8 (n bytes). Aloca nb_blocks KiB enquanto calcula (64 MiB no padrão).
 * BCF_OK, BCF_ERRO (parâmetros fora dos limites) ou BCF_ERRO_MEMORIA. Demora (é de propósito).
 */
int senha_derivar_k(uint8_t k[32], const char *senha, size_t n, const uint8_t sal[16], uint32_t nb_blocks,
                    uint32_t nb_passes);

/* Senha nova: sal aleatório novo, parâmetros padrão (65536, 3) e K. BCF_OK, BCF_ERRO ou BCF_ERRO_MEMORIA. */
int senha_criar(senha_dados *d, const char *senha, size_t n);

/* 1 se a senha (UTF-8, n bytes) tem pelo menos 8 caracteres. */
int senha_aceitavel(const char *senha, size_t n);

/* Monta os 61 bytes do senha.dat (apague o buffer depois: tem K). */
void senha_dat_montar(uint8_t saida[SENHA_DAT_TAM], const senha_dados *d);
/* Lê os bytes do senha.dat: marca, versão e tamanho exatos, parâmetros nos limites. BCF_OK ou BCF_ERRO. */
int senha_dat_ler(const uint8_t *buf, size_t n, senha_dados *d);

/*
 * Lê o arquivo senha.dat. BCF_OK ou BCF_ERRO (= "sem senha definida": arquivo ausente, curto, longo ou estranho).
 * O agente chama a cada conexão.
 */
int senha_ler(const bcf_char *caminho, senha_dados *d);

/*
 * Grava senha.dat: escreve "caminho.tmp" e troca (Windows: MoveFileExW com MOVEFILE_REPLACE_EXISTING |
 * MOVEFILE_WRITE_THROUGH; Linux: rename). BCF_OK ou BCF_ERRO.
 */
int senha_gravar(const bcf_char *caminho, const senha_dados *d);

/* Apaga (crypto_wipe) os dados da senha. */
void senha_apagar(senha_dados *d);

/*
 * Tentativas erradas (agente): guarda as horas das últimas 5 falhas (de qualquer endereço). Bloqueado = as 5
 * últimas falhas cabem em 5 minutos e ainda não passaram 5 minutos da última. 'agora_ms' é um relógio monotônico
 * em milissegundos (no Windows, rede_agora_ms() = GetTickCount64()).
 *
 * Com várias conexões em paralelo, o agente reserva a tentativa (conta a falha) ANTES de mandar o DESAFIO de
 * situação 0, dentro da mesma trava que confere tentativas_bloqueado, e a desfaz (tentativas_desfazer) se nenhuma
 * senha foi testada: entrou, ou fechou sem mandar um primeiro quadro inteiro (o PC faz isso quando a senha lembrada
 * não serve para o sal da máquina). Fica contada só se o primeiro quadro não for o ENTRAR certo. Assim nunca há mais
 * palpites em andamento do que o limite deixa. Nada aqui tem trava: quem usa de várias linhas protege.
 */
#define TENTATIVAS_MAX       5
#define TENTATIVAS_JANELA_MS 300000u

typedef struct tentativas {
    uint64_t horas[TENTATIVAS_MAX];  /* da mais antiga para a mais nova */
    unsigned n;
} tentativas;

void tentativas_iniciar(tentativas *t);
void tentativas_falhou(tentativas *t, uint64_t agora_ms);
/* Tira a falha contada com tentativas_falhou(t, hora_ms) (a mais nova com essa hora). Se ela já saiu da lista
 * (vieram 5 falhas depois), não faz nada. */
void tentativas_desfazer(tentativas *t, uint64_t hora_ms);
/* 1 = responda situação 2 (muitas tentativas erradas) a qualquer OLÁ. */
int tentativas_bloqueado(const tentativas *t, uint64_t agora_ms);

#endif
