// Stencil circular-arc lens fragment shader (Metal, per-sample for MSAA)

#include <metal_stdlib>
using namespace metal;

struct PSInput
{
    float4 pos [[position]];
    float2 v_uv [[sample_perspective]];
};

fragment float4 main0(PSInput in [[stage_in]])
{
    if (dot(in.v_uv, in.v_uv) > 1.0) {
        discard_fragment();
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}
