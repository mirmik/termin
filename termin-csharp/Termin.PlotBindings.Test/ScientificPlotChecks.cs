using PlotDemoApp;
using Termin.Native;

internal static class ScientificPlotChecks
{
    private static void Check(bool success, string message)
    {
        if (!success)
            throw new InvalidOperationException(message);
    }

    private static void Reject<T>(System.Action operation) where T : Exception
    {
        try { operation(); }
        catch (T) { return; }
        throw new InvalidOperationException($"Expected {typeof(T).Name} for invalid scientific plot input.");
    }

    private static PlotGridData Field(double offset = 0) => new(
        new double[] { 0, 1, 3 }, new double[] { -1, 1 },
        new double[] { offset, 1, 3, 2, 3, 5 });

    public static void Run(GpuHost host)
    {
        Reject<ArgumentException>(() => new PlotGridData(new double[2], new double[2], new double[3]));
        Reject<ArgumentException>(() => new PlotProfileSelection(step: 2, indices: new uint[] { 0 }));
        Reject<ArgumentException>(() => new PlotProfileSelection(indices: new uint[] { 0 }, coordinates: new[] { 0.0 }));
        Reject<ArgumentException>(() => PlotHistogramData2D.FromCounts(new[] { 1.0, 2.0 }, new ulong[2]));
        Check2D(host);
        Check3D(host);
        RenderGallery(host);
        Console.WriteLine("SCIENTIFIC_PLOTS_OK 6 chart series, waterfall and mesh");
    }

    private static void RenderGallery(GpuHost host)
    {
        using var chart = new Chart2D(host, 840, 480, new PlotRange2D(-1, 1, -1, 1));
        using var chart3D = new RetainedChart3D(host);
        using var renderer = new RetainedSceneRenderer2D(host, chart.Scene);
        var plots = new ScientificPlots(chart, chart3D);
        var frames = new List<ScientificPlots.Measurement>();
        foreach (var example in ScientificPlots.Gallery)
        {
            for (int i = 0; i < example.Variants.Length; i++)
            {
                plots.Show(example.Kind, i);
                var frame = plots.Measure(i);
                frames.Add(frame);
                if (frame.Counts != null)
                {
                    Check(frame.Counts.Sum(count => (long)count) == 2400, "Gallery histogram dropped samples.");
                    if (i == 0)
                        Check(frame.Counts.SequenceEqual(new ulong[]
                            { 0, 1, 17, 84, 252, 432, 415, 222, 88, 177, 372, 273, 61, 5, 1, 0 }),
                            "Gallery histogram differs from the shared reference distribution.");
                }
                if (frame.Levels is { } levels && i == 2)
                {
                    Check(levels.Length == 12 && Math.Abs(levels[0] - 0.08460263010857821) < 1e-12 &&
                        Math.Abs(levels[^1] - 1.0152307216764733) < 1e-12,
                        "Unexpected automatic levels for the gallery field.");
                }
                if (plots.Is3D)
                    chart3D.RenderToTextureHandleId(840, 480);
                else
                    renderer.RenderToTextureHandleId(840, 480);
            }
        }
        var directory = Environment.GetEnvironmentVariable("TERMIN_PLOT_DEMO_CAPTURE_DIR");
        if (!string.IsNullOrWhiteSpace(directory))
            ScientificPlots.SaveMeasurements(Path.Combine(directory, "scientific"), frames);
    }

