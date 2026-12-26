cbuffer Placement : register(b0, space3)
{
    int4 placement_origin_mode_flip : packoffset(c0);
    int4 placement_inverse : packoffset(c1);
    int4 placement_base_size : packoffset(c2);
    int4 placement_blend : packoffset(c3);
    int4 placement_clip : packoffset(c4);
};

Texture2D<float4> image : register(t0, space2);
SamplerState _image_sampler : register(s0, space2);
Texture2D<float4> previous : register(t1, space2);
SamplerState _previous_sampler : register(s1, space2);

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
    int2 at = int2(gl_FragCoord.xy) - placement_origin_mode_flip.xy;
    int2 source = at;
    if (placement_origin_mode_flip.z != 0)
    {
        source = (int2((placement_inverse.x * at.x) + (placement_inverse.y * at.y), (placement_inverse.z * at.x) + (placement_inverse.w * at.y)) + placement_base_size.xy) >> int2(16, 16);
    }
    if ((placement_origin_mode_flip.w & 1) != 0)
    {
        source.x = (placement_base_size.z - 1) - source.x;
    }
    if ((placement_origin_mode_flip.w & 2) != 0)
    {
        source.y = (placement_base_size.w - 1) - source.y;
    }
    int4 sampleBytes = int4(0, 0, 0, 0);
    bool _108 = all(bool2(source.x >= int2(0, 0).x, source.y >= int2(0, 0).y));
    bool _117;
    if (_108)
    {
        _117 = all(bool2(source.x < placement_base_size.zw.x, source.y < placement_base_size.zw.y));
    }
    else
    {
        _117 = _108;
    }
    if (_117)
    {
        sampleBytes = int4(round(image.Load(int3(source, 0)) * 255.0f));
    }
    bool _135 = placement_blend.x == 0;
    bool _142;
    if (_135)
    {
        _142 = placement_blend.z == 255;
    }
    else
    {
        _142 = _135;
    }
    if (_142)
    {
        pixel = float4(float3(sampleBytes.xyz) / 255.0f.xxx, 1.0f);
        return;
    }
    int4 before = int4(round(previous.Load(int3(int2(gl_FragCoord.xy), 0)) * 255.0f));
    int4 after = int4(sampleBytes.xyz, 255);
    if (placement_blend.x >= 3)
    {
        if (placement_blend.x == 3)
        {
            after = min((sampleBytes + before), int4(255, 255, 255, 255));
        }
        if (placement_blend.x == 4)
        {
            after = max((sampleBytes - before), int4(0, 0, 0, 0));
        }
        if (placement_blend.x == 6)
        {
            after = abs(sampleBytes - before);
        }
        if (placement_blend.x == 7)
        {
            after = min((sampleBytes * before), int4(255, 255, 255, 255));
        }
        if (placement_blend.x == 8)
        {
            after = before;
            after.x = before.x | sampleBytes.x;
            int4 _239 = placement_blend.y.xxxx;
            after = int4(bool4(after.x >= _239.x, after.y >= _239.y, after.z >= _239.z, after.w >= _239.w)) * int4(255, 255, 255, 255);
        }
    }
    else
    {
        if (placement_blend.x != 0)
        {
            int _256;
            if (placement_blend.x == 1)
            {
                _256 = placement_blend.y;
            }
            else
            {
                _256 = sampleBytes.w;
            }
            int alpha = _256;
            after = ((after * alpha.xxxx) + (before * (255 - alpha).xxxx)) / int4(255, 255, 255, 255);
            if (placement_blend.x == 1)
            {
                after.w = 255;
                if ((placement_blend.w == 0) && (alpha == 128))
                {
                    int3 _298 = (sampleBytes.xyz + before.xyz) / int3(2, 2, 2);
                    after.x = _298.x;
                    after.y = _298.y;
                    after.z = _298.z;
                }
                bool _310 = (placement_blend.w == 1) && (alpha != 255);
                bool _327;
                if (_310)
                {
                    _327 = (int(gl_FragCoord.x) - placement_clip.x) >= (placement_clip.y - (placement_clip.y % 4));
                }
                else
                {
                    _327 = _310;
                }
                if (_327)
                {
                    after.x = before.xyw.x;
                    after.y = before.xyw.y;
                    after.w = before.xyw.z;
                }
            }
        }
    }
    after = (((after * placement_blend.z.xxxx) + (before * (255 - placement_blend.z).xxxx)) + int4(127, 127, 127, 127)) / int4(255, 255, 255, 255);
    pixel = float4(after) / 255.0f.xxxx;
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
