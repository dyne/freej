cbuffer Modulation : register(b0, space3)
{
    float4 modulation_color : packoffset(c0);
};

Texture2D<float4> image : register(t0, space2);
SamplerState _image_sampler : register(s0, space2);

static float4 pixel;
static float2 uv;

struct SPIRV_Cross_Input
{
    float2 uv : TEXCOORD0;
};

struct SPIRV_Cross_Output
{
    float4 pixel : SV_Target0;
};

void frag_main()
{
    pixel = image.Sample(_image_sampler, uv) * modulation_color;
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    uv = stage_input.uv;
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.pixel = pixel;
    return stage_output;
}
