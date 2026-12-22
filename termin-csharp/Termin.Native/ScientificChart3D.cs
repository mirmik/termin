using System;
using System.Runtime.InteropServices;
using static Termin.Native.ScientificData;

namespace Termin.Native;

[StructLayout(LayoutKind.Sequential)]
public struct WaterfallItemStyle3D
{
    public VisualSrgbColor Color;
    public VisualSrgbColor FillColor;
    public double Baseline;
    private uint _filled;
    private uint _cycleColors;

    public bool Filled { get => _filled != 0; set => _filled = value ? 1u : 0u; }
    public bool CycleColors { get => _cycleColors != 0; set => _cycleColors = value ? 1u : 0u; }

    public WaterfallItemStyle3D() => this = RetainedChart3DNative.DefaultWaterfallStyle();
}

public sealed partial class SurfaceItemRef3D
{
    /// <summary>Replace the field without changing surface mode or style.</summary>
    public void SetData(PlotGridData grid)
    {
        ThrowIfStale();
        if (WithGrid(grid, data => RetainedChart3DNative.SurfaceSetGridData(
                Chart.NativeHandle, Handle, in data)) == 0)
            throw new InvalidOperationException("Failed to update surface grid. See native log.");
    }
}

public sealed class WaterfallItemRef3D : PlotItemRef3D
{
    internal WaterfallItemRef3D(RetainedChart3D chart, PlotItemHandle3D handle)
        : base(chart, handle) {}

    public WaterfallItemStyle3D Style
    {
        get
        {
            ThrowIfStale();
            if (RetainedChart3DNative.WaterfallGetStyle(Chart.NativeHandle, Handle, out var style) == 0)
                throw new InvalidOperationException("Failed to read waterfall style. See native log.");
            return style;
        }
        set
        {
            ThrowIfStale();
            if (RetainedChart3DNative.WaterfallSetStyle(Chart.NativeHandle, Handle, in value) == 0)
                throw new InvalidOperationException("Failed to update waterfall style. See native log.");
        }
    }

    /// <summary>Omitting selection preserves the current choice of profiles.</summary>
    public unsafe void SetData(PlotGridData grid, PlotProfileSelection? selection = null)
    {
        ThrowIfStale();
        int updated = WithGrid(grid, data => WithSelection(selection, profiles =>
            RetainedChart3DNative.WaterfallSetData(
                Chart.NativeHandle, Handle, in data, selection is null ? null : &profiles)));
        if (updated == 0)
            throw new InvalidOperationException("Failed to update waterfall grid. See native log.");
    }

    public void SetSelection(PlotProfileSelection selection)
    {
        ThrowIfStale();
        if (selection is null)
            throw new ArgumentNullException(nameof(selection));
        if (WithSelection(selection, profiles => RetainedChart3DNative.WaterfallSetSelection(
                Chart.NativeHandle, Handle, in profiles)) == 0)
            throw new InvalidOperationException("Failed to update waterfall selection. See native log.");
    }

    /// <summary>One line color per selected profile. Pass null to clear the overrides.</summary>
    public void SetColors(VisualSrgbColor[]? colors)
    {
        ThrowIfStale();
        if (RetainedChart3DNative.WaterfallSetColors(
                Chart.NativeHandle, Handle, colors, (nuint)(colors?.Length ?? 0)) == 0)
            throw new InvalidOperationException("Failed to update waterfall colors. See native log.");
    }
}

public sealed partial class PlotScene3D
{
    public SurfaceItemRef3D AddMesh(PlotGridData grid, SurfaceItemStyle3D? style = null)
    {
        RequireCartesian();
        var resolved = style ?? RetainedChart3DNative.DefaultMeshStyle();
        if (resolved.Mode != PlotSurfaceMode3D.Mesh && resolved.Mode != PlotSurfaceMode3D.MeshHidden)
            throw new ArgumentException("Expected Mesh or MeshHidden mode.", nameof(style));
        var handle = WithGrid(grid, data => RetainedChart3DNative.AddMesh(
            _chart.NativeHandle, in data, in resolved));
        return new SurfaceItemRef3D(_chart, RequireHandle(handle, "mesh"));
    }

    public WaterfallItemRef3D AddWaterfall(PlotGridData grid,
        PlotProfileSelection? selection = null, WaterfallItemStyle3D? style = null)
    {
        RequireCartesian();
        var resolved = style ?? new WaterfallItemStyle3D();
        var handle = WithGrid(grid, data => WithSelection(selection, profiles =>
            RetainedChart3DNative.AddWaterfall(_chart.NativeHandle, in data, in profiles, in resolved)));
        return new WaterfallItemRef3D(_chart, RequireHandle(handle, "waterfall"));
    }

    private void RequireCartesian()
    {
        _chart.ThrowIfDisposed();
        if (_chart.Coordinates != PlotCoordinateSystem3D.Cartesian)
            throw new InvalidOperationException("This grid requires Cartesian coordinates.");
    }
}

internal static partial class RetainedChart3DNative
{
    [DllImport(Dll, EntryPoint = "tc_plot_mesh_default_style3d")]
    internal static extern SurfaceItemStyle3D DefaultMeshStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_add_mesh")]
    internal static extern PlotItemHandle3D AddMesh(IntPtr chart, in Grid grid, in SurfaceItemStyle3D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_surface_set_grid_data")]
    internal static extern int SurfaceSetGridData(IntPtr chart, PlotItemHandle3D handle, in Grid grid);

    [DllImport(Dll, EntryPoint = "tc_plot_waterfall_default_style3d")]
    internal static extern WaterfallItemStyle3D DefaultWaterfallStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_add_waterfall")]
    internal static extern PlotItemHandle3D AddWaterfall(
        IntPtr chart, in Grid grid, in Selection selection, in WaterfallItemStyle3D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_waterfall_set_data")]
    internal static extern unsafe int WaterfallSetData(
        IntPtr chart, PlotItemHandle3D handle, in Grid grid, Selection* selection);

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_waterfall_set_selection")]
    internal static extern int WaterfallSetSelection(
        IntPtr chart, PlotItemHandle3D handle, in Selection selection);

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_waterfall_set_style")]
    internal static extern int WaterfallSetStyle(
        IntPtr chart, PlotItemHandle3D handle, in WaterfallItemStyle3D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_waterfall_get_style")]
    internal static extern int WaterfallGetStyle(
        IntPtr chart, PlotItemHandle3D handle, out WaterfallItemStyle3D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart3d_waterfall_set_colors")]
    internal static extern int WaterfallSetColors(
        IntPtr chart, PlotItemHandle3D handle, [In] VisualSrgbColor[]? colors, nuint count);
}
