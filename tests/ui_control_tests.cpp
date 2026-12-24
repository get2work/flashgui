#include "ui_fixture.h"
#include "../flashgui/ui_state.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

// where controls, texts and scrolled content end up. looked at through the painted parts and the recorded shapes
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr uint32_t text_quad = 5; // s_shape_instance::shape_type
	constexpr s_pointf nowhere(780.f, 590.f);
	constexpr s_ui_range percent(0.f, 100.f, 1.f, " %");

	bool near_to(double a, double b, double tolerance = 0.02) { return std::abs(a - b) <= tolerance; }

	struct s_panel {
		c_ui_fixture& m_fixture;
		s_rectf m_bounds = s_rectf::from_edges(20.f, 20.f, 440.f, 540.f);
		s_ui_window_desc m_desc{};

		template <typename fn>
		void operator()(fn&& content) {
			m_desc.m_placement = &m_bounds;
			if (auto opened = m_fixture.m_ui.window("w", "Window", m_desc))
				content();
		}
		// what a control gets, inside of rim and padding
		float left() const { return m_bounds.m_left + 13.f; }
		float right() const { return m_bounds.m_right - 13.f; }
	};

	// the text whose glyphs have their middle in bounds, in target pixels
	struct s_glyphs {
		std::vector<s_shape_instance> m_all;
		float m_left = 1e9f, m_top = 1e9f, m_right = -1e9f, m_bottom = -1e9f;

		s_glyphs(const c_ui_fixture& fixture, const s_rectf& bounds, float scale = 1.f) {
			for (const auto& shape : fixture.m_backend->m_list.instances) {
				const float x = shape.pos.x + shape.size.x * 0.5f, y = shape.pos.y + shape.size.y * 0.5f;
				if (shape.shape_type != text_quad || x < bounds.m_left * scale || x >= bounds.m_right * scale || y < bounds.m_top * scale || y >= bounds.m_bottom * scale)
					continue;
				m_all.push_back(shape);
				m_left = std::min(m_left, shape.pos.x);
				m_top = std::min(m_top, shape.pos.y);
				m_right = std::max(m_right, shape.pos.x + shape.size.x);
				m_bottom = std::max(m_bottom, shape.pos.y + shape.size.y);
			}
		}
		size_t count() const { return m_all.size(); }
		bool colored(const s_color& color) const {
			return !m_all.empty() && std::all_of(m_all.begin(), m_all.end(), [&](const auto& g) { return g.clr.x == color.m_r && g.clr.y == color.m_g && g.clr.z == color.m_b; });
		}
		// the last two are the dots of a cut text. each character has its own place in the atlas
		bool cut(const s_shape_instance& dot) const {
			return m_all.size() >= 2 && std::all_of(m_all.end() - 2, m_all.end(), [&](const auto& g) { return !std::memcmp(&g.uv, &dot.uv, sizeof(g.uv)); });
		}
	};

	s_rectf grown(const s_rectf& r, float x, float y) { return s_rectf::from_edges(r.m_left - x, r.m_top - y, r.m_right + x, r.m_bottom + y); }

	// a dot in the text size of controls. draws a frame of its own
	s_shape_instance find_dot(c_ui_fixture& fixture) {
		s_panel panel{ fixture };
		fixture.frame([&] { panel([&] { fixture.m_ui.draw_text(s_rectf::from_edges(200.f, 200.f, 240.f, 224.f), "."); }); });
		const s_glyphs dot(fixture, s_rectf::from_edges(200.f, 200.f, 240.f, 230.f));
		FGUI_CHECK(dot.count() == 1);
		return dot.m_all[0];
	}

	std::string_view tip(c_ui_fixture& fixture) {
		const auto& tip = s_ui_access::state(fixture.m_ui).m_tip;
		return { tip.m_text, tip.m_id ? tip.m_size : 0 };
	}

	void set_density(c_ui_fixture& fixture, ui_density density) {
		auto style = fixture.m_ui.style();
		style.m_metrics = make_metrics(density);
		fixture.m_ui.set_style(style);
	}

	// one of each kind of edge: boxes, tracks, ticks, triangles and texts at the start, in the middle and at the end
	class c_mixed_panel {
	public:
		explicit c_mixed_panel(c_ui_fixture& fixture) : m_ui(fixture.m_ui), m_panel{ fixture } {}

		void operator()() {
			m_panel([&] {
				m_ui.item("above", ui_role::none, { 0.f, 80.f });
				if (auto group = m_ui.group("group", "Group"))
					for (int i = 0; i < 3; ++i) {
						auto id = m_ui.push_id(i);
						m_ui.checkbox("check", "Check", m_checked);
						m_ui.slider("slider", "Slider", m_value, percent);
						m_ui.button("button", "Button");
					}
				m_ui.item("below", ui_role::none, { 0.f, 900.f });
			});
		}

		c_ui_context& m_ui;
		s_panel m_panel;
		bool m_checked = true;
		float m_value = 37.f;
	};

	template <typename fn>
	void each_scale(fn&& play) {
		for (const float scale : { 1.25f, 1.5f, 1.75f })
			for (const auto density : { ui_density::normal, ui_density::compact }) {
				c_ui_fixture fixture(scale);
				set_density(fixture, density);
				play(fixture, scale, density == ui_density::normal ? "normal" : "compact");
			}
	}
}

