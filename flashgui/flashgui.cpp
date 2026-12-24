#include "pch.h"
#include "include/flashgui_dx11.h"
#include "include/flashgui_dx12.h"
#include "dx11_backend.h"
#include "dx12_backend.h"
#include "dx12_custody.h"
#include "frame_pacer.h"
#include "resources.h"
#include "window_frame.h"

// link at the consumer, rather than merging two import libraries into flashgui.lib
#pragma comment(lib, "d3d11.lib")

namespace fgui {
	std::unique_ptr<c_window> window;
	std::unique_ptr<c_renderer> render;

	// one that has ended can leave a frame open. in doubt it still runs, also if another thread has its id by now
	static bool thread_runs(DWORD id) noexcept {
		const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
		if (!thread)
			return GetLastError() != ERROR_INVALID_PARAMETER;
		DWORD code = STILL_ACTIVE;
		const bool runs = GetProcessIdOfThread(thread) == GetCurrentProcessId() && (!GetExitCodeThread(thread, &code) || code == STILL_ACTIVE);
		CloseHandle(thread);
		return runs;
	}

	bool s_backend_access::refuses_shutdown(const c_renderer& renderer) noexcept {
		const auto use = pacer(renderer)->use().now();
		if (!use.any() || use.m_thread == GetCurrentThreadId() || !thread_runs(use.m_thread))
			return false;

		constexpr const char* refused = "[flashgui] shutdown refused: another thread draws with this context or waits for its next frame, nothing was freed. Join it first\n";
		OutputDebugStringA(refused);
		std::cerr << refused;
		return true;
	}

	void c_context::shutdown() noexcept {
		if (m_render && s_backend_access::refuses_shutdown(*m_render))
			return;

		// Present and ResizeBuffers deliver messages, their caller still needs all of this
		const auto use = m_render ? s_backend_access::pacer(*m_render)->use().now() : c_renderer_use::s_now{};
		m_shutdown_asked = use.m_calls && use.m_thread == GetCurrentThreadId();
		if (m_shutdown_asked) {
			OutputDebugStringA("[flashgui] shutdown inside a call of the renderer, the context ends with the next one\n");
			return;
		}
		m_render.reset();
		m_window.reset();
	}

	struct s_context_binding {
		c_input& m_input;
		std::unique_ptr<c_window>& m_window;
		std::unique_ptr<c_renderer>& m_render;
		s_context_config m_config;
		bool m_legacy;
		bool m_ending = false; // its shutdown waits for a call of the renderer to return

		s_context_binding() : m_input(input), m_window(window), m_render(render), m_config{}, m_legacy(true) {}
		explicit s_context_binding(c_context& context) : m_input(context.m_input), m_window(context.m_window),
			m_render(context.m_render), m_config(context.m_config), m_legacy(false) {}

		// for a new initialization, which first completes a shutdown that was asked for
		static s_context_binding fresh(c_context& context) {
			if (context.m_shutdown_asked)
				context.shutdown();
			s_context_binding binding(context);
			binding.m_ending = context.m_shutdown_asked;
			return binding;
		}

		c_backend* backend() const noexcept {
			return s_backend_access::get(m_render.get());
		}

		static bool shutdown_asked(const c_context& context) noexcept { return context.m_shutdown_asked; }

		bool valid_config() const {
			if (fgui::valid_config(m_config))
				return true;

			std::cerr << "[flashgui] Invalid context configuration" << std::endl;
			return false;
		}

		template <typename t_backend>
		bool active() const noexcept {
			const auto current = dynamic_cast<t_backend*>(backend());
			return m_window && current && !current->stopped();
		}

		static bool valid_desc(const s_window_desc* desc) {
			const char* const error = desc ? window_desc_error(*desc) : nullptr;
			if (error)
				std::cerr << "[flashgui] Invalid window description: " << error << std::endl;
			return !error;
		}

		// a constructed window takes the reservation over and outlives the backend
		std::unique_ptr<c_window> make_window(bool create_window, HWND hwnd, c_custody_guard& custody, const s_window_desc* desc) const {
			std::unique_ptr<c_window> target(new c_window(create_window, GetCurrentProcessId(), GetModuleHandleW(nullptr), hwnd, m_input, custody.get(), desc));
			custody.release();
			return target;
		}

		void publish(std::unique_ptr<c_window> target, std::unique_ptr<c_renderer> renderer) const noexcept {
			m_window = std::move(target);
			m_render = std::move(renderer);
			m_window->activate(m_legacy);
		}

