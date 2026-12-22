using System;
using System.Text;
using static Termin.Native.ScientificInputs2D;

namespace Termin.Native;

/// <summary>A snapshot of one section. X is the varying coordinate and Y the field value.</summary>
public sealed class PlotProfile2D
{
    public double Coordinate { get; }
    public double[] X { get; }
    public double[] Y { get; }
    public string Name { get; }
    public PlotProfileStyle2D Style { get; }

    internal PlotProfile2D(double coordinate, double[] x, double[] y, string name, PlotProfileStyle2D style)
    {
        Coordinate = coordinate;
        X = x;
        Y = y;
        Name = name;
        Style = style;
    }
}

public abstract class ChartScientificSeries2D : ChartSeries2D
{
    internal ChartScientificSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    internal IntPtr Native => Chart.NativeHandle;

    public bool TryNearest(float pixelX, float pixelY, float maxDistancePx, out PlotScientificHit2D hit) =>
        Chart2DNative.ScientificNearest(Native, Handle, pixelX, pixelY, maxDistancePx, out hit);
}

public sealed class ChartPolarSeries2D : ChartScientificSeries2D
{
    internal ChartPolarSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public PlotPolarStyle2D Style
    {
        get
        {
            Chart2D.Require(Chart2DNative.GetPolarStyle(Native, Handle, out var style));
            return style;
        }
        set => Chart2D.Require(Chart2DNative.SetPolarStyle(Native, Handle, in value));
    }

    public void SetData(double[] angles, double[] radii, bool degrees = false) =>
        Chart2D.Require(WithPolar(angles, radii, degrees, input =>
            Chart2DNative.SetPolarData(Native, Handle, in input)));
}

public sealed class ChartHistogramSeries2D : ChartScientificSeries2D
{
    internal ChartHistogramSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public PlotHistogramStyle2D Style
    {
        get
        {
            Chart2D.Require(Chart2DNative.GetHistogramStyle(Native, Handle, out var style));
            return style;
        }
        set => Chart2D.Require(Chart2DNative.SetHistogramStyle(Native, Handle, in value));
    }

    public void SetData(PlotHistogramData2D data) =>
        Chart2D.Require(PlotHistogramData2D.WithHistogram(data, input =>
            Chart2DNative.SetHistogramData(Native, Handle, in input)));

    /// <summary>Returns a copy of the edges, raw counts and normalized heights.</summary>
    public PlotHistogramBin2D[] GetBins()
    {
        nuint count = Chart2DNative.HistogramBins(Native, Handle, null, 0);
        var bins = new PlotHistogramBin2D[checked((int)count)];
        Chart2D.Require(count != 0 && Chart2DNative.HistogramBins(Native, Handle, bins, count) == count);
        return bins;
    }
}

public sealed class ChartStemSeries2D : ChartScientificSeries2D
{
    internal ChartStemSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public PlotStemStyle2D Style
    {
        get
        {
            Chart2D.Require(Chart2DNative.GetStemStyle(Native, Handle, out var style));
            return style;
        }
        set => Chart2D.Require(Chart2DNative.SetStemStyle(Native, Handle, in value));
    }

    public void SetData(double[] x, double[] y) =>
        Chart2D.Require(WithSamples(x, y, input =>
            Chart2DNative.SetStemData(Native, Handle, in input)));
}

public sealed class ChartErrorBarSeries2D : ChartScientificSeries2D
{
    internal ChartErrorBarSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public PlotErrorBarStyle2D Style
    {
        get
        {
            Chart2D.Require(Chart2DNative.GetErrorBarStyle(Native, Handle, out var style));
            return style;
        }
        set => Chart2D.Require(Chart2DNative.SetErrorBarStyle(Native, Handle, in value));
    }

    public void SetData(double[] x, double[] y, PlotErrorDistances? yError = null,
        PlotErrorDistances? xError = null) =>
        Chart2D.Require(WithErrors(x, y, yError, xError, input =>
            Chart2DNative.SetErrorBarData(Native, Handle, in input)));
}

public sealed class ChartCrossSectionsSeries2D : ChartScientificSeries2D
{
    internal ChartCrossSectionsSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public PlotCrossSectionsStyle2D Style
    {
        get
        {
            Chart2D.Require(Chart2DNative.GetCrossSectionsStyle(Native, Handle, out var style));
            return style;
        }
        set => Chart2D.Require(Chart2DNative.SetCrossSectionsStyle(Native, Handle, in value));
    }

    public void SetData(PlotGridData grid, PlotProfileSelection? selection = null) =>
        Chart2D.Require(WithProfiles(grid, selection, input =>
            Chart2DNative.SetCrossSectionsData(Native, Handle, in input)));

    public int ProfileCount => checked((int)Chart2DNative.ProfileCount(Native, Handle));

    public PlotProfile2D GetProfile(int index)
    {
        nuint i = ProfileIndex(index);
        nuint count = Chart2DNative.ProfileCopy(Native, Handle, i, out _, null, null, 0);
        var x = new double[checked((int)count)];
        var y = new double[x.Length];
        double coordinate = 0;
        Chart2D.Require(count != 0 &&
            Chart2DNative.ProfileCopy(Native, Handle, i, out coordinate, x, y, count) == count);
        nuint size = Chart2DNative.ProfileNameCopy(Native, Handle, i, null, 0);
        var utf8 = new byte[checked((int)size)];
        Chart2D.Require(size != 0 &&
            Chart2DNative.ProfileNameCopy(Native, Handle, i, utf8, size) == size);
        Chart2D.Require(Chart2DNative.GetProfileStyle(Native, Handle, i, out var style));
        return new PlotProfile2D(coordinate, x, y, Encoding.UTF8.GetString(utf8, 0, utf8.Length - 1), style);
    }