// a window moves as a whole. edges between two pixels must not go one way in this frame and the other way in the next
FGUI_TEST(ui_drag_steady) {
	each_scale([](c_ui_fixture& fixture, float scale, const char* density) {
		c_mixed_panel draw(fixture);
		fixture.settle(draw);
		const s_pointf grab(100.f, 40.f);
		fixture.down(grab);
		fixture.frame(draw);
		const auto first = fixture.m_backend->m_list.instances;
		int wrong = 0;
		for (int step = 1; step <= 40; ++step) {
			fixture.move({ grab.m_x + step / scale, grab.m_y + step / scale });
			fixture.frame(draw);
			const auto& now = fixture.m_backend->m_list.instances;
			FGUI_CHECK(now.size() == first.size() && now.size() > 50);
			for (size_t i = 0; i < now.size(); ++i)
				wrong += now[i].pos.x != first[i].pos.x + step || now[i].pos.y != first[i].pos.y + step || now[i].size.x != first[i].size.x || now[i].size.y != first[i].size.y;
		}
		if (wrong)
			std::printf("%.2f %s: %d shapes moved by another distance than the window\n", scale, density, wrong);
		FGUI_CHECK(!wrong);
	});
}

// the same for what is scrolled, by thirds of a pixel
FGUI_TEST(ui_scroll_steady) {
	each_scale([](c_ui_fixture& fixture, float scale, const char* density) {
		c_mixed_panel draw(fixture);
		draw.m_panel.m_desc.m_resizable = false; // the dots in the corner do not scroll
		const auto& bounds = draw.m_panel.m_bounds;
		fixture.settle(draw);
		const auto first = fixture.m_backend->m_list.instances;
		int wrong = 0, moved = 0;
		for (int step = 1; step <= 60; ++step) {
			// beside the controls, or their hover would add shapes
			fixture.wheel({ bounds.m_left + 6.f, 300.f }, -1.f / 3.f / scale / 96.f);
			fixture.frame(draw);
			const auto& now = fixture.m_backend->m_list.instances;
			FGUI_CHECK(now.size() == first.size());
			int shift = 1;
			for (size_t i = 0; i < now.size(); ++i) {
				// not the window, its title and the thumb
				if (first[i].size.x > 410.f * scale || first[i].pos.y < 62.f * scale || first[i].pos.x > (bounds.m_right - 12.f) * scale)
					continue;
				const int by = static_cast<int>(now[i].pos.y - first[i].pos.y);
				if (shift == 1)
					shift = by;
				wrong += by != shift || now[i].pos.x != first[i].pos.x || now[i].size.x != first[i].size.x || now[i].size.y != first[i].size.y;
			}
			FGUI_CHECK(shift <= 0 && std::abs(-shift - step / 3.f) <= 1.f);
			moved = -shift;
		}
		if (wrong)
			std::printf("%.2f %s: %d shapes scrolled by another distance than the first one\n", scale, density, wrong);
		FGUI_CHECK(!wrong && moved >= 19);
	});
}

