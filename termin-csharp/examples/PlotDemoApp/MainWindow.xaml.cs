using System.Windows;

namespace PlotDemoApp;

public partial class MainWindow : Window
{
    public MainWindow()
    {
        InitializeComponent();
    }

    private void OnOpenScientific(object sender, RoutedEventArgs e)
    {
        new ScientificPlotsWindow().Show();
    }

    private void OnOpen3D(object sender, RoutedEventArgs e)
    {
        new Plot3DWindow().Show();
    }

    private void OnOpenScaled3D(object sender, RoutedEventArgs e)
    {
        new ScaledPlot3DWindow().Show();
    }

    private void OnOpenSpherical3D(object sender, RoutedEventArgs e)
    {
        new SphericalPlot3DWindow().Show();
    }

    private void OnOpen2D(object sender, RoutedEventArgs e)
    {
        new Plot2DWindow().Show();
    }

    private void OnOpenNativeChartDocument(object sender, RoutedEventArgs e)
    {
        new NativeChartDocumentWindow().Show();
    }

    private void OnOpenRoute2D(object sender, RoutedEventArgs e)
    {
        new RoutePlot2DWindow().Show();
    }

    private void OnOpenMulti2D(object sender, RoutedEventArgs e)
    {
        new MultiPlot2DWindow().Show();
    }

    private void OnOpenScrollMulti2D(object sender, RoutedEventArgs e)
    {
        new ScrollableMultiPlot2DWindow().Show();
    }

    private void OnOpenHeatmap2D(object sender, RoutedEventArgs e)
    {
        new Heatmap2DWindow().Show();
    }
}
