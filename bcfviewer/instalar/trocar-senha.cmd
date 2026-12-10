@echo off
setlocal EnableExtensions
rem BCF Viewer - trocar a senha do BCF Viewer nesta maquina de fichas (o agente nao precisa ser reiniciado).
if not exist "C:\BCFViewer\BCFViewerAgente.exe" (
  echo O agente do BCF Viewer nao esta instalado nesta maquina. Rode o instalar.cmd primeiro.
  call :pausa
  exit /b 1
)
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
:senha
echo Escolha a NOVA senha do BCF Viewer (pelo menos 8 caracteres). Uma janela preta vai abrir pedindo duas vezes.
echo Lembre de trocar tambem nas outras maquinas, para todas ficarem com a mesma senha.
echo.
rem So o codigo 0 vale como senha gravada (fechar a janela da senha no X da um codigo negativo).
"C:\BCFViewer\BCFViewerAgente.exe" --definir-senha
if %errorlevel% equ 0 goto ok
echo.
echo A senha nao foi trocada (senha curta, as duas nao eram iguais, ou a janela foi fechada).
if defined BCFV_SEM_PAUSA exit /b 1
echo Vamos tentar de novo.
echo.
goto senha
:ok
icacls "C:\BCFViewer\dados\*" /reset /T /C >nul 2>&1
echo.
echo PRONTO. A senha nova ja vale para a proxima conexao.
call :pausa
exit /b 0

:pausa
rem Nos testes automaticos (BCFV_SEM_PAUSA=1) nao para para esperar uma tecla.
if not defined BCFV_SEM_PAUSA pause
exit /b 0
