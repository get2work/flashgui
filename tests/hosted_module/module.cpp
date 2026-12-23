#include "../hosted_dx12_fixture.h"
#include "../../flashgui/dx12_custody.h"
#include "../test.h"
#include "no_dialogs.h"

// a dll with its own copy of the library, as a plugin would be. hosted_module.exe loads it, calls run() and ends
namespace fgui::tests {
	void check(bool passed, const char* expression, const char* file, int line) {
		if (passed)
			return;
		std::printf("FAIL %s:%d: %s\n", file, line, expression);
		std::fflush(stdout);
		TerminateProcess(GetCurrentProcess(), 1);
	}
	void skip(std::string_view reason, const char* file, int line) { check(false, std::string(reason).c_str(), file, line); }
}

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	bool exiting = false;

	// made before every other static of this dll and destroyed after them, the library's and the contexts below included
#pragma warning(suppress: 4073)
#pragma init_seg(lib)
	struct s_verdict {
		s_verdict() { crash_without_dialogs(); }
		~s_verdict() {
			if (!exiting)
				return;
			const auto broken = c_dx12_watch::get().take_violations();
			for (size_t i = 0; i < broken.size() && i < 5; ++i)
				std::printf("at exit the library %s\n", broken[i].c_str());
			std::printf(broken.empty() ? "EXIT clean\n" : "EXIT with calls\n");
			std::fflush(stdout);
			if (!broken.empty())
				TerminateProcess(GetCurrentProcess(), 42);
		}
	} verdict;

	// abort_load, assert_load: before anybody could call run()
	const bool loaded = [] {
		const char* const name = std::strrchr(GetCommandLineA(), ' ');
		if (name && std::strstr(name, "_load"))
			crash(name + 1);
		return true;
	}();
}

namespace fgui_module {
	using namespace fgui;
	using namespace fgui::tests;

	// function local, so that they come later than the verdict
	c_context* contexts() {
		static c_context items[4];
		return items;
	}

	void leave(int count, bool settle) {
		auto& watch = c_dx12_watch::get();
		auto& host = *new c_dx12_host; // stays with the process
		const auto target = host.make_target();
		for (int i = 0; i < count; ++i) {
			auto& context = contexts()[i];
			FGUI_CHECK(initialize_hosted(context, host.config()));
			auto& renderer = *context.get_renderer();
			const uint8_t pixel[] = { 255, 0, 0, 255 };
			const auto image = renderer.load_image(pixel, 1, 1);
			auto recording = host.record();
			const auto begun = begin_frame_hosted(context, c_dx12_host::frame(recording, target));
			FGUI_CHECK(begun && image);
			watch.open(i, recording.list(), target.m_view);
			renderer.draw_image(image, { 0, 0 }, { 96, 64 });
			if (i == 0 && !settle) {
				host.close(recording);
				continue; // open
			}
			watch.set_phase(phase::end);
			FGUI_CHECK(end_frame_hosted(context));
			watch.set_phase(phase::other);
			host.capture(recording, target);
			const auto value = host.submit(recording);
			host.wait(value);
			FGUI_CHECK(host.read(recording) == pixels(96 * 64, rgba{ 255, 0, 0, 255 }));
			if (settle) {
				FGUI_CHECK(report_submitted(context, begun.m_ticket, host.fence(), value));
				watch.resolve(i);
			} else if (i == 2) {
				FGUI_CHECK(report_submitted(context, begun.m_ticket, nullptr, 0));
			} else if (i == 3) {
				FGUI_CHECK(report_submitted(context, begun.m_ticket, host.make_fence().Get(), 9));
			}
		}
		host.check();
	}

