using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace PlotDemoApp;

public sealed partial class ScientificPlotsWindow
{
    private DispatcherTimer? _smokeTimer;
    private DateTime _deadline;
    private readonly List<ScientificPlots.Measurement> _measurements = new();
    private byte[]? _previousPixels;
    private int _previousWidth;
    private bool _resizing;
    private int _verified;

    internal void StartSmoke()
    {
        _deadline = DateTime.UtcNow.AddSeconds(50);
        // A software D3D11 renderer can keep the dispatcher busy with render
        // work. Check frames and the timeout at the same priority.
        _smokeTimer = new DispatcherTimer(DispatcherPriority.Render)
        {
            Interval = TimeSpan.FromMilliseconds(300),
        };
        _smokeTimer.Tick += VerifyFrame;
        _smokeTimer.Start();
    }

    private void VerifyFrame(object? sender, EventArgs e)
    {
        try
        {
            var measurement = _plots.Measure(_variant.SelectedIndex);
            string tag = _resizing ? "resized.png" : measurement.File;
            if (DateTime.UtcNow > _deadline)
                throw new TimeoutException($"No distinct scientific plot pixels for {tag}.");
            FrameworkElement host = _plots.Is3D ? _host3D : _host;
            if (!host.IsVisible || host.ActualWidth < 2 || host.ActualHeight < 2)
                return;
            var image = Capture(host);
            var pixels = new byte[image.PixelWidth * image.PixelHeight * 4];
            image.CopyPixels(pixels, image.PixelWidth * 4, 0);
            if (!HasPlotColor(pixels) ||
                (_previousPixels != null && pixels.AsSpan().SequenceEqual(_previousPixels)) ||
                (_resizing && image.PixelWidth == _previousWidth))
            {
                RequestRender();
                return;
            }
            _previousPixels = pixels;
            _previousWidth = image.PixelWidth;
            ++_verified;
            Console.WriteLine($"SCIENTIFIC_SMOKE_FRAME {tag} {image.PixelWidth}x{image.PixelHeight}");
            if (!_resizing)
                _measurements.Add(measurement);
            SaveCapture(image, tag);

            if (_variant.SelectedIndex + 1 < _variant.Items.Count)
                _variant.SelectedIndex++;
            else if (_kind.SelectedIndex + 1 < _kind.Items.Count)
                _kind.SelectedIndex++;
            else if (!_resizing)
            {
                _resizing = true;
                Width -= 90;
                Height -= 60;
                _plots.ResetView();
                RequestRender();
            }
            else
                FinishSmoke(null);
        }
        catch (Exception error)
        {
            FinishSmoke(error);
        }
    }

    private static bool HasPlotColor(byte[] pixels)
    {
        int count = 0;
        for (int i = 0; i < pixels.Length; i += 4)
        {
            int b = pixels[i], g = pixels[i + 1], r = pixels[i + 2];
            int brightest = Math.Max(r, Math.Max(g, b));
            int darkest = Math.Min(r, Math.Min(g, b));
            if (brightest > 85 && brightest - darkest > 45 && ++count >= 100)
                return true;
        }
        return false;
    }

    private static RenderTargetBitmap Capture(FrameworkElement host)
    {
        var dpi = VisualTreeHelper.GetDpi(host);
        var image = new RenderTargetBitmap(
            (int)Math.Ceiling(host.ActualWidth * dpi.DpiScaleX),
            (int)Math.Ceiling(host.ActualHeight * dpi.DpiScaleY),
            96 * dpi.DpiScaleX, 96 * dpi.DpiScaleY, PixelFormats.Pbgra32);
        var visual = new DrawingVisual();
        using (var context = visual.RenderOpen())
            context.DrawRectangle(new VisualBrush(host), null, new Rect(0, 0, host.ActualWidth, host.ActualHeight));
        image.Render(visual);
        return image;
    }

    private void SaveCapture(BitmapSource image, string file)
    {
        string? root = Environment.GetEnvironmentVariable("TERMIN_PLOT_DEMO_CAPTURE_DIR");
        if (string.IsNullOrWhiteSpace(root))
            return;
        string directory = Path.Combine(root, "scientific");
        Directory.CreateDirectory(directory);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(image));
        using var output = File.Create(Path.Combine(directory, file));
        encoder.Save(output);
        if (_resizing)
            ScientificPlots.SaveMeasurements(directory, _measurements);
    }

    private void FinishSmoke(Exception? error)
    {
        _smokeTimer?.Stop();
        if (error == null)
            Console.WriteLine($"SCIENTIFIC_SMOKE_OK {_verified} frames");
        else
            Console.Error.WriteLine($"SCIENTIFIC_SMOKE_FAILED {error}");
        Application.Current.Shutdown(error == null ? 0 : 1);
    }
}
