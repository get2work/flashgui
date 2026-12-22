#pragma once
#include "gpu_fixture.h"
#include <d3d11_1.h>
#include <flashgui_dx11.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fgui::tests {
	struct s_host_target {
		ComPtr<ID3D11Texture2D> m_texture;
		ComPtr<ID3D11RenderTargetView> m_view;
		UINT m_width = 0;
		UINT m_height = 0;
		UINT m_subresource = 0;

		s_hosted_dx11_frame frame() const {
			s_hosted_dx11_frame frame;
			frame.m_target = m_view.Get();
			frame.m_width = m_width;
			frame.m_height = m_height;
			return frame;
		}
	};

	// what is bound to a context, as bytes per category of docs/hosted_rendering_design.md, 8.2. holds no references, so it
	// does not disturb the counts
	class c_dx11_state {
	public:
		explicit c_dx11_state(ID3D11DeviceContext* context);

		// prints the name of every category that differs
		bool matches(const c_dx11_state& expected, const char* label) const;

	private:
		template <typename t>
		void add(const std::string& name, const t& value);

		std::vector<std::pair<std::string, std::string>> m_rows;
	};

	// how the ui's target is bound when the ui is drawn
	enum class target_use {
		output, // render target 0 of the host, nothing else can refer to it
		input,  // shader resource of all six stages
		written // unordered access view of the compute stage
	};

	/*
	* @brief An ordinary application with its own device, immediate context, targets, window, presentation, shaders and state.
	* It knows flashgui only through config() and s_host_target::frame().
	*/
	class c_dx11_host {
	public:
		explicit c_dx11_host(D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1, D3D_DRIVER_TYPE driver = D3D_DRIVER_TYPE_WARP, UINT flags = 0);
		~c_dx11_host();
		c_dx11_host(const c_dx11_host&) = delete;
		c_dx11_host& operator=(const c_dx11_host&) = delete;

		ID3D11Device* device() const { return m_device.Get(); }
		ID3D11DeviceContext* context() const { return m_context.Get(); }
		s_hosted_dx11_config config() const;

		s_host_target make_target(UINT width, UINT height, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1);
		ComPtr<ID3D11Texture2D> make_texture(const D3D11_TEXTURE2D_DESC& desc);
		ComPtr<ID3D11RenderTargetView> make_view(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC& desc);

		// on a hidden window. the swapchain can only be resized while nobody refers to a buffer
		void make_swapchain(UINT width, UINT height);
		void resize_swapchain(UINT width, UINT height, DXGI_FORMAT format);
		s_host_target back_buffer();
		void present();
		IDXGISwapChain3* swapchain() const { return m_swapchain.Get(); }

		void clear(const s_host_target& target, const rgba& color);
		std::vector<UINT> read_words(const s_host_target& target);
		pixels read(const s_host_target& target); // rgba8 and bgra8 only

		// a scene of the host. the second half relies on everything the first one has bound
		void draw_background(const s_host_target& target);
		void draw_foreground();
		static pixels scene(bool foreground, const std::function<void(pixels&)>& between = {}); // 96x64

		// sets every category of 8.2 to unusual values. rendering stays suppressed by a predicate until release_predicate
		void bind_everything(const s_host_target& target, target_use use, bool offsets = true);
		void release_predicate();
		void check_counters(); // the hidden ones of the bound unordered access views

		// streams single vertices to a buffer. only the first call binds anything
		void stream_vertex();
		void check_stream();

		std::vector<ULONG> references() const; // of everything the host has made, without device and context
		std::vector<std::string> live_objects(); // empty without a debug layer
		bool has_layer() const { return m_layer; }

		void check_messages(); // of the device's debug layer. warnings count as well
		void allow_locked_out() { m_locked_out = true; } // calls that the host's d3d10 context state refuses

		// releases everything and checks both debug queues. skips the case if a layer is missing
		void finish();

	private:
		void create_window();
		void create_stage_state(UINT stage, const char* source);
		ComPtr<ID3D11Buffer> make_buffer(UINT bytes, UINT bind, const void* data = nullptr, UINT stride = 0);
		ComPtr<ID3D11UnorderedAccessView> make_uav(UINT flags);
		ComPtr<ID3D11Buffer> make_staging(UINT bytes);
		template <typename t>
		const ComPtr<t>& keep(const ComPtr<t>& object);

		std::unique_ptr<HWND__, decltype(&DestroyWindow)> m_hwnd{ nullptr, DestroyWindow };
		ComPtr<IDXGIInfoQueue> m_debug;
		ComPtr<ID3D11Device> m_device;
		ComPtr<ID3D11DeviceContext> m_context;
		ComPtr<IDXGISwapChain3> m_swapchain;
		std::vector<ComPtr<IUnknown>> m_objects;
		std::vector<ComPtr<ID3D11UnorderedAccessView>> m_counters;
		ComPtr<ID3D11Buffer> m_stream;
		UINT m_streamed = 0;
		bool m_layer = false;
		bool m_locked_out = false;
	};

	// indices are fixed by the com abi. creation methods use at most eight integer or pointer arguments
	enum dx11_slot : UINT { create_buffer = 3, last_creation = 26, check_feature_support = 33, get_device_removed_reason = 39 };
	enum dx11_context_slot : UINT { map = 14, draw_indexed_instanced = 20, vs_set_constant_buffers1 = 119 };

	/*
	* @brief Replaces methods of one COM object while it lives, so a test can refuse native calls. Applies to every object with
	* the same vtable. The handler gets the native call and its arguments, the first is the object.
	*/
	class c_dx11_hook {
	public:
		using handler = std::function<HRESULT(const std::function<HRESULT()>& native, void* const* arguments)>;

		c_dx11_hook(IUnknown* object, const std::vector<UINT>& slots, handler action);
		~c_dx11_hook();
		c_dx11_hook(const c_dx11_hook&) = delete;
		c_dx11_hook& operator=(const c_dx11_hook&) = delete;

		// refuses one call, or every call from there on
		static handler refuse(UINT nth, HRESULT result, UINT& calls, bool all = false);

		HRESULT call(size_t index, void* const* arguments) const;

	private:
		struct s_entry {
			void** m_address;
			void* m_original;
			size_t m_index;
		};

		std::vector<s_entry> m_entries;
		handler m_action;
	};

	std::vector<UINT> creation_slots(); // every creating method of the device that flashgui could use
}
