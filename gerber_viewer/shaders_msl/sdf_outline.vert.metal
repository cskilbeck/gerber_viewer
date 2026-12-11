// Analytic SDF outline vertex shader (Metal)
// Bindings (vertex stage, 1 uniform + 2 storage buffers):
//   uniform b0   -> [[buffer(0)]]
//   prim_buffer  -> [[buffer(1)]]
//   flags_buffer -> [[buffer(2)]]

#include <metal_stdlib>
using namespace metal;

struct Uniforms
{
    float4x4 transform;
    float ppwu;
    float thickness_px;
    uint first_instance;
    uint wireframe_mode;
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

struct VSInput
{
    float2 position [[attribute(0)]];
};

struct VSOutput
{
    float4 pos [[position]];
    float2 v_world;
    float4 v_p01 [[flat]];
    float4 v_params [[flat]];
    uint v_type [[flat]];
    float4 v_color [[flat]];
    float2 v_ppwu_ht [[flat]];
};

vertex VSOutput main0(
    VSInput in [[stage_in]],
    uint instance_id [[instance_id]],
    constant Uniforms& u [[buffer(0)]],
    const device SdfPrimitive* prim_buffer [[buffer(1)]],
    const device uint* flags_buffer [[buffer(2)]])
{
    VSOutput out;
    out.v_world = float2(0.0, 0.0);
    out.v_p01 = float4(0.0);
    out.v_params = float4(0.0);
    out.v_type = 0u;
    out.v_color = float4(0.0);
    out.v_ppwu_ht = float2(u.ppwu, u.thickness_px * 0.5);

    SdfPrimitive inst = prim_buffer[u.first_instance + instance_id];

    if (u.wireframe_mode != 0u) {
        out.v_color = float4(1.0, 0.0, 0.0, 1.0);
    } else {
        uint flags = flags_buffer[inst.entity_id];
        if ((flags & (u.red_flag | u.green_flag | u.blue_flag)) == 0u) {
            out.pos = float4(0.0, 0.0, 0.0, 0.0);
            return out;
        }
        out.v_color = float4(
            (flags & u.red_flag) != 0u ? 1.0 : 0.0,
            (flags & u.green_flag) != 0u ? 1.0 : 0.0,
            (flags & u.blue_flag) != 0u ? 1.0 : 0.0,
            1.0);
    }

    float safe_ppwu = max(u.ppwu, 1e-6f);
    float world_pad = (u.thickness_px * 0.5 + 2.0) / safe_ppwu;

    float2 world_pos = float2(0.0, 0.0);
    if (inst.type == 0u || inst.type == 3u) {
        float r = inst.param0 + world_pad;
        world_pos = inst.p0 + in.position * (2.0 * r);
    } else if (inst.type == 1u) {
        float2 d = inst.p1 - inst.p0;
        float len = length(d);
        float2 axis = (len > 1e-7) ? (d / len) : float2(1.0, 0.0);
        float2 perp = float2(-axis.y, axis.x);
        float r = inst.param0 + world_pad;
        float2 mid = (inst.p0 + inst.p1) * 0.5;
        world_pos = mid + axis * (in.position.x * (len + 2.0 * r)) + perp * (in.position.y * (2.0 * r));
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
        float2 local_pt = float2(mid_x + in.position.x * size_x, in.position.y * (2.0 * half_y));
        world_pos = inst.p0 + m * local_pt.x + t * local_pt.y;
    }

    out.pos = u.transform * float4(world_pos, 0.0, 1.0);
    out.v_world = world_pos;
    out.v_p01 = float4(inst.p0, inst.p1);
    out.v_params = float4(inst.param0, inst.param1, inst.param2, inst.param3);
    out.v_type = inst.type;
    return out;
}
