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

int4 linearBytes(int2 at)
{
    int2 stepSize = placement_inverse.xw;
    int2 size = placement_base_size.zw;
    int2 _point = clamp((((stepSize + int2(1, 1)) / int2(2, 2)) - int2(32768, 32768)) + (at * stepSize), int2(0, 0), (size - int2(1, 1)) * int2(65536, 65536));
    int2 lo = _point >> int2(16, 16);
    int2 hi = min((lo + int2(1, 1)), (size - int2(1, 1)));
    lo += placement_base_size.xy;
    hi += placement_base_size.xy;
    int2 weight = (_point >> int2(9, 9)) & int2(127, 127);
    int4 a = int4(round(image.Load(int3(lo, 0)) * 255.0f));
    int4 b = int4(round(image.Load(int3(int2(lo.x, hi.y), 0)) * 255.0f));
    int4 c = int4(round(image.Load(int3(int2(hi.x, lo.y), 0)) * 255.0f));
    int4 d = int4(round(image.Load(int3(hi, 0)) * 255.0f));
    int4 left = (a * (128 - weight.y).xxxx) + (b * weight.y.xxxx);
    int4 right = (c * (128 - weight.y).xxxx) + (d * weight.y.xxxx);
    return ((left * (128 - weight.x).xxxx) + (right * weight.x.xxxx)) >> int4(14, 14, 14, 14);
}

void frag_main()
{
    int2 at = int2(gl_FragCoord.xy) - placement_origin_mode_flip.xy;
    int2 source = at;
    if (placement_origin_mode_flip.z == 3)
    {
        int2 size = placement_base_size.zw;
        int flags = placement_origin_mode_flip.w;
        int turns = flags & 3;
        int2 _214;
        if ((turns & 1) != 0)
        {
            _214 = size.yx;
        }
        else
        {
            _214 = size;
        }
        int2 oriented = _214;
        int2 texel = (((int2(2, 2) * at) + int2(1, 1)) * oriented) / (int2(2, 2) * placement_inverse.xy);
        int2 _238;
        if (turns == 1)
        {
            _238 = int2(texel.y, (size.y - 1) - texel.x);
        }
        else
        {
            int2 _253;
            if (turns == 2)
            {
                _253 = (size - int2(1, 1)) - texel;
            }
            else
            {
                int2 _264;
                if (turns == 3)
                {
                    _264 = int2((size.x - 1) - texel.y, texel.x);
                }
                else
                {
                    _264 = texel;
                }
                _253 = _264;
            }
            _238 = _253;
        }
        source = _238;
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
    bool _391 = placement_origin_mode_flip.z != 0;
    bool _397;
    if (_391)
    {
        _397 = placement_origin_mode_flip.z != 4;
    }
    else
    {
        _397 = _391;
    }
    if (_397)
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
    if (placement_origin_mode_flip.z == 4)
    {
        int2 param = at;
        sampleBytes = linearBytes(param);
    }
    else
    {
        bool _469 = all(bool2(source.x >= int2(0, 0).x, source.y >= int2(0, 0).y));
        bool _478;
        if (_469)
        {
            _478 = all(bool2(source.x < placement_base_size.zw.x, source.y < placement_base_size.zw.y));
        }
        else
        {
            _478 = _469;
        }
        if (_478)
        {
            sampleBytes = int4(round(image.Load(int3(source, 0)) * 255.0f));
        }
    }
    bool _490 = placement_blend.x == 0;
    bool _496;
    if (_490)
    {
        _496 = placement_blend.z == 255;
    }
    else
    {
        _496 = _490;
    }
    if (_496)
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
            int4 _587 = placement_blend.y.xxxx;
            after = int4(bool4(after.x >= _587.x, after.y >= _587.y, after.z >= _587.z, after.w >= _587.w)) * int4(255, 255, 255, 255);
        }
    }
    else
    {
        if (placement_blend.x != 0)
        {
            int _604;
            if (placement_blend.x == 1)
            {
                _604 = placement_blend.y;
            }
            else
            {
                _604 = sampleBytes.w;
            }
            int alpha_1 = _604;
            after = ((after * alpha_1.xxxx) + (before * (255 - alpha_1).xxxx)) / int4(255, 255, 255, 255);
            if (placement_blend.x == 1)
            {
                after.w = 255;
                if ((placement_blend.w == 0) && (alpha_1 == 128))
                {
                    int3 _645 = (sampleBytes.xyz + before.xyz) / int3(2, 2, 2);
                    after.x = _645.x;
                    after.y = _645.y;
                    after.z = _645.z;
                }
                bool _657 = (placement_blend.w == 1) && (alpha_1 != 255);
                bool _674;
                if (_657)
                {
                    _674 = (int(gl_FragCoord.x) - placement_clip.x) >= (placement_clip.y - (placement_clip.y % 4));
                }
                else
                {
                    _674 = _657;
                }
                if (_674)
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
