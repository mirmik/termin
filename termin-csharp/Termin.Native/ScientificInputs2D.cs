using System;
using static Termin.Native.Chart2DNative;
using static Termin.Native.ScientificData;

namespace Termin.Native;

/// <summary>One nonnegative distance per point or a common distance for all points.</summary>
public sealed class PlotErrorDistances
{
    internal double[] Minus { get; }
    internal double[]? Plus { get; }

    public PlotErrorDistances(double symmetric) : this(new[] { symmetric }) {}

    public PlotErrorDistances(double minus, double plus) : this(new[] { minus }, new[] { plus }) {}

    /// <summary>Omit plus for symmetric errors.</summary>
    public PlotErrorDistances(double[] minus, double[]? plus = null)
    {
        Minus = minus ?? throw new ArgumentNullException(nameof(minus));
        Plus = plus;
    }

    internal void Validate(int count)
    {
        if (Minus.Length == 0 || (Minus.Length != 1 && Minus.Length != count) ||
            (Plus != null && (Plus.Length == 0 || (Plus.Length != 1 && Plus.Length != count))))
            throw new ArgumentException("Expected one error distance or one per point.");
    }
}

/// <summary>Histogram input. Binning and normalization are performed by tcplot.</summary>
public sealed class PlotHistogramData2D
{
    private readonly double[]? _samples;
    private readonly double[]? _edges;
    private readonly ulong[]? _counts;
    private readonly int _bins;
    private readonly (double Min, double Max)? _range;
    private readonly PlotHistogramNormalization _normalization;

    private PlotHistogramData2D(double[]? samples, double[]? edges, ulong[]? counts,
        int bins, (double Min, double Max)? range, PlotHistogramNormalization normalization)
    {
        _samples = samples;
        _edges = edges;
        _counts = counts;
        _bins = bins;
        _range = range;
        _normalization = normalization;
    }

    public static PlotHistogramData2D FromSamples(double[] samples, int bins = 10,
        (double Min, double Max)? range = null,
        PlotHistogramNormalization normalization = PlotHistogramNormalization.Count)
    {
        if (bins <= 0)
            throw new ArgumentOutOfRangeException(nameof(bins));
        return new PlotHistogramData2D(samples ?? throw new ArgumentNullException(nameof(samples)),
            null, null, bins, range, normalization);
    }

    public static PlotHistogramData2D FromSamples(double[] samples, double[] edges,
        PlotHistogramNormalization normalization = PlotHistogramNormalization.Count)
    {
        ValidateEdges(edges);
        return new PlotHistogramData2D(samples ?? throw new ArgumentNullException(nameof(samples)),
            edges, null, 0, null, normalization);
    }

    public static PlotHistogramData2D FromCounts(double[] edges, ulong[] counts,
        PlotHistogramNormalization normalization = PlotHistogramNormalization.Count)
    {
        ValidateEdges(edges);
        if (counts is null)
            throw new ArgumentNullException(nameof(counts));
        if (counts.Length != edges.Length - 1)
            throw new ArgumentException("Each interval requires exactly one count.", nameof(counts));
        return new PlotHistogramData2D(null, edges, counts, 0, null, normalization);
    }

    private static void ValidateEdges(double[] edges)
    {
        if (edges is null)
            throw new ArgumentNullException(nameof(edges));
        if (edges.Length < 2)
            throw new ArgumentException("Expected at least two bin edges.", nameof(edges));
    }

    internal static unsafe T WithHistogram<T>(PlotHistogramData2D data, Func<HistogramData, T> call)
    {
        if (data is null)
            throw new ArgumentNullException(nameof(data));
        fixed (double* samples = data._samples, edges = data._edges)
        fixed (ulong* counts = data._counts)
            return call(new HistogramData
            {
                Samples = new Values(samples, data._samples),
                Edges = new Values(edges, data._edges),
                Counts = counts,
                Count = (nuint)(data._counts?.Length ?? 0),
                Bins = (nuint)data._bins,
                Min = data._range?.Min ?? 0,
                Max = data._range?.Max ?? 0,
                UseRange = data._range.HasValue ? 1u : 0u,
                Normalization = data._normalization,
            });
    }
}

internal static unsafe class ScientificInputs2D
{
    internal static T WithSamples<T>(double[] x, double[] y, Func<StemData, T> call)
    {
        Chart2D.ValidateLineData(x, y, null);
        fixed (double* xPtr = x, yPtr = y)
            return call(new StemData { X = xPtr, Y = yPtr, Count = (nuint)x.Length });
    }

    internal static T WithPolar<T>(double[] angles, double[] radii, bool degrees,
        Func<PolarData, T> call) =>
        WithSamples(angles, radii, samples =>
            call(new PolarData { Samples = samples, Degrees = degrees ? 1u : 0u }));

    internal static T WithErrors<T>(double[] x, double[] y, PlotErrorDistances? yError,
        PlotErrorDistances? xError, Func<ErrorBarData, T> call) =>
        WithSamples(x, y, samples =>
        {
            if (x.Length != 0 && xError == null && yError == null)
                throw new ArgumentException("Supply distances along X, Y, or both axes.");
            xError?.Validate(x.Length);
            yError?.Validate(y.Length);
            fixed (double* xm = xError?.Minus, xp = xError?.Plus,
                           ym = yError?.Minus, yp = yError?.Plus)
                return call(new ErrorBarData
                {
                    Samples = samples,
                    XMinus = new Values(xm, xError?.Minus),
                    XPlus = new Values(xp, xError?.Plus),
                    YMinus = new Values(ym, yError?.Minus),
                    YPlus = new Values(yp, yError?.Plus),
                });
        });

    internal static T WithProfiles<T>(PlotGridData grid, PlotProfileSelection? selection,
        Func<CrossSectionsData, T> call) =>
        WithGrid(grid, data => WithSelection(selection, profiles =>
            call(new CrossSectionsData { Grid = data, Selection = profiles })));

    internal static T WithContour<T>(PlotGridData grid, double[]? levels, int? levelCount,
        Func<ContourData, T> call)
    {
        if (levelCount <= 0)
            throw new ArgumentOutOfRangeException(nameof(levelCount));
        if (levels != null && (levelCount.HasValue || levels.Length == 0))
            throw new ArgumentException("Specify either non-empty levels or an automatic level count.");
        return WithGrid(grid, data =>
        {
            fixed (double* ptr = levels)
                return call(new ContourData
                {
                    Grid = data,
                    Levels = new Values(ptr, levels),
                    LevelCount = levels != null ? 0 : (nuint)(levelCount ?? 10),
                });
        });
    }
}
