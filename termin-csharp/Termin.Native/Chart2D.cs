using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace Termin.Native;

public sealed class Chart2DTheme
{
    public VisualSrgbColor BackgroundColor { get; set; } =
        new(0.08f, 0.09f, 0.11f);
    public VisualSrgbColor PlotBackgroundColor { get; set; } =
        new(0.12f, 0.13f, 0.16f);
    public VisualSrgbColor ForegroundColor { get; set; } =
        new(0.88f, 0.89f, 0.92f);
    public VisualSrgbColor AxisColor { get; set; } =
        new(0.65f, 0.67f, 0.72f);
    public PlotGridStyle2D GridStyle { get; set; } =
        new(0.35f, 0.37f, 0.42f, 0.55f);
    public float AxisWidthLogicalPx { get; set; } = 1;
    public float FontSizeLogicalPx { get; set; } = 12;
    public float TitleFontSizeLogicalPx { get; set; } = 16;
    public float TickLengthLogicalPx { get; set; } = 5;
    public float GapLogicalPx { get; set; } = 6;
    public float OuterPaddingLogicalPx { get; set; } = 10;
    public float XTickSpacingLogicalPx { get; set; } = 80;
    public float YTickSpacingLogicalPx { get; set; } = 50;

    public static Chart2DTheme Default => new();

    internal Chart2DNative.Theme ToNative() => new(this);
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct ChartLayout2D
{
    public readonly PlotRect2D Viewport;
    public readonly PlotRect2D PlotArea;
    public readonly float PixelScale;
    public readonly ulong Revision;

    internal ChartLayout2D(Chart2DNative.Layout value)
    {
        Viewport = value.Viewport;
        PlotArea = value.PlotArea;
        PixelScale = value.PixelScale;
        Revision = value.Revision;
    }
}

internal enum ChartPartKind2D
{
    Root,
    Background,
    PlotArea,
    PlotBackground,
    Grid,
    SeriesRoot,
    AnnotationsRoot,
    ChromeRoot,
    XAxisRoot,
    YAxisRoot,
    XAxis,
    YAxis,
    XTickLabelsRoot,
    YTickLabelsRoot,
    Title,
    XAxisLabel,
    YAxisLabel,
    LegendRoot,
    OverlayRoot,
    RightYAxisRoot,
    RightYAxis,
    RightYTickLabelsRoot,
    RightYAxisLabel,
}

/// <summary>
/// A named native chart slot. The item body belongs to the chart's public
/// visual scene; this wrapper carries no layout or ownership policy.
/// </summary>
public sealed class ChartPart2D<T> where T : GraphicItemRef2D
{
    private readonly Chart2D _chart;
    private readonly ChartPartKind2D _kind;
    private readonly Func<GraphicItemRef2D, T> _cast;

    internal ChartPart2D(
        Chart2D chart,
        ChartPartKind2D kind,
        Func<GraphicItemRef2D, T> cast)
    {
        _chart = chart;
        _kind = kind;
        _cast = cast;
    }

    public T? Item
    {
        get
        {
            GraphicItemHandle2D handle = _chart.GetPartHandle(_kind);
            return handle.IsValid
                ? _cast(new GraphicItemRef2D(
                    _chart.Scene.NativeHandle, handle))
                : null;
        }
    }

    public void Replace(T replacement)
    {
        if (replacement is null)
            throw new ArgumentNullException(nameof(replacement));
        _chart.ReplacePart(_kind, replacement);
    }

    public void Remove() => _chart.RemovePart(_kind);
}

/// <summary>
/// Thin managed view of tcplot's frontend-neutral chart navigation state.
/// Coordinates are framebuffer pixels. Middle-button drag pans and wheel
/// steps zoom around the cursor.
/// </summary>
public sealed class ChartInteraction2D
{
    private readonly Chart2D _chart;

    internal ChartInteraction2D(Chart2D chart)
    {
        _chart = chart;
    }

    public bool PointerDown(float x, float y, int button) =>
        _chart.PointerDown(x, y, button);

    public bool PointerMove(float x, float y) =>
        _chart.PointerMove(x, y);

    public bool PointerUp(float x, float y, int button) =>
        _chart.PointerUp(x, y, button);

    public bool Wheel(
        float x,
        float y,
        float steps,
        bool xOnly = false) =>
        _chart.Wheel(x, y, steps, xOnly);

    public void Cancel() => _chart.CancelInteraction();
}

public enum ChartYAxis2D
{
    Left,
    Right,
}

public enum ChartSeriesKind2D
{
    Invalid,
    Line,
    Scatter,
    Heatmap,
    Polar,
    Histogram,
    Stem,
    ErrorBar,
    CrossSections,
    Contour,
}

[StructLayout(LayoutKind.Sequential)]
internal readonly struct ChartSeriesHandle2D
{
    internal readonly ulong ChartId;
    internal readonly uint Index;
    internal readonly uint Generation;

    internal bool IsValid => ChartId != 0 && Generation != 0;
}

[StructLayout(LayoutKind.Sequential)]
internal readonly struct ChartSeriesSnapshot2D
{
    internal readonly ChartSeriesKind2D Kind;
    internal readonly GraphicItemHandle2D Item;
    [MarshalAs(UnmanagedType.I1)]
    internal readonly bool Visible;
    [MarshalAs(UnmanagedType.I1)]
    internal readonly bool ShowInLegend;
    [MarshalAs(UnmanagedType.I1)]
    internal readonly bool HasDataBounds;
    internal readonly PlotRange2D DataBounds;
}

/// <summary>
/// Stable semantic identity for one retained chart series. The underlying
/// public scene item remains available through <see cref="Item"/>.
/// </summary>
public class ChartSeries2D
{
    private readonly Chart2D _chart;
    internal ChartSeriesHandle2D Handle { get; }

