@echo off
setlocal EnableExtensions
rem BCF Viewer - instalar o agente nesta maquina de fichas.
rem Copia o agente para C:\BCFViewer, define a senha do BCF Viewer, faz o agente abrir sozinho ao entrar no Windows
rem e libera o agente no firewall do Windows SO para a rede local. Nao mexe no UltraVNC nem no BC Fichas.
if not exist "%~dp0BCFViewerAgente.exe" goto faltou
if not exist "%~dp0tarefa.xml" goto faltou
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

:faltou
echo Nao achei o BCFViewerAgente.exe e o tarefa.xml ao lado deste arquivo.
echo Tire tudo do ZIP antes: botao direito no ZIP, Extrair tudo. Depois abra o arquivo da pasta extraida.
call :pausa
exit /b 1

:admin
set "DESTINO=C:\BCFViewer"
set "TAREFA=BCF Viewer Agente"
echo.
echo BCF Viewer - instalando o agente em %DESTINO%
echo.
rem Para o agente antigo, se houver (reinstalar ou atualizar), e espera o Windows soltar o executavel.
schtasks /End /TN "%TAREFA%" >nul 2>&1
taskkill /F /IM BCFViewerAgente.exe >nul 2>&1
ping -n 3 127.0.0.1 >nul
rem A pasta e sempre criada de novo: uma C:\BCFViewer que ja existisse podia ter outro dono ou permissoes a mais (ou
rem ser um atalho para outra pasta). Por isso a senha e pedida de novo em toda instalacao.
if exist "%DESTINO%" rmdir /S /Q "%DESTINO%"
if exist "%DESTINO%" goto erro
mkdir "%DESTINO%" || goto erro
mkdir "%DESTINO%\dados" || goto erro
mkdir "%DESTINO%\temp" || goto erro
rem A pasta do agente: so Administradores e SISTEMA mudam; os usuarios so leem e executam (o agente roda
rem como administrador a partir dela, entao ninguem mais pode trocar o executavel).
icacls "%DESTINO%" /inheritance:r /grant:r *S-1-5-32-544:(OI)(CI)F *S-1-5-18:(OI)(CI)F *S-1-5-32-545:(OI)(CI)RX >nul || goto erro
rem A pasta dados (senha.dat e registro): so Administradores e SISTEMA, nem leitura para os outros. Os arquivos
rem novos (a senha trocada, o registro) herdam isso.
icacls "%DESTINO%\dados" /inheritance:r /grant:r *S-1-5-32-544:(OI)(CI)F *S-1-5-18:(OI)(CI)F >nul || goto erro
icacls "%DESTINO%\dados\*" /reset /T /C >nul 2>&1
copy /Y "%~dp0BCFViewerAgente.exe" "%DESTINO%\BCFViewerAgente.exe" >nul || goto erro
icacls "%DESTINO%\BCFViewerAgente.exe" /reset >nul 2>&1

:senha
echo Escolha a SENHA DO BCF VIEWER (pelo menos 8 caracteres). E ela que o PC vai pedir para entrar nesta maquina.
echo Use a mesma senha em todas as maquinas. Uma janela preta vai abrir pedindo a senha duas vezes.
echo.
rem So o codigo 0 vale como senha gravada (fechar a janela da senha no X da um codigo negativo).
"%DESTINO%\BCFViewerAgente.exe" --definir-senha
if %errorlevel% equ 0 goto senha_ok
echo.
echo A senha nao foi gravada (senha curta, as duas nao eram iguais, ou a janela foi fechada).
if defined BCFV_SEM_PAUSA goto erro
echo Vamos tentar de novo.
echo.
goto senha
:senha_ok
icacls "%DESTINO%\dados\*" /reset /T /C >nul 2>&1

rem Abre o agente ao entrar no Windows (qualquer usuario, com o maximo de permissao que ele tiver).
schtasks /Create /XML "%~dp0tarefa.xml" /TN "%TAREFA%" /F >nul || goto erro
rem Firewall: so o agente, e so para quem esta na mesma rede local.
netsh advfirewall firewall delete rule name="%TAREFA%" >nul 2>&1
netsh advfirewall firewall add rule name="%TAREFA%" dir=in action=allow program="%DESTINO%\BCFViewerAgente.exe" enable=yes remoteip=localsubnet profile=any >nul || goto erro
schtasks /Run /TN "%TAREFA%" >nul || goto erro

echo.
echo PRONTO. O agente do BCF Viewer esta instalado e ligado nesta maquina.
echo Ele abre sozinho toda vez que o Windows entrar, tambem no modo caixa.
echo.
echo Endereco desta maquina na rede (para digitar no PC, se a procura nao achar):
ipconfig | findstr /C:"IPv4"
echo.
echo No PC: abra o BCF Viewer e clique em "Procurar maquinas".
call :pausa
exit /b 0

:erro
echo.
echo ERRO: a instalacao nao terminou. Confira se o Windows deixou rodar como administrador e tente de novo.
call :pausa
exit /b 1

:pausa
rem Nos testes automaticos (BCFV_SEM_PAUSA=1) nao para para esperar uma tecla.
if not defined BCFV_SEM_PAUSA pause
exit /b 0