    private static void Check2D(GpuHost host)
    {
        var range = new PlotRange2D(-1, 4, -2, 6);
        using var chart = new Chart2D(host, 720, 480, range);
        using var other = new Chart2D(host, 720, 480, range);
        using var renderer = new RetainedSceneRenderer2D(host, chart.Scene);
        double[] x = { 0, 1, 3 };
        double[] y = { 0, 2, 1 };

        PlotScientificHit2D Nearest(ChartScientificSeries2D series, double dataX, double dataY)
        {
            var point = chart.Projection.DataToVisual(new PlotPoint2D(dataX, dataY));
            Check(series.TryNearest(point.X, point.Y, 1, out var result),
                $"Missing nearest hit for {series.Kind} at ({dataX}, {dataY}).");
            return result;
        }

        void RenderAndRemove(ChartScientificSeries2D series, ChartSeriesKind2D kind)
        {
            Check(series.Kind == kind && series.IsValid && chart.SemanticSeries.Count == 1,
                $"Invalid semantic identity for {kind}.");
            series.Name = "Серия Δ";
            series.ShowInLegend = false;
            series.Visible = false;
            Check(series.Name == "Серия Δ" && !series.Visible && !series.ShowInLegend,
                $"Failed to update metadata for {kind}.");
            series.Visible = true;
            series.ShowInLegend = true;
            chart.Resize(640, 420, 1.25f);
            renderer.RenderToTextureHandleId(640, 420);
            Check(!other.RemoveSeries(series) && chart.RemoveSeries(series) &&
                !series.IsValid && !chart.RemoveSeries(series) && chart.SemanticSeries.Count == 0,
                $"Invalid cross-chart or stale handle behavior for {kind}.");
            chart.Resize(720, 480);
            chart.SetRange(range);
        }

        chart.PolarAxes = new PlotPolarAxes2D
        {
            Clockwise = true, ZeroAngleRad = Math.PI / 2, RadialMax = 4,
            AngularTicks = 8, RadialTicks = 5, LabelsInDegrees = false,
        };
        var polar = chart.AddPolarSeries("angles", new double[] { 0, 90, 180 }, y, degrees: true);
        var axes = chart.PolarAxes;
        Check(axes.Clockwise && !axes.LabelsInDegrees && axes.AngularTicks == 8 &&
            axes.RadialTicks == 5 && axes.RadialMax == 4 && axes.ZeroAngleRad == Math.PI / 2,
            "Polar axes were not preserved.");
        var area = chart.Layout.PlotArea;
        Check(polar.TryNearest(area.X + area.Width / 2, area.Y + area.Height / 2, 1, out var origin) &&
            origin.Index == 0 && origin.Y == 0, "Polar center did not map to the first sample.");
        polar.SetData(new[] { 0, Math.PI / 2, Math.PI }, y);
        polar.Style = new PlotPolarStyle2D { Closed = true, WidthPx = 2.5f, MarkerPx = 5 };
        Check(polar.Style.Closed && polar.Style.MarkerPx == 5, "Invalid polar style.");
        Reject<ArgumentException>(() => polar.SetData(x, new double[1]));
        Reject<InvalidOperationException>(() => chart.AddStemSeries("Cartesian", x, y));
        RenderAndRemove(polar, ChartSeriesKind2D.Polar);

        double[] samples = { 0, 0.5, 1, 3, double.NaN };
        var histogram = chart.AddHistogramSeries("bins",
            PlotHistogramData2D.FromSamples(samples, bins: 3, range: (0, 3)));
        Array.Fill(samples, -100);
        var bins = histogram.GetBins();
        Check(bins.Length == 3 && bins[0].Count == 2 && bins[1].Count == 1 &&
            bins[2].Count == 1 && bins[2].Right == 3, "Histogram bin ownership or edges are wrong.");
        histogram.SetData(PlotHistogramData2D.FromSamples(y, x, PlotHistogramNormalization.Probability));
        Check(Math.Abs(histogram.GetBins()[1].Height - 2.0 / 3) < 1e-12,
            "Incorrect histogram probability.");
        histogram.SetData(PlotHistogramData2D.FromCounts(x, new ulong[] { 2, 6 },
            PlotHistogramNormalization.Density));
        histogram.Style = new PlotHistogramStyle2D { WidthPx = 2 };
        bins = histogram.GetBins();
        Check(bins[0].Height == 0.25 && bins[1].Height == 0.375 && histogram.Style.WidthPx == 2,
            "Incorrect normalized histogram or style.");
        var interval = Nearest(histogram, 1.5, 0.2);
        Check(interval.Index == 1 && interval.XMin == 1 && interval.XMax == 3 && interval.Y == 0.375 && interval.Count == 6,
            "Histogram hit lost the original bin interval.");
        RenderAndRemove(histogram, ChartSeriesKind2D.Histogram);

        var stem = chart.AddStemSeries("samples", x, y);
        stem.SetData(x, new double[] { 1, 3, 1 });
        stem.Style = new PlotStemStyle2D { Baseline = -1, MarkerPx = 7, BaselineWidthPx = 2 };
        var hit = Nearest(stem, 1, 3);
        Check(stem.DataBounds?.YMin == -1 && stem.Style.MarkerPx == 7 && hit.Index == 1 && hit.Y == 3,
            "Stem baseline or sample query failed.");
        RenderAndRemove(stem, ChartSeriesKind2D.Stem);

        var errors = chart.AddErrorBarSeries("mean", x, y, new PlotErrorDistances(0.5));
        errors.SetData(x, y, new PlotErrorDistances(new[] { 0.5, 1, 0.5 }, new[] { 1.0, 2, 1 }),
            new PlotErrorDistances(0.25, 0.5));
        errors.Style = new PlotErrorBarStyle2D { CapPx = 8, LineWidthPx = 1.5f };
        Reject<ArgumentException>(() => errors.SetData(x, y, new PlotErrorDistances(new double[2])));
        Reject<InvalidOperationException>(() => errors.SetData(x, y, new PlotErrorDistances(-0.2)));
        var errorHit = Nearest(errors, 1, 3);
        Check(errorHit.Index == 1 && errorHit.YMin == 1 && errorHit.YMax == 4 &&
            errorHit.XMin == 0.75 && errorHit.XMax == 1.5, "Incorrect asymmetric error hit.");
        Check(errors.Style.CapPx == 8 && errors.DataBounds is { XMin: -0.25, XMax: 3.5, YMin: -0.5, YMax: 4 },
            "Error distances or caps were not preserved.");
        RenderAndRemove(errors, ChartSeriesKind2D.ErrorBar);

        var sections = chart.AddCrossSectionsSeries("slices", Field(),
            new PlotProfileSelection(coordinates: new[] { 0.0 }));
        sections.Style = new PlotCrossSectionsStyle2D { WidthPx = 3 };
        sections.SetProfileStyle(0, new PlotProfileStyle2D(new PlotSrgbColor2D(0.75f, 0, 1), false));
        sections.SetProfileStyle(0, name: "Срез Δ");
        var profile = sections.GetProfile(0);
        Check(sections.ProfileCount == 1 && sections.Style.WidthPx == 3 && profile.Coordinate == 0 &&
            profile.Name == "Срез Δ" && !profile.Style.Visible && profile.Style.Color.R == 0.75f &&
            profile.X.SequenceEqual(x) && profile.Y.SequenceEqual(new double[] { 1, 2, 4 }),
            "Profile coordinates, interpolation, UTF-8 name or style failed.");
        sections.SetData(Field(), new PlotProfileSelection(PlotProfileAxis.AlongY, indices: new uint[] { 2, 0 }));
        Check(sections.ProfileCount == 2 && sections.GetProfile(0).Y.SequenceEqual(new double[] { 3, 5 }),
            "Profile ordering or axis failed.");
        var slice = Nearest(sections, 1, 5);
        Check(slice.Part == 0 && slice.Coordinate == 3, "Missing profile index or coordinate.");
        Reject<ArgumentOutOfRangeException>(() => sections.GetProfile(-1));
        RenderAndRemove(sections, ChartSeriesKind2D.CrossSections);

        var contour = chart.AddContourSeries("levels", Field(), levelCount: 4);
        Check(contour.GetLevels().Length == 4, "Automatic contour levels are missing.");
        contour.SetData(new PlotGridData(x, y: new double[] { 0, 1 }, z: new double[6]));
        Check(contour.GetLevels().Length == 0, "A constant field should have no automatic contours.");
        contour.SetData(Field(), new[] { 0.5, 2.5, 4.5 });
        contour.Style = new PlotContourStyle2D { Labels = true, Precision = 3, ColorMap = PlotColorMap2D.Plasma };
        Check(contour.Style.Labels && contour.Style.Precision == 3 &&
            contour.GetLevels().SequenceEqual(new[] { 0.5, 2.5, 4.5 }), "Contour levels or labels failed.");
        var level = Nearest(contour, 1.5, 0);
        Check(level.Part == 1 && level.Coordinate == 2.5, "Missing contour level hit.");
        Reject<ArgumentException>(() => contour.SetData(Field(), new[] { 1.0 }, levelCount: 2));
        Reject<ArgumentOutOfRangeException>(() => contour.SetData(Field(), levelCount: 0));
        RenderAndRemove(contour, ChartSeriesKind2D.Contour);
        var byItem = chart.AddStemSeries("temporary", x, y);
        Check(chart.RemoveSeries(byItem.Item) && !byItem.IsValid && chart.SemanticSeries.Count == 0,
            "Removing a series by its scene item left a stale managed reference.");
    }

