using System.Diagnostics;
using Avalonia;
using Avalonia.Headless;
using Avalonia.Headless.XUnit;
using Avalonia.Controls;
using Avalonia.Platform;
using Avalonia.VisualTree;
using BCFichas.App.ViewModels;
using BCFichas.Core;
using BCFichas.Core.Impressao;
using BCFichas.Core.Vendas;
using BCFichas.Painel;
using BCFichas.Tests.Core;
using BCFichas.Tests.Ui;
using Microsoft.Data.Sqlite;
using SkiaSharp;
using Xunit;

namespace BCFichas.Tests.Video;

/// <summary>
/// Telas, fichas, comprovantes e painel do celular para o vídeo de apresentação (evento de exemplo "Arraiá da Praça":
/// abre com R$ 50, vende um pastel de R$ 10 e um refrigerante de R$ 5, recebe R$ 20, faz uma sangria de R$ 10 e fecha
/// com R$ 55 na gaveta). Só roda quando pedido, pelo video/gerar-telas.sh:
///   BCFICHAS_VIDEO   pasta onde gravar as imagens
///   BCFICHAS_RELOGIO arquivo do libfaketime (as fichas saem com a data e a hora da festa)
///   BCFICHAS_NAVEGADOR headless shell do Chromium (fotos do painel no celular)
/// </summary>
public class VideoDaApresentacaoTests
{
    private const string Pin = "246810";
    private const string Evento = "ARRAIÁ DA PRAÇA";
    private const string Dia = "2026-06-20";

    private static string Saida => Environment.GetEnvironmentVariable("BCFICHAS_VIDEO") ?? "";

    private static readonly (int Aba, string Nome, string Detalhe, long Preco, string Cor, string Foto)[] Cardapio =
    [
        (0, "Pastel", "Carne ou queijo", 1000, "#E8590C", "🥟"),
        (0, "Espetinho", "", 1200, "#C92A2A", "🍢"),
        (0, "Cachorro-quente", "", 1000, "#D9480F", "🌭"),
        (0, "Milho verde", "", 800, "#E67700", "🌽"),
        (0, "Pipoca", "", 600, "#F08C00", "🍿"),
        (0, "Caldo", "Feijão ou mandioca", 1200, "#A61E4D", "🍲"),
        (1, "Refrigerante", "Lata", 500, "#1971C2", "🥤"),
        (1, "Água", "Com ou sem gás", 400, "#1098AD", "💧"),
        (1, "Suco", "", 600, "#2B8A3E", "🧃"),
        (1, "Quentão", "", 800, "#862E9C", "🍵"),
        (1, "Cerveja", "Lata", 800, "#E8B200", "🍺"),
        (2, "Paçoca", "", 200, "#A0522D", "🥜"),
        (2, "Bolo", "Fatia", 500, "#9C36B5", "🍰"),
        (2, "Algodão doce", "", 600, "#D6336C", "🍭"),
        (2, "Maçã do amor", "", 700, "#C92A2A", "🍎"),
    ];

    /// <summary>Muda a hora do programa (libfaketime relê o arquivo a cada consulta). Sem o arquivo, vale a hora real.</summary>
    private static void Relogio(string hora)
    {
        var arquivo = Environment.GetEnvironmentVariable("BCFICHAS_RELOGIO");
        if (string.IsNullOrEmpty(arquivo)) return;
        // Troca o arquivo de uma vez (renomeando): o libfaketime nunca lê o arquivo pela metade (vazio = hora real)
        var temporario = arquivo + ".novo";
        File.WriteAllText(temporario, $"{Dia} {hora}\n");
        File.Move(temporario, arquivo, overwrite: true);
    }

