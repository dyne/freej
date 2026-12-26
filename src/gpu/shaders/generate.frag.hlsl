cbuffer Generate : register(b0, space3)
{
    uint4 operation_phase_seed : packoffset(c0);
};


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
    uint2 at = uint2(gl_FragCoord.xy);
    uint phase = operation_phase_seed.x;
    uint seed = operation_phase_seed.y;
    uint r = ((at.x + phase) + (seed & 255u)) & 255u;
    uint g = ((at.y + phase) + ((seed >> uint(8)) & 255u)) & 255u;
    uint b = (((((at.x / 8u) + (at.y / 8u)) + phase) + ((seed >> uint(16)) & 255u)) & 1u) * 255u;
    pixel = float4(float(r), float(g), float(b), float(seed >> uint(24))) / 255.0f.xxxx;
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
