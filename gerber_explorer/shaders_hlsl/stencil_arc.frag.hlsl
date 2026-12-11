// Stencil circular-arc lens fragment shader (per-sample exact circle membership)

struct PSInput
{
    float4 pos : SV_Position;
    sample float2 v_uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    if (dot(input.v_uv, input.v_uv) > 1.0) {
        discard;
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}
