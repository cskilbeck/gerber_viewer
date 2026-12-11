// Stencil circular-arc lens vertex shader (Metal)
// Bindings (vertex stage, 1 uniform + 1 storage buffer):
//   uniform b0   -> [[buffer(0)]]
//   flags_buffer -> [[buffer(1)]]

#include <metal_stdlib>
using namespace metal;

struct Uniforms
{
    float4x4 transform;
    uint draw_flags;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

struct VSInput
{
    float2 position [[attribute(0)]];
    float2 uv [[attribute(1)]];
    uint entity_id [[attribute(2)]];
};

struct VSOutput
{
    float4 pos [[position]];
    float2 v_uv [[sample_perspective]];
};

vertex VSOutput main0(
    VSInput in [[stage_in]],
    constant Uniforms& u [[buffer(0)]],
    const device uint* flags_buffer [[buffer(1)]])
{
    VSOutput out;
    out.v_uv = in.uv;
    if (u.draw_flags != 0u && (flags_buffer[in.entity_id] & u.draw_flags) == 0u) {
        out.pos = float4(0.0, 0.0, 0.0, 0.0);
    } else {
        out.pos = u.transform * float4(in.position, 0.0, 1.0);
    }
    return out;
}
