cbuffer Solid : register(b0, space3)
{
    float4 solid_color : packoffset(c0);
};


static float4 pixel;

struct SPIRV_Cross_Output
{
    float4 pixel : SV_Target0;
};

void frag_main()
{
    pixel = solid_color;
}

SPIRV_Cross_Output main()
{
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.pixel = pixel;
    return stage_output;
}
