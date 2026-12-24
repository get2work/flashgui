#include <flashgui_dx11.h>
#include <flashgui_dx12.h>
#include "../flashgui/dx12_backend.h"
#include "../flashgui/resources.h"
#include "gpu_fixture.h"
#include "gpu_watchdog.h"
#include "owned_process.h"
#include "unpaced.h"
#include <crtdbg.h>
#include <imm.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <sstream>
#include <thread>
#include <utility>

#pragma comment(lib, "imm32.lib")

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr uint8_t red[] = { 255, 0, 0, 255 };
	constexpr uint8_t blue[] = { 0, 0, 255, 255 };

	struct s_assets {
		image_handle m_image;
		font_handle m_font;
	};

	void check_counts(const c_renderer& renderer, uint32_t capacity, uint32_t images, uint32_t fonts, uint32_t pending) {
		const auto stats = renderer.get_resource_stats();
		FGUI_CHECK(stats.m_capacity == capacity && !stats.m_exhausted_slots);
		FGUI_CHECK(stats.m_live_images == images && stats.m_live_fonts == fonts);
		FGUI_CHECK(stats.m_pending_releases == pending);
	}

	void check_live(c_renderer& renderer, s_assets assets) {
		FGUI_CHECK(renderer.is_valid(assets.m_image) && renderer.is_valid(assets.m_font));
		FGUI_CHECK(renderer.get_font(L"Verdana", 16) == assets.m_font);
		const auto size = renderer.measure_text("H", assets.m_font);
		const auto by_family = renderer.measure_text("H", L"Verdana", 16);
		FGUI_CHECK(size.x > 0 && size.y > 0 && size.x == by_family.x && size.y == by_family.y);
	}

	s_assets load(c_renderer& renderer, const uint8_t* pixel) {
		const s_assets assets{ renderer.load_image(pixel, 1, 1), renderer.get_font(L"Verdana", 16) };
		FGUI_CHECK(assets.m_image != 0 && 0 != assets.m_font);
		const auto& resources = s_backend_access::resources(renderer);
		FGUI_CHECK(resources.resolve(assets.m_image) == 2 && resources.resolve(assets.m_font) == 3);
		check_live(renderer, assets);
		return assets;
	}

	void draw(c_renderer& renderer, s_assets assets) {
		renderer.draw_image(assets.m_image, { 0, 0 }, { 8, 8 });
		renderer.draw_text("H", { 12, 0 }, assets.m_font, { 1, 1, 1, 1 });
	}

	void reject(c_renderer& renderer, s_assets invalid) {
		FGUI_CHECK(!renderer.is_valid(invalid.m_image) && !renderer.is_valid(invalid.m_font));
		const auto& resources = s_backend_access::resources(renderer);
		FGUI_CHECK(!resources.resolve(invalid.m_image) && !resources.resolve(invalid.m_font));
		const auto size = renderer.measure_text("H", invalid.m_font);
		FGUI_CHECK(size.x == 0 && size.y == 0);
		draw(renderer, invalid);
		renderer.unload_image(invalid.m_image);
		renderer.unload_font(invalid.m_font);
	}

	void check_frame(const c_renderer& renderer, uint64_t id, uint64_t instances, bool abandoned = false) {
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == id);
		FGUI_CHECK(stats.m_instances == instances && stats.m_abandoned == abandoned);
		FGUI_CHECK(!stats.m_skipped && stats.m_submitted == !abandoned);
		FGUI_CHECK(stats.m_drawn_instances == (abandoned ? 0 : instances));
	}

	void verify_frame(c_renderer& renderer, s_assets assets, uint64_t id, s_assets invalid = {}) {
		renderer.begin_frame();
		reject(renderer, invalid);
		check_live(renderer, assets);
		draw(renderer, assets);
		renderer.end_frame();
		check_frame(renderer, id, 2);
	}

	void pump() {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			FGUI_CHECK(msg.message != WM_QUIT);
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	// windows waits 2 s for its text service, which a private desktop lacks, on nearly every activation. call before any window
	void disable_text_service() { FGUI_CHECK(ImmDisableIME(0)); }

	// a private desktop shows nothing, and says so
	bool presented(HRESULT hr) {
		if (FAILED(hr))
			std::printf("HRESULT 0x%08lx: Present\n", static_cast<unsigned long>(hr));
		return hr == S_OK || hr == DXGI_STATUS_OCCLUDED;
	}

	void check_idle(const c_context& context) {
		FGUI_CHECK(!context.get_window() && !context.get_renderer());
		FGUI_CHECK(!is_window_alive(context) && !is_device_lost(context));
	}

	void close_window(c_window& target) {
		const auto hwnd = target.handle;
		FGUI_CHECK(PostMessageW(hwnd, WM_CLOSE, 0, 0));
		pump();
		FGUI_CHECK(!IsWindow(hwnd) && !target.handle);
	}

	auto hidden_window() {
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
			WS_POPUP, 0, 0, 160, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		FGUI_CHECK(host && !IsWindowVisible(host.get()));
		return host;
	}

	c_dx12_backend& get_dx12(c_renderer* renderer) {
		const auto backend = dynamic_cast<c_dx12_backend*>(s_backend_access::get(renderer));
		FGUI_CHECK(backend);
		return *backend;
	}

	void check_custody(uint32_t entries, uint32_t retained = 0) {
		const auto stats = get_retention_stats();
		FGUI_CHECK(stats.m_entries == entries && stats.m_retained_entries == retained && !stats.m_retained_bytes);
	}

	// a refused setup reports itself, which the isolated runner would take for an unexpected error
	void check_refused(c_context& context, const char* reason) {
		std::ostringstream log;
		const auto original = std::cerr.rdbuf(log.rdbuf());
		const bool initialized = initialize_unpaced(context, 2);
		std::cerr.rdbuf(original);
		FGUI_CHECK(!initialized && log.str().find(reason) != std::string::npos);
		check_idle(context);
	}

	struct s_pair {
		s_assets m_first;
		s_assets m_second;
	};

	s_pair interleave(c_context& first, c_renderer& b, c_input& source, c_window& target, bool hosted = false) {
		pump();
		auto& a = *first.get_renderer();
		auto& messages = first.get_input();
		auto& owned = *first.get_window();
		FGUI_CHECK(&a != &b && &messages != &source && owned.handle != target.handle);
		FGUI_CHECK(initialize_unpaced_dx11(first));
		if (!hosted)
			FGUI_CHECK(!initialize(first));
		FGUI_CHECK(first.get_renderer() == &a && first.get_window() == &owned);
		FGUI_CHECK(is_window_alive(first) && !is_device_lost(first));
		const auto left = load(a, red);
		const auto right = load(b, blue);
		FGUI_CHECK(left.m_image != right.m_image && left.m_font != right.m_font);
		check_counts(a, 2, 1, 1, 0);
		check_counts(b, texture_capacity, 1, 1, 0);
		a.set_frame_stats(true);
		set_vsync(first, false);

		// the resize latch belongs only to the window which received WM_SIZE
		const auto size = target.get_size();
		FGUI_CHECK(SetWindowPos(owned.handle, nullptr, 0, 0, 407, 283, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER));
		pump();
		FGUI_CHECK(owned.needs_resize() && !target.needs_resize());
		FGUI_CHECK(owned.get_size().x != size.x && target.get_size().x == size.x && target.get_size().y == size.y);
		a.begin_frame();
		b.begin_frame();
		draw(b, right);
		b.end_frame();
		a.end_frame();
		s_frame_stats stats{};
		FGUI_CHECK(!b.get_frame_stats(stats));
		FGUI_CHECK(a.get_frame_stats(stats) && stats.m_frame_id == 1 && stats.m_skipped && !stats.m_submitted);
		FGUI_CHECK(!owned.needs_resize() && !target.needs_resize());
		b.set_frame_stats(true);

		SendMessageW(owned.handle, WM_CHAR, 'A', 1);
		if (hosted)
			source.add_text(L'B');
		else {
			SendMessageW(target.handle, WM_CHAR, 'B', 1);
			SendMessageW(owned.handle, WM_LBUTTONDOWN, MK_LBUTTON, 0);
			FGUI_CHECK(GetCapture() == owned.handle);
			SendMessageW(target.handle, WM_LBUTTONUP, 0, 0);
			FGUI_CHECK(GetCapture() == owned.handle);
			SendMessageW(owned.handle, WM_LBUTTONUP, 0, 0);
			FGUI_CHECK(!GetCapture());
		}
		a.begin_frame();
		FGUI_CHECK(messages.state().text_input == L"A" && source.state().text_input.empty());
		reject(a, right);
		draw(a, left);
		b.begin_frame();
		FGUI_CHECK(source.state().text_input == L"B" && messages.state().text_input == L"A");
		reject(b, left);
		draw(b, right);
		b.draw_image(right.m_image, size - 1, { 1, 1 });
		b.end_frame();
		check_frame(b, 2, 3);
		FGUI_CHECK(messages.get_frame() == 1 && source.get_frame() == 2);
		FGUI_CHECK(messages.state().text_input == L"A" && source.state().text_input.empty());
		a.end_frame();
		check_frame(a, 2, 2);
		check_counts(a, 2, 1, 1, 0);
		check_counts(b, texture_capacity, 1, 1, 0);

		a.begin_frame();
		draw(a, left);
		verify_frame(b, right, 3, left);
		a.abandon_frame();
		check_frame(a, 3, 2, true);
		check_frame(b, 3, 2);
		FGUI_CHECK(messages.get_frame() == 3 && source.get_frame() == 3);
		return { left, right };
	}
}

FGUI_TEST(resource_generations) {
	uint32_t generation = UINT32_MAX - 1;
	FGUI_CHECK(c_resources::advance_generation(generation) && generation == UINT32_MAX);
	FGUI_CHECK(!c_resources::advance_generation(generation) && generation == UINT32_MAX);

	c_resources table(s_context_config{ 1 });
	const auto image = table.candidate<image_handle>();
	const auto font = table.candidate<font_handle>();
	FGUI_CHECK(table.index(image) == 1 && table.index(font) == 1);
	FGUI_CHECK(!table.resolve(image) && !table.remove(image));
	// private corruption controls: hold owner and generation fixed while varying kind or index
	static_assert(sizeof(image) == sizeof(font));
	font_handle wrong_kind;
	std::memcpy(&wrong_kind, &image, sizeof(image));
	FGUI_CHECK(!table.index(wrong_kind));
	constexpr auto index_offset = sizeof(uint64_t) + sizeof(uint32_t);
	static_assert(index_offset + sizeof(uint16_t) < sizeof(image));
	for (const uint16_t index : { uint16_t{ 0 }, uint16_t{ 2 }, uint16_t{ UINT16_MAX } }) {
		auto invalid = image;
		std::memcpy(reinterpret_cast<unsigned char*>(&invalid) + index_offset, &index, sizeof(index));
		FGUI_CHECK(!table.index(invalid) && !table.resolve(invalid) && !table.remove(invalid));
	}
	for (const texture_handle slot : { texture_handle{ 0 }, texture_handle{ 1 }, texture_handle{ 256 } }) {
		table.commit(image, slot);
		FGUI_CHECK(!table.resolve(image) && table.candidate<image_handle>() == image);
	}
	table.commit(image, 255);
	FGUI_CHECK(!table.resolve(font) && !table.remove(font));
	FGUI_CHECK(!table.candidate<font_handle>() && !table.candidate<image_handle>());
	FGUI_CHECK(table.resolve(image) == 255 && table.remove(image) == 255 && !table.remove(image));
	const auto replacement = table.candidate<image_handle>();
	FGUI_CHECK(replacement && image && replacement != image);
	table.commit(replacement, 255);
	FGUI_CHECK(!table.resolve(image) && !table.remove(image) && table.resolve(replacement) == 255);
}

