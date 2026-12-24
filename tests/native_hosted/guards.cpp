// Compiled like a library source, with seam.h in front. The test itself makes every call that a hosted context may not make,
// one per process, and each has to end the case before the native call. They say nothing about the library.
#include "trace.h"
#include "test.h"
#include <d3d11_4.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace fgui::tests::hosted {
	struct s_native_set {
		HWND m_hwnd = nullptr;
		ComPtr<ID3D11Device1> m_device;
		ComPtr<ID3D11DeviceContext1> m_immediate;
		ComPtr<IDXGIFactory5> m_factory;
		ComPtr<IDXGISwapChain3> m_chain;
	};

	// a window only for those that need the swapchain, the others run without a desktop
	static s_native_set make_set(bool chain) {
		s_native_set set;
		if (chain)
			set.m_hwnd = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		checked(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "device");
		checked(device.As(&set.m_device), "ID3D11Device1");
		checked(context.As(&set.m_immediate), "ID3D11DeviceContext1");
		checked(CreateDXGIFactory2(0, IID_PPV_ARGS(&set.m_factory)), "IDXGIFactory5");
		name_host("device", set.m_device.Get());
		name_host("immediate", set.m_immediate.Get());
		name_host("factory", set.m_factory.Get());
		if (!chain)
			return set;

		DXGI_SWAP_CHAIN_DESC1 desc{};
		desc.Width = 96;
		desc.Height = 64;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 2;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		ComPtr<IDXGIFactory2> factory;
		ComPtr<IDXGISwapChain1> created;
		checked(device.As(&dxgi), "IDXGIDevice");
		checked(dxgi->GetAdapter(&adapter), "adapter");
		checked(adapter->GetParent(IID_PPV_ARGS(&factory)), "factory");
		checked(factory->CreateSwapChainForHwnd(device.Get(), set.m_hwnd, &desc, nullptr, nullptr, &created), "swapchain");
		checked(created.As(&set.m_chain), "IDXGISwapChain3");
		name_host("chain", set.m_chain.Get());
		return set;
	}

	template <typename t>
	static t* pick(s_native_set& set) {
		if constexpr (std::is_base_of_v<t, ID3D11DeviceContext1>)
			return set.m_immediate.Get();
		else if constexpr (std::is_base_of_v<t, ID3D11Device1>)
			return set.m_device.Get();
		else if constexpr (std::is_base_of_v<t, IDXGIFactory5>)
			return set.m_factory.Get();
		else
			return set.m_chain.Get();
	}

	template <typename t>
	static t dummy() {
		static std::remove_cv_t<std::remove_reference_t<t>> value{};
		return value;
	}

	// null arguments: a call that got through would fail or crash, which is no finding either
	template <typename t, typename result, typename... args>
	static void call(result (STDMETHODCALLTYPE t::*method)(args...)) {
		auto set = make_set(std::is_base_of_v<t, IDXGISwapChain3>);
		auto* object = pick<t>(set);
		c_scope scope("guard", rules::hosted);
		(object->*method)(dummy<args>()...);
		stop("guard did not fire");
	}

	template <typename fn>
	static void call_free(fn run) {
		c_scope scope("guard", rules::hosted);
		run();
		stop("guard did not fire");
	}

#define INTERFACE(type, base)
#define OBSERVE(type, method)
#define FORBID(type, method) \
	static const s_registration type##_##method{ "guard_" #type "_" #method, [] { start("guard_" #type "_" #method); call(&type::method); } };
#include "methods.inl"
#undef FORBID

