cbuffer Blur : register(b0, space3)
{
    int4 operation_axis_radius_size : packoffset(c0);
    int4 operation_weights[3] : packoffset(c1);
};

Texture2D<float4> source : register(t0, space2);
SamplerState _source_sampler : register(s0, space2);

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
    int4 p = operation_axis_radius_size;
    int4 sum = int4(0, 0, 0, 0);
    int _38 = -p.y;
    int2 _54;
    for (int d = _38; d <= p.y; d++)
    {
        if (p.x == 0)
        {
            _54 = int2(d, 0);
        }
        else
        {
            _54 = int2(0, d);
        }
        int2 delta = _54;
        int2 pos = clamp(at + delta, int2(0, 0), p.zw - int2(1, 1));
        int i = abs(d);
        int weight = operation_weights[i / 4][i % 4];
        sum += (int4(round(source.Load(int3(pos, 0)) * 255.0f)) * weight.xxxx);
    }
    pixel = float4((sum + int4(8192, 8192, 8192, 8192)) / int4(16384, 16384, 16384, 16384)) / 255.0f.xxxx;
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
