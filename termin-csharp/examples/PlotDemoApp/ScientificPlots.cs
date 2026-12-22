using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;
using Termin.Native;

namespace PlotDemoApp;

// Shared by the WPF gallery and the offscreen binding test. Only inputs are
// generated here. Binning, interpolation, contours and geometry belong to tcplot.
internal sealed class ScientificPlots
{
    internal enum Kind { Polar, Histogram, Stem, ErrorBar, Waterfall, Sections, Contour, Mesh }

    internal static readonly (Kind Kind, string Name, string[] Variants)[] Gallery =
    {
        (Kind.Polar, "Polar", new[] { "Counterclockwise · degrees", "Clockwise from north · radians" }),
        (Kind.Histogram, "Histogram", new[] { "16 bins", "32 bins", "Density · uneven bins" }),
        (Kind.Stem, "Stem", new[] { "Zero baseline", "Baseline at −0.5" }),
        (Kind.ErrorBar, "Error bars", new[] { "Asymmetric Y", "Symmetric X and Y" }),
        (Kind.Waterfall, "Waterfall", new[] { "13 profiles", "3 highlighted profiles", "Filled to zero" }),
        (Kind.Sections, "Overlaid cross-sections", new[] { "3 rows", "Center row", "2 interpolated columns" }),
        (Kind.Contour, "Contour", new[] { "8 levels", "3 labeled levels", "Automatic levels" }),
        (Kind.Mesh, "Mesh", new[] { "Mesh · hidden edges", "Mesh · all edges", "Triangle wireframe", "Filled surface + grid" }),
    };

    private static readonly PlotSrgbColor2D Mint = new(0.39f, 0.93f, 0.83f);
    private static readonly PlotSrgbColor2D Sky = new(0.47f, 0.73f, 1);
    private static readonly PlotSrgbColor2D Amber = new(1, 0.74f, 0.41f);
    private static readonly PlotSrgbColor2D Muted = new(0.40f, 0.51f, 0.59f);
    private static readonly double[] Samples = NormalMixture();
    private static readonly PlotGridData Field = TwoPeaks();
    private static readonly PlotGridData WireframeField = TwoPeaks(step: 10);
    private static readonly double[] Angles = Range(721, i => i * Math.PI / 360);
    private static readonly double[] Radii = Angles.Select(a => 0.08 + 0.92 *
        (0.62 + 0.38 * Math.Cos(a - 0.5)) * Math.Pow(Math.Abs(Math.Cos(3 * (a - 0.5))), 1.5)).ToArray();
    private static readonly double[] Time = Range(11, i => i + 1);
    private static readonly double[] Means = Time.Select(t => 2.4 + 0.25 * t + 0.85 * Math.Sin(0.82 * t - 1)).ToArray();
    private static readonly double[] Errors = { 0.36, 0.44, 0.6, 0.3, 0.45, 0.34, 0.6, 0.39, 0.42, 0.65, 0.37 };

    private readonly Chart2D _chart;
    private readonly RetainedChart3D _chart3D;
    private PlotItemRef3D? _item;
    private PlotRange2D _range;
    private PlotPolarAxes2D _polarAxes;

    internal Kind? Current { get; private set; }
    internal ChartScientificSeries2D? Series { get; private set; }
    internal bool Is3D => Current is Kind.Mesh or Kind.Waterfall;
    internal string Caption { get; private set; } = "";

    // Same file names and readbacks as the Python gallery. The two bindings
    // can be compared numerically even on machines with different GPUs.
    internal sealed record Measurement(string File, string Variant,
        double[]? Edges = null, ulong[]? Counts = null, double[]? Heights = null,
        double[]? Coordinates = null, double[]? Levels = null);

