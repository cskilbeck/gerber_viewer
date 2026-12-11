// Analytic SDF primitive vertex shader (circles, capsules, circular arc strokes, rings)
// Handles both layer fill (draw_flags == 0) and selection fill (draw_flags != 0)

cbuffer Uniforms : register(b0, space1)
{
    float4x4 transform;
    float world_pad;
    uint first_instance;
    uint draw_flags;     // 0 = layer fill, >0 = selection fill mask
    uint invert_layer;   // used when draw_flags == 0
    uint red_flag;       // used when draw_flags != 0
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
    uint type;           // 0 = circle, 1 = capsule, 2 = arc_stroke, 3 = ring
    uint is_clear;
    uint _pad;
};

StructuredBuffer<SdfPrimitive> prim_buffer : register(t0, space0);
StructuredBuffer<uint> flags_buffer : register(t1, space0);

struct VSInput
{
    float2 position : TEXCOORD0;    // Unit quad (-0.5 to 0.5)
    uint instance_id : SV_InstanceID;
};

struct VSOutput
{
    float4 pos : SV_Position;
    sample float2 v_world : TEXCOORD0;
    nointerpolation float4 v_p01 : TEXCOORD1;
    nointerpolation float4 v_params : TEXCOORD2;
    nointerpolation uint v_type : TEXCOORD3;
    nointerpolation float4 v_color : TEXCOORD4;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.v_world = float2(0.0, 0.0);
    output.v_p01 = float4(0.0, 0.0, 0.0, 0.0);
    output.v_params = float4(0.0, 0.0, 0.0, 0.0);
    output.v_type = 0u;
    output.v_color = float4(0.0, 0.0, 0.0, 0.0);

    SdfPrimitive inst = prim_buffer[first_instance + input.instance_id];

    if (draw_flags != 0u) {
        uint flags = flags_buffer[inst.entity_id];
        if ((flags & draw_flags) == 0u) {
            output.pos = float4(0.0, 0.0, 0.0, 0.0);
            return output;
        }
        output.v_color = float4(
            (flags & red_flag) != 0u ? 1.0 : 0.0,
            (flags & green_flag) != 0u ? 1.0 : 0.0,
            (flags & blue_flag) != 0u ? 1.0 : 0.0,
            1.0);
    } else {
        bool eff_clear = (inst.is_clear != 0u) != (invert_layer != 0u);
        output.v_color = eff_clear ? float4(0.0, 1.0, 0.0, 1.0) : float4(1.0, 0.0, 0.0, 1.0);
    }

    float2 world_pos = float2(0.0, 0.0);

    if (inst.type == 0u || inst.type == 3u) {
        // Circle or Ring: AABB around p0 with radius param0
        float r = inst.param0 + world_pad;
        world_pos = inst.p0 + input.position * (2.0 * r);
    } else if (inst.type == 1u) {
        // Capsule: tight OBB aligned along p0 -> p1
        float2 d = inst.p1 - inst.p0;
        float len = length(d);
        float2 axis = (len > 1e-7) ? (d / len) : float2(1.0, 0.0);
        float2 perp = float2(-axis.y, axis.x);
        float r = inst.param0 + world_pad;
        float2 mid = (inst.p0 + inst.p1) * 0.5;
        world_pos = mid + axis * (input.position.x * (len + 2.0 * r)) + perp * (input.position.y * (2.0 * r));
    } else {
        // Arc stroke: tight OBB aligned along bisector p1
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
