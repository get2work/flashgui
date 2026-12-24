cbuffer TransformCB : register(b0)
{
    // Projection matrix that maps world / screen positions into clip space
    float4x4 projection_matrix;
};

// Input from the IA / vertex buffer / instancing data
struct VS_INPUT
{
    float2 quad_pos : POSITION; // [0,0] to [1,1] local coordinate on the unit quad
    float2 inst_pos : TEXCOORD1; // top-left of the shape's bounding box in screen space
    float2 inst_size : TEXCOORD2; // full extents (width, height) of that box
    float inst_rot : TEXCOORD3; // radians about the box centre, 0 for shapes that do not rotate
    float inst_stroke : TEXCOORD4; // stroke width for outlines and lines
    float4 inst_clr : TEXCOORD5; // straight alpha RGBA color for the instance (fill/tint)
    uint inst_type : TEXCOORD6; // shape type (0=box, 1=box outline, 2=circle, 3=circle outline, 4=line, 5=glyph, 6=triangle, 7=image, 8=rounded quad)
    float4 inst_uv : TEXCOORD7; // texture UV rectangle (u0,v0,u1,v1), triangle p1/p2, rounded quad packed colors
    float4 inst_params : TEXCOORD8; // line endpoints, triangle p3, rounded quad radii
};

// Output sent to the rasterizer and pixel shader, pixel.hlsl declares the same struct
struct VS_OUTPUT
{
    float4 sv_position : SV_POSITION; // clip space position to be interpolated
    float2 local : TEXCOORD0; // pixel position inside the unrotated box, origin at its top-left
    float2 quad_pos : TEXCOORD1; // [0,0] to [1,1] across the box, for uv lookups
    float2 inst_size : TEXCOORD2; // full extents of the instance (for SDF / size)
    float inst_stroke : TEXCOORD3; // stroke width, for outlines / lines
    float4 inst_clr : TEXCOORD4; // straight alpha RGBA tint
    nointerpolation uint inst_type : TEXCOORD5; // shape type, used in pixel shader branches
    nointerpolation float4 inst_uv : TEXCOORD6; // UV rectangle for text / texture sampling, triangle p1/p2, packed colors
    nointerpolation float4 inst_params : TEXCOORD7; // line endpoints, triangle p3, corner radii
};

VS_OUTPUT main(VS_INPUT input)
{
    VS_OUTPUT output;

    // sdf shapes get a 1px margin so a rotated edge has pixels to fade out on, axis aligned ones leave it at zero coverage
    float margin = input.inst_type <= 3 || input.inst_type == 8 ? 1.0f : 0.0f;
    float2 local = lerp(-margin, input.inst_size + margin, input.quad_pos);

    float2 world_pos = input.inst_pos + local;

    if (input.inst_rot != 0.0f)
    {
        float2 center = input.inst_pos + 0.5f * input.inst_size;
        float2 pos_rel = world_pos - center;

        float s = sin(input.inst_rot), c = cos(input.inst_rot);
        world_pos = center + float2(c * pos_rel.x - s * pos_rel.y,
                                    s * pos_rel.x + c * pos_rel.y);
    }

    output.sv_position = mul(projection_matrix, float4(world_pos, 0.0f, 1.0f));

    output.local = local;
    output.quad_pos = input.quad_pos;
    output.inst_size = input.inst_size;
    output.inst_stroke = input.inst_stroke;
    output.inst_clr = input.inst_clr;
    output.inst_type = input.inst_type;
    output.inst_uv = input.inst_uv;
    output.inst_params = input.inst_params;

    return output;
}
