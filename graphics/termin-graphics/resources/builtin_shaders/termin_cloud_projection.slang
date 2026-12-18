// Parallel projection onto an XY square on the side opposite the sun.
// Each of the 4x4 atlas tiles stores the remaining optical depth at one Z.
public struct CloudProjection {
    public float2 origin;
    public float size_m, resolution;
    public float2 slope;
    public float start_z, end_z;
    public int sun, steps;
    public float2 padding;
};

public static const float CLOUD_TILES = 4.0;
public static const float CLOUD_LAST_SLICE = CLOUD_TILES * CLOUD_TILES - 1.0;
