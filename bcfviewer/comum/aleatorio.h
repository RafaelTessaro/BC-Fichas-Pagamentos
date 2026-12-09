/*
 * aleatorio.h - números aleatórios do sistema (únicos usados pelo BCF Viewer).
 * Windows: BCryptGenRandom(NULL, buf, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) (bcrypt). Linux: getrandom ou /dev/urandom.
 */
#ifndef BCF_ALEATORIO_H
#define BCF_ALEATORIO_H

#include "bcf.h"

/* Enche buf com n bytes aleatórios. BCF_OK ou BCF_ERRO (nunca devolve bytes fracos: em erro, não use buf). */
int aleatorio(void *buf, size_t n);

#endif
