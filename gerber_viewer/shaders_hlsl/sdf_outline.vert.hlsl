// Analytic SDF outline vertex shader (selection/hover/active outlines + wireframe mode)

cbuffer Uniforms : register(b0, space1)
{
    float4x4 transform;
    float ppwu;             // pixels per world unit
    float thickness_px;     // outline thickness in physical pixels
    uint first_instance;
    uint wireframe_mode;    // 0 = selection filter by flags, 1 = draw all primitives in red
    uint red_flag;
    uint green_flag;
    uint blue_flag;
    uint _pad0;
};

struct SdfPrimitive
{
    float2 p0;
    float2 p1;
    float param0;
    float param1;
    float param2;
    float param3;
    uint entity_id;
    uint type;
    uint is_clear;
    uint _pad;
};

StructuredBuffer<SdfPrimitive> prim_buffer : register(t0, space0);
StructuredBuffer<uint> flags_buffer : register(t1, space0);

struct VSInput
{
    float2 position : TEXCOORD0;
    uint instance_id : SV_InstanceID;
};

struct VSOutput
{
    float4 pos : SV_Position;
    float2 v_world : TEXCOORD0;
    nointerpolation float4 v_p01 : TEXCOORD1;
    nointerpolation float4 v_params : TEXCOORD2;
    nointerpolation uint v_type : TEXCOORD3;
    nointerpolation float4 v_color : TEXCOORD4;
    nointerpolation float2 v_ppwu_ht : TEXCOORD5;    // (ppwu, thickness_px * 0.5)
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.v_world = float2(0.0, 0.0);
    output.v_p01 = float4(0.0, 0.0, 0.0, 0.0);
    output.v_params = float4(0.0, 0.0, 0.0, 0.0);
    output.v_type = 0u;
    output.v_color = float4(0.0, 0.0, 0.0, 0.0);
    output.v_ppwu_ht = float2(ppwu, thickness_px * 0.5);

    SdfPrimitive inst = prim_buffer[first_instance + input.instance_id];

    if (wireframe_mode != 0u) {
        output.v_color = float4(1.0, 0.0, 0.0, 1.0);
    } else {
        uint flags = flags_buffer[inst.entity_id];
        if ((flags & (red_flag | green_flag | blue_flag)) == 0u) {
            output.pos = float4(0.0, 0.0, 0.0, 0.0);
            return output;
        }
        output.v_color = float4(
            (flags & red_flag) != 0u ? 1.0 : 0.0,
            (flags & green_flag) != 0u ? 1.0 : 0.0,
            (flags & blue_flag) != 0u ? 1.0 : 0.0,
            1.0);
    }

    float safe_ppwu = max(ppwu, 1e-6);
    float world_pad = (thickness_px * 0.5 + 2.0) / safe_ppwu;

    float2 world_pos = float2(0.0, 0.0);
    if (inst.type == 0u || inst.type == 3u) {
        float r = inst.param0 + world_pad;
        world_pos = inst.p0 + input.position * (2.0 * r);
    } else if (inst.type == 1u) {
        float2 d = inst.p1 - inst.p0;
        float len = length(d);
        float2 axis = (len > 1e-7) ? (d / len) : float2(1.0, 0.0);
        float2 perp = float2(-axis.y, axis.x);
        float r = inst.param0 + world_pad;
        float2 mid = (inst.p0 + inst.p1) * 0.5;
        world_pos = mid + axis * (input.position.x * (len + 2.0 * r)) + perp * (input.position.y * (2.0 * r));
    } else {
        float2 m = inst.p1;
        float2 t = float2(-m.y, m.x);
        float R = inst.param0;
        float hw = inst.param1 + world_pad;
        float cos_half = inst.param2;
        float sin_half = inst.param3;
        float min_x = R * cos_half - hw;
        float max_x = R + hw;
        float half_y = ((cos_half < 0.0) ? R : (R * sin_half)) + hw;
        float mid_x = 0.5 * (min_x + max_x);
        float size_x = max_x - min_x;
        float2 local_pt = float2(mid_x + input.position.x * size_x, input.position.y * (2.0 * half_y));
        world_pos = inst.p0 + m * local_pt.x + t * local_pt.y;
    }

    output.pos = mul(transform, float4(world_pos, 0.0, 1.0));
    output.v_world = world_pos;
    output.v_p01 = float4(inst.p0, inst.p1);
    output.v_params = float4(inst.param0, inst.param1, inst.param2, inst.param3);
    output.v_type = inst.type;
    return output;
}