    internal Measurement Measure(int variant)
    {
        var page = Gallery.First(example => example.Kind == Current);
        var result = new Measurement($"{page.Kind.ToString().ToLowerInvariant()}-{variant + 1}.png",
            page.Variants[variant]);
        if (Series is ChartHistogramSeries2D histogram)
        {
            var bins = histogram.GetBins();
            return result with
            {
                Edges = bins.Select(bin => bin.Left).Append(bins[^1].Right).ToArray(),
                Counts = bins.Select(bin => bin.Count).ToArray(),
                Heights = bins.Select(bin => bin.Height).ToArray(),
            };
        }
        if (Series is ChartCrossSectionsSeries2D sections)
            return result with { Coordinates = Enumerable.Range(0, sections.ProfileCount)
                .Select(i => sections.GetProfile(i).Coordinate).ToArray() };
        if (Series is ChartContourSeries2D contour)
            return result with { Levels = contour.GetLevels() };
        return result;
    }

    internal static void SaveMeasurements(string directory, IReadOnlyList<Measurement> frames)
    {
        Directory.CreateDirectory(directory);
        var options = new JsonSerializerOptions
        {
            PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
            DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
            WriteIndented = true,
        };
        File.WriteAllText(Path.Combine(directory, "measurements.json"), JsonSerializer.Serialize(frames, options));
    }

    internal ScientificPlots(Chart2D chart, RetainedChart3D chart3D)
    {
        _chart = chart;
        _chart3D = chart3D;
        _chart3D.SetAxisLabels("X", "Y", "Z");
        _chart3D.SetAxisScale(1, 1, 3.5f);
        _chart3D.BackgroundColor = new VisualSrgbColor(0.10f, 0.11f, 0.14f);
    }

    internal void Show(Kind kind, int variant)
    {
        if (kind != Current)
        {
            if (Series != null && !_chart.RemoveSeries(Series))
                throw new InvalidOperationException("Failed to remove the previous chart series.");
            if (_item != null && !_item.Destroy())
                throw new InvalidOperationException("Failed to remove the previous 3D item.");
            Series = null;
            _item = null;
            Current = kind;
        }
        switch (kind)
        {
            case Kind.Polar: ShowPolar(variant); break;
            case Kind.Histogram: ShowHistogram(variant); break;
            case Kind.Stem: ShowStem(variant); break;
            case Kind.ErrorBar: ShowErrorBar(variant); break;
            case Kind.Waterfall: ShowWaterfall(variant); break;
            case Kind.Sections: ShowSections(variant); break;
            case Kind.Contour: ShowContour(variant); break;
            case Kind.Mesh: ShowMesh(variant); break;
            default: throw new ArgumentOutOfRangeException(nameof(kind));
        }
        ResetView();
    }

    internal void ResetView()
    {
        if (Is3D)
        {
            _chart3D.Camera.SetIsometric();
            var state = _chart3D.Camera.State;
            _chart3D.Camera.State = new OrbitCameraState3D(
                state.TargetX, state.TargetY, state.TargetZ, state.Distance, 0.38, 0.48,
                state.FieldOfViewY, state.NearClip, state.FarClip, state.ProjectionType, state.OrthoSize);
            _chart3D.Camera.Fit();
        }
        else if (Current == Kind.Polar)
            _chart.PolarAxes = _polarAxes;
        else
            _chart.SetRange(_range);
    }

    private void ShowPolar(int variant)
    {
        bool degrees = variant == 0;
        var angles = degrees ? Range(721, i => i * 0.5) : Angles;
        if (Series is ChartPolarSeries2D polar)
            polar.SetData(angles, Radii, degrees);
        else
            Series = _chart.AddPolarSeries("Radius", angles, Radii, degrees,
                new PlotPolarStyle2D { Color = Mint, WidthPx = 3.5f, Closed = true }, showInLegend: false);
        _polarAxes = new PlotPolarAxes2D
        {
            LabelsInDegrees = degrees, Clockwise = !degrees, ZeroAngleRad = degrees ? 0 : Math.PI / 2,
        };
        Caption = "721 samples · angle and radius";
    }