// a window on another monitor. nothing of the old scale may stay behind
FGUI_TEST(ui_scale_change) {
	bool checked = false;
	float volume = 40.f;
	s_ui_trace trace;
	const auto content = [&](c_ui_context& ui) {
		if (auto group = ui.group("group", "A group with a title")) {
			ui.label("A text that ends at the right edge", { ui_color::text_primary, ui_align::end });
			ui.label("A text that is much too long for the width of this window, so that it has to be cut somewhere");
			ui.checkbox("check", "Check", checked);
			ui.slider("volume", "Volume", volume, percent);
			trace.add(ui.button("button", "Button"));
		}
	};
	const auto play = [&](c_ui_fixture& fixture) {
		s_panel panel{ fixture };
		fixture.settle([&] { panel([&] { content(fixture.m_ui); }); });
	};

	// the fixture goes on sending target pixels
	c_ui_fixture moved;
	play(moved);
	moved.m_renderer->set_dpi_scale(1.25f);
	moved.m_backend->m_width = 1000;
	moved.m_backend->m_height = 750;
	play(moved);
	c_ui_fixture fresh(1.25f);
	play(fresh);
	const auto &a = moved.m_backend->m_list.instances, &b = fresh.m_backend->m_list.instances;
	FGUI_CHECK(a.size() == b.size() && !a.empty() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) { return !std::memcmp(&x, &y, sizeof(x)); }));

	// a click was aimed at what was on the screen, which had the old scale
	c_ui_fixture clicked;
	play(clicked);
	const auto button = clicked.middle(ui_part::button);
	trace = {};
	clicked.click(button);
	clicked.m_renderer->set_dpi_scale(2.f);
	clicked.m_backend->m_width = 1600;
	clicked.m_backend->m_height = 1200;
	s_panel panel{ clicked };
	clicked.frame([&] { panel([&] { content(clicked.m_ui); }); });
	FGUI_CHECK(trace.is(0, 0, 0, 1) && !checked && volume == 40.f);
	// from now on the button is where it is drawn
	const auto now = clicked.middle(ui_part::button);
	clicked.click({ now.m_x * 2.f, now.m_y * 2.f });
	clicked.frame([&] { panel([&] { content(clicked.m_ui); }); });
	FGUI_CHECK(trace.is(0, 0, 0, 2));
}

FGUI_TEST(ui_check_row) {
	for (const auto density : { ui_density::normal, ui_density::compact }) {
		c_ui_fixture fixture;
		auto& ui = fixture.m_ui;
		set_density(fixture, density);
		s_panel panel{ fixture };
		bool checked = true;
		const auto draw = [&] {
			panel([&] {
				ui.button("button", "Button");
				ui.checkbox("check", "Check", checked);
				auto off = ui.disabled();
				ui.checkbox("off", "Off", checked);
			});
		};
		fixture.settle(draw);
		// the box ends where every other control ends, its label starts where they start
		const auto button = fixture.part(ui_part::button).m_bounds, box = fixture.part(ui_part::check).m_bounds;
		const float side = density == ui_density::normal ? 16.f : 18.f;
		FGUI_CHECK(near_to(box.m_right, button.m_right) && near_to(box.width(), side) && near_to(box.height(), side));
		const auto row = s_rectf::from_edges(button.m_left, box.m_top - 4.f, button.m_right, box.m_bottom + 4.f);
		const s_glyphs label(fixture, row);
		FGUI_CHECK(label.count() == 5 && label.m_left >= button.m_left && label.m_left <= button.m_left + 3.f && label.m_right < box.m_left);

		// the band behind the row under the pointer, from the label to the box
		FGUI_CHECK(fixture.count(ui_part::row_hover) == 0);
		fixture.move({ button.m_left + 2.f, fixture.middle(box).m_y });
		fixture.frame(draw);
		FGUI_CHECK(fixture.count(ui_part::row_hover) == 1);
		const auto& band = fixture.part(ui_part::row_hover);
		FGUI_CHECK(band.m_hover == 1.f && near_to(band.m_bounds.m_left, button.m_left) && near_to(band.m_bounds.m_right, box.m_right) && band.m_bounds.contains(fixture.middle(box)));
		fixture.move(fixture.middle(ui_part::check, 1)); // the disabled one
		fixture.frame(draw);
		FGUI_CHECK(fixture.count(ui_part::row_hover) == 0);
	}
}

FGUI_TEST(ui_disabled_look) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	bool checked = true, off = false;
	float volume = 40.f;
	const auto draw = [&] {
		panel([&] {
			auto locked = ui.disabled(off);
			ui.checkbox("check", "Check", checked);
			ui.slider("volume", "Volume", volume, percent);
			ui.button("button", "Button");
		});
	};
	const auto rows = s_rectf::from_edges(panel.left(), 70.f, panel.right(), 200.f);
	for (const bool state : { false, true }) {
		off = state;
		fixture.settle(draw);
		size_t parts = 0;
		for (const auto& paint : fixture.m_parts)
			if (paint.m_part != ui_part::window) {
				++parts;
				FGUI_CHECK(paint.m_enabled != off);
			}
		FGUI_CHECK(parts == 5); // check, track, blade, value box, button
		FGUI_CHECK(s_glyphs(fixture, rows).colored(ui.color(off ? ui_color::text_disabled : ui_color::text_primary)));
	}
}

