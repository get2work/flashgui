# Rendering contracts

This describes the current [renderer](../flashgui/renderer.cpp), [draw list](../flashgui/include/flashgui/draw_list.h) and shader sources, not a pixel-parity result. See the [public API](public_api.md) for calls and [architecture](architecture.md) for module boundaries.

## One ordered stream

Between `begin_frame()` and `end_frame()`, each accepted quad-based primitive or image appends one `s_shape_instance`; text appends one per nonblank glyph. `s_draw_list::push` compares only the **last** `s_draw_cmd` (`texture`, `scissor`, `first_instance`, `instance_count`, `first_index`, `index_count`). Submission order is paint order: depth is disabled, and sorting by texture would change translucent overlaps.

- A different effective scissor starts a run. With the same scissor, texture `0` joins any quad run. A run still at `0` upgrades to the first nonzero texture. Two different nonzero textures split it.
- Thus `0, A, 0, B, A` under one clip gives `A × 3, B × 1, A × 1`. No instance moves. Only types **5** and **7** sample `t0`; a shape must not start sampling just because its batch binds a texture.
- Both backends normally upload the stream once and replay `DrawIndexedInstanced(6, count, 0, 0, first_instance)` per nonempty quad run, changing SRV and scissor as needed. Slot 0 binds white. An empty or out-of-range slot binds transparent, leaving nonsampling shapes visible. This does **not** detect [recycled handles](resource_lifetime.md).
- **[Layers](public_api.md#layers) (new, tested on WARP only)** sort commands without reordering instances. `begin_layer` and `end_layer` each append an empty command, so a run never joins the one before it. `merge_layers`, or `end_frame` before submission, sorts the runs by order and then by call, drops empty commands and joins neighbouring compatible quad runs with contiguous instances. Adjacent indexed paths join only for matching color, scissor and contiguous index ranges; redundant paints are removed and instance offsets adjusted. After that `first_instance` need not increase from command to command. The backends replay the list as it is and skip empty commands; a frame without layers has the same instances and commands as before. Another layer can cost draw calls where it interrupts a run; `m_commands` counts after the merge, without empty commands.

- **[Draw batches](public_api.md#draw-batches)** ([verification limits](handoff.md#draw-batch-checks)) copy ready instances into the same stream. `draw_batch` and the `draw_..._desc` calls share the functions that
  make an instance (`make_box`, `make_rounded_quad`, `make_line`, `make_triangle`, `make_image`, `make_text`), so at offset 0 and opacity 1 the instances and commands are equal byte for
  byte, except that items outside of the clip are missing. `s_draw_list::append` follows the rule of `push`. An offset is a whole number of pixels, added to **every position in the
  instance**: `pos`, both points of a line in `params`, all three of a triangle in `uv` and `params.xy`. Opacity multiplies `clr.w`, and for a rounded quad also the packed alphas in
  `uv.w` and, with a fade, `uv.y`. A new shape needs its line in `move_shapes`, `fade_shapes` and the case `draw_batch_same`. No backend knows of batches.

## CPU → GPU layout

Both backends pack instances first, then `float2` device vertices at `vertex_offset()`, then absolute `R32_UINT` indices at `index_offset()`. `upload_bytes()` includes all three; offsets and size return `SIZE_MAX` beyond `UINT32_MAX` bytes. DX12 may truncate a quad-only upload to fit, never a mixed list.

`first_index` and `index_count` count elements, both zero for quads. For paths, `valid_indices` checks triangle alignment, index and vertex ranges, upload size and one untextured unit-transform paint. Slot 0 switches to the path vertices; replay uses `DrawIndexedInstanced(index_count, 1, first_index, 0, first_instance)`.

For ordinary draws vertex input slot 0 is the persistent unit quad: `POSITION0`, `float2` (`R32G32_FLOAT`), offset 0, stride 8, corners `(0,0) (1,0) (1,1) (0,1)`, `R16_UINT` indices `0 1 2 0 2 3`, triangle list. Slot 1 advances once per instance. Its **76-byte** vertex stride is not constant-buffer packing.

| Byte offset | `s_shape_instance` field | VS input | HLSL type | DXGI format suffix |
| ---: | --- | --- | --- | --- |
| 0 | `pos` | `TEXCOORD1` | `float2` | `R32G32_FLOAT` |
| 8 | `size` | `TEXCOORD2` | `float2` | `R32G32_FLOAT` |
| 16 | `rotation` | `TEXCOORD3` | `float` | `R32_FLOAT` |
| 20 | `stroke_width` | `TEXCOORD4` | `float` | `R32_FLOAT` |
| 24 | `clr` | `TEXCOORD5` | `float4` | `R32G32B32A32_FLOAT` |
| 40 | `shape_type` | `TEXCOORD6` | `uint` | `R32_UINT` |
| 44 | `uv` | `TEXCOORD7` | `float4` | `R32G32B32A32_FLOAT` |
| 60 | `params` | `TEXCOORD8` | `float4` | `R32G32B32A32_FLOAT` |

Check both `create_pipeline` implementations: [DX11](../flashgui/dx11_pipeline.cpp) uses `offsetof`, [DX12](../flashgui/dx12_pipeline.cpp) literal offsets. Both assert size; DX12 also asserts the last two offsets. The [vertex shader](../flashgui/shaders/vertex.hlsl) → [pixel shader](../flashgui/shaders/pixel.hlsl) interface is **different**: `SV_POSITION` plus `TEXCOORD0..7` = local, quad position, size, stroke, color, `nointerpolation uint` type, UV, params (the last two also `nointerpolation`, packed colors would not survive it). The pixel shader picks the shape with a chain of `[branch]` tests: WARP runs every case of a `switch` for every pixel. On a graphics card the shapes cost differently, see [performance](performance.md#rounded-quad-shader-cost). Both consume embedded builds of the same HLSL (DX11 FXC SM5, DX12 DXC SM6). Regenerate both per [build](build.md); source inspection alone cannot verify the blobs.

## Pixels, transforms and clips

- Legacy draw positions and sizes are `vec2i` in target pixels, origin top left, +x right, +y down. Rectangles take **position and extent**, not opposite corners. Integer edges surround half-integer pixel centers. The VS maps the unit quad to local box coordinates, adds `pos`, then rotates about `pos + size/2` before projection. Positive radians turn clockwise on screen. Image descriptors rotate after mirroring about the snapped destination centre. Only local triangles, local paths and picking use the affine stack. Note the argument order: `draw_quad_outline(..., width, rotation)` but `draw_circle_outline(..., angle, width)`.
- `XMMatrixOrthographicOffCenterLH(0, W, H, 0, 0, 1)` at `b0` (DX11 constant buffer, DX12 16 root constants) maps `(x,y)` to `(2x/W−1, 1−2y/H)` at z=0. The viewport spans the back buffer. No global half-pixel shift.
- `begin_frame` resets the clip stack and the layers. A layer starts with the full target as its clip and `end_layer` restores the clips from before it. `push_clip_rect` intersects the half-open rectangle `[x,x+w) × [y,y+h)` with the parent or full target; `s_rect` stores signed integer left/top/right/bottom. No rotation or negative-size normalization. Nonpositive or disjoint clips collapse to empty; `push_instance` skips empty scissors, not individual offscreen bounds. An extra pop does nothing. DX11 intersects again with the target on submit; DX12 passes the recorded edges directly.
- [Conversions](../flashgui/include/flashgui/vec2.h) differ: constructing `vec2i` from floats or `XMFLOAT2` truncates toward zero; `vec2f` → `vec2i` uses `floor(v + 0.5)` even for negatives, whereas `vec2f` → `XMINT2` truncates. Input uses integer client pixels. Map client to target explicitly if sizes differ. See [descriptors and DPI](public_api.md#descriptors-and-dpi-p04-implemented) for opt-in scaling, fractional clips and snapping.

## Coverage and submission

`c_renderer::shape_type` selects the pixel path. For signed distance `d` in pixels, positive inside, coverage is `saturate(d + 0.5)`. This is analytic antialiasing, not a requirement for MSAA; owned targets are single-sample.

| Type | Geometry and edge behavior |
| --- | --- |
| `0 quad`, `1 quad_outline` | `normalise_box` moves negative extents to the lesser corner and makes them positive. Distance is the minimum inset from four edges. Integer axis-aligned fills have solid interior pixels. |
| `2 circle`, `3 circle_outline` | Same normalization. Ellipse inscribed in the box, radii `size/2`; `sd_ellipse` estimates edge distance, exact for a circle. |
| `0..3` together | VS expands raster bounds by one pixel for AA, retaining unrotated local coordinates. Outlines stroke **inward**, substituting `min(d, width − d)` for `d`. Nonpositive stroke widths are skipped. Zero box dimensions are not rejected; rotated collapsed boxes and zero ellipse radii (division by zero) have no reliable empty-shape contract. |
| `4 line` | `params.xy/zw` are screen endpoints, both shifted by `(0.5,0.5)` if `lround(width)` is odd, otherwise on grid lines. Round caps, coincident endpoints become a point with radius `max(width,1)/2`. CPU floors/ceils bounds expanded by radius + 1. PS uses radius minus segment distance at `SV_POSITION.xy`, scaling coverage by `saturate(width)`; widths below one fade, `width <= 0` skips. |
| `6 triangle` | Screen `p1,p2` in `uv`, `p3` in `params.xy`. CPU bounds include a pixel on each side. PS takes the minimum signed edge-line distance at the pixel center, correcting by cross-product sign. Either winding works; zero signed area (including repeated vertices) gives zero coverage, not necessarily zero submissions. |
| `5 text_quad` | `layout_text` shares UTF-8 traversal with `measure_text`. Fractional advances, four-space tab stops, LF line breaks, CR ignored. The measured `(width, height)` is `(widest line advance, line count × line_height)`, not ink bounds. Even empty text with a valid atlas has one line. Ink starts at `pos + (lround(pen_x), line_top + ascent) + bearing`. DirectWrite atlas U+0020..U+00FF, `?` fallback, no shaping. |
| `8 rounded_quad` | Bounds as `0..3`, with the same one pixel margin. `params` holds the radii in pixels, clockwise from the top left, already reduced to fit. `clr` is the fill (top) color, `stroke_width` the border. `uv.xy` / `uv.zw` hold the bottom and border colors, two 12-bit channels per float (`high * 4096 + low`, scale 4080 = 16 × 255: 8-bit colors are exact, others within 1/8160); `uv.x < 0` means no fade, also recorded when both colors are equal. Coverage is the smaller of the exact box area and `saturate(d + 0.5)` over all four corner arcs. The border takes `outer − inner` coverage, the fill `inner`, added premultiplied in one output. Straight edges are exact. Arcs are a distance ramp, not the true area: measured on WARP, outer arcs from 2 px radius are within 0.07 of it, radii below 1 px up to 0.11, boxes narrower than 2 px up to 0.13, and a thin rotated remainder inside a border up to 0.22. |
| `9 indexed_path` | One straight RGBA paint per run, `pos=(0,0)`, `size=(1,1)`, rotation zero. No vertex margin; full coverage in the pixel shader fallback, rasterized triangle edges without analytic AA. |
| `7 image_quad` | An empty or stale handle records nothing. Full normalized UV rectangle, or that of `m_source`; signed size and a reversed UV axis mirror (no face culling); zero extent collapses the raster quad. `legacy_linear` ignores `params` and clamps only at the texture boundary. Scaled or unsnapped parts can mix neighbouring texels. |
| `10 linear_image_quad`, `11 nearest_image_quad` | Same mapping, then clamp interpolated UVs per axis to `[floor(min) + 0.5, ceil(max) - 0.5]` in texels before sampling level 0. `params` stores the normalized insets from left, top, right and bottom. Each nine-slice cell has its own limits. A fractional cut includes the straddling texel on both sides. |

## Sampling, alpha and parity

Glyphs and images interpolate `lerp(uv.xy, uv.zw, quad_pos)` into a single-mip `R8G8B8A8_UNORM` texture. `s0` point-clamp reads glyph alpha at whole-pixel placement and samples `nearest` images; `s1` linear-clamp filters other images. Public `XMFLOAT4` RGBA colors/tints are straight alpha in `[0,1]`.

- Shapes and text emit `(rgb × a, a)` with `a = clr.a × coverage`. Images start as straight RGBA8; `upload_image` premultiplies RGB as integer `(channel × alpha + 127) / 255` **before** filtering. The shader multiplies the sampled RGBA by `(tint.rgb × tint.a, tint.a)`.
- Both blend RGB **and alpha** with `ADD, ONE, INV_SRC_ALPHA`. Composition requests premultiplied alpha. Owned targets use RGBA8 UNORM (DX11 composition uses BGRA8 UNORM). No explicit transfer conversion or official gamma/linear-light contract; linear filtering does not establish one. External view formats matter.
- Both clear a caller's HWND with library-owned swapchain to transparent black; neither clears an external swapchain. Contract (P03-002.b): every library-owned chain, standalone included, gets one transparent black clear before draws, even on empty frames; ownership (`!hooked`), not HWND presence, selects it. No timing, overhead or flip-retention claim.

**Requirements, not current guarantees:** preserve adjacent batching, paint order and the fast path across specialized geometry/effects. Compare matching targets on both backends for overlapping alpha, mirrored images, reversed windings, thin strokes, clipped text and edge pixels. See [testing](testing.md) and [performance](performance.md).

**Open decisions ([roadmap](roadmap.md) P04–P05):** define float transform composition, stroke scaling, snap order, fractional clip rounding and color transfer. Drawing, measurement, clipping and inverse hit testing now share one frozen scale for the P04 descriptor calls (see [public API](public_api.md#descriptors-and-dpi-p04-implemented)); legacy integer calls are unscaled, and no monitor-change behavior is claimed.
