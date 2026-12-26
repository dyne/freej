cbuffer Fusion : register(b0, space3)
{
    int4 chain_count : packoffset(c0);
    int4 chain_operations[16] : packoffset(c1);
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

int rounded(inout int n)
{
    n += 128;
    int _19;
    if (n >= 0)
    {
        _19 = n / 256;
    }
    else
    {
        _19 = -(((-n) + 255) / 256);
    }
    return _19;
}

void frag_main()
{
    int4 value = int4(round(source.Load(int3(int2(gl_FragCoord.xy), 0)) * 255.0f));
    for (int i = 0; i < chain_count.x; i++)
    {
        int4 p = chain_operations[i * 2];
        if (p.x == 3)
        {
            int3 delta = abs(value.xyz - chain_operations[(i * 2) + 1].xyz);
            int _distance = max(delta.x, max(delta.y, delta.z));
            int coverage = (_distance <= p.z) ? 0 : 255;
            bool _123 = p.w > 0;
            bool _130;
            if (_123)
            {
                _130 = _distance > p.z;
            }
            else
            {
                _130 = _123;
            }
            if (_130)
            {
                coverage = min(255, ((((_distance - p.z) * 255) + (p.w / 2)) / p.w));
            }
            value.w = ((value.w * coverage) + 127) / 255;
        }
        else
        {
            int luma = ((((77 * value.x) + (150 * value.y)) + (29 * value.z)) + 128) / 256;
            for (int c = 0; c < 3; c++)
            {
                if (p.x == 0)
                {
                    value[c] += p.y;
                }
                else
                {
                    if (p.x == 1)
                    {
                        int param = (value[c] - 128) * p.y;
                        int _207 = rounded(param);
                        value[c] = 128 + _207;
                    }
                    else
                    {
                        int param_1 = (value[c] - luma) * p.y;
                        int _222 = rounded(param_1);
                        value[c] = luma + _222;
                    }
                }
            }
            int4 _227 = value;
            int3 _231 = clamp(_227.xyz, int3(0, 0, 0), int3(255, 255, 255));
            value.x = _231.x;
            value.y = _231.y;
            value.z = _231.z;
        }
    }
    pixel = float4(value) / 255.0f.xxxx;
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
