/*
 * aleatorio.h - números aleatórios do sistema (únicos usados pelo BCF Viewer).
 * Windows: BCryptGenRandom(NULL, buf, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG), de <system32>\bcrypt.dll carregada com
 * dll_do_sistema (nada de bcrypt.dll importada do jeito normal). Linux: getrandom ou /dev/urandom.
 */
#ifndef BCF_ALEATORIO_H
#define BCF_ALEATORIO_H

#include "bcf.h"

/* Enche buf com n bytes aleatórios. BCF_OK ou BCF_ERRO (nunca devolve bytes fracos: em erro, não use buf). */
int aleatorio(void *buf, size_t n);

#ifdef _WIN32
/* Carrega <system32>\nome (ex.: L"bcrypt.dll"), com as dependências dela procuradas a partir da pasta do sistema e
 * nunca da pasta do programa: uma DLL plantada ao lado do .exe (na pasta Downloads, por exemplo) não entra. Para
 * DLLs que não são KnownDLLs. NULL se não deu (o HMODULE; solte com FreeLibrary quando não precisar mais). */
void *dll_do_sistema(const wchar_t *nome);
#endif

#endif