FGUI_TEST(context_pair_dx11) {
	if (!owned_worker("context_pair_dx11"))
		return;
	c_context first(s_context_config{ 2 }), second;
	FGUI_CHECK(initialize_unpaced_dx11(first, 2) && initialize_unpaced_dx11(second, 3));
	const auto pair = interleave(first, *second.get_renderer(), second.get_input(), *second.get_window());
	FGUI_CHECK(!render && !window && input.get_frame() == 0);
	close_window(*first.get_window());
	FGUI_CHECK(!is_window_alive(first) && is_window_alive(second));
	const auto before = first.get_input().get_frame();
	first.get_input().add_text(L'R');
	first.shutdown();
	pump();
	check_idle(first);
	verify_frame(*second.get_renderer(), pair.m_second, 4, pair.m_first);

	FGUI_CHECK(initialize_unpaced_dx11(first, 2));
	FGUI_CHECK(first.get_input().get_frame() == before);
	auto& renderer = *first.get_renderer();
	check_counts(renderer, 2, 0, 0, 0);
	const auto fresh = load(renderer, blue);
	FGUI_CHECK(fresh.m_image != pair.m_first.m_image && fresh.m_font != pair.m_first.m_font);
	renderer.set_frame_stats(true);
	renderer.begin_frame();
	FGUI_CHECK(first.get_input().state().text_input == L"R");
	reject(renderer, pair.m_first);
	draw(renderer, fresh);
	renderer.end_frame();
	check_frame(renderer, 1, 2);
	second.shutdown();
	pump();
	check_idle(second);
	verify_frame(renderer, fresh, 2, pair.m_second);
	close_window(*first.get_window());
	first.shutdown();
	pump();
	FGUI_CHECK(!render && !window && input.get_frame() == 0);
}

FGUI_TEST(context_default_dx11) {
	if (!owned_worker("context_default_dx11"))
		return;
	FGUI_CHECK(!render && !window && initialize_unpaced_dx11(2));
	c_context first(s_context_config{ 2 });
	FGUI_CHECK(initialize_unpaced_dx11(first, 3));
	const auto pair = interleave(first, *render, input, *window);
	const auto hwnd = window->handle;
	input.add_text(L'D');
	render->wait_for_gpu();
	render.reset();
	FGUI_CHECK(!render && window && IsWindow(hwnd));
	window.reset();
	pump();
	FGUI_CHECK(!IsWindow(hwnd) && !is_window_alive() && is_window_alive(first));
	verify_frame(*first.get_renderer(), pair.m_first, 4, pair.m_second);
	FGUI_CHECK(initialize_unpaced_dx11(2) && input.get_frame() == 3);
	check_counts(*render, texture_capacity, 0, 0, 0);
	const auto fresh = load(*render, red);
	FGUI_CHECK(fresh.m_image != pair.m_second.m_image && fresh.m_font != pair.m_second.m_font);
	render->set_frame_stats(true);
	render->begin_frame();
	FGUI_CHECK(input.state().text_input == L"D");
	reject(*render, pair.m_second);
	draw(*render, fresh);
	render->end_frame();
	check_frame(*render, 1, 2);
	close_window(*window);
	FGUI_CHECK(!is_window_alive() && is_window_alive(first));
	render.reset();
	window.reset();
	verify_frame(*first.get_renderer(), pair.m_first, 5, fresh);
	first.shutdown();
	pump();
}

FGUI_TEST(context_existing_dx12) {
	if (!owned_worker("context_existing_dx12"))
		return;

	// match the owned backend's adapter, but leave the process-wide D3D12 layer off
	ComPtr<IDXGIFactory7> factory;
	const auto hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
	if (hr == E_NOINTERFACE)
		FGUI_SKIP("IDXGIFactory7 unavailable");
	FGUI_CHECK(hr == S_OK);
	ComPtr<IDXGIAdapter1> adapter;
	const auto found = factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
	if (found == DXGI_ERROR_NOT_FOUND)
		FGUI_SKIP("no DX12 adapter");
	FGUI_CHECK(found == S_OK);
	DXGI_ADAPTER_DESC1 desc{};
	FGUI_CHECK(adapter->GetDesc1(&desc) == S_OK);
	if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
		FGUI_SKIP("selected DX12 adapter is software");
	ComPtr<ID3D12Device> device;
	const auto created = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
	if (created == DXGI_ERROR_UNSUPPORTED)
		FGUI_SKIP("selected adapter lacks DX12 feature level 11_0");
	FGUI_CHECK(created == S_OK);
	ComPtr<ID3D12InfoQueue> messages;
	const auto layer = device.As(&messages);
	if (layer == S_OK)
		FGUI_SKIP("D3D12 debug layer already active on the host");
	FGUI_CHECK(layer == E_NOINTERFACE);
	std::printf("DX12 host adapter=%ls D3D layer=0\n", desc.Description);

	ComPtr<ID3D12CommandQueue> queue;
	ComPtr<ID3D12Fence> fence;
	D3D12_COMMAND_QUEUE_DESC direct{};
	direct.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	FGUI_CHECK(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue)) == S_OK);
	FGUI_CHECK(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)) == S_OK);
	const auto check_host = [&](UINT64 value) {
		FGUI_CHECK(device->GetDeviceRemovedReason() == S_OK);
		FGUI_CHECK(queue->Signal(fence.Get(), value) == S_OK);
		while (fence->GetCompletedValue() < value)
			Sleep(1);
		FGUI_CHECK(fence->GetCompletedValue() == value && device->GetDeviceRemovedReason() == S_OK);
		FGUI_CHECK(device.As(&messages) == E_NOINTERFACE);
	};
	check_host(1);

	auto host = hidden_window();
	c_context context;
	FGUI_CHECK(initialize(context, host.get(), 2));
	auto& renderer = *context.get_renderer();
	const auto backend = dynamic_cast<c_dx12_backend*>(s_backend_access::get(&renderer));
	FGUI_CHECK(backend && backend->own_swapchain && backend->device);
	const auto luid = backend->device->GetAdapterLuid();
	FGUI_CHECK(luid.LowPart == desc.AdapterLuid.LowPart && luid.HighPart == desc.AdapterLuid.HighPart);
	check_host(2);
	renderer.set_frame_stats(true);
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
	renderer.end_frame();
	check_frame(renderer, 1, 1);
	renderer.wait_for_gpu();
	FGUI_CHECK(!is_device_lost(context));
	context.shutdown();
	check_idle(context);
	FGUI_CHECK(IsWindow(host.get()));
	check_host(3);
}

FGUI_TEST(context_mixed_dx12) {
	if (!owned_worker("context_mixed_dx12"))
		return;
	request_dx12_debug();
	auto host = hidden_window();
	constexpr LONG_PTR data = 42;
	SetLastError(ERROR_SUCCESS);
	FGUI_CHECK(SetWindowLongPtrW(host.get(), GWLP_USERDATA, data) || GetLastError() == ERROR_SUCCESS);
	c_context hosted, first(s_context_config{ 2 });
	FGUI_CHECK(initialize(hosted, host.get(), 2) && initialize_unpaced_dx11(first, 2));
	FGUI_CHECK(hosted.get_window()->handle == host.get() && GetWindowLongPtrW(host.get(), GWLP_USERDATA) == data);
	const auto pair = interleave(first, *hosted.get_renderer(), hosted.get_input(), *hosted.get_window(), true);
	const auto size = first.get_window()->get_size();
	FGUI_CHECK(SetWindowPos(host.get(), nullptr, 0, 0, 129, 96, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER));
	verify_frame(*hosted.get_renderer(), pair.m_second, 4, pair.m_first);
	FGUI_CHECK(hosted.get_window()->width == 129 && hosted.get_window()->height == 96);
	FGUI_CHECK(first.get_window()->get_size().x == size.x && first.get_window()->get_size().y == size.y);
	first.shutdown();
	pump();
	verify_frame(*hosted.get_renderer(), pair.m_second, 5);
	FGUI_CHECK(!is_device_lost(hosted));
	hosted.shutdown();
	FGUI_CHECK(IsWindow(host.get()) && GetWindowLongPtrW(host.get(), GWLP_USERDATA) == data);
	FGUI_CHECK(!render && !window && input.get_frame() == 0);
}

FGUI_TEST(context_windows_dx12) {
	if (!owned_worker("context_windows_dx12"))
		return;
	request_dx12_debug();
	c_context first(s_context_config{ 2 }), second;
	FGUI_CHECK(initialize_unpaced_dx11(first, 2) && initialize_unpaced(second, 2));
	const auto pair = interleave(first, *second.get_renderer(), second.get_input(), *second.get_window());
	auto& legacy = *first.get_window();
	auto& target = *second.get_window();
	wchar_t name[64]{};
	FGUI_CHECK(GetClassNameW(legacy.handle, name, 64) && !std::wcscmp(name, L"FlashGUIWindowClass"));
	FGUI_CHECK(GetClassNameW(target.handle, name, 64) && std::wcscmp(name, L"FlashGUIWindowClass"));

	// a closed DX12 window stays until its queued work is settled, a DX11 one goes at once
	auto hwnd = target.handle;
	FGUI_CHECK(PostMessageW(hwnd, WM_CLOSE, 0, 0));
	pump();
	FGUI_CHECK(IsWindow(hwnd) && !IsWindowVisible(hwnd) && !target.handle && !is_window_alive(second));
	verify_frame(*first.get_renderer(), pair.m_first, 4, pair.m_second);
	second.shutdown();
	pump();
	FGUI_CHECK(!IsWindow(hwnd) && is_window_alive(first));
	check_custody(0);

	FGUI_CHECK(initialize_unpaced(second, 2));
	close_window(legacy);
	first.shutdown();
	second.get_renderer()->set_frame_stats(true);
	verify_frame(*second.get_renderer(), load(*second.get_renderer(), blue), 1);
	second.shutdown();
	pump();
	check_custody(0);
}

// foreign code can replace a window's user data. it is neither followed nor able to redirect messages
FGUI_TEST(context_user_data_dx12) {
	if (!owned_worker("context_user_data_dx12"))
		return;
	request_dx12_debug();
	c_context first, second;
	FGUI_CHECK(initialize_unpaced(first, 2) && initialize_unpaced(second, 2));
	auto& target = *first.get_window();
	const auto hwnd = target.handle;
	c_window other(false, GetCurrentProcessId(), GetModuleHandleW(nullptr), second.get_window()->handle);
	const auto size = other.get_size();
	const auto original = GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	int width = 120;
	for (const auto data : { reinterpret_cast<LONG_PTR>(&other), GetWindowLongPtrW(second.get_window()->handle, GWLP_USERDATA), LONG_PTR{ 0 }, LONG_PTR{ 8 } }) {
		FGUI_CHECK(SetWindowLongPtrW(hwnd, GWLP_USERDATA, data) == original);
		SendMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(++width, 456));
		FGUI_CHECK(other.get_size().x == size.x && other.get_size().y == size.y && !second.get_window()->needs_resize());
		FGUI_CHECK(target.get_size().x == width && target.get_size().y == 456);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, original);
	}

	SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&other));
	FGUI_CHECK(DestroyWindow(hwnd) && !target.handle && other.handle == second.get_window()->handle);
	first.shutdown();
	check_custody(1);
	second.shutdown();
	pump();
	check_custody(0);
}

namespace {
	LRESULT CALLBACK forward_messages(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
		return hk::window_procedure(hwnd, msg, wparam, lparam);
	}

	// opened before the context below it shuts down, also when a check throws
	struct s_queue_gate {
		ComPtr<ID3D12Fence> m_fence;

		explicit s_queue_gate(c_dx12_backend& backend) {
			FGUI_CHECK(backend.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)) == S_OK);
			FGUI_CHECK(backend.cmd_queue->Wait(m_fence.Get(), 1) == S_OK);
		}
		~s_queue_gate() { m_fence->Signal(1); }
		s_queue_gate(const s_queue_gate&) = delete;
		s_queue_gate& operator=(const s_queue_gate&) = delete;
	};
}

