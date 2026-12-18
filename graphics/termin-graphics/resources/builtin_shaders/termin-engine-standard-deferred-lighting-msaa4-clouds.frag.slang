#define TERMIN_CLOUD_SHADOW 1
#include "termin_standard_deferred_lighting_msaa4.slang"

[shader("fragment")]
float4 fs_main(FragmentInput input) : SV_Target0 {
    // Slang requires the varying reference to remain in the entry point.
    int index = int(input.sample_index);
    return standard_deferred_lighting_msaa4(EvaluateAttributeAtSample(input.uv, index), index);
}
