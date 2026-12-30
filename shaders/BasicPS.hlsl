cbuffer TransformBuffer : register(b0)
{
    float4x4 worldViewProj;
    float4 materialFlags;
    float4 tint;
};

Texture2D diffuseTexture : register(t0);
SamplerState diffuseSampler : register(s0);

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
};

float4 main(PS_INPUT input) : SV_TARGET
{
    if (materialFlags.x > 0.5f)
        return diffuseTexture.Sample(diffuseSampler, input.uv) * input.color * tint;

    return input.color * tint;
}
