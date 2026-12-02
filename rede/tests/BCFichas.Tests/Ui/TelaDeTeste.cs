using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless;
using Avalonia.Platform;
using Avalonia.Threading;
using Avalonia.VisualTree;
using BCFichas.App.ViewModels;
using BCFichas.App.Views;
using BCFichas.Core;
using BCFichas.Tests.Core;
using SkiaSharp;
using Xunit;

namespace BCFichas.Tests.Ui;

/// <summary>Abre a janela do programa sem tela física, com um banco temporário.</summary>
public sealed class TelaDeTeste : IDisposable
{
    public static readonly string PastaFotos = Path.GetFullPath(Path.Combine(
        AppContext.BaseDirectory, "..", "..", "..", "saida", "telas"));

    private readonly SistemaTemporario _temporario;

    /// <summary>
    /// Nos testes a senha técnica da aba Máquina é esta (a de verdade não fica no código, só o resumo dela).
    /// </summary>
    public const string SenhaTecnica = "abc123";

    private static readonly global::BCFichas.Core.SenhaTecnica SenhaTecnicaDeTeste = new(
        Convert.FromHexString("7b8a16ca60db69463a996ada81e479ad"),
        Convert.FromHexString("b7e59b8ab14c2a3acfd3dde7af2e47c5622883b489c55ee13458684aa57b4cbd"), 1000);

    /// <summary>Código da máquina nos testes (a liberação fica na pasta temporária, não no Windows de quem testa).</summary>
    public const string CodigoDaMaquina = "MAQUINA-DE-TESTE";

    /// <param name="catalogoPadrao">Usa os produtos de exemplo do programa em vez do catálogo dos testes.</param>
    /// <param name="liberada">O tablet já está liberado (falso: abre na tela de liberação).</param>
    public TelaDeTeste(int largura = 1280, int altura = 800, Action<Configuracao>? configurar = null,
        bool catalogoPadrao = false, bool liberada = true)
    {
        _temporario = new SistemaTemporario(exemplos: !catalogoPadrao);
        if (catalogoPadrao) Sistema.Catalogo.CriarExemplos();
        var config = Sistema.Config.Atual.Clonar();
        config.NomeEvento = "FESTA DE SÃO JOÃO";
        config.TelaCheia = false;
        configurar?.Invoke(config);
        Sistema.Config.Salvar(config);

        Liberacao = new Liberacao([ArquivoDaLiberacao], () => CodigoDaMaquina);
        if (liberada) Liberacao.Liberar();
        Principal = new PrincipalViewModel(Sistema) { SenhaTecnica = SenhaTecnicaDeTeste, Liberacao = Liberacao };
        Janela = new JanelaPrincipal { DataContext = Principal, Width = largura, Height = altura };
        Janela.Show();
        Principal.Iniciar();
        Atualizar();
    }

    public Sistema Sistema => _temporario.Sistema;
    public Liberacao Liberacao { get; }
    public string ArquivoDaLiberacao => Path.Combine(_temporario.Pasta, "liberacao", "liberacao.dat");
    public PrincipalViewModel Principal { get; }
    public JanelaPrincipal Janela { get; }
    public string PastaImpressoes => _temporario.PastaImpressoes;

    public void AbrirCaixa(long troco = 5000)
    {
        var abertura = Assert.IsType<AberturaViewModel>(Principal.Pagina);
        abertura.Troco.Centavos = troco;
        abertura.AbrirCaixaCommand.Execute(null);
        // A abertura imprime um comprovante: espera ele sair e limpa a pasta para o teste contar só as fichas.
        if (Sistema.Config.Atual.Impressora == TipoImpressora.Arquivo)
        {
            EsperarImpressoes(1);
            foreach (var arquivo in Directory.GetFiles(PastaImpressoes, "*.png")) File.Delete(arquivo);
        }
        Principal.Aviso = null; // some com o aviso "caixa aberto" para as fotos ficarem limpas
        Atualizar();
    }

