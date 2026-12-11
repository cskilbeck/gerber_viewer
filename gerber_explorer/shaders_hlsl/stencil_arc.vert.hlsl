// Stencil circular-arc lens vertex shader (Phase 3 resolution-independent regions)

cbuffer Uniforms : register(b0, space1)
{
    float4x4 transform;
    uint draw_flags;    // 0 = draw unconditionally, >0 = filter by flags_buffer[entity_id]
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

StructuredBuffer<uint> flags_buffer : register(t0, space0);

struct VSInput
{
    float2 position : TEXCOORD0;
    float2 uv : TEXCOORD1;
    uint entity_id : TEXCOORD2;
};

struct VSOutput
{
    float4 pos : SV_Position;
    sample float2 v_uv : TEXCOORD0;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.v_uv = input.uv;
    if (draw_flags != 0u && (flags_buffer[input.entity_id] & draw_flags) == 0u) {
        output.pos = float4(0.0, 0.0, 0.0, 0.0);
    } else {
        output.pos = mul(transform, float4(input.position, 0.0, 1.0));
    }
    return output;
}
