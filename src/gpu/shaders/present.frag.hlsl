cbuffer Scale : register(b0, space3)
{
    int4 scale_step : packoffset(c0);
    int4 scale_bounds : packoffset(c1);
};

Texture2D<float4> image : register(t0, space2);
SamplerState _image_sampler : register(s0, space2);

static float4 gl_FragCoord;
static float4 pixel;
static float2 uv;

struct SPIRV_Cross_Input
{
    float2 uv : TEXCOORD0;
    float4 gl_FragCoord : SV_Position;
};

struct SPIRV_Cross_Output
{
    float4 pixel : SV_Target0;
};

uint2 spvTextureSize(Texture2D<float4> Tex, uint Level, out uint Param)
{
    uint2 ret;
    Tex.GetDimensions(Level, ret.x, ret.y, Param);
    return ret;
}

void frag_main()
{
    if (scale_step.z != 0)
    {
        uint _31_dummy_parameter;
        int2 extent = int2(spvTextureSize(image, uint(0), _31_dummy_parameter));
        int2 _point = int2(gl_FragCoord.xy) - scale_bounds.xy;
        int2 fixed_point = (((scale_step.xy + int2(1, 1)) / int2(2, 2)) - int2(32768, 32768)) + (_point * scale_step.xy);
        fixed_point = clamp(fixed_point, int2(0, 0), (extent - int2(1, 1)) * int2(65536, 65536));
        int2 low = fixed_point >> int2(16, 16);
        int2 high = min((low + int2(1, 1)), (extent - int2(1, 1)));
        uint2 weight = uint2((fixed_point >> int2(9, 9)) & int2(127, 127));
        uint4 a = uint4((image.Load(int3(low, 0)) * 255.0f) + 0.5f.xxxx);
        uint4 b = uint4((image.Load(int3(int2(low.x, high.y), 0)) * 255.0f) + 0.5f.xxxx);
        uint4 c = uint4((image.Load(int3(int2(high.x, low.y), 0)) * 255.0f) + 0.5f.xxxx);
        uint4 d = uint4((image.Load(int3(high, 0)) * 255.0f) + 0.5f.xxxx);
        uint4 left = ((a * (128u - weight.y).xxxx) + (b * weight.y.xxxx)) >> uint4(int4(7, 7, 7, 7));
        uint4 right = ((c * (128u - weight.y).xxxx) + (d * weight.y.xxxx)) >> uint4(int4(7, 7, 7, 7));
        pixel = float4(((left * (128u - weight.x).xxxx) + (right * weight.x.xxxx)) >> uint4(int4(7, 7, 7, 7))) / 255.0f.xxxx;
        return;
    }
    int2 source = ((scale_step.xy / int2(2, 2)) + (int2(gl_FragCoord.xy) * scale_step.xy)) >> int2(16, 16);
    pixel = image.Load(int3(source, 0));
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    gl_FragCoord = stage_input.gl_FragCoord;
    gl_FragCoord.w = 1.0 / gl_FragCoord.w;
    uv = stage_input.uv;
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.pixel = pixel;
    return stage_output;
}
