# Makefile do BCF Viewer
#
#   make                    saida/BCFViewerAgente.exe e saida/BCFViewer.exe (i686-w64-mingw32-gcc; cada um só se
#                           houver fontes em agente/*.c ou viewer/*.c) e a biblioteca comum para Windows
#   make testes-linux       compila e roda testes/testes_comum.c no Linux (gcc)
#   make testes-linux-san   o mesmo com -fsanitize=address,undefined
#   make testes-windows     saida/testes_comum.exe (e saida/e2e.exe, se houver testes/e2e.c)
#   make limpar             apaga saida/
#
# Tudo compila com -Wall -Wextra sem avisos. O miniz e o Monocypher (terceiros/, sem mudança) entram como objetos;
# no miniz desligamos o que não usamos com -D (sem arquivos .zip, sem stdio, sem nomes do zlib).

SAIDA    := saida
CC_WIN   ?= i686-w64-mingw32-gcc
AR_WIN   ?= i686-w64-mingw32-ar
WINDRES  ?= i686-w64-mingw32-windres
CC_LINUX ?= gcc

MINIZ_DEFS  := -DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_TIME -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES
CFLAGS_BASE := -std=gnu11 -Wall -Wextra $(MINIZ_DEFS) -MMD -MP
CFLAGS_WIN  := $(CFLAGS_BASE) -Os -ffunction-sections -fdata-sections \
               -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -DUNICODE -D_UNICODE
LDFLAGS_WIN := -s -static -Wl,--gc-sections
# Sem -lbcrypt nem -liphlpapi: bcrypt.dll e iphlpapi.dll não são KnownDLLs e são carregadas de <system32> na hora
# (dll_do_sistema em comum/aleatorio.c), para uma DLL plantada ao lado do .exe não entrar no lugar.
LIBS_WIN    := -lws2_32 -lgdi32 -luser32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -loleaut32 -luuid -lshlwapi \
               -ladvapi32 -lkernel32
LIBS_AGENTE ?= $(LIBS_WIN)
LIBS_VIEWER ?= $(LIBS_WIN)
CFLAGS_LINUX := $(CFLAGS_BASE) -O2 -g
CFLAGS_SAN   := $(CFLAGS_BASE) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
                -fno-sanitize-recover=all

OBJ_WIN   := $(SAIDA)/obj/win
OBJ_LINUX := $(SAIDA)/obj/linux
OBJ_SAN   := $(SAIDA)/obj/san