// below 260 units the track gets a line of its own
FGUI_TEST(ui_slider_narrow) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto dot = find_dot(fixture);
	s_panel panel{ fixture, s_rectf::from_edges(20.f, 20.f, 240.f, 400.f) };
	float volume = 50.f;
	const auto draw = [&] {
		panel([&] {
			ui.slider("volume", "A label that is longer than its place", volume, percent);
			ui.button("after", "After");
		});
	};
	fixture.settle(draw);
	const auto track = fixture.part(ui_part::track).m_bounds, field = fixture.part(ui_part::field).m_bounds, after = fixture.part(ui_part::button).m_bounds;
	FGUI_CHECK(near_to(track.m_left, panel.left()) && near_to(track.m_right, panel.right()) && near_to(field.m_right, panel.right()));
	FGUI_CHECK(track.m_top >= field.m_bottom && track.m_bottom <= after.m_top);
	// it ends before the box. the glyphs of the value have their middle in the box
	const s_glyphs label(fixture, s_rectf::from_edges(panel.left(), field.m_top, field.m_left, field.m_bottom));
	FGUI_CHECK(label.cut(dot) && label.m_right <= field.m_left);
	FGUI_CHECK(s_glyphs(fixture, grown(field, 0.f, 0.f)).count() == 3); // 50 %

	// only the line of the track reacts, and that at each place of it
	const float label_line = fixture.middle(field).m_y, track_line = fixture.middle(track).m_y;
	for (const float x : { panel.left() + 5.f, 120.f, field.m_right - 5.f }) {
		fixture.click({ x, label_line });
		fixture.frame(draw);
		FGUI_CHECK(volume == 50.f);
	}
	for (const float share : { 0.f, 0.25f, 1.f }) {
		fixture.click({ std::min(track.m_left + 2.f + share * (static_cast<float>(track.width()) - 4.f), track.m_right - 1.f), track_line });
		fixture.frame(draw);
		FGUI_CHECK(near_to(volume, share * 100.f, 1.f));
	}
}

FGUI_TEST(ui_value_box) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float value = 0.f, zero = -0.f, needed = 0.f;
	const auto draw = [&] {
		panel([&] {
			ui.slider("low", "Low", value, { -10000.f, 0.f, 1.f, " units" });
			ui.slider("zero", "Zero", zero, { -1.f, 1.f });
			needed = ui.measure("-10000 units").m_x;
		});
	};
	// as wide as the longer end of the range, which is the lower one here
	fixture.settle(draw);
	const auto before = fixture.part(ui_part::field).m_bounds;
	FGUI_CHECK(needed > 60.f && before.width() >= needed + 8.f);
	FGUI_CHECK(s_glyphs(fixture, fixture.part(ui_part::field, 1).m_bounds).count() == 4); // 0.00
	value = -10000.f;
	fixture.frame(draw);
	const auto after = fixture.part(ui_part::field).m_bounds;
	FGUI_CHECK(near_to(before.m_left, after.m_left) && near_to(before.m_right, after.m_right));
	FGUI_CHECK(s_glyphs(fixture, after).count() == 11);
}

// short units give one width, so that the tracks below each other are equally long
FGUI_TEST(ui_value_columns) {
	for (const auto density : { ui_density::normal, ui_density::compact })
		for (const float scale : { 1.f, 1.25f, 1.75f }) {
			c_ui_fixture fixture(scale);
			auto& ui = fixture.m_ui;
			set_density(fixture, density);
			s_panel panel{ fixture };
			float value = 10.f;
			fixture.settle([&] {
				panel([&] {
					ui.slider("percent", "Percent", value, percent);
					ui.slider("rate", "Rate", value, { 0.f, 144.f, 1.f, " Hz" });
					ui.slider("time", "Time", value, { 0.f, 100.f, 1.f, " ms" });
					ui.slider("free", "Free", value, { -100.f, 100.f });
				});
			});
			for (size_t i = 1; i < 4; ++i)
				FGUI_CHECK(near_to(fixture.part(ui_part::track, i).m_bounds.width(), fixture.part(ui_part::track).m_bounds.width()));
		}
}

FGUI_TEST(ui_tiny_negative) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float tiny = -0.0001f, shown = -0.01f;
	fixture.settle([&] {
		panel([&] {
			ui.slider("tiny", "Tiny", tiny, { -1.f, 1.f });
			ui.slider("shown", "Shown", shown, { -1.f, 1.f });
		});
	});
	FGUI_CHECK(s_glyphs(fixture, fixture.part(ui_part::field, 0).m_bounds).count() == 4); // 0.00, not -0.00
	FGUI_CHECK(s_glyphs(fixture, fixture.part(ui_part::field, 1).m_bounds).count() == 5); // -0.01
	FGUI_CHECK(tiny == -0.0001f);
}

