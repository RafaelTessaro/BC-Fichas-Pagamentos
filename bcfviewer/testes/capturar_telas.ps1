# Tira fotos das telas do BCF Viewer num Windows de verdade (o do GitHub Actions), para mostrar como o programa está.
# Sobe o agente nesta mesma máquina, mostra uma tela do BC Fichas como "a tela da máquina", abre o BCFViewer.exe e
# fotografa: a lista de máquinas, o pedido de senha, a janela da máquina conectada e a área de trabalho inteira.
# Uso: powershell -File capturar_telas.ps1 -Compilados <pasta com os .exe> -Imagem <png do BC Fichas> -Saida <pasta>
param([Parameter(Mandatory)] [string]$Compilados, [Parameter(Mandatory)] [string]$Imagem,
      [Parameter(Mandatory)] [string]$Saida)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class W {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int a, bool r);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, uint m,
        IntPtr w, string l);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
"@
New-Item -ItemType Directory -Force $Saida | Out-Null
$pasta = Join-Path $env:RUNNER_TEMP 'bcfv-telas'
New-Item -ItemType Directory -Force $pasta | Out-Null
$senha = 'senha-das-telas-1'

function Foto([IntPtr]$janela, [string]$nome) {
    $r = New-Object W+RECT
    if ($janela -eq [IntPtr]::Zero) {
        $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
        $r.L = $b.Left; $r.T = $b.Top; $r.R = $b.Right; $r.B = $b.Bottom
    } elseif (-not [W]::GetWindowRect($janela, [ref]$r)) { throw "não achei o retângulo de $nome" }
    $l = $r.R - $r.L; $a = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap $l, $a
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size $l, $a))
    $bmp.Save((Join-Path $Saida $nome), [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Host "foto: $nome ($l x $a)"
}
function Esperar([string]$classe, [string]$titulo, [int]$segundos) {
    $fim = (Get-Date).AddSeconds($segundos)
    while ((Get-Date) -lt $fim) {
        # Sem título: [NullString]::Value (o PowerShell trocaria $null por "" e o FindWindow procuraria título vazio).
        $t = if ([string]::IsNullOrEmpty($titulo)) { [NullString]::Value } else { $titulo }
        $h = [W]::FindWindow($classe, $t)
        if ($h -ne [IntPtr]::Zero) { return $h }
        Start-Sleep -Milliseconds 250
    }
    throw "a janela $classe '$titulo' não apareceu em $segundos s"
}
Add-Type -AssemblyName System.Windows.Forms

$processos = @()
try {
    # 1) O agente, com a senha das fotos.
    Copy-Item (Join-Path $Compilados 'BCFViewerAgente.exe') $pasta
    $agente = Join-Path $pasta 'BCFViewerAgente.exe'
    $arq = Join-Path $pasta 'senha.txt'
    [System.IO.File]::WriteAllText($arq, "$senha`r`n$senha`r`n")
    $p = Start-Process $agente -ArgumentList '--definir-senha' -RedirectStandardInput $arq -Wait -PassThru -NoNewWindow
    if ($p.ExitCode -ne 0) { throw "--definir-senha saiu com $($p.ExitCode)" }
    $processos += Start-Process $agente -ArgumentList '--teste' -PassThru -WindowStyle Hidden

    # 2) "A tela da máquina": uma tela do BC Fichas ocupando a tela inteira, por trás de tudo.
    $mostrar = "Add-Type -AssemblyName System.Windows.Forms,System.Drawing; " +
        "`$f = New-Object Windows.Forms.Form; `$f.Text = 'BC Fichas'; `$f.FormBorderStyle = 'None'; " +
        "`$f.WindowState = 'Maximized'; `$f.BackColor = 'Black'; `$f.BackgroundImageLayout = 'Zoom'; " +
        "`$f.BackgroundImage = [Drawing.Image]::FromFile('$Imagem'); [Windows.Forms.Application]::Run(`$f)"
    $processos += Start-Process powershell -ArgumentList '-NoProfile', '-Command', $mostrar -PassThru
    Start-Sleep -Seconds 3

    # 3) O programa do PC: a lista das máquinas achadas na rede.
    $processos += Start-Process (Join-Path $Compilados 'BCFViewer.exe') -PassThru
    $principal = Esperar 'BCFViewerPrincipal' $null 20
    [void][W]::MoveWindow($principal, 20, 20, 620, 400, $true)
    [void][W]::SetForegroundWindow($principal)
    Start-Sleep -Seconds 5          # a procura espera as respostas por 1,5 s
    Foto $principal '1-lista-de-maquinas.png'

    # 4) Conectar pelo endereço: o pedido de senha.
    [void][W]::SendMessage([W]::GetDlgItem($principal, 105), 0x000C, [IntPtr]::Zero, '127.0.0.1')   # WM_SETTEXT
    # Clique em Conectar: WM_COMMAND para a janela (postado, para não esperar o diálogo da senha fechar).
    [void][W]::PostMessage($principal, 0x0111, [IntPtr]106, [W]::GetDlgItem($principal, 106))
    $dialogo = Esperar '#32770' 'Senha do BCF Viewer' 20
    Start-Sleep -Milliseconds 1500  # o diálogo termina de abrir (e limpa o campo) antes de recebermos a senha
    [void][W]::SendMessage([W]::GetDlgItem($dialogo, 104), 0x000C, [IntPtr]::Zero, $senha)
    Start-Sleep -Milliseconds 700
    Foto $dialogo '2-senha.png'
    [void][W]::PostMessage($dialogo, 0x0111, [IntPtr]1, [W]::GetDlgItem($dialogo, 1))   # Entrar (IDOK)

    # 5) A janela da máquina conectada (a tela desta máquina, com o BC Fichas).
    $sessao = Esperar 'BCFViewerSessao' $null 30
    [void][W]::MoveWindow($sessao, 300, 150, 700, 560, $true)
    [void][W]::SetForegroundWindow($sessao)
    Start-Sleep -Seconds 4
    Foto $sessao '3-maquina-conectada.png'
    Foto ([IntPtr]::Zero) '4-area-de-trabalho-inteira.png'
} finally {
    foreach ($p in $processos) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    Get-Process BCFViewer, BCFViewerAgente -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
