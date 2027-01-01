// Exact unsigned 32x32 multiply; no shader int64 capability required.
void umulExtended(uint a, uint b, out uint high, out uint low)
{
    uint a0 = a & 65535u, a1 = a >> 16u;
    uint b0 = b & 65535u, b1 = b >> 16u;
    uint w0 = a0 * b0;
    uint t = a1 * b0 + (w0 >> 16u);
    uint w1 = t & 65535u, w2 = t >> 16u;
    w1 += a0 * b1;
    high = a1 * b1 + w2 + (w1 >> 16u);
    low = (w1 << 16u) | (w0 & 65535u);
}
struct ResType
{
    uint _m0;
    uint _m1;
};

cbuffer Editor : register(b0, space3)
{
    uint4 operation_alpha : packoffset(c0);
    uint4 operation_geometry : packoffset(c1);
};

Texture2D<float4> previous_image : register(t1, space2);
SamplerState _previous_image_sampler : register(s1, space2);
Texture2D<float4> coordinates : register(t2, space2);
SamplerState _coordinates_sampler : register(s2, space2);
Texture2D<float4> source_image : register(t0, space2);
SamplerState _source_image_sampler : register(s0, space2);

static float4 gl_FragCoord;
static float4 result;

struct SPIRV_Cross_Input
{
    float4 gl_FragCoord : SV_Position;
};

struct SPIRV_Cross_Output
{
    float4 result : SV_Target0;
};

uint4 bytes(Texture2D<float4> image, SamplerState _image_sampler, int2 p)
{
    return uint4(round(image.Load(int3(p, 0)) * 255.0f));
}

uint3 mul96(uint3 a, uint b)
{
    ResType _108;
    umulExtended(a.x, b, _108._m1, _108._m0);
    uint lo0 = _108._m0;
    uint hi0 = _108._m1;
    ResType _116;
    umulExtended(a.y, b, _116._m1, _116._m0);
    uint lo1 = _116._m0;
    uint hi1 = _116._m1;
    ResType _124;
    umulExtended(a.z, b, _124._m1, _124._m0);
    uint lo2 = _124._m0;
    uint hi2 = _124._m1;
    uint mid = lo1 + hi0;
    return uint3(lo0, mid, (lo2 + hi1) + uint(mid < lo1));
}

uint3 half96(uint3 a)
{
    return uint3((a.x >> uint(1)) | (a.y << uint(31)), (a.y >> uint(1)) | (a.z << uint(31)), a.z >> uint(1));
}

uint3 add96(uint3 a, uint3 b)
{
    uint lo = a.x + b.x;
    uint c = uint(lo < a.x);
    uint mid = a.y + b.y;
    uint c2 = uint(mid < a.y);
    uint next = mid + c;
    c2 += uint(next < mid);
    return uint3(lo, next, (a.z + b.z) + c2);
}

bool lessEqual(uint3 a, uint3 b)
{
    bool _172;
    if (a.z != b.z)
    {
        _172 = a.z < b.z;
    }
    else
    {
        bool _186;
        if (a.y != b.y)
        {
            _186 = a.y < b.y;
        }
        else
        {
            _186 = a.x <= b.x;
        }
        _172 = _186;
    }
    return _172;
}

uint roundedByte(uint3 value, uint3 weight)
{
    uint3 param = weight;
    uint3 param_1 = value;
    uint3 param_2 = half96(param);
    uint3 rounded = add96(param_1, param_2);
    uint answer = 0u;
    for (uint bit = 128u; bit > 0u; bit = bit >> 1u)
    {
        uint trial = answer | bit;
        uint3 param_3 = weight;
        uint param_4 = trial;
        uint3 param_5 = mul96(param_3, param_4);
        uint3 param_6 = rounded;
        if (lessEqual(param_5, param_6))
        {
            answer = trial;
        }
    }
    return answer;
}