// a host may subclass the standalone window and forward to the public procedure, whatever class the window has
FGUI_TEST(context_forwarded_dx12) {
	if (!owned_worker("context_forwarded_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	for (int i = 0; i <= 10; ++i) {
		const bool legacy = !i;
		c_context context;
		FGUI_CHECK(legacy ? initialize_unpaced_dx11(context, 2) : initialize_unpaced(context, 2));
		auto& target = *context.get_window();
		auto& renderer = *context.get_renderer();
		const auto hwnd = target.handle;
		FGUI_CHECK(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(forward_messages)));

		const auto size = target.get_size();
		FGUI_CHECK(SetWindowPos(hwnd, nullptr, 0, 0, 407, 283, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER));
		RECT client{};
		FGUI_CHECK(GetClientRect(hwnd, &client) && target.needs_resize() && target.get_size().x != size.x);
		FGUI_CHECK(target.get_size().x == client.right && target.get_size().y == client.bottom);
		renderer.begin_frame(); // takes the new size, a standalone window skips that frame
		renderer.end_frame();
		FGUI_CHECK(!target.needs_resize());

		SendMessageW(hwnd, WM_CHAR, 'A', 1);
		{
			std::optional<s_queue_gate> gate;
			if (!legacy)
				gate.emplace(get_dx12(&renderer));
			renderer.begin_frame();
			FGUI_CHECK(context.get_input().state().text_input == L"A");
			renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
			renderer.end_frame();
			SendMessageW(hwnd, WM_CLOSE, 0, 0);
			FGUI_CHECK(!target.handle && !is_window_alive(context));
			FGUI_CHECK(!IsWindow(hwnd) == legacy && !IsWindowVisible(hwnd)); // the queued frame still presents there
		}
		context.shutdown();
		FGUI_CHECK(!IsWindow(hwnd));
		pump();
		check_custody(0);
	}
}

namespace {
	enum class reentry { none, capture, hide, destroy, create };

	struct s_reentry {
		reentry m_when = reentry::none;
		HWND m_hwnd = nullptr;
		c_context* m_context = nullptr;
		bool m_done = false;
		c_window* m_created = nullptr;
	};
	s_reentry reentered;

	void reenter(reentry when) {
		if (reentered.m_when != when)
			return;
		reentered.m_when = reentry::none;
		reentered.m_done = when != reentry::create || initialize_unpaced(*reentered.m_context, 2);
		if (when != reentry::create)
			reentered.m_context->shutdown();
		reentered.m_created = reentered.m_context->get_window();
	}

	LRESULT CALLBACK watch_messages(int code, WPARAM wparam, LPARAM lparam) {
		const auto& call = *reinterpret_cast<const CWPSTRUCT*>(lparam);
		if (code == HC_ACTION && call.hwnd == reentered.m_hwnd) {
			if (call.message == WM_CAPTURECHANGED)
				reenter(reentry::capture);
			else if (call.message == WM_SHOWWINDOW)
				reenter(reentry::hide);
		}
		return CallNextHookEx(nullptr, code, wparam, lparam);
	}

	LRESULT CALLBACK watch_windows(int code, WPARAM wparam, LPARAM lparam) {
		if (code == HCBT_CREATEWND)
			reenter(reentry::create);
		else if (code == HCBT_DESTROYWND && reinterpret_cast<HWND>(wparam) == reentered.m_hwnd && reentered.m_when == reentry::destroy) {
			reenter(reentry::destroy);
			return 1; // the outer call fails after the context is gone
		}
		return CallNextHookEx(nullptr, code, wparam, lparam);
	}
}

// WM_CLOSE runs host code. release builds only show that nothing crashes, the debug heap sees a write to the freed window
FGUI_TEST(context_close_reentered_dx12) {
	if (!owned_worker("context_close_reentered_dx12"))
		return;
	request_dx12_debug();
	using hook = std::unique_ptr<HHOOK__, decltype(&UnhookWindowsHookEx)>;
	const hook messages(SetWindowsHookExW(WH_CALLWNDPROC, watch_messages, nullptr, GetCurrentThreadId()), UnhookWindowsHookEx);
	const hook windows(SetWindowsHookExW(WH_CBT, watch_windows, nullptr, GetCurrentThreadId()), UnhookWindowsHookEx);
	FGUI_CHECK(messages && windows);
	_CrtSetDbgFlag(_CrtSetDbgFlag(_CRTDBG_REPORT_FLAG) | _CRTDBG_DELAY_FREE_MEM_DF);
	_CrtSetReportMode(_CRT_WARN, 0);

	for (const auto when : { reentry::capture, reentry::hide, reentry::destroy }) {
		c_context context;
		// a DX11 window is destroyed at once, a DX12 one only hidden
		FGUI_CHECK(when == reentry::destroy ? initialize_unpaced_dx11(context, 2) : initialize_unpaced(context, 2));
		const auto hwnd = context.get_window()->handle;
		auto host = hidden_window();
		SetActiveWindow(host.get()); // deactivation would release the capture before our own call does
		SetCapture(hwnd);
		FGUI_CHECK(GetCapture() == hwnd);
		reentered = { when, hwnd, &context };
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		FGUI_CHECK(reentered.m_done && _CrtCheckMemory());
		check_idle(context);
		FGUI_CHECK(!IsWindow(hwnd) && !GetCapture());
		check_custody(0);
		pump();
	}

	// a hook initializes the same context while its window is created, the pointers it got have to stay valid
	c_context context;
	reentered = { reentry::create, nullptr, &context };
	FGUI_CHECK(initialize_unpaced(context, 2) && reentered.m_done && _CrtCheckMemory());
	check_custody(1);
	FGUI_CHECK(is_window_alive(context) && context.get_window() == reentered.m_created);
	context.shutdown();
	pump();
	check_custody(0);
}

FGUI_TEST(context_off_thread_dx12) {
	if (!owned_worker("context_off_thread_dx12"))
		return;
	request_dx12_debug();
	c_context context;
	FGUI_CHECK(initialize_unpaced_dx11(2) && initialize_unpaced(context, 2));
	auto& renderer = *context.get_renderer();
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
	renderer.end_frame();
	const auto hwnd = context.get_window()->handle;
	std::thread([&] { context.shutdown(); }).join();
	check_idle(context);
	check_custody(1, 1); // the window alone, its thread has to destroy it
	FGUI_CHECK(IsWindow(hwnd));

	// closing the legacy window walks the bindings, a stale one would crash it or swallow the quit
	const auto legacy = window->handle;
	FGUI_CHECK(PostMessageW(legacy, WM_CLOSE, 0, 0));
	int quits = 0;
	MSG msg{};
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
		quits += msg.message == WM_QUIT;
		DispatchMessageW(&msg);
	}
	FGUI_CHECK(quits == 1 && !IsWindow(legacy) && !is_window_alive());
	render.reset();
	window.reset();

	SendMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(123, 45));
	SendMessageW(hwnd, WM_CLOSE, 0, 0);
	FGUI_CHECK(IsWindow(hwnd) && !IsWindowVisible(hwnd));
	FGUI_CHECK(initialize_unpaced(context, 2) && !IsWindow(hwnd));
	check_custody(1);
	context.shutdown();
	pump();
	check_custody(0);
}

