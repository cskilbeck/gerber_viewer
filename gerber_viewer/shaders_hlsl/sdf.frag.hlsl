// Analytic SDF primitive fragment shader (per-sample evaluated for hardware MSAA)

struct PSInput
{
    float4 pos : SV_Position;
    sample float2 v_world : TEXCOORD0;
    nointerpolation float4 v_p01 : TEXCOORD1;
    nointerpolation float4 v_params : TEXCOORD2;
    nointerpolation uint v_type : TEXCOORD3;
    nointerpolation float4 v_color : TEXCOORD4;
};

float eval_sdf(float2 p, float4 p01, float4 params, uint type)
{
    if (type == 0u) {
        // Circle: p0 = center, param0 = radius
        return length(p - p01.xy) - params.x;
    } else if (type == 1u) {
        // Capsule: p0 = start, p1 = end, param0 = radius
        float2 pa = p - p01.xy;
        float2 ba = p01.zw - p01.xy;
        float denom = dot(ba, ba);
        float h = (denom > 0.0) ? saturate(dot(pa, ba) / denom) : 0.0;
        return length(pa - ba * h) - params.x;
    } else if (type == 2u) {
        // Arc stroke: p0 = center, p1 = bisector unit vec, param0 = R, param1 = half_width, param2 = cos(half), param3 = sin(half)
        float2 rel = p - p01.xy;
        float2 m = p01.zw;
        float2 t = float2(-m.y, m.x);
        float2 q = float2(dot(rel, m), abs(dot(rel, t)));
        float R = params.x;
        float2 sc = params.zw;
        float d = (q.x * sc.y > q.y * sc.x) ? abs(length(q) - R) : length(q - R * sc);
        return d - params.y;
    } else {
        // Ring: p0 = center, param0 = outer_radius, param1 = inner_radius
        float dist = length(p - p01.xy);
        return max(dist - params.x, params.y - dist);
    }
}

float4 main(PSInput input) : SV_Target
{
    float sd = eval_sdf(input.v_world, input.v_p01, input.v_params, input.v_type);
    if (sd > 0.0) {
        discard;
    }
    return input.v_color;
}