    internal ChartSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
    {
        _chart = chart;
        Handle = handle;
    }

    protected Chart2D Chart => _chart;

    public bool IsValid => _chart.IsSeriesValid(Handle);

    public ChartSeriesKind2D Kind => Snapshot.Kind;

    public GraphicItemRef2D Item
    {
        get
        {
            ChartSeriesSnapshot2D snapshot = Snapshot;
            return new GraphicItemRef2D(
                _chart.Scene.NativeHandle, snapshot.Item);
        }
    }

    public string Name
    {
        get => _chart.GetSeriesName(Handle);
        set => _chart.SetSeriesName(Handle, value ?? string.Empty);
    }

    public bool Visible
    {
        get => Snapshot.Visible;
        set => _chart.SetSeriesVisible(Handle, value);
    }

    public bool ShowInLegend
    {
        get => Snapshot.ShowInLegend;
        set => _chart.SetSeriesLegendVisible(Handle, value);
    }

    public PlotRange2D? DataBounds
    {
        get
        {
            ChartSeriesSnapshot2D snapshot = Snapshot;
            return snapshot.HasDataBounds ? snapshot.DataBounds : null;
        }
    }

    internal ChartSeriesSnapshot2D Snapshot =>
        _chart.GetSeriesSnapshot(Handle);
}

public sealed class ChartLineSeries2D : ChartSeries2D
{
    internal ChartLineSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public new PlotLineSeriesItemRef2D Item =>
        PlotLineSeriesItemRef2D.Cast(base.Item);

    public PlotLineSeriesStyle2D Style
    {
        get => Item.Style;
        set => Chart.SetLineSeriesStyle(Handle, value);
    }

    public void SetData(double[] x, double[] y, double[]? scalar = null) =>
        Item.SetData(x, y, scalar);

    public void Append(double[] x, double[] y, double[]? scalar = null) =>
        Item.Append(x, y, scalar);

    public bool TryNearest(
        float pixelX,
        float pixelY,
        float maxDistancePx,
        out PlotNearestPoint2D point) =>
        Item.TryNearest(pixelX, pixelY, maxDistancePx, out point);
}

public sealed class ChartScatterSeries2D : ChartSeries2D
{
    internal ChartScatterSeries2D(
        Chart2D chart,
        ChartSeriesHandle2D handle) : base(chart, handle) {}

    public new PlotScatterSeriesItemRef2D Item =>
        PlotScatterSeriesItemRef2D.Cast(base.Item);

    public PlotScatterSeriesStyle2D Style
    {
        get => Item.Style;
        set => Chart.SetScatterSeriesStyle(Handle, value);
    }

    public void SetData(double[] x, double[] y) => Item.SetData(x, y);

    public bool TryNearest(
        float pixelX,
        float pixelY,
        float maxDistancePx,
        out PlotNearestPoint2D point) =>
        Item.TryNearest(pixelX, pixelY, maxDistancePx, out point);
}

public sealed class ChartHeatmapSeries2D : ChartSeries2D
{
    internal ChartHeatmapSeries2D(Chart2D chart, ChartSeriesHandle2D handle)
        : base(chart, handle) {}

    public new PlotHeatmapItemRef2D Item => PlotHeatmapItemRef2D.Cast(base.Item);

    public PlotHeatmapStyle2D Style
    {
        get => Item.Style;
        set => Chart.SetHeatmapSeriesStyle(Handle, value);
    }

    public void SetData(double[] values, uint rows, uint columns, PlotRange2D bounds) =>
        Item.SetData(values, rows, columns, bounds);

    public bool TrySample(double dataX, double dataY, out PlotHeatmapSample2D sample) =>
        Item.TrySample(dataX, dataY, out sample);
}

/// <summary>
/// Thin managed projection of tcplot's native open retained chart composer.
/// Layout, ticks, text measurement, projection synchronization and standard
/// part topology live in tcplot. Scene items remain directly customizable.
/// </summary>
public sealed partial class Chart2D : IDisposable
{
    private readonly GpuHost _host;
    private readonly List<PlotLineSeriesItemRef2D> _lines = new();
    private readonly List<PlotScatterSeriesItemRef2D> _scatters = new();
    private readonly List<ChartSeries2D> _semanticSeries = new();
    private readonly bool _disposeSceneView;
    private readonly bool _ownsNative;
    private IntPtr _native;
    private bool _disposed;
    private string _title = string.Empty;
    private string _xLabel = string.Empty;
    private string _yLabel = string.Empty;
    private string _rightYLabel = string.Empty;

    public Chart2D(
        GpuHost host,
        float widthPx,
        float heightPx,
        PlotRange2D range,
        string fontUri = "ui://default-font",
        float pixelScale = 1,
        Chart2DTheme? theme = null)
        : this(
            host,
            null,
            new VisualRect2f(0, 0, widthPx, heightPx),
            range,
            fontUri,
            pixelScale,
            theme,
            borrowedMarker: false)
    {
    }