		// a window of the library, once everything else is ready. showing it can run code that ends the context
		void start(const s_window_desc* desc) const {
			m_render->set_frame_pacing({});
			if (desc && desc->m_scale_with_dpi)
				m_render->use_window_dpi();
			if (desc)
				m_window->show_first();
			for (int i = 0; i < 2 && m_window; ++i)
				m_window->publish_state(false); // the second time without what the setup changed
		}
	};

	static bool validate_window(HWND hwnd) {
		if (IsWindow(hwnd))
			return true;

		std::cerr << "[flashgui] Initialization needs a valid window" << std::endl;
		return false;
	}

	template <typename t_backend, typename t_make_backend>
	static bool initialize_renderer(s_context_binding binding, bool create_window, HWND hwnd, t_make_backend make_backend, bool contained = false,
		const s_window_desc* desc = nullptr) {
		if (binding.m_render)
			return !binding.m_ending && binding.active<t_backend>();

		if (binding.m_window) {
			std::cerr << "[flashgui] Reset the previous window before initializing" << std::endl;
			return false;
		}

		if (!binding.valid_config() || !binding.valid_desc(desc))
			return false;

		c_monitor_dpi dpi(desc && desc->m_dpi == window_dpi::per_monitor);
		try {
			c_custody_guard custody;
			if (contained && !custody.reserve())
				return false;

			// outlives the window and the renderer, so that the unwinding of a failed setup gets what its uploads left
			const auto waits = contained ? c_wait_budget(custody.get()->m_budget, binding.m_config.m_wait_timeout_ms) : c_wait_budget();

			auto target = binding.make_window(create_window, hwnd, custody, desc);
			auto renderer = std::make_unique<c_renderer>(make_backend(*target), *target, binding.m_input, binding.m_config);
			renderer->initialize();
			if (!validate_window(target->handle))
				return false;

			// creating a window runs hooks and other windows' handlers, one of them can have initialized this binding
			if (binding.m_render || binding.m_window)
				return binding.active<t_backend>();
			binding.publish(std::move(target), std::move(renderer));
			if (!create_window)
				return true;
			binding.start(desc);
			if (!binding.active<t_backend>())
				return false;
			dpi.keep();
			return true;
		}
		catch (const std::exception& ex) {
			std::cerr << "[flashgui] Initialization failed: " << ex.what() << std::endl;
		}
		catch (...) {
			std::cerr << "[flashgui] Initialization failed with an unknown exception" << std::endl;
		}

		return false;
	}

	static bool initialize_dx12_renderer(s_context_binding binding, bool create_window, HWND hwnd, UINT buffer_count, bool per_pixel_alpha,
		const s_window_desc* desc = nullptr) {
		if (!create_window && !validate_window(hwnd))
			return false;

		return initialize_renderer<c_dx12_backend>(binding, create_window, hwnd, [&](c_window& target) {
			// only caller-HWND mode needs client size polling
			auto backend = std::make_unique<c_dx12_backend>(target, D3D_FEATURE_LEVEL_12_1, buffer_count, binding.m_config, s_backend_desc{ hwnd, per_pixel_alpha });
			backend->set_mode(create_window ? render_mode::standalone : render_mode::caller_window);
			backend->initialize();
			return backend;
		}, create_window, desc);
	}

	static bool initialize_external_dx12(s_context_binding binding, UINT buffer_count, IDXGISwapChain3* swapchain,
		ID3D12CommandQueue* cmd_queue, HWND hwnd) {
		if (!binding.valid_config())
			return false;

		if (!swapchain) {
			std::cerr << "[flashgui] External initialization needs a swapchain" << std::endl;
			return false;
		}

		if (!hwnd && FAILED(swapchain->GetHwnd(&hwnd)))
			hwnd = nullptr;
		if ((hwnd || !binding.m_legacy) && !validate_window(hwnd))
			return false;

		if (binding.m_render)
			return binding.active<c_dx12_backend>();

		if (!cmd_queue) {
			std::cerr << "[flashgui] External initialization needs the command queue of the swapchain" << std::endl;
			return false;
		}

		return initialize_renderer<c_dx12_backend>(binding, false, hwnd, [&](c_window& target) {
			auto backend = std::make_unique<c_dx12_backend>(target, D3D_FEATURE_LEVEL_12_1, buffer_count, binding.m_config);
			backend->set_mode(render_mode::external);
			backend->initialize(swapchain, cmd_queue);
			return backend;
		});
	}

	bool s_backend_access::start_window(c_context& context, const s_window_desc* desc, HWND hwnd, std::unique_ptr<c_backend> (*make)(c_window& target)) {
		return initialize_renderer<c_backend>(s_context_binding::fresh(context), !hwnd, hwnd, make, false, desc);
	}