    private static void Check3D(GpuHost host)
    {
        using var chart = new RetainedChart3D(host);
        nuint initialCount = chart.Scene.Count;
        var mesh = chart.Scene.AddMesh(Field());
        var first = mesh.Snapshot;
        Check(first.Kind == PlotItemKind3D.Surface && mesh.Style.Mode == PlotSurfaceMode3D.MeshHidden &&
            mesh.Style.SurfaceGridRowStep == 1 && !mesh.Style.Wireframe, "Mesh defaults are incorrect.");
        mesh.SetData(Field(0.1));
        var afterUpdate = mesh.Snapshot;
        Reject<InvalidOperationException>(() => mesh.SetData(
            new PlotGridData(new double[] { 0, 0 }, new double[] { 0, 1 }, new double[4])));
        Check(mesh.Snapshot.Equals(afterUpdate), "Invalid mesh data changed the retained item.");
        chart.Camera.Fit();
        foreach (var mode in new[] { PlotSurfaceMode3D.MeshHidden, PlotSurfaceMode3D.Mesh,
                     PlotSurfaceMode3D.Wireframe, PlotSurfaceMode3D.Filled })
        {
            mesh.Style = mesh.Style.WithMode(mode);
            chart.RenderToTextureHandleId(480, 360);
            Check(mesh.Style.Mode == mode && mesh.Snapshot.GpuRevision != 0,
                $"Mesh failed to switch to {mode}.");
        }
        Check(mesh.Snapshot.GeometryRevision > first.GeometryRevision && mesh.Destroy() && !mesh.IsValid,
            "Mesh update or removal failed.");
        Reject<InvalidOperationException>(() => mesh.SetData(Field()));

        var waterfall = chart.Scene.AddWaterfall(Field());
        first = waterfall.Snapshot;
        waterfall.SetData(Field(0.25));
        waterfall.SetSelection(new PlotProfileSelection(coordinates: new[] { -0.5, 0.5 }));
        var beforeReject = waterfall.Snapshot;
        Reject<InvalidOperationException>(() => waterfall.SetSelection(new PlotProfileSelection(indices: new uint[] { 7 })));
        Reject<InvalidOperationException>(() => waterfall.SetColors(new[] { new VisualSrgbColor(1, 0, 0) }));
        Check(waterfall.Snapshot.Equals(beforeReject), "Invalid profile settings changed the waterfall.");
        waterfall.SetColors(new[] { new VisualSrgbColor(1, 0, 0), new VisualSrgbColor(0, 1, 0) });
        waterfall.Style = new WaterfallItemStyle3D { Baseline = -1, Filled = true, CycleColors = false };
        chart.Camera.Fit();
        chart.RenderToTextureHandleId(480, 360);
        Check(waterfall.Snapshot.Kind == PlotItemKind3D.Waterfall &&
            waterfall.Snapshot.GeometryRevision > first.GeometryRevision &&
            waterfall.Snapshot.StyleRevision > first.StyleRevision && waterfall.Snapshot.GpuRevision != 0 &&
            waterfall.Style.Filled && waterfall.Style.Baseline == -1 && !waterfall.Style.CycleColors,
            "Waterfall update or rendering failed.");
        waterfall.SetColors(null);
        waterfall.SetData(Field(), new PlotProfileSelection(PlotProfileAxis.AlongY, step: 2));
        Check(waterfall.Destroy() && !waterfall.IsValid && chart.Scene.Count == initialCount,
            "Waterfall removal failed.");
    }
}