TERCEIROS      := terceiros/monocypher/monocypher.c terceiros/miniz/miniz.c
COMUM_PORTATIL := $(filter-out comum/rede_win.c,$(wildcard comum/*.c))
COMUM_WIN      := $(COMUM_PORTATIL) comum/rede_win.c

LIB_WIN     := $(OBJ_WIN)/libbcf.a
LIB_WIN_OBJ := $(patsubst %.c,$(OBJ_WIN)/%.o,$(COMUM_WIN) $(TERCEIROS))

AGENTE_FONTES := $(wildcard agente/*.c)
AGENTE_RC     := $(wildcard agente/agente.rc)
AGENTE_OBJ    := $(patsubst %.c,$(OBJ_WIN)/%.o,$(AGENTE_FONTES)) $(patsubst %.rc,$(OBJ_WIN)/%.res.o,$(AGENTE_RC))
VIEWER_FONTES := $(wildcard viewer/*.c)
VIEWER_RC     := $(wildcard viewer/viewer.rc)
VIEWER_OBJ    := $(patsubst %.c,$(OBJ_WIN)/%.o,$(VIEWER_FONTES)) $(patsubst %.rc,$(OBJ_WIN)/%.res.o,$(VIEWER_RC))
E2E_FONTES    := $(wildcard testes/e2e.c)
# e2e do viewer: a parte de rede de verdade do programa do PC (sem as janelas), contra o agente de verdade
E2E_VIEWER_FONTES := $(wildcard testes/e2e_viewer.c)
E2E_VIEWER_OBJ    := $(OBJ_WIN)/testes/e2e_viewer.o $(OBJ_WIN)/viewer/sessao_rede.o $(OBJ_WIN)/viewer/arquivos.o \
                     $(OBJ_WIN)/viewer/util.o

PROGRAMAS := $(strip $(if $(AGENTE_FONTES),$(SAIDA)/BCFViewerAgente.exe) $(if $(VIEWER_FONTES),$(SAIDA)/BCFViewer.exe))

LINUX_OBJ := $(patsubst %.c,$(OBJ_LINUX)/%.o,$(COMUM_PORTATIL) $(TERCEIROS) testes/testes_comum.c)
SAN_OBJ   := $(patsubst %.c,$(OBJ_SAN)/%.o,$(COMUM_PORTATIL) $(TERCEIROS) testes/testes_comum.c)

.PHONY: all testes-linux testes-linux-san testes-windows limpar
.DEFAULT_GOAL := all

all: $(LIB_WIN) $(PROGRAMAS)
	@$(if $(PROGRAMAS),true,echo "agente/ e viewer/ ainda sem fontes: só a biblioteca comum foi compilada")

# ---- Windows ----

$(LIB_WIN): $(LIB_WIN_OBJ)
	@rm -f $@
	$(AR_WIN) rcs $@ $^

$(OBJ_WIN)/%.o: %.c
	@mkdir -p $(@D)
	$(CC_WIN) $(CFLAGS_WIN) -c $< -o $@

$(OBJ_WIN)/%.res.o: %.rc $(wildcard agente/*.manifest viewer/*.manifest agente/*.ico viewer/*.ico)
	@mkdir -p $(@D)
	$(WINDRES) -O coff -I$(<D) $< -o $@

$(SAIDA)/BCFViewerAgente.exe: $(AGENTE_OBJ) $(LIB_WIN)
	$(CC_WIN) -mwindows $(LDFLAGS_WIN) -o $@ $(AGENTE_OBJ) $(LIB_WIN) $(LIBS_AGENTE)

$(SAIDA)/BCFViewer.exe: $(VIEWER_OBJ) $(LIB_WIN)
	$(CC_WIN) -mwindows -municode $(LDFLAGS_WIN) -o $@ $(VIEWER_OBJ) $(LIB_WIN) $(LIBS_VIEWER)

$(SAIDA)/testes_comum.exe: $(OBJ_WIN)/testes/testes_comum.o $(LIB_WIN)
	$(CC_WIN) $(LDFLAGS_WIN) -o $@ $^ $(LIBS_WIN)

$(SAIDA)/e2e.exe: $(OBJ_WIN)/testes/e2e.o $(LIB_WIN)
	$(CC_WIN) $(LDFLAGS_WIN) -o $@ $^ $(LIBS_WIN)

$(SAIDA)/e2e_viewer.exe: $(E2E_VIEWER_OBJ) $(LIB_WIN)
	$(CC_WIN) $(LDFLAGS_WIN) -o $@ $^ $(LIBS_WIN)

testes-windows: $(SAIDA)/testes_comum.exe $(if $(E2E_FONTES),$(SAIDA)/e2e.exe) \
                $(if $(E2E_VIEWER_FONTES),$(SAIDA)/e2e_viewer.exe)

# ---- Linux (testes) ----

$(OBJ_LINUX)/%.o: %.c
	@mkdir -p $(@D)
	$(CC_LINUX) $(CFLAGS_LINUX) -c $< -o $@

$(OBJ_SAN)/%.o: %.c
	@mkdir -p $(@D)
	$(CC_LINUX) $(CFLAGS_SAN) -c $< -o $@

$(SAIDA)/testes_comum: $(LINUX_OBJ)
	$(CC_LINUX) -o $@ $^ -lpthread

$(SAIDA)/testes_comum_san: $(SAN_OBJ)
	$(CC_LINUX) -fsanitize=address,undefined -o $@ $^ -lpthread

testes-linux: $(SAIDA)/testes_comum
	./$(SAIDA)/testes_comum $(SAIDA)

testes-linux-san: $(SAIDA)/testes_comum_san
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 ./$(SAIDA)/testes_comum_san $(SAIDA)

# O miniz compara mz_ulong de 32 bits com 0xFFFFFFFF (aviso inofensivo no mingw de 32 bits; não editamos o miniz).
$(OBJ_WIN)/terceiros/miniz/miniz.o: CFLAGS_WIN += -Wno-type-limits
$(OBJ_LINUX)/terceiros/miniz/miniz.o: CFLAGS_LINUX += -Wno-type-limits
$(OBJ_SAN)/terceiros/miniz/miniz.o: CFLAGS_SAN += -Wno-type-limits

limpar:
	rm -rf $(SAIDA)

-include $(shell find $(SAIDA)/obj -name '*.d' 2>/dev/null)