// a long value leaves a track that can be used, and does not lie on the label
FGUI_TEST(ui_wide_value) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto dot = find_dot(fixture);
	s_panel panel{ fixture };
	float values[4] = { 5.f, 5.f, 5.f, 5.f };
	const s_ui_range ranges[4] = {
		{ 0.f, 10.f, 1.f, " kilometres per hour and second squared" }, { 0.f, 10.f, 1.f, " kilometres per hour and second squared" },
		{ -3e38f, 3e38f }, { 0.f, 1e8f, 1.f, " bytes per second" }
	};
	const char* labels[4] = { "Name of the thing", "", "Huge", "Maximum transfer rate per connection" };
	const auto draw = [&] {
		panel([&] {
			for (int i = 0; i < 4; ++i)
				ui.slider(i, labels[i], values[i], ranges[i]);
		});
	};
	fixture.settle(draw);
	for (int i = 0; i < 4; ++i) {
		const auto track = fixture.part(ui_part::track, i).m_bounds, field = fixture.part(ui_part::field, i).m_bounds;
		if (track.width() < 24.)
			std::printf("slider %d: %g units of track\n", i, track.width());
		FGUI_CHECK(track.width() >= 24. && track.m_left >= panel.left() - 0.02f && field.m_left >= panel.left() - 0.02f && near_to(field.m_right, panel.right()));
		FGUI_CHECK(track.m_right <= field.m_left || track.m_top >= field.m_bottom);
		if (*labels[i]) {
			// whole, or cut with its dots. what lies under the box would have neither
			const s_glyphs label(fixture, s_rectf::from_edges(panel.left(), field.m_top, std::min(field.m_left, track.m_top >= field.m_bottom ? field.m_left : track.m_left), field.m_bottom));
			const auto letters = static_cast<size_t>(std::count_if(labels[i], labels[i] + std::strlen(labels[i]), [](char c) { return c != ' '; }));
			FGUI_CHECK(label.m_right <= field.m_left && (label.count() == letters || label.cut(dot)));
		}
		fixture.click({ track.m_right - 1.f, fixture.middle(track).m_y });
		fixture.frame(draw);
		FGUI_CHECK(values[i] == ranges[i].m_max);
	}
}

FGUI_TEST(ui_text_place) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto dot = find_dot(fixture);
	s_panel panel{ fixture };
	const auto cell = s_rectf::from_edges(100.f, 100.f, 400.f, 300.f);
	const auto show = [&](std::string_view text, ui_align align, float size) {
		fixture.frame([&] {
			panel([&] {
				auto big = ui.override_metric(&s_ui_metrics::m_text, size);
				ui.draw_text(cell, text, { ui_color::text_primary, align });
			});
		});
		return s_glyphs(fixture, cell);
	};

	// capitals in the middle. large, because a wrong line of the font is only a fraction of the size
	for (const float size : { 100.f, 60.f, 14.f }) {
		const auto capital = show("H", ui_align::start, size);
		FGUI_CHECK(capital.count() == 1 && near_to((capital.m_top + capital.m_bottom) * 0.5f, 200.f, 1.f));
	}

	const auto start = show("HHHH", ui_align::start, 14.f), centre = show("HHHH", ui_align::center, 14.f), end = show("HHHH", ui_align::end, 14.f);
	FGUI_CHECK(start.m_left >= 100.f && start.m_left <= 103.f);
	FGUI_CHECK(near_to((centre.m_left + centre.m_right) * 0.5f, 250.f, 1.f));
	FGUI_CHECK(end.m_right >= 397.f && end.m_right <= 400.f);

	// dots only where something is missing
	FGUI_CHECK(!start.cut(dot));
	const std::string endless(80, 'm');
	for (const auto align : { ui_align::start, ui_align::center, ui_align::end }) {
		const auto cut = show(endless, align, 14.f);
		FGUI_CHECK(cut.cut(dot) && cut.count() > 12 && cut.count() < 80 && cut.m_left >= 100.f && cut.m_right <= 401.f && cut.m_right > 380.f);
	}
	FGUI_CHECK(show("two\nlines", ui_align::start, 14.f).count() == 5 && show("two\nlines", ui_align::start, 14.f).cut(dot));

	// the text of a button lies in its middle and goes down with it
	const auto draw = [&] {
		panel([&] { ui.button("button", "HHHH"); });
	};
	fixture.settle(draw);
	const auto button = fixture.part(ui_part::button).m_bounds;
	const auto area = grown(button, 0.f, 4.f);
	const s_glyphs rest(fixture, area);
	FGUI_CHECK(near_to((rest.m_left + rest.m_right) * 0.5f, fixture.middle(button).m_x, 1.f) && near_to((rest.m_top + rest.m_bottom) * 0.5f, fixture.middle(button).m_y, 1.f));
	fixture.down(fixture.middle(button));
	fixture.frame(draw);
	const s_glyphs pressed(fixture, area);
	FGUI_CHECK(pressed.m_top == rest.m_top + 1.f && pressed.m_left == rest.m_left);
	fixture.move(nowhere); // held, but let go it would do nothing
	fixture.frame(draw);
	FGUI_CHECK(s_glyphs(fixture, area).m_top == rest.m_top);
	fixture.up(nowhere);
	fixture.frame(draw);
}

