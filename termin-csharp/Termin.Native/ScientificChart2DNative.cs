using System;
using System.Runtime.InteropServices;
using static Termin.Native.ScientificData;

namespace Termin.Native;

// tcplot/scientific_series2d.h. All input spans borrow their memory for one native call.
internal static unsafe partial class Chart2DNative
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct Values
    {
        internal double* Data;
        internal nuint Count;

        internal Values(double* data, double[]? values)
        {
            Data = data;
            Count = (nuint)(values?.Length ?? 0);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct StemData
    {
        internal double* X;
        internal double* Y;
        internal nuint Count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct PolarData
    {
        internal StemData Samples;
        internal uint Degrees;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct HistogramData
    {
        internal Values Samples;
        internal Values Edges;
        internal ulong* Counts;
        internal nuint Count;
        internal nuint Bins;
        internal double Min;
        internal double Max;
        internal uint UseRange;
        internal PlotHistogramNormalization Normalization;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct ErrorBarData
    {
        internal StemData Samples;
        internal Values XMinus;
        internal Values XPlus;
        internal Values YMinus;
        internal Values YPlus;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct CrossSectionsData
    {
        internal Grid Grid;
        internal Selection Selection;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct ContourData
    {
        internal Grid Grid;
        internal Values Levels;
        internal nuint LevelCount;
    }

    [DllImport(Dll, EntryPoint = "tc_plot_polar_default_style2d")]
    internal static extern PlotPolarStyle2D DefaultPolarStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_polar")]
    internal static extern ChartSeriesHandle2D AddPolar(
        IntPtr chart, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool legend, in PolarData data, in PlotPolarStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_polar_set_data")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetPolarData(
        IntPtr chart, ChartSeriesHandle2D series, in PolarData data);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_polar_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetPolarStyle(
        IntPtr chart, ChartSeriesHandle2D series, in PlotPolarStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_polar_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetPolarStyle(
        IntPtr chart, ChartSeriesHandle2D series, out PlotPolarStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_plot_histogram_default_style2d")]
    internal static extern PlotHistogramStyle2D DefaultHistogramStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_histogram")]
    internal static extern ChartSeriesHandle2D AddHistogram(
        IntPtr chart, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool legend, in HistogramData data, in PlotHistogramStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_histogram_set_data")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetHistogramData(
        IntPtr chart, ChartSeriesHandle2D series, in HistogramData data);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_histogram_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetHistogramStyle(
        IntPtr chart, ChartSeriesHandle2D series, in PlotHistogramStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_histogram_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetHistogramStyle(
        IntPtr chart, ChartSeriesHandle2D series, out PlotHistogramStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_plot_stem_default_style2d")]
    internal static extern PlotStemStyle2D DefaultStemStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_stem")]
    internal static extern ChartSeriesHandle2D AddStem(
        IntPtr chart, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool legend, in StemData data, in PlotStemStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_stem_set_data")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetStemData(
        IntPtr chart, ChartSeriesHandle2D series, in StemData data);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_stem_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetStemStyle(
        IntPtr chart, ChartSeriesHandle2D series, in PlotStemStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_stem_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetStemStyle(
        IntPtr chart, ChartSeriesHandle2D series, out PlotStemStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_plot_errorbar_default_style2d")]
    internal static extern PlotErrorBarStyle2D DefaultErrorBarStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_errorbar")]
    internal static extern ChartSeriesHandle2D AddErrorBar(
        IntPtr chart, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool legend, in ErrorBarData data, in PlotErrorBarStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_errorbar_set_data")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetErrorBarData(
        IntPtr chart, ChartSeriesHandle2D series, in ErrorBarData data);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_errorbar_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetErrorBarStyle(
        IntPtr chart, ChartSeriesHandle2D series, in PlotErrorBarStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_errorbar_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetErrorBarStyle(
        IntPtr chart, ChartSeriesHandle2D series, out PlotErrorBarStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_plot_cross_sections_default_style2d")]
    internal static extern PlotCrossSectionsStyle2D DefaultCrossSectionsStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_cross_sections")]
    internal static extern ChartSeriesHandle2D AddCrossSections(
        IntPtr chart, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool legend, in CrossSectionsData data, in PlotCrossSectionsStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_cross_sections_set_data")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetCrossSectionsData(
        IntPtr chart, ChartSeriesHandle2D series, in CrossSectionsData data);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_cross_sections_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetCrossSectionsStyle(
        IntPtr chart, ChartSeriesHandle2D series, in PlotCrossSectionsStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_cross_sections_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetCrossSectionsStyle(
        IntPtr chart, ChartSeriesHandle2D series, out PlotCrossSectionsStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_plot_contour_default_style2d")]
    internal static extern PlotContourStyle2D DefaultContourStyle();

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_add_contour")]
    internal static extern ChartSeriesHandle2D AddContour(
        IntPtr chart, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.I1)] bool legend, in ContourData data, in PlotContourStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_contour_set_data")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetContourData(
        IntPtr chart, ChartSeriesHandle2D series, in ContourData data);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_contour_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetContourStyle(
        IntPtr chart, ChartSeriesHandle2D series, in PlotContourStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_contour_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetContourStyle(
        IntPtr chart, ChartSeriesHandle2D series, out PlotContourStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_set_polar_axes")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetPolarAxes(IntPtr chart, in PlotPolarAxes2D axes);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_get_polar_axes")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetPolarAxes(IntPtr chart, out PlotPolarAxes2D axes);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_scientific_nearest")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool ScientificNearest(
        IntPtr chart, ChartSeriesHandle2D series, float x, float y, float maxDistancePx,
        out PlotScientificHit2D hit);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_histogram_bins")]
    internal static extern nuint HistogramBins(
        IntPtr chart, ChartSeriesHandle2D series, [Out] PlotHistogramBin2D[]? bins, nuint capacity);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_contour_levels")]
    internal static extern nuint ContourLevels(
        IntPtr chart, ChartSeriesHandle2D series, [Out] double[]? levels, nuint capacity);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_profile_count")]
    internal static extern nuint ProfileCount(IntPtr chart, ChartSeriesHandle2D series);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_profile_copy")]
    internal static extern nuint ProfileCopy(IntPtr chart, ChartSeriesHandle2D series, nuint index,
        out double coordinate, [Out] double[]? x, [Out] double[]? y, nuint capacity);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_profile_name_copy")]
    internal static extern nuint ProfileNameCopy(IntPtr chart, ChartSeriesHandle2D series,
        nuint index, [Out] byte[]? name, nuint capacity);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_profile_get_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool GetProfileStyle(
        IntPtr chart, ChartSeriesHandle2D series, nuint index, out PlotProfileStyle2D style);

    [DllImport(Dll, EntryPoint = "tc_retained_chart2d_profile_set_style")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern bool SetProfileStyle(IntPtr chart, ChartSeriesHandle2D series, nuint index,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? name, PlotProfileStyle2D* style);
}