    /// <summary>
    /// Adds one native chart subtree to a caller-owned scene. This is the
    /// composition seam used while RetainedMultiChart2D is being introduced.
    /// </summary>
    public Chart2D(
        GpuHost host,
        TcVisualScene2D scene,
        VisualRect2f viewport,
        PlotRange2D range,
        string fontUri = "ui://default-font",
        float pixelScale = 1,
        Chart2DTheme? theme = null)
        : this(
            host,
            scene ?? throw new ArgumentNullException(nameof(scene)),
            viewport,
            range,
            fontUri,
            pixelScale,
            theme,
            borrowedMarker: true)
    {
    }

    private Chart2D(
        GpuHost host,
        TcVisualScene2D? borrowedScene,
        VisualRect2f viewport,
        PlotRange2D range,
        string fontUri,
        float pixelScale,
        Chart2DTheme? theme,
        bool borrowedMarker)
    {
        if (host is null)
            throw new ArgumentNullException(nameof(host));
        _host = host;
        if (string.IsNullOrWhiteSpace(fontUri))
            throw new ArgumentException(
                "A retained text font URI is required.", nameof(fontUri));
        borrowedScene?.ThrowIfDisposed();

        Theme = theme ?? Chart2DTheme.Default;
        Chart2DNative.Theme nativeTheme = Theme.ToNative();
        var nativeViewport = new PlotRect2D(
            viewport.X, viewport.Y, viewport.Width, viewport.Height);
        IntPtr hostPointer = GpuHost.getCPtr(host).Handle;
        _native = borrowedScene is null
            ? Chart2DNative.Create(
                hostPointer,
                nativeViewport,
                range,
                fontUri,
                pixelScale,
                ref nativeTheme)
            : Chart2DNative.CreateInScene(
                hostPointer,
                borrowedScene.NativeHandle,
                nativeViewport,
                range,
                fontUri,
                pixelScale,
                ref nativeTheme);
        if (_native == IntPtr.Zero)
            throw new InvalidOperationException(
                "Failed to create native RetainedChart2D. See native log.");
        _ownsNative = true;

        try
        {
            _disposeSceneView = borrowedScene is null;
            FontUri = fontUri;
            InitializeViews(borrowedScene);
        }
        catch
        {
            Chart2DNative.Destroy(_native);
            _native = IntPtr.Zero;
            throw;
        }
    }

    internal Chart2D(
        GpuHost host,
        TcVisualScene2D scene,
        IntPtr borrowedNative,
        string fontUri,
        Chart2DTheme theme)
    {
        _host = host ?? throw new ArgumentNullException(nameof(host));
        Scene = scene ?? throw new ArgumentNullException(nameof(scene));
        if (borrowedNative == IntPtr.Zero)
            throw new ArgumentException(
                "A live borrowed native chart is required.",
                nameof(borrowedNative));
        _native = borrowedNative;
        _ownsNative = false;
        _disposeSceneView = false;
        FontUri = fontUri;
        Theme = theme ?? throw new ArgumentNullException(nameof(theme));
        InitializeViews(scene);
    }

    public TcVisualScene2D Scene { get; private set; } = null!;
    public PlotProjectionRef2D Projection { get; private set; } = null!;
    public ChartInteraction2D Interaction { get; private set; } = null!;
    public GroupItemRef2D Root { get; private set; } = null!;
    public GroupItemRef2D PlotArea { get; private set; } = null!;
    public GroupItemRef2D Series { get; private set; } = null!;
    public GroupItemRef2D Annotations { get; private set; } = null!;
    public GroupItemRef2D Chrome { get; private set; } = null!;
    public GroupItemRef2D XAxisRoot { get; private set; } = null!;
    public GroupItemRef2D YAxisRoot { get; private set; } = null!;
    public GroupItemRef2D? RightYAxisRoot => GetOptionalGroup(ChartPartKind2D.RightYAxisRoot);
    public GroupItemRef2D XTickLabels { get; private set; } = null!;
    public GroupItemRef2D YTickLabels { get; private set; } = null!;
    public GroupItemRef2D? RightYTickLabels => GetOptionalGroup(ChartPartKind2D.RightYTickLabelsRoot);
    public GroupItemRef2D Legend { get; private set; } = null!;
    public GroupItemRef2D Overlay { get; private set; } = null!;
    public ChartPart2D<RectItemRef2D> Background { get; private set; } = null!;
    public ChartPart2D<RectItemRef2D> PlotBackground { get; private set; } = null!;
    public ChartPart2D<PlotGridItemRef2D> Grid { get; private set; } = null!;
    public ChartPart2D<PathItemRef2D> XAxis { get; private set; } = null!;
    public ChartPart2D<PathItemRef2D> YAxis { get; private set; } = null!;
    public ChartPart2D<PathItemRef2D> RightYAxis { get; private set; } = null!;
    public ChartPart2D<TextItemRef2D> Title { get; private set; } = null!;
    public ChartPart2D<TextItemRef2D> XAxisLabel { get; private set; } = null!;
    public ChartPart2D<TextItemRef2D> YAxisLabel { get; private set; } = null!;
    public ChartPart2D<TextItemRef2D> RightYAxisLabel { get; private set; } = null!;
    public string FontUri { get; }
    public Chart2DTheme Theme { get; private set; }
    public IReadOnlyList<PlotLineSeriesItemRef2D> Lines => _lines;
    public IReadOnlyList<PlotScatterSeriesItemRef2D> Scatters => _scatters;
    public IReadOnlyList<ChartSeries2D> SemanticSeries => _semanticSeries;

