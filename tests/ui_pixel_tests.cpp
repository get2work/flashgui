#include "hosted_dx12_cases.h"
#include <flashgui/ui.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr UINT stage_width = 480, stage_height = 560; // logical

	struct s_frame {
		std::string m_name;
		UINT m_width = 0, m_height = 0;
		pixels m_pixels;
	};

	// set FGUI_UI_CAPTURE to a folder to look at the frames
	void capture(const char* api, const s_frame& frame) {
		size_t size = 0;
		char folder[MAX_PATH]{};
		if (getenv_s(&size, folder, "FGUI_UI_CAPTURE") || !size)
			return;
		std::ofstream file(std::string(folder) + "/" + api + "_" + frame.m_name + ".ppm", std::ios::binary);
		file << "P6\n" << frame.m_width << ' ' << frame.m_height << "\n255\n";
		for (const auto& pixel : frame.m_pixels)
			file.write(reinterpret_cast<const char*>(pixel.data()), 3);
	}

	// draws one ui frame into a target of the given size and returns what the gpu made of it
	using show_frame = std::function<pixels(const std::function<void()>& draw)>;

	class c_scene {
	public:
		c_scene(c_context& context, float scale, show_frame show) : m_context(context), m_scale(scale), m_show(std::move(show)) {
			FGUI_CHECK(renderer().set_dpi_scale(scale));
			auto style = m_ui.style();
			style.m_painter = [](c_ui_context& ui, const s_ui_paint& paint, void* user) {
				static_cast<c_scene*>(user)->m_parts.push_back(paint);
				ui.paint_default(paint);
			};
			style.m_painter_user = this;
			m_ui.set_style(style);
		}

		c_renderer& renderer() const { return *m_context.get_renderer(); }

		// long enough for every transition
		const s_frame& frame(const char* name, const std::function<void()>& draw) {
			s_frame result{ name, UINT(stage_width * m_scale), UINT(stage_height * m_scale) };
			// what begins in the first one is at its end in the second
			for (int i = 0; i < 2; ++i)
				result.m_pixels = m_show([&] {
					m_parts.clear();
					m_ui.begin_frame(renderer(), 1.f);
					draw();
					m_ui.end_frame();
				});
			FGUI_CHECK(result.m_pixels.size() == size_t(result.m_width) * result.m_height && !m_ui.stats().m_problem_count);
			m_frames.push_back(std::move(result));
			return m_frames.back();
		}

		s_rectf part(ui_part which, size_t index = 0) const {
			for (const auto& paint : m_parts)
				if (paint.m_part == which && !index--)
					return paint.m_bounds;
			FGUI_CHECK(!"no such part");
			return {};
		}

		int pixel(float v) const { return static_cast<int>(std::floor(v * m_scale + 0.5f + 1.f / 256.f)); }
		void push(input_event_type type, s_pointf at, uint8_t key = 0) const {
			s_input_event event;
			event.m_type = type;
			event.m_position = vec2i(pixel(at.m_x), pixel(at.m_y));
			event.m_has_position = key == 0;
			event.m_key = key;
			m_context.get_input().push(event);
		}

		// target pixels from the snapped top left corner of a part
		void check(const s_frame& frame, const char* what, const s_rectf& from, int x, int y, ui_color role) const { check(frame, what, from, x, y, m_ui.color(role)); }
		void check(const s_frame& frame, const char* what, const s_rectf& from, int x, int y, const s_color& color) const {
			const auto& actual = frame.m_pixels.at(size_t(pixel(from.m_top) + y) * frame.m_width + size_t(pixel(from.m_left) + x));
			const float expected[] = { color.m_r, color.m_g, color.m_b, color.m_a };
			int worst = 0;
			for (int c = 0; c < 4; ++c)
				worst = std::max(worst, std::abs(actual[c] - static_cast<int>(std::lround(expected[c] * 255.f))));
			if (worst > 1)
				std::printf("%s, %s at (%d,%d): [%d,%d,%d,%d] instead of [%g,%g,%g,%g]\n", frame.m_name.c_str(), what, x, y, actual[0], actual[1], actual[2], actual[3],
					expected[0] * 255, expected[1] * 255, expected[2] * 255, expected[3] * 255);
			FGUI_CHECK(worst <= 1);
		}

		c_context& m_context;
		float m_scale;
		show_frame m_show;
		c_ui_context m_ui;
		std::vector<s_ui_paint> m_parts;
		std::vector<s_frame> m_frames;
	};

	s_pointf middle(const s_rectf& r) { return { (r.m_left + r.m_right) * 0.5f, (r.m_top + r.m_bottom) * 0.5f }; }
	constexpr s_pointf outside(470.f, 550.f);

	// the first panel of the design, a disabled part and what one control looks like in each state
	void panel_states(c_scene& scene) {
		auto& ui = scene.m_ui;
		bool animate = true, contrast = false, open = true;
		ui_check shapes = ui_check::mixed;
		float opacity = 75.f, locked_value = 30.f;
		auto placement = s_rectf::from_edges(20.f, 20.f, 440.f, 540.f);
		const auto draw = [&] {
			s_ui_window_desc desc;
			desc.m_placement = &placement;
			desc.m_open = &open;
			if (auto opened = ui.window("settings", "Settings", desc)) {
				if (auto group = ui.group("interface", "Interface")) {
					ui.label("Applies at once", { ui_color::text_muted });
					ui.checkbox("animate", "Animate state changes", animate);
					ui.checkbox("contrast", "Follow system contrast", contrast);
					ui.checkbox("shapes", "Shapes", shapes);
					ui.slider("opacity", "Panel opacity", opacity, { 0.f, 100.f, 1.f, " %" });
					s_ui_button_desc primary;
					primary.m_primary = true;
					ui.button("apply", "Apply", primary);
					ui.button("reset", "Reset");
				}
				if (auto group = ui.group("locked", "Locked")) {
					auto off = ui.disabled(true, "Only in the full version");
					ui.checkbox("sync", "Synchronize", animate);
					ui.slider("rate", "Rate", locked_value, { 0.f, 60.f, 1.f, " Hz" });
					ui.button("send", "Send");
				}
			}
		};
		const int border = scene.m_scale == 1.f ? 1 : 2;

		scene.push(input_event_type::mouse_move, outside);
		for (int i = 0; i < 3; ++i)
			scene.frame("settling", draw);
		scene.m_frames.clear();
		const auto rest = scene.frame("rest", draw);
		FGUI_CHECK(ui.output().m_redraw_after < 0.f);
		const auto whole = scene.part(ui_part::window), group = scene.part(ui_part::group);
		const auto button = scene.part(ui_part::button, 1), track = scene.part(ui_part::track), blade = scene.part(ui_part::blade);
		const auto checked = scene.part(ui_part::check, 0), unchecked = scene.part(ui_part::check, 1), mixed = scene.part(ui_part::check, 2);
		const int width = scene.pixel(button.m_right) - scene.pixel(button.m_left), half = width / 2;
		const int box = scene.pixel(checked.m_right) - scene.pixel(checked.m_left);
		scene.check(rest, "nothing", s_rectf::from_edges(0, 0, 1, 1), 2, 2, s_color::from_rgba8(background[0], background[1], background[2], background[3]));
		scene.check(rest, "window rim", whole, half, 0, ui_color::border_strong);
		scene.check(rest, "title bar", whole, half, border, ui_color::surface_chrome);
		scene.check(rest, "window", whole, border + 3, scene.pixel(60.f), ui_color::surface_window);
		scene.check(rest, "group rim", group, 0, scene.pixel(60.f), ui_color::border_subtle);
		scene.check(rest, "group", group, border + 3, scene.pixel(60.f), ui_color::surface_panel);
		scene.check(rest, "button rim", button, half, 0, ui_color::border_button);
		scene.check(rest, "empty box rim", unchecked, box / 2, 0, ui_color::border_check);
		scene.check(rest, "empty box", unchecked, box / 2, box / 2, ui_color::surface_inset);
		scene.check(rest, "box rim", checked, box / 2, 0, ui_color::accent);
		scene.check(rest, "mixed mark", mixed, box / 2, box / 2, ui_color::accent);
		scene.check(rest, "track rim", track, scene.pixel(8.f), 0, ui_color::border_strong);
		scene.check(rest, "empty track", track, scene.pixel(track.m_right) - scene.pixel(track.m_left) - scene.pixel(8.f), scene.pixel(5.f), ui_color::surface_edit);
		scene.check(rest, "blade", blade, scene.pixel(3.f), scene.pixel(8.f), ui_color::blade);
		scene.check(rest, "disabled button rim", scene.part(ui_part::button, 2), half, 0, ui_color::border_subtle);

		scene.push(input_event_type::mouse_move, middle(button));
		const auto hover = scene.frame("hover", draw);
		scene.check(hover, "button rim", button, half, 0, ui_color::border_strong);
		scene.push(input_event_type::mouse_down, middle(button));
		const auto press = scene.frame("press", draw);
		scene.check(press, "button", button, border + 4, scene.pixel(12.f), ui_color::surface_control_down);
		scene.push(input_event_type::mouse_up, middle(button));
		scene.push(input_event_type::mouse_move, outside);
		scene.push(input_event_type::key_down, {}, VK_TAB);
		scene.push(input_event_type::key_up, {}, VK_TAB);
		const auto next = scene.frame("focus_group", draw); // the only control after the button
		scene.check(next, "ring", scene.part(ui_part::group, 1), half, -1, ui_color::focus_ring);
		for (int i = 0; i < 2; ++i) {
			scene.push(input_event_type::key_down, {}, VK_TAB);
			scene.push(input_event_type::key_up, {}, VK_TAB);
		}
		for (int i = 0; i < 4; ++i) { // around, past the close button
			scene.push(input_event_type::key_down, {}, VK_TAB);
			scene.push(input_event_type::key_up, {}, VK_TAB);
		}
		const auto focus = scene.frame("focus_slider", draw);
		scene.check(focus, "slider ring", blade, 0, -1, ui_color::focus_ring);
		scene.push(input_event_type::mouse_down, middle(blade));
		scene.push(input_event_type::mouse_move, { track.m_left + 30.f, middle(track).m_y });
		const auto drag = scene.frame("drag", draw);
		FGUI_CHECK(opacity < 25.f);
		scene.check(drag, "track where the blade was", track, scene.pixel(middle(blade).m_x) - scene.pixel(track.m_left), scene.pixel(5.f), ui_color::surface_edit);
		scene.push(input_event_type::mouse_up, { track.m_left + 30.f, middle(track).m_y });
		scene.push(input_event_type::mouse_move, outside);
		scene.frame("after", draw);
	}

	// called in the order back, front, but the first one was pressed last
	void overlapping_windows(c_scene& scene) {
		auto& ui = scene.m_ui;
		auto under = s_rectf::from_edges(40.f, 40.f, 300.f, 260.f), over = s_rectf::from_edges(120.f, 90.f, 400.f, 330.f);
		const s_color red_body{ 0.5f, 0.f, 0.f }, blue_body{ 0.f, 0.f, 0.5f };
		const auto draw = [&] {
			s_ui_window_desc desc;
			desc.m_placement = &under;
			{
				auto color = ui.override_color(ui_color::surface_window, red_body);
				if (auto opened = ui.window("first", "First", desc))
					ui.button("a", "A");
			}
			desc.m_placement = &over;
			auto color = ui.override_color(ui_color::surface_window, blue_body);
			if (auto opened = ui.window("second", "Second", desc))
				ui.button("b", "B");
		};
		scene.push(input_event_type::mouse_move, outside);
		for (int i = 0; i < 3; ++i)
			scene.frame("settling", draw);
		const auto common = s_rectf::from_edges(200.f, 200.f, 201.f, 201.f);
		const auto before = scene.frame("second_in_front", draw);
		scene.check(before, "common part", common, 0, 0, blue_body);
		// rounded quads in layers: outside of the upper window's corner the lower one is seen
		scene.check(before, "rounded corner", over, 0, 0, red_body);
		scene.push(input_event_type::mouse_down, { 60.f, 200.f });
		const auto after = scene.frame("first_in_front", draw);
		scene.check(after, "common part", common, 0, 0, red_body);
		scene.push(input_event_type::mouse_up, { 60.f, 200.f });
		scene.check(after, "second alone", s_rectf::from_edges(350.f, 300.f, 351.f, 301.f), 0, 0, blue_body);
		// nothing of the title and button of the covered window shines through
		const int left = scene.pixel(121.f), right = scene.pixel(290.f), top = scene.pixel(150.f), bottom = scene.pixel(250.f);
		for (int y = top; y < bottom; ++y)
			for (int x = left; x < right; ++x)
				FGUI_CHECK(after.m_pixels[size_t(y) * after.m_width + x] == after.m_pixels[size_t(top) * after.m_width + left]);
	}

	std::vector<s_frame> run_scenes(c_context& context, const char* api, const std::function<show_frame(UINT, UINT)>& make_stage) {
		std::vector<s_frame> all;
		for (const float scale : { 1.f, 1.5f })
			for (const auto play : { panel_states, overlapping_windows }) {
				c_scene scene(context, scale, make_stage(UINT(stage_width * scale), UINT(stage_height * scale)));
				play(scene);
				for (auto& frame : scene.m_frames) {
					frame.m_name += scale == 1.f ? "_100" : "_150";
					capture(api, frame);
					all.push_back(std::move(frame));
				}
			}
		return all;
	}

	std::vector<s_frame> run_dx11(c_dx11_host& host, const char* api) {
		c_context context;
		FGUI_RESULT(initialize_hosted(context, host.config()), ok);
		auto frames = run_scenes(context, api, [&](UINT width, UINT height) -> show_frame {
			return [&, target = host.make_target(width, height)](const std::function<void()>& draw) {
				host.clear(target, background);
				FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
				draw();
				FGUI_RESULT(end_frame_hosted(context), ok);
				return host.read(target);
			};
		});
		FGUI_RESULT(shutdown_hosted(context), ok);
		return frames;
	}

	pixels show_dx12(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target, const std::function<void()>& draw) {
		auto recording = host.record();
		host.clear(recording, target, background);
		FGUI_CHECK(ui.begin(recording, target));
		draw();
		const auto result = ui.end();
		FGUI_CHECK(result && !result.m_missing_draws && !result.m_dropped_instances);
		host.capture(recording, target);
		UINT64 value = 0;
		try {
			value = host.submit(recording);
			FGUI_CHECK(value && value != UINT64_MAX);
			host.open();
			host.wait(value);
			const c_host_scope scope;
			const auto completed = host.fence()->GetCompletedValue();
			FGUI_CHECK(completed == value);
			FGUI_CHECK(host.device()->GetDeviceRemovedReason() == S_OK);
		} catch (...) {
			std::fprintf(stderr, "hosted DX12 submission completion unproven\n");
			std::fflush(stderr);
			std::_Exit(1);
		}
		FGUI_CHECK(ui.submitted(ui.frame(), value));
		host.check();
		return host.read(recording);
	}
}