	// without the watch: its hooks live in this dll and would stay behind in the tables of d3d12
	void use_and_shut_down() {
		using Microsoft::WRL::ComPtr;
		ComPtr<IDXGIFactory4> factory;
		ComPtr<IDXGIAdapter1> warp;
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12CommandQueue> queue;
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
		ComPtr<ID3D12Fence> fence;
		ComPtr<ID3D12Resource> texture;
		ComPtr<ID3D12DescriptorHeap> views;
		FGUI_CHECK(dx12_layer());
		FGUI_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)) == S_OK && factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)) == S_OK);
		FGUI_CHECK(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)) == S_OK);
		const D3D12_COMMAND_QUEUE_DESC direct{ D3D12_COMMAND_LIST_TYPE_DIRECT };
		FGUI_CHECK(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue)) == S_OK);
		FGUI_CHECK(device->CreateCommandAllocator(direct.Type, IID_PPV_ARGS(&allocator)) == S_OK);
		FGUI_CHECK(device->CreateCommandList(0, direct.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)) == S_OK);
		FGUI_CHECK(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)) == S_OK);
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = desc.Height = 64;
		desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		const D3D12_HEAP_PROPERTIES local{ D3D12_HEAP_TYPE_DEFAULT };
		FGUI_CHECK(device->CreateCommittedResource(&local, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&texture)) == S_OK);
		const D3D12_DESCRIPTOR_HEAP_DESC heap{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
		FGUI_CHECK(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views)) == S_OK);
		device->CreateRenderTargetView(texture.Get(), nullptr, views->GetCPUDescriptorHandleForHeapStart());

		c_context context;
		s_hosted_dx12_config config;
		config.m_device = device.Get();
		config.m_format = desc.Format;
		FGUI_CHECK(initialize_hosted(context, config));
		const uint8_t pixel[] = { 255, 0, 0, 255 };
		const auto image = context.get_renderer()->load_image(pixel, 1, 1);
		s_hosted_dx12_frame frame;
		frame.m_list = list.Get();
		frame.m_target = views->GetCPUDescriptorHandleForHeapStart();
		frame.m_width = frame.m_height = 64;
		const auto begun = begin_frame_hosted(context, frame);
		FGUI_CHECK(begun && image);
		context.get_renderer()->draw_image(image, { 0, 0 }, { 64, 64 });
		FGUI_CHECK(end_frame_hosted(context) && list->Close() == S_OK);
		ID3D12CommandList* const lists[] = { list.Get() };
		queue->ExecuteCommandLists(1, lists);
		FGUI_CHECK(queue->Signal(fence.Get(), 1) == S_OK && fence->SetEventOnCompletion(1, nullptr) == S_OK);
		FGUI_CHECK(report_submitted(context, begun.m_ticket, fence.Get(), 1) && shutdown_hosted(context));
		FGUI_CHECK(get_retention_stats().m_entries == 0);
	}
}

extern "C" __declspec(dllexport) void run(const char* name) {
	using namespace fgui_module;
	if (std::strstr(name, "_host"))
		return;
	if (std::strstr(name, "_module"))
		return crash(name);
	if (!std::strcmp(name, "exit")) { // open, unreported, unknown and in flight
		leave(4, false);
		exiting = true;
		c_dx12_watch::get().set_phase(phase::exit);
	} else if (!std::strcmp(name, "exit_settled")) {
		leave(1, true);
		exiting = true;
		c_dx12_watch::get().set_phase(phase::exit);
	} else if (!std::strcmp(name, "unload_live")) {
		leave(1, true);
	} else if (!std::strcmp(name, "unload_retained")) {
		leave(4, false);
		for (int i = 0; i < 4; ++i)
			contexts()[i].shutdown();
		// the open one had reached no list
		FGUI_CHECK(get_retention_stats().m_retained_entries == 3);
	} else if (!std::strcmp(name, "unload_after_shutdown")) {
		use_and_shut_down();
	} else {
		FGUI_CHECK(!"case");
	}
}

extern "C" __declspec(dllexport) bool draw_again() {
	return fgui::get_hosted_info(fgui_module::contexts()[0]).m_frame_slots == 3;
}
