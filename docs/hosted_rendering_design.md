# Hosted rendering design (P17)

**Status (2026-12-21): revised after three independent reviews and their re-checks. Slices A, B and C (DX11 hosted) were accepted on 2026-12-22 (local evidence, WARP only); slice D (DX12 seams) was accepted on 2026-12-22. Slices E and F (DX12 hosted) are implemented, reviewed, accepted on 2026-12-22 for local evidence, WARP only; the null-descriptor check on hardware passed on 2026-12-23.** Acceptance evidence is from WARP. Two later runs on one graphics card passed the `hosted_hardware_*` cases, the null descriptor check among them: Debug, then Debug and Release with slice 1b installed ([handoff](handoff.md#first-graphics-card-run)). No performance was tested. Points that slice A and the DX11 tests found unclear were settled that day ([§17](#clarifications-of-2026-12-22)). The contract is the [owner requirements](hosted_rendering_requirements.md) (H1-H23); [§15](#15-requirements-coverage) maps each one to a section and [§17](#17-review-findings) each finding to its resolution.

| Review | Slices A to C | DX12 slices D to F |
| --- | --- | --- |
| Architecture | PASS WITH NOTES | FAIL, three medium findings |
| Public API | PASS WITH NOTES | same |
| Direct3D and lifetime | PASS WITH NOTES for B and C | FAIL, two medium findings, also for the state machine in A |
| Re-check, architecture | PASS WITH NOTES | PASS WITH NOTES |
| Re-check, Direct3D and lifetime | PASS WITH NOTES for the state machine in A | FAIL, one medium finding (R2-1) |

All findings of both rounds are resolved below. **[§4](#4-public-api) is frozen:** a change needs a new API review. A, B and C are accepted. D, E and F were accepted on 2026-12-22, after Phase 3 slice 1a; the GPU-safety review of E and F found R2-1 to R2-5 closed in the design and followed by the code ([§17](#17-review-findings)).

In hosted mode the application owns the device, recording, root target, synchronization and presentation. This design describes the original root pass. For the later P07 producer pass, including upload failures and clear-only lists, see [managed targets](hosted_rendering.md#managed-targets).

**The design in ten points:**

1. One hosted backend per API behind the existing `c_backend`. They share code with today's backends through three extracted pieces ([§3](#3-structure-and-seams)).
2. **FlashGUI touches the host's list or context only inside `end_frame_hosted` and `record_uploads_hosted`.** Drawing between begin and end only fills the existing CPU draw list. Abandoning a frame therefore has nothing native to undo, and glyphs first used in a frame can appear in that same frame.
3. A context needs no window. The frame supplies the size.
4. The public API is free functions on `c_context`, with D3D types only in the two backend headers. `c_renderer` does not change.
5. DX12: every frame has a **ticket**. The host reports what happened to it, normally with its own fence and value. Every `ok` begin must be settled, by a report for its ticket or by `report_idle` for all frames at once. A frame's memory is reused only after proof or an explicit host statement.
6. If no slot is free, begin returns `busy` (the GPU is behind) or `unreported` (reports are missing, waiting cannot help). FlashGUI never waits.
7. DX12 uploads are recorded into the host's list, outside any native render pass. No frame depends on a copy in another frame that has not been reported.
8. Resources carry the set of frames that use them. Unloading is immediate for the handle and deferred for the memory.
9. Checked shutdown refuses while work is unresolved. Unchecked destruction moves unresolved work to the Phase 3 custody table instead of freeing it.
10. DX11 hosted and the CPU parts can start now. DX12 hosted waited for Phase 3 slice 1a ([§12](#12-slices)).

**Contents:** [1 Today](#1-what-exists-today) · [2 Mode and context](#2-mode-and-context) · [3 Seams](#3-structure-and-seams) · [4 Public API](#4-public-api) · [5 DX12 completion](#5-dx12-completion) · [6 DX12 uploads](#6-dx12-uploads) · [7 DX12 recording](#7-dx12-recording) · [8 DX11](#8-dx11) · [9 Formats](#9-formats-and-samples) · [10 Shutdown](#10-destruction-shutdown-and-loss) · [11 Misuse](#11-lifecycle-misuse) · [12 Slices](#12-slices) · [13 Tests](#13-tests) · [14 Relations](#14-relation-to-other-work) · [15 Coverage](#15-requirements-coverage) · [16 Open](#16-open-questions-and-limits) · [17 Findings](#17-review-findings)

## 1. What exists today

Read from the working tree on 2026-12-21. The DX12, window and `flashgui.cpp` files were being edited for Phase 3 slice 1a at the time, so this section names symbols, not lines.

| Fact | Where | Consequence for hosted mode |
| --- | --- | --- |
| The closest existing mode is **external**: the host owns device, queue and swapchain. | `initialize_external_dx12`, `initialize_external_dx11` in [flashgui.cpp](../flashgui/flashgui.cpp) | It still needs a swapchain and a window, so it cannot draw to an offscreen target. |
| External DX12 creates allocators, lists, fences and an upload list, submits with `ExecuteCommandLists` and signals the host's queue. | `create_targets`, `create_upload_objects`, `end_frame`, `end_upload` in [dx12_backend.cpp](../flashgui/dx12_backend.cpp) | Prohibited by H4 and H6. A separate backend is needed, not a flag. |
| External DX11 records on a private deferred context and executes it with state restoration. | `begin_frame`, `end_frame` in [dx11_backend.cpp](../flashgui/dx11_backend.cpp) | Prohibited by H10.1. Restoration must be done explicitly. |
| The renderer hands one finished CPU list to `c_backend::submit` in `finish_frame`. No native draw happens earlier. | [renderer.cpp](../flashgui/renderer.cpp) | Makes point 2 above possible without touching drawing code. |
| `c_renderer` already accepts a null window: DPI falls back to 1, resize latching is skipped and client mapping is 1:1. | private constructor, `begin_frame`, `client_to_logical` | Works without a window. The public one-argument constructor binds the *global* window and must not be used. |
| `c_context` publishes only through `s_context_binding`, which requires a window. | `active`, `publish` | Hosted setup needs its own small path. |
| DX12 texture creation executes a copy and blocks; destruction flushes the queue. | `upload_texture`, `destroy_texture` | Cannot be reused. |
| DX11 texture creation needs only the device; destruction flushes and polls. | `upload_texture`, `destroy_texture` | Creation is reused, the flush is not. |
| Logical handles are generation-checked per renderer; unloads inside a frame are deferred until after submit. | [resources.h](../flashgui/resources.h), `release_texture` | Reused unchanged. |
| `s_frame_result` separates recording, issue and present. | [backend.h](../flashgui/backend.h) | Reused; [§4.4](#44-frame-results-and-statistics). |
| `fence_proven`, `loss_confirmed` and the custody table exist in the tree and were accepted with slice 1a on 2026-12-22. | [dx12_frame_resource.h](../flashgui/dx12_frame_resource.h), [dx12_custody.h](../flashgui/dx12_custody.h) | Reused by slices E and F. |

## 2. Mode and context

### 2.1 Render mode

```cpp
enum class render_mode : uint8_t { none, standalone, caller_window, external, hosted };
```

The mode is stored once in `c_backend` when a backend is created and never changes. `get_render_mode` returns it. It is for callers only: hosted functions recognize their context by `dynamic_cast` to the hosted backend class, as `s_context_binding::active` does today, so they do not need the stored mode and slice C does not wait for it. There is no separate `is_hosted()`, which would only repeat `get_render_mode(context) == render_mode::hosted`.

**Terms.** "Hosted" has been used loosely so far. From now on:

| Term | Meaning | Example |
| --- | --- | --- |
| caller window | the host owns a window, FlashGUI device and swapchain | `hosted_demo a` |
| external | the host owns device and swapchain, FlashGUI submits its own list | `hosted_demo b` |
| **hosted** | the host owns everything and FlashGUI records into its list or context | the new `embedded_demo` |

`hosted_demo` keeps its name. Slice J relabels it and the "hosted example" in [public API](public_api.md), and the comments of the external initializers point to `initialize_hosted`.

### 2.2 A context without a window

| Aspect | Hosted behavior |
| --- | --- |
| `get_window()`, `is_window_alive(context)` | `nullptr`, `false`. The host watches its own window. |
| Size | From each frame, frozen from begin to end. Layout code reads it from the host. Privately, `get_width` and `get_height` return the size of the last frame that was begun, and 0 before the first one, after `release_resources` or `resize`, and after device loss. Recording uses the frozen size, never these. |
| DPI | `set_dpi_scale`. `use_window_dpi` falls back to 1, as today without a window. |
| Mouse mapping | `client_to_logical` maps 1:1, then undoes the DPI scale. The host pushes target pixels. |
| Input | `context.get_input()`, unchanged. A `c_win32_input` of the host may feed it. Nothing is polled, and no window procedure or cursor is touched. |
| Timing | FlashGUI has no animation clock today. Long presses use the time at which a button was pushed. |
| Skipped frames | If begin does not return `ok`, no frame is open and no input is published. Pushed input stays pending for the next frame. |

### 2.3 Explicit contexts only

Hosted functions take a `c_context&`. **There are no overloads for the global `fgui::render`**, because global code relies on `render` and `window` being set together, and hosted mode has no window. Existing globals are untouched. A program that wants one global UI keeps one `c_context` and draws through `*context.get_renderer()`. The API review confirmed this.

### 2.4 Threads

One context may be used by one thread at a time, **reports included**. A host that submits on another thread hands the ticket back to the UI thread or takes a lock. A context may move between threads. Different contexts are independent, also on one device. In DX11 the host serializes the whole `end_frame_hosted` call with its other use of the immediate context.

**Shutdown from another thread:** join the thread that draws first. If it is in a call of the context, `shutdown_hosted` returns `busy` on both APIs, before it frees anything. That is a last guard, not a way to wait: between two calls the shutdown succeeds although that thread goes on. **Join, do not poll.** The `busy` for a fence value is another one, there trying again later is right; `std::cerr` tells them apart.

## 3. Structure and seams

### 3.1 Classes

```text
c_backend
├─ c_dx12_backend : s_dx12_inventory          unchanged behavior
├─ c_dx11_backend : c_dx11_pipeline           unchanged behavior
└─ c_hosted_backend                           size, armed frame, last result, no-op window calls
   ├─ c_dx11_hosted_backend : c_dx11_pipeline
   └─ c_dx12_hosted_backend : s_hosted_inventory
                              c_hosted_frames   tickets and states, no D3D
                              c_hosted_uploads  use masks and readiness, no D3D
```

`c_hosted_backend` exists because both hosted backends need the same answers for calls that make no sense here: `post_present`, `wait_for_gpu` and `set_vsync` do nothing; `release_resources` and `resize` set the *reported* size to 0 without touching an open frame. That makes `recreate_swapchain_buffers(context)` return `false` without a special case. It also declares virtual `report_completed`, `report_discarded`, `report_idle`, `info` and `upload_pending`, **whose default bodies are the DX11 answers** of [§11](#11-lifecycle-misuse), so every function in `hosted.h` is defined once C lands.

Slice 1a adds two non-virtual queries to `c_backend`, `stopped()` and `accepts_uploads()`. Their defaults are right for hosted backends, which never quarantine and handle loss themselves, so nothing is overridden. D's author checks this again on the accepted 1a source, together with "no `c_renderer` change".

| New private file | Content |
| --- | --- |
| `hosted_backend.h` | `c_hosted_backend` |
| `hosted_frames.h` (A) | `c_hosted_frames`: slots, tickets and state machine of [§5.2](#52-states). CPU only, no D3D types. |
| `hosted_uploads.h` (E) | `c_hosted_uploads`: use masks and readiness of [§5.4](#54-reuse-and-retirement) and [§6.2](#62-one-copy-per-unreported-frame). CPU only as well, but **not** part of A, because DX11 needs none of it. |
| `hosted.cpp` | the free functions of [§4](#4-public-api) |
| `dx11_pipeline.h/.cpp`, `dx11_hosted_backend.h/.cpp` | shared DX11 part; hosted DX11 |
| `dx12_pipeline.h/.cpp`, `dx12_hosted_backend.h/.cpp`, `dx12_hosted_inventory.h` | shared DX12 part; hosted DX12 |

### 3.2 DX11 seam: `c_dx11_pipeline`

A base class, as Phase 3 does with `s_dx12_inventory`, so **member names in `c_dx11_backend` stay the same**.

| Member of `c_dx11_pipeline` | From `c_dx11_backend` | Changed |
| --- | --- | --- |
| `m_device`, shaders, input layout, blend, rasterizer, depth-stencil, samplers, quad buffers, `m_projection`, `m_instances`, `m_instance_bytes`, `m_textures` and its slot constants | the same members | no |
| `create_pipeline()`, `upload_texture()` | the same functions | no |
| `HRESULT upload_buffer(context, buffer, data, bytes)` | `upload_buffer` | context parameter |
| `HRESULT upload_projection(context, width, height)` | matrix and `upload_buffer` call in `begin_frame` | context parameter |
| `void bind(context, target, width, height, stats)` | from `OMSetRenderTargets` to the `m_pipeline_binds` count in `begin_frame` | context parameter |
| `HRESULT reserve_instances(bytes, stats)` | `prepare_instances` | returns the `CreateBuffer` result instead of calling `frame_failed` |
| `void replay(context, list, width, height, stats)` | from `IASetVertexBuffers` to the end of the loop in `submit` | context parameter |

`c_dx11_backend::prepare_instances` remains as `return !frame_failed(reserve_instances(bytes, frame_stats()), "grow the instance buffer");`. `submit` keeps its checks, both failure messages, their order and the dropped-instance accounting. The context is the deferred one today and the host's immediate one in hosted mode.

`frame_failed`, `create_texture`, `destroy_texture`, `flush_queue` and `wait_for_gpu` stay in `dx11_backend.cpp`, because [dx11_wait_policy.py](../tests/dx11_wait_policy.py) extracts them from there.

### 3.3 DX12 seams

| Piece | From | Notes |
| --- | --- | --- |
| `s_instance_heap`, base of `s_frame_resource` | upload heap members, `remaining`, `push_bytes`, `create_upload_heap`, `grown_size` | Names stay. `grow`, `retired_heaps`, allocator, list and fence stay in `s_frame_resource`. |
| `create_quad_pipeline(device, root_signature, shaders, format, samples)` | input layout and PSO builder calls in `create_pipeline` | `create_pipeline` remains and calls it. |
| `replay_draw_list(list, geometry, draw_list, instance_count, pick_texture, stats)` | from `IASetPrimitiveTopology` to the end of the loop in `submit` | A template. `pick_texture` maps a command's texture to the descriptor index to bind; in `c_dx12_backend` that applies the dead-texture rule. No virtual call per draw. |

### 3.4 Small additions to shared files

| File | Addition | Slice |
| --- | --- | --- |
| `resources.h` | in `s_backend_access`: `static bool frame_open(const c_renderer&) noexcept` and `static std::unique_ptr<c_renderer> make_renderer(std::unique_ptr<c_backend>, c_input&, s_context_config)`. The second is declared here and defined in `hosted.cpp`, because `tests/resource_owners.py` compiles this header without a complete `c_backend`. It passes a null window to the private constructor. | C |
| `resources.h` | `acquire_owner` becomes a free function, so a ticket owner is the same kind of identity. `c_hosted_frames` takes the owner as a constructor argument, so A does not need this. | E |
| `resources.h` | in `s_backend_access`: `static const s_draw_list& draws(const c_renderer&) noexcept`, so that `record_uploads_hosted` knows what this frame has drawn so far ([§6.2](#62-one-copy-per-unreported-frame)) | E |
| `include/flashgui.h` | `friend struct s_hosted_access;` below `friend struct s_context_binding;` in `c_context`. No layout change. | C |
| `include/flashgui.h` | `render_mode` and both `get_render_mode` declarations | D |
| `backend.h` | `render_mode m_mode = render_mode::none;` with an accessor in `c_backend` | D |
| `flashgui.cpp` | one assignment after `std::make_unique` in each of the three backend lambdas, in `initialize_dx12_renderer`, `initialize_external_dx12` and `initialize_dx11_renderer`; the two `get_render_mode` definitions | D |
| `hosted_backend.h` | the constructor of `c_hosted_backend` sets `render_mode::hosted` | D |

**A, B and C need no line in `backend.h`, `flashgui.cpp`, `renderer.*`, `fonts.*`, `window.*` or `dx12_*`**, the files of slice 1a. `renderer.*`, `fonts.*`, `window.*` and all shaders are not changed by any slice.

### 3.5 Proof that the seams preserve behavior

Each extraction is its own change, contains nothing else and must show, against the pinned source before it:

1. **Identical ordered native calls with arguments** for standalone, caller-window and external mode, healthy and under the existing fault controls, which stay red or green in the same places.
2. Identical exact pixels and `s_frame_stats` counts in the existing suites, Debug and Release.

**DX11 (B).** No tracer exists yet. `agent-14` first writes the DX11 hooks of [§13.3](#133-ownership-enforcement) and records the build before the seam; the build after it must match.

**DX12 (D).** The existing matrices cannot run on the source D starts from: they refuse anything but their pinned copies. So D begins with a step of its own, **D0, owned by `agent-14`**, before `agent-9` edits anything:

1. Freeze the accepted 1a source with its Debug and Release archives.
2. Re-pin `native_resize` (whose pins `native_completion` shares), `native_upload`, `native_recording --reset` and `native_standalone` to it. If 1a's acceptance already did this, only verify the hashes.
3. Record caller-window and external results and call orders there. That is D's "before". Every difference from the old baselines must be explained by 1a.
4. After D, extend the instrumentation to `dx12_pipeline.*`, have the changed pins reviewed, and compare.

**Tools that list or pin these sources** and are updated with the slice that breaks them: `tests/native_recording/run.py` (19 `m_deferred->` sites), `benchmarks/controls` (`variant.delta`, `prepare.py`), `tests/header_checks.py`, `tests/font_initialization.py`.

## 4. Public API

**Frozen on 2026-12-21.** C++17. Names follow [coding standards](coding_standards.md). Every call that can fail returns an `s_hosted_result`, which the compiler warns about if ignored. The declarations and examples in this section were compiled against the current headers (MSVC, `/std:c++17 /permissive- /W4 /WX`, with and without `NOMINMAX`). That checked syntax and overloads only, before anything behind them existed.

### 4.1 `flashgui/hosted.h` (new, no D3D types)

Included by both backend headers.

```cpp
#pragma once
#include <cstdint>

#include "handles.h"

// hosted rendering: the application owns device, recording, root target, submission and presentation.
// serialize every call on one context, drawing and reports included, also when another thread submits
namespace fgui {
	class c_context;

	enum class hosted_status : uint8_t {
		ok,
		skipped,             // zero-sized target, no frame was opened
		busy,                // the gpu has not reached a reported fence value yet, try again later. or another thread, see shutdown_hosted
		unreported,          // frames wait for a report, trying again does not help
		not_initialized,
		already_initialized,
		wrong_mode,          // not a hosted context, or hosted on the other api
		invalid_argument,
		device_mismatch,
		unsupported_device,
		unsupported_format,  // format or sample count
		frame_open,
		no_frame,
		invalid_ticket,      // from another context or an earlier initialization
		already_reported,
		limit_reached,       // D3D12 setup: too many contexts or too much retained in this library copy, or m_memory_limit is too small
		device_lost,
		failed               // see m_error and the debug output
	};

	/*
	* @brief Names one D3D12 frame in its reports. Copyable, never reused. Always empty on D3D11.
	*/
	class c_hosted_ticket {
	public:
		constexpr c_hosted_ticket() noexcept = default;
		explicit constexpr operator bool() const noexcept { return m_owner != 0; }
		friend constexpr bool operator==(const c_hosted_ticket& a, const c_hosted_ticket& b) noexcept {
			return a.m_owner == b.m_owner && a.m_serial == b.m_serial;
		}
		friend constexpr bool operator!=(const c_hosted_ticket& a, const c_hosted_ticket& b) noexcept { return !(a == b); }

	private:
		friend class c_hosted_frames;
		constexpr c_hosted_ticket(uint64_t owner, uint64_t serial) noexcept : m_owner(owner), m_serial(serial) {}

		uint64_t m_owner = 0;
		uint64_t m_serial = 0;
	};

	struct [[nodiscard]] s_hosted_result {
		hosted_status m_status = hosted_status::failed;
		int32_t m_error = 0;              // HRESULT behind the status, if any
		c_hosted_ticket m_ticket{};       // begin and end return the same one
		uint32_t m_missing_draws = 0;     // end: draw commands whose texture has no copy in this frame's lists
		uint32_t m_uploads = 0;           // texture copies recorded for this frame so far. execute its lists again only if the value from end is 0
		uint64_t m_dropped_instances = 0; // end: the instance buffer could not grow

		explicit operator bool() const noexcept { return m_status == hosted_status::ok; }
	};

	struct s_hosted_info { // D3D12, zero on D3D11. asks no fence: one that passed since the last begin, report or shutdown can still count
		uint32_t m_frame_slots = 0;
		uint32_t m_unreported = 0;        // ended or abandoned, waiting for a report
		uint32_t m_in_flight = 0;         // submitted with a fence value
		uint32_t m_unknown = 0;           // submitted without one
		uint32_t m_pending_uploads = 0;
		uint32_t m_retiring_textures = 0; // unloaded, still used by unresolved frames
	};

	/*
	* @brief Replays the frame into the host's list or context, the only call that binds state. Closes the frame whatever it
	* returns. If drawing throws, call get_renderer()->abandon_frame() instead, or every later begin returns frame_open.
	* On D3D12 report every frame whose begin returned ok, also after a failed end, an abandoned or an empty frame.
	* report_submitted may follow itself to change a fence value that has not passed. report_idle settles all frames at once.
	*/
	s_hosted_result end_frame_hosted(c_context& context) noexcept;

	/*
	* @brief For hosts without a fence: the gpu has finished every execution of this frame's lists and none will follow.
	* flashgui cannot check that. If it is wrong, memory the gpu still uses is freed.
	* Close first: see report_discarded.
	* @return already_reported for a frame that has a fence value, only the fence counts then. ok for an empty ticket.
	*/
	s_hosted_result report_completed(c_context& context, c_hosted_ticket ticket) noexcept;

	/*
	* @brief None of this frame's lists was or ever will be executed, for example because Close failed. Its uploads are
	* recorded again. The same warning applies.
	* Close or release every list with this frame's commands first, even just a managed target clear or uploads. The debug
	* layer does not always notice an open list. If Close failed, the list may be released later, but never closed again.
	* If nothing was recorded, only the report is needed.
	* @return ok also for an empty ticket.
	*/
	s_hosted_result report_discarded(c_context& context, c_hosted_ticket ticket) noexcept;

	/*
	* @brief Settles every frame at once, for lost tickets and before shutdown: each list with this context's commands
	* (even a managed clear alone) has finished executing or will never be executed. The same warning applies.
	* Close first: see report_discarded, for the lists of all these frames.
	* @return busy while a reported fence value has not passed, then the call settles nothing itself. Wait for it, or withdraw
	* it with report_submitted if it never will.
	*/
	s_hosted_result report_idle(c_context& context) noexcept;

	/*
	* @brief Never waits. ok if everything was released or nothing was initialized. busy and unreported change nothing, the
	* context stays usable. Join the thread that draws first, as for c_context::shutdown.
	* @return busy, on D3D11 too, and a line on std::cerr: another thread is in a call of this context. Join it, never try again
	* until it works: between two calls nobody can see whether that thread goes on. busy without that line, D3D12 only: the gpu
	* has not reached a reported fence value yet, trying again later is right.
	* frame_open: also for a frame that another thread left open. As soon as no thread is in a call of this context, any one may
	* end it with get_renderer()->abandon_frame(). On D3D12 it has to be reported then, like every frame.
	* After a device loss it can be ok with unreported frames. On D3D12 do this before it, and before context.shutdown() or the
	* destructor: close or release their lists as for report_discarded, then release the last reference to the command queue,
	* swapchains created on it included. Work still queued there can otherwise crash the process.
	*/
	s_hosted_result shutdown_hosted(c_context& context) noexcept;

	s_hosted_info get_hosted_info(const c_context& context) noexcept;

	/*
	* @brief True until a frame with this image's or font's upload was reported submitted or completed. Always false on D3D11.
	*/
	bool is_upload_pending(const c_context& context, image_handle image) noexcept;
	bool is_upload_pending(const c_context& context, font_handle font) noexcept;
}
```

`m_uploads` is the total of the frame: `end_frame_hosted` includes what `record_uploads_hosted` recorded before, since a host with native passes may use one list for both. It is filled in whatever the status is, and is 0 on D3D11.

`m_dropped_instances` counts only what was lost because the instance buffer could not **grow**: on D3D11 every instance of the frame, since nothing is drawn then, on D3D12 those behind the prefix that fits. After any other failure it is 0, **on D3D11 a failed `Map` included**; `m_status` and `m_error` describe that one. On D3D12 mapping the new heap is part of growing it, so its failure counts.

`is_upload_pending` describes when the staging copy is no longer needed, not visibility: a pending image already draws in every frame that uploads it ([§6.2](#62-one-copy-per-unreported-frame)).

`flashgui.h` adds `render_mode` ([§2.1](#21-render-mode)), `render_mode get_render_mode() noexcept` and `render_mode get_render_mode(const c_context& context) noexcept` (slice D).

Counts follow every call on the context at once; only a fence that has passed shows at the next begin, report, shutdown or load into a full texture table.

### 4.2 Backend headers

Both headers add `#include "flashgui/hosted.h"`. `flashgui_dx11.h` forward-declares the three interfaces in the global namespace instead of including `<d3d11.h>`. The other declarations are inside namespace `fgui`.

```cpp
// flashgui_dx11.h, global namespace
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
```

```cpp
// flashgui_dx11.h
struct s_hosted_dx11_config {
	ID3D11Device* m_device = nullptr;         // retained until shutdown
	ID3D11DeviceContext* m_context = nullptr; // its immediate context, retained until shutdown
};

struct s_hosted_dx11_frame {
	ID3D11RenderTargetView* m_target = nullptr; // borrowed until the frame ends. format and samples are read from it
	uint32_t m_width = 0;                       // 0 skips the frame
	uint32_t m_height = 0;
};

s_hosted_result initialize_hosted(c_context& context, const s_hosted_dx11_config& config) noexcept;

/*
* @brief Opens a frame, draw through context.get_renderer(). Binds nothing. No report is needed on D3D11.
*/
s_hosted_result begin_frame_hosted(c_context& context, const s_hosted_dx11_frame& frame) noexcept;
```

```cpp
// flashgui_dx12.h
struct s_hosted_dx12_config {
	ID3D12Device* m_device = nullptr;           // retained until shutdown
	uint32_t m_frame_count = 3;                 // 1..16, the host's frames in flight times its ui passes per frame
	DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN; // required, the format of the render target view
	uint32_t m_sample_count = 1;                // quality 0 only
};

// where end_frame_hosted is called
enum class hosted_pass : uint8_t {
	none,  // outside BeginRenderPass and EndRenderPass
	native // inside: the host's pass has bound the target, and uploads need record_uploads_hosted before it
};

struct s_hosted_dx12_frame {
	ID3D12GraphicsCommandList* m_list = nullptr; // open DIRECT list, borrowed until the frame ends
	D3D12_CPU_DESCRIPTOR_HANDLE m_target{};      // rtv in RENDER_TARGET state, ignored in a native pass
	uint32_t m_width = 0;                        // 0 skips the frame
	uint32_t m_height = 0;
	DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;  // only if this target differs from the config
	uint32_t m_sample_count = 0;                 // only if this target differs from the config
	hosted_pass m_pass = hosted_pass::none;
};

/*
* @brief Also needed to recover from a device loss if a context was destroyed, or context.shutdown() called, with frames
* unresolved: what it left holds the lost device, and D3D12CreateDevice can fail until that is gone. Before releasing the
* lost device, close or release its lists and release the command queue as for shutdown_hosted, then call this once with
* that device and an empty context. It returns device_lost and frees what was left. Only after a removal reason that
* GetDeviceRemovedReason does not document, that stays until the process ends.
*/
s_hosted_result initialize_hosted(c_context& context, const s_hosted_dx12_config& config) noexcept;

/*
* @brief Opens a frame, draw through context.get_renderer(). Records nothing. Keep m_ticket and report what happened to
* the frame: report_submitted, report_discarded or report_completed.
*/
s_hosted_result begin_frame_hosted(c_context& context, const s_hosted_dx12_frame& frame) noexcept;

/*
* @param list - open DIRECT list outside any native render pass, with predication disabled. It has to be executed before
* this frame's draws, and only together with them.
* @brief Records the uploads this frame still needs. Call after drawing, before BeginRenderPass. Only hosted_pass::native
* needs it: without it new text and images stay invisible, see m_missing_draws.
*/
s_hosted_result record_uploads_hosted(c_context& context, ID3D12GraphicsCommandList* list) noexcept;

/*
* @param fence - signaled only by the queue that executed the lists, to a value it reaches after the last of them. The
* Signal may follow this call. Retained until it passed, or released when replaced or withdrawn. nullptr and 0 if completion is not known.
* @brief Call after ExecuteCommandLists returned. A second call may supply, replace or withdraw a value that has not passed,
* for example after a failed Signal.
* @return ok also for an empty ticket, so it can follow every submission.
*/
s_hosted_result report_submitted(c_context& context, c_hosted_ticket ticket, ID3D12Fence* fence, UINT64 value) noexcept;
```

### 4.3 What the owner's sketch had and this does not

| Sketch | Decision |
| --- | --- |
| Graphics queue | Dropped. FlashGUI submits nothing and needs no timestamp frequency. |
| RTV heap | Dropped. The host's CPU descriptor is read when `OMSetRenderTargets` is recorded. |
| Frame index | Dropped. An index proves nothing (H9.1); the ticket replaces it and FlashGUI chooses its own slot. |
| `hosted_resize(width, height)` | Dropped. Every frame carries its size, so a second source could only disagree with it. |
| `is_hosted()` | Covered by `get_render_mode`. |
| `begin_frame_hosted`, `end_frame_hosted`, `shutdown_hosted` | Kept, with a context and a result. |

A public frame state query and a reason for discarding were in the first version and are gone: the states stay private ([§5.2](#52-states)), and both reasons led to the same behavior.

**ODR and ABI.** `c_renderer`, `c_context` and `s_context_config` keep their layout. The structs with D3D types are defined only in the backend headers, no common declaration depends on which of them was included, and no macro changes a type. Two hosted structs with the same purpose have different names, so including both headers is safe. With both included, `begin_frame_hosted(ui, {})` is ambiguous and does not compile, which is harmless.

### 4.4 Frame results and statistics

Hosted backends fill the existing `s_frame_result`: `m_recording` becomes `recording`, then `closed` after recording into the host's list or `discarded`; `m_issued` is true for DX11 and false for DX12, because FlashGUI cannot see the submission; `m_present` is `external`. `m_quarantined` is never set.

`s_frame_stats` works as today, except: `m_submitted` means *recorded for the host*, GPU timing is unavailable and adds one `m_gpu_missing` per recorded frame, as in external DX11, and wait and present times are 0. Its `m_dropped_instances` keeps its wider meaning, every instance offered to submit but not drawn, so after a failed `Map` on DX11 it counts the whole frame while the field in `s_hosted_result` is 0 ([§4.1](#41-flashguihostedh-new-no-d3d-types)).

A hosted frame that ends with an **empty draw list counts as submitted**, with its `m_gpu_missing`, as in external DX11. Slice E does the same on DX12. A frame that end closes with `failed` for an upload, or with `device_lost`, counts as `m_skipped`, which [frame_stats.h](../flashgui/include/flashgui/frame_stats.h) defines as *ended without submission*. `m_abandoned` stays for frames that the caller abandoned or that an exception ended. If the loss came after the draws, the draw counters still show them.

### 4.5 Minimal examples

DX12. The host has already waited for its own frame slot, as every ring does:

```cpp
#include <flashgui_dx12.h>

bool start_ui(fgui::c_context& ui, ID3D12Device* device, DXGI_FORMAT target_format) {
	fgui::s_hosted_dx12_config config;
	config.m_device = device;
	config.m_format = target_format;
	config.m_frame_count = 3; // at least the host's frames in flight
	return static_cast<bool>(fgui::initialize_hosted(ui, config));
}

// the list is open, the target is in RENDER_TARGET and already holds the host's scene
fgui::c_hosted_ticket record_ui(fgui::c_context& ui, ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, UINT width, UINT height) {
	fgui::s_hosted_dx12_frame frame;
	frame.m_list = list;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	const auto begun = fgui::begin_frame_hosted(ui, frame);
	if (begun.m_status == fgui::hosted_status::unreported)
		OutputDebugStringA("a frame was never reported\n"); // a host bug, the ui stays away until it is fixed
	if (!begun)
		return {}; // minimized, busy or lost: this frame has no ui

	fgui::c_renderer& draw = *ui.get_renderer();
	draw.draw_quad({ 16, 16 }, { 240, 48 }, { 0.1f, 0.12f, 0.15f, 0.9f });
	draw.draw_text("Hosted", { 28, 28 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	if (!fgui::end_frame_hosted(ui))
		OutputDebugStringA("the ui was not drawn\n");
	return begun.m_ticket; // to be reported either way
}

// the host rebound its own heaps, root signature and pipeline after record_ui and finished its list
bool submit(fgui::c_context& ui, fgui::c_hosted_ticket ticket, ID3D12CommandQueue* queue, ID3D12GraphicsCommandList* list, ID3D12Fence* fence, UINT64 value) {
	if (FAILED(list->Close())) {
		(void)fgui::report_discarded(ui, ticket);
		return false;
	}
	ID3D12CommandList* lists[] = { list };
	queue->ExecuteCommandLists(1, lists);
	if (FAILED(queue->Signal(fence, value))) {
		(void)fgui::report_submitted(ui, ticket, nullptr, 0); // executed, completion unknown
		return false;
	}
	return static_cast<bool>(fgui::report_submitted(ui, ticket, fence, value));
}

// the host has waited for its queue, closed or released every list and will not submit any it recorded earlier.
// after a device loss it has released its swapchains and its queue instead of waiting
bool stop_ui(fgui::c_context& ui) {
	(void)fgui::report_idle(ui); // only needed if a ticket was lost, shutdown tells whether it helped
	return static_cast<bool>(fgui::shutdown_hosted(ui));
}
```

DX11 has no reports:

```cpp
#include <flashgui_dx11.h>

bool start_ui(fgui::c_context& ui, ID3D11Device* device, ID3D11DeviceContext* immediate) {
	fgui::s_hosted_dx11_config config;
	config.m_device = device;
	config.m_context = immediate;
	return static_cast<bool>(fgui::initialize_hosted(ui, config));
}

bool draw_ui(fgui::c_context& ui, ID3D11RenderTargetView* target, UINT width, UINT height) {
	fgui::s_hosted_dx11_frame frame;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	if (!fgui::begin_frame_hosted(ui, frame))
		return false; // minimized or lost

	ui.get_renderer()->draw_text("Hosted", { 28, 28 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	return static_cast<bool>(fgui::end_frame_hosted(ui)); // the host's state is back in place
}
```

### 4.6 Ownership

| Host object | Reference | Must stay valid |
| --- | --- | --- |
| DX12 and DX11 device, DX11 immediate context | retained | – |
| DX12 command list | borrowed | from begin (or the upload call) until the frame ends |
| DX12 RTV descriptor | read once | until `end_frame_hosted` returns |
| DX11 render target view | borrowed; bound only during `end_frame_hosted` | from begin until end |
| Render target resource | none | the host's own rules |
| Host fence | retained from the report until that frame is resolved | – |
| Queue, allocator, swapchain, window, descriptor heaps | never seen | – |

Every retained reference is released at shutdown or, if work is unresolved, with the custody entry.

## 5. DX12 completion

### 5.1 Options

D3D12 lists [hold no references](https://learn.microsoft.com/en-us/windows/win32/direct3d12/recording-command-lists-and-bundles) to what they use, so FlashGUI must know when each recorded frame can no longer be executed or read.

| Option | For | Against | Used |
| --- | --- | --- | --- |
| Host fence and value | The GPU itself is the evidence; the same strict test as Phase 3; polling never blocks | The host must pass the right point | **Yes, the normal path** |
| Submission token | Ties a report to one recording; catches double, foreign and stale reports | Proves nothing alone | **Yes, the ticket** |
| Explicit completion notice | Works for engines that hide their fences | A statement, not evidence | **Yes, the fallback** |
| Checked slot availability | Natural backpressure | Needs one of the above to free a slot | **Yes, `busy` and `unreported`** |
| Context-wide idle statement | Recovers from lost tickets | A statement | **Yes, `report_idle`**, refused if a fence contradicts it |
| Caller-confirmed abandonment | The only way to learn that a list was dropped | A statement | **Yes, `report_discarded`** |
| Frame index or fixed frame delay | Simple | Proves nothing | No |
| Private fence signaled by FlashGUI | Independent of the host | Needs a queue and a submission | No, prohibited |

### 5.2 States

One slot per frame. A slot owns one instance heap and one region of descriptors. The states are private.

| State | Meaning |
| --- | --- |
| `free` | nothing refers to the slot |
| `recording` | begin returned `ok` |
| `recorded` | ended or abandoned, waiting for its report |
| `submitted` | executed, with a fence point |
| `unknown` | executed, completion not known |

**Every transition, by call.** "Free" means that everything the frame used is released from it. A point is proven or not at the moment of the call.

| State before | `report_submitted` with a point | `report_submitted(nullptr, 0)` | `report_completed` | `report_discarded` | `report_idle` |
| --- | --- | --- | --- | --- | --- |
| `recording` | `frame_open` | `frame_open` | `frame_open` | `frame_open` | `frame_open` |
| `recorded`, nothing reached a host list | `ok`, free | `ok`, free | `ok`, free | `ok`, free | free |
| `recorded` | `ok`, `submitted` | `ok`, `unknown` | `ok`, free | `ok`, free | free |
| `unknown` | `ok`, `submitted` | `already_reported` | `ok`, free | `already_reported` | free |
| `submitted`, not proven | `ok`, **point replaced** | `ok`, `unknown` | `already_reported` | `already_reported` | `busy`, **nothing changes in any slot** |
| `submitted`, proven; or reported earlier | `already_reported` | `already_reported` | `already_reported` | `already_reported` | free |

Other rules:

- Begin takes a free slot. The end and abandon calls lead to `recorded`, **also if nothing was recorded**. So every `ok` begin must be settled, without exception, and a missing report shows up even with an empty UI. Such frames never hold up `shutdown_hosted`, because nothing refers to them.
- **Begin, every report including `report_idle`, and shutdown first free the slots whose point has passed.** A report does so right after the ticket identity check, so one that is refused by then looks at neither the device nor a fence. The table and every "nothing changes" in this document describe what happens after that. So a `busy` `report_idle` may have freed proven slots, but no other.
- **Only the host's reports and a passed fence free a slot.** Time, frame counts, new frames, or how many slots are taken never do.
- No free slot: `busy` if at least one frame is `submitted`, since its fence will free it; otherwise `unreported`, which is also written to the debug output once per context. `shutdown_hosted` chooses between the two in the same way.
- FlashGUI looks at fences only in begin, in reports, in `create_texture` when all texture slots are taken, and at shutdown. It never registers an event and never waits.
- **Proof** is Phase 3's `fence_proven`: `0 < value <= GetCompletedValue() < UINT64_MAX` and the device reports `S_OK`. A fence that reads `UINT64_MAX` on a healthy device proves nothing.
- A ticket holds a per-lifetime owner identity and a 64-bit serial that is never reused. A serial that was issued but is in no slot was reported before.
- Device loss is a state of the context, not of a slot ([§10.3](#103-device-loss)).

**Order of checks in a report, on both APIs:** empty ticket (`ok`, whatever the context is), initialized, hosted, ticket identity, open frame, device loss, fence arguments, then the table. `report_idle` has no ticket: it starts with the second check and skips the identity.

**Ticket identity comes before device loss.** A ticket from another context or an earlier initialization is `invalid_ticket` even on a lost device, because the loss of this device says nothing about a frame that was never recorded here. The DX12 report functions therefore ask `owns()` first. `find()` alone is not enough: it returns `capacity` for a foreign ticket and for an own one that was already reported. The own one gives `already_reported`, or `device_lost` after a loss. DX11 issues no tickets, so there every nonempty one is `invalid_ticket`.

Private interface, so that slices A and E agree:

```cpp
// hosted_frames.h, private. no d3d, no lock, never blocks. bit n of a mask is slot n
class c_hosted_frames {
public:
	static constexpr uint32_t capacity = 16;
	enum class state : uint8_t { free, recording, recorded, submitted, unknown };

	struct s_change {
		hosted_status m_status = hosted_status::ok;
		uint32_t m_executed = 0; // left recorded because it was submitted
		uint32_t m_resolved = 0; // now free
	};

	c_hosted_frames(uint64_t owner, uint32_t slots); // throws std::invalid_argument for owner 0

	// the caller hands in proven points through passed() before every other call except cancel and end
	hosted_status begin(uint32_t& slot, c_hosted_ticket& ticket) noexcept; // ok, busy, unreported, frame_open, or failed once no serial is left
	void cancel(uint32_t slot) noexcept;             // begin failed later on, no report is owed
	void end(uint32_t slot, bool recorded) noexcept; // true also if only record_uploads_hosted recorded
	s_change submit(c_hosted_ticket ticket, bool has_point) noexcept;
	s_change complete(c_hosted_ticket ticket) noexcept;
	s_change discard(c_hosted_ticket ticket) noexcept;
	s_change idle() noexcept;
	void passed(uint32_t slot) noexcept;
	hosted_status shutdown_status() const noexcept;  // ok, busy, unreported or frame_open
	state get_state(uint32_t slot) const noexcept;
	bool owns(c_hosted_ticket ticket) const noexcept;     // issued here, reported or not
	uint32_t find(c_hosted_ticket ticket) const noexcept; // capacity if it is in no slot
};
```

**Invariants of the DX12 backend.** Each one alone keeps memory alive that a list still uses:

- **Freeing a slot clears its fence and value.** `resolve()` does this for every slot in `m_resolved` or passed by its fence. A fence left behind would prove the slot's *next* frame.
- ***Copied by* is part of *used by*** ([§5.4](#54-reuse-and-retirement)). `resolved()` visits only textures that the slot uses, so a copy outside that mask would never be released, and an unload would free the texture slot at once.
- **`m_listed` has the slot's bit exactly if that frame reached a host list,** and `end()` gets the same value for `recorded`. Checked shutdown asks the state machine, the handover to custody asks `m_listed`; if they differ, one of them frees memory that a list still refers to.

**Duties of slice E:**

- **Catch the constructor's exception.** Owner 0 would make every ticket empty and every report a silent `ok`. The host did not pass that value, so `initialize_hosted` returns `failed`, not `invalid_argument` ([§10.4](#104-partial-initialization-and-reinitialization)).
- **Pass `recorded` as true if any host list got anything from the frame,** uploads alone included, also when the frame is abandoned. Otherwise `shutdown_hosted` would free memory that a list still refers to.
- **Test both on the real backend:** `end(slot, true)` after `record_uploads_hosted` alone, and `shutdown_hosted` returning `unreported` for that frame ([§13.4](#134-lifetime-faults)). The tests of slice A use a stand-in for the backend and cannot show it.

`submit` and `complete` set the `m_executed` bit of a slot that was `recorded`; a slot that was `submitted` or `unknown` had it set before. A `recorded` slot that `discard` or `idle` frees may have uploads that never ran. `idle` cannot tell, and [§6.4](#64-abandonment-failure-and-unload) treats both the same.

### 5.3 What the host may do

| Host behavior | Result |
| --- | --- |
| Never reports | Every slot fills up; begin returns `unreported`. Nothing is reused or freed. |
| Lost a ticket | Finish or drop all lists with this context's work, then `report_idle`. |
| Lost the ticket of a frame whose reported value will never pass | `report_idle` stays `busy`, because FlashGUI cannot tell this from work that is still running. Once its queue is idle, the host signals that value on that fence from the same queue. A host that has neither ticket nor fence can only call `context.shutdown()`, which keeps the entry until exit. Keep the ticket until `Signal` succeeded. |
| Reports out of order | Accepted. |
| Reports on a frame that is already resolved | `already_reported`, nothing changes. A second report before that follows the table in [§5.2](#52-states). |
| Reports to the wrong context, or a ticket from before a reinitialization | `invalid_ticket`, nothing changes |
| `Signal` fails after the report, or the fence is replaced or rewound | A second `report_submitted` replaces the point. With `nullptr, 0` it withdraws it; the frame is then `unknown` and needs `report_completed`, `report_idle` or a new point. Do not send `nullptr, 0` after a valid point. |
| Passes a fence with value 0 or `UINT64_MAX`, a value without a fence, or a fence of another device | `invalid_argument` or `device_mismatch`. The frame keeps its state; report again. |
| Executes a frame's lists more than once | Allowed only if `m_uploads` from `end_frame_hosted` is **0**, one execution after the other as D3D12 requires. If a list holds several UI frames, all of them must have 0. Report a point only after the **last** execution; until then leave the frame unreported or `unknown`. |
| Executes them again although `m_uploads` is not 0, or the frame was abandoned | Not allowed: the copy and the barrier from `COPY_DEST` would no longer match the texture's state. |
| Uses several lists for one frame | **All of them execute, in recording order, or none does.** One report covers all, with a point after the last. If the upload list is dropped but the draw list runs, the textures have undefined contents. |
| Records several frames before submitting | Allowed, one slot each, submitted in any order. |
| Reports a frame while one of its lists is still **open**, and closes the list later | Not allowed, see the next rule. |

**Close first.** Before `report_discarded`, `report_completed` or `report_idle`, every list with draws, uploads or managed target clears of the frames they settle must be closed or released. The report frees the frame's copies at once, `shutdown_hosted` may then free the heap, root signature and pipeline, and D3D12 looks at all of them again in `Close`. Measured on WARP, on 2026-12-22:

| The host's list | After the report and shutdown |
| --- | --- |
| Closed before, then released, or reset and used again | nothing reported |
| Released while open, before or after the report | nothing reported |
| Still open, closed afterwards | error 921, "deleted prior to closing the command list ... can result in application instability" |
| `Close` had failed, then released | nothing reported. Its allocator can be reset once the list is released. |
| `Close` had failed, then closed again | error 921 |

A failed `Close` leaves the list **open**: it returns `E_FAIL` again, and so do `Reset` of the list and of its allocator. Releasing it is the only way out. The example in [§4.5](#45-minimal-examples) follows the rule, because it reports right after the failed `Close` and never closes that list again. `Reset` is no substitute for `Close`, since it fails on an open list. A frame that recorded nothing needs nothing. **The debug layer is no safety net:** in the API review it stayed silent for open lists of frames without uploads.

**Queue rule.** All frames of one context run on one DIRECT queue, and `report_submitted` follows `ExecuteCommandLists`. A list recorded after the report then always executes after the reported one.

**A valid point** comes from a fence that only this queue signals. Two honest-looking points are wrong: a fence that another queue also signals, and one that is advanced by `ID3D12Fence::Signal` from the CPU.

**What cannot be checked.** FlashGUI trusts the host that the point really follows the work, that a frame reported as completed, discarded or idle really is, and that a discarded list is never executed later. A false statement can cause GPU access to freed memory. The integration guide must say so prominently.

### 5.4 Reuse and retirement

`c_hosted_uploads` keeps two 16-bit **masks** per texture, one bit per frame slot: *used by*, set when the slot's frame samples it or uploads it (a draw counted in `m_missing_draws` does not), and *copied by*, set when the slot's frame copies from its staging buffer. Freeing a slot clears its bit everywhere.

| Object | May be reused or released when |
| --- | --- |
| Instance heap of a slot | the slot is free. It grows before the frame records anything that refers to it, so the old heap can go at once. |
| Texture slot, its resident resource and descriptor | unloaded **and** *used by* is empty; then `texture_free_count` advances once |
| Copy destination that did not become resident | its frame's slot is free |
| Staging buffer | the texture is resident or unloaded, **and** *copied by* is empty |
| Pipelines, root signature, descriptor heap, quad buffers | shutdown only |

This needs no fence per resource and no queue wait. It is also a small, separately testable form of what P03-007 plans for the other modes.

## 6. DX12 uploads

### 6.1 Creating a texture

`create_texture` works at any time after initialization, inside or outside a frame, and records nothing. It allocates the texture (`COPY_DEST`) and an upload buffer and copies the pixels into the buffer. The caller's pixels are no longer needed. If an allocation fails, the call returns 0 and the existing fallback applies: an empty image handle, or a font that is retried after a texture is freed.

Handles are valid and text can be measured at once, because atlas metrics are CPU data. Only pixels are deferred.

**Initialization uploads nothing.** The quad buffers live in an upload heap. Slots 0 and 1 hold [null descriptors](https://learn.microsoft.com/en-us/windows/win32/direct3d12/descriptors-overview#null-descriptors) of the `R8G8B8A8_UNORM` 2D view the shaders use. Slot 0 is never sampled; slot 1 is today's transparent texture. A review probe with the shipped shaders confirmed transparent black on WARP. The hardware check passed on 2026-12-23 on one graphics card, in Debug and Release builds ([handoff](handoff.md#first-graphics-card-run)). Other cards are untested. Where null descriptors do not sample as transparent, both have to become ordinary uploads.

### 6.2 One copy per unreported frame

The first version left a new texture out of any frame recorded before the uploading frame was reported. The simple cure, trusting the earlier copy, is not safe: if the host then discards the first frame but submits the second, which it may do truthfully, the second reads an uninitialized texture in the wrong state. FlashGUI cannot see the host's order or its later decision.

Instead, **no frame ever depends on another unreported frame**:

- A texture is **resident** once a frame that uploaded it was reported submitted or completed. Every frame recorded later uses that resource.
- Until then, a frame records its own copy, into its own destination and from the same staging buffer, if it **draws** the texture, or if no other unreported frame has copied it. The second case makes undrawn textures resident early. The first frame uses the texture allocated by `create_texture`, later ones allocate another.
- When the first of these frames is reported as executed, its destination becomes the resident one. The others are released when their frames' slots are free.

**Descriptors.** The shader-visible heap has `(1 + m_frame_count) x 256` entries. Region 0 holds resident textures by texture slot. Region `n + 1` belongs to frame slot `n` and holds that frame's own destinations. A region 0 entry is written when its texture becomes resident; no list can refer to it before. An entry in region `n + 1` is written only while slot `n` is recording. `pick_texture` in the shared replay chooses region `n + 1`, region 0 or the transparent slot 1.

**Cost.** A host that reports after each submission never has a second destination. One that records several frames ahead, or reports only on completion, pays one extra texture and copy per new image or font for each further frame that draws it before the first report: at most `m_frame_count - 1`, once per resource. Steady state is unchanged. With 3 slots the heap has 1024 entries.

**Bound in bytes.** Until its upload is settled, a texture takes at most `m_frame_count` destinations and one staging buffer, so at most `(m_frame_count + 1)` times its size: 4 times with 3 slots, 17 times with 16. Nothing accumulates across discarded frames.

**Copying only drawn textures in later frames is as safe as copying all.** A frame samples nothing it did not copy itself, except resident textures, and one executed copy is enough for residency. If the only frame that copied a texture is discarded, the next one copies it again. The information is private: `end_frame_hosted` receives the draw list, `record_uploads_hosted` reads it through `s_backend_access`.

**What can still be missing**, always counted in `m_missing_draws`:

| Case | For how long |
| --- | --- |
| Frames with `hosted_pass::native`, and `record_uploads_hosted` is not called | until some frame uploads. A host that never does **never sees text or images**. |
| Native pass, image or font that is not resident and is first drawn in this frame after `record_uploads_hosted` | that frame |
| No memory, or from Phase 3 slice 1b no budget, for a later frame's own destination | that frame |

### 6.3 Where copies are recorded

| Frame | Copies go |
| --- | --- |
| `hosted_pass::none` | into the frame's list, inside `end_frame_hosted`, before the draws. Glyphs first drawn in this frame appear in it. |
| `hosted_pass::native` | into the list given to `record_uploads_hosted`. Call it after drawing and before `BeginRenderPass`; then new glyphs also appear at once. |

Order for a host with native render passes:

```text
begin_frame_hosted → draw calls → record_uploads_hosted(list) → BeginRenderPass → end_frame_hosted → EndRenderPass
```

Without a managed target, `record_uploads_hosted` returns `ok` when a destination cannot be allocated; end counts the draw in `m_missing_draws`. After a loss it returns `device_lost` and records nothing.

All textures that this frame has to copy ([§6.2](#62-one-copy-per-unreported-frame)) and has not copied yet are recorded together: one `CopyTextureRegion` each, then one `ResourceBarrier` call with `COPY_DEST → PIXEL_SHADER_RESOURCE` for all. A second `record_uploads_hosted` in the same frame adds only what is new.

**Predication must be disabled** on the list for both calls. [`CopyTextureRegion` is predicated](https://learn.microsoft.com/en-us/windows/win32/direct3d12/predication) and `ResourceBarrier` is not in that list, so an active predicate could skip the copy but not the barrier, and the texture would stay undefined for its whole life.

### 6.4 Abandonment, failure and unload

- **Discarded frame, or one settled by `report_idle` without a submission report:** its destinations are released, because the copies did not run or may not have run. A texture that is not resident gets a new destination in the next frame, from the same staging buffer. No reload is needed.
- **`render->abandon_frame()` after `record_uploads_hosted`:** the copies are already in the host's list. The frame must be reported like any other, and counts as submitted if the list is.
- **Unknown submission:** the texture becomes resident, because the list was executed. Staging and texture are kept.
- **Unload before any upload:** released at once, nothing was recorded.
- **Unload afterwards:** released when *used by* is empty. A discard does not bring it back.

## 7. DX12 recording

### 7.1 Order inside `end_frame_hosted`

Everything that can fail comes first, so a failure never leaves a half-recorded pass:

1. Grow the slot's instance heap if needed. On failure draw the prefix that fits, as today, and report `m_dropped_instances`. The status stays `ok`, because the frame is recorded; in the result, `m_dropped_instances` is the only sign. Outside a native pass, allocate this frame's missing copy destinations.
2. Copy the instances.
3. Outside a native pass: record the uploads.
4. If there are draws: `OMSetRenderTargets` (one RTV, no DSV; not in a native pass), `SetDescriptorHeaps`, root signature, pipeline, root constants, viewport, topology, index and vertex buffers, then the shared replay.

With an empty draw list the heap growth and steps 2 and 4 are skipped. If nothing was recorded at all, the frame still needs its report, which then frees the slot at once whatever it says.

### 7.2 Render passes

Inside a native pass, copies and `OMSetRenderTargets` are [not allowed](https://learn.microsoft.com/en-us/windows/win32/direct3d12/direct3d-12-render-passes); the runtime removes the list. Every call of step 4 except `OMSetRenderTargets` is marked valid there in the [command list table](https://learn.microsoft.com/en-us/windows/win32/direct3d12/recording-command-lists-and-bundles). `hosted_pass::native` therefore skips exactly that call and all uploads.

A native pass must bind exactly the UI's color target at the rasterizer and no depth buffer, because the pipeline declares one RTV and no DSV. A host with a depth buffer bound ends its pass and starts another for the UI.

FlashGUI cannot ask a list whether a pass is open. A wrong `m_pass` value is a host error that the debug layer or `Close` reports.

### 7.3 Barriers

| Resource | Responsibility |
| --- | --- |
| Render target | The host supplies it in `RENDER_TARGET`, or the equivalent enhanced layout, and gets it back unchanged. FlashGUI records no barrier for it and never assumes `PRESENT`. |
| FlashGUI textures | One legacy barrier each, after the copy |
| Upload buffers | `GENERIC_READ` for life, no barrier |

Hosts may use enhanced barriers. Mixing both kinds is [supported](https://microsoft.github.io/DirectX-Specs/d3d/D3D12EnhancedBarriers.html) as long as it is not on the same subresource, and the host never sees FlashGUI's textures.

### 7.4 List types

Only an open `DIRECT` list of the configured device is accepted. Bundles cannot set targets, viewports or barriers; compute and copy lists cannot draw. All are rejected with `invalid_argument` through `GetType`, another device with `device_mismatch` by COM identity. A **closed** list cannot be detected; the host's own `Close` or the debug layer reports it, and the frame is then reported as discarded. If only the upload list of a frame is unusable, its draw list must not be submitted either.

### 7.5 State after a hosted frame

D3D12 state cannot be read back, so nothing is restored. The host sets again whatever it needs from the first row.

| State | After `end_frame_hosted` |
| --- | --- |
| Pipeline state; graphics root signature and all graphics root arguments; **both** descriptor heaps (`SetDescriptorHeaps` unsets the sampler heap too), which also invalidates compute descriptor tables; viewports; scissor rectangles; topology; index buffer; vertex buffers 0 and 1; render targets and depth view (not in a native pass) | **changed** |
| Blend factor, stencil reference, depth bounds, compute root signature, vertex buffers 2 and up, stream output targets | not changed, no influence on the UI |
| Predication, shading rate and shading rate image, programmable sample positions, view instance mask | not changed, but they **affect the UI**. The host resets them before `end_frame_hosted`, and predication also before `record_uploads_hosted`. |

`record_uploads_hosted` changes no graphics state. If nothing was drawn, nothing in the first row changes.

**No restoration hook.** A callback could only run code that the host can write on the line after `end_frame_hosted`.

**Cost.** Changing descriptor heaps [can flush the pipeline](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-setdescriptorheaps) on some hardware, twice per UI pass: once for FlashGUI and once when the host rebinds. Drawing the UI last avoids the second. Placing FlashGUI's descriptors in a host heap would avoid both but adds an allocation contract; it is left out until a measurement shows the need.

## 8. DX11

### 8.1 Order inside `end_frame_hosted`

1. Grow the instance buffer, map the projection and the instances with `WRITE_DISCARD`. Only this step can fail, and no host state has changed yet. The result is `failed` with the HRESULT, or `device_lost`, and nothing is drawn. `m_dropped_instances` is the number of instances in the frame if the buffer could not grow, and 0 if a `Map` failed ([§4.1](#41-flashguihostedh-new-no-d3d-types)).
2. Capture the state below into fixed arrays in the backend, without allocation.
3. Unbind HS, DS and GS, clear predication, and unbind the conflicting views **before** the target is bound ([§8.3](#83-hazards)). Then the shared `bind` and `replay`.
4. Restore. A scope object does this and releases every captured reference, so no exit skips it.

Device loss is checked separately, before step 1 and after step 4 ([§10.3](#103-device-loss)).

An empty draw list does none of the four steps. The target is never cleared.

### 8.2 Capture and restore set

| Category | Captured | Notes |
| --- | --- | --- |
| Output merger | 8 RTVs, DSV; UAVs from slot 0 over 8 slots, or 64 on feature level 11.1 and up | `OMSetRenderTargets` unbinds the UAVs too. D3D11 does not return the host's start slot, so the **first bound UAV slot** stands for it. If one was found, `OMSetRenderTargetsAndUnorderedAccessViews` restores both together: RTVs below that slot, UAVs from it, initial counts of -1 so hidden counters stay. |
| Blend, depth-stencil | state, factor, sample mask; state, reference | |
| Rasterizer | state, all viewports, all scissors | |
| Input assembler | layout, topology, index buffer, vertex buffers 0 and 1 | |
| VS, PS, HS, DS, GS | shader and class instances | HS, DS and GS are captured because they must be unbound. |
| VS constant buffer 0 | buffer; also offset and size if the driver supports them | `VSGetConstantBuffers1` and `VSSetConstantBuffers1` **only if** `D3D11_FEATURE_D3D11_OPTIONS.ConstantBufferOffsetting` is true, read once at initialization. A plain restore would lose the host's range; without driver support the runtime [drops](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_1/nf-d3d11_1-id3d11devicecontext1-vssetconstantbuffers1) the ranged call and FlashGUI's buffer would stay bound. |
| PS resource 0, PS samplers 0 and 1 | views, samplers | |
| Predication | predicate and value | An active predicate could suppress the UI. |
| Hazards | see [§8.3](#83-hazards) | |

Not touched and not captured: stream output targets (with GS unbound nothing is written, and the append offsets stay), compute shader state except for hazards, and other slots.

**Taken fresh in every frame:** the host may activate another context state with `SwapDeviceContextState` between two frames. The number of UAV slots therefore comes from the feature level at that moment, not from initialization, and the saved state is cleared before each capture. In a context state that emulates `ID3D10Device`, `PSGetSamplers` writes nothing, so pointers of the previous frame would be bound and released a second time.

**Unsupported:** a context state that emulates `ID3D10Device`. The host's pixel shader samplers cannot be read there, so restore binds null to PS sampler slots 0 and 1 (memory review C1, by reading, not run).

**Restore order:** input assembler, shader stages, rasterizer, blend and depth-stencil; then output merger, which unbinds FlashGUI's target; then shader resources and compute UAVs, which D3D11 would otherwise refuse as conflicting; predication last.

`SwapDeviceContextState` would restore everything in two calls, but it [changes device behavior](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_1/nf-d3d11_1-id3d11devicecontext1-swapdevicecontextstate) and disables interfaces depending on the emulated version. It stays an alternative if the explicit capture measures badly.

### 8.3 Hazards

Binding a render target sets every conflicting shader resource and compute UAV binding [to null](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-omsetrendertargets).

- **The same view is already bound as a render target:** the runtime has removed all conflicts already, and [binding a conflicting resource later gives null](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-pssetshaderresources). No scan is needed. This is the usual case for a host that has just drawn its scene.
- **Otherwise:** capture all 128 shader resources of the six stages and the compute UAVs (8, or 64 on feature level 11.1), unbind them before the target is bound, and restore each stage in which anything was bound.

D3D11 would null the conflicting views itself, with the same pixels and the same state after the frame. But its debug layer reports each of them as a hazard, so the **host's debug log would fill with warnings** in every frame whose target is still bound as an input. Unbinding first avoids that.

The existing external fixture binds the back buffer as VS resource 6 and CS resource 25 for exactly this reason; the hosted test reuses it.

### 8.4 Lifetime

D3D11 [defers destruction](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-flush) of released objects, and `WRITE_DISCARD` gives a new allocation while the old one is in use. Hosted DX11 therefore needs no tickets, frame count, completion query, `Flush` or wait. Unloading releases the view at once. Uploads need only the device and are never pending.

### 8.5 Contexts and restrictions

- A **deferred context** is rejected with `invalid_argument` (`GetType`). A context of another device gives `device_mismatch`.
- Unlike external mode, a device created with `D3D11_CREATE_DEVICE_SINGLETHREADED` works, because no deferred context is made.
- `ID3D11Multithread` protection guards single calls, not the sequence from capture to restore. A host that shares the context with, for example, a video decoder holds `Enter`/`Leave` around `end_frame_hosted`.
- Queries that the host has open, such as occlusion or pipeline statistics, also count the UI's draws. D3D11 cannot suspend them.

The cost of capture and restore is measured for both hazard paths ([§13.5](#135-performance)).

## 9. Formats and samples

The shaders write premultiplied values that are blended with `ONE, INV_SRC_ALPHA`. They apply no transfer function, and H21 rules out changing them. So the format decides what a color value means.

| View format | Result | Planned test |
| --- | --- | --- |
| `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM` | Same as today's modes | exact interior pixels, both APIs |
| `R10G10B10A2_UNORM` | Same meaning with finer steps, for SDR content. Only two bits of destination alpha. Not correct for HDR10, whose values are PQ-encoded. | color within one 10-bit step, alpha within one 2-bit step, both APIs |
| `R8G8B8A8_UNORM_SRGB`, `B8G8R8A8_UNORM_SRGB`, `R16G16B16A16_FLOAT` | **`unsupported_format`** until the owner decides on color conversion ([§16](#16-open-questions-and-limits)). FlashGUI's colors would be taken as linear light and look too bright. | rejection |
| Everything else | `unsupported_format` | rejection of one typeless and one integer format |

**Hosts with an sRGB target** give FlashGUI a UNORM view of the same resource. That works if the resource is typeless, and for flip-model swapchains, whose buffers are UNORM and get their sRGB view from the host. A resource created with a fully typed sRGB format generally cannot have one; such a host makes the resource typeless. **Hosts with a float target** draw the UI after tone mapping, into the UNORM output, or into a UNORM target of their own that they composite.

- **Sample counts** 1, 2, 4 and 8, **quality 0 only**. Coverage is computed analytically per pixel, so MSAA adds nothing to shapes and text, but the pipeline must match the target. Interiors match the single-sample result. Planned tests: 1 and 4 for every accepted format, 2 and 8 where the device supports them.
- Each format and count is checked once with the device (render target, blending, multisampling), then remembered.
- **DX11** reads dimension, format, samples and size from the view and its texture. Accepted are `TEXTURE2D`, `TEXTURE2DMS` and exactly one slice of their array forms. **Every other view is `invalid_argument`:** buffers, 1D textures, 3D textures even with a single depth slice, and array views with more than one slice. `unsupported_format` means format, sample count or quality only, and is decided after the dimension. A width or height larger than the view's mip level is `invalid_argument` too.
- **DX12** cannot inspect a descriptor. The host states format and samples, and the format has no default so that a mismatch cannot hide behind one. A wrong statement is a host error that the debug layer reports.
- **DX12 pipelines** sit in a fixed table of 3 formats x 4 counts. Each is created at first use in begin, or at initialization for the configured pair, and lives until shutdown. A format change can therefore never release a pipeline in flight, and returning to an earlier format costs nothing. The first frame with a new pair pays for creating it.

The hosted format cases have rendered the accepted formats on WARP. On hardware, only the three DX12 format cases ran, on one graphics card in Debug and Release builds on 2026-12-23 ([handoff](handoff.md#first-graphics-card-run)).

**Sizes** go up to 16384. Zero skips. Size, target, format and samples may change with every frame. Fractional positions, DPI, snapping and clips behave as documented in [rendering contracts](rendering_contracts.md), since nothing before `submit` changes.

## 10. Destruction, shutdown and loss

### 10.1 Checked and unchecked shutdown

| Call | Nothing unresolved | Something unresolved |
| --- | --- | --- |
| `shutdown_hosted(context)` | releases everything, `ok`; also `ok` on an empty context | `busy` or `unreported` as in [§5.2](#52-states), **nothing unresolved changes**; the context stays usable |
| `context.shutdown()`, destructor | releases everything | everything FlashGUI owns moves to custody; the context is empty and can be initialized again |
| either, on DX11 | releases everything | does not occur: without reports nothing is unresolved |
| either, while another thread is in a call | `shutdown_hosted`: `busy`, on DX11 too; `context.shutdown()`: refuses. Nothing is freed ([§2.4](#24-threads)) | the same |

**DLL process exit (memory review C3, by reading, not run; also for the slice J guide):** a hosted DX11 context still alive at process exit inside a DLL releases the host's device under the loader lock. Shut it down before that.

After `ok` no unresolved host list refers to FlashGUI's objects, and the host can go on rendering.

**Hosts should use `shutdown_hosted`.** Once the context is gone, its frames can no longer be reported. A frame with a fence value is still collected later, but an unreported one keeps its memory and one of eight entries until the process ends, or until a later setup finds its device lost for a confirmed reason. The loss alone releases nothing ([§10.3](#103-device-loss)). If tickets were lost, `report_idle` first makes `shutdown_hosted` succeed.

**"Collected later" means: by the next hosted or standalone D3D12 setup in the same library copy,** on any thread. A hosted setup collects when it takes its own entry, and also when it is refused with `device_lost`; one refused for its arguments, as unsupported or as `already_initialized` collects nothing. Nothing else looks at retained entries: no D3D12 setup of an external or caller-window context, since those take no entry yet, no frame, report or shutdown of another context, no DX11 setup and no timer. Until then the entry keeps its memory, its place in the table **and the host's device**, even if its fence passed long ago. A program without such a setup keeps all of it until it ends.

### 10.2 Use of the Phase 3 custody table

Unchecked destruction needs a place that outlives the context. **The existing table is reused**; a second store would be a new global and a second limit. A hosted DX12 context reserves an entry at initialization, before anything can be recorded, so the handover allocates nothing and cannot fail.

Additions to `dx12_custody.*`:

| Addition | Reason |
| --- | --- |
| `custody_kind { window, hosted }`, passed to `reserve` | the entry holds an `s_hosted_inventory` instead of an `s_dx12_inventory` |
| `detach_hosted(inventory, transfer)` | both halves of the handover in one call, as there is no window |
| `owned_here()` is true for a hosted entry | no window or event ties it to a thread, and D3D12 objects may be released anywhere. The table lock and the `disposing` phase already allow only one collector. |
| disposal test for hosted entries | every unresolved frame is `submitted` with a proven point, or device loss is confirmed. `recorded` frames that reached a host list and `unknown` frames can never be proven once the context is gone, so they stay until confirmed loss or process exit. |
| `reserve` tells a full table, and from Phase 3 slice 1b too much retained memory, from other failures | `limit_reached` or `failed`; its message no longer says "with their own window" |

Consequences, all consistent with the [completion design](dx12_completion_design.md):

- Hosted DX12 contexts count towards the **eight entries** per library copy, together with standalone and later caller-window contexts. When all are taken, hosted initialization returns `limit_reached` and the others `false`.
- A retained hosted entry also holds the host's **device**. After **any** loss `D3D12CreateDevice` then fails on that adapter (`887a0005` on WARP) until the entry is gone, even if its frames had finished long before. After a confirmed reason one more hosted setup frees it ([§10.3](#103-device-loss)); after any other it stays until the process ends.
- Bytes are charged by its §3.1 rules from slice E on, and are limits since Phase 3 slice 1b ([completion design](dx12_completion_design.md#1b-deadlines-recovery-and-public-diagnostics)): a refused load returns an empty handle, a refused extra destination leaves the draw missing, refused growth draws the prefix. Existing frames and reports are never refused.
- A DLL with a live hosted DX12 context stays loaded, and process exit inside a DLL makes no native call (`process_exiting`). Both come with the reservation.
- **A hosted setup collects hosted entries only.** Entries with a window belong to a standalone context, and disposing of them needs window calls and a look at their events, which [§13.3](#133-ownership-enforcement) forbids here. They are collected by the next standalone D3D12 setup on their own thread, as before. **The price:** if such entries fill the table, or hold the retained total at its limit, `initialize_hosted` returns `limit_reached` even though a standalone setup could free some of them.
- An `s_hosted_inventory` contains no fence, event, allocator, list or queue of its own, only retained host fences.

### 10.3 Device loss

FlashGUI reads `GetDeviceRemovedReason` in begin, in `record_uploads_hosted`, in `end_frame_hosted`, at shutdown and in every report that passes the ticket identity check. No fence is needed for that. Any failing value stops the context for good: begin, `end_frame_hosted`, `report_idle` and reports on the context's own tickets return `device_lost` with the reason in `m_error`, draws are ignored, slots no longer change, and `is_device_lost(context)` is true.

`end_frame_hosted` reads it **twice**, because calls on a removed device can still succeed, even `Map`:

| Read | After a loss |
| --- | --- |
| before anything is uploaded or recorded, also for an empty frame | `device_lost`, nothing is drawn |
| after replay, on DX11 once the host's state is restored | `device_lost`, although the draws were recorded |

Both close the frame, and the host's DX11 state is as it was before the call. A loss after the second read is reported by the next call that reads the reason.

Checks that come before device loss still answer first ([§5.2](#52-states), [§11](#11-lifecycle-misuse)): an empty ticket gives `ok`, a foreign one `invalid_ticket`, which on DX11 is every nonempty one, and an end without a frame `no_frame`.

Releasing follows Phase 3 decision 7:

| Reason | `shutdown_hosted` | `context.shutdown()` |
| --- | --- | --- |
| one of the five confirmed ones | releases everything, `ok`, even if frames were never reported | releases everything |
| any other, nothing unresolved | releases everything, `ok` | releases everything |
| any other, something unresolved | `device_lost`, nothing changes | moves to custody |

**After an unconfirmed reason nothing can settle a frame any more.** `report_idle` and every report on an own ticket return `device_lost`, so `context.shutdown()` keeps the entry and the host's device until the process ends. This follows from decision 7, and the integration guide must say it.

**On D3D12, release your command queue before you shut FlashGUI down after a loss.** That means the last reference, and every swapchain created on the queue holds one as well. It applies to `shutdown_hosted`, `context.shutdown()` and the destructor. Lists of unreported frames must be closed or released before that ([§5.3](#53-what-the-host-may-do)).

The reason is that a confirmed loss does not prove that the GPU has stopped. WARP can still run what was queued, and then reads what decision 7 has just released. Rounds that crashed, with a frame queued behind a `Wait` and then `RemoveDevice`:

| Before `shutdown_hosted` the host released | Debug layer | No layer |
| --- | --- | --- |
| nothing, no swapchain exists (GPU review) | 11 of 12 | 5 of 12 |
| its queue, no swapchain exists (GPU review) | 0 of 12 | 0 of 12 |
| nothing, a swapchain exists | 12 of 12 | 3 of 12 |
| its queue, but not the swapchain | 12 of 12 | 5 of 12 |
| both | 0 of 12 | 0 of 12 |

**Limits of this evidence:** WARP only, hardware is unknown, and the UI was drawn to an offscreen target. If the queued frame draws into a **back buffer** and was presented, the host's own release of its swapchain crashes with the debug layer (12 of 12), before FlashGUI is called and with all of its objects still alive. Without the layer it did not (0 of 12), and the shutdown after it was clean as well. FlashGUI cannot prevent that crash. Whether decision 7 should keep such work instead of releasing it is question 4 in [§16](#16-open-questions-and-limits).

**Starting over when a context was dropped before the loss.** Its entry still holds the lost device, so the host cannot create a new one, and a hosted setup needs a working one. The host therefore calls `initialize_hosted` once more **with the lost device**:

1. Close or release the lists of the dropped contexts, then release the last reference to the queue, swapchains included.
2. Call `initialize_hosted` with the lost device and an empty context. It collects hosted entries like any hosted setup and still returns `device_lost`, with the reason; the context stays empty.
3. Release the lost device and create the new one.

One call is enough for all dropped contexts. Entries whose device works are released only if their points are proven. Step 1 matters as above: with work still queued, 12 of 12 rounds crashed with the debug layer and 1 of 12 without; with the queue released first, 0 of 24 (WARP). A host that used `shutdown_hosted` everywhere has nothing left to collect.

DX11 always releases everything. After loss the host must not use lists that contain FlashGUI's draws, and must shut down every context on that device before creating it again.

### 10.4 Partial initialization and reinitialization

Setup builds everything in local owners and publishes last. Nothing has been recorded at that point, so a failure releases directly and returns the entry. An exception during setup, also the one from `c_hosted_frames` for owner 0, becomes `failed`. The context stays empty and can be initialized again, also in another mode. A new lifetime has a new ticket identity and new resource handles.

## 11. Lifecycle misuse

"No change" means the context, an open frame, input and all resources stay as they were. Checks run in the order: context and mode, open frame, device loss, zero size, arguments, free slot, pipeline. Reports follow the order in [§5.2](#52-states).

| Situation | Result |
| --- | --- |
| Begin, end, `report_idle` or a report with a nonempty ticket before initialization, or after shutdown | `not_initialized` |
| `shutdown_hosted` on an empty context, also repeated | `ok` |
| Any report with an empty ticket | `ok`, whatever the context is |
| `initialize_hosted` on an active context of any mode | `already_initialized`, no change. Unlike the older initializers it does not return success. |
| `initialize`, `initialize_dx11` or an external initializer on a hosted context | `false`, no change |
| Hosted call on a standalone, window or external context; DX11 frame on a DX12 context or the reverse | `wrong_mode`, no change |
| Nested begin | `frame_open`, no change; the open frame continues |
| End without begin | `no_frame`, no change |
| `end_frame_hosted` after a plain `render->begin_frame()` | `no_frame`, but that skipped frame is closed, as by `render->end_frame()`. Nothing is drawn. |
| Draw outside a frame, or after a begin that failed | ignored, as today |
| `shutdown_hosted` during a frame | `frame_open`, no change. Also if a thread that goes on with other work left it open: once no thread is in a call, any one may call `get_renderer()->abandon_frame()`, on DX12 report the frame, then shut down |
| `shutdown_hosted` while another thread is in a call | `busy` on both APIs, a line on `std::cerr`, no change, no slot freed |
| `context.shutdown()` or destruction during a frame | the frame is abandoned, then [§10.1](#101-checked-and-unchecked-shutdown) |
| Resize during a frame | impossible: the size is fixed at begin |
| Begin with size 0 | `skipped`, no frame opened; other arguments are not looked at |
| Null device, context, list, target; DX12 format left at `DXGI_FORMAT_UNKNOWN` in the config; wrong list or context type; DX11 view of a dimension that [§9](#9-formats-and-samples) does not accept, or with more than one slice; size over 16384 or larger than the DX11 view; frame count outside 1..16; invalid resource capacity | `invalid_argument` |
| Format, sample count or sample quality that [§9](#9-formats-and-samples) does not accept | `unsupported_format` |
| List, view, context or fence of another device | `device_mismatch` |
| Device below feature level 11.0 (DX11) or without shader model 6.0 (DX12) | `unsupported_device` |
| No free slot | `busy` or `unreported`, no frame opened, no input consumed |
| Begin after the last ticket serial | `failed`, no frame opened, no report owed |
| Report on a frame that is still open | `frame_open` |
| `record_uploads_hosted` without an open frame; on DX11 | `no_frame`; `wrong_mode` |
| DX12 calls on a DX11 context | A nonempty ticket gives `invalid_ticket`, since DX11 issues none, also during a frame and after device loss. `report_idle` gives `ok`, but `frame_open` during a frame and `device_lost` after a loss, as on DX12. `get_hosted_info` gives zeros, `is_upload_pending` `false`. |
| `render->begin_frame()` on a hosted context | a skipped frame: input advances, draws are ignored. If a hosted frame was open, it is abandoned and its ticket stays reportable. |
| `render->end_frame()` with a hosted frame open | records like `end_frame_hosted`, but the result is lost. The ticket from begin still works. |
| `release_swapchain_buffers`, `recreate_swapchain_buffers`, `set_vsync`, `post_present`, `wait_for_gpu` | no effect; `recreate_swapchain_buffers` returns `false` |
| Exception inside begin or end, for example out of memory | `failed`. Begin leaves no open frame and no report is owed. End closes the frame and returns its ticket, which still needs its report. |
| Initialization after a failed one | works |

## 12. Slices

Task IDs are those of roadmap [P17](roadmap.md#p17--hosted-rendering). One writer per file.

**May start now, without Phase 3.** The file lists are complete; anything else needs a change here first.

| Slice | Content | Files it may touch | Order | Accept when |
| --- | --- | --- | --- | --- |
| **A** (P17-002) | Frozen API header; `c_hosted_frames` and its CPU tests | new `include/flashgui/hosted.h`, `hosted_frames.h`, `tests/hosted_frames_tests.cpp` | first | every cell of the transition table in [§5.2](#52-states) and every row of [§5.3](#53-what-the-host-may-do) that involves a report is tested; the header compiles alone as C++17 |
| **B** (P17-002) | DX11 tracer and a recording of the old build, then the DX11 seam | new `tests/native_hosted/`; then new `dx11_pipeline.*`; `dx11_backend.*`; the tools of [§3.5](#35-proof-that-the-seams-preserve-behavior) that it breaks | independent of A | [§3.5](#35-proof-that-the-seams-preserve-behavior) |
| **C** (P17-003) | DX11 hosted | new `hosted_backend.h`, `hosted.cpp`, `dx11_hosted_backend.*`; `flashgui_dx11.h`; `resources.h`; one `friend` line in `flashgui.h` | after B; needs only `hosted.h` from A | **the DX11 half of G is green**: [§13](#13-tests) DX11 rows, enforcement red then green. Its test files belong to `agent-14`, not to C. Then GPU and API review. |

**None of them needs a line in `backend.h`, `flashgui.cpp`, `renderer.*`, `fonts.*`, `window.*` or `dx12_*`** ([§3.4](#34-small-additions-to-shared-files)), so `agent-9` keeps all of its files for slice 1a.

**Registration files are shared** with Phase 3 and need Core's sequencing: `flashgui.vcxproj` and its filters and `tests/header_checks.py` for A, B and C; `CMakeLists.txt` for B and C; `tests/flashgui_tests.vcxproj` and its filters for A and G.

**Must wait:**

| Slice | Content | Files | Needs | Accept when |
| --- | --- | --- | --- | --- |
| **D** (P17-002) | **D0:** re-pin the external and caller-window matrices to the post-1a source and record them (`agent-14`). Then the DX12 seams, `render_mode` and `get_render_mode`. | D0: `tests/native_resize`, `native_completion`, `native_upload`, `native_recording`, `native_standalone`. D: `dx12_frame_resource.h`, `dx12_backend.*`, new `dx12_pipeline.*`, `backend.h`, `hosted_backend.h`, `flashgui.cpp`, `flashgui.h`; registration: `flashgui.vcxproj` and filters, `CMakeLists.txt`, `tests/header_checks.py`, `benchmarks/controls/prepare.py` | **Phase 3 slice 1a accepted**, both steps | [§3.5](#35-proof-that-the-seams-preserve-behavior); "no `c_renderer` change" checked again |
| **E** (P17-004) | DX12 recording, uploads, completion | new `dx12_hosted_backend.*`, `dx12_hosted_inventory.h`, `hosted_uploads.h`; `flashgui_dx12.h`, `hosted.cpp`, `resources.h`; `dx12_pso_builder.h`, `dx12_root_sig_builder.h`, `dx12_shader_loader.h` (creation failures keep their HRESULT); `hosted_frames.h` (ticket serial guard); `backend.h`, `hosted_backend.h` (`render_mode` only declared in `backend.h`); `flashgui.h`, `hosted.h` (comments); `dx12_backend.*` (unused `get_texture_srv` removed); `tests/package/main.cpp` (links both hosted backends) | A, C, D; R2-1 to R2-5 confirmed closed; null descriptors checked on hardware | same gate as F |
| **F** (P17-004) | Custody for hosted entries; `s_byte_charge` accepts hosted inventories | `dx12_custody.*` | slice 1a accepted | §13 DX12 rows green, lifetime mutants red, existing custody tests unchanged, independent GPU safety review. **E is not accepted without F.** |

**Further entry conditions for E** (memory review, 2026-12-22):

- The ticket serial in `hosted_frames.h` refuses instead of wrapping (C2): 0 also marks a free slot.
- The custody event table keeps room for every handle when hosted entries or slice 1b add some (A2).

**Follow C first and E later.** G has two halves: DX11 is written alongside C and is its gate, DX12 alongside E and F.

| Slice | Content | Files | Accept when |
| --- | --- | --- | --- |
| **G** (P17-005) | Ownership enforcement, lifetime faults | `tests/native_hosted/`, `tests/hosted_dx11_tests.cpp`, `tests/hosted_fixture.*`; DX12: `tests/hosted_dx12_cases.h`, `tests/hosted_dx12_fixture.*`, `tests/hosted_dx12_watch.cpp`, `tests/hosted_dx12_tests.cpp`, `tests/hosted_dx12_lifetime_tests.cpp`, `tests/hosted_dx12_recovery_tests.cpp`, `tests/hosted_module/` | [§13.3](#133-ownership-enforcement), [§13.4](#134-lifetime-faults) |
| **H** (P17-006) | Demo | new `embedded_demo/` project | H17 list shown on both backends, inspected captures, resize, UI off while the host keeps rendering |
| **I** (P17-007) | Benchmarks | `benchmarks/` | [§13.5](#135-performance) |
| **J** (P17-008) | Integration guide; relabel the older "hosted" examples | `docs/hosted_integration.md`, existing docs, README, comments of the external initializers | readable without internals; examples compiled; states the DLL process exit rule of [§10.1](#101-checked-and-unchecked-shutdown) |
| **K** (P17-009) | Final reviews | – | H23 |

**Proposed owners** (Core decides):

| Owner | Slices and files |
| --- | --- |
| `agent-4` coder | A, the seam in B, and C, so that `agent-9` stays on Phase 3 |
| `agent-9` DirectX | D, E and F after slice 1a, as sole writer of all `dx12_*` files; the host halves of H |
| `agent-14` QA | the tracer in B, D0, G |
| `agent-5` frontend | the shared UI function of H |
| `agent-11`, `agent-20`, `agent-21` | I; J; registration files for all slices |
| `agent-15`, `agent-18`, `reviewer` | GPU safety, API and final review; no writes |

**After A alone** the functions of `hosted.h` are declared but not defined. C defines them; `get_render_mode` exists since D. Nothing about hosted calls was to be announced in public documentation before J; the owner overrode that on 2026-12-22 for the README and the reference documents.

**Why all of slice 1a:** step 1 supplies `fence_proven`, `loss_confirmed` and the custody handover; step 2 still edits the same files and adds `stopped()` and `accepts_uploads()`. Nothing here needs 1b or later, since hosted mode issues no GPU work, waits on nothing and recovers nothing.

**Order against 1b (ruled by Core):** 1a, then D and F, then 1b, because 1b edits the same files. If 1b goes first, D and F follow it unchanged and E and F add the limit checks ([completion design](dx12_completion_design.md#1b-deadlines-recovery-and-public-diagnostics)).

**Demo.** A new project rather than more modes in `hosted_demo`, whose two DX12 overlay examples show something else. One small host file per API and one shared UI function, so each host file reads as integration documentation.

## 13. Tests

Private WARP workers with the debug layer, plus hardware runs where available. The tests render to an **offscreen** target and read it back; one case per API uses a swapchain.

### 13.1 H16 coverage

| H16 | Cases |
| --- | --- |
| 1 Initialization and ownership | each result of [§11](#11-lifecycle-misuse) for setup; each failing creation in turn, then success; init and shutdown repeated; two contexts on one device and on two; hosted next to standalone; reference counts of every host object equal before and after, and no FlashGUI object left in the live-object report of the test's own debug device |
| 2 Rendering | the shared [pixel scene](../tests/pixel_scene.h) with exact interiors, compared with external mode; descriptors, DPI and clips; sizes 1x1, 96x64, 129x129 and changing per frame; every format and sample count that [§9](#9-formats-and-samples) accepts, with the tolerances given there, and every refused format and view with its exact status; empty list; more than 1 MiB of instances |
| 3 Host integration | host draws before and after; DX11: every row of [§8.2](#82-capture-and-restore-set) set to an unusual value and compared, both hazard paths, active predicate, GS with stream output, constant buffer with offset, also with `ConstantBufferOffsetting` hooked to false, UAV with counter; DX12: host draw after documented rebinding, native pass with and without `record_uploads_hosted`, enhanced barriers in the host list; host keeps rendering after shutdown |
| 4 GPU lifetime | [§13.4](#134-lifetime-faults) |
| 5 Ownership enforcement | [§13.3](#133-ownership-enforcement) |

### 13.2 State machine on the CPU

`c_hosted_frames` has no D3D dependency, so all sequences up to a fixed length of begin, end with and without recorded work, cancel, each report, `idle` and a passing point can be enumerated and compared with a small independent model. Invariants: a slot is never handed out while unresolved; each `ok` begin resolves at most once; only a report, `idle`, `passed` or `cancel` frees a slot; a rejected call itself changes nothing, `passed` having run before it.

`c_hosted_uploads` (slice E) is tested the same way with loads, unloads and frames: no frame samples a destination that another unreported frame uploads, a later frame copies exactly what it draws and what nobody else has copied, the count of destinations stays within the bound, and nothing with a nonempty mask is freed.

### 13.3 Ownership enforcement

`tests/native_hosted/` follows the method of [native_standalone](../tests/native_standalone/README.md): library sources unmodified, a force-included header that redirects free functions, vtable hooks on COM objects, and a scope that marks calls made by the library. That harness belongs to agent-14, who decides whether to share code or copy the pattern.

DX12: the rules are enforced inside `flashgui_tests` by `hosted_dx12_watch.cpp`, which hooks the COM tables and the import table of the test program and judges every call that returns into it outside a `c_host_scope`; every `hosted_*_dx12` case fails on a violation.

**A violation is any of these calls made inside an `fgui::` call on a hosted context:**

- device, DXGI factory, swapchain, RTV or RTV heap, queue, allocator, list and fence creation; window, class, event and thread creation;
- `ExecuteCommandLists`, `Present`, `Present1`, `ResizeBuffers`, `ResizeBuffers1`, queue `Signal` and `Wait`, list and allocator `Reset`, list `Close`, fence `Signal` and `SetEventOnCompletion`, `WaitForSingleObject` and `Sleep`;
- DX11: `CreateDeferredContext`, `FinishCommandList`, `ExecuteCommandList`, `Flush`, `ClearState`, `ClearRenderTargetView`, `GetData`;
- in a native pass: any call not valid there;
- a source that uses a creating or submitting call the hooks do not know (the existing `census` check).

**Red before green, three ways:**

1. **Real code:** run today's *external* backends under the hosted rules. They must be red, DX12 at its first allocator and DX11 at its deferred context.
2. **Mutants:** a private copy of the hosted backend with one prohibited call added, one per hook. Each must be found at its own call.
3. The unmodified hosted backend is green.

DX11 restoration uses the same idea: one mutant per row of §8.2 that skips that restore, and the comparison must name it.

### 13.4 Lifetime faults

The test is the host, so it decides when work is submitted. It holds a queue closed with its own fence, or never executes. The [rules for fault controls](dx12_completion_design.md#101-rules-for-every-fault-control) apply: intercept before the forbidden action, open the gate independently, prove completion before teardown.

| Case | Must hold | Mutant that must be caught |
| --- | --- | --- |
| All slots gated, then another begin | `busy`, returns at once, no heap write | treat `busy` as free |
| Frames complete in reverse order | only the proven slot is reused | assume order |
| Unload and reload while recorded, submitted, unknown | texture and descriptor slot untouched, reload gets another slot, old pixels exact | ignore the mask |
| Discard a frame with uploads, then draw | copy recorded again, exact pixels | treat as resident |
| New texture, two frames recorded before the first is reported; submit both, submit in reverse order, discard the first and submit the second | exact pixels in every submitted frame; one resident texture afterwards, the other destinations released. A texture that only the first frame draws gets no second destination. | trust the earlier frame's copy |
| The same with the second destination failing to allocate | transparent in that frame, counted in `m_missing_draws`, exact in the next | use the first frame's destination |
| Fence reads `UINT64_MAX` on a healthy device | not proven | plain `>=` |
| Failed Signal: reported without a point, point added later; reported with a point, then replaced; withdrawn, then completed | kept until the new point passes or completion is stated | resolve on report; ignore the second report |
| Lost ticket, then `report_idle`, in every state | everything free; or, while one point has not passed, `busy` with only the proven slots freed | free `submitted` slots |
| Predicate active around `record_uploads_hosted`, reset before it as documented | exact pixels. Without the reset the **pixels** must be wrong, which proves that the case can detect it. The debug layer reports nothing here. | – |
| Lists of a frame with `m_uploads` 0 executed twice, point after the second execution | slot not reused in between, exact pixels both times | – |
| `m_uploads` of a first frame with text, of a warmed frame, and of a native frame with one list for uploads and draws | above 0; 0; above 0 from `end_frame_hosted` as well, equal to the copies the test counts | count only the copies of the end call |
| Upload list and draw list both dropped, reported discarded | copy recorded again, exact pixels. Dropping only the upload list is a host error that shows in the **pixels**: the background stays on WARP. The standard debug layer reports nothing. | treat as resident |
| Format change with frames in flight | old pipeline alive | replace the pipeline |
| `shutdown_hosted` in each state | `busy` or `unreported` and unchanged, or complete release | release while recorded |
| Native frame that only `record_uploads_hosted` recorded, once ended without draws and once abandoned; then `shutdown_hosted` before any report | `unreported` and nothing released; `ok` once the frame is reported and its point has passed | pass `recorded` only for draws |
| Reports with a foreign ticket and with an own one that is already resolved, on a healthy and on a lost device | foreign: `invalid_ticket` both times; own: `already_reported`, then `device_lost` | ask `find()` without `owns()`; check device loss first |
| `context.shutdown()` in each state, then another initialization | retained; released only if every point is proven | release at once |
| Destruction on another thread | same result | – |
| **Entry exhaustion across modes:** eight hosted contexts destroyed unreported; then a standalone and a hosted setup | `false` and `limit_reached`; a DX11 context created before keeps drawing | – |
| The same eight after `report_idle` and `shutdown_hosted`; also mixed, four hosted and four standalone retained | every hosted entry free again, new contexts of both modes work | leak the entry |
| Hosted setup next to a window that a standalone context left, before and after its work is proven; then eight such windows | no window or wait call, the entry stays; then `limit_reached`, until a standalone setup collects them | collect windows as well |
| Contexts dropped with frames in flight, then a loss, then `initialize_hosted` with the lost device | `device_lost`, context empty; entries gone after a confirmed reason and kept after any other; windows, living contexts and an unproven entry on a healthy second device untouched; a new device can be created | return before collecting |
| `RemoveDevice` in each state (WARP, isolated process) | `device_lost`, release only when confirmed, device can be created again | – |
| Each allocation in begin, end and `create_texture` fails | status as specified, no partial state | – |

Gated work is queued, not executing. These cases prove ownership and order, not behavior during a shader's memory access.

### 13.5 Performance

Existing benchmark method and scenes, Release, offscreen, both backends; hosted next to external with identical pixels and counts checked first.

| Measured | Gate |
| --- | --- |
| Heap allocations and native object creations per warmed frame | exactly 0 |
| Draw calls, binds and upload bytes against external mode | equal |
| Initialization, empty frame, representative UI recording | reported |
| DX11 capture and restore, scan skipped and scan done | reported |
| Upload cost, first use of a format, fence polling with 1 and 16 slots | reported |
| GPU time around the UI, measured by the host | reported, not compared across APIs |

Timings are diagnostic until the [P01-006.b gate](performance.md#p01-benchmark-observations-diagnosis-only) is resolved. No speed claim follows from this design.

## 14. Relation to other work

**External or hosted?**

| Choose | When |
| --- | --- |
| **Hosted** | You record your own command lists or use the immediate context, and can add one call to your pass. Needed for offscreen targets, native render passes, single-threaded DX11 devices, and hosts that forbid extra submissions. DX12 hosts get checked completion and shutdown. |
| **External** | You own a swapchain but cannot or do not want to give FlashGUI a list: FlashGUI submits on your queue and follows the swapchain's size and format by itself. On DX12 it costs an extra submission and two transitions per frame, and its lifetime rules stay the current, unchecked ones until Phase 3 slice 5. |
| **Caller window** | You have only a window. |

External mode is neither changed nor deprecated. If hosted mode covers the owner's checked-host needs, the priority of slice 5 could be reconsidered ([§16](#16-open-questions-and-limits)).

| Item | Relation |
| --- | --- |
| P03 | Uses 1a's proof, loss test and custody and changes none of its decisions or limits. Hosted DX12 contexts join the custody table right after slice 1a, so before caller-window and external contexts. Decision 8 orders the existing modes only, and their order stays. |
| P03-007 | The use mask is a candidate for the other modes. P03-007 still needs its own design and review. |
| P05-002 | New draw types go into the shared replay functions. If they bind more state, they must extend [§7.5](#75-state-after-a-hosted-frame) and [§8.2](#82-capture-and-restore-set). |
| P07 | Hosted mode draws **into** a host target. Drawing a host texture **inside** the UI, and managed targets, stay P07. P07 can reuse the use mask, pipeline table and hazard rules. |

After acceptance: ADR-011 in [decisions](decisions.md), extending ADR-002 to four ownership modes.

## 15. Requirements coverage

| Requirement | Section | Requirement | Section |
| --- | --- | --- | --- |
| H1 current state | [1](#1-what-exists-today) | H12 resize and targets | [9](#9-formats-and-samples), [2.2](#22-a-context-without-a-window) |
| H2 architecture | [2](#2-mode-and-context), [3](#3-structure-and-seams) | H13 lifecycle and input | [11](#11-lifecycle-misuse), [2.2](#22-a-context-without-a-window) |
| H3 public API | [4](#4-public-api) | H14 shutdown and recovery | [10](#10-destruction-shutdown-and-loss) |
| H4, H5 ownership | [4.6](#46-ownership), [5.4](#54-reuse-and-retirement) | H15 performance | [13.5](#135-performance) |
| H6 DX12 recording | [7](#7-dx12-recording) | H16 tests | [13](#13-tests) |
| H7 DX12 states | [7.2](#72-render-passes), [7.3](#73-barriers) | H17 demo | [12](#12-slices) |
| H8 DX12 graphics state | [7.5](#75-state-after-a-hosted-frame) | H18, H19 build, documentation | [12](#12-slices) |
| H9 completion | [5](#5-dx12-completion), [10](#10-destruction-shutdown-and-loss) | H20 review | [12](#12-slices), slice K |
| H10 DX11 | [8](#8-dx11) | H21, H22 restrictions, execution | [3](#3-structure-and-seams), [12](#12-slices) |
| H11 fonts and images | [6](#6-dx12-uploads) | H23 done when | [12](#12-slices), slice K |

**Not met exactly as written**, all for the owner's final report:

| Requirement | Difference |
| --- | --- |
| H3.2 | No `hosted_resize`, `is_hosted`, queue, RTV heap or frame index ([§4.3](#43-what-the-owners-sketch-had-and-this-does-not)). `get_render_mode` exists since slice D. |
| H9.3 "distinguish" the frame states | Kept privately and visible through results and counts. No public query per frame. |
| H9.4 "never reuse or destroy anything referenced" | Holds as long as the host's reports are true. FlashGUI cannot verify a report without its own submission. |
| H9.5 "never silently discard unresolved work" | `context.shutdown()` returns nothing, so it can only log and retain. `shutdown_hosted` is the observable path. |
| H10.3 "restore all modified state" | Met for state. Results of the host's open queries include the UI's draws. |
| H11 "correct drawing" while pending | Met for hosts without native render passes, and with them if `record_uploads_hosted` is called after drawing. Otherwise new textures are missing as listed in [§6.2](#62-one-copy-per-unreported-frame), and counted. The price is a temporary extra texture per further frame recorded before the first report. |
| H12 formats | sRGB and float views are refused until the owner decides about color conversion. |

**Also for that report:** hosted DX12 contexts use the custody table before the modes that decision 8 lists after standalone ([§14](#14-relation-to-other-work)); and after an unconfirmed device loss an unresolved hosted context is kept until the process ends ([§10.3](#103-device-loss)).

## 16. Open questions and limits

| # | Question | Until then | For |
| --- | --- | --- | --- |
| 1 | Convert colors for sRGB and float targets? It needs the color decision of P04/P05 and possibly a shader variant. | `unsupported_format`; hosts pass a UNORM view | Owner |
| 2 | Lower the priority of the checked external API (Phase 3 slice 5) once hosted DX12 is accepted? | order unchanged | Owner |
| 3 | Support a bound depth buffer in a native pass? | ask for a separate pass; on request a `m_depth_format` field and a larger pipeline table | API review |
| 4 | Keep unresolved work after a confirmed device loss instead of releasing it (Phase 3 decision 7)? WARP can still run it. It also concerns standalone contexts, where no order of release avoids the crash. **Recommended by the GPU review: leave decision 7 unchanged.** Optional: keep unproven work only for **standalone** contexts on a **software adapter**. The price is that the process gets no new WARP device after such a loss, because the kept work holds the old one. | released; hosts release their queue first ([§10.3](#103-device-loss)) | Owner |

**Decided:** hosted DX12 contexts share the eight custody entries; D and F go before Phase 3 slice 1b (both Core). No overloads for the global `fgui::render` (API review).

**To verify first in slice E:** null descriptors sample as transparent on hardware (confirmed on WARP, and on one graphics card on 2026-12-23), and the cost of a pipeline's first use is acceptable.

**Limits:** single GPU node; one DIRECT queue per context; sample quality 0; no bundles, deferred contexts or protected resources; D3D11On12 is not claimed; no FlashGUI GPU timing in hosted mode.

## 17. Review findings

R = architecture, P = public API, G = Direct3D and lifetime review, all of 2026-12-21 on the first version (SHA-256 `a31d658b9e38...`). None is rejected.

| # | Finding | Resolution | Section |
| --- | --- | --- | --- |
| R1 | The DX12 seam proof cannot run, its matrices are pinned to older source | Step D0: `agent-14` re-pins and records after 1a, before the seam | [3.5](#35-proof-that-the-seams-preserve-behavior), [12](#12-slices) |
| R2 | A lost ticket blocks shutdown, eight such contexts block every DX12 mode | `report_idle`; exhaustion test across modes | [5.2](#52-states), [5.3](#53-what-the-host-may-do), [13.4](#134-lifetime-faults) |
| R3 | Slice 1b does not cover hosted entries | 1b amended in the completion design: files, limits, who adds the checks, tests | [10.2](#102-use-of-the-phase-3-custody-table) |
| R4 | Owner of use masks and readiness unclear | `c_hosted_uploads` in `hosted_uploads.h`, slice E, not part of A | [3.1](#31-classes), [5.4](#54-reuse-and-retirement) |
| R5 | Mode detection in C, DX11 answers and size between frames unspecified | `dynamic_cast` to the hosted backend; DX11 answers as default bodies; reported size defined | [2.1](#21-render-mode), [2.2](#22-a-context-without-a-window), [11](#11-lifecycle-misuse) |
| R6 | Nobody rechecks `backend.h` after 1a step 2 | D's author, on the accepted source | [3.1](#31-classes) |
| R7 | "Without changing the statements" was untrue for `prepare_instances` | Changed signatures listed per function; order of messages kept | [3.2](#32-dx11-seam-c_dx11_pipeline) |
| R8 | Accepting sRGB and float with a brighter look | Refused for now, advice for such hosts | [9](#9-formats-and-samples) |
| P1 | The default format hides a mismatch | `DXGI_FORMAT_UNKNOWN`, required | [4.2](#42-backend-headers) |
| P2 | The shortest report call is the wrong one | No defaults | [4.2](#42-backend-headers) |
| P3 | A forgotten report looks like load | `hosted_status::unreported`, logged once | [4.1](#41-flashguihostedh-new-no-d3d-types), [5.2](#52-states) |
| P4 | Uneven ticket rules | Every `ok` begin is settled by a report or `report_idle`; begin and end return the same ticket; empty tickets and empty frames give `ok` | [4.1](#41-flashguihostedh-new-no-d3d-types), [5.2](#52-states) |
| P5 | Surplus surface | `get_frame_state`, `hosted_frame_state`, `hosted_discard` and `reason` removed | [4.3](#43-what-the-owners-sketch-had-and-this-does-not) |
| P6 | Shutdown of an empty context looks like a failure | `ok` | [10.1](#101-checked-and-unchecked-shutdown), [11](#11-lifecycle-misuse) |
| P7 | Header comments miss contracts | Serialization, `Signal` order, false reports, exceptions added | [4.1](#41-flashguihostedh-new-no-d3d-types), [4.2](#42-backend-headers) |
| P8 | "Hosted" already means something else | Terms defined; slice J relabels | [2.1](#21-render-mode) |
| P9 | Low: include cost of `<d3d11.h>`; ambiguous `begin_frame_hosted(ui, {})` | Forward declarations; harmless, documented | [4.2](#42-backend-headers), [4.3](#43-what-the-owners-sketch-had-and-this-does-not) |
| G DX12-1 | A submitted frame whose point never passes is a dead end | A second `report_submitted` replaces or withdraws the point | [5.2](#52-states), [5.3](#53-what-the-host-may-do), [13.4](#134-lifetime-faults) |
| G DX12-2 | Uploads under an active predicate | Must be disabled; tested | [6.3](#63-where-copies-are-recorded), [7.5](#75-state-after-a-hosted-frame), [13.4](#134-lifetime-faults) |
| G N1 | Several lists: converse rule missing | All execute in recording order, or none | [5.3](#53-what-the-host-may-do) |
| G N2 | Fences that only look right | Shared fences and CPU signals named | [5.3](#53-what-the-host-may-do) |
| G N3 | A retained entry holds the host's device | Stated, goes into the integration guide | [10.2](#102-use-of-the-phase-3-custody-table) |
| G N4 | Sample quality cannot be described | Quality 0 only | [4.2](#42-backend-headers), [9](#9-formats-and-samples) |
| G N5 | Missing lifetime cases | Added | [13.4](#134-lifetime-faults) |
| G N6 | Null descriptors confirmed on WARP only | Hardware check is an entry condition of E | [6.1](#61-creating-a-texture), [12](#12-slices) |
| G DX11-1 | Ranged constant buffer restore gated on the wrong condition | `ConstantBufferOffsetting`, with a test of the false branch | [8.2](#82-capture-and-restore-set), [13.1](#131-h16-coverage) |
| G DX11-2 | UAV range and start slot unspecified | 8 or 64 slots; first bound slot | [8.2](#82-capture-and-restore-set) |
| G DX11-3 | Multisampled views excluded by the wording | `TEXTURE2DMS` accepted | [9](#9-formats-and-samples) |
| G DX11-4 | Multithread protection and open queries are documentation only | Accepted limit | [8.5](#85-contexts-and-restrictions) |
| Core | New textures missing in a second frame recorded before the first report | Each unreported frame carries its own copy; no new API | [6.2](#62-one-copy-per-unreported-frame) |

### Re-check

On version `0cdcdf13d145...`. N = architecture notes, R2 = Direct3D and lifetime. None is rejected. All first-round findings were confirmed as resolved, except for the wrong expectation in R2-2.

| # | Finding | Resolution | Section |
| --- | --- | --- | --- |
| R2-1, medium | The host cannot know whether a frame contains uploads, so it cannot follow the rule for executing lists again | `m_uploads`, the total of the frame; again only if it is 0 | [4.1](#41-flashguihostedh-new-no-d3d-types), [5.3](#53-what-the-host-may-do), [13.4](#134-lifetime-faults) |
| R2-2 | A dropped upload list is not visible to the debug layer | Pixels decide, also for the predicate case | [13.4](#134-lifetime-faults) |
| R2-3 | What a `busy` `report_idle` does to proven slots | Freed first, as in every report; nothing else changes | [5.2](#52-states), [13.2](#132-state-machine-on-the-cpu) |
| R2-4 | "Reports twice" contradicts the table | The row covers resolved frames only; withdrawal named. The table is unchanged. | [5.3](#53-what-the-host-may-do) |
| R2-5 | Bound not in bytes; undrawn textures copied into every frame | `(m_frame_count + 1)` times the size; later frames copy only what they draw | [6.2](#62-one-copy-per-unreported-frame), [6.3](#63-where-copies-are-recorded) |
| R2-6, R2-7 | Completion design | Corrected there | [completion design](dx12_completion_design.md#later-amendments) |
| N1 | No hosted workload validates the byte defaults | Row added in the completion design | [completion design](dx12_completion_design.md#11-validating-the-defaults) |
| N2 | "Exactly one report" is not true | "Settled by a report or `report_idle`" in the comments and the text | [4](#4-public-api), [5.2](#52-states) |
| N3 | After an unconfirmed removal the entry is held until exit | Stated, goes into the integration guide | [10.3](#103-device-loss) |
| N4 | Hosted entries enroll before slice 3 | Stated, listed for the owner | [14](#14-relation-to-other-work), [15](#15-requirements-coverage) |
| N5 | C's acceptance needs test files of G | The DX11 half of G is C's gate | [12](#12-slices) |

### Clarifications of 2026-12-22

C1 to C4 come from the review of slice A and the author of the DX11 regressions, C5 to C9 from the implementation and the two reviews of slice C, C10 to C14 from the reviews of slices E and F. No declaration in [§4](#4-public-api) changed; C2 to C4 follow the comments in the frozen header.

| # | Unclear | Settled | Section |
| --- | --- | --- | --- |
| C1 | Private interface of `c_hosted_frames` was older than the code | Throwing constructor, `frame_open` from begin, `owns()`, meaning of `recorded`; duties of slice E | [5.2](#52-states), [13.4](#134-lifetime-faults) |
| C2 | DX11 report with a nonempty ticket after device loss: `device_lost` or `invalid_ticket` | `invalid_ticket`; identity comes before device loss on both APIs | [5.2](#52-states), [10.3](#103-device-loss), [11](#11-lifecycle-misuse) |
| C3 | Status for a target view of an unsupported kind | `invalid_argument`; `unsupported_format` is for format, sample count and quality only | [9](#9-formats-and-samples), [11](#11-lifecycle-misuse) |
| C4 | `m_dropped_instances` after a failed `Map` on DX11 | 0 in `s_hosted_result`, which counts failed growth only; the whole frame in `s_frame_stats` | [4.1](#41-flashguihostedh-new-no-d3d-types), [4.4](#44-frame-results-and-statistics), [8.1](#81-order-inside-end_frame_hosted) |
| C5 | Who removes the views that conflict with the target | FlashGUI, before it binds the target; otherwise the host's debug log fills with hazard warnings | [8.1](#81-order-inside-end_frame_hosted), [8.3](#83-hazards) |
| C6 | Device loss noticed inside `end_frame_hosted` | The reason is read before and after replay; `device_lost`, frame closed, host state restored | [8.1](#81-order-inside-end_frame_hosted), [10.3](#103-device-loss) |
| C7 | `end_frame_hosted` after a plain `render->begin_frame()` | `no_frame`, and the skipped frame is closed | [11](#11-lifecycle-misuse) |
| C8 | Empty, failed and lost frames in `s_frame_stats` | Empty: submitted, on both APIs. Failed upload or lost: `m_skipped` | [4.4](#44-frame-results-and-statistics) |
| C9 | Host swaps its context state between frames | UAV slot count and saved state are taken fresh in every frame | [8.2](#82-capture-and-restore-set) |
| C10 | Whether a list may still be open when its frame is reported (GPU review of E and F, M1) | No, close or release it first. After a failed `Close`: release it, never close it again. Comments in the frozen header only, agreed by the API review. | [4.1](#41-flashguihostedh-new-no-d3d-types), [5.3](#53-what-the-host-may-do) |
| C11 | Work still queued after a confirmed loss (M2) | The host releases the last reference to its queue first, swapchains included; limits stated | [10.3](#103-device-loss), [16](#16-open-questions-and-limits) |
| C12 | Hosted setup disposed of standalone windows (L1); when "later" is (L2) | It collects hosted entries only; by the next D3D12 setup of the same library copy | [10.1](#101-checked-and-unchecked-shutdown), [10.2](#102-use-of-the-phase-3-custody-table) |
| C13 | Invariants that no text stated | Three, with their reasons; `failed` from `c_hosted_frames::begin` | [5.2](#52-states) |
| C14 | A dropped context kept the lost device, and nothing the host could call released it (diff review, S3-1); who collects (S3-2) | `initialize_hosted` also collects when it returns `device_lost`; external and caller-window setups never do | [4.2](#42-backend-headers), [10.1](#101-checked-and-unchecked-shutdown), [10.2](#102-use-of-the-phase-3-custody-table), [10.3](#103-device-loss) |
