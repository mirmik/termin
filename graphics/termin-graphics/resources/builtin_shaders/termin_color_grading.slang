// Both the desktop and XR variants operate in linear RGB. Output encoding
// belongs to the window sink, after the HUD has been composed.
import termin_prelude;

struct ColorGradingParams {
    float4 exposure_balance;
    float contrast;
    float saturation;
    int method;
    float lut_weight;
    float4 lift;
    float4 inverse_gamma;
    float4 gain;
    int4 cube; // edge, tiles per row, padding
};

[[TerminScope("pass")]] ConstantBuffer<ColorGradingParams> u_params;
[[TerminScope("transient")]] TerminTexel2D u_lut;

float3 grade_slice(int2 lo, int2 hi, float2 w, int b) {
    int2 base = int2(b % u_params.cube.y, b / u_params.cube.y) * u_params.cube.x;
    // Keep interpolation weights in float. Hardware bilinear sampling can
    // quantize the fractional coordinate even on an identity cube.
    float3 c00 = u_lut.Load(int3(base + lo, 0)).rgb;
    float3 c10 = u_lut.Load(int3(base + int2(hi.x, lo.y), 0)).rgb;
    float3 c01 = u_lut.Load(int3(base + int2(lo.x, hi.y), 0)).rgb;
    float3 c11 = u_lut.Load(int3(base + hi, 0)).rgb;
    return lerp(lerp(c00, c10, w.x), lerp(c01, c11, w.x), w.y);
}

float grade_channel(float x, float inverse_gamma) {
    return inverse_gamma == 1.0 ? x : pow(max(0.0, x), inverse_gamma);
}

float4 grade_scene(float4 scene) {
    float3 c = scene.rgb * u_params.exposure_balance.rgb;
    if (u_params.contrast != 1.0)
        c = (c - 0.18) * u_params.contrast + 0.18;
    if (u_params.saturation != 1.0) {
        float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
        c = lerp(float3(luma), c, u_params.saturation);
    }
    c += u_params.lift.rgb;
    c = float3(grade_channel(c.r, u_params.inverse_gamma.r),
               grade_channel(c.g, u_params.inverse_gamma.g),
               grade_channel(c.b, u_params.inverse_gamma.b)) * u_params.gain.rgb;

    if (u_params.method == 0) {
        c = max(c, 0.0);
        c = saturate((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14));
    } else if (u_params.method == 1) {
        c = max(c, 0.0);
        c = c / (1.0 + c);
    }

    if (u_params.lut_weight > 0.0) {
        float3 bounded = saturate(c);
        float3 pos = bounded * (u_params.cube.x - 1.0);
        int3 lo = int3(floor(pos));
        int3 hi = int3(ceil(pos));
        float3 low = grade_slice(lo.xy, hi.xy, frac(pos.xy), lo.z);
        float3 high = grade_slice(lo.xy, hi.xy, frac(pos.xy), hi.z);
        // Extend boundary offsets instead of clipping out-of-domain HDR.
        c += u_params.lut_weight * (lerp(low, high, frac(pos.b)) - bounded);
    }
    return float4(c, scene.a);
}
