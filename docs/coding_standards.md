# FlashGUI coding standards

Prioritize correctness and stability, then rendering performance, visual quality, public API simplicity, maintainability, extensibility and minimal external dependencies, in that order. These are rules for changes, not claims that every historical file already conforms.

## Before editing

Read the neighboring declarations, definitions, callers, tests and project settings. Check what actually ships against the [roadmap](roadmap.md). Reuse the nearest suitable pattern; if it is an architectural limitation, explain the constraint and agree on a replacement contract before spreading it across modules. Keep the diff local. Avoid speculative abstractions, unnecessary rewrites, bulk formatting and new dependencies without a concrete need.

## Names and formatting

Use **snake_case** for all project-owned identifiers and filenames. No project-owned camelCase or PascalCase. Keep platform, external library and required entry-point names intact, e.g. `HWND`, `GetClientRect`, `DirectX::XMFLOAT4`, `ComPtr` and `WinMain`.

| Element | Rule and local examples |
| --- | --- |
| Classes | `c_` for behavior, ownership or invariants: `c_renderer`, `c_fonts`, `c_dx11_backend`. |
| Structures | `s_` for records and descriptors: `s_rect`, `s_draw_cmd`, `s_input_state`. A small value operation need not require a class hierarchy. |
| Member variables | `m_` for new members: `m_backend`, `m_draw_list`, `m_frame_open`. Initialize state explicitly. |
| Namespace, functions, parameters, locals | `fgui`, `push_clip_rect`, `buffer_count`, `line_top`. Follow local scope and parameter order. |
| Enums and constants | Match `shape_type`, `quad_outline`, `texture_capacity`, `first_texture_slot`. Preserve values shared with shaders. Prefer typed `constexpr` constants where practical. |
| Files | `.h` / `.cpp`, e.g. `draw_list.h`, `win32_input.cpp`. Use `dx11_` / `dx12_` for backend-specific files; keep common code independent of the backend. |

Preserve established exceptions rather than renaming callers opportunistically. `vec2i` and `vec2f` are math value types. `texture_handle` is a raw slot alias; `image_handle` and `font_handle` are `c_handle<kind>` aliases. The record field `s_draw_cmd::texture`, public `c_window` fields `handle`, `width` and `height`, and some DX12 members lack `m_`. Keep the prefix on new state. Do not restyle vendored files or generated output.

Indent with **tabs**. Put opening braces on the same line as the namespace, type, function or control statement. Keep local spacing, include grouping and line endings. In a PCH-enabled translation unit include `pch.h` first; public headers must bring their own dependencies. For example, this definition in [renderer.cpp](../flashgui/renderer.cpp) shows the naming, early return and comment style:

```cpp
void c_renderer::push_instance(const s_shape_instance& instance, texture_handle texture) {
	const s_rect& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();

	// fully clipped, it would only add a draw with an empty scissor
	if (scissor.empty())
		return;

	m_draw_list.push(instance, texture, scissor);
}
```

## Comments and public interfaces

Use short, lowercase-ish `//` remarks before or beside code to explain **why** a condition, lifetime or ordering matters. Avoid narration, decorative banners, long implementation essays and change-log comments such as “fixed”, “new”, “previously” or “updated”. Put durable design decisions in the project docs.

Use `/* ... */` blocks for public APIs with `@param`, `@brief` and `@return` where applicable. Document units, defaults, invalid inputs, borrowing, thread/frame boundaries and failure behavior where they affect callers. For example, from [flashgui_dx11.h](../flashgui/include/flashgui_dx11.h):

```cpp
/*
* @param hwnd - a valid window the caller owns. flashgui does not destroy it.
* @param buffer_count - swapchain buffer count.
* @param per_pixel_alpha - use a premultiplied composition swapchain instead of a plain HWND swapchain.
* @brief Creates a D3D11 device and swapchain for the caller's window.
* @return true on success or if D3D11 is already active, false otherwise.
*/
bool initialize_dx11(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);
```

- Keep public headers and core APIs **C++17-compatible**. C++20 conveniences must be optional. x64 projects build with `/std:c++latest`; private code such as `m_atlases.contains(h)` in [fonts.cpp](../flashgui/fonts.cpp) does not set the consumer language level. Don't expose newer syntax through inline definitions, defaults or transitive includes. Check with an actual C++17 consumer. Follow the parenthesized `(std::min)` / `(std::max)` pattern in public headers that may see Windows macros.
- Keep ordinary drawing calls short, discoverable and usable without internal knowledge. Preserve convenience calls and global access where practical; use explicit descriptors for advanced options. Prefer consistent argument ordering, explicit rectangles, floating-point geometry with explicit snapping, backend-independent colors and strongly typed handles in evolving interfaces. These are design goals, not replacements already available for `vec2i`, `XMFLOAT4` or integer handles.
- Avoid unnecessary implicit conversions, ambiguous overloads, heavy includes and leaked backend details. Try real call sites, including brace initialization and existing examples. Preserve source compatibility where practical. Document unavoidable changes, old and new usage, lifetime implications and migration in the [public API guide](public_api.md).

