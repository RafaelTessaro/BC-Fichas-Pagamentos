@echo off
setlocal EnableExtensions
rem BCF Viewer - tirar o agente desta maquina de fichas (tarefa, regra do firewall e a pasta C:\BCFViewer).
rem Nao mexe no UltraVNC nem no BC Fichas.
rem fltmc so funciona como administrador. Sem ser administrador ele pode sair com codigo NEGATIVO, que
rem "if not errorlevel 1" tomaria como sucesso: por isso o && (que so segue com codigo 0).
fltmc >nul 2>&1 && goto admin
if "%~1"=="/elevado" (
  echo Este arquivo precisa rodar como administrador, e o Windows nao deixou.
  echo Entre no Windows com um usuario administrador e tente de novo.
  call :pausa
  exit /b 1
)
rem O caminho vai por variavel: pasta com ( ) & ou ' no nome (ex.: "BCFViewer (1)") nao quebra.
set "BCF_CMD=%~f0"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$q=[char]34; try { Start-Process -FilePath $env:ComSpec -ArgumentList ('/s /c ' + $q + $q + $env:BCF_CMD + $q + ' /elevado' + $q) -Verb RunAs -ErrorAction Stop } catch { exit 1 }"
if errorlevel 1 (
  echo Para continuar, toque em Sim na pergunta do Windows.
  call :pausa
)
exit /b

:admin
set "TAREFA=BCF Viewer Agente"
if defined BCFV_SEM_PAUSA goto tirar
echo Isto tira o BCF Viewer desta maquina (o acesso remoto pelo BCF Viewer para de funcionar aqui).
choice /C SN /M "Tem certeza"
if errorlevel 2 exit /b 0
:tirar
schtasks /End /TN "%TAREFA%" >nul 2>&1
taskkill /F /IM BCFViewerAgente.exe >nul 2>&1
schtasks /Delete /TN "%TAREFA%" /F >nul 2>&1
netsh advfirewall firewall delete rule name="%TAREFA%" >nul 2>&1
rem Espera o Windows soltar o executavel antes de apagar a pasta.
ping -n 3 127.0.0.1 >nul
if exist "C:\BCFViewer" rmdir /S /Q "C:\BCFViewer"
if exist "C:\BCFViewer" (
  echo Nao consegui apagar a pasta C:\BCFViewer inteira. Reinicie o Windows e apague a pasta.
  call :pausa
  exit /b 1
)
echo.
echo PRONTO. O BCF Viewer saiu desta maquina.
call :pausa
exit /b 0

:pausa
rem Nos testes automaticos (BCFV_SEM_PAUSA=1) nao para para esperar uma tecla.
if not defined BCFV_SEM_PAUSA pause
exit /b 0