    public ChartLayout2D Layout
    {
        get
        {
            ThrowIfDisposed();
            if (!Chart2DNative.GetLayout(_native, out var value))
                throw new InvalidOperationException(
                    "Failed to snapshot native chart layout.");
            return new ChartLayout2D(value);
        }
    }

    public PlotRange2D Range
    {
        get
        {
            ThrowIfDisposed();
            if (!Chart2DNative.GetRange(_native, out var value))
                throw new InvalidOperationException(
                    "Failed to snapshot native chart range.");
            return value;
        }
    }

    public string TitleText
    {
        get => _title;
        set
        {
            ThrowIfDisposed();
            string resolved = value ?? string.Empty;
            Require(Chart2DNative.SetTitle(_native, resolved));
            _title = resolved;
        }
    }

    public string XAxisText
    {
        get => _xLabel;
        set
        {
            ThrowIfDisposed();
            string resolved = value ?? string.Empty;
            Require(Chart2DNative.SetXAxisLabel(_native, resolved));
            _xLabel = resolved;
        }
    }

    public string YAxisText
    {
        get => _yLabel;
        set
        {
            ThrowIfDisposed();
            string resolved = value ?? string.Empty;
            Require(Chart2DNative.SetYAxisLabel(_native, resolved));
            _yLabel = resolved;
        }
    }

    /// <summary>Setting this label enables the right Y axis.</summary>
    public string RightYAxisText
    {
        get => _rightYLabel;
        set
        {
            ThrowIfDisposed();
            string resolved = value ?? string.Empty;
            Require(Chart2DNative.SetRightYAxisLabel(_native, resolved));
            _rightYLabel = resolved;
        }
    }

    public PlotLineSeriesItemRef2D AddLine(
        double[] x,
        double[] y,
        double[]? scalar = null,
        PlotLineSeriesStyle2D? style = null)
    {
        ValidateLineData(x, y, scalar);
        ThrowIfDisposed();
        GraphicItemHandle2D handle = Chart2DNative.AddLine(
            _native,
            x,
            y,
            scalar,
            (nuint)x.Length,
            style ?? PlotLineSeriesStyle2D.Default);
        var item = PlotLineSeriesItemRef2D.Cast(
            new GraphicItemRef2D(Scene.NativeHandle, RequireHandle(handle)));
        _lines.Add(item);
        return item;
    }

    public PlotScatterSeriesItemRef2D AddScatter(
        double[] x,
        double[] y,
        PlotScatterSeriesStyle2D? style = null)
    {
        if (x is null || y is null)
            throw new ArgumentNullException(x is null ? nameof(x) : nameof(y));
        if (x.Length != y.Length)
            throw new ArgumentException("Series arrays must have equal lengths.");
        ThrowIfDisposed();
        GraphicItemHandle2D handle = Chart2DNative.AddScatter(
            _native,
            x,
            y,
            (nuint)x.Length,
            style ?? PlotScatterSeriesStyle2D.Default);
        var item = PlotScatterSeriesItemRef2D.Cast(
            new GraphicItemRef2D(Scene.NativeHandle, RequireHandle(handle)));
        _scatters.Add(item);
        return item;
    }

    public ChartLineSeries2D AddLineSeries(
        string name,
        double[] x,
        double[] y,
        double[]? scalar = null,
        PlotLineSeriesStyle2D? style = null,
        bool showInLegend = true) =>
        AddLineSeries(ChartYAxis2D.Left, name, x, y, scalar, style, showInLegend);