// a render thread may tear its renderer down, the window follows on its own thread
FGUI_TEST(context_worker_reset_dx12) {
	if (!owned_worker("context_worker_reset_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	for (int i = 0; i < 20; ++i) {
		FGUI_CHECK(initialize_unpaced(2));
		const auto hwnd = window->handle;
		std::thread([] {
			render->begin_frame();
			render->draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
			render->end_frame();
			render.reset();
		}).join();
		check_custody(1, 1); // still takes its place until the window goes
		FGUI_CHECK(IsWindow(hwnd));
		window.reset();
		FGUI_CHECK(!IsWindow(hwnd));
		check_custody(0);
		pump();
	}

	// simulated bookkeeping again: without proof the thread makes no difference, everything is kept
	FGUI_CHECK(initialize_unpaced(2));
	const auto hwnd = window->handle;
	auto& backend = get_dx12(render.get());
	auto& entry = *custody_entry(1);
	const auto device = backend.device.Get();
	const auto bytes = backend.m_bytes;
	backend.upload_event.m_delivery = s_fence_event::delivery::unknown;
	std::thread([] { render.reset(); }).join();
	window.reset();
	auto stats = get_retention_stats();
	FGUI_CHECK(stats.m_entries == 1 && stats.m_retained_entries == 1 && stats.m_retained_bytes == bytes);
	FGUI_CHECK(entry.m_inventory->device.Get() == device && IsWindow(hwnd) && !IsWindowVisible(hwnd));
	entry.m_inventory->upload_event.m_delivery = s_fence_event::delivery::idle;
	FGUI_CHECK(initialize_unpaced(2) && !IsWindow(hwnd));
	render.reset();
	window.reset();
	pump();
	check_custody(0);
}

FGUI_TEST(context_split_reset_dx12) {
	if (!owned_worker("context_split_reset_dx12"))
		return;
	request_dx12_debug();
	for (const bool window_first : { false, true }) {
		FGUI_CHECK(initialize_unpaced(2));
		const auto hwnd = window->handle;
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
		render->end_frame();
		if (window_first)
			window.reset();
		else
			render.reset();
		check_custody(1, !window_first); // without its renderer nothing uses the context any more
		FGUI_CHECK(IsWindow(hwnd) && !IsWindowVisible(hwnd) == window_first);
		for (int i = 0; i < 2; ++i) {
			render.reset();
			window.reset();
		}
		check_custody(0);
		FGUI_CHECK(!IsWindow(hwnd));
		pump();
	}
}

FGUI_TEST(context_custody_limit_dx12) {
	if (!owned_worker("context_custody_limit_dx12"))
		return;
	std::optional<c_context> contexts[custody_capacity];
	for (auto& context : contexts)
		FGUI_CHECK(initialize_unpaced(context.emplace(), 2));
	c_context last;
	check_refused(last, "are in use or retained");
	check_custody(custody_capacity);
	contexts[3]->shutdown();
	FGUI_CHECK(initialize_unpaced(last, 2));
	for (auto& context : contexts)
		context->shutdown();
	check_custody(1);
	last.shutdown();
	pump();
	check_custody(0);
}

// a setup that fails must not remove a class it did not register
FGUI_TEST(context_foreign_class_dx12) {
	if (!owned_worker("context_foreign_class_dx12"))
		return;
	request_dx12_debug();
	c_context context;
	FGUI_CHECK(initialize_unpaced(context, 2));
	wchar_t name[64]{};
	FGUI_CHECK(GetClassNameW(context.get_window()->handle, name, 64));
	context.shutdown();

	WNDCLASSEXW foreign{ sizeof(foreign) }, found{ sizeof(found) };
	foreign.lpfnWndProc = DefWindowProcW;
	foreign.hInstance = GetModuleHandleW(nullptr);
	foreign.lpszClassName = name;
	FGUI_CHECK(!GetClassInfoExW(foreign.hInstance, name, &found) && RegisterClassExW(&foreign));
	check_refused(context, "Failed to register window class");
	check_custody(0);
	FGUI_CHECK(GetClassInfoExW(foreign.hInstance, name, &found) && found.lpfnWndProc == foreign.lpfnWndProc);

	FGUI_CHECK(UnregisterClassW(name, foreign.hInstance) && initialize_unpaced(context, 2));
	context.shutdown();
	pump();
	check_custody(0);
	FGUI_CHECK(!GetClassInfoExW(foreign.hInstance, name, &found));
}

// simulated bookkeeping, no wait really failed. the queue drains, but one handle may still be signalled
FGUI_TEST(context_unknown_event_dx12) {
	if (!owned_worker("context_unknown_event_dx12"))
		return;
	request_dx12_debug();
	for (const bool upload : { false, true }) {
		c_context context;
		FGUI_CHECK(initialize_unpaced(context, 2));
		const auto assets = load(*context.get_renderer(), red);
		context.get_renderer()->begin_frame();
		draw(*context.get_renderer(), assets);
		context.get_renderer()->end_frame();
		const auto hwnd = context.get_window()->handle;
		auto& backend = get_dx12(context.get_renderer());
		auto& entry = *custody_entry(1); // the first free one
		auto& event = upload ? backend.upload_event : backend.frame_resources[0].fence_event;
		event.m_delivery = s_fence_event::delivery::unknown;
		const auto handle = event.m_handle;
		const auto device = backend.device.Get();
		const auto texture = backend.textures[2].Get();
		const auto fence = backend.frame_resources[0].fence.Get();
		const auto bytes = backend.m_bytes;

		context.shutdown();
		FGUI_CHECK(initialize_unpaced(context, 2));
		const auto stats = get_retention_stats();
		FGUI_CHECK(stats.m_entries == 2 && stats.m_retained_entries == 1 && stats.m_retained_bytes == bytes);
		FGUI_CHECK(IsWindow(hwnd) && !IsWindowVisible(hwnd));
		const auto& kept = *entry.m_inventory;
		FGUI_CHECK(kept.device.Get() == device && kept.own_swapchain && kept.back_buffers.size() == 2);
		FGUI_CHECK(kept.textures[2].Get() == texture && kept.frame_resources[0].fence.Get() == fence);
		auto& held = upload ? entry.m_inventory->upload_event : entry.m_inventory->frame_resources[0].fence_event;
		FGUI_CHECK(held.m_handle == handle && held.m_delivery == s_fence_event::delivery::unknown);
		context.shutdown();

		held.m_delivery = s_fence_event::delivery::idle;
		FGUI_CHECK(initialize_unpaced(context, 2) && !IsWindow(hwnd));
		check_custody(1);
		context.shutdown();
		pump();
		check_custody(0);
	}
}

namespace {
	enum class stop { slot, frame_counter, upload_counter };
}

// what a stopped context still answers, and what it keeps. the bookkeeping is changed, no native call really failed, so the
// entry can be collected at the end
FGUI_TEST(context_stopped_dx12) {
	if (!owned_worker("context_stopped_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	c_context sibling;
	FGUI_CHECK(initialize_unpaced(sibling, 2));
	auto& other = *sibling.get_renderer();
	const auto shown = load(other, blue);
	other.set_frame_stats(true);
	uint64_t id = 0;

	for (const auto reason : { stop::slot, stop::frame_counter, stop::upload_counter }) {
		c_context context;
		FGUI_CHECK(initialize_unpaced(context, 2));
		auto& renderer = *context.get_renderer();
		auto& backend = get_dx12(&renderer);
		auto& entry = *custody_entry(2);
		const auto hwnd = context.get_window()->handle;
		const auto assets = load(renderer, red);
		for (int i = 0; i < 2; ++i) {
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
		}
		renderer.wait_for_gpu();
		FGUI_CHECK(!backend.stopped() && backend.accepts_uploads() && backend.failure() == context_failure::none);

		const auto issue = backend.m_last_issue;
		const auto reserved = backend.m_upload_reserved;
		if (reason == stop::slot) {
			// as after a Signal that failed
			for (auto& fr : backend.frame_resources)
				++fr.m_fence_reserved;
			renderer.begin_frame();
			FGUI_CHECK(!backend.recording);
			renderer.end_frame();
		}
		else if (reason == stop::frame_counter) {
			renderer.begin_frame();
			draw(renderer, assets);
			FGUI_CHECK(backend.recording);
			backend.m_last_issue = UINT64_MAX - 1;
			renderer.end_frame();
			FGUI_CHECK(backend.m_last_issue == UINT64_MAX - 1 && backend.frame_result().m_recording == frame_recording::discarded);
			backend.m_last_issue = issue;
		}
		else {
			backend.m_upload_reserved = UINT64_MAX - 1;
			FGUI_CHECK(!renderer.load_image(blue, 1, 1) && backend.m_upload_reserved == UINT64_MAX - 1);
			backend.m_upload_reserved = reserved;
		}
		const auto expected = reason == stop::slot ? context_failure::signal_failed : context_failure::counter_exhausted;
		FGUI_CHECK(backend.failure() == expected && backend.first_failure().m_failure == expected);
		FGUI_CHECK(backend.stopped() && !backend.accepts_uploads() && !is_device_lost(context) && is_window_alive(context));

		// cached fonts still measure, others are not even rasterized
		check_live(renderer, assets);
		FGUI_CHECK(renderer.measure_text("H", L"Verdana", 17).x == 0 && !renderer.get_font(L"Verdana", 17));
		FGUI_CHECK(!renderer.load_image(blue, 1, 1));
		renderer.begin_frame();
		draw(renderer, assets);
		renderer.unload_image(assets.m_image);
		renderer.end_frame();
		renderer.unload_font(assets.m_font);
		reject(renderer, assets);
		FGUI_CHECK(backend.textures[2] && backend.textures[3] && backend.m_pending_destroy.count() == 2);
		FGUI_CHECK(!backend.texture_free_count());

		renderer.wait_for_gpu();
		renderer.post_present();
		renderer.create_resources();
		release_swapchain_buffers(context);
		FGUI_CHECK(!recreate_swapchain_buffers(context) && backend.back_buffers.size() == 2 && backend.back_buffers[1]);
		FGUI_CHECK(!initialize(context, 2) && context.get_renderer() == &renderer);
		verify_frame(other, shown, ++id);

		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		FGUI_CHECK(!is_window_alive(context) && IsWindow(hwnd) && !IsWindowVisible(hwnd));
		renderer.begin_frame();
		renderer.end_frame();
		FGUI_CHECK(backend.failure() == expected && backend.m_last_issue == issue && backend.m_upload_reserved == reserved);

		const auto texture = backend.textures[2].Get();
		const auto bytes = backend.m_bytes;
		context.shutdown();
		auto stats = get_retention_stats();
		FGUI_CHECK(stats.m_entries == 2 && stats.m_retained_entries == 1 && stats.m_retained_bytes == bytes && IsWindow(hwnd));
		FGUI_CHECK(entry.m_inventory->textures[2].Get() == texture && entry.m_inventory->m_last_issue == issue);

		FGUI_CHECK(initialize_unpaced(context, 2) && !IsWindow(hwnd));
		check_custody(2);
		verify_frame(other, shown, ++id);
		context.shutdown();
	}
	sibling.shutdown();
	pump();
	check_custody(0);
}

FGUI_TEST(context_dpi_dx11) {
	c_gpu_watchdog watchdog("context_dpi_dx11");
	c_gpu_fixture gpu(gpu_api::dx11);
	gpu.attach();
	auto host = hidden_window();
	c_context context;
	FGUI_CHECK(initialize_dx11(context, host.get(), 2));
	auto& renderer = *context.get_renderer();
	renderer.set_frame_stats(true);
	FGUI_CHECK(renderer.set_dpi_scale(1.25f) && render->set_dpi_scale(2));
	context.get_input().set_mouse_position({ 25, 15 });
	input.set_mouse_position({ 12, 18 });
	gpu.clear();
	render->begin_frame();
	renderer.begin_frame();
	FGUI_CHECK(renderer.dpi_scale() == 1.25f && render->dpi_scale() == 2);
	renderer.use_window_dpi();
	const auto local = renderer.logical_mouse_position();
	const auto other = render->logical_mouse_position();
	FGUI_CHECK(local.m_x == 20 && local.m_y == 12 && other.m_x == 6 && other.m_y == 9);
	const s_text_desc label{ L"Verdana", 16, { 4, 4 } };
	renderer.draw_text_desc("H", label);
	render->draw_text_desc("H", label);
	renderer.end_frame();
	check_frame(renderer, 1, 1);
	render->end_frame();
	gpu.present();
	FGUI_CHECK(renderer.get_font(L"Verdana", 20) && render->get_font(L"Verdana", 32));
	check_counts(renderer, texture_capacity, 0, 1, 0);
	check_counts(*render, texture_capacity, 0, 1, 0);

	renderer.begin_frame();
	const auto dpi = GetDpiForWindow(host.get());
	FGUI_CHECK(renderer.dpi_scale() == (dpi ? dpi / 96.f : 1.f));
	gpu.clear();
	render->begin_frame();
	FGUI_CHECK(render->dpi_scale() == 2);
	render->draw_quad_desc({ s_rectf::from_edges(0, 0, 4, 4) });
	render->end_frame();
	const auto output = gpu.readback();
	const rgba white{ 255, 255, 255, 255 }, background{ 0, 81, 0, 156 };
	FGUI_CHECK(output.at(7 * 96 + 7) == white && output.at(7 * 96 + 8) == background);
	gpu.present();
	renderer.abandon_frame();
	context.shutdown();
	FGUI_CHECK(initialize_dx11(context, host.get(), 2));
	auto& fresh = *context.get_renderer();
	fresh.begin_frame();
	FGUI_CHECK(fresh.dpi_scale() == 1 && render->dpi_scale() == 2);
	fresh.abandon_frame();
	context.shutdown();
	gpu.finish();
}

FGUI_TEST(context_resources_dx11) {
	c_gpu_watchdog watchdog("context_resources_dx11");
	// only the external fixture owns the default binding; intentional failures stay off the owned worker
	c_gpu_fixture gpu(gpu_api::dx11);
	gpu.attach();
	const auto original = render.get();
	const auto hwnd = window->handle;
	const auto other = load(*render, blue);
	render->set_frame_stats(true);
	auto host = hidden_window();
	for (const auto limit : { 0u, texture_capacity + 1, UINT32_MAX }) {
		c_context invalid(s_context_config{ limit });
		FGUI_CHECK(!initialize_dx11(invalid, host.get(), 2));
		check_idle(invalid);
		FGUI_CHECK(IsWindow(host.get()) && render.get() == original && window->handle == hwnd);
	}
	c_context context(s_context_config{ 2 });
	FGUI_CHECK(!initialize_dx11(context, static_cast<HWND>(nullptr)));
	FGUI_CHECK(!initialize_dx11(context, 2, nullptr) && !initialize(context, 2, nullptr, nullptr));
	check_idle(context);
	// one buffer fails in the DX11 factory after the window binding has been staged
	FGUI_CHECK(!initialize_dx11(context, host.get(), 1));
	check_idle(context);
	FGUI_CHECK(IsWindow(host.get()) && render.get() == original && window->handle == hwnd);
	MSG msg{};
	FGUI_CHECK(!PeekMessageW(&msg, nullptr, WM_QUIT, WM_QUIT, PM_NOREMOVE));
	FGUI_CHECK(initialize_dx11(context, host.get(), 2));
	auto& renderer = *context.get_renderer();
	renderer.set_frame_stats(true);
	check_counts(renderer, 2, 0, 0, 0);
	FGUI_CHECK(!renderer.load_image(nullptr, 1, 1) && !renderer.load_image(red, 0, 1));
	check_counts(renderer, 2, 0, 0, 0);
	const auto old = load(renderer, red);
	draw(renderer, old); // calls outside a frame must not leak into its successor
	FGUI_CHECK(!renderer.load_image(blue, 1, 1) && !renderer.get_font(L"Verdana", 17));
	check_live(renderer, old);
	check_counts(renderer, 2, 1, 1, 0);

	gpu.clear();
	render->begin_frame();
	reject(*render, old);
	draw(*render, other);
	renderer.begin_frame();
	draw(renderer, old);
	renderer.unload_image(old.m_image);
	check_counts(renderer, 2, 0, 1, 1);
	renderer.unload_font(old.m_font);
	FGUI_CHECK(old.m_font && old.m_image);
	reject(renderer, old);
	check_counts(renderer, 2, 0, 0, 2);
	check_counts(*render, texture_capacity, 1, 1, 0);
	renderer.end_frame();
	check_frame(renderer, 1, 2);
	check_counts(renderer, 2, 0, 0, 0);
	render->end_frame();
	check_frame(*render, 1, 2);
	const rgba expected{ 0, 0, 255, 255 };
	FGUI_CHECK(gpu.readback().front() == expected);
	gpu.present();

	const auto fresh = load(renderer, blue);
	FGUI_CHECK(fresh.m_image != old.m_image && fresh.m_font != old.m_font);
	release_swapchain_buffers();
	verify_frame(renderer, fresh, 2, old);
	check_counts(renderer, 2, 1, 1, 0);
	gpu.resize(129, 96, 3, DXGI_FORMAT_B8G8R8A8_UNORM);
	FGUI_CHECK(recreate_swapchain_buffers() && window->width == 129 && window->height == 96);
	FGUI_CHECK(context.get_window()->width == 160 && context.get_window()->height == 120);
	gpu.clear();
	verify_frame(*render, other, 2, fresh);
	FGUI_CHECK(gpu.readback().front() == expected);
	gpu.present();

	renderer.begin_frame();
	draw(renderer, fresh);
	renderer.unload_image(fresh.m_image);
	check_counts(renderer, 2, 0, 1, 1);
	renderer.abandon_frame();
	check_frame(renderer, 3, 2, true);
	check_counts(renderer, 2, 0, 1, 0);
	const auto retry = renderer.get_font(L"Verdana", 17);
	FGUI_CHECK(retry && renderer.is_valid(retry) && renderer.is_valid(fresh.m_font));
	FGUI_CHECK(!renderer.load_image(red, 1, 1));
	check_counts(renderer, 2, 0, 2, 0);
	context.shutdown();
	check_idle(context);
	FGUI_CHECK(IsWindow(host.get()) && render.get() == original && window->handle == hwnd);
	check_live(*render, other);
	gpu.finish();
}

FGUI_TEST(context_external_dx11) {
	c_gpu_watchdog watchdog("context_external_dx11");
	c_gpu_fixture gpu(gpu_api::dx11);
	gpu.attach();
	const auto other = load(*render, blue);
	render->set_frame_stats(true);

	// a second c_gpu_fixture would also attach and detach the default binding
	auto host = hidden_window();
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc.Width = 160;
	desc.BufferDesc.Height = 120;
	desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 2;
	desc.OutputWindow = host.get();
	desc.Windowed = TRUE;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> immediate;
	ComPtr<IDXGISwapChain> chain;
	FGUI_CHECK(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		nullptr, 0, D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, &immediate) == S_OK);
	c_context context(s_context_config{ 1 });
	FGUI_CHECK(initialize_dx11(context, 4, chain.Get()) && context.get_window()->handle == host.get());
	auto& renderer = *context.get_renderer();
	renderer.set_frame_stats(true);
	const auto image = renderer.load_image(red, 1, 1);
	FGUI_CHECK(image && image != other.m_image && !renderer.load_image(blue, 1, 1));
	check_counts(renderer, 1, 1, 0, 0);
	const auto frame = [&](uint64_t id) {
		renderer.begin_frame();
		reject(renderer, other);
		renderer.draw_image(image, { 0, 0 }, context.get_window()->get_size());
		renderer.end_frame();
		check_frame(renderer, id, 1);
		FGUI_CHECK(presented(chain->Present(0, 0)));
		renderer.post_present();
	};
	frame(1);
	release_swapchain_buffers(context);
	renderer.begin_frame();
	renderer.draw_image(image, { 0, 0 }, { 8, 8 });
	renderer.end_frame();
	s_frame_stats stats{};
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 2 && stats.m_skipped && !stats.m_submitted);
	gpu.clear();
	verify_frame(*render, other, 1, { image, {} });
	gpu.present();
	FGUI_CHECK(chain->ResizeBuffers(3, 133, 101, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
	FGUI_CHECK(recreate_swapchain_buffers(context));
	FGUI_CHECK(context.get_window()->width == 133 && context.get_window()->height == 101);
	FGUI_CHECK(window->width == 96 && window->height == 64 && renderer.is_valid(image));
	frame(3);
	renderer.wait_for_gpu();
	context.shutdown();
	FGUI_CHECK(IsWindow(host.get()) && device->GetDeviceRemovedReason() == S_OK);
	gpu.finish();
}

namespace {
	// the fixture owns the default binding and checks the shared WARP device after this host exits
	void external_dx12(c_gpu_fixture& sibling, s_assets other) {
		auto host = hidden_window();
		ComPtr<IDXGIFactory4> factory;
		ComPtr<IDXGIAdapter1> warp;
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12CommandQueue> queue;
		ComPtr<ID3D12Fence> fence;
		FGUI_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)) == S_OK);
		FGUI_CHECK(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)) == S_OK);
		FGUI_CHECK(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)) == S_OK);
		D3D12_COMMAND_QUEUE_DESC direct{};
		direct.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		FGUI_CHECK(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue)) == S_OK);
		FGUI_CHECK(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)) == S_OK);
		UINT64 value = 0;
		const auto drain = [&] {
			// don't unwind host resources on an unproven queue; the watchdog bounds the poll
			if (FAILED(queue->Signal(fence.Get(), ++value))) {
				std::fprintf(stderr, "FAIL context_external_dx12 host signal\n");
				std::fflush(stderr);
				std::_Exit(1);
			}
			while (fence->GetCompletedValue() < value)
				Sleep(1);
			FGUI_CHECK(fence->GetCompletedValue() != UINT64_MAX && device->GetDeviceRemovedReason() == S_OK);
		};

		DXGI_SWAP_CHAIN_DESC1 desc{};
		desc.Width = 160;
		desc.Height = 120;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 2;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		ComPtr<IDXGISwapChain1> created;
		ComPtr<IDXGISwapChain3> chain;
		FGUI_CHECK(factory->CreateSwapChainForHwnd(queue.Get(), host.get(), &desc, nullptr, nullptr, &created) == S_OK);
		FGUI_CHECK(created.As(&chain) == S_OK);
		D3D12_DESCRIPTOR_HEAP_DESC views{};
		views.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		views.NumDescriptors = 1;
		ComPtr<ID3D12DescriptorHeap> heap;
		FGUI_CHECK(device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&heap)) == S_OK);

		c_context context(s_context_config{ 1 });
		FGUI_CHECK(!initialize(context, 4, chain.Get(), nullptr));
		check_idle(context);
		FGUI_CHECK(initialize(context, 4, chain.Get(), queue.Get()));
		// an active context answers before the queue is looked at
		FGUI_CHECK(initialize(context, 4, chain.Get(), nullptr));
		FGUI_CHECK(is_window_alive(context) && context.get_window()->handle == host.get() && window->handle != host.get());
		auto& renderer = *context.get_renderer();
		renderer.set_frame_stats(true);
		const auto image = renderer.load_image(red, 1, 1);
		FGUI_CHECK(image && image != other.m_image && s_backend_access::resources(renderer).resolve(image) == 2);
		check_counts(renderer, 1, 1, 0, 0);

		const auto frame = [&](uint64_t id, UINT width, UINT height, UINT count) {
			UINT before = 0, after = 0;
			FGUI_CHECK(chain->GetLastPresentCount(&before) == S_OK);
			const auto index = chain->GetCurrentBackBufferIndex();
			ComPtr<ID3D12Resource> target, staging;
			FGUI_CHECK(chain->GetBuffer(index, IID_PPV_ARGS(&target)) == S_OK);
			const auto texture = target->GetDesc();
			FGUI_CHECK(texture.Width == width && texture.Height == height && texture.Format == desc.Format);
			D3D12_RESOURCE_DESC copy{};
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
			device->GetCopyableFootprints(&texture, 0, 1, 0, &layout, nullptr, nullptr, &copy.Width);
			copy.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			copy.Height = copy.DepthOrArraySize = copy.MipLevels = 1;
			copy.SampleDesc.Count = 1;
			copy.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			D3D12_HEAP_PROPERTIES props{};
			props.Type = D3D12_HEAP_TYPE_READBACK;
			FGUI_CHECK(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &copy,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging)) == S_OK);

			const auto host_pass = [&](bool readback) {
				ComPtr<ID3D12CommandAllocator> allocator;
				ComPtr<ID3D12GraphicsCommandList> list;
				FGUI_CHECK(device->CreateCommandAllocator(direct.Type, IID_PPV_ARGS(&allocator)) == S_OK);
				FGUI_CHECK(device->CreateCommandList(0, direct.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)) == S_OK);
				D3D12_RESOURCE_BARRIER barrier{};
				barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				barrier.Transition.pResource = target.Get();
				barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
				barrier.Transition.StateAfter = readback ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_RENDER_TARGET;
				list->ResourceBarrier(1, &barrier);
				if (readback) {
					D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
					src.pResource = target.Get();
					src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
					dst.pResource = staging.Get();
					dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
					dst.PlacedFootprint = layout;
					list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
				} else {
					const auto view = heap->GetCPUDescriptorHandleForHeapStart();
					device->CreateRenderTargetView(target.Get(), nullptr, view);
					constexpr float green[] = { 0, 1, 0, 1 };
					list->ClearRenderTargetView(view, green, 0, nullptr);
				}
				std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
				list->ResourceBarrier(1, &barrier);
				FGUI_CHECK(list->Close() == S_OK);
				ID3D12CommandList* work[] = { list.Get() };
				queue->ExecuteCommandLists(1, work);
				drain();
			};

			host_pass(false);
			renderer.begin_frame();
			reject(renderer, other);
			renderer.draw_image(image, { 0, 0 }, { 8, 8 });
			sibling.clear();
			verify_frame(*render, other, id, { image, {} });
			const rgba expected{ 0, 0, 255, 255 };
			FGUI_CHECK(sibling.readback().front() == expected);
			sibling.present();
			renderer.end_frame();
			host_pass(true);
			check_frame(renderer, id, 1);
			FGUI_CHECK(chain->GetLastPresentCount(&after) == S_OK && before == after && chain->GetCurrentBackBufferIndex() == index);
			void* data = nullptr;
			FGUI_CHECK(staging->Map(0, nullptr, &data) == S_OK);
			constexpr uint8_t green[] = { 0, 255, 0, 255 };
			UINT mismatches = 0;
			for (UINT y = 0; y < height; ++y) {
				const auto row = static_cast<const uint8_t*>(data) + layout.Offset + y * layout.Footprint.RowPitch;
				for (UINT x = 0; x < width; ++x)
					if (std::memcmp(row + x * 4, x < 8 && y < 8 ? red : green, 4))
						++mismatches;
			}
			const D3D12_RANGE no_writes{};
			staging->Unmap(0, &no_writes);
			FGUI_CHECK(!mismatches);
			FGUI_CHECK(presented(chain->Present(0, 0)));
			renderer.post_present();
			FGUI_CHECK(chain->GetCurrentBackBufferIndex() == (index + 1) % count && !is_device_lost(context));
		};

		frame(1, 160, 120, 2);
		release_swapchain_buffers(context);
		drain();
		FGUI_CHECK(chain->ResizeBuffers(3, 133, 101, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
		FGUI_CHECK(recreate_swapchain_buffers(context));
		FGUI_CHECK(context.get_window()->width == 133 && context.get_window()->height == 101);
		FGUI_CHECK(window->width == 96 && window->height == 64 && renderer.is_valid(image));
		frame(2, 133, 101, 3);
		frame(3, 133, 101, 3);
		drain();
		renderer.wait_for_gpu();
		context.shutdown();
		check_idle(context);
		drain();
		FGUI_CHECK(IsWindow(host.get()) && chain->ResizeBuffers(2, 160, 120, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
	}
}

FGUI_TEST(context_external_dx12) {
	c_gpu_watchdog watchdog("context_external_dx12");
	// let the fixture establish debug policy before either external binding creates a device
	c_gpu_fixture gpu(gpu_api::dx12);
	gpu.attach();
	const auto original = render.get();
	const auto other = load(*render, blue);
	render->set_frame_stats(true);
	external_dx12(gpu, other);
	FGUI_CHECK(render.get() == original && is_window_alive() && !is_device_lost());
	gpu.clear();
	verify_frame(*render, other, 4);
	gpu.present();
	gpu.finish();
}

namespace {
	// a host with everything that any of the ten kinds of setup needs, on WARP
	struct s_hosts {
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> m_window = hidden_window(), m_target12 = hidden_window(), m_target11 = hidden_window();
		ComPtr<ID3D12Device> m_dx12;
		ComPtr<ID3D12CommandQueue> m_queue;
		ComPtr<IDXGISwapChain3> m_chain12;
		ComPtr<ID3D11Device> m_dx11;
		ComPtr<ID3D11DeviceContext> m_immediate;
		ComPtr<IDXGISwapChain> m_chain11;

		s_hosts() {
			ComPtr<IDXGIFactory4> factory;
			ComPtr<IDXGIAdapter1> warp;
			FGUI_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)) == S_OK && factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)) == S_OK);
			FGUI_CHECK(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_dx12)) == S_OK);
			const D3D12_COMMAND_QUEUE_DESC direct{ D3D12_COMMAND_LIST_TYPE_DIRECT };
			FGUI_CHECK(m_dx12->CreateCommandQueue(&direct, IID_PPV_ARGS(&m_queue)) == S_OK);
			DXGI_SWAP_CHAIN_DESC1 desc{ 160, 120, DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2 };
			desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			ComPtr<IDXGISwapChain1> created;
			FGUI_CHECK(factory->CreateSwapChainForHwnd(m_queue.Get(), m_target12.get(), &desc, nullptr, nullptr, &created) == S_OK);
			FGUI_CHECK(created.As(&m_chain12) == S_OK);

			DXGI_SWAP_CHAIN_DESC old{};
			old.BufferDesc.Width = 160;
			old.BufferDesc.Height = 120;
			old.BufferDesc.Format = desc.Format;
			old.SampleDesc.Count = 1;
			old.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			old.BufferCount = 2;
			old.OutputWindow = m_target11.get();
			old.Windowed = TRUE;
			old.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			FGUI_CHECK(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				nullptr, 0, D3D11_SDK_VERSION, &old, &m_chain11, &m_dx11, nullptr, &m_immediate) == S_OK);
		}

		s_hosted_dx11_config hosted11() const { return { m_dx11.Get(), m_immediate.Get() }; }
		s_hosted_dx12_config hosted12() const { return { m_dx12.Get(), 3, DXGI_FORMAT_R8G8B8A8_UNORM }; }
	};

	enum class kind { standalone12, caller12, composition12, external12, standalone11, caller11, composition11, external11, hosted11, hosted12 };
	constexpr kind kinds[] = { kind::standalone12, kind::caller12, kind::composition12, kind::external12, kind::standalone11, kind::caller11,
		kind::composition11, kind::external11, kind::hosted11, kind::hosted12 };

	bool start(c_context& context, kind mode, const s_hosts& hosts) {
		const auto hwnd = hosts.m_window.get();
		switch (mode) {
		case kind::standalone12: return initialize_unpaced(context, 2);
		case kind::caller12: return initialize(context, hwnd, 2);
		case kind::composition12: return initialize(context, hwnd, 2, true);
		case kind::external12: return initialize(context, 2, hosts.m_chain12.Get(), hosts.m_queue.Get());
		case kind::standalone11: return initialize_unpaced_dx11(context, 2);
		case kind::caller11: return initialize_dx11(context, hwnd, 2);
		case kind::composition11: return initialize_dx11(context, hwnd, 2, true);
		case kind::external11: return initialize_dx11(context, 2, hosts.m_chain11.Get());
		case kind::hosted11: return static_cast<bool>(initialize_hosted(context, hosts.hosted11()));
		default: return static_cast<bool>(initialize_hosted(context, hosts.hosted12()));
		}
	}

	// what a call writes to std::cerr on purpose. the isolated runner takes a line of the library for an unexpected error
	class c_errors {
	public:
		c_errors() : m_original(std::cerr.rdbuf(m_log.rdbuf())) {}
		~c_errors() { std::cerr.rdbuf(m_original); }
		c_errors(const c_errors&) = delete;
		c_errors& operator=(const c_errors&) = delete;
		std::string text() const { return m_log.str(); }
	private:
		std::ostringstream m_log;
		std::streambuf* m_original;
	};
}

