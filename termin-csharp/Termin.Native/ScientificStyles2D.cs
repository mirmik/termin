using System.Runtime.InteropServices;

namespace Termin.Native;

[StructLayout(LayoutKind.Sequential)]
public struct PlotPolarAxes2D
{
    public double RadialMin;
    public double RadialMax;
    public double ZeroAngleRad;
    private uint _clockwise;
    private uint _labelsInDegrees;
    public uint AngularTicks;
    public uint RadialTicks;

    public bool Clockwise { get => _clockwise != 0; set => _clockwise = value ? 1u : 0u; }
    public bool LabelsInDegrees { get => _labelsInDegrees != 0; set => _labelsInDegrees = value ? 1u : 0u; }

    public PlotPolarAxes2D()
    {
        this = default;
        RadialMax = 1;
        LabelsInDegrees = true;
        AngularTicks = 12;
        RadialTicks = 4;
    }
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotPolarStyle2D
{
    public PlotSrgbColor2D Color;
    public PlotSrgbColor2D MarkerColor;
    public float WidthPx;
    public float MarkerPx;
    private uint _closed;

    public bool Closed { get => _closed != 0; set => _closed = value ? 1u : 0u; }

    public PlotPolarStyle2D() => this = Chart2DNative.DefaultPolarStyle();
}

public enum PlotHistogramNormalization : uint
{
    Count,
    Probability,
    Density,
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotHistogramStyle2D
{
    public PlotSrgbColor2D Fill;
    public PlotSrgbColor2D Outline;
    public float WidthPx;

    public PlotHistogramStyle2D() => this = Chart2DNative.DefaultHistogramStyle();
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct PlotHistogramBin2D
{
    public readonly double Left;
    public readonly double Right;
    public readonly double Height;
    public readonly ulong Count;
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotStemStyle2D
{
    public double Baseline;
    public PlotSrgbColor2D Color;
    public PlotSrgbColor2D MarkerColor;
    public PlotSrgbColor2D BaselineColor;
    public float WidthPx;
    public float MarkerPx;
    public float BaselineWidthPx;

    public PlotStemStyle2D() => this = Chart2DNative.DefaultStemStyle();
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotErrorBarStyle2D
{
    public PlotSrgbColor2D Color;
    public PlotSrgbColor2D MarkerColor;
    public PlotSrgbColor2D LineColor;
    public float WidthPx;
    public float MarkerPx;
    public float CapPx;
    public float LineWidthPx;

    public PlotErrorBarStyle2D() => this = Chart2DNative.DefaultErrorBarStyle();
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotCrossSectionsStyle2D
{
    public float WidthPx;

    public PlotCrossSectionsStyle2D() => this = Chart2DNative.DefaultCrossSectionsStyle();
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotProfileStyle2D
{
    public PlotSrgbColor2D Color;
    private uint _visible;

    public bool Visible { get => _visible != 0; set => _visible = value ? 1u : 0u; }

    public PlotProfileStyle2D(PlotSrgbColor2D color, bool visible = true)
    {
        Color = color;
        _visible = visible ? 1u : 0u;
    }
}

[StructLayout(LayoutKind.Sequential)]
public struct PlotContourStyle2D
{
    public PlotSrgbColor2D Color;
    public float WidthPx;
    public PlotColorMap2D ColorMap;
    private uint _labels;
    public uint Precision;

    public bool Labels { get => _labels != 0; set => _labels = value ? 1u : 0u; }

    public PlotContourStyle2D() => this = Chart2DNative.DefaultContourStyle();
}

/// <summary>
/// A native pixel hit. Polar reports angle and radius. A profile or contour reports
/// its index in Part and its slice coordinate or level in Coordinate. A histogram
/// reports the bin index and its interval [XMin, XMax].
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct PlotScientificHit2D
{
    public readonly nuint Index;
    public readonly nuint Part;
    public readonly double X;
    public readonly double Y;
    public readonly double XMin;
    public readonly double XMax;
    public readonly double YMin;
    public readonly double YMax;
    public readonly double Coordinate;
    public readonly float DistancePx;
    /// <summary>Original histogram bin count, zero for other series.</summary>
    public readonly ulong Count;
}
