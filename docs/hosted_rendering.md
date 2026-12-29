<a id="hosted-rendering"></a>

# Hosted rendering

FlashGUI can draw inside a frame you record yourself. You own the device, the command list or context, the root target, submission and presentation. FlashGUI never executes, signals, waits or presents. Status: new, and tested mainly on **WARP, Microsoft's software renderer**. On a graphics card there were only short offscreen tests, on one NVIDIA RTX 4070 Ti. Real GPU removal with D3D11 and performance are untested too.

## Which mode to use

| You want | Use |
| --- | --- |
| an overlay or tool that needs nothing from your renderer | own window, or your HWND |
| the UI in your swapchain, with FlashGUI recording and submitting its own work after yours | your swapchain |
| the UI inside your own command list, render pass or immediate context, or in a target that is no swapchain | hosted |

(`hosted_demo/` is older than this mode: it shows the "your HWND" and "your swapchain" modes.)

Hosted mode always uses an explicit `fgui::c_context`. Draw through `ui.get_renderer()` between begin and end, push input into `ui.get_input()`, pass the target size with every frame, and serialize every call on one context. Calls return an `s_hosted_result`; it converts to `true` for `hosted_status::ok` and `m_error` holds the `HRESULT`. Root targets are `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM` or `R10G10B10A2_UNORM` with 1, 2, 4 or 8 samples (quality 0), as far as the device supports them. **sRGB and float targets are refused** (`unsupported_format`); for an sRGB swapchain, pass a UNORM view of the buffer.

## D3D11 example

The state of your immediate context is restored by `end_frame_hosted`, and there is nothing to report:
```cpp
#include <d3d11.h>
#include <flashgui_dx11.h>

bool start_ui(fgui::c_context& ui, ID3D11Device* device, ID3D11DeviceContext* immediate) {
	fgui::s_hosted_dx11_config config;
	config.m_device = device;
	config.m_context = immediate;
	return static_cast<bool>(fgui::initialize_hosted(ui, config));
}

// after your scene, before your Present
bool draw_ui(fgui::c_context& ui, ID3D11RenderTargetView* target, UINT width, UINT height) {
	fgui::s_hosted_dx11_frame frame;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	if (!fgui::begin_frame_hosted(ui, frame))
		return false; // minimized or device lost

	fgui::c_renderer& draw = *ui.get_renderer();
	draw.draw_quad({ 16, 16 }, { 240, 48 }, { 0.1f, 0.12f, 0.15f, 0.9f });
	draw.draw_text("Hosted", { 28, 28 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	return static_cast<bool>(fgui::end_frame_hosted(ui));
}

bool stop_ui(fgui::c_context& ui) {
	return static_cast<bool>(fgui::shutdown_hosted(ui));
}
```

## D3D12 example

D3D12 cannot tell FlashGUI when your GPU is done, so every frame has a ticket that you report:
```cpp
#include <flashgui_dx12.h>

bool start_ui(fgui::c_context& ui, ID3D12Device* device, DXGI_FORMAT target_format) {
	fgui::s_hosted_dx12_config config;
	config.m_device = device;
	config.m_format = target_format;
	config.m_frame_count = 3; // 1..16: your frames in flight times your ui passes per frame
	return static_cast<bool>(fgui::initialize_hosted(ui, config));
}

// the list is an open DIRECT list, the target is in RENDER_TARGET and already holds your scene
fgui::c_hosted_ticket record_ui(fgui::c_context& ui, ID3D12GraphicsCommandList* list,
		D3D12_CPU_DESCRIPTOR_HANDLE target, UINT width, UINT height) {
	fgui::s_hosted_dx12_frame frame;
	frame.m_list = list;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	const auto begun = fgui::begin_frame_hosted(ui, frame);
	if (!begun)
		return {}; // minimized, busy, unreported (a report is missing) or device lost: no ui this frame

	fgui::c_renderer& draw = *ui.get_renderer();
	draw.draw_quad({ 16, 16 }, { 240, 48 }, { 0.1f, 0.12f, 0.15f, 0.9f });
	draw.draw_text("Hosted", { 28, 28 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	if (!fgui::end_frame_hosted(ui))
		OutputDebugStringA("the ui was not drawn\n");
	return begun.m_ticket; // report it either way
}

// call after record_ui, once you have set your own state again and recorded the rest of the list
bool submit_ui(fgui::c_context& ui, fgui::c_hosted_ticket ticket, ID3D12CommandQueue* queue,
		ID3D12GraphicsCommandList* list, ID3D12Fence* fence, UINT64 value) {
	if (FAILED(list->Close())) {
		(void)fgui::report_discarded(ui, ticket); // release this list, never close it again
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

// first wait until your queue has finished these lists, then close or release every one of them.
// after a device loss, release your swapchains and your command queue instead of waiting
bool stop_ui(fgui::c_context& ui) {
	(void)fgui::report_idle(ui); // settles frames whose ticket was lost or completion is unknown
	return static_cast<bool>(fgui::shutdown_hosted(ui)); // busy or unreported: something is still open
}
```
An empty ticket (a skipped frame) may be reported like any other; it does nothing.

## Managed targets

Hosted D3D11 and D3D12 only, outside native render passes (`hosted_pass::none` on D3D12). Between frames, create a `target_handle` with `auto panel = draw.create_target({ 128, 64 });` and check for an empty handle. FlashGUI owns the texture and views. Each dimension is 1–16384 pixels, subject to device, slot and memory limits. The format is always premultiplied `R8G8B8A8_UNORM`, one sample, one mip, regardless of the root.

