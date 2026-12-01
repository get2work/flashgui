// same layout as VS_OUTPUT in vertex.hlsl
struct PS_INPUT
{
    float4 sv_position : SV_POSITION; // pixel centre in screen space
    float2 local : TEXCOORD0; // pixel position inside the unrotated box, origin at its top-left
    float2 quad_pos : TEXCOORD1; // [0,0] to [1,1] across the box, for uv lookups
    float2 inst_size : TEXCOORD2; // full extents of the box
    float inst_stroke : TEXCOORD3; // stroke width for outlines and lines
    float4 inst_clr : TEXCOORD4; // straight alpha RGBA color, used for both fill and stroke
    nointerpolation uint inst_type : TEXCOORD5; // shape type
    float4 inst_uv : TEXCOORD6; // UV rect (u0,v0,u1,v1) for glyphs and images, triangle p1/p2
    float4 inst_params : TEXCOORD7; // line endpoints, triangle p3
};

Texture2D shape_tex : register(t0);
SamplerState point_samp : register(s0); // glyph quads are pixel aligned, every sample hits a texel centre
SamplerState linear_samp : register(s1); // images are scaled

// every distance below is in pixels, positive inside. a pixel's coverage is saturate(distance + 0.5): a pixel centre
// half a pixel inside an axis aligned edge is fully covered, half a pixel outside is empty, so integer rects stay solid

// axis aligned box with its top-left corner at the origin
float sd_box(float2 p, float2 size)
{
    float2 d = min(p, size - p);
    return min(d.x, d.y);
}

// ellipse centred at the origin; first order estimate, exact for circles and close enough across the 1px edge
float sd_ellipse(float2 p, float2 radius)
{
    float k = length(p / radius);
    float g = length(p / (radius * radius));
    return g > 0.0 ? (1.0 - k) * k / g : min(radius.x, radius.y);
}

// distance from p to the segment a-b
float dist_segment(float2 p, float2 a, float2 b)
{
    float2 pa = p - a, ba = b - a;
    float ba_dot = dot(ba, ba);
    float h = ba_dot > 0.0 ? saturate(dot(pa, ba) / ba_dot) : 0.0;
    return length(pa - ba * h);
}

float cross2(float2 a, float2 b)
{
    return a.x * b.y - a.y * b.x;
}

// distance to the nearest edge line, either winding
float sd_triangle(float2 p, float2 a, float2 b, float2 c)
{
    float s = sign(cross2(b - a, c - a));
    if (s == 0.0)
        return -1.0; // degenerate

    float d0 = s * cross2(b - a, p - a) / length(b - a);
    float d1 = s * cross2(c - b, p - b) / length(c - b);
    float d2 = s * cross2(a - c, p - c) / length(a - c);
    return min(d0, min(d1, d2));
}

float4 main(PS_INPUT input) : SV_TARGET
{
    float coverage = 1.0;
    float d;

    switch (input.inst_type)
    {
    case 0: // filled box
        coverage = saturate(sd_box(input.local, input.inst_size) + 0.5);
        break;

    case 1: // box outline, the stroke lies inside the box. min(d, -d) would leave a faint edge at width 0
        d = sd_box(input.local, input.inst_size);
        coverage = input.inst_stroke > 0.0 ? saturate(min(d, input.inst_stroke - d) + 0.5) : 0.0;
        break;

    case 2: // filled ellipse inscribed in the box
        coverage = saturate(sd_ellipse(input.local - 0.5 * input.inst_size, 0.5 * input.inst_size) + 0.5);
        break;

    case 3: // ellipse outline, inside the box
        d = sd_ellipse(input.local - 0.5 * input.inst_size, 0.5 * input.inst_size);
        coverage = input.inst_stroke > 0.0 ? saturate(min(d, input.inst_stroke - d) + 0.5) : 0.0;
        break;

    case 4: // line, thinner than a pixel fades instead of shrinking
    {
        float half_width = 0.5 * max(input.inst_stroke, 1.0);
        d = dist_segment(input.sv_position.xy, input.inst_params.xy, input.inst_params.zw);
        coverage = saturate(half_width - d + 0.5) * saturate(input.inst_stroke);
        break;
    }

    case 5: // glyph, the atlas stores grayscale coverage
    {
        float2 uv = lerp(input.inst_uv.xy, input.inst_uv.zw, input.quad_pos);
        coverage = shape_tex.Sample(point_samp, uv).a;
        break;
    }

    case 6: // filled triangle
        coverage = saturate(sd_triangle(input.sv_position.xy, input.inst_uv.xy, input.inst_uv.zw, input.inst_params.xy) + 0.5);
        break;

    case 7: // image, premultiplied on load
    {
        float2 uv = lerp(input.inst_uv.xy, input.inst_uv.zw, input.quad_pos);
        float4 texel = shape_tex.Sample(linear_samp, uv);
        return texel * float4(input.inst_clr.rgb * input.inst_clr.a, input.inst_clr.a);
    }
    }

    // the blend state is premultiplied (ONE, INV_SRC_ALPHA)
    float a = input.inst_clr.a * coverage;
    return float4(input.inst_clr.rgb * a, a);
}
