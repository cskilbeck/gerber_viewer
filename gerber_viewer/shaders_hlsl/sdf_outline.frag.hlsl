// Analytic SDF outline fragment shader - smoothstep anti-aliased outlines at constant pixel width

struct PSInput
{
    float4 pos : SV_Position;
    float2 v_world : TEXCOORD0;
    nointerpolation float4 v_p01 : TEXCOORD1;
    nointerpolation float4 v_params : TEXCOORD2;
    nointerpolation uint v_type : TEXCOORD3;
    nointerpolation float4 v_color : TEXCOORD4;
    nointerpolation float2 v_ppwu_ht : TEXCOORD5;
};

float eval_sdf(float2 p, float4 p01, float4 params, uint type)
{
    if (type == 0u) {
        return length(p - p01.xy) - params.x;
    } else if (type == 1u) {
        float2 pa = p - p01.xy;
        float2 ba = p01.zw - p01.xy;
        float denom = dot(ba, ba);
        float h = (denom > 0.0) ? saturate(dot(pa, ba) / denom) : 0.0;
        return length(pa - ba * h) - params.x;
    } else if (type == 2u) {
        float2 rel = p - p01.xy;
        float2 m = p01.zw;
        float2 t = float2(-m.y, m.x);
        float2 q = float2(dot(rel, m), abs(dot(rel, t)));
        float R = params.x;
        float2 sc = params.zw;
        float d = (q.x * sc.y > q.y * sc.x) ? abs(length(q) - R) : length(q - R * sc);
        return d - params.y;
    } else {
        float dist = length(p - p01.xy);
        return max(dist - params.x, params.y - dist);
    }
}

float4 main(PSInput input) : SV_Target
{
    float sd = eval_sdf(input.v_world, input.v_p01, input.v_params, input.v_type);
    float dist_px = abs(sd) * input.v_ppwu_ht.x;
    float half_thick = input.v_ppwu_ht.y;
    float alpha = 1.0 - smoothstep(half_thick - 1.0, half_thick + 1.0, dist_px);
    if (alpha <= 0.0) {
        discard;
    }
    return float4(input.v_color.rgb * alpha, alpha);
}
