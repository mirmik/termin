using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using Termin.Native;
using Termin.Wpf;

namespace PlotDemoApp;

public sealed partial class ScientificPlotsWindow : Window
{
    private readonly RetainedScene2DHost _host = new() { ContinuousRendering = false };
    private readonly RetainedChart3DHost _host3D = new() { Visibility = Visibility.Collapsed };
    private readonly ComboBox _kind = new() { Width = 205, Padding = new Thickness(8, 6, 8, 6) };
    private readonly ComboBox _variant = new() { Width = 244, Padding = new Thickness(8, 6, 8, 6) };
    private readonly TextBlock _caption = new() { FontSize = 15, Margin = new Thickness(18, 0, 0, 12) };
    private readonly TextBlock _readout = new() { Margin = new Thickness(18, 10, 10, 12) };
    private readonly Chart2D _chart = null!;
    private readonly RetainedChart3D _chart3D = null!;
    private readonly ScientificPlots _plots;
    private Chart2DWpfInteraction? _interaction;
    private bool _closed;

    public ScientificPlotsWindow()
    {
        Title = "Scientific plots · tcplot";
        Width = 1060;
        Height = 700;
        MinWidth = 720;
        MinHeight = 440;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Background = new SolidColorBrush(Color.FromRgb(24, 28, 36));
        Foreground = Brushes.White;
        Content = BuildControls();

        var gpu = Tgfx2Host.Acquire(App.FindSystemFont(), BackendType.D3D11);
        try
        {
            _chart = new Chart2D(gpu, 900, 520, new PlotRange2D(-1, 1, -1, 1));
            _chart3D = new RetainedChart3D(gpu);
            _plots = new ScientificPlots(_chart, _chart3D);
            _host.FramebufferChanged += (_, e) => _chart.Resize(e.Width, e.Height, e.PixelScale);
            _host.RenderFailed += OnRenderFailed;
            _host3D.RenderFailed += OnRenderFailed;
            _host.Attach(gpu, _chart.Scene);
            _host3D.Attach(_chart3D);
            _interaction = new Chart2DWpfInteraction(_host, _chart);
            _host.RenderHost.FramebufferMouseMove += OnMouseMove;
            _kind.ItemsSource = ScientificPlots.Gallery.Select(example => example.Name);
            _kind.SelectionChanged += (_, _) =>
            {
                if (_kind.SelectedIndex < 0)
                    return;
                _variant.ItemsSource = ScientificPlots.Gallery[_kind.SelectedIndex].Variants;
                _variant.SelectedIndex = 0;
            };
            _variant.SelectionChanged += (_, _) => ShowSelection();
            _kind.SelectedIndex = 0;
            Closed += (_, _) => DisposeNative();
        }
        catch (Exception error)
        {
            Console.Error.WriteLine($"SCIENTIFIC_DEMO_INIT_FAILED {error}");
            DisposeNative();
            throw;
        }
    }

    private FrameworkElement BuildControls()
    {
        var root = new DockPanel();
        var toolbar = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Margin = new Thickness(18, 16, 18, 12),
        };
        toolbar.Children.Add(_kind);
        _variant.Margin = new Thickness(10, 0, 10, 0);
        toolbar.Children.Add(_variant);
        var fit = new Button { Content = "Reset view", Padding = new Thickness(14, 5, 14, 5) };
        fit.Click += (_, _) =>
        {
            _plots.ResetView();
            RequestRender();
        };
        toolbar.Children.Add(fit);
        DockPanel.SetDock(toolbar, Dock.Top);
        DockPanel.SetDock(_caption, Dock.Top);
        DockPanel.SetDock(_readout, Dock.Bottom);
        root.Children.Add(toolbar);
        root.Children.Add(_caption);
        root.Children.Add(_readout);
        var panel = new Grid();
        panel.Children.Add(_host);
        panel.Children.Add(_host3D);
        root.Children.Add(panel);
        return root;
    }

    private void ShowSelection()
    {
        if (_kind.SelectedIndex < 0 || _variant.SelectedIndex < 0)
            return;
        _plots.Show(ScientificPlots.Gallery[_kind.SelectedIndex].Kind, _variant.SelectedIndex);
        _host.Visibility = _plots.Is3D ? Visibility.Collapsed : Visibility.Visible;
        _host3D.Visibility = _plots.Is3D ? Visibility.Visible : Visibility.Collapsed;
        _caption.Text = _plots.Caption;
        _readout.Text = Hint;
        RequestRender();
    }

    private void RequestRender()
    {
        if (_plots.Is3D)
            _host3D.RequestRender();
        else
            _host.RequestRender();
    }

    private string Hint => _plots.Is3D ? "Drag to rotate · Wheel to zoom"
        : _plots.Current == ScientificPlots.Kind.Polar ? "Hover over the curve for angle and radius"
        : "Hover to inspect · Middle-drag to pan · Wheel to zoom";

    private void OnMouseMove(object? sender, Tgfx2D3D11MouseMoveEventArgs e)
    {
        var series = _plots.Series;
        if (series == null || !series.TryNearest(e.X, e.Y, 12, out var hit))
        {
            _readout.Text = Hint;
            return;
        }
        _readout.Text = series.Kind switch
        {
            ChartSeriesKind2D.Polar => $"Angle {hit.X:G5} {(_variant.SelectedIndex == 0 ? "°" : "rad")} · Radius {hit.Y:G5}",
            ChartSeriesKind2D.Histogram => $"Bin {hit.Index + 1} · {hit.XMin:G4} … {hit.XMax:G4} · Count {hit.Count} · Height {hit.Y:G5}",
            ChartSeriesKind2D.CrossSections => $"Slice {hit.Coordinate:G4} · Position {hit.X:G4} · Z {hit.Y:G4}",
            ChartSeriesKind2D.Contour => $"Level {hit.Coordinate:G4} · X {hit.X:G4} · Y {hit.Y:G4}",
            ChartSeriesKind2D.ErrorBar => $"X {hit.X:G4} · Y {hit.Y:G4} · Interval {hit.YMin:G4} … {hit.YMax:G4}",
            _ => $"Sample {hit.Index + 1} · X {hit.X:G4} · Y {hit.Y:G4}",
        };
    }

    private void OnRenderFailed(object? sender, RetainedSceneRenderFailedEventArgs e)
    {
        Console.Error.WriteLine($"SCIENTIFIC_RENDER_FAILED {e.Error}");
        _readout.Text = e.Error.Message;
        _readout.Foreground = Brushes.OrangeRed;
        if (_smokeTimer != null)
            FinishSmoke(e.Error);
    }

    private void DisposeNative()
    {
        if (_closed)
            return;
        _closed = true;
        _smokeTimer?.Stop();
        _interaction?.Dispose();
        _host.Dispose();
        _host3D.Dispose();
        _chart?.Dispose();
        _chart3D?.Dispose();
        Tgfx2Host.Release();
    }
}