#define FORBID_FREE(name, ...) \
	static const s_registration guard_##name{ "guard_free_" #name, [] { start("guard_free_" #name); call_free([] { __VA_ARGS__; }); } };
	FORBID_FREE(create_device, D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, nullptr, nullptr, nullptr))
	FORBID_FREE(create_device_and_chain, D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
		nullptr, nullptr, nullptr, nullptr, nullptr))
	FORBID_FREE(create_device12, D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(IUnknown), nullptr))
	FORBID_FREE(create_factory, CreateDXGIFactory(__uuidof(IDXGIFactory), nullptr))
	FORBID_FREE(create_factory1, CreateDXGIFactory1(__uuidof(IDXGIFactory), nullptr))
	FORBID_FREE(create_factory2, CreateDXGIFactory2(0, __uuidof(IDXGIFactory), nullptr))
	FORBID_FREE(create_composition, DCompositionCreateDevice(nullptr, __uuidof(IDCompositionDevice), nullptr))
	FORBID_FREE(create_composition2, DCompositionCreateDevice2(nullptr, __uuidof(IDCompositionDevice), nullptr))
	FORBID_FREE(register_class, RegisterClassExW(nullptr))
	FORBID_FREE(create_window, CreateWindowExW(0, nullptr, nullptr, 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr))
	FORBID_FREE(destroy_window, DestroyWindow(nullptr))
	FORBID_FREE(show_window, ShowWindow(nullptr, SW_HIDE))
	FORBID_FREE(set_cursor, SetCursor(nullptr))
	FORBID_FREE(set_window_long, SetWindowLongPtrW(nullptr, GWLP_WNDPROC, 0))
	FORBID_FREE(set_window_long_a, SetWindowLongPtrA(nullptr, GWLP_WNDPROC, 0))
	FORBID_FREE(create_event, CreateEventW(nullptr, FALSE, FALSE, nullptr))
	FORBID_FREE(create_thread, CreateThread(nullptr, 0, nullptr, nullptr, 0, nullptr))
	FORBID_FREE(wait, WaitForSingleObject(nullptr, 0))
	FORBID_FREE(sleep, Sleep(0))

	// a newer interface could submit or flush through a method that no hook knows
	static void query_unobserved() {
		auto set = make_set(false);
		c_scope scope("guard", rules::hosted);
		ComPtr<ID3D11DeviceContext3> context;
		set.m_immediate.As(&context);
		stop("guard did not fire");
	}
	static const s_registration unobserved{ "guard_unobserved_interface", [] { start("guard_unobserved_interface"); query_unobserved(); } };

	// what slice C has to do is allowed: read state, create resources, upload, bind, draw, restore. nothing may fire
	static void allowed() {
		auto set = make_set(false);
		{
			c_scope scope("allowed", rules::hosted);
			ComPtr<ID3D11Device> device;
			ComPtr<ID3D11DeviceContext1> context;
			set.m_immediate->GetDevice(&device);
			checked(set.m_immediate.As(&context), "ID3D11DeviceContext1");
			D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
			checked(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)), "options");
			ComPtr<ID3D11Buffer> buffer, bound;
			const D3D11_BUFFER_DESC desc{ 64, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE };
			checked(device->CreateBuffer(&desc, nullptr, &buffer), "buffer");
			D3D11_MAPPED_SUBRESOURCE mapped{};
			checked(context->Map(buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "Map");
			context->Unmap(buffer.Get(), 0);
			ComPtr<ID3D11VertexShader> shader;
			ComPtr<ID3D11ClassInstance> instances[2];
			UINT count = 2;
			context->VSGetShader(&shader, instances[0].GetAddressOf(), &count);
			UINT first = 0, constants = 0;
			context->VSGetConstantBuffers1(0, 1, &bound, &first, &constants);
			context->VSSetConstantBuffers(0, 1, buffer.GetAddressOf());
			ID3D11RenderTargetView* targets[8]{};
			ComPtr<ID3D11DepthStencilView> depth;
			context->OMGetRenderTargets(8, targets, &depth);
			context->VSSetConstantBuffers1(0, 1, bound.GetAddressOf(), nullptr, nullptr);
		}
		messages(set.m_device.Get());
	}
	static const s_registration rules_allowed{ "rules_allowed", [] { start("rules_allowed"); allowed(); finish(); } };
}
