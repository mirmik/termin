using System;
using System.Runtime.InteropServices;

namespace Termin.Native;

/// <summary>
/// Coordinates of the sample nodes and a row-major field. Z[row * X.Length + column]
/// is sampled at (X[column], Y[row]). The managed view reuses the supplied arrays.
/// Chart creation and data updates copy them into the native chart.
/// </summary>
public sealed class PlotGridData
{
    public double[] X { get; }
    public double[] Y { get; }
    public double[] Z { get; }

    public PlotGridData(double[] x, double[] y, double[] z)
    {
        X = x ?? throw new ArgumentNullException(nameof(x));
        Y = y ?? throw new ArgumentNullException(nameof(y));
        Z = z ?? throw new ArgumentNullException(nameof(z));
        if (x.Length == 0 || y.Length == 0 || (long)x.Length * y.Length != z.Length)
            throw new ArgumentException("Expected non-empty axes and one Z value per grid node.");
    }
}

public enum PlotProfileAxis : uint
{
    /// <summary>Profiles run along X at fixed Y.</summary>
    AlongX,
    /// <summary>Profiles run along Y at fixed X.</summary>
    AlongY,
}

/// <summary>Take every Nth profile, explicit node indices, or interpolated coordinates.</summary>
public sealed class PlotProfileSelection
{
    public PlotProfileAxis Axis { get; }
    public uint Step { get; }
    public uint[]? Indices { get; }
    public double[]? Coordinates { get; }

    public PlotProfileSelection(PlotProfileAxis axis = PlotProfileAxis.AlongX,
        uint step = 1, uint[]? indices = null, double[]? coordinates = null)
    {
        if (axis != PlotProfileAxis.AlongX && axis != PlotProfileAxis.AlongY)
            throw new ArgumentOutOfRangeException(nameof(axis));
        if (step == 0)
            throw new ArgumentOutOfRangeException(nameof(step));
        if ((indices != null && coordinates != null) ||
            (step != 1 && (indices != null || coordinates != null)) ||
            indices?.Length == 0 || coordinates?.Length == 0)
            throw new ArgumentException("Choose a stride or one non-empty list of indices or coordinates.");
        Axis = axis;
        Step = step;
        Indices = indices;
        Coordinates = coordinates;
    }
}

// Input views only live inside the fixed blocks. Nothing is pinned between calls.
internal static unsafe class ScientificData
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct Grid
    {
        internal double* X;
        internal nuint Columns;
        internal double* Y;
        internal nuint Rows;
        internal double* Z;
        internal nuint Count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Selection
    {
        internal PlotProfileAxis Axis;
        internal uint Step;
        internal uint* Indices;
        internal nuint IndexCount;
        internal double* Coordinates;
        internal nuint CoordinateCount;
    }

    internal static T WithGrid<T>(PlotGridData grid, Func<Grid, T> call)
    {
        if (grid is null)
            throw new ArgumentNullException(nameof(grid));
        fixed (double* x = grid.X, y = grid.Y, z = grid.Z)
            return call(new Grid
            {
                X = x, Columns = (nuint)grid.X.Length,
                Y = y, Rows = (nuint)grid.Y.Length,
                Z = z, Count = (nuint)grid.Z.Length,
            });
    }

    internal static T WithSelection<T>(PlotProfileSelection? selection, Func<Selection, T> call)
    {
        fixed (uint* indices = selection?.Indices)
        fixed (double* coordinates = selection?.Coordinates)
            return call(new Selection
            {
                Axis = selection?.Axis ?? PlotProfileAxis.AlongX,
                Step = selection?.Step ?? 1,
                Indices = indices,
                IndexCount = (nuint)(selection?.Indices?.Length ?? 0),
                Coordinates = coordinates,
                CoordinateCount = (nuint)(selection?.Coordinates?.Length ?? 0),
            });
    }
}
