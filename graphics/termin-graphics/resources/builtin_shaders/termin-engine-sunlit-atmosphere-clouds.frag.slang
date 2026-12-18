#define TERMIN_CLOUD_SHADOW 1
#include "termin_sunlit_atmosphere.slang"

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    return sunlit_atmosphere(uv);
}
