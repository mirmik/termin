@program LayerCoverage
@language slang

@phase transparent
@glDepthTest true
@glDepthMask false
@glBlend true
@glCull true

@stage vertex
import termin_prelude;

struct VertexInput {
    float3 position : POSITION;
};

[shader("vertex")]
float4 main(VertexInput input) : SV_Position {
    float4 world = mul(u_model, float4(input.position, 1.0));
    return termin_to_native_clip(mul(u_projection, mul(u_view, world)));
}
@endstage

@stage fragment
[shader("fragment")]
float4 main() : SV_Target0 {
    // Each front-facing plate contributes the same tint through alpha blending.
    return float4(0.10, 0.72, 0.96, 0.065);
}
@endstage
