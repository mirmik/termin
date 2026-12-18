#define TERMIN_CLOUD_SHADOW 1
#include "termin_standard_deferred_lighting.slang"

[shader("fragment")]
float4 fs_main(FragmentInput input) : SV_Target0 {
    return standard_deferred_lighting(input);
}