    /// <summary>Muda a hora e já mostra na barra lateral (o programa atualiza o relógio só a cada 5 segundos).</summary>
    private static void Hora(TelaDeTeste t, string hora)
    {
        Relogio(hora);
        typeof(PrincipalViewModel).GetMethod("AtualizarRelogio",
            System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.Invoke(t.Principal, null);
        TelaDeTeste.Atualizar();
    }

    /// <summary>O mesmo cardápio (com fotos) em todas as máquinas do evento.</summary>
    private static void MontarCardapio(Sistema s)
    {
        foreach (var p in s.Catalogo.Produtos()) s.Catalogo.ExcluirProduto(p.Id);
        var abas = s.Catalogo.Abas();
        for (var i = abas.Count - 1; i >= 1; i--) s.Catalogo.ExcluirAba(abas[i].Id);
        var comidas = s.Catalogo.Abas().FirstOrDefault() ?? new Aba();
        comidas.Nome = "Comidas";
        comidas = s.Catalogo.SalvarAba(comidas);
        Aba[] lista = [comidas, s.Catalogo.SalvarAba(new Aba { Nome = "Bebidas" }), s.Catalogo.SalvarAba(new Aba { Nome = "Doces" })];

        var posicoes = new int[3];
        using var fonte = SKTypeface.FromFamilyName("Noto Color Emoji");
        foreach (var (aba, nome, detalhe, preco, cor, foto) in Cardapio)
        {
            var produto = s.Catalogo.SalvarProduto(new Produto
            {
                Nome = nome, Detalhe = detalhe, AbaId = lista[aba].Id, Posicao = ++posicoes[aba], PrecoCentavos = preco,
                Cor = cor,
            }, 12);
            var origem = Path.Combine(s.PastaDados, produto.Id + "-origem.png");
            using (var bmp = new SKBitmap(256, 256))
            using (var c = new SKCanvas(bmp))
            using (var tinta = new SKPaint { Typeface = fonte, TextSize = 190, IsAntialias = true })
            {
                c.Clear(SKColors.Transparent);
                c.DrawText(foto, 18, 205, tinta);
                ImagemUtil.SalvarPng(bmp, origem);
            }
            var arquivo = ImagemUtil.Importar(origem, Path.Combine(s.PastaImagens, "produtos"), "", 256);
            produto.Imagem = Path.Combine("imagens", "produtos", arquivo);
            s.Catalogo.SalvarProduto(produto, 12);
        }
    }

    private static string Logo(Sistema s)
    {
        var origem = Path.Combine(Saida, "..", "arte", "logo-arraia.png");
        if (!File.Exists(origem)) origem = Path.Combine(AppContext.BaseDirectory, "logo-arraia.png");
        return Path.Combine("imagens", ImagemUtil.Importar(origem, s.PastaImagens, "logo-", 600));
    }

    private static void Configurar(Configuracao c, int caixa, string outras)
    {
        c.NomeEvento = Evento;
        c.Rodape = "BOA FESTA E VOLTE SEMPRE!";
        c.Modelo = Enum.TryParse<ModeloFicha>(Environment.GetEnvironmentVariable("BCFICHAS_VIDEO_MODELO"), out var m)
            ? m
            : ModeloFicha.Completa;
        c.NumeroCaixa = caixa;
        c.PainelAtivo = true;
        c.PainelPin = Pin;
        c.PainelMaquinas = outras;
    }

    /// <summary>As outras máquinas do evento, com vendas desde as 18h.</summary>
    private static SistemaTemporario OutraMaquina(int caixa)
    {
        var t = new SistemaTemporario(exemplos: false);
        MontarCardapio(t.Sistema);
        var c = t.Sistema.Config.Atual.Clonar();
        Configurar(c, caixa, "");
        c.Logo = Logo(t.Sistema);
        t.Sistema.Config.Salvar(c);
        var sessao = t.Sistema.Caixa.Abrir(caixa, null, 10000);
        t.Sistema.Banco.Executar($"UPDATE sessoes SET aberta_em = '{Dia} 17:4{caixa}:00'");
        _ = sessao;
        return t;
    }

    /// <summary>Vendas de mentira numa máquina, espalhadas entre <paramref name="de"/> e <paramref name="ate"/>.</summary>
    private static void Vender(Sistema s, int caixa, int quantas, int semente, string de, string ate)
    {
        var sessao = s.Caixa.SessaoAberta(caixa)!;
        var produtos = s.Catalogo.Produtos();
        int Peso(string nome) => nome switch
        {
            "PASTEL" => 9, "REFRIGERANTE" => 9, "ESPETINHO" => 6, "CERVEJA" => 6, "QUENTÃO" => 5, "ÁGUA" => 5,
            "CACHORRO-QUENTE" => 5, "MILHO VERDE" => 4, "CALDO" => 4, "PIPOCA" => 4, _ => 2,
        };
        var sorteio = produtos.SelectMany(p => Enumerable.Repeat(p, Peso(p.Nome))).ToList();
        var formas = new[]
        {
            FormaPagamento.Pix, FormaPagamento.Dinheiro, FormaPagamento.Pix, FormaPagamento.Debito, FormaPagamento.Dinheiro,
            FormaPagamento.Pix, FormaPagamento.Credito, FormaPagamento.Dinheiro, FormaPagamento.Pix, FormaPagamento.Debito,
        };
        var r = new Random(semente);
        var antes = s.Banco.Escalar<long>("SELECT COALESCE(MAX(id), 0) FROM pedidos");
        for (var i = 0; i < quantas; i++)
        {
            var carrinho = new Carrinho();
            var itens = r.Next(1, 4);
            for (var k = 0; k < itens; k++) carrinho.Adicionar(sorteio[r.Next(sorteio.Count)], r.Next(1, 3));
            var forma = formas[r.Next(formas.Length)];
            var pedido = s.Vendas.CriarPedido(sessao, carrinho.Linhas, forma,
                forma == FormaPagamento.Dinheiro ? (carrinho.TotalCentavos + 999) / 1000 * 1000 : 0);
            if (forma != FormaPagamento.Dinheiro) s.Vendas.ConfirmarPagamento(pedido.Id, null);
        }
        var inicio = TimeSpan.Parse(de);
        var fim = TimeSpan.Parse(ate);
        var ids = s.Banco.Consultar($"SELECT id FROM pedidos WHERE id > {antes} ORDER BY id", l => l.GetInt64(0));
        for (var i = 0; i < ids.Count; i++)
        {
            var quando = inicio + (fim - inicio) * ((i + 0.5) / ids.Count) + TimeSpan.FromSeconds(r.Next(-50, 50));
            s.Banco.Executar($"UPDATE pedidos SET criado_em = '{Dia} {quando:hh\\:mm\\:ss}' WHERE id = {ids[i]}");
        }
    }

    /// <summary>Espera uma condição medindo com o cronômetro (a hora do programa fica parada no libfaketime).</summary>
    private static async Task Aguardar(Func<bool> condicao, int milissegundos = 15000)
    {
        var cronometro = Stopwatch.StartNew();
        while (!condicao())
        {
            if (cronometro.ElapsedMilliseconds > milissegundos)
                throw new TimeoutException($"A condição não aconteceu a tempo (hora do programa: {DateTime.Now:HH:mm:ss}).");
            Avalonia.Threading.Dispatcher.UIThread.RunJobs();
            await Task.Delay(15);
        }
        TelaDeTeste.Atualizar();
    }

    /// <summary>Onde fica cada botão em cada tela (para o vídeo mostrar o toque no lugar certo).</summary>
    private static readonly Dictionary<string, Dictionary<string, double[]>> Geometria = new();

    private static void Marcar(TelaDeTeste t, string tela, string nome, Func<Control, bool> filtro)
    {
        TelaDeTeste.Atualizar();
        var c = t.Janela.GetVisualDescendants().OfType<Control>().FirstOrDefault(x => x.IsEffectivelyVisible && filtro(x));
        var p = c?.TranslatePoint(new Point(0, 0), t.Janela);
        Assert.True(p is not null, $"Não achei '{nome}' na tela {tela}");
        if (!Geometria.TryGetValue(tela, out var d)) Geometria[tela] = d = new();
        d[nome] = [Math.Round(p!.Value.X, 1), Math.Round(p.Value.Y, 1), Math.Round(c!.Bounds.Width, 1), Math.Round(c.Bounds.Height, 1)];
    }

    private static Func<Control, bool> Botao(string texto) => c => c is Button b &&
        (Equals(b.Content, texto) || b.GetVisualDescendants().OfType<TextBlock>().Any(x => x.Text == texto && x.IsEffectivelyVisible));

    private static Func<Control, bool> Texto(string texto, double tamanhoMinimo = 0) =>
        c => c is TextBlock tb && tb.Text == texto && tb.FontSize >= tamanhoMinimo;

    private static void GravarGeometria() =>
        File.WriteAllText(Path.Combine(Saida, "geometria.json"),
            System.Text.Json.JsonSerializer.Serialize(Geometria, new System.Text.Json.JsonSerializerOptions { WriteIndented = true }));

    private static void Tela(TelaDeTeste t, string nome)
    {
        TelaDeTeste.Atualizar();
        Directory.CreateDirectory(Path.Combine(Saida, "telas"));
        using var quadro = t.Janela.CaptureRenderedFrame() ?? throw new InvalidOperationException("Sem quadro.");
        var tamanho = quadro.PixelSize;
        var tipo = quadro.Format == PixelFormat.Rgba8888 ? SKColorType.Rgba8888 : SKColorType.Bgra8888;
        using var copia = new SKBitmap(new SKImageInfo(tamanho.Width, tamanho.Height, tipo, SKAlphaType.Premul));
        quadro.CopyPixels(new PixelRect(tamanho), copia.GetPixels(), copia.ByteCount, copia.RowBytes);
        using var imagem = SKImage.FromBitmap(copia);
        using var png = imagem.Encode(SKEncodedImageFormat.Png, 100);
        using var arquivo = File.Create(Path.Combine(Saida, "telas", nome + ".png"));
        png.SaveTo(arquivo);
    }

    /// <summary>Copia o que a impressora (em arquivo) soltou desde a última vez, na ordem em que saiu.</summary>
    private static void Impressoes(TelaDeTeste t, int quantas, params string[] nomes)
    {
        var arquivos = t.EsperarImpressoes(quantas).OrderBy(File.GetLastWriteTimeUtc).ThenBy(f => f).ToArray();
        Directory.CreateDirectory(Path.Combine(Saida, "impressoes"));
        for (var i = 0; i < arquivos.Length; i++)
        {
            var nome = i < nomes.Length ? nomes[i] : $"{nomes[^1]}-{i}";
            File.Copy(arquivos[i], Path.Combine(Saida, "impressoes", nome + ".png"), overwrite: true);
            File.Delete(arquivos[i]);
        }
    }

    // tempoVirtual: quanto tempo o celular "fica aberto" antes da foto (o painel mostra "Atualizado há…" pelo relógio
    // do celular). Logo depois do Atualizar aparece "agora"; o painel de antes foi aberto às 19:40 e o organizador
    // só olha de novo depois da sangria (20:32), então diz "há 52 min".
    private static void Celular(int porta, string nome, string aba, int altura, TimeSpan tempoVirtual)
    {
        var navegador = Environment.GetEnvironmentVariable("BCFICHAS_NAVEGADOR");
        if (string.IsNullOrEmpty(navegador) || !File.Exists(navegador)) return;
        Directory.CreateDirectory(Path.Combine(Saida, "celular"));
        var destino = Path.Combine(Saida, "celular", nome + ".png");
        var info = new ProcessStartInfo(navegador,
        [
            "--no-sandbox", "--hide-scrollbars", "--force-device-scale-factor=2", $"--window-size=412,{altura}",
            $"--virtual-time-budget={(long)tempoVirtual.TotalMilliseconds}", $"--screenshot={destino}", $"http://127.0.0.1:{porta}/?pin={Pin}#{aba}",
        ]) { RedirectStandardError = true, RedirectStandardOutput = true };
        // O navegador roda na hora de verdade (o painel só usa diferenças de hora que vêm das máquinas)
        foreach (var v in new[] { "LD_PRELOAD", "FAKETIME", "FAKETIME_TIMESTAMP_FILE", "FAKETIME_NO_CACHE" })
            info.Environment.Remove(v);
        using var p = Process.Start(info)!;
        var erros = p.StandardError.ReadToEndAsync();
        _ = p.StandardOutput.ReadToEndAsync();
        p.WaitForExit();
        var relogio = Stopwatch.StartNew();
        while (!File.Exists(destino) && relogio.ElapsedMilliseconds < 10000) Thread.Sleep(50);
        Assert.True(File.Exists(destino), erros.Result);
    }

    private static void ModelosDeFicha(Sistema s)
    {
        var pasta = Path.Combine(Saida, "modelos");
        Directory.CreateDirectory(pasta);
        var config = s.Config.Atual.Clonar();
        var caminho = Path.Combine(s.PastaDados, config.Logo!);
        using var logo = new LogoFicha(ImagemUtil.Carregar(caminho)!);
        foreach (var modelo in Enum.GetValues<ModeloFicha>())
        {
            config.Modelo = modelo;
            var ficha = new Ficha
            {
                NomeEvento = Evento, Produto = "PASTEL", PrecoCentavos = 1000, NumeroPedido = 1, Caixa = 1,
                Data = new DateTime(2026, 6, 20, 19, 43, 31), Sequencia = 1, TotalFichas = 2, Forma = FormaPagamento.Dinheiro,
            };
            using var desenho = RenderizadorFicha.Renderizar(ficha, config, logo);
            using var mono = ImagemUtil.Monocromatico(desenho);
            ImagemUtil.SalvarPng(mono, Path.Combine(pasta, $"ficha-{(int)modelo:00}-{modelo.ToString().ToLowerInvariant()}.png"));
        }
    }

    [AvaloniaFact]
    public async Task Telas_impressoes_e_painel_do_video()
    {
        if (string.IsNullOrEmpty(Saida)) return;
        Directory.CreateDirectory(Saida);

        var outras = new List<SistemaTemporario>();
        var servidores = new List<Servidor>();
        try
        {
            // As outras duas máquinas do evento (o painel mostra o total de todas)
            Relogio("17:40:00");
            for (var caixa = 2; caixa <= 3; caixa++)
            {
                var m = OutraMaquina(caixa);
                outras.Add(m);
                servidores.Add(await Servidor.Iniciar(m.Pasta, porta: 0, soLocal: true));
            }
            var enderecos = string.Join(" ", servidores.Select(s => $"127.0.0.1:{s.Porta}"));

            // O caixa 01, o da história
            Relogio("17:52:10");
            using var t = new TelaDeTeste(1280, 800, configurar: c => Configurar(c, 1, enderecos));
            MontarCardapio(t.Sistema);
            var config = t.Sistema.Config.Atual.Clonar();
            config.Logo = Logo(t.Sistema);
            t.Sistema.Config.Salvar(config);
            ModelosDeFicha(t.Sistema);
            var pastaDoCaixa = Path.GetDirectoryName(Path.GetDirectoryName(t.ArquivoDaLiberacao))!;
            var principal = await Servidor.Iniciar(pastaDoCaixa, porta: 0, soLocal: true);
            servidores.Add(principal);

            // 1. Abertura: digita o troco (R$ 50,00) e abre o caixa
            var abertura = Assert.IsType<AberturaViewModel>(t.Principal.Pagina);
            Tela(t, "01-abertura");
            Marcar(t, "abertura", "5", Botao("5"));
            Marcar(t, "abertura", "0", Botao("0"));
            Marcar(t, "abertura", "abrir", Botao("Abrir caixa"));
            Marcar(t, "abertura", "evento", Texto("ARRAIÁ DA PRAÇA"));
            var digitos = new[] { "5", "0", "0", "0" };
            for (var i = 0; i < digitos.Length; i++)
            {
                abertura.Troco.TeclaCommand.Execute(digitos[i]);
                Tela(t, $"02-abertura-digito-{i + 1}");
            }
            Assert.Equal(5000, abertura.Troco.Centavos);
            abertura.AbrirCaixaCommand.Execute(null);
            TelaDeTeste.Atualizar();
            Tela(t, "03-venda-caixa-aberto");
            Impressoes(t, 1, "01-comprovante-abertura");
            t.Principal.Aviso = null;

            // 2. O painel antes da venda (as outras máquinas já venderam desde as 18h)
            Relogio("19:40:00");
            Vender(outras[0].Sistema, 2, 46, 2, "18:02", "19:38");
            Vender(outras[1].Sistema, 3, 58, 3, "18:05", "19:39");
            await Task.Delay(300);
            var aberto = TimeSpan.FromMinutes(52);
            Celular(principal.Porta, "01-painel-antes", "painel", 915, aberto);
            Celular(principal.Porta, "02-maquinas-antes", "maquinas", 915, aberto);

            // 3. A venda: um pastel e um refrigerante, pagos com uma nota de R$ 20
            Hora(t, "19:43:27");
            Tela(t, "04-venda-vazia");
            Marcar(t, "venda", "pastel", Botao("PASTEL"));
            Marcar(t, "venda", "bebidas", Botao("BEBIDAS"));
            Marcar(t, "venda", "pagamento", Botao("PAGAMENTO"));
            Marcar(t, "venda", "sangria", Botao("Sangria"));
            Marcar(t, "venda", "fechar", Botao("Fechar caixa"));
            Marcar(t, "venda", "pedido", Texto("Pedido"));
            t.Tocar("PASTEL");
            Tela(t, "05-venda-pastel");
            t.Venda.SelecionarAbaCommand.Execute(t.Venda.Abas[1]);
            TelaDeTeste.Atualizar();
            Tela(t, "06-venda-aba-bebidas");
            Marcar(t, "venda", "refrigerante", Botao("REFRIGERANTE"));
            t.Tocar("REFRIGERANTE");
            Assert.Equal("R$ 15,00", t.Venda.Total);
            Tela(t, "07-venda-pastel-e-refrigerante");
            Marcar(t, "venda", "total", Texto("R$ 15,00", 30));
            Marcar(t, "venda", "linha-refrigerante", Texto("REFRIGERANTE", 0));

            t.Venda.PagarCommand.Execute(null);
            TelaDeTeste.Atualizar();
            var pagamento = Assert.IsType<PagamentoViewModel>(t.Principal.Dialogo);
            Tela(t, "08-pagamento-formas");
            Marcar(t, "pagamento", "dinheiro", Botao("Dinheiro"));
            pagamento.EscolherDinheiroCommand.Execute(null);
            TelaDeTeste.Atualizar();
            Tela(t, "09-pagamento-dinheiro");
            pagamento.Recebido.SomarCommand.Execute("2000");
            Assert.Equal("R$ 5,00", pagamento.Troco);
            Tela(t, "10-pagamento-recebido-20");
            Marcar(t, "pagamento", "nota-20", Botao("R$ 20"));
            Marcar(t, "pagamento", "confirmar", Botao("Confirmar e imprimir fichas"));
            Marcar(t, "pagamento", "troco", Texto("TROCO"));
            Marcar(t, "pagamento", "valor-troco", Texto("R$ 5,00", 24));
            Hora(t, "19:43:31");
            var confirmar = pagamento.ConfirmarDinheiroCommand.ExecuteAsync(null);
            TelaDeTeste.Atualizar();
            Tela(t, "11-pagamento-imprimindo");
            await confirmar;
            Tela(t, "12-pagamento-concluido");
            Impressoes(t, 2, "02-ficha-pastel", "03-ficha-refrigerante");
            await Aguardar(() => t.Principal.Dialogo is null);
            Tela(t, "13-venda-ultimo-troco");

            // 4. Sangria de R$ 10 (fica R$ 55 na gaveta), com comprovante
            Hora(t, "20:31:05");
            t.Principal.Aviso = null;
            await Task.Delay(5500); // o troco da última venda some sozinho
            TelaDeTeste.Atualizar();
            Tela(t, "14-venda-antes-da-sangria");
            t.Venda.AbrirSangriaCommand.Execute(null);
            TelaDeTeste.Atualizar();
            var sangria = Assert.IsType<SangriaViewModel>(t.Principal.Pagina);
            Assert.True(sangria.ImprimirComprovante);
            Tela(t, "15-sangria");
            Marcar(t, "sangria", "nota-10", Botao("R$ 10"));
            Marcar(t, "sangria", "no-caixa", Texto("R$ 65,00", 30));
            sangria.Valor.SomarCommand.Execute("1000");
            Assert.Equal("Depois da sangria: R$ 55,00", sangria.Depois);
            Tela(t, "16-sangria-10");
            Marcar(t, "sangria", "depois", Texto("Depois da sangria: R$ 55,00"));
            Marcar(t, "sangria", "registrar", Botao("Registrar sangria"));
            Marcar(t, "sangria", "imprimir", Texto("Imprimir comprovante"));
            await sangria.SalvarCommand.ExecuteAsync(null);
            t.Principal.Aviso = null; // (o aviso diz "registrado": fica fora do vídeo)
            TelaDeTeste.Atualizar();
            Tela(t, "17-sangria-feita");
            Marcar(t, "sangria", "movimento", Texto("Sangria"));
            Impressoes(t, 1, "04-comprovante-sangria");

            // 5. O painel depois: o organizador toca em Atualizar
            Relogio("20:32:40");
            Vender(outras[0].Sistema, 2, 23, 22, "19:41", "20:31");
            Vender(outras[1].Sistema, 3, 27, 33, "19:42", "20:32");
            await Task.Delay(300);
            var agora = TimeSpan.FromSeconds(2);
            Celular(principal.Porta, "03-painel-depois", "painel", 915, agora);
            Celular(principal.Porta, "04-painel-depois-inteiro", "painel", 2050, agora);
            Celular(principal.Porta, "05-maquinas-depois", "maquinas", 915, agora);
            Celular(principal.Porta, "06-produtos-depois", "produtos", 915, agora);

            // 6. Fechamento: confere a gaveta (R$ 55) e imprime o relatório
            Hora(t, "23:12:40");
            sangria.VoltarCommand.Execute(null);
            TelaDeTeste.Atualizar();
            t.Principal.Aviso = null;
            Tela(t, "17b-venda-fim-da-festa");
            t.Venda.FecharCaixaCommand.Execute(null);
            TelaDeTeste.Atualizar();
            var fechamento = Assert.IsType<FechamentoViewModel>(t.Principal.Pagina);
            Tela(t, "18-fechamento");
            Marcar(t, "fechamento", "5", Botao("5"));
            Marcar(t, "fechamento", "0", Botao("0"));
            Marcar(t, "fechamento", "fechar", Botao("Fechar caixa e imprimir"));
            var contado = new[] { "5", "5", "0", "0" };
            for (var i = 0; i < contado.Length; i++)
            {
                fechamento.Contado.TeclaCommand.Execute(contado[i]);
                if (i < contado.Length - 1) Tela(t, $"18-fechamento-digito-{i + 1}");
            }
            Assert.Equal("Confere com o esperado", fechamento.Diferenca);
            Tela(t, "19-fechamento-contado");
            Marcar(t, "fechamento", "confere", Texto("Confere com o esperado"));
            var fechar = fechamento.FecharCaixaCommand.ExecuteAsync(null);
            await Aguardar(() => t.Principal.Dialogo is MensagemViewModel);
            Tela(t, "20-fechamento-confirmar");
            Marcar(t, "fechamento", "confirmar", Botao("Fechar caixa"));
            ((MensagemViewModel)t.Principal.Dialogo!).SimCommand.Execute(null);
            await fechar;
            Impressoes(t, 1, "05-relatorio-fechamento");
            TelaDeTeste.Atualizar();
            Tela(t, "21-caixa-fechado");
            GravarGeometria();
        }
        finally
        {
            foreach (var s in servidores) await s.DisposeAsync();
            SqliteConnection.ClearAllPools();
            foreach (var m in outras) m.Dispose();
        }
    }
}