	bool initialize(UINT buffer_count) {
		return initialize_dx12_renderer({}, true, nullptr, buffer_count, false);
	}

	bool initialize(c_context& context, UINT buffer_count) {
		return initialize_dx12_renderer(s_context_binding::fresh(context), true, nullptr, buffer_count, false);
	}

	bool initialize(const s_window_desc& desc, UINT buffer_count) {
		return initialize_dx12_renderer({}, true, nullptr, buffer_count, desc.m_transparent, &desc);
	}

	bool initialize(c_context& context, const s_window_desc& desc, UINT buffer_count) {
		return initialize_dx12_renderer(s_context_binding::fresh(context), true, nullptr, buffer_count, desc.m_transparent, &desc);
	}

	bool initialize(HWND hwnd, UINT buffer_count, bool per_pixel_alpha) {
		return initialize_dx12_renderer({}, false, hwnd, buffer_count, per_pixel_alpha);
	}

	bool initialize(c_context& context, HWND hwnd, UINT buffer_count, bool per_pixel_alpha) {
		return initialize_dx12_renderer(s_context_binding::fresh(context), false, hwnd, buffer_count, per_pixel_alpha);
	}

	bool initialize(UINT buffer_count, IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, HWND in_hwnd) {
		return initialize_external_dx12({}, buffer_count, swapchain, cmd_queue, in_hwnd);
	}

	bool initialize(c_context& context, UINT buffer_count, IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, HWND in_hwnd) {
		return initialize_external_dx12(s_context_binding::fresh(context), buffer_count, swapchain, cmd_queue, in_hwnd);
	}

	static bool initialize_dx11_renderer(s_context_binding binding, bool create_window, HWND hwnd, UINT buffer_count,
		bool per_pixel_alpha, IDXGISwapChain* swapchain = nullptr, const s_window_desc* desc = nullptr) {
		if (!create_window && !validate_window(hwnd))
			return false;

		return initialize_renderer<c_dx11_backend>(binding, create_window, hwnd, [&](c_window& target) {
			auto backend = std::make_unique<c_dx11_backend>();
			backend->set_mode(create_window ? render_mode::standalone : swapchain ? render_mode::external : render_mode::caller_window);
			backend->initialize(target.handle, buffer_count, per_pixel_alpha, swapchain);
			return backend;
		}, false, desc);
	}

	static bool initialize_external_dx11(s_context_binding binding, UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd) {
		if (!binding.valid_config())
			return false;

		if (!swapchain) {
			std::cerr << "[flashgui] External initialization needs a swapchain" << std::endl;
			return false;
		}

		if (!hwnd) {
			DXGI_SWAP_CHAIN_DESC desc{};
			if (SUCCEEDED(swapchain->GetDesc(&desc)))
				hwnd = desc.OutputWindow;
		}

		return initialize_dx11_renderer(binding, false, hwnd, buffer_count, false, swapchain);
	}

	bool initialize_dx11(UINT buffer_count) {
		return initialize_dx11_renderer({}, true, nullptr, buffer_count, false);
	}

	bool initialize_dx11(c_context& context, UINT buffer_count) {
		return initialize_dx11_renderer(s_context_binding::fresh(context), true, nullptr, buffer_count, false);
	}

	bool initialize_dx11(const s_window_desc& desc, UINT buffer_count) {
		return initialize_dx11_renderer({}, true, nullptr, buffer_count, desc.m_transparent, nullptr, &desc);
	}

	bool initialize_dx11(c_context& context, const s_window_desc& desc, UINT buffer_count) {
		return initialize_dx11_renderer(s_context_binding::fresh(context), true, nullptr, buffer_count, desc.m_transparent, nullptr, &desc);
	}

	bool initialize_dx11(HWND hwnd, UINT buffer_count, bool per_pixel_alpha) {
		return initialize_dx11_renderer({}, false, hwnd, buffer_count, per_pixel_alpha);
	}

	bool initialize_dx11(c_context& context, HWND hwnd, UINT buffer_count, bool per_pixel_alpha) {
		return initialize_dx11_renderer(s_context_binding::fresh(context), false, hwnd, buffer_count, per_pixel_alpha);
	}

	bool initialize_dx11(UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd) {
		return initialize_external_dx11({}, buffer_count, swapchain, hwnd);
	}

	bool initialize_dx11(c_context& context, UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd) {
		return initialize_external_dx11(s_context_binding::fresh(context), buffer_count, swapchain, hwnd);
	}

	void release_swapchain_buffers() {
		if (c_backend* backend = s_backend_access::get(render.get()))
			backend->release_resources();
	}

