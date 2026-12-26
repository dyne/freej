cbuffer Transform : register(b0, space1)
{
    float4 transform_scale_offset : packoffset(c0);
};


static float4 gl_Position;
static float2 position;
static float2 uv;
static float2 texcoord;

struct SPIRV_Cross_Input
{
    float2 position : TEXCOORD0;
    float2 texcoord : TEXCOORD1;
};

struct SPIRV_Cross_Output
{
    float2 uv : TEXCOORD0;
    float4 gl_Position : SV_Position;
};

void vert_main()
{
    gl_Position = float4((position * transform_scale_offset.xy) + transform_scale_offset.zw, 0.0f, 1.0f);
    uv = texcoord;
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    position = stage_input.position;
    texcoord = stage_input.texcoord;
    vert_main();
    SPIRV_Cross_Output stage_output;
    stage_output.gl_Position = gl_Position;
    stage_output.uv = uv;
    return stage_output;
}
