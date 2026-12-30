cbuffer Blur : register(b0, space3)
{
    int4 operation_axis_radius_size : packoffset(c0);
    int4 operation_weights[3] : packoffset(c1);
};

Texture2D<float4> source : register(t0, space2);
SamplerState _source_sampler : register(s0, space2);
Texture2D<float4> halo : register(t1, space2);
SamplerState _halo_sampler : register(s1, space2);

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

int4 sampleBytes(int2 position, int2 size)
{
    return int4(round(source.Load(int3(clamp(position, int2(0, 0), size - int2(1, 1)), 0)) * 255.0f));
}

void frag_main()
{
    int2 at = int2(gl_FragCoord.xy);
    int4 p = operation_axis_radius_size;
    bool _62 = p.x == 5;
    bool _70;
    if (!_62)
    {
        _70 = p.x == 6;
    }
    else
    {
        _70 = _62;
    }
    if (_70)
    {
        int2 param = at;
        int2 param_1 = p.zw;
        int4 value = sampleBytes(param, param_1);
        if (p.x == 5)
        {
            int4 _87 = value;
            int3 _90 = int3(255, 255, 255) - _87.xyz;
            value.x = _90.x;
            value.y = _90.y;
            value.z = _90.z;
        }
        else
        {
            bool _103 = all(bool2(at.x > int2(0, 0).x, at.y > int2(0, 0).y));
            bool _113;
            if (_103)
            {
                int2 _110 = p.zw - int2(1, 1);
                _113 = all(bool2(at.x < _110.x, at.y < _110.y));
            }
            else
            {
                _113 = _103;
            }
            if (_113)
            {
                int2 param_2 = at + int2(-1, -1);
                int2 param_3 = p.zw;
                int3 tl = sampleBytes(param_2, param_3).xyz;
                int2 param_4 = at + int2(1, -1);
                int2 param_5 = p.zw;
                int3 tr = sampleBytes(param_4, param_5).xyz;
                int2 param_6 = at + int2(-1, 1);
                int2 param_7 = p.zw;
                int3 bl = sampleBytes(param_6, param_7).xyz;
                int2 param_8 = at + int2(1, 1);
                int2 param_9 = p.zw;
                int3 br = sampleBytes(param_8, param_9).xyz;
                int2 param_10 = at + int2(1, 0);
                int2 param_11 = p.zw;
                int2 param_12 = at + int2(-1, 0);
                int2 param_13 = p.zw;
                int3 gx = (((tr + br) - tl) - bl) + (int3(2, 2, 2) * (sampleBytes(param_10, param_11).xyz - sampleBytes(param_12, param_13).xyz));
                int2 param_14 = at + int2(0, -1);
                int2 param_15 = p.zw;
                int2 param_16 = at + int2(0, 1);
                int2 param_17 = p.zw;
                int3 gy = (((tl + tr) - bl) - br) + (int3(2, 2, 2) * (sampleBytes(param_14, param_15).xyz - sampleBytes(param_16, param_17).xyz));
                int3 _225 = min(int3(255, 255, 255), (abs(gx) + abs(gy)));
                value.x = _225.x;
                value.y = _225.y;
                value.z = _225.z;
            }
        }
        pixel = float4(value) / 255.0f.xxxx;
        return;
    }
    if (p.x == 3)
    {
        int2 param_18 = at;
        int2 param_19 = p.zw;
        int4 value_1 = sampleBytes(param_18, param_19);
        int peak = max(value_1.x, max(value_1.y, value_1.z));
        int threshold = operation_weights[0].x;
        int spread = operation_weights[0].y;
        int mask = 0;
        if (peak >= threshold)
        {
            mask = value_1.w;
        }
        else
        {
            if ((peak + spread) > threshold)
            {
                mask = ((value_1.w * ((peak + spread) - threshold)) + (spread / 2)) / spread;
            }
        }
        pixel = float4(0.0f, 0.0f, 0.0f, float(mask) / 255.0f);
        return;
    }
    if (p.x == 4)
    {
        int2 param_20 = at;
        int2 param_21 = p.zw;
        int4 original = sampleBytes(param_20, param_21);
        int4 control = operation_weights[0];
        int a = original.w;
        int strength = ((int(round(halo.Load(int3(at, 0)).w * 255.0f)) * control.x) + 127) / 255;
        if ((strength == 0) || (a == 255))
        {
            pixel = float4(original) / 255.0f.xxxx;
        }
        else
        {
            if (a == 0)
            {
                pixel = float4(int4(control.yzw, strength)) / 255.0f.xxxx;
            }
            else
            {
                int foreground = a * 255;
                int background = strength * (255 - a);
                int alpha = foreground + background;
                int3 rgb = (((original.xyz * foreground.xxx) + (control.yzw * background.xxx)) + (alpha / 2).xxx) / alpha.xxx;
                pixel = float4(int4(rgb, (alpha + 127) / 255)) / 255.0f.xxxx;
            }
        }
        return;
    }
    if (p.x == 2)
    {
        int3 rgb_1 = operation_weights[2].y.xxx;
        for (int i = 0; i < 9; i++)
        {
            int2 delta = int2((i % 3) - 1, (i / 3) - 1);
            int2 param_22 = at + delta;
            int2 param_23 = p.zw;
            rgb_1 += (sampleBytes(param_22, param_23).xyz * operation_weights[i / 4][i % 4].xxx);
        }
        rgb_1 = min(int3(255, 255, 255), ((max(rgb_1, int3(0, 0, 0)) + int3(128, 128, 128)) / int3(256, 256, 256)));
        int2 param_24 = at;
        int2 param_25 = p.zw;
        pixel = float4(int4(rgb_1, sampleBytes(param_24, param_25).w)) / 255.0f.xxxx;
        return;
    }
    int4 sum = int4(0, 0, 0, 0);
    int _486 = -p.y;
    int2 _500;
    for (int d = _486; d <= p.y; d++)
    {
        if (p.x == 0)
        {
            _500 = int2(d, 0);
        }
        else
        {
            _500 = int2(0, d);
        }
        int2 delta_1 = _500;
        int i_1 = abs(d);
        int weight = operation_weights[i_1 / 4][i_1 % 4];
        int2 param_26 = at + delta_1;
        int2 param_27 = p.zw;
        sum += (sampleBytes(param_26, param_27) * weight.xxxx);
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
