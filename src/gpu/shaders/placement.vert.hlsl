static const float2 _19[6] = { 0.0f.xx, float2(1.0f, 0.0f), 1.0f.xx, 0.0f.xx, 1.0f.xx, float2(0.0f, 1.0f) };

cbuffer Transform : register(b0, space1)
{
    float4 transform_scale_offset : packoffset(c0);
};


static float4 gl_Position;
static int gl_VertexIndex;
static float2 uv;

struct SPIRV_Cross_Input
{
    uint gl_VertexIndex : SV_VertexID;
};

struct SPIRV_Cross_Output
{
    float2 uv : TEXCOORD0;
    float4 gl_Position : SV_Position;
};

void vert_main()
{
    uv = _19[gl_VertexIndex];
    gl_Position = float4((uv * transform_scale_offset.xy) + transform_scale_offset.zw, 0.0f, 1.0f);
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    gl_VertexIndex = int(stage_input.gl_VertexIndex);
    vert_main();
    SPIRV_Cross_Output stage_output;
    stage_output.gl_Position = gl_Position;
    stage_output.uv = uv;
    return stage_output;
}
