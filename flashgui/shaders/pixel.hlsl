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
    // packed colors would not survive interpolation
    nointerpolation float4 inst_uv : TEXCOORD6; // UV rect (u0,v0,u1,v1) for glyphs and images, triangle p1/p2, rounded quad bottom/border
    nointerpolation float4 inst_params : TEXCOORD7; // line endpoints, triangle p3, radii clockwise from the top left, image insets (left, top, right, bottom)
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

// share of the pixel inside an axis aligned box, exact even for one thinner than a pixel
float cover_box(float2 p, float2 size)
{
    float2 inside = saturate(min(p + 0.5, 1.0) + min(size - p + 0.5, 1.0) - 1.0);
    return inside.x * inside.y;
}

// a corner can reach past the middle of the box when its neighbours are smaller, so the nearest of all four counts
float sd_corners(float2 p, float2 size, float4 radii)
{
    float4 x = radii - float4(p.x, size.x - p.x, size.x - p.x, p.x);
    float4 y = radii - float4(p.y, p.y, size.y - p.y, size.y - p.y);
    float4 arc_x = max(x, 0.0), arc_y = max(y, 0.0);
    float4 d = radii - sqrt(arc_x * arc_x + arc_y * arc_y) - min(max(x, y), 0.0);
    return min(min(d.x, d.y), min(d.z, d.w));
}

// two channels per float, see pack_color in renderer.cpp. returns premultiplied
float4 unpack_color(float2 packed)
{
    float2 high = floor(packed / 4096.0);
    float4 clr = float4(high, packed - high * 4096.0).xzyw / 4080.0;
    return float4(clr.rgb * clr.a, clr.a);
}

// border and fill share a pixel instead of being blended over each other
float4 rounded_quad(PS_INPUT input)
{
    float width = input.inst_stroke;
    float d = sd_corners(input.local, input.inst_size, input.inst_params);
    float outer = min(cover_box(input.local, input.inst_size), saturate(d + 0.5));
    float inner = min(cover_box(input.local - width, input.inst_size - 2.0 * width), saturate(d - width + 0.5));

    float4 fill = float4(input.inst_clr.rgb * input.inst_clr.a, input.inst_clr.a);
    if (input.inst_uv.x >= 0.0)
        fill = lerp(fill, unpack_color(input.inst_uv.xy), saturate(input.local.y / input.inst_size.y));
    return fill * inner + unpack_color(input.inst_uv.zw) * (outer - inner);
}

float4 main(PS_INPUT input) : SV_TARGET
{
    float coverage = 1.0;
    float d;

    // not a switch: warp runs every case of one for every pixel. textures have one mip level, a branch has no safe derivatives
    [branch] if (input.inst_type == 0) // filled box
    {
        coverage = saturate(sd_box(input.local, input.inst_size) + 0.5);
    }
    else [branch] if (input.inst_type == 1) // box outline, the stroke lies inside the box. min(d, -d) would leave a faint edge at width 0
    {
        d = sd_box(input.local, input.inst_size);
        coverage = input.inst_stroke > 0.0 ? saturate(min(d, input.inst_stroke - d) + 0.5) : 0.0;
    }
    else [branch] if (input.inst_type == 2) // filled ellipse inscribed in the box
    {
        coverage = saturate(sd_ellipse(input.local - 0.5 * input.inst_size, 0.5 * input.inst_size) + 0.5);
    }
    else [branch] if (input.inst_type == 3) // ellipse outline, inside the box
    {
        d = sd_ellipse(input.local - 0.5 * input.inst_size, 0.5 * input.inst_size);
        coverage = input.inst_stroke > 0.0 ? saturate(min(d, input.inst_stroke - d) + 0.5) : 0.0;
    }
    else [branch] if (input.inst_type == 4) // line, thinner than a pixel fades instead of shrinking
    {
        float half_width = 0.5 * max(input.inst_stroke, 1.0);
        d = dist_segment(input.sv_position.xy, input.inst_params.xy, input.inst_params.zw);
        coverage = saturate(half_width - d + 0.5) * saturate(input.inst_stroke);
    }
    else [branch] if (input.inst_type == 5) // glyph, the atlas stores grayscale coverage
    {
        float2 uv = lerp(input.inst_uv.xy, input.inst_uv.zw, input.quad_pos);
        coverage = shape_tex.SampleLevel(point_samp, uv, 0.0).a;
    }
    else [branch] if (input.inst_type == 6) // filled triangle
    {
        coverage = saturate(sd_triangle(input.sv_position.xy, input.inst_uv.xy, input.inst_uv.zw, input.inst_params.xy) + 0.5);
    }
    else [branch] if (input.inst_type == 7) // image, premultiplied on load
    {
        float2 uv = lerp(input.inst_uv.xy, input.inst_uv.zw, input.quad_pos);
        float4 texel = shape_tex.SampleLevel(linear_samp, uv, 0.0);
        return texel * float4(input.inst_clr.rgb * input.inst_clr.a, input.inst_clr.a);
    }
    else [branch] if (input.inst_type == 8)
    {
        return rounded_quad(input);
    }
    else [branch] if (input.inst_type == 10 || input.inst_type == 11)
    {
        float2 uv = lerp(input.inst_uv.xy, input.inst_uv.zw, input.quad_pos);
        float2 low = input.inst_params.xy;
        uv = clamp(uv, low, max(low, 1.0 - input.inst_params.zw));

        float4 texel;
        [branch] if (input.inst_type == 10)
            texel = shape_tex.SampleLevel(linear_samp, uv, 0.0);
        else
            texel = shape_tex.SampleLevel(point_samp, uv, 0.0);
        return texel * float4(input.inst_clr.rgb * input.inst_clr.a, input.inst_clr.a);
    }

    // the blend state is premultiplied (ONE, INV_SRC_ALPHA)
    float a = input.inst_clr.a * coverage;
    return float4(input.inst_clr.rgb * a, a);
}
