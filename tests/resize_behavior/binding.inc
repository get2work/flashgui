struct s_pacer {
	int use() { return 0; }
	bool covered() { return false; }
	struct s_wait { UINT64 m_ns = 0, m_pace = 0; };
	s_wait begin(std::chrono::steady_clock::time_point) { return {}; }
	struct s_pacing { float m_minimized_fps = 0; };
	s_pacing pacing() { return {}; }
};
struct s_call_mark { explicit s_call_mark(int, bool* = nullptr) {} };
struct c_renderer {
	c_dx12_backend* m_backend;
	bool m_frame_open = false, m_skip_frame = false, m_resize_frame = false, m_ended = false;
	s_pacer pacer;
	s_pacer* m_pacer = &pacer;
	struct { void begin_frame() {} void end_frame() {} } m_input;
	float m_dpi_scale = 0, m_requested_scale = 1;
	float window_scale(HWND) { unexpected(); }
	UINT m_frame_count = 0;
	int m_fps = 0;
	std::chrono::steady_clock::time_point m_last_fps_update{};
	std::vector<int> m_draw_list, m_clip_stack, m_layer_runs, m_layers, m_transforms;
#ifndef FGUI_RESIZE_CANDIDATE
	bool m_scope_started = false, m_target_open = false;
	uint16_t m_target_texture = 0;
	c_backend::s_producer m_producer;
	void swap_target() noexcept { unexpected(); }
#endif
	c_window* target_window() const { return &m_backend->m_window; }
	void update_target_rect() {}
	void merge_layers() { unexpected(); }
	void destroy_released_textures() {}
	enum class drain { none, forgotten, abandoned, ended };
	drain m_drain = drain::none;
	void begin_frame();
	void abandon_frame();
	void finish_frame(drain);
	void release_resources();
	void create_resources();
};
#ifdef FGUI_RESIZE_CANDIDATE
#include "v2_renderer.inc"
#else
#include "renderer.inc"
#endif
struct c_observed_backend : c_dx12_backend {
	using c_dx12_backend::c_dx12_backend;
	void resize(uint32_t w, uint32_t h) override {
		++seen.m_raw_calls;
		seen.m_raw = {w, h};
		c_dx12_backend::resize(w, h);
	}
};
struct c_context {
	c_window window;
	s_custody_entry entry;
	IDXGISwapChain3 chain;
	c_observed_backend dx{window, entry, chain};
	c_renderer renderer{&dx};
	c_renderer* get_renderer() { return &renderer; }
};
struct s_backend_access {
	static c_backend* get(c_renderer* r) { return r->m_backend; }
	static s_pacer* pacer(c_renderer& r) { return r.m_pacer; }
};
struct s_context_binding {
	c_window* m_window;
	c_renderer* m_render;
	explicit s_context_binding(c_context& ctx) : m_window(&ctx.window), m_render(&ctx.renderer) {}
	c_backend* backend() { return s_backend_access::get(m_render); }
};