    /// <summary>Omitted attributes retain their previous values.</summary>
    public unsafe void SetProfileStyle(int index, PlotProfileStyle2D? style = null, string? name = null)
    {
        var value = style.GetValueOrDefault();
        Chart2D.Require(Chart2DNative.SetProfileStyle(
            Native, Handle, ProfileIndex(index), name, style.HasValue ? &value : null));
    }

    private nuint ProfileIndex(int index) => (uint)index < (uint)ProfileCount
        ? (nuint)index
        : throw new ArgumentOutOfRangeException(nameof(index));
}

public sealed class ChartContourSeries2D : ChartScientificSeries2D
{
    internal ChartContourSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public PlotContourStyle2D Style
    {
        get
        {
            Chart2D.Require(Chart2DNative.GetContourStyle(Native, Handle, out var style));
            return style;
        }
        set => Chart2D.Require(Chart2DNative.SetContourStyle(Native, Handle, in value));
    }

    public void SetData(PlotGridData grid, double[]? levels = null, int? levelCount = null) =>
        Chart2D.Require(WithContour(grid, levels, levelCount, input =>
            Chart2DNative.SetContourData(Native, Handle, in input)));

    public double[] GetLevels()
    {
        nuint count = Chart2DNative.ContourLevels(Native, Handle, null, 0);
        // A constant field has no automatic levels.
        if (count == 0 && IsValid)
            return Array.Empty<double>();
        var levels = new double[checked((int)count)];
        Chart2D.Require(count != 0 && Chart2DNative.ContourLevels(Native, Handle, levels, count) == count);
        return levels;
    }
}

public sealed partial class Chart2D
{
    internal IntPtr NativeHandle
    {
        get
        {
            ThrowIfDisposed();
            return _native;
        }
    }

    /// <summary>Configure the circular axes before or after adding the first polar series.</summary>
    public PlotPolarAxes2D PolarAxes
    {
        get
        {
            Require(Chart2DNative.GetPolarAxes(NativeHandle, out var axes));
            return axes;
        }
        set => Require(Chart2DNative.SetPolarAxes(NativeHandle, in value));
    }

    public ChartPolarSeries2D AddPolarSeries(
        string name, double[] angles, double[] radii, bool degrees = false,
        PlotPolarStyle2D? style = null, bool showInLegend = true)
    {
        var resolved = style ?? new PlotPolarStyle2D();
        var handle = WithPolar(angles, radii, degrees, input =>
            Chart2DNative.AddPolar(NativeHandle, name ?? string.Empty, showInLegend, in input, in resolved));
        var series = new ChartPolarSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public ChartHistogramSeries2D AddHistogramSeries(
        string name, PlotHistogramData2D data,
        PlotHistogramStyle2D? style = null, bool showInLegend = true)
    {
        var resolved = style ?? new PlotHistogramStyle2D();
        var handle = PlotHistogramData2D.WithHistogram(data, input =>
            Chart2DNative.AddHistogram(NativeHandle, name ?? string.Empty, showInLegend, in input, in resolved));
        var series = new ChartHistogramSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public ChartStemSeries2D AddStemSeries(
        string name, double[] x, double[] y,
        PlotStemStyle2D? style = null, bool showInLegend = true)
    {
        var resolved = style ?? new PlotStemStyle2D();
        var handle = WithSamples(x, y, input =>
            Chart2DNative.AddStem(NativeHandle, name ?? string.Empty, showInLegend, in input, in resolved));
        var series = new ChartStemSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public ChartErrorBarSeries2D AddErrorBarSeries(
        string name, double[] x, double[] y, PlotErrorDistances? yError = null,
        PlotErrorDistances? xError = null,
        PlotErrorBarStyle2D? style = null, bool showInLegend = true)
    {
        var resolved = style ?? new PlotErrorBarStyle2D();
        var handle = WithErrors(x, y, yError, xError, input =>
            Chart2DNative.AddErrorBar(NativeHandle, name ?? string.Empty, showInLegend, in input, in resolved));
        var series = new ChartErrorBarSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public ChartCrossSectionsSeries2D AddCrossSectionsSeries(
        string name, PlotGridData grid, PlotProfileSelection? selection = null,
        PlotCrossSectionsStyle2D? style = null, bool showInLegend = true)
    {
        var resolved = style ?? new PlotCrossSectionsStyle2D();
        var handle = WithProfiles(grid, selection, input =>
            Chart2DNative.AddCrossSections(NativeHandle, name ?? string.Empty, showInLegend, in input, in resolved));
        var series = new ChartCrossSectionsSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public ChartContourSeries2D AddContourSeries(
        string name, PlotGridData grid, double[]? levels = null, int? levelCount = null,
        PlotContourStyle2D? style = null, bool showInLegend = true)
    {
        var resolved = style ?? new PlotContourStyle2D();
        var handle = WithContour(grid, levels, levelCount, input =>
            Chart2DNative.AddContour(NativeHandle, name ?? string.Empty, showInLegend, in input, in resolved));
        var series = new ChartContourSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }
}
