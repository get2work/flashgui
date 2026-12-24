#pragma once
#include "test.h"
#include <flashgui.h>
#include <flashgui/ui.h>
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"

#include <cmath>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

// a real renderer without a gpu, a real input and a ui. tests push events, run frames, and look at results and draws
namespace fgui::tests {
	class c_ui_backend final : public c_backend {
	public:
		void begin_frame() override {}
		void submit(const s_draw_list& list) override {
			if (m_keep)
				m_list = list;
		}
		void end_frame() override {}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return m_next_texture++; }
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return m_width; }
		uint32_t get_height() const override { return m_height; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

		void skip(bool skipped) { m_stopped = skipped; } // the renderer treats a stopped context like a resize

		s_draw_list m_list;
		uint32_t m_width = 800, m_height = 600;
		bool m_keep = true;

	private:
		texture_handle m_next_texture = 2;
	};

	class c_ui_fixture {
	public:
		explicit c_ui_fixture(float scale = 1.f, const s_ui_config& config = {}) : m_ui(config), m_scale(scale) {
			auto backend = std::make_unique<c_ui_backend>();
			m_backend = backend.get();
			m_renderer = s_backend_access::make_renderer(std::move(backend), m_input, {});
			m_renderer->initialize();
			FGUI_CHECK(m_renderer->set_dpi_scale(scale));
			m_backend->m_width = static_cast<uint32_t>(800 * scale);
			m_backend->m_height = static_cast<uint32_t>(600 * scale);

			auto style = m_ui.style();
			style.m_painter = [](c_ui_context& ui, const s_ui_paint& paint, void* user) {
				auto& self = *static_cast<c_ui_fixture*>(user);
				if (self.m_log)
					self.m_parts.push_back(paint);
				ui.paint_default(paint);
			};
			style.m_painter_user = this;
			m_ui.set_style(style);
		}

		~c_ui_fixture() { m_renderer->abandon_frame(); }

		// as if the window came to another monitor, between two frames
		void set_scale(float scale) {
			FGUI_CHECK(m_renderer->set_dpi_scale(scale));
			m_backend->m_width = static_cast<uint32_t>(800 * scale);
			m_backend->m_height = static_cast<uint32_t>(600 * scale);
			m_scale = scale;
		}

		void begin() {
			m_parts.clear();
			m_renderer->begin_frame();
			m_ui.begin_frame(*m_renderer, m_elapsed);
		}

		void end() {
			m_ui.end_frame();
			m_renderer->end_frame();
		}

		template <typename fn>
		void frame(fn&& draw) {
			begin();
			draw();
			end();
		}

		// containers know their height after one frame, what they contain after another
		template <typename fn>
		void settle(fn&& draw) {
			for (int i = 0; i < 4; ++i)
				frame(draw);
			FGUI_CHECK(m_ui.stats().m_problem_count == 0);
		}

		// the application is there, the ui is not called
		void frame_without_ui() {
			m_renderer->begin_frame();
			m_renderer->end_frame();
		}

		// parts in the order in which they were painted in the last frame
		const s_ui_paint& part(ui_part which, size_t index = 0, int line = __builtin_LINE()) const {
			for (const auto& paint : m_parts)
				if (paint.m_part == which && !index--)
					return paint;
			tests::check(false, "a part that was painted", "the caller", line);
			return m_parts.front();
		}
		size_t count(ui_part which) const {
			size_t result = 0;
			for (const auto& paint : m_parts)
				result += paint.m_part == which;
			return result;
		}
		s_pointf middle(ui_part which, size_t index = 0, int line = __builtin_LINE()) const { return middle(part(which, index, line).m_bounds); }
		static s_pointf middle(const s_rectf& r) { return { (r.m_left + r.m_right) * 0.5f, (r.m_top + r.m_bottom) * 0.5f }; }

		// events, positions in logical units
		void move(s_pointf to) { push(input_event_type::mouse_move, to); }
		void down(s_pointf at, uint8_t button = 0) { push(input_event_type::mouse_down, at, button); }
		void up(s_pointf at, uint8_t button = 0) { push(input_event_type::mouse_up, at, button); }
		void click(s_pointf at) {
			move(at);
			down(at);
			up(at);
		}
		void wheel(s_pointf at, float notches) {
			s_input_event event = make(input_event_type::wheel, at);
			event.m_wheel = vec2f(0.f, notches);
			m_input.push(event);
		}
		void key_down(uint8_t key, uint8_t modifiers = 0, bool repeat = false) { key_event(input_event_type::key_down, key, modifiers, repeat); }
		void key_up(uint8_t key, uint8_t modifiers = 0) { key_event(input_event_type::key_up, key, modifiers, false); }
		void key(uint8_t key, uint8_t modifiers = 0) {
			key_down(key, modifiers);
			key_up(key, modifiers);
		}

		// how many instances are drawn before the first one with these pixel bounds
		size_t drawn_before(const s_rectf& bounds) const {
			const auto pixel = [this](float v) { return std::floor(v * m_scale + 0.5f + 1.f / 256.f); }; // ties like the painter
			const float left = pixel(bounds.m_left), top = pixel(bounds.m_top);
			const float width = pixel(bounds.m_right) - left, height = pixel(bounds.m_bottom) - top;
			size_t before = 0;
			for (const auto& cmd : m_backend->m_list.cmds)
				for (uint32_t i = 0; i < cmd.instance_count; ++i, ++before) {
					const auto& shape = m_backend->m_list.instances[cmd.first_instance + i];
					if (shape.pos.x == left && shape.pos.y == top && shape.size.x == width && shape.size.y == height)
						return before;
				}
			FGUI_CHECK(!"nothing was drawn there");
			return before;
		}

		c_input m_input;
		c_ui_backend* m_backend = nullptr;
		std::unique_ptr<c_renderer> m_renderer;
		c_ui_context m_ui;
		std::vector<s_ui_paint> m_parts;
		bool m_log = true;
		float m_elapsed = 1.f / 60.f;

	private:
		s_input_event make(input_event_type type, s_pointf at) const {
			s_input_event event;
			event.m_type = type;
			event.m_position = vec2i(static_cast<int>(std::lround(at.m_x * m_scale)), static_cast<int>(std::lround(at.m_y * m_scale)));
			event.m_has_position = true;
			return event;
		}
		void push(input_event_type type, s_pointf at, uint8_t button = 0) {
			auto event = make(type, at);
			event.m_button = button;
			m_input.push(event);
		}
		void key_event(input_event_type type, uint8_t key, uint8_t modifiers, bool repeat) {
			s_input_event event;
			event.m_type = type;
			event.m_key = key;
			event.m_modifiers = modifiers;
			event.m_repeat = repeat;
			m_input.push(event);
		}

		float m_scale;
	};

	// what a control reported over several frames
	struct s_ui_trace {
		int m_changed = 0, m_committed = 0, m_cancelled = 0, m_activated = 0;

		void add(const s_ui_result& result) {
			m_changed += result.m_changed;
			m_committed += result.m_committed;
			m_cancelled += result.m_cancelled;
			m_activated += result.m_activated;
		}
		bool is(int changed, int committed, int cancelled, int activated = 0) const {
			return m_changed == changed && m_committed == committed && m_cancelled == cancelled && m_activated == activated;
		}
	};
}