    private void ShowHistogram(int variant)
    {
        var data = variant == 2
            ? PlotHistogramData2D.FromSamples(Samples,
                new[] { -5.0, -3, -2, -1.5, -1, -0.5, 0, 0.5, 1, 1.5, 2, 2.5, 3, 5 },
                PlotHistogramNormalization.Density)
            : PlotHistogramData2D.FromSamples(Samples, variant == 0 ? 16 : 32, (-5, 5));
        if (Series is ChartHistogramSeries2D histogram)
            histogram.SetData(data);
        else
            Series = _chart.AddHistogramSeries("Distribution", data, new PlotHistogramStyle2D
            {
                Fill = new PlotSrgbColor2D(Mint.R, Mint.G, Mint.B, 0.42f), Outline = Mint, WidthPx = 2,
            }, showInLegend: false);
        var bins = ((ChartHistogramSeries2D)Series).GetBins();
        _range = new PlotRange2D(-5, 5, 0, bins.Max(bin => bin.Height) * 1.1);
        Caption = $"Two populations · {bins.Sum(bin => (long)bin.Count)} observations · {bins.Length} bins";
    }

    private void ShowStem(int variant)
    {
        if (Series == null)
        {
            var x = Range(15, i => i);
            var y = x.Select(t => Math.Cos(0.82 * t - 0.8) * Math.Exp(-0.09 * t)).ToArray();
            Series = _chart.AddStemSeries("Samples", x, y, showInLegend: false);
        }
        ((ChartStemSeries2D)Series).Style = new PlotStemStyle2D
        {
            Baseline = variant == 0 ? 0 : -0.5, Color = Mint, MarkerColor = Amber,
            BaselineColor = Muted, WidthPx = 3, MarkerPx = 10, BaselineWidthPx = 2,
        };
        _range = new PlotRange2D(-0.8, 14.8, -0.9, 1.08);
        Caption = "Damped cosine · 15 discrete samples";
    }

    private void ShowErrorBar(int variant)
    {
        var yError = variant == 0 ? new PlotErrorDistances(Errors.Select(e => 0.6 * e).ToArray(), Errors)
            : new PlotErrorDistances(Errors);
        var xError = variant == 0 ? null : new PlotErrorDistances(0.25);
        if (Series is ChartErrorBarSeries2D errorBar)
            errorBar.SetData(Time, Means, yError, xError);
        else
            Series = _chart.AddErrorBarSeries("Mean", Time, Means, yError, xError,
                new PlotErrorBarStyle2D
                {
                    Color = Mint, MarkerColor = Amber, LineColor = Muted,
                    MarkerPx = 10, WidthPx = 3, LineWidthPx = 2, CapPx = 13,
                }, showInLegend: false);
        _range = new PlotRange2D(0, 12, 1, 7);
        Caption = variant == 0 ? "11 means · lower error 0.6e · upper error e" : "11 means · X ±0.25 · Y ±e";
    }

    private static PlotSrgbColor2D ProfileColor(double coordinate) =>
        coordinate < 0 ? Sky : coordinate > 0 ? Amber : Mint;

    private void ShowSections(int variant)
    {
        var selection = variant switch
        {
            0 => new PlotProfileSelection(indices: new uint[] { 40, 60, 80 }),
            1 => new PlotProfileSelection(indices: new uint[] { 60 }),
            _ => new PlotProfileSelection(PlotProfileAxis.AlongY, coordinates: new[] { -1.275, 1.275 }),
        };
        if (Series is ChartCrossSectionsSeries2D current)
            current.SetData(Field, selection);
        else
            Series = _chart.AddCrossSectionsSeries("Profiles", Field, selection,
                new PlotCrossSectionsStyle2D { WidthPx = 3.5f });
        var sections = (ChartCrossSectionsSeries2D)Series;
        for (int i = 0; i < sections.ProfileCount; i++)
        {
            double at = sections.GetProfile(i).Coordinate;
            string axis = variant == 2 ? "X" : "Y";
            sections.SetProfileStyle(i, new PlotProfileStyle2D(ProfileColor(at)), $"{axis} = {at:G4}");
        }
        _range = variant == 2 ? new PlotRange2D(-3, 3, 0, 1.2) : new PlotRange2D(-5, 5, 0, 1.2);
        Caption = variant == 2 ? "Two peaks · X = ±1.275" : "Same field and colors as the highlighted waterfall rows";
    }