void publish(inout uint4 value)
{
    bool _261 = operation_geometry.y != 0u;
    bool _268;
    if (_261)
    {
        _268 = value.w == 0u;
    }
    else
    {
        _268 = _261;
    }
    if (_268)
    {
        value = uint4(0u, 0u, 0u, 0u);
    }
    result = float4(value) / 255.0f.xxxx;
}

void frag_main()
{
    int2 pixel = int2(gl_FragCoord.xy);
    int2 param = pixel;
    uint4 old = bytes(previous_image, _previous_image_sampler, param);
    uint3 n = uint3(operation_alpha.xy, 0u);
    uint3 d = uint3(operation_alpha.zw, 0u);
    if (operation_geometry.z != 0u)
    {
        for (int channel = 0; channel < 3; channel++)
        {
            uint3 param_1 = n;
            uint param_2 = old[channel];
            uint3 param_3 = mul96(param_1, param_2);
            uint3 param_4 = d;
            old[channel] = roundedByte(param_3, param_4);
        }
        uint4 param_5 = old;
        publish(param_5);
        return;
    }
    int2 param_6 = int2(pixel.x, 0);
    uint4 mx = bytes(coordinates, _coordinates_sampler, param_6);
    int2 param_7 = int2(pixel.y, 1);
    uint4 my = bytes(coordinates, _coordinates_sampler, param_7);
    bool _355 = mx.z == 0u;
    bool _362;
    if (!_355)
    {
        _362 = my.z == 0u;
    }
    else
    {
        _362 = _355;
    }
    bool _373;
    if (!_362)
    {
        _373 = all(bool2(operation_alpha.xy.x == uint2(0u, 0u).x, operation_alpha.xy.y == uint2(0u, 0u).y));
    }
    else
    {
        _373 = _362;
    }
    if (_373)
    {
        uint4 param_8 = old;
        publish(param_8);
        return;
    }
    int2 pos = int2(int(mx.x + (256u * mx.y)), int(my.x + (256u * my.y)));
    if (operation_geometry.x != 0u)
    {
        pos = pos.yx;
    }
    int2 param_9 = pos;
    uint4 src = bytes(source_image, _source_image_sampler, param_9);
    uint2 rest = operation_alpha.zw - operation_alpha.xy;
    if (operation_alpha.z < operation_alpha.x)
    {
        rest.y--;
    }
    if (all(bool2(operation_alpha.xy.x == operation_alpha.zw.x, operation_alpha.xy.y == operation_alpha.zw.y)))
    {
        uint4 param_10 = uint4(src.xyz, 255u);
        publish(param_10);
        return;
    }
    uint3 param_11 = n;
    uint param_12 = 255u;
    uint3 sourceWeight = mul96(param_11, param_12);
    uint3 param_13 = uint3(rest, 0u);
    uint param_14 = old.w;
    uint3 destinationWeight = mul96(param_13, param_14);
    uint3 param_15 = sourceWeight;
    uint3 param_16 = destinationWeight;
    uint3 weight = add96(param_15, param_16);
    uint3 param_17 = weight;
    uint3 param_18 = d;
    uint a = roundedByte(param_17, param_18);
    uint3 rgb;
    if (old.w == 0u)
    {
        rgb = src.xyz;
    }
    else
    {
        for (int channel_1 = 0; channel_1 < 3; channel_1++)
        {
            uint3 param_19 = sourceWeight;
            uint param_20 = src[channel_1];
            uint3 param_21 = destinationWeight;
            uint param_22 = old[channel_1];
            uint3 param_23 = mul96(param_19, param_20);
            uint3 param_24 = mul96(param_21, param_22);
            uint3 param_25 = add96(param_23, param_24);
            uint3 param_26 = weight;
            rgb[channel_1] = roundedByte(param_25, param_26);
        }
    }
    uint4 param_27 = uint4(rgb, a);
    publish(param_27);
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    gl_FragCoord = stage_input.gl_FragCoord;
    gl_FragCoord.w = 1.0 / gl_FragCoord.w;
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.result = result;
    return stage_output;
}
