@program SolidPBR
@language slang

// Linear PBR factors only. The pass supplies the vertex transform and
// optionally interpolates the mesh's independent colour attribute.
@phases opaque, transparent

@settings transparent
@glDepthMask false
@glBlend true
@glCull true
@endsettings

@property SrgbColor u_color = SrgbColor(1.0, 1.0, 1.0, 1.0)
@property Float u_metallic = 0.0 range(0.0, 1.0)
@property Float u_roughness = 0.5 range(0.0, 1.0)
@property SrgbColor u_emission_color = SrgbColor(0.0, 0.0, 0.0, 1.0)
@property Float u_emission_intensity = 0.0 range(0.0, 100.0)

@surface contract=termin.surface.standard-pbr version=1 type=TerminStandardSurfaceV1 entry=evaluate_standard_surface
@surfaceInput world_pos float3
@surfaceInput normal_world float3

@stage vertex
import termin_prelude;
import termin_vertex_transform;

struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
};

[shader("vertex")]
VertexOutput main(VertexInput input) {
    TerminWorldPositionNormal world = termin_static_world_position_normal(input.position, input.normal, u_model);
    VertexOutput output;
    output.world_pos = world.position;
    output.normal_world = world.normal;
    output.position = termin_to_native_clip(mul(u_projection, mul(u_view, float4(world.position, 1.0))));
    return output;
}
@endstage

@stage fragment
struct FragmentInput {
    float4 screen_pos : SV_Position;
    bool front_face : SV_IsFrontFace;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
};

TerminStandardSurfaceV1 evaluate_standard_surface(FragmentInput input) {
    TerminStandardSurfaceV1 surface;
    surface.normal_world = normalize(input.normal_world) * (input.front_face ? 1.0 : -1.0);
    surface.base_color = material.u_color.rgb;
    surface.metallic = saturate(material.u_metallic);
    surface.perceptual_roughness = max(saturate(material.u_roughness), 0.04);
    surface.occlusion = 1.0;
    surface.emission = material.u_emission_color.rgb * material.u_emission_intensity;
    surface.opacity = saturate(material.u_color.a);
    return surface;
}
@endstage

@phase shadow
@priority 0
@glDepthTest true
@glDepthMask true
@glCull true

@stage vertex
import termin_prelude;

struct ShadowVertexInput {
    float3 position : POSITION;
};

struct ShadowVertexOutput {
    float4 position : SV_Position;
};

[shader("vertex")]
ShadowVertexOutput main(ShadowVertexInput input) {
    ShadowVertexOutput output;
    float4 world = mul(u_model, float4(input.position, 1.0));
    output.position = termin_to_native_clip(mul(u_projection, mul(u_view, world)));
    return output;
}
@endstage

@stage fragment
struct ShadowFragmentInput {
    float4 position : SV_Position;
};

struct ShadowFragmentOutput {
    float4 color : SV_Target0;
};

[shader("fragment")]
ShadowFragmentOutput main(ShadowFragmentInput input) {
    ShadowFragmentOutput output;
    output.color = float4(input.position.z, 0.0, 0.0, 1.0);
    return output;
}
@endstage

@endphase