// one value out of range fails every setup, also in modes that do not use the value, and leaves nothing behind
FGUI_TEST(context_config) {
	if (!owned_worker("context_config"))
		return;
	request_dx12_debug();
	disable_text_service();
	static_assert(s_context_config{}.m_wait_timeout_ms == 5000 && s_context_config{}.m_recovery_attempts == 3);
	static_assert(s_context_config{}.m_memory_limit == 512ull * 1024 * 1024);
	const s_hosts hosts;
	const auto make = [](uint32_t capacity, uint32_t timeout, uint32_t attempts, uint64_t limit) {
		s_context_config config;
		config.m_resource_capacity = capacity;
		config.m_wait_timeout_ms = timeout;
		config.m_recovery_attempts = attempts;
		config.m_memory_limit = limit;
		return config;
	};
	const s_context_config refused[] = { make(4, 0, 3, 1), make(4, 600001, 3, 1), make(4, UINT32_MAX, 3, 1), make(4, 5000, 0, 1),
		make(4, 5000, 17, 1), make(4, 5000, UINT32_MAX, 1), make(4, 5000, 3, 0), make(0, 5000, 3, 1), make(255, 5000, 3, 1) };
	const s_context_config accepted[] = { make(1, 1, 1, UINT64_MAX), make(254, 600000, 16, UINT64_MAX), make(4, 5000, 3, 512ull * 1024 * 1024) };

	for (const auto mode : kinds) {
		for (const auto& config : refused) {
			c_context context(config);
			bool started = false;
			auto status = hosted_status::invalid_argument;
			{
				const c_errors quiet;
				if (mode == kind::hosted11)
					status = initialize_hosted(context, hosts.hosted11()).m_status;
				else if (mode == kind::hosted12)
					status = initialize_hosted(context, hosts.hosted12()).m_status;
				else
					started = start(context, mode, hosts);
			}
			if (started || status != hosted_status::invalid_argument)
				std::printf("mode %d accepted timeout %u attempts %u limit %llu\n", int(mode), config.m_wait_timeout_ms, config.m_recovery_attempts, config.m_memory_limit);
			FGUI_CHECK(!started && status == hosted_status::invalid_argument);
			check_idle(context);
			check_custody(0);
		}
		for (const auto& config : accepted) {
			c_context context(config);
			// 1 ms is a valid limit, but an upload of a setup can really take longer. the library then names that upload, and
			// the longer limits below show that nothing else is wrong with it. a refused value never gets that far
			const bool tight = mode == kind::standalone12 && config.m_wait_timeout_ms == 1;
			bool started = false, late = false;
			for (int tries = tight ? 5 : 1; tries && !started; --tries) {
				std::string text;
				{
					const c_errors errors;
					started = start(context, mode, hosts);
					text = errors.text();
				}
				late = tight && !started && (text.find("Failed to upload the quad geometry") != std::string::npos ||
					text.find("Failed to create the white texture") != std::string::npos || text.find("Failed to create the transparent texture") != std::string::npos);
				if (!started && !late)
					std::printf("mode %d refused timeout %u attempts %u limit %llu: %s\n", int(mode), config.m_wait_timeout_ms, config.m_recovery_attempts, config.m_memory_limit, text.c_str());
				FGUI_CHECK(started || late);
				if (late)
					Sleep(20);
			}
			if (late) {
				std::puts("1 ms was too short for the uploads");
				check_idle(context);
				continue;
			}
			FGUI_CHECK(context.get_renderer());
			check_counts(*context.get_renderer(), config.m_resource_capacity, 0, 0, 0);
			context.shutdown();
			check_idle(context);
		}
	}
	// the globals have no configuration and use the defaults
	FGUI_CHECK(initialize_unpaced(2));
	render.reset();
	window.reset();
	pump();
	check_custody(0);
}

