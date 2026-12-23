cbuffer Transition : register(b0, space3)
{
    int4 operation_mode_progress_size : packoffset(c0);
};

Texture2D<float4> first : register(t0, space2);
SamplerState _first_sampler : register(s0, space2);
Texture2D<float4> second : register(t1, space2);
SamplerState _second_sampler : register(s1, space2);
Texture2D<float4> matte : register(t2, space2);
SamplerState _matte_sampler : register(s2, space2);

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

void frag_main()
{
    int2 at = int2(gl_FragCoord.xy);
    int4 a = int4(round(first.Load(int3(at, 0)) * 255.0f));
    int4 b = int4(round(second.Load(int3(at, 0)) * 255.0f));
    int mode = operation_mode_progress_size.x;
    int p = operation_mode_progress_size.y;
    int4 result = a;
    if (p == 65536)
    {
        result = b;
    }
    else
    {
        if (p != 0)
        {
            if (mode == 0)
            {
                result = (((a * (65536 - p).xxxx) + (b * p.xxxx)) + int4(32768, 32768, 32768, 32768)) >> int4(16, 16, 16, 16);
            }
            else
            {
                bool chooseSecond;
                if (mode == 5)
                {
                    int3 m = int3(round(matte.Load(int3(at, 0)).xyz * 255.0f));
                    int luma = ((((77 * m.x) + (150 * m.y)) + (29 * m.z)) + 128) >> 8;
                    chooseSecond = (luma * 256) <= p;
                }
                else
                {
                    int _142;
                    if (mode < 3)
                    {
                        _142 = operation_mode_progress_size.z;
                    }
                    else
                    {
                        _142 = operation_mode_progress_size.w;
                    }
                    int extent = _142;
                    int _155;
                    if (mode < 3)
                    {
                        _155 = at.x;
                    }
                    else
                    {
                        _155 = at.y;
                    }
                    int coordinate = _155;
                    if ((mode == 2) || (mode == 4))
                    {
                        coordinate = (extent - 1) - coordinate;
                    }
                    chooseSecond = (coordinate * 65536) < (p * extent);
                }
                if (chooseSecond)
                {
                    result = b;
                }
            }
        }
    }
    pixel = float4(result) / 255.0f.xxxx;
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