FGUI_TEST(ui_scroll_shrinks) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture, s_rectf::from_edges(20.f, 20.f, 440.f, 320.f) };
	float height = 900.f, top = 0.f, bottom = 0.f;
	const auto draw = [&] {
		panel([&] {
			const auto item = ui.item("content", ui_role::none, { 0.f, height });
			top = item.m_bounds.m_top;
			bottom = item.m_bounds.m_bottom;
		});
	};
	const float view_top = 20.f + 40.f + 12.f, view_bottom = 320.f - 1.f - 12.f;
	fixture.settle(draw);
	FGUI_CHECK(near_to(top, view_top));
	fixture.wheel({ 200.f, 200.f }, -100.f);
	fixture.frame(draw);
	FGUI_CHECK(near_to(bottom, view_bottom));

	// too short for one frame, as a list that is loaded again. afterwards the place is the same
	const float place = top;
	height = 300.f;
	fixture.frame(draw);
	height = 900.f;
	for (int i = 0; i < 3; ++i)
		fixture.frame(draw);
	FGUI_CHECK(near_to(top, place));

	// shorter for good: the end of it is at the end of the view. no thumb once everything fits
	height = 500.f;
	fixture.settle(draw);
	FGUI_CHECK(near_to(bottom, view_bottom) && fixture.count(ui_part::scroll_thumb) == 1);
	height = 100.f;
	fixture.settle(draw);
	FGUI_CHECK(near_to(top, view_top) && fixture.count(ui_part::scroll_thumb) == 0);
	height = 900.f;
	fixture.settle(draw);
	FGUI_CHECK(near_to(top, view_top));
}

// R2: one frame late, not two
FGUI_TEST(ui_scroll_collapse) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture, s_rectf::from_edges(20.f, 20.f, 440.f, 280.f) };
	const auto draw = [&] {
		panel([&] {
			ui.item("above", ui_role::none, { 0.f, 400.f });
			if (auto group = ui.group("group", "Group"))
				ui.item("content", ui_role::none, { 0.f, 90.f });
			ui.button("last", "Last");
		});
	};
	fixture.settle(draw);
	fixture.wheel({ 200.f, 200.f }, -100.f);
	fixture.settle(draw);
	const float end = fixture.part(ui_part::button).m_bounds.m_bottom;
	fixture.click(fixture.middle(fixture.part(ui_part::group).m_inner));
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(fixture.count(ui_part::group) == 1 && fixture.part(ui_part::group).m_value == 0.f && near_to(fixture.part(ui_part::button).m_bounds.m_bottom, end));
}

FGUI_TEST(ui_default_place) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto draw = [&] {
		for (const char* key : { "first", "second" })
			if (auto opened = ui.window(key, "Window"))
				ui.button("button", "Button");
	};
	fixture.settle(draw);
	const auto first = fixture.part(ui_part::window, 0).m_bounds, second = fixture.part(ui_part::window, 1).m_bounds;
	FGUI_CHECK(near_to(first.m_left, 160.f) && near_to(first.m_top, 120.f) && near_to(first.m_right, 640.f) && near_to(first.m_bottom, 480.f));
	FGUI_CHECK(near_to(second.m_left, 184.f) && near_to(second.m_top, 144.f) && near_to(second.width(), 480.f) && near_to(second.height(), 360.f));
}