    public ChartLineSeries2D AddLineSeries(
        ChartYAxis2D axis,
        string name,
        double[] x,
        double[] y,
        double[]? scalar = null,
        PlotLineSeriesStyle2D? style = null,
        bool showInLegend = true)
    {
        ValidateLineData(x, y, scalar);
        ThrowIfDisposed();
        ChartSeriesHandle2D handle = Chart2DNative.AddNamedLine(
            _native,
            name ?? string.Empty,
            showInLegend,
            x,
            y,
            scalar,
            (nuint)x.Length,
            style ?? PlotLineSeriesStyle2D.Default,
            axis);
        var series = new ChartLineSeries2D(
            this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public ChartScatterSeries2D AddScatterSeries(
        string name,
        double[] x,
        double[] y,
        PlotScatterSeriesStyle2D? style = null,
        bool showInLegend = true)
    {
        if (x is null || y is null)
            throw new ArgumentNullException(x is null ? nameof(x) : nameof(y));
        if (x.Length != y.Length)
            throw new ArgumentException("Series arrays must have equal lengths.");
        ThrowIfDisposed();
        ChartSeriesHandle2D handle = Chart2DNative.AddNamedScatter(
            _native,
            name ?? string.Empty,
            showInLegend,
            x,
            y,
            (nuint)x.Length,
            style ?? PlotScatterSeriesStyle2D.Default);
        var series = new ChartScatterSeries2D(
            this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    /// <summary>
    /// Adds a uniform rectangular grid beneath the grid lines and other series.
    /// Bounds are outer cell edges. Values are row-major, starting at XMin/YMin.
    /// </summary>
    public ChartHeatmapSeries2D AddHeatmapSeries(
        string name,
        double[] values,
        uint rows,
        uint columns,
        PlotRange2D bounds,
        PlotHeatmapStyle2D? style = null,
        bool showInLegend = false)
    {
        PlotHeatmapItemRef2D.ValidateData(values, rows, columns);
        ThrowIfDisposed();
        var handle = Chart2DNative.AddNamedHeatmap(
            _native, name ?? string.Empty, showInLegend, values, (nuint)values.Length,
            rows, columns, bounds, style ?? PlotHeatmapStyle2D.Default);
        var series = new ChartHeatmapSeries2D(this, RequireSeriesHandle(handle));
        _semanticSeries.Add(series);
        return series;
    }

    public bool RemoveSeries(GraphicItemRef2D item)
    {
        if (item is null)
            throw new ArgumentNullException(nameof(item));
        ThrowIfDisposed();
        if (!item.Scene.Equals(Scene.NativeHandle) ||
            !Chart2DNative.RemoveSeries(_native, item.Handle))
            return false;
        _lines.RemoveAll(line => line.Handle.Equals(item.Handle));
        _scatters.RemoveAll(scatter => scatter.Handle.Equals(item.Handle));
        _semanticSeries.RemoveAll(series => !series.IsValid);
        return true;
    }

    public bool RemoveSeries(ChartSeries2D series)
    {
        if (series is null)
            throw new ArgumentNullException(nameof(series));
        ThrowIfDisposed();
        if (!_semanticSeries.Contains(series) ||
            !Chart2DNative.RemoveSemanticSeries(_native, series.Handle))
            return false;
        _semanticSeries.Remove(series);
        return true;
    }

    public void SetRange(PlotRange2D range)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.SetRange(_native, range));
    }

    /// <summary>Returns the vertical range of the selected axis in data units.</summary>
    public (double Minimum, double Maximum) GetYAxisRange(ChartYAxis2D axis)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.GetYAxisRange(_native, axis, out double minimum, out double maximum));
        return (minimum, maximum);
    }