	void release_swapchain_buffers(c_context& context) {
		if (c_backend* backend = s_backend_access::get(context.get_renderer()))
			backend->release_resources();
	}

	static bool recreate_targets(s_context_binding binding) {
		c_backend* backend = binding.backend();
		if (!backend || backend->stopped())
			return false;

		const s_call_mark mark(s_backend_access::pacer(*binding.m_render)->use());

		// the size comes from the swapchain description, the host may have passed 0x0 to ResizeBuffers
		backend->resize(0, 0);

		// resize can itself discard a recording and stop the backend
		const bool ready = !backend->stopped() && !backend->is_device_lost() &&
			backend->get_width() != 0 && backend->get_height() != 0;

		// a library window keeps its own size as long as the buffers do not have it, the next try asks for that
		if (ready && binding.m_window && !backend->resize_failing())
			binding.m_window->set_size(backend->get_width(), backend->get_height());

		return ready;
	}

	bool recreate_swapchain_buffers() {
		return recreate_targets({});
	}

	bool recreate_swapchain_buffers(c_context& context) {
		return recreate_targets(s_context_binding(context));
	}

	bool is_window_alive() {
		return render && window && IsWindow(window->handle);
	}

	bool is_window_alive(const c_context& context) {
		return context.get_renderer() && context.get_window() && !s_context_binding::shutdown_asked(context) && IsWindow(context.get_window()->handle);
	}

	bool is_device_lost() {
		c_backend* backend = s_backend_access::get(render.get());
		return backend && backend->is_device_lost();
	}

	bool is_device_lost(const c_context& context) {
		c_backend* backend = s_backend_access::get(context.get_renderer());
		return backend && backend->is_device_lost();
	}

	static s_context_status status(c_renderer* renderer) noexcept {
		const c_backend* backend = s_backend_access::get(renderer);
		return backend ? backend->status() : s_context_status{};
	}

	s_context_status get_context_status() noexcept {
		return status(render.get());
	}

	s_context_status get_context_status(const c_context& context) noexcept {
		return status(context.get_renderer());
	}

	static bool recover(c_renderer* renderer) noexcept {
		c_backend* backend = s_backend_access::get(renderer);
		if (!backend || s_backend_access::frame_open(*renderer))
			return false;
		const s_call_mark mark(s_backend_access::pacer(*renderer)->use());
		return backend->recover();
	}

	bool try_recover() noexcept {
		return recover(render.get());
	}

	bool try_recover(c_context& context) noexcept {
		return recover(context.get_renderer());
	}

	render_mode get_render_mode() noexcept {
		const c_backend* backend = s_backend_access::get(render.get());
		return backend ? backend->mode() : render_mode::none;
	}

	render_mode get_render_mode(const c_context& context) noexcept {
		const c_backend* backend = s_backend_access::get(context.get_renderer());
		return backend ? backend->mode() : render_mode::none;
	}

	void set_vsync(bool enabled) {
		if (c_backend* backend = s_backend_access::get(render.get()))
			backend->set_vsync(enabled);
	}

	void set_vsync(c_context& context, bool enabled) {
		if (c_backend* backend = s_backend_access::get(context.get_renderer()))
			backend->set_vsync(enabled);
	}

	static bool set_max_fps(c_renderer* renderer, float fps) noexcept {
		if (!renderer)
			return false;
		auto pacing = renderer->frame_pacing();
		pacing.m_max_fps = fps;
		return renderer->set_frame_pacing(pacing);
	}

	bool set_max_fps(float fps) noexcept {
		return set_max_fps(render.get(), fps);
	}

	bool set_max_fps(c_context& context, float fps) noexcept {
		return set_max_fps(context.get_renderer(), fps);
	}

	void wait_for_frame(c_context* const* contexts, size_t count) noexcept {
		c_frame_pacer* first = nullptr;
		for (size_t i = 0; i < count; ++i) {
			const c_renderer* const renderer = contexts[i] ? contexts[i]->get_renderer() : nullptr;
			if (!renderer)
				continue;
			const auto& pacer = s_backend_access::pacer(*renderer);
			if (!first)
				first = pacer.get();
			first->gather(pacer);
		}
		if (first)
			first->wait_gathered(true);
	}

	void wait_for_frame(std::initializer_list<c_context*> contexts) noexcept {
		wait_for_frame(contexts.begin(), contexts.size());
	}

	void wait_for_frame() noexcept {
		if (!render)
			return;
		const auto& pacer = s_backend_access::pacer(*render);
		pacer->gather(pacer);
		pacer->wait_gathered(true);
	}
}