// what is left of one budget, without a gpu
FGUI_TEST(wait_budget) {
	using namespace std::chrono_literals;
	c_wait_budget* slot = nullptr;
	{
		c_wait_budget outer(slot, 100);
		FGUI_CHECK(slot == &outer && outer.left() == 100);
		{
			c_wait_budget inner(slot, 5000);
			FGUI_CHECK(slot == &outer);
			slot->charge(60ms, true);
		}
		FGUI_CHECK(slot == &outer && outer.left() == 40);
		slot->charge(1us, true);
		FGUI_CHECK(outer.left() == 40); // rounded up, so a wait is never shorter than what is left
		slot->charge(39ms, true);
		FGUI_CHECK(outer.left() == 1);
		slot->charge(0ms, false);
		FGUI_CHECK(!outer.left());
		slot->charge(5ms, true);
		FGUI_CHECK(!outer.left());
	}
	FGUI_CHECK(!slot);
	{
		// delivered, but later than it could last: a debugger held the process
		c_wait_budget held(slot, 100);
		held.charge(1min, true);
		FGUI_CHECK(held.left() == 100);
		held.charge(152ms, true);
		FGUI_CHECK(held.left() == 100);
		// it counts from what was left, not from the whole budget
		held.charge(60ms, true);
		held.charge(95ms, true);
		FGUI_CHECK(held.left() == 40);
	}
	// up to 50 ms late is an ordinary wake that a timer tick delayed, and not free
	for (const auto [spent, took] : { std::pair{ 0, 100 }, std::pair{ 0, 101 }, std::pair{ 0, 149 }, std::pair{ 60, 80 }, std::pair{ 99, 49 } }) {
		c_wait_budget late(slot, 100);
		late.charge(std::chrono::milliseconds(spent), true);
		late.charge(std::chrono::milliseconds(took), true);
		FGUI_CHECK(!late.left());
	}
	{
		// the slot belongs to somebody else before the scope ends
		std::optional<c_wait_budget> first(std::in_place, slot, 100);
		first->close();
		c_wait_budget next(slot, 500);
		first.reset();
		FGUI_CHECK(slot == &next && next.left() == 500);
	}
	{
		c_wait_budget longest(slot, 600000);
		FGUI_CHECK(longest.left() == 600000);
	}
	const c_wait_budget none;
	FGUI_CHECK(!slot && !none.left());
}

namespace {
	// a queue that stands still until the test lets it go on. nothing of the library is replaced, the clock is the real one
	class c_stuck_queue {
	public:
		explicit c_stuck_queue(c_dx12_backend& backend) {
			FGUI_CHECK(backend.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)) == S_OK);
			FGUI_CHECK(backend.cmd_queue->Wait(m_fence.Get(), 1) == S_OK);
		}
		~c_stuck_queue() { release(); }
		c_stuck_queue(const c_stuck_queue&) = delete;
		c_stuck_queue& operator=(const c_stuck_queue&) = delete;
		void release() { m_fence->Signal(1); }
	private:
		ComPtr<ID3D12Fence> m_fence;
	};

	s_assets stuck_unload(c_context& context, std::optional<c_stuck_queue>& queue, uint32_t limit) {
		auto& renderer = *context.get_renderer();
		auto& backend = get_dx12(&renderer);
		const auto assets = load(renderer, red);
		queue.emplace(backend);
		renderer.begin_frame();
		draw(renderer, assets);
		renderer.end_frame();
		FGUI_CHECK(!backend.stopped());
		const auto start = GetTickCount64();
		renderer.unload_image(assets.m_image);
		const auto elapsed = GetTickCount64() - start;
		if (elapsed + 20 < limit || elapsed > limit + 3000)
			std::printf("waited %llu ms of %u\n", elapsed, limit);
		FGUI_CHECK(elapsed + 20 >= limit && elapsed <= limit + 3000);
		FGUI_CHECK(backend.failure() == context_failure::wait_timeout && backend.stopped() && !is_device_lost(context) && !backend.texture_free_count());
		return assets;
	}
}

