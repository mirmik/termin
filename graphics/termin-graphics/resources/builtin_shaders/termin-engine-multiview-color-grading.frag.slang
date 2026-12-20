#include "termin_color_grading.slang"

[[TerminScope("transient")]] Sampler2DArray u_input;

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0
#if TERMIN_SHADER_TARGET_VULKAN
    , uint view_id : SV_ViewID
#endif
) : SV_Target0 {
#if !TERMIN_SHADER_TARGET_VULKAN
    const uint view_id = 0;
#endif
    return grade_scene(u_input.Sample(float3(uv, float(min(view_id, 1u)))));
}