    /// <summary>Sets the selected Y range and enables the right axis when selected.</summary>
    public void SetYAxisRange(ChartYAxis2D axis, double minimum, double maximum)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.SetYAxisRange(_native, axis, minimum, maximum));
    }

    public void Fit(double paddingFraction = 0.05)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.Fit(_native, paddingFraction));
    }

    public void FitX(double paddingFraction = 0.05)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.FitX(_native, paddingFraction));
    }

    public void FitY(double paddingFraction = 0.05)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.FitY(_native, paddingFraction));
    }

    public void PanBy(double deltaX, double deltaY)
    {
        PlotRange2D range = Range;
        SetRange(new PlotRange2D(
            range.XMin + deltaX,
            range.XMax + deltaX,
            range.YMin + deltaY,
            range.YMax + deltaY));
    }

    public void ZoomAt(double factor, double centerX, double centerY)
    {
        if (!double.IsFinite(factor) || factor <= 0 ||
            !double.IsFinite(centerX) || !double.IsFinite(centerY))
            throw new ArgumentOutOfRangeException(
                nameof(factor), "Zoom inputs must be finite and positive.");
        PlotRange2D range = Range;
        SetRange(new PlotRange2D(
            centerX + (range.XMin - centerX) / factor,
            centerX + (range.XMax - centerX) / factor,
            centerY + (range.YMin - centerY) / factor,
            centerY + (range.YMax - centerY) / factor));
    }

    public void Resize(float widthPx, float heightPx, float pixelScale = 1)
    {
        PlotRect2D viewport = Layout.Viewport;
        SetViewport(
            new VisualRect2f(viewport.X, viewport.Y, widthPx, heightPx),
            pixelScale);
    }

    public void SetViewport(VisualRect2f viewport, float pixelScale = 1)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.SetViewport(
            _native,
            new PlotRect2D(
                viewport.X, viewport.Y, viewport.Width, viewport.Height),
            pixelScale));
    }

    public void ApplyTheme(Chart2DTheme theme)
    {
        if (theme is null)
            throw new ArgumentNullException(nameof(theme));
        ThrowIfDisposed();
        Chart2DNative.Theme value = theme.ToNative();
        Require(Chart2DNative.SetTheme(_native, ref value));
        Theme = theme;
    }

    public void Dispose()
    {
        if (_disposed)
            return;
        if (_ownsNative && _native != IntPtr.Zero)
            Chart2DNative.Destroy(_native);
        _native = IntPtr.Zero;
        Projection.Dispose();
        if (_disposeSceneView)
            Scene.Dispose();
        _disposed = true;
        GC.SuppressFinalize(this);
    }

    private void InitializeViews(TcVisualScene2D? borrowedScene)
    {
        VisualSceneNativeHandle sceneHandle = Chart2DNative.Scene(_native);
        Scene = borrowedScene ?? TcVisualScene2D.Borrow(sceneHandle);
        Projection = PlotProjectionRef2D.Borrow(
            Chart2DNative.Projection(_native));
        Interaction = new ChartInteraction2D(this);

        Root = GetGroup(ChartPartKind2D.Root);
        PlotArea = GetGroup(ChartPartKind2D.PlotArea);
        Series = GetGroup(ChartPartKind2D.SeriesRoot);
        Annotations = GetGroup(ChartPartKind2D.AnnotationsRoot);
        Chrome = GetGroup(ChartPartKind2D.ChromeRoot);
        XAxisRoot = GetGroup(ChartPartKind2D.XAxisRoot);
        YAxisRoot = GetGroup(ChartPartKind2D.YAxisRoot);
        XTickLabels = GetGroup(ChartPartKind2D.XTickLabelsRoot);
        YTickLabels = GetGroup(ChartPartKind2D.YTickLabelsRoot);
        Legend = GetGroup(ChartPartKind2D.LegendRoot);
        Overlay = GetGroup(ChartPartKind2D.OverlayRoot);

        Background = Part(ChartPartKind2D.Background, RectItemRef2D.Cast);
        PlotBackground = Part(
            ChartPartKind2D.PlotBackground, RectItemRef2D.Cast);
        Grid = Part(ChartPartKind2D.Grid, PlotGridItemRef2D.Cast);
        XAxis = Part(ChartPartKind2D.XAxis, PathItemRef2D.Cast);
        YAxis = Part(ChartPartKind2D.YAxis, PathItemRef2D.Cast);
        RightYAxis = Part(ChartPartKind2D.RightYAxis, PathItemRef2D.Cast);
        Title = Part(ChartPartKind2D.Title, TextItemRef2D.Cast);
        XAxisLabel = Part(
            ChartPartKind2D.XAxisLabel, TextItemRef2D.Cast);
        YAxisLabel = Part(
            ChartPartKind2D.YAxisLabel, TextItemRef2D.Cast);
        RightYAxisLabel = Part(
            ChartPartKind2D.RightYAxisLabel, TextItemRef2D.Cast);
    }

    internal GraphicItemHandle2D GetPartHandle(ChartPartKind2D kind)
    {
        ThrowIfDisposed();
        return Chart2DNative.PartHandle(_native, kind);
    }

    internal void ReplacePart(
        ChartPartKind2D kind,
        GraphicItemRef2D replacement)
    {
        ThrowIfDisposed();
        replacement.ThrowIfStale();
        if (!replacement.Scene.Equals(Scene.NativeHandle))
            throw new ArgumentException(
                "Replacement must belong to the chart scene.",
                nameof(replacement));
        Require(Chart2DNative.ReplacePart(
            _native, kind, replacement.Handle));
    }

    internal void RemovePart(ChartPartKind2D kind)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.RemovePart(_native, kind));
    }

    internal bool PointerDown(float x, float y, int button)
    {
        ThrowIfDisposed();
        return Chart2DNative.PointerDown(_native, x, y, button);
    }

    internal bool PointerMove(float x, float y)
    {
        ThrowIfDisposed();
        return Chart2DNative.PointerMove(_native, x, y);
    }

    internal bool PointerUp(float x, float y, int button)
    {
        ThrowIfDisposed();
        return Chart2DNative.PointerUp(_native, x, y, button);
    }

    internal bool Wheel(float x, float y, float steps, bool xOnly)
    {
        ThrowIfDisposed();
        return Chart2DNative.Wheel(_native, x, y, steps, xOnly);
    }

    internal void CancelInteraction()
    {
        ThrowIfDisposed();
        Chart2DNative.CancelInteraction(_native);
    }

    internal bool IsSeriesValid(ChartSeriesHandle2D series) =>
        !_disposed && _native != IntPtr.Zero &&
        Chart2DNative.SeriesIsValid(_native, series);

    internal ChartSeriesSnapshot2D GetSeriesSnapshot(
        ChartSeriesHandle2D series)
    {
        ThrowIfDisposed();
        if (!Chart2DNative.SeriesSnapshot(_native, series, out var snapshot))
            throw new InvalidOperationException(
                "The retained chart series handle is stale.");
        return snapshot;
    }

    internal string GetSeriesName(ChartSeriesHandle2D series)
    {
        ThrowIfDisposed();
        nuint required = Chart2DNative.SeriesNameSize(
            _native, series, IntPtr.Zero, 0);
        if (required == 0)
            throw new InvalidOperationException(
                "The retained chart series handle is stale.");
        var bytes = new byte[checked((int)required)];
        nuint copied = Chart2DNative.SeriesNameCopy(
            _native, series, bytes, required);
        if (copied != required)
            throw new InvalidOperationException(
                "Failed to copy the retained chart series name.");
        return Encoding.UTF8.GetString(bytes, 0, bytes.Length - 1);
    }

    internal void SetSeriesName(ChartSeriesHandle2D series, string name)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.SeriesSetName(_native, series, name));
    }

    internal void SetSeriesVisible(
        ChartSeriesHandle2D series,
        bool visible)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.SeriesSetVisible(_native, series, visible));
    }

    internal void SetSeriesLegendVisible(
        ChartSeriesHandle2D series,
        bool visible)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.SeriesSetLegendVisible(
            _native, series, visible));
    }

    internal void SetLineSeriesStyle(
        ChartSeriesHandle2D series,
        PlotLineSeriesStyle2D style)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.LineSeriesSetStyle(_native, series, style));
    }

    internal void SetScatterSeriesStyle(
        ChartSeriesHandle2D series,
        PlotScatterSeriesStyle2D style)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.ScatterSeriesSetStyle(_native, series, style));
    }

    internal void SetHeatmapSeriesStyle(
        ChartSeriesHandle2D series,
        PlotHeatmapStyle2D style)
    {
        ThrowIfDisposed();
        Require(Chart2DNative.HeatmapSeriesSetStyle(_native, series, style));
    }

    internal void AdoptTheme(Chart2DTheme theme)
    {
        ThrowIfDisposed();
        Theme = theme;
    }

    private GroupItemRef2D GetGroup(ChartPartKind2D kind) =>
        GroupItemRef2D.Cast(new GraphicItemRef2D(
            Scene.NativeHandle,
            RequireHandle(Chart2DNative.PartHandle(_native, kind))));

    private GroupItemRef2D? GetOptionalGroup(ChartPartKind2D kind)
    {
        GraphicItemHandle2D handle = GetPartHandle(kind);
        return handle.IsValid
            ? GroupItemRef2D.Cast(new GraphicItemRef2D(Scene.NativeHandle, handle))
            : null;
    }

    private ChartPart2D<T> Part<T>(
        ChartPartKind2D kind,
        Func<GraphicItemRef2D, T> cast)
        where T : GraphicItemRef2D => new(this, kind, cast);

    private static GraphicItemHandle2D RequireHandle(
        GraphicItemHandle2D handle) => handle.IsValid
        ? handle
        : throw new InvalidOperationException(
            "Native chart returned an invalid item handle.");

    private static ChartSeriesHandle2D RequireSeriesHandle(
        ChartSeriesHandle2D handle) => handle.IsValid
        ? handle
        : throw new InvalidOperationException(
            "Native chart returned an invalid semantic series handle.");

    internal static void Require(bool success)
    {
        if (!success)
            throw new InvalidOperationException(
                "Native RetainedChart2D operation was rejected. See native log.");
    }

    internal static void ValidateLineData(
        double[] x,
        double[] y,
        double[]? scalar)
    {
        if (x is null || y is null)
            throw new ArgumentNullException(x is null ? nameof(x) : nameof(y));
        if (x.Length != y.Length ||
            (scalar is not null && scalar.Length != x.Length))
            throw new ArgumentException("Series arrays must have equal lengths.");
    }

    private void ThrowIfDisposed()
    {
        if (_disposed || _native == IntPtr.Zero)
            throw new ObjectDisposedException(nameof(Chart2D));
    }
}