FGUI_TEST(context_wait_timeout_dx12) {
	if (!owned_worker("context_wait_timeout_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	for (const uint32_t limit : { 200u, 2000u }) {
		s_context_config config;
		config.m_wait_timeout_ms = limit;
		c_context context(config);
		FGUI_CHECK(initialize_unpaced(context, 2));
		std::optional<c_stuck_queue> queue;
		stuck_unload(context, queue, limit);
		// a stopped context neither waits nor draws, and its shutdown returns with the queue still stuck
		const auto start = GetTickCount64();
		for (int i = 0; i < 10; ++i) {
			context.get_renderer()->begin_frame();
			context.get_renderer()->end_frame();
		}
		context.shutdown();
		// hiding the window takes its time as well
		const auto elapsed = GetTickCount64() - start;
		if (elapsed >= 1000)
			std::printf("ten frames and a shutdown took %llu ms\n", elapsed);
		FGUI_CHECK(elapsed < 1000);
		queue->release();
		const auto& left = *custody_entry(1);
		FGUI_CHECK(left.m_phase == custody_phase::retained && left.m_inventory->m_committed_value);
		for (int i = 0; i < 400 && left.m_inventory->upload_fence->GetCompletedValue() < left.m_inventory->m_committed_value; ++i)
			Sleep(5);
		c_context next;
		FGUI_CHECK(initialize_unpaced(next, 2));
		next.shutdown();
		pump();
		check_custody(0);
	}
}
#include "hosted_fixture.h"
namespace {
	bool same(const s_context_status& a, const s_context_status& b) {
		return a.m_state == b.m_state && a.m_failure == b.m_failure && a.m_first_failure == b.m_first_failure &&
			a.m_uploads_stopped == b.m_uploads_stopped && a.m_recording_failed == b.m_recording_failed && a.m_error == b.m_error &&
			a.m_attempts_left == b.m_attempts_left && a.m_events == b.m_events && a.m_native_resources == b.m_native_resources &&
			a.m_bytes == b.m_bytes && a.m_peak_bytes == b.m_peak_bytes && a.m_descriptor_bytes == b.m_descriptor_bytes &&
			a.m_memory_limit == b.m_memory_limit && a.m_rejections == b.m_rejections && a.m_last_rejection == b.m_last_rejection;
	}

	void check_status(const c_context& context, const s_context_status& wanted) {
		const auto s = get_context_status(context);
		if (!same(s, wanted))
			std::printf("state %d failure %d first %d uploads %d recording %d error %d attempts %u events %u resources %u bytes %llu peak %llu limit %llu\n",
				int(s.m_state), int(s.m_failure), int(s.m_first_failure), s.m_uploads_stopped, s.m_recording_failed, s.m_error, s.m_attempts_left,
				s.m_events, s.m_native_resources, s.m_bytes, s.m_peak_bytes, s.m_memory_limit);
		FGUI_CHECK(same(s, wanted));
	}

	// error: the HRESULT of the failure, 0 only without a failure and for a loss on d3d11
	s_context_status plain(context_failure failure = context_failure::none, bool uploads = false, bool recording = false, HRESULT error = S_OK) {
		s_context_status s;
		s.m_error = error;
		s.m_state = failure == context_failure::none ? context_state::healthy : context_state::terminal;
		s.m_failure = s.m_first_failure = failure;
		s.m_uploads_stopped = uploads;
		s.m_recording_failed = recording;
		return s;
	}

	void check_nothing(c_context& context) {
		check_status(context, {});
		FGUI_CHECK(!try_recover(context));
	}

	constexpr bool is_dx12(kind mode) { return mode < kind::standalone11 || mode == kind::hosted12; }
	constexpr bool is_hosted(kind mode) { return mode == kind::hosted11 || mode == kind::hosted12; }
}

// the modes without custody. standalone d3d12 is in tests/native_standalone
FGUI_TEST(context_status_modes) {
	if (!owned_worker("context_status_modes"))
		return;
	request_dx12_debug();
	disable_text_service();
	static_assert(noexcept(get_context_status()) && noexcept(try_recover()));
	FGUI_CHECK(same(get_context_status(), {}) && !try_recover());
	const s_hosts hosts;
	for (const auto mode : kinds) {
		if (is_hosted(mode))
			continue;
		c_context context;
		check_nothing(context);
		{
			c_context wrong(s_context_config{ 0 });
			const c_errors quiet;
			FGUI_CHECK(!start(wrong, mode, hosts));
			check_nothing(wrong);
		}
		FGUI_CHECK(start(context, mode, hosts));
		const auto healthy = get_context_status(context);
		FGUI_CHECK(healthy.m_state == context_state::healthy && healthy.m_failure == context_failure::none && try_recover(context));
		if (mode == kind::standalone12)
			FGUI_CHECK(healthy.m_events == 3 && healthy.m_attempts_left == 3 && healthy.m_bytes && healthy.m_native_resources && healthy.m_memory_limit == 512ull * 1024 * 1024);
		else
			check_status(context, plain());
		auto& renderer = *context.get_renderer();
		const auto assets = load(renderer, red);
		renderer.begin_frame();
		draw(renderer, assets);
		FGUI_CHECK(!try_recover(context) && get_context_status(context).m_state == context_state::healthy);
		renderer.end_frame();
		FGUI_CHECK(try_recover(context));
		if (mode != kind::standalone12)
			check_status(context, plain());
		context.shutdown();
		check_nothing(context);
	}
	// the globals answer for themselves
	FGUI_CHECK(initialize_unpaced_dx11(2));
	FGUI_CHECK(same(get_context_status(), plain()) && try_recover());
	render.reset();
	FGUI_CHECK(same(get_context_status(), {}) && !try_recover());
	window.reset();
}

// caller window, composition and external: nobody asks the device, so a loss shows when a later call fails, and is final
FGUI_TEST(context_status_failures_dx12) {
	if (!owned_worker("context_status_failures_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	for (const auto mode : { kind::caller12, kind::composition12, kind::external12 }) {
		const s_hosts hosts;
		const auto frame = [](c_renderer& renderer, s_assets assets) {
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
		};
		{
			c_context context;
			FGUI_CHECK(start(context, mode, hosts));
			auto& renderer = *context.get_renderer();
			auto& backend = get_dx12(&renderer);
			const auto assets = load(renderer, red);
			// an allocator cannot be reset while its list records
			FGUI_CHECK(backend.upload_list->Reset(backend.upload_allocator.Get(), nullptr) == S_OK);
			{
				const c_errors quiet;
				FGUI_CHECK(!renderer.load_image(blue, 1, 1));
			}
			check_status(context, plain(context_failure::none, true));
			FGUI_CHECK(try_recover(context));
			frame(renderer, assets);
			check_status(context, plain(context_failure::none, true));
			context.shutdown();
			check_nothing(context);
		}
		c_context context;
		FGUI_CHECK(start(context, mode, hosts));
		auto& renderer = *context.get_renderer();
		const auto assets = load(renderer, red);
		frame(renderer, assets);
		renderer.wait_for_gpu();
		ComPtr<ID3D12Device5> device;
		FGUI_CHECK(get_dx12(&renderer).device.As(&device) == S_OK);
		device->RemoveDevice();
		check_status(context, plain());
		FGUI_CHECK(try_recover(context));
		{
			const c_errors quiet;
			for (int i = 0; i < 3; ++i)
				frame(renderer, assets);
			// presenting is the host's part, and nothing else of a removed device fails on warp
			if (mode == kind::external12) {
				check_status(context, plain());
				constexpr UINT queue_signal = 14; // place in the com table
				UINT calls = 0;
				const c_dx11_hook failing(get_dx12(&renderer).cmd_queue.Get(), { queue_signal }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_REMOVED, calls, true));
				frame(renderer, assets);
				FGUI_CHECK(calls);
			}
			FGUI_CHECK(is_device_lost(context));
			check_status(context, plain(context_failure::device_lost, false, false, DXGI_ERROR_DEVICE_REMOVED));
			FGUI_CHECK(!try_recover(context));
			context.shutdown();
		}
		check_nothing(context);
	}
}

FGUI_TEST(context_status_recording_dx12) {
	if (!owned_worker("context_status_recording_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	for (const auto mode : { kind::caller12, kind::composition12, kind::external12 }) {
		const s_hosts hosts;
		c_context context;
		FGUI_CHECK(start(context, mode, hosts));
		auto& renderer = *context.get_renderer();
		auto& backend = get_dx12(&renderer);
		const auto assets = load(renderer, red);
		renderer.wait_for_gpu();
		// an allocator cannot be reset while its list records, and what d3d12 says to that is what the status has to say
		HRESULT refused = S_OK;
		for (auto& fr : backend.frame_resources) {
			FGUI_CHECK(fr.command_list->Reset(fr.command_allocator.Get(), nullptr) == S_OK);
			refused = fr.command_allocator->Reset();
			FGUI_CHECK(refused == E_FAIL);
		}
		{
			const c_errors quiet;
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
		}
		check_status(context, plain(context_failure::recording_failed, false, true, refused));
		FGUI_CHECK(!try_recover(context) && !is_device_lost(context));
		// images do not need that list
		FGUI_CHECK(renderer.load_image(blue, 1, 1));
		check_status(context, plain(context_failure::recording_failed, false, true, refused));
		context.shutdown();
		check_nothing(context);
	}
}

// the other way to lose a list: its Close fails
FGUI_TEST(context_status_close_dx12) {
	if (!owned_worker("context_status_close_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	constexpr UINT list_close = 9; // place in the com table
	for (const auto mode : { kind::caller12, kind::composition12, kind::external12 }) {
		const s_hosts hosts;
		c_context context;
		FGUI_CHECK(start(context, mode, hosts));
		auto& renderer = *context.get_renderer();
		const auto assets = load(renderer, red);
		renderer.wait_for_gpu();
		{
			const c_errors quiet;
			UINT calls = 0;
			renderer.begin_frame();
			draw(renderer, assets);
			const c_dx11_hook failing(get_dx12(&renderer).frame_resources[0].command_list.Get(), { list_close }, c_dx11_hook::refuse(1, E_OUTOFMEMORY, calls, true));
			renderer.end_frame();
			FGUI_CHECK(calls);
		}
		check_status(context, plain(context_failure::recording_failed, false, true, E_OUTOFMEMORY));
		FGUI_CHECK(!try_recover(context));
		context.shutdown();
		check_nothing(context);
	}
}

// d3d11 makes a new list after a failure, so only a loss is final there. its code is not known to the status
FGUI_TEST(context_status_failures_dx11) {
	if (!owned_worker("context_status_failures_dx11"))
		return;
	disable_text_service();
	const s_hosts hosts;
	for (const auto mode : { kind::standalone11, kind::caller11, kind::composition11, kind::external11 }) {
		c_context context;
		FGUI_CHECK(start(context, mode, hosts));
		auto& renderer = *context.get_renderer();
		const auto assets = load(renderer, red);
		const auto frame = [&] {
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
		};
		frame();
		check_status(context, plain());
		{
			const c_errors quiet;
			UINT calls = 0;
			const c_dx11_hook removed(hosts.m_dx11.Get(), { get_device_removed_reason }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_HUNG, calls, true));
			check_status(context, plain());
			FGUI_CHECK(!calls);
			frame();
			FGUI_CHECK(calls && is_device_lost(context));
		}
		check_status(context, plain(context_failure::device_lost));
		FGUI_CHECK(!try_recover(context));
		context.shutdown();
		check_nothing(context);
	}
}

// the whole way with a queue that really stands still
FGUI_TEST(context_recovery_dx12) {
	if (!owned_worker("context_recovery_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	s_context_config config;
	config.m_wait_timeout_ms = 200;
	c_context context(config);
	FGUI_CHECK(initialize_unpaced(context, 2));
	auto& renderer = *context.get_renderer();
	renderer.set_frame_stats(true);
	for (int i = 0; i < 3; ++i) {
		std::optional<c_stuck_queue> queue;
		const auto assets = i ? s_assets{ renderer.load_image(red, 1, 1), renderer.get_font(L"Verdana", 16) } : s_assets{};
		if (i) {
			queue.emplace(get_dx12(&renderer));
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
			renderer.unload_image(assets.m_image);
		} else
			stuck_unload(context, queue, config.m_wait_timeout_ms);
		FGUI_CHECK(get_context_status(context).m_state == context_state::recovering);
		const auto start = GetTickCount64();
		for (int n = 0; n < 50; ++n)
			FGUI_CHECK(!try_recover(context));
		FGUI_CHECK(GetTickCount64() - start < 150);
		queue->release();
		for (int n = 0; n < 200 && !try_recover(context); ++n)
			Sleep(5);
		FGUI_CHECK(try_recover(context) && get_context_status(context).m_state == context_state::healthy);
		const auto image = renderer.load_image(blue, 1, 1);
		FGUI_CHECK(image);
		renderer.begin_frame();
		draw(renderer, { image, renderer.get_font(L"Verdana", 16) });
		renderer.end_frame();
		s_frame_stats stats{};
		const bool known = renderer.get_frame_stats(stats);
		if (!known || !stats.m_submitted || stats.m_drawn_instances != 2)
			std::printf("round %d: known %d skipped %d submitted %d presented %d drawn %llu\n", i, known, stats.m_skipped, stats.m_submitted, stats.m_presented, stats.m_drawn_instances);
		FGUI_CHECK(known && stats.m_submitted && stats.m_drawn_instances == 2); // its window is covered, so Present may say occluded
		renderer.unload_image(image);
	}
	context.shutdown();
	pump();
	check_custody(0);
}

namespace {
	constexpr UINT queue_signal_call = 14, allocator_reset_call = 8, list_reset_call = 10; // places in the com tables

	void empty_frame(c_renderer& renderer) {
		renderer.begin_frame();
		renderer.end_frame();
	}
}

// the code of the last attempt, whatever stopped the context first
FGUI_TEST(context_recovery_error_dx12) {
	if (!owned_worker("context_recovery_error_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	const HRESULT codes[] = { E_OUTOFMEMORY, E_INVALIDARG, DXGI_ERROR_INVALID_CALL };
	for (const bool timeout : { false, true }) {
		for (const uint32_t attempts : { 1u, 2u, 3u }) {
			s_context_config config;
			config.m_wait_timeout_ms = 200;
			config.m_recovery_attempts = attempts;
			c_context context(config);
			FGUI_CHECK(initialize_unpaced(context, 2));
			auto& renderer = *context.get_renderer();
			std::optional<c_stuck_queue> queue;
			const auto first = timeout ? context_failure::wait_timeout : context_failure::signal_failed;
			if (timeout) {
				queue.emplace(get_dx12(&renderer));
				for (int i = 0; i < 4; ++i)
					empty_frame(renderer);
			}
			UINT calls = 0;
			HRESULT code = E_FAIL;
			const c_dx11_hook failing(get_dx12(&renderer).cmd_queue.Get(), { queue_signal_call }, [&](const std::function<HRESULT()>&, void* const*) {
				++calls;
				return code;
			});
			if (!timeout)
				empty_frame(renderer);
			const auto stopped = get_context_status(context);
			FGUI_CHECK(stopped.m_failure == first && stopped.m_error == (timeout ? S_OK : E_FAIL) && calls == !timeout);
			calls = 0;
			for (uint32_t i = 0; i < attempts; ++i) {
				FGUI_CHECK(get_context_status(context).m_state == context_state::recoverable && get_context_status(context).m_attempts_left == attempts - i);
				code = codes[i];
				FGUI_CHECK(!try_recover(context) && calls == i + 1);
			}
			for (int i = 0; i < 2; ++i) {
				const auto s = get_context_status(context);
				if (s.m_error != codes[attempts - 1])
					std::printf("error 0x%08X after %u attempts, the last said 0x%08X\n", unsigned(s.m_error), attempts, unsigned(codes[attempts - 1]));
				FGUI_CHECK(s.m_state == context_state::terminal && s.m_failure == context_failure::recovery_exhausted && s.m_first_failure == first && !s.m_attempts_left);
				FGUI_CHECK(s.m_error == codes[attempts - 1]);
				code = E_FAIL;
				FGUI_CHECK(!try_recover(context) && calls == attempts);
			}
		}
	}
}

// a frame list or its allocator cannot be reset any more, then an upload stops the context as well. only uploads come back
FGUI_TEST(context_recovery_reset_dx12) {
	if (!owned_worker("context_recovery_reset_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	for (const UINT refused : { allocator_reset_call, list_reset_call }) {
		c_context context;
		FGUI_CHECK(initialize_unpaced(context, 2));
		auto& renderer = *context.get_renderer();
		auto& backend = get_dx12(&renderer);
		const auto assets = load(renderer, red);
		renderer.begin_frame();
		draw(renderer, assets);
		renderer.end_frame();
		renderer.wait_for_gpu();
		UINT resets = 0, calls = 0;
		{
			// the uploads have objects of their own, but these share one table
			std::vector<void*> frames;
			for (const auto& fr : backend.frame_resources)
				frames.push_back(refused == allocator_reset_call ? static_cast<void*>(fr.command_allocator.Get()) : fr.command_list.Get());
			IUnknown* const any = static_cast<IUnknown*>(frames.front());
			const c_dx11_hook failing(any, { refused }, [&](const std::function<HRESULT()>& next, void* const* a) {
				if (std::find(frames.begin(), frames.end(), a[0]) == frames.end())
					return next();
				++resets;
				return E_OUTOFMEMORY;
			});
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
		}
		FGUI_CHECK(resets == 1);
		const auto poisoned = [&] {
			const auto s = get_context_status(context);
			FGUI_CHECK(s.m_state == context_state::terminal && s.m_failure == context_failure::recording_failed && s.m_first_failure == context_failure::recording_failed);
			FGUI_CHECK(s.m_recording_failed && !s.m_uploads_stopped && s.m_error == E_OUTOFMEMORY && s.m_attempts_left == 3 && !is_device_lost(context));
		};
		poisoned();
		{
			const c_dx11_hook failing(backend.cmd_queue.Get(), { queue_signal_call }, c_dx11_hook::refuse(1, E_FAIL, calls, true));
			FGUI_CHECK(!try_recover(context) && !calls); // nothing to recover, so nothing is sent
			poisoned();
			const c_errors quiet;
			FGUI_CHECK(!renderer.load_image(blue, 1, 1) && calls == 1);
			const auto s = get_context_status(context);
			FGUI_CHECK(s.m_state == context_state::recoverable && s.m_failure == context_failure::signal_failed && s.m_first_failure == context_failure::recording_failed);
			FGUI_CHECK(s.m_recording_failed && s.m_uploads_stopped && s.m_error == E_FAIL);
		}
		const auto freed = backend.texture_free_count();
		for (int i = 0; i < 200 && get_context_status(context).m_state != context_state::terminal; ++i) {
			FGUI_CHECK(!try_recover(context));
			Sleep(5);
		}
		poisoned();
		const auto image = renderer.load_image(blue, 1, 1);
		FGUI_CHECK(image && renderer.is_valid(assets.m_image));
		renderer.unload_image(image);
		FGUI_CHECK(backend.texture_free_count() == freed + 1);
		renderer.set_frame_stats(true);
		for (int i = 0; i < 4; ++i) {
			renderer.begin_frame();
			draw(renderer, assets);
			renderer.end_frame();
			s_frame_stats stats{};
			FGUI_CHECK(!renderer.get_frame_stats(stats) || !stats.m_submitted);
		}
		poisoned();
		context.shutdown();
		pump();
		check_custody(0);
	}
}

// the status says device_lost only if the device confirms it, because shutdown_hosted refuses until then
FGUI_TEST(context_status_hosted_loss_dx12) {
	if (!owned_worker("context_status_hosted_loss_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	constexpr UINT create_resource_call = 27, removed_reason_call = 37;
	for (const HRESULT answer : { S_OK, E_FAIL, DXGI_ERROR_DEVICE_HUNG }) {
		const s_hosts hosts;
		c_context context;
		FGUI_CHECK(initialize_hosted(context, hosts.hosted12()));
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
		FGUI_CHECK(hosts.m_dx12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)) == S_OK);
		FGUI_CHECK(hosts.m_dx12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)) == S_OK);
		s_hosted_dx12_frame frame;
		frame.m_list = list.Get();
		frame.m_width = 96;
		frame.m_height = 64;
		frame.m_pass = hosted_pass::native;
		FGUI_CHECK(begin_frame_hosted(context, frame));
		context.get_renderer()->draw_quad({ 0, 0 }, { 20, 20 }, { 1, 0, 0, 1 });
		FGUI_CHECK(end_frame_hosted(context)); // never reported, so its objects are in doubt
		{
			const c_errors quiet;
			HRESULT says = answer;
			UINT created = 0;
			const c_dx11_hook reason(hosts.m_dx12.Get(), { removed_reason_call }, [&](const std::function<HRESULT()>&, void* const*) { return says; });
			const c_dx11_hook creation(hosts.m_dx12.Get(), { create_resource_call }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_REMOVED, created, true));
			FGUI_CHECK(!context.get_renderer()->load_image(red, 1, 1) && created);
			const auto expect = [&](context_failure failure, HRESULT error) {
				const auto s = get_context_status(context);
				if (s.m_failure != failure || s.m_error != error)
					std::printf("device says 0x%08X: failure %d error 0x%08X instead of %d 0x%08X\n", unsigned(says), int(s.m_failure), unsigned(s.m_error), int(failure), unsigned(error));
				FGUI_CHECK(s.m_state == context_state::terminal && s.m_failure == failure && s.m_first_failure == failure && s.m_error == error && is_device_lost(context));
			};
			const auto refused = [&](HRESULT error) {
				for (int i = 0; i < 2; ++i) {
					expect(context_failure::device_unconfirmed, error);
					FGUI_CHECK(!try_recover(context) && shutdown_hosted(context).m_status == hosted_status::device_lost && context.get_renderer());
				}
			};
			if (answer == S_OK)
				refused(DXGI_ERROR_DEVICE_REMOVED);
			else if (answer == E_FAIL)
				refused(E_FAIL);
			// the next check of the device finds a reason that counts
			says = DXGI_ERROR_DEVICE_HUNG;
			FGUI_CHECK(!try_recover(context));
			expect(context_failure::device_lost, DXGI_ERROR_DEVICE_HUNG);
			// and one that is confirmed stays so
			says = S_OK;
			FGUI_CHECK(!try_recover(context));
			expect(context_failure::device_lost, DXGI_ERROR_DEVICE_HUNG);
			says = DXGI_ERROR_DEVICE_HUNG;
			FGUI_CHECK(shutdown_hosted(context) && get_context_status(context).m_state == context_state::inactive);
		}
		FGUI_CHECK(list->Close() == S_OK);
	}
}

// only contexts with custody have limits. too much is retained and the context limit is one byte, nobody else notices
FGUI_TEST(context_limits_modes) {
	if (!owned_worker("context_limits_modes"))
		return;
	request_dx12_debug();
	disable_text_service();
	{
		// stopped as after a Signal that failed, so shutdown leaves it
		c_context gone;
		FGUI_CHECK(initialize_unpaced(gone, 2));
		auto& renderer = *gone.get_renderer();
		auto& backend = get_dx12(&renderer);
		renderer.begin_frame();
		renderer.end_frame();
		renderer.wait_for_gpu();
		for (auto& fr : backend.frame_resources)
			++fr.m_fence_reserved;
		renderer.begin_frame();
		renderer.end_frame();
		FGUI_CHECK(backend.stopped());
		gone.shutdown();
	}
	auto& entry = *custody_entry(1);
	FGUI_CHECK(entry.m_phase == custody_phase::retained && entry.m_inventory);
	entry.m_bytes = entry.m_inventory->m_bytes = get_retention_stats().m_retained_limit;

	s_context_config config;
	config.m_memory_limit = 1;
	const s_hosts hosts;
	for (const auto mode : kinds) {
		if (is_hosted(mode) || mode == kind::standalone12)
			continue;
		c_context context(config);
		FGUI_CHECK(start(context, mode, hosts));
		auto& renderer = *context.get_renderer();
		renderer.set_frame_stats(true);
		const auto assets = load(renderer, red);
		const std::vector<uint8_t> pixels(1024 * 1024 * 4, 255);
		FGUI_CHECK(renderer.load_image(pixels.data(), 1024, 1024));
		renderer.begin_frame();
		for (int i = 0; i < 14000; ++i)
			renderer.draw_quad({ 0, 0 }, { 1, 1 }, { 1.f, 0.f, 0.f, 1.f });
		draw(renderer, assets);
		renderer.end_frame();
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_submitted && !stats.m_dropped_instances && stats.m_drawn_instances == 14002);
		check_status(context, plain());
		context.shutdown();
	}
	FGUI_CHECK(!get_retention_stats().m_rejections && get_retention_stats().m_retained_entries == 1);
	// one context of the kind that has limits, and what is left goes with the next setup
	c_context limited(config);
	{
		const c_errors quiet;
		FGUI_CHECK(!initialize(limited, 2) && get_retention_stats().m_last_rejection == capacity_limit::context_bytes);
	}
	c_context next;
	FGUI_CHECK(initialize_unpaced(next, 2));
	next.shutdown();
	pump();
	check_custody(0);
}

// the renderer is gone and its window is not. that counts as retained, but a later setup may only collect what nobody has any more
FGUI_TEST(context_window_alive_dx12) {
	if (!owned_worker("context_window_alive_dx12"))
		return;
	request_dx12_debug();
	disable_text_service();
	FGUI_CHECK(initialize_unpaced(2));
	const auto hwnd = window->handle;
	render->begin_frame();
	render->end_frame();
	render.reset();
	check_custody(1, 1);
	c_context next;
	FGUI_CHECK(initialize_unpaced(next, 2));
	FGUI_CHECK(IsWindow(hwnd) && window->handle == hwnd);
	check_custody(2, 1);
	next.shutdown();
	window.reset();
	FGUI_CHECK(!IsWindow(hwnd));
	check_custody(0);
	pump();
}
