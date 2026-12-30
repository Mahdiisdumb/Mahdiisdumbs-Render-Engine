cbuffer TransformBuffer : register(b0)
{
    float4x4 worldViewProj;
    float4 materialFlags;
    float4 tint;
};

struct VS_INPUT
{
    float3 position : POSITION;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
};

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
};

PS_INPUT main(VS_INPUT input)
{
    PS_INPUT output;
    output.position = mul(float4(input.position, 1.0f), worldViewProj);
    output.color = input.color;
    output.uv = input.uv;
    return output;
}
