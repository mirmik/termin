#include "termin_color_grading.slang"

[[TerminScope("transient")]] Sampler2D u_input;

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    return grade_scene(u_input.Sample(uv));
}
