#!/usr/bin/env bash
# Gera as telas, as fichas, os comprovantes e as fotos do painel no celular usados no vídeo, com o programa de
# verdade (versão Rede) e o evento de exemplo "Arraiá da Praça". Precisa do .NET 10, do libfaketime (as fichas
# saem com a data e a hora da festa) e do Chromium headless (painel).
set -euo pipefail
raiz="$(cd "$(dirname "$0")/.." && pwd)"
saida="$raiz/video/material"
rm -rf "$saida"
mkdir -p "$saida"
relogio="$(mktemp)"
echo "2026-06-20 17:40:00" > "$relogio"
export DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1
dotnet build "$raiz/rede/tests/BCFichas.Tests/BCFichas.Tests.csproj" -c Debug -v q -nologo
navegador="$(ls /opt/pw-browsers/chromium_headless_shell-*/chrome-headless-shell-linux64/chrome-headless-shell 2>/dev/null | head -1 || true)"
# O relógio falso vale só para o processo dos testes (o MSBuild trava com a hora parada)
config="$(mktemp --suffix=.runsettings)"
cat > "$config" <<XML
<RunSettings><RunConfiguration><EnvironmentVariables>
  <BCFICHAS_VIDEO>$saida</BCFICHAS_VIDEO>
  <BCFICHAS_RELOGIO>$relogio</BCFICHAS_RELOGIO>
  <BCFICHAS_NAVEGADOR>$navegador</BCFICHAS_NAVEGADOR>
  <TZ>America/Sao_Paulo</TZ>
  <FAKETIME_TIMESTAMP_FILE>$relogio</FAKETIME_TIMESTAMP_FILE>
  <FAKETIME_NO_CACHE>1</FAKETIME_NO_CACHE>
  <FAKETIME_DONT_FAKE_MONOTONIC>1</FAKETIME_DONT_FAKE_MONOTONIC>
  <LD_PRELOAD>/usr/lib/x86_64-linux-gnu/faketime/libfaketime.so.1</LD_PRELOAD>
</EnvironmentVariables></RunConfiguration></RunSettings>
XML
dotnet test "$raiz/rede/tests/BCFichas.Tests/BCFichas.Tests.csproj" --no-build -c Debug --settings "$config" \
  --filter "FullyQualifiedName~VideoDaApresentacao" --logger "console;verbosity=normal"
rm -f "$config"
rm -f "$relogio"
find "$saida" -name '*.png' | sort