Call this helper immediately after a successful `begin_frame_hosted`, before any root draws, clips, transforms or layers. It assumes scale 1 for the example sizes.

```cpp
bool draw_panel(fgui::c_renderer& draw, fgui::target_handle panel) {
	if (!draw.begin_target(panel))
		return false;
	draw.draw_quad({ 0, 0 }, { 128, 64 }, { 0.1f, 0.4f, 0.8f, 0.8f });
	return draw.end_target() && draw.draw_target(panel, fgui::s_rectf::from_edges(16, 16, 144, 80));
}
```

- One scope per frame, no nesting. Replay clears it to transparent black even without draws, never clears the root, and finishes the target's layers before the root's. Each starts with full clip and identity transform. `target_size()` follows the active surface at the frame's unchanged DPI scale.
- Only the root may sample the live target just ended, repeatedly in that frame. No feedback, previous-frame sampling or native texture access. `draw_target` records the full texture with linear clamp, directed logical bounds and optional straight RGBA tint.
- Finish with `end_frame_hosted` even on a false return, or abandon the frame. An open target at frame end causes abandonment and failure (direct `end_frame()` throws `std::logic_error`). If drawing throws, call `draw.abandon_frame()`. On D3D12 keep and report the original begin ticket in all cases.
- When finished, call `draw.destroy_target(panel)`. This invalidates copies immediately, not recorded uses; still end an open scope. To change size, create another target between frames. See [resource lifetime](resource_lifetime.md#ids-atlases-and-uploads-today).

## Rules that are easy to get wrong (D3D12)
- **Report every frame whose begin returned `ok`**, also after a failed end, an abandoned or an empty frame. Use `report_submitted` with your fence, `report_discarded` for lists that never ran and never will, or `report_completed` if you have no fence and know the GPU is done. Unreported frames fill the `m_frame_count` slots, then begin returns `unreported`.
- **Close or release the frame's lists before you report it completed, discarded or idle.** A managed clear alone records barriers and a write, even with zero draws and uploads. After a failed `Close`, only release the list: closing it again is an error, and it cannot be reset.
- **Wait for your fence before `shutdown_hosted`**, otherwise it returns `busy` and releases nothing.
- **After a device loss, release the last reference to the command queue before you shut FlashGUI down** (`shutdown_hosted`, `context.shutdown()` or the destructor). Swapchains created on that queue hold a reference too. Close or release the unreported lists first.
- **To recover from a device loss**, shut every context on that device down that way before you create the new device. If a context was destroyed, or `context.shutdown()` called, with work still in flight, what it left behind holds the lost device and creating a new one can fail. Close or release its lists, release the command queue, then call `initialize_hosted` once with the lost device and an empty context: it returns `device_lost` and frees what was left. Then release the lost device and create the new one. (This needs a loss reason that FlashGUI counts as confirmed, see [device loss](hosted_rendering_design.md#103-device-loss).)
- **Inside a native render pass** set `frame.m_pass = fgui::hosted_pass::native` and call `record_uploads_hosted(ui, list)` after drawing and before `BeginRenderPass`. If you forget, `end_frame_hosted` still returns `ok`; only its `m_missing_draws` shows that new text and images were not drawn.
- **With a managed target**, uploads are automatic at end. Both passes' required inputs take priority over unrelated retries, which may stay pending. If explicit `record_uploads_hosted` fails preparing a required copy, retries and `end_frame_hosted` return the same failure without recording either pass. A bad list argument is correctable. End or abandon; earlier copies remain on the ticket.
- **Set your state again after `end_frame_hosted`:** pipeline, graphics root signature and root arguments, both descriptor heaps (and compute descriptor tables), viewports, scissor rectangles, topology, index buffer, vertex buffers 0 and 1, and, outside a native pass, render targets. Disable predication, variable rate shading, programmable sample positions and view instancing masks before it (predication also before `record_uploads_hosted`); they would affect the UI.
- Run a frame's lists again only if `m_uploads` from `end_frame_hosted` is 0. If one frame uses several lists, execute all of them in recording order, or none.
- All frames of a context go to one DIRECT queue. The device needs shader model 6.0.
- `context.shutdown()` and the destructor do not check: work that cannot be proven finished stays allocated, with a reference to your device. Hosted and standalone D3D12 contexts share a limit of eight per linked copy of FlashGUI (`limit_reached`).
- One hosted context may use 512 MiB (`s_context_config::m_memory_limit`), and nothing new is allocated while earlier contexts still hold 1 GiB (`fgui::set_retention_limit`). Over a limit `initialize_hosted` returns `limit_reached`, new images, fonts and managed targets can return empty handles, and a frame can miss draws (`m_missing_draws`, `m_dropped_instances`).
- With frame statistics on, `m_presented` is always false in hosted mode, and `m_gpu_missing` grows with every recorded frame, on both APIs: there is no GPU timing.

## Linking

One static library holds both backends, so **a host that uses only D3D11 still links `d3d12`, `dxgi`, `dwrite`, `d3dcompiler` and `dxguid`**. In your own Visual Studio project add those five; `d3d11`, `dcomp` and `advapi32` come with the MSBuild library. The CMake target brings all of them.

## The full contract

The full contract is in [hosted.h](../flashgui/include/flashgui/hosted.h) and the [hosted rendering design](hosted_rendering_design.md#4-public-api).