## Structure, ownership and errors

- Respect the [module boundaries](architecture.md). `c_renderer` coordinates frames and drawing; the current `s_draw_list` records ordered commands. `c_backend` isolates native graphics work in `c_dx11_backend` / `c_dx12_backend`. Keep typography, input and window management in their own components. Proposed context and resource owners are roadmap work. Don't make the renderer own every subsystem.
- The static renderer must work without widgets, effects or 3D. Keep optional paths, indexed geometry, persistent lists, layout, styles, animation and profiling modular. Separate widget behavior from appearance per the [design system](design_system.md). Embedded 3D is for UI content, not a general game engine.
- Prefer straightforward C++, explicit ownership and RAII. Use `std::unique_ptr` for sole heap ownership and `Microsoft::WRL::ComPtr<T>` for owned COM references. Raw pointers and views must have a clear borrowing interval. Distinguish retaining a COM reference from taking over presentation, resize or destruction. Never destroy a caller-owned HWND. Arrange destruction order for dependents before owners; `m_fonts` follows `m_backend` in [renderer.h](../flashgui/include/flashgui/renderer.h) because the font cache borrows it.
- Validate public inputs before dereferencing, narrowing, indexing or computing allocation sizes. Check handles, bounds, finite values and overflow where relevant. Prefer compile-time checks for static constraints. Publish state only after successful initialization; unwind partial work, including failed constructors. Define retry, cleanup and abandonment behavior, not just the success case.
- Check return values and `HRESULT`s. Preserve the entry point's error convention, e.g. [initialization](../flashgui/flashgui.cpp) reports construction failures and returns `false`; failed resource lookups return an empty handle (`nullptr`; raw `texture_handle` 0 internally). Respect documented no-draw and non-throwing paths. Report actionable context without spamming every frame. Do not ignore errors, swallow exceptions, suppress warnings to conceal problems, or ship placeholder methods or fake implementations.
- Keep recorded and submitted resources valid through their last GPU use. Separate logical invalidation from physical retirement; track in-flight descriptors, uploads, state transitions and backend completion through failure, resize, abandonment and shutdown. Use typed, generation-checked handles where supported; today's reusable numeric IDs are not stale-safe. Avoid routine GPU waits and readbacks, but never remove synchronization without proving safe reuse. See [resource lifetime](resource_lifetime.md).

## Rendering and verification

Preserve one ordered stream, transparency, layering and nested clipping. Batch adjacent compatible work only. Keep the instanced primitive path small; use specialized paths where justified rather than inflating every instance or shader. Maintain DX11/DX12 parity and document unavoidable differences. Keep drawing, measurement, clipping, transformations and hit testing consistent with the [rendering contracts](rendering_contracts.md).

- Reuse buffers and capacity, favor cache-friendly layouts, and avoid unnecessary allocation, copying, temporaries, inheritance, virtual calls and repeated calculations. Minimize draw, pipeline, texture, descriptor and synchronization changes without altering output. Measure representative frames, not just synthetic peak FPS; see [performance](performance.md).
- Check HLSL against CPU packing, alignment, semantics, interpolation, resource bindings, blending and both submission paths. Limit instructions, samples, divergent branches, register pressure, interpolated data, bandwidth and permutations. Preserve embedded bytecode; use [both shader generators](build.md), never edit bytecode by hand.
- Keep DirectWrite as the typography foundation. Share layout rules between drawing and measurement. As shaping evolves, cache shaped glyph IDs with face and rasterization data, not a presumed one-to-one codepoint map. Avoid reshaping/rasterizing unchanged text; account for fallback, combining marks, kerning, ligatures, wrapping, alignment and DPI.

Register added files in the project and filters. Preserve existing work and integration workflows. Keep experiments under `_scratch/<agent-name>/`; keep personal information and private paths out of source, docs and artifacts. Follow [agent coordination](agents.md), [build](build.md) and [testing](testing.md). Inspect the final diff, fix introduced errors and warnings, retain regression tests, update affected docs and request independent review for significant architecture, graphics, lifetime or synchronization changes. State what was and wasn't verified; never claim correctness or speed from intent alone.
