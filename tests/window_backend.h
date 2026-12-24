#pragma once
#include "test.h"
#include <flashgui.h>
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"

#include <imm.h>
#include <functional>
#include <memory>

#pragma comment(lib, "imm32.lib")

namespace fgui::tests {
	// no graphics device. it says what c_renderer told it, and pretends to present
	class c_shown_backend final : public c_backend {
	public:
		void begin_frame() override {
			m_frame_result = {};
			m_saw_resize = m_window_resized;
			m_saw_paced = m_paced;
			if (m_on_begin)
				m_on_begin();
		}
		void submit(const s_draw_list&) override {}
		void end_frame() override {
			if (m_presents)
				m_frame_result.m_present = frame_present::presented;
			if (m_on_end)
				m_on_end();
		}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return m_next_texture++; }
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return 800; }
		uint32_t get_height() const override { return 600; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

		void skip(bool skipped) { m_stopped = skipped; }
		void fail_resize() { m_resize_retry.failed(1, 1, GetTickCount64()); }

		std::function<void()> m_on_begin, m_on_end; // stand for a message that windows delivers inside ResizeBuffers or Present
		bool m_presents = true;
		bool m_saw_resize = false, m_saw_paced = false; // of the last frame

	private:
		texture_handle m_next_texture = 2;
	};

	inline c_shown_backend& shown_backend(const c_context& context) {
		auto* const backend = dynamic_cast<c_shown_backend*>(s_backend_access::get(context.get_renderer()));
		FGUI_CHECK(backend);
		return *backend;
	}

	// windows waits 2 s for its text service, which a private desktop lacks, on nearly every activation. before the first window of
	// the thread, later it does nothing
	inline void disable_text_service() { ImmDisableIME(0); }

	/*
	* @param desc - null for the fixed window of initialize(buffer_count).
	* @param hwnd - null to create a window, else that of a host.
	*/
	inline bool start_shown(c_context& context, const s_window_desc* desc, HWND hwnd = nullptr) {
		if (!hwnd)
			disable_text_service();
		return s_backend_access::start_window(context, desc, hwnd, [](c_window&) -> std::unique_ptr<c_backend> {
			auto backend = std::make_unique<c_shown_backend>();
			backend->set_mode(render_mode::standalone);
			return backend;
		});
	}
}
