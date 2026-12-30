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
    if (placement_origin_mode_flip.z == 3)
    {
        int2 size = placement_base_size.zw;
        int flags = placement_origin_mode_flip.w;
        int turns = flags & 3;
        int2 _58;
        if ((turns & 1) != 0)
        {
            _58 = size.yx;
        }
        else
        {
            _58 = size;
        }
        int2 oriented = _58;
        int2 texel = (((int2(2, 2) * at) + int2(1, 1)) * oriented) / (int2(2, 2) * placement_inverse.xy);
        int2 _82;
        if (turns == 1)
        {
            _82 = int2(texel.y, (size.y - 1) - texel.x);
        }
        else
        {
            int2 _99;
            if (turns == 2)
            {
                _99 = (size - int2(1, 1)) - texel;
            }
            else
            {
                int2 _110;
                if (turns == 3)
                {
                    _110 = int2((size.x - 1) - texel.y, texel.x);
                }
                else
                {
                    _110 = texel;
                }
                _99 = _110;
            }
            _82 = _99;
        }
        source = _82;
        if ((flags & 4) != 0)
        {
            source.x = (size.x - 1) - source.x;
        }
        if ((flags & 8) != 0)
        {
            source.y = (size.y - 1) - source.y;
        }
        int4 over = int4(round(image.Load(int3(source, 0)) * 255.0f));
        int4 under = int4(round(previous.Load(int3(int2(gl_FragCoord.xy), 0)) * 255.0f));
        int a = ((over.w * placement_blend.z) + 127) / 255;
        int b = under.w * (255 - a);
        int alpha = (a * 255) + b;
        if (a == 0)
        {
            pixel = float4(under) / 255.0f.xxxx;
        }
        else
        {
            pixel = float4(int4(((((over.xyz * a.xxx) * int3(255, 255, 255)) + (under.xyz * b.xxx)) + (alpha / 2).xxx) / alpha.xxx, (alpha + 127) / 255)) / 255.0f.xxxx;
        }
        return;
    }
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
    bool _309 = all(bool2(source.x >= int2(0, 0).x, source.y >= int2(0, 0).y));
    bool _318;
    if (_309)
    {
        _318 = all(bool2(source.x < placement_base_size.zw.x, source.y < placement_base_size.zw.y));
    }
    else
    {
        _318 = _309;
    }
    if (_318)
    {
        sampleBytes = int4(round(image.Load(int3(source, 0)) * 255.0f));
    }
    bool _330 = placement_blend.x == 0;
    bool _336;
    if (_330)
    {
        _336 = placement_blend.z == 255;
    }
    else
    {
        _336 = _330;
    }
    if (_336)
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
            int4 _427 = placement_blend.y.xxxx;
            after = int4(bool4(after.x >= _427.x, after.y >= _427.y, after.z >= _427.z, after.w >= _427.w)) * int4(255, 255, 255, 255);
        }
    }
    else
    {
        if (placement_blend.x != 0)
        {
            int _444;
            if (placement_blend.x == 1)
            {
                _444 = placement_blend.y;
            }
            else
            {
                _444 = sampleBytes.w;
            }
            int alpha_1 = _444;
            after = ((after * alpha_1.xxxx) + (before * (255 - alpha_1).xxxx)) / int4(255, 255, 255, 255);
            if (placement_blend.x == 1)
            {
                after.w = 255;
                if ((placement_blend.w == 0) && (alpha_1 == 128))
                {
                    int3 _486 = (sampleBytes.xyz + before.xyz) / int3(2, 2, 2);
                    after.x = _486.x;
                    after.y = _486.y;
                    after.z = _486.z;
                }
                bool _498 = (placement_blend.w == 1) && (alpha_1 != 255);
                bool _515;
                if (_498)
                {
                    _515 = (int(gl_FragCoord.x) - placement_clip.x) >= (placement_clip.y - (placement_clip.y % 4));
                }
                else
                {
                    _515 = _498;
                }
                if (_515)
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