// title, close button and content can be seen, also where the usual size has no room
FGUI_TEST(ui_default_place_small) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	fixture.m_backend->m_width = 320;
	fixture.m_backend->m_height = 240;
	bool open = true;
	s_ui_window_desc desc;
	desc.m_open = &open;
	fixture.settle([&] {
		if (auto opened = ui.window("own", "Window", desc))
			ui.button("button", "Button");
	});
	const auto own = fixture.part(ui_part::window).m_bounds, button = fixture.part(ui_part::button).m_bounds;
	FGUI_CHECK(own.m_left >= 0.f && own.m_top >= 0.f && own.m_right <= 320.f && own.m_bottom <= 240.f);
	FGUI_CHECK(own.width() > 200. && own.height() > 150. && button.m_left >= 0.f && button.m_right <= 320.f);
}

// a window that was made for a larger target, or a smaller scale. there is nothing to resize it with
FGUI_TEST(ui_tall_window) {
	constexpr int count = 14;
	constexpr float target = 400.f;
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	fixture.m_backend->m_height = static_cast<uint32_t>(target);
	s_panel panel{ fixture };
	int activated[count]{}, focused = -1;
	const auto draw = [&] {
		focused = -1;
		panel([&] {
			for (int i = 0; i < count; ++i) {
				const auto result = ui.button(i, "x");
				activated[i] += result.m_activated;
				if (result.m_focused)
					focused = i;
			}
		});
	};
	const auto all = [&] { return std::all_of(std::begin(activated), std::end(activated), [](int n) { return n > 0; }); };
	fixture.settle(draw);

	for (int turn = 0; turn < 8 && !all(); ++turn) {
		// whatever has its middle on the target
		std::vector<s_pointf> middles;
		for (size_t i = 0; i < fixture.count(ui_part::button); ++i)
			if (const auto middle = fixture.middle(ui_part::button, i); middle.m_y > 62.f && middle.m_y < target)
				middles.push_back(middle);
		for (const auto& middle : middles)
			fixture.click(middle);
		fixture.wheel({ 200.f, 200.f }, -0.5f);
		fixture.frame(draw);
		fixture.frame(draw);
	}
	for (int i = 0; i < count; ++i)
		if (!activated[i])
			std::printf("the wheel does not reach button %d\n", i);
	FGUI_CHECK(all());

	fixture.wheel({ 200.f, 200.f }, 100.f);
	fixture.click({ 200.f, 40.f }); // the title takes the focus away
	fixture.frame(draw);
	for (int i = 0; i < count; ++i) {
		fixture.key(VK_TAB);
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(focused == i && fixture.count(ui_part::focus) == 1);
		const auto ring = fixture.part(ui_part::focus).m_bounds;
		if (ring.m_bottom > target)
			std::printf("Tab leaves button %d below the target\n", i);
		FGUI_CHECK(ring.m_top >= 60.f && ring.m_bottom <= target);
	}

	// the size is kept for a target that has room again
	FGUI_CHECK(near_to(panel.m_bounds.height(), 520.f));
	fixture.m_backend->m_height = 600;
	fixture.settle(draw);
	FGUI_CHECK(near_to(fixture.part(ui_part::window).m_bounds.height(), 520.f) && fixture.count(ui_part::scroll_thumb) == 0);
}

// a cut text can be read in full where it is
FGUI_TEST(ui_cut_tips) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto dot = find_dot(fixture);
	const std::string title(120, 't'), label(80, 'l'), unit(80, 'u'), broken = "\nsecond line";
	auto placement = s_rectf::from_edges(20.f, 20.f, 440.f, 400.f);
	float value = 5.f;
	const s_ui_range range(0.f, 10.f, 1.f, unit.c_str());
	bool movable = true;
	const auto draw = [&] {
		s_ui_window_desc desc;
		desc.m_placement = &placement;
		desc.m_movable = movable;
		if (auto opened = ui.window("w", title, desc)) {
			ui.slider("slider", label, value, percent);
			ui.slider("unit", "Unit", value, range);
			ui.label(broken);
			ui.button("last", "Last");
		}
	};
	const auto over = [&](s_pointf position) {
		fixture.move(position);
		fixture.frame(draw);
		return tip(fixture);
	};
	fixture.settle(draw);
	const auto field = fixture.part(ui_part::field, 0).m_bounds, wide = fixture.part(ui_part::field, 1).m_bounds, last = fixture.part(ui_part::button).m_bounds;
	FGUI_CHECK(over({ 40.f, fixture.middle(field).m_y }) == label);
	FGUI_CHECK(over(fixture.middle(ui_part::track)) == label);
	FGUI_CHECK(over(fixture.middle(wide)).substr(0, 3) == "5uu");
	FGUI_CHECK(over({ 40.f, 40.f }) == title);
	movable = false;
	FGUI_CHECK(over({ 41.f, 40.f }) == title);

	// a text with an empty first line has more to say as well
	const auto line = s_rectf::from_edges(33.f, last.m_top - 30.f, 427.f, last.m_top - 6.f);
	FGUI_CHECK(s_glyphs(fixture, line).count() == 2 && s_glyphs(fixture, line).cut(dot));
	FGUI_CHECK(over({ 38.f, fixture.middle(line).m_y }) == broken);
	FGUI_CHECK(over(nowhere).empty());
}