    private void ShowContour(int variant)
    {
        double[]? levels = variant switch
        {
            0 => Range(8, i => 0.12 * (i + 1)),
            1 => new[] { 0.24, 0.6, 0.84 },
            _ => null,
        };
        int? count = levels == null ? 12 : null;
        if (Series is ChartContourSeries2D current)
            current.SetData(Field, levels, count);
        else
            Series = _chart.AddContourSeries("Two peaks", Field, levels, count, showInLegend: false);
        var contour = (ChartContourSeries2D)Series;
        contour.Style = new PlotContourStyle2D
        {
            ColorMap = PlotColorMap2D.Viridis, WidthPx = 3, Labels = variant == 1, Precision = 3,
        };
        double[] result = contour.GetLevels();
        Caption = $"Two peaks · {result.Length} isolines from {result.First():G3} to {result.Last():G3}";
        _range = new PlotRange2D(-5, 5, -3, 3);
    }

    private void ShowWaterfall(int variant)
    {
        var selection = variant == 1 ? new PlotProfileSelection(indices: new uint[] { 40, 60, 80 })
            : new PlotProfileSelection(step: 10);
        if (_item is WaterfallItemRef3D current)
            current.SetSelection(selection);
        else
            _item = _chart3D.Scene.AddWaterfall(Field, selection);
        var waterfall = (WaterfallItemRef3D)_item;
        waterfall.Style = new WaterfallItemStyle3D { Filled = variant == 2 };
        var rows = selection.Indices ?? Enumerable.Range(0, 13).Select(i => (uint)i * 10);
        waterfall.SetColors(rows.Select(row =>
        {
            var color = row is 40 or 60 or 80 ? ProfileColor(Field.Y[row]) : Muted;
            return new VisualSrgbColor(color.R, color.G, color.B);
        }).ToArray());
        Caption = "Two peaks · highlighted rows at Y = −1, 0 and 1";
    }

    private void ShowMesh(int variant)
    {
        var style = variant switch
        {
            0 or 1 => SurfaceItemStyle3D.Mesh(hideBackEdges: variant == 0, rowStep: 5, columnStep: 5),
            2 => new SurfaceItemStyle3D(Mint.R, Mint.G, Mint.B, wireframe: true, colorMap: PlotColorMap3D.Solid),
            _ => new SurfaceItemStyle3D(surfaceGridVisible: true, surfaceGridRowStep: 5, surfaceGridColumnStep: 5),
        };
        // A sparse sample makes the diagonal of each triangle easy to see.
        var field = variant == 2 ? WireframeField : Field;
        if (_item == null)
            _item = _chart3D.Scene.AddMesh(field);
        var surface = (SurfaceItemRef3D)_item;
        if (surface.Style.Wireframe != (variant == 2))
            surface.SetData(field);
        surface.Style = style;
        Caption = variant switch
        {
            0 or 1 => "Rows and columns only · every fifth grid line",
            2 => "Triangle edges include cell diagonals · 21 × 13 nodes",
            _ => "Filled surface with a grid overlay",
        };
    }

    private static double[] Range(int count, Func<int, double> sample) =>
        Enumerable.Range(0, count).Select(sample).ToArray();

    private static double[] NormalMixture()
    {
        static double[] Population(int n, double mean, double sigma) =>
            Range(n, i => mean + sigma * Math.Sqrt(-2 * Math.Log((i + 0.5) / n)) *
                Math.Cos(2 * Math.PI * i * 0.6180339887498949));
        return Population(1500, -1.3, 0.8).Concat(Population(900, 1.7, 0.56)).ToArray();
    }

    private static PlotGridData TwoPeaks(int step = 1)
    {
        static double Square(double v) => v * v;
        var x = Range(200 / step + 1, i => -5 + i * step * 0.05);
        var y = Range(120 / step + 1, i => -3 + i * step * 0.05);
        var z = (from v in y from u in x select
            1.10 * Math.Exp(-Square((u + 1.6 - 0.42 * v) / 1.52) - Square((v + 0.65) / 1.37)) +
            0.87 * Math.Exp(-Square((u - 1.6 + 0.36 * v) / 1.28) - Square((v - 0.85) / 1.54))).ToArray();
        return new PlotGridData(x, y, z);
    }
}