internal static partial class Chart2DNative
{
    private const string Dll = NativeLibraryNames.Plot;

    [StructLayout(LayoutKind.Sequential)]
    internal readonly struct Theme
    {
        internal readonly VisualSrgbColor BackgroundColor;
        internal readonly VisualSrgbColor PlotBackgroundColor;
        internal readonly VisualSrgbColor ForegroundColor;
        internal readonly VisualSrgbColor AxisColor;
        internal readonly PlotGridStyle2D GridStyle;
        internal readonly float AxisWidthLogicalPx;
        internal readonly float FontSizeLogicalPx;
        internal readonly float TitleFontSizeLogicalPx;
        internal readonly float TickLengthLogicalPx;
        internal readonly float GapLogicalPx;
        internal readonly float OuterPaddingLogicalPx;
        internal readonly float XTickSpacingLogicalPx;
        internal readonly float YTickSpacingLogicalPx;

        internal Theme(Chart2DTheme value)
        {
            BackgroundColor = value.BackgroundColor;
            PlotBackgroundColor = value.PlotBackgroundColor;
            ForegroundColor = value.ForegroundColor;
            AxisColor = value.AxisColor;
            GridStyle = value.GridStyle;
            AxisWidthLogicalPx = value.AxisWidthLogicalPx;
            FontSizeLogicalPx = value.FontSizeLogicalPx;
            TitleFontSizeLogicalPx = value.TitleFontSizeLogicalPx;
            TickLengthLogicalPx = value.TickLengthLogicalPx;
            GapLogicalPx = value.GapLogicalPx;
            OuterPaddingLogicalPx = value.OuterPaddingLogicalPx;
            XTickSpacingLogicalPx = value.XTickSpacingLogicalPx;
            YTickSpacingLogicalPx = value.YTickSpacingLogicalPx;
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    internal readonly struct Layout
    {
        internal readonly PlotRect2D Viewport;
        internal readonly PlotRect2D PlotArea;
        internal readonly float PixelScale;
        internal readonly ulong Revision;
    }

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_create")]
    internal static extern IntPtr Create(
        IntPtr gpuHost,
        PlotRect2D viewport,
        PlotRange2D range,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string fontUri,
        float pixelScale,
        ref Theme theme);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_create_in_scene")]
    internal static extern IntPtr CreateInScene(
        IntPtr gpuHost,
        VisualSceneNativeHandle scene,
        PlotRect2D viewport,
        PlotRange2D range,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string fontUri,
        float pixelScale,
        ref Theme theme);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_destroy")]
    internal static extern void Destroy(IntPtr chart);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_scene")]
    internal static extern VisualSceneNativeHandle Scene(IntPtr chart);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_projection")]
    internal static extern PlotProjectionHandle2D Projection(IntPtr chart);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_part_handle")]
    internal static extern GraphicItemHandle2D PartHandle(
        IntPtr chart,
        ChartPartKind2D part);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_layout")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetLayout(IntPtr chart, out Layout layout);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_range")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetRange(
        IntPtr chart,
        out PlotRange2D range);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_viewport")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetViewport(
        IntPtr chart,
        PlotRect2D viewport,
        float pixelScale);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_range")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetRange(IntPtr chart, PlotRange2D range);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_y_axis_range")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetYAxisRange(
        IntPtr chart, ChartYAxis2D axis, out double minimum, out double maximum);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_y_axis_range")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetYAxisRange(
        IntPtr chart, ChartYAxis2D axis, double minimum, double maximum);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_fit")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool Fit(IntPtr chart, double paddingFraction);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_fit_x")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool FitX(IntPtr chart, double paddingFraction);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_fit_y")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool FitY(IntPtr chart, double paddingFraction);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_pointer_down")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool PointerDown(
        IntPtr chart,
        float x,
        float y,
        int button);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_pointer_move")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool PointerMove(
        IntPtr chart,
        float x,
        float y);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_pointer_up")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool PointerUp(
        IntPtr chart,
        float x,
        float y,
        int button);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_wheel")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool Wheel(
        IntPtr chart,
        float x,
        float y,
        float steps,
        [MarshalAs(UnmanagedType.I1)] bool xOnly);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_cancel_interaction")]
    internal static extern void CancelInteraction(IntPtr chart);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_theme")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetTheme(IntPtr chart, ref Theme theme);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_title")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetTitle(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string value);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_x_axis_label")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetXAxisLabel(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string value);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_y_axis_label")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetYAxisLabel(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string value);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_right_y_axis_label")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetRightYAxisLabel(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string value);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_replace_part")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool ReplacePart(
        IntPtr chart,
        ChartPartKind2D part,
        GraphicItemHandle2D replacement);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_remove_part")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool RemovePart(
        IntPtr chart,
        ChartPartKind2D part);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_line")]
    internal static extern GraphicItemHandle2D AddLine(
        IntPtr chart,
        double[] x,
        double[] y,
        double[]? scalar,
        nuint count,
        PlotLineSeriesStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_scatter")]
    internal static extern GraphicItemHandle2D AddScatter(
        IntPtr chart,
        double[] x,
        double[] y,
        nuint count,
        PlotScatterSeriesStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_remove_series")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool RemoveSeries(
        IntPtr chart,
        GraphicItemHandle2D series);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_named_line_on_axis")]
    internal static extern ChartSeriesHandle2D AddNamedLine(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool showInLegend,
        double[] x,
        double[] y,
        double[]? scalar,
        nuint count,
        PlotLineSeriesStyle2D style,
        ChartYAxis2D axis);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_named_scatter")]
    internal static extern ChartSeriesHandle2D AddNamedScatter(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool showInLegend,
        double[] x,
        double[] y,
        nuint count,
        PlotScatterSeriesStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_named_heatmap")]
    internal static extern ChartSeriesHandle2D AddNamedHeatmap(
        IntPtr chart,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool showInLegend,
        double[] values,
        nuint count,
        uint rows,
        uint columns,
        PlotRange2D bounds,
        PlotHeatmapStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_heatmap_series_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool HeatmapSeriesSetStyle(
        IntPtr chart,
        ChartSeriesHandle2D series,
        PlotHeatmapStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_series_is_valid")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SeriesIsValid(
        IntPtr chart,
        ChartSeriesHandle2D series);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_series_snapshot")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SeriesSnapshot(
        IntPtr chart,
        ChartSeriesHandle2D series,
        out ChartSeriesSnapshot2D snapshot);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_series_name_copy")]
    internal static extern nuint SeriesNameSize(
        IntPtr chart,
        ChartSeriesHandle2D series,
        IntPtr output,
        nuint capacity);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_series_name_copy")]
    internal static extern nuint SeriesNameCopy(
        IntPtr chart,
        ChartSeriesHandle2D series,
        [Out] byte[] output,
        nuint capacity);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_series_set_name")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SeriesSetName(
        IntPtr chart,
        ChartSeriesHandle2D series,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_series_set_visible")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SeriesSetVisible(
        IntPtr chart,
        ChartSeriesHandle2D series,
        [MarshalAs(UnmanagedType.I1)] bool visible);

    [DllImport(
        Dll,
        EntryPoint = "tc_retained_chart2d_series_set_legend_visible")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SeriesSetLegendVisible(
        IntPtr chart,
        ChartSeriesHandle2D series,
        [MarshalAs(UnmanagedType.I1)] bool visible);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_line_series_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool LineSeriesSetStyle(
        IntPtr chart,
        ChartSeriesHandle2D series,
        PlotLineSeriesStyle2D style);

    [DllImport(
        Dll,
        EntryPoint = "tc_retained_chart2d_scatter_series_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool ScatterSeriesSetStyle(
        IntPtr chart,
        ChartSeriesHandle2D series,
        PlotScatterSeriesStyle2D style);

    [DllImport(
        Dll,
        EntryPoint = "tc_retained_chart2d_remove_semantic_series")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool RemoveSemanticSeries(
        IntPtr chart,
        ChartSeriesHandle2D series);
}