    /// <summary>
    /// Espera a impressão (que roda fora da tela) gravar os arquivos na pasta. O PNG aparece na pasta assim que
    /// começa a ser gravado: só conta quando a impressão já o fechou (no Windows, apagar um arquivo ainda aberto dá
    /// "arquivo em uso").
    /// </summary>
    public string[] EsperarImpressoes(int quantidade, int milissegundos = 5000)
    {
        var limite = DateTime.UtcNow.AddMilliseconds(milissegundos);
        while (true)
        {
            Dispatcher.UIThread.RunJobs();
            var arquivos = Directory.Exists(PastaImpressoes) ? Directory.GetFiles(PastaImpressoes, "*.png") : [];
            if (arquivos.Length >= quantidade && arquivos.All(Fechado)) return arquivos;
            if (DateTime.UtcNow > limite)
                throw new TimeoutException($"Esperava {quantidade} impressão(ões), saíram {arquivos.Length}.");
            Thread.Sleep(15);
        }
    }

    /// <summary>A impressão já terminou de gravar o arquivo (ninguém mais o tem aberto).</summary>
    private static bool Fechado(string arquivo)
    {
        try
        {
            using var _ = new FileStream(arquivo, FileMode.Open, FileAccess.Read, FileShare.None);
            return true;
        }
        catch (IOException)
        {
            return false;
        }
    }

    public VendaViewModel Venda => Assert.IsType<VendaViewModel>(Principal.Pagina);

    public void Tocar(string produto)
    {
        var botao = Venda.Botoes.First(b => b.Nome == produto);
        Venda.AdicionarCommand.Execute(botao);
        Atualizar();
    }

    public static void Atualizar()
    {
        for (var i = 0; i < 3; i++)
        {
            Dispatcher.UIThread.RunJobs();
            AvaloniaHeadlessPlatform.ForceRenderTimerTick();
        }
    }

    /// <summary>Espera uma condição sem travar a fila de tarefas da tela.</summary>
    public static async Task Esperar(Func<bool> condicao, int milissegundos = 5000)
    {
        var limite = DateTime.UtcNow.AddMilliseconds(milissegundos);
        while (!condicao())
        {
            if (DateTime.UtcNow > limite) throw new TimeoutException("A condição não aconteceu a tempo.");
            Dispatcher.UIThread.RunJobs();
            await Task.Delay(15);
        }
        Atualizar();
    }

    public string Foto(string nome)
    {
        Atualizar();
        Directory.CreateDirectory(PastaFotos);
        var caminho = Path.Combine(PastaFotos, nome + ".png");
        // Copia os pontos do quadro para uma imagem nossa antes de gravar o PNG: gravar direto o quadro da tela às
        // vezes derrubava o processo dos testes (erro de memória dentro do SkiaSharp), sem nada a ver com o programa.
        using var quadro = Janela.CaptureRenderedFrame() ?? throw new InvalidOperationException("Sem quadro renderizado.");
        var tamanho = quadro.PixelSize;
        var tipo = quadro.Format == PixelFormat.Rgba8888 ? SKColorType.Rgba8888 : SKColorType.Bgra8888;
        using var copia = new SKBitmap(new SKImageInfo(tamanho.Width, tamanho.Height, tipo, SKAlphaType.Premul));
        quadro.CopyPixels(new PixelRect(tamanho), copia.GetPixels(), copia.ByteCount, copia.RowBytes);
        using var imagem = SKImage.FromBitmap(copia);
        using var png = imagem.Encode(SKEncodedImageFormat.Png, 100);
        using (var arquivo = File.Create(caminho)) png.SaveTo(arquivo);
        return caminho;
    }

    public T Achar<T>(Func<T, bool>? filtro = null) where T : Control =>
        Janela.GetVisualDescendants().OfType<T>().First(c => c.IsEffectivelyVisible && (filtro?.Invoke(c) ?? true));

    public void Dispose()
    {
        Principal.Dispose();
        Janela.Close();
        Dispatcher.UIThread.RunJobs();
        _temporario.Dispose();
    }
}