FGUI_TEST(ui_pixels_dx11) {
	if (!owned_worker("ui_pixels_dx11"))
		return;
	c_dx11_host host;
	run_dx11(host, "dx11");
	host.finish();
}

// the same checks, and the same pixels as DX11
FGUI_DX12_TEST(ui_pixels_dx12) {
	c_dx12_host host;
	c_dx12_ui hosted(host);
	hosted.start();
	hosted.loose();
	const auto frames = run_scenes(hosted.context(), "dx12", [&](UINT width, UINT height) -> show_frame {
		return [&, target = host.make_target(width, height)](const std::function<void()>& draw) { return show_dx12(host, hosted, target, draw); };
	});
	host.check();
	FGUI_CHECK(hosted.shutdown());
	finish(host);

	std::vector<s_frame> reference;
	{
		const c_host_scope scope;
		c_dx11_host other;
		reference = run_dx11(other, "dx11_reference");
		other.finish();
	}
	FGUI_CHECK(frames.size() == reference.size());
	int worst = 0;
	for (size_t i = 0; i < frames.size(); ++i) {
		FGUI_CHECK(frames[i].m_pixels.size() == reference[i].m_pixels.size());
		for (size_t p = 0; p < frames[i].m_pixels.size(); ++p)
			for (int c = 0; c < 4; ++c)
				worst = std::max(worst, std::abs(frames[i].m_pixels[p][c] - reference[i].m_pixels[p][c]));
	}
	std::printf("%zu frames, worst difference between the backends %d of 255\n", frames.size(), worst);
	FGUI_CHECK(worst <= 1);
}