// a program that fills a theme role by role, and does not know the later ones
FGUI_TEST(ui_theme_unfilled) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto same = [](const s_color& a, const s_color& b) { return a.m_r == b.m_r && a.m_g == b.m_g && a.m_b == b.m_b && a.m_a == b.m_a; };
	auto style = ui.style();
	style.m_theme = {};
	constexpr size_t known = static_cast<size_t>(ui_color::status_info) + 1;
	for (size_t i = 0; i < known; ++i)
		style.m_theme.m_colors[i] = s_color::from_rgba8(static_cast<uint8_t>(i + 1), 0, 0);
	ui.set_style(style);
	fixture.frame([] {});
	const std::pair<ui_color, ui_color> older[] = {
		{ ui_color::surface_header_hot_top, ui_color::surface_control_top }, { ui_color::surface_header_hot_bottom, ui_color::surface_control_bottom }, { ui_color::surface_header_glint, ui_color::surface_header_top },
		{ ui_color::surface_edit, ui_color::surface_inset }, { ui_color::border_button, ui_color::border_strong }, { ui_color::border_check, ui_color::border_control },
		{ ui_color::border_check_hot, ui_color::text_secondary }, { ui_color::text_header, ui_color::text_primary }
	};
	FGUI_CHECK(std::size(older) == static_cast<size_t>(ui_color::count) - known);
	for (const auto& [role, other] : older)
		FGUI_CHECK(same(ui.color(role), style.m_theme[other]) && same(ui.style().m_theme[role], style.m_theme[other]));

	// white can be meant, and so can a clear one
	style.m_theme[ui_color::text_header] = {};
	style.m_theme[ui_color::border_check] = { 0.f, 0.f, 0.f, 0.f };
	ui.set_style(style);
	fixture.frame([] {});
	FGUI_CHECK(same(ui.color(ui_color::text_header), s_color{}) && ui.color(ui_color::border_check).m_a == 0.f);
}

// the title of a group has a role of its own
FGUI_TEST(ui_group_title) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	const auto title = s_color::from_rgba8(1, 200, 3), text = s_color::from_rgba8(200, 1, 3);
	const auto draw = [&] {
		panel([&] {
			auto first = ui.override_color(ui_color::text_header, title);
			auto second = ui.override_color(ui_color::text_primary, text);
			if (auto group = ui.group("g", "Title"))
				ui.label("text");
		});
	};
	fixture.settle(draw);
	const auto header = fixture.part(ui_part::group).m_inner;
	int right = 0, wrong = 0;
	for (const auto& shape : fixture.m_backend->m_list.instances)
		if (shape.shape_type == text_quad && header.contains({ shape.pos.x + shape.size.x * 0.5f, shape.pos.y + shape.size.y * 0.5f }))
			++(shape.clr.x == title.m_r && shape.clr.y == title.m_g && shape.clr.z == title.m_b ? right : wrong);
	FGUI_CHECK(right == 5 && !wrong);
}

// colours and motion are no reason to measure the texts again
FGUI_TEST(ui_style_quiet) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	c_mixed_panel draw(fixture);
	fixture.settle(draw);
	const auto next = [&](auto&& change) {
		auto style = ui.style();
		change(style);
		ui.set_style(style);
		fixture.frame(draw);
		return ui.stats().m_measured;
	};
	FGUI_CHECK(next([](s_ui_style& style) { style.m_theme = make_theme(make_palette(ui_preset::mint)); }) == 0);
	FGUI_CHECK(fixture.m_ui.color(ui_color::accent).m_r == make_theme(make_palette(ui_preset::mint))[ui_color::accent].m_r);
	FGUI_CHECK(next([](s_ui_style& style) { style.m_motion.m_enabled = false; }) == 0);
	FGUI_CHECK(next([](s_ui_style& style) { style.m_family = L"Verdana"; }) > 0);
	FGUI_CHECK(next([](s_ui_style&) {}) == 0);
}
