#include "hosted_dx12_cases.h"
#include "ui_fixture.h"
#include "../flashgui/ui_state.h"

#include <cstring>
#include <crtdbg.h>
#include <functional>
#include <initializer_list>
#include <limits>
#include <string>

// the color field with its picker, and the recording of shortcuts
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr s_pointf nowhere(780.f, 590.f);

	bool near_to(double a, double b, double tolerance = 0.01) { return std::abs(a - b) <= tolerance; }
	bool same(const s_color& a, const s_color& b) { return std::memcmp(&a, &b, sizeof(s_color)) == 0; }
	s_pointf mid(const s_rectf& r) { return c_ui_fixture::middle(r); }
	s_pointf inside(const s_rectf& r, float x, float y) { return { r.m_left + x * static_cast<float>(r.width()), r.m_top + y * static_cast<float>(r.height()) }; }
	int byte_of(float channel) { return static_cast<int>(std::lround(channel * 255.f)); }
	bool is_rgb(const s_color& color, int r, int g, int b) { return byte_of(color.m_r) == r && byte_of(color.m_g) == g && byte_of(color.m_b) == b; }

	// one window with a button above, and what a test wants in it
	struct s_stage {
		c_ui_fixture m_fixture;
		c_ui_context& m_ui = m_fixture.m_ui;
		s_ui_state& m_state = s_ui_access::state(m_ui);
		s_rectf m_bounds = s_rectf::from_edges(40.f, 20.f, 440.f, 220.f);
		std::function<void()> m_draw;
		bool m_all_used = false; // the events of the last frame, known while it runs
		size_t m_event_count = 0;

		explicit s_stage(float scale = 1.f) : m_fixture(scale) {}

		void operator()() {
			m_all_used = true;
			m_event_count = m_fixture.m_input.events().m_count;
			for (size_t i = 0; i < m_fixture.m_input.events().m_count; ++i)
				m_all_used &= m_ui.event_used(i);
			s_ui_window_desc desc;
			desc.m_placement = &m_bounds;
			if (auto opened = m_ui.window("w", "Window", desc))
				m_draw();
		}
		void frame(int count = 1) {
			for (int i = 0; i < count; ++i)
				m_fixture.frame(*this);
		}
		void click(s_pointf at) {
			m_fixture.click(at);
			frame();
		}
		bool press(uint8_t key, uint8_t modifiers = 0) { // used?
			m_fixture.key(key, modifiers);
			frame();
			return m_ui.event_used(0);
		}
		void type(std::string_view ascii) {
			for (const char c : ascii)
				m_fixture.m_input.add_text(static_cast<wchar_t>(c));
		}
		std::string used() const { // the events of the last frame, asked after it
			std::string result;
			for (size_t i = 0; i < m_event_count; ++i)
				result += m_ui.event_used(i) ? '1' : '0';
			return result;
		}
		uint32_t open() const { return m_state.m_popups.m_count; }
		s_rectf part(ui_part which, size_t index = 0) const { return m_fixture.part(which, index).m_bounds; }
	};

	// a color field and its picker. the popup is called first: field 0 is hex, 1 to 4 the channels, 5 the color field
	struct s_color_stage : s_stage {
		s_color m_value = s_color::from_rgba8(200, 100, 50, 255);
		bool m_alpha = true, m_shown = true, m_off = false;
		s_ui_trace m_trace;
		int m_lost = 0;

		explicit s_color_stage(float scale = 1.f) : s_stage(scale) {
			m_draw = [this] {
				m_ui.button("above", "Above");
				if (m_shown) {
					auto locked = m_ui.disabled(m_off);
					const auto result = m_ui.color_field("c", "Color", m_value, m_alpha);
					FGUI_CHECK(!(result.m_committed && result.m_cancelled));
					m_trace.add(result);
				}
				m_ui.button("below", "Below");
			};
			m_fixture.settle(*this);
		}
		void frame(int count = 1) {
			for (int i = 0; i < count; ++i) {
				s_stage::frame();
				m_lost += m_ui.output().m_lost_id != 0;
			}
		}
		void open_picker() {
			click(mid(part(ui_part::field, m_fixture.count(ui_part::field) - 1)));
			frame();
			FGUI_CHECK(open() == 1 && m_fixture.count(ui_part::picker_square) == 1);
			m_trace = {};
		}
		uint64_t id(size_t index) const { return c_ui_key(index).hash(piece_id(c_ui_key("c").hash(scope_hash("w", 0)), ui_piece::popup)); }
		s_rectf square() const { return part(ui_part::picker_square); }
		s_rectf bar(size_t index) const { return part(ui_part::picker_bar, index); }
		s_rectf marker(size_t index) const { return part(ui_part::picker_marker, index); }
		s_ui_hsv hsv() const {
			const auto& pickers = m_state.m_capture.m_pickers;
			return pickers[pickers[1].m_frame > pickers[0].m_frame].m_hsv;
		}
		// into the box that is being typed in
		void replace(std::string_view text) {
			m_fixture.key('A', modifier_ctrl);
			if (text.empty())
				m_fixture.key(VK_BACK);
			type(text);
		}
	};

	size_t glyphs_in(const c_ui_fixture& fixture, const s_rectf& bounds) {
		constexpr uint32_t text_quad = 5; // s_shape_instance::shape_type
		size_t count = 0;
		for (const auto& shape : fixture.m_backend->m_list.instances)
			count += shape.shape_type == text_quad && bounds.contains({ shape.pos.x + shape.size.x * 0.5f, shape.pos.y + shape.size.y * 0.5f });
		return count;
	}
}

// color ------------------------------------------------------------------------------------------------------------

// where it opens, how large it is, and what is in it
FGUI_TEST(ui_color_place) {
	for (const float scale : { 1.f, 1.25f, 1.5f, 1.75f }) {
		s_color_stage stage(scale);
		auto& fixture = stage.m_fixture;
		const auto field = stage.part(ui_part::field);
		FGUI_CHECK(fixture.count(ui_part::swatch) == 1 && near_to(stage.part(ui_part::swatch).width(), 26.) && near_to(stage.part(ui_part::swatch).height(), 18.));
		FGUI_CHECK(glyphs_in(fixture, field) == 0 || scale != 1.f || glyphs_in(fixture, field) == 9);
		fixture.click(mid(field));
		stage.frame();
		// in the same frame, its size is known
		FGUI_CHECK(stage.open() == 1 && fixture.count(ui_part::popup) == 1 && stage.m_trace.is(0, 0, 0, 1));
		stage.frame(2);
		const auto popup = stage.part(ui_part::popup);
		FGUI_CHECK(near_to(popup.width(), 276., 1. / scale) && near_to(popup.height(), 276., 1. / scale) && near_to(popup.m_left, field.m_left, 1. / scale) && popup.m_top >= field.m_bottom);
		FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 0 && fixture.count(ui_part::picker_bar) == 2 && fixture.count(ui_part::picker_marker) == 3);
		FGUI_CHECK(fixture.count(ui_part::swatch) == 3 && fixture.count(ui_part::field) == 6 && fixture.part(ui_part::swatch, 2).m_selected);
		const auto square = stage.square();
		FGUI_CHECK(near_to(square.width(), square.height()) && square.width() > 160.);
		for (const auto which : { ui_part::picker_square, ui_part::picker_bar, ui_part::field, ui_part::swatch })
			for (size_t i = 0; i < fixture.count(which); ++i) {
				if ((which == ui_part::field && i == 5) || (which == ui_part::swatch && i == 2))
					continue; // those of the closed control
				const auto part = stage.part(which, i);
				// the padding is the same at all sides
				FGUI_CHECK(part.m_left >= popup.m_left + 11.f && part.m_right <= popup.m_right - 11.f && part.m_top >= popup.m_top + 11.f && part.m_bottom <= popup.m_bottom - 11.f);
			}
		FGUI_CHECK(near_to(stage.part(ui_part::field, 4).m_right, popup.m_right - 12., 1.) && near_to(stage.part(ui_part::field, 4).m_bottom, popup.m_bottom - 12., 1.));
		// a click on the field closes it again
		stage.click(mid(field));
		stage.frame();
		FGUI_CHECK(!stage.open() && fixture.count(ui_part::popup) == 0 && stage.m_ui.stats().m_problem_count == 0);
	}

	// a target that has no room for it: it scrolls, and beside the thumb is still something to pick
	s_color_stage narrow;
	narrow.m_fixture.m_backend->m_height = 230;
	narrow.open_picker();
	FGUI_CHECK(narrow.m_fixture.count(ui_part::scroll_thumb) == 1 && narrow.part(ui_part::popup).m_bottom <= 230.f);
	FGUI_CHECK(narrow.part(ui_part::scroll_thumb).m_left >= narrow.bar(1).m_right);
}

// changed while it moves, committed once, and Escape gives everything back
FGUI_TEST(ui_color_drag) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	// lies between the bytes, and has to come back like that
	const s_color start{ 0.7001f, 0.3003f, 0.2002f, 0.5005f };
	stage.m_value = start;
	stage.frame();
	stage.open_picker();
	const auto square = stage.square();

	fixture.down(inside(square, 0.5f, 0.5f));
	stage.frame();
	FGUI_CHECK(stage.m_trace.is(1, 0, 0) && near_to(stage.hsv().m_saturation, 0.5) && near_to(stage.hsv().m_value, 0.5) && stage.m_value.m_a == start.m_a);
	const auto first = stage.m_value;
	stage.frame(3);
	FGUI_CHECK(stage.m_trace.is(1, 0, 0) && same(first, stage.m_value));
	fixture.move(inside(square, 2.f, -1.f)); // held at the corner
	stage.frame();
	FGUI_CHECK(stage.m_trace.is(2, 0, 0) && stage.hsv().m_saturation == 1.f && stage.hsv().m_value == 1.f && near_to(stage.marker(0).m_left + 7., square.m_right));
	fixture.up(inside(square, 0.25f, 0.5f)); // where it was let go counts
	fixture.move(nowhere);
	stage.frame();
	FGUI_CHECK(stage.m_trace.is(3, 1, 0) && near_to(stage.hsv().m_saturation, 0.25) && stage.open() == 1);
	stage.frame(3);
	FGUI_CHECK(stage.m_trace.is(3, 1, 0));

	// Escape, and nothing by what is still held
	stage.m_value = start;
	stage.frame();
	const auto before = stage.hsv();
	stage.m_trace = {};
	fixture.down(inside(square, 0.9f, 0.1f));
	stage.frame();
	fixture.move(inside(square, 0.1f, 0.9f));
	stage.frame();
	FGUI_CHECK(!same(stage.m_value, start) && stage.press(VK_ESCAPE) && same(stage.m_value, start) && stage.open() == 1 && stage.m_trace.is(3, 0, 1));
	FGUI_CHECK(stage.hsv().m_hue == before.m_hue && stage.hsv().m_saturation == before.m_saturation && stage.hsv().m_value == before.m_value);
	fixture.move(inside(square, 0.5f, 0.5f));
	stage.frame();
	fixture.up(inside(square, 0.5f, 0.5f));
	stage.frame();
	FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(3, 0, 1));

	// both bars: only their own part of the color
	for (const size_t which : { 0, 1 }) {
		stage.m_trace = {};
		const auto bar = stage.bar(which);
		fixture.down(inside(bar, 0.5f, 0.25f));
		stage.frame();
		fixture.up(inside(bar, 0.5f, 0.75f));
		stage.frame();
		FGUI_CHECK(stage.m_trace.is(2, 1, 0));
		if (which)
			FGUI_CHECK(byte_of(stage.m_value.m_a) == 64);
		else
			FGUI_CHECK(near_to(stage.hsv().m_hue, 0.75) && stage.m_value.m_a == start.m_a && stage.m_value.m_b > stage.m_value.m_g);
	}

	// a marker that is only touched, also beside its middle, stays
	const auto kept = stage.m_value;
	stage.m_trace = {};
	for (const size_t which : { 0, 1, 2 }) {
		const auto at = mid(stage.marker(which));
		fixture.down({ at.m_x + 2.f, at.m_y + 2.f });
		stage.frame(2);
		fixture.up({ at.m_x + 2.f, at.m_y + 2.f });
		stage.frame();
	}
	FGUI_CHECK(same(kept, stage.m_value) && stage.m_trace.is(0, 0, 0));
	// and does not jump when it moves then
	const auto ring = mid(stage.marker(0));
	fixture.down({ ring.m_x + 4.f, ring.m_y });
	stage.frame();
	fixture.move({ ring.m_x + 14.f, ring.m_y });
	stage.frame();
	FGUI_CHECK(near_to(mid(stage.marker(0)).m_x, ring.m_x + 10., 0.02));
	fixture.up({ ring.m_x + 14.f, ring.m_y });
	stage.frame();
	FGUI_CHECK(ui.stats().m_problem_count == 0 && stage.m_lost == 0);
}

// what ends a drag from outside
FGUI_TEST(ui_color_ends) {
	const s_color start{ 0.7001f, 0.3003f, 0.2002f, 0.5005f };
	const auto held = [&](auto&& then) {
		s_color_stage stage;
		stage.m_value = start;
		stage.frame();
		stage.open_picker();
		stage.m_fixture.down(inside(stage.square(), 0.5f, 0.5f));
		stage.frame();
		FGUI_CHECK(!same(stage.m_value, start));
		then(stage);
	};
	for (const auto reason : { input_cancel::focus_loss, input_cancel::capture_loss })
		held([&](s_color_stage& stage) {
			if (reason == input_cancel::focus_loss)
				stage.m_fixture.m_input.clear_for(reason);
			else
				stage.m_fixture.m_input.cancel(reason);
			stage.frame();
			FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(2, 0, 1) && stage.open() == (reason == input_cancel::capture_loss));
			stage.frame(2);
			FGUI_CHECK(stage.m_trace.is(2, 0, 1) && stage.m_lost == 0);
		});
	// frames that the ui did not see: the popup is gone before the field is called
	held([&](s_color_stage& stage) {
		stage.m_fixture.move(nowhere);
		stage.m_fixture.frame_without_ui();
		stage.frame();
		FGUI_CHECK(!stage.open() && same(stage.m_value, start) && stage.m_trace.is(2, 0, 1));
	});
	// the same with an arrow key in a channel
	{
		s_color_stage stage;
		stage.m_value = start;
		stage.frame();
		stage.open_picker();
		stage.click(mid(stage.part(ui_part::field, 1)));
		stage.press(VK_RETURN);
		stage.m_fixture.key_down(VK_UP);
		stage.frame();
		FGUI_CHECK(!same(stage.m_value, start));
		stage.m_fixture.move(nowhere);
		stage.m_fixture.frame_without_ui();
		stage.frame();
		FGUI_CHECK(!stage.open() && same(stage.m_value, start) && stage.m_trace.is(2, 0, 1));
	}
	held([&](s_color_stage& stage) {
		stage.m_off = true;
		stage.frame();
		FGUI_CHECK(!stage.open() && same(stage.m_value, start) && stage.m_trace.is(2, 0, 1));
		stage.frame();
		FGUI_CHECK(stage.m_fixture.count(ui_part::popup) == 0 && stage.m_trace.is(2, 0, 1));
	});
	// closed under the drag by another button: what is seen counts
	held([&](s_color_stage& stage) {
		const auto seen = stage.m_value;
		stage.m_fixture.down(nowhere, 1);
		stage.frame();
		FGUI_CHECK(!stage.open() && same(stage.m_value, seen) && stage.m_trace.is(1, 1, 0));
		stage.m_fixture.up(nowhere, 1);
		stage.m_fixture.up(nowhere);
		stage.frame(2);
		FGUI_CHECK(stage.m_trace.is(1, 1, 0) && stage.m_lost == 0);
	});
	// not called any more: nobody writes, and it is told
	held([&](s_color_stage& stage) {
		const auto seen = stage.m_value;
		stage.m_shown = false;
		stage.frame();
		FGUI_CHECK(stage.m_lost == 1);
		stage.m_shown = true;
		stage.frame(2);
		FGUI_CHECK(!stage.open() && same(stage.m_value, seen) && stage.m_trace.is(1, 0, 0));
	});
	// another scale under a pointer at rest, then ten units
	held([&](s_color_stage& stage) {
		const auto seen = stage.m_value;
		const auto place = stage.hsv();
		FGUI_CHECK(stage.m_fixture.m_renderer->set_dpi_scale(1.25f));
		stage.frame(2);
		FGUI_CHECK(same(stage.m_value, seen) && stage.hsv().m_saturation == place.m_saturation);
	});
}

// grey has no hue, black no saturation, and neither do the bytes tell what was picked
FGUI_TEST(ui_color_hue) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	stage.m_value = s_color::from_rgba8(0, 0, 255);
	stage.frame();
	stage.open_picker();
	const auto square = stage.square();
	const auto drag = [&](float x, float y) {
		fixture.down(inside(square, 0.5f, 0.5f));
		fixture.up(inside(square, x, y));
		stage.frame();
	};
	const auto is_blue = [&] {
		const auto& pure = fixture.part(ui_part::picker_square).m_color;
		return is_rgb(pure, 0, 0, 255) && near_to(stage.hsv().m_hue, 2. / 3., 0.001);
	};
	FGUI_CHECK(is_blue());
	drag(-1.f, 0.5f);
	FGUI_CHECK(is_rgb(stage.m_value, 128, 128, 128) && is_blue());
	drag(-1.f, 2.f);
	FGUI_CHECK(is_rgb(stage.m_value, 0, 0, 0) && is_blue());
	drag(2.f, 2.f);
	FGUI_CHECK(is_rgb(stage.m_value, 0, 0, 0) && stage.hsv().m_saturation == 1.f && is_blue());
	stage.frame(3);
	FGUI_CHECK(stage.hsv().m_saturation == 1.f);
	drag(2.f, -1.f);
	FGUI_CHECK(is_rgb(stage.m_value, 0, 0, 255) && is_blue());

	// so dark that the bytes have another hue
	fixture.down(inside(stage.bar(0), 0.5f, 0.1f));
	fixture.up(inside(stage.bar(0), 0.5f, 0.1f));
	stage.frame();
	drag(0.8f, 0.99f);
	stage.frame(2);
	FGUI_CHECK(near_to(stage.hsv().m_hue, 0.1, 0.004));

	// the application's grey, and typed black
	stage.m_value = s_color::from_rgba8(0, 0, 255);
	stage.frame();
	stage.m_value = s_color::from_rgba8(90, 90, 90);
	stage.frame();
	FGUI_CHECK(is_blue() && stage.hsv().m_saturation == 0.f);
	stage.click(mid(stage.part(ui_part::field, 0)));
	stage.replace("000000");
	FGUI_CHECK(stage.press(VK_RETURN));
	FGUI_CHECK(is_rgb(stage.m_value, 0, 0, 0) && is_blue());

	// black keeps where it was between grey and pure
	stage.m_value = s_color::from_rgba8(0, 0, 255);
	stage.frame();
	stage.m_value = s_color::from_rgba8(0, 0, 0);
	stage.frame();
	FGUI_CHECK(stage.hsv().m_saturation == 1.f && is_blue());

	// also when it is opened again
	stage.click(nowhere);
	stage.frame(20);
	stage.open_picker();
	FGUI_CHECK(is_blue());
	// but not the one of another color
	stage.click(nowhere);
	stage.m_value = s_color::from_rgba8(0, 255, 0);
	stage.frame();
	stage.open_picker();
	FGUI_CHECK(near_to(stage.hsv().m_hue, 1. / 3., 0.001));
}

// every byte there and back, and nothing is written by looking at it
FGUI_TEST(ui_color_bytes) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	stage.open_picker();
	for (int i = 0; i < 256; ++i) {
		const auto byte = static_cast<uint8_t>(i);
		const auto color = s_color::from_rgba8(byte, static_cast<uint8_t>(255 - i), static_cast<uint8_t>(i * 7), static_cast<uint8_t>(i ^ 0x55));
		stage.m_value = color;
		stage.frame();
		FGUI_CHECK(same(stage.m_value, color) && stage.m_trace.is(0, 0, 0));

		// typed as hex, and the same again
		char hex[16];
		std::snprintf(hex, sizeof(hex), "#%02x%02X%02x%02X", i, 255 - i, (i * 7) & 255, i ^ 0x55);
		stage.m_value = s_color::from_rgba8(static_cast<uint8_t>(~i), static_cast<uint8_t>(i), static_cast<uint8_t>(~(i * 7)), static_cast<uint8_t>(~(i ^ 0x55)));
		stage.click(mid(stage.part(ui_part::field, 0)));
		stage.replace(hex);
		stage.press(VK_RETURN);
		FGUI_CHECK(same(stage.m_value, color) && stage.m_trace.is(1, 1, 0));
		stage.replace(hex); // Enter left the focus there, so this opens it
		stage.m_trace = {};
		stage.press(VK_RETURN);
		FGUI_CHECK(same(stage.m_value, color) && stage.m_trace.is(0, 0, 0));
	}
	// each channel by its box
	for (size_t channel = 0; channel < 4; ++channel)
		for (int i = 0; i < 256; i += 5) {
			const s_color before{ 0.501f, 0.302f, 0.203f, 0.704f };
			stage.m_value = before;
			stage.m_trace = {};
			stage.click(mid(stage.part(ui_part::field, 1 + channel)));
			stage.type(std::to_string(i));
			stage.press(VK_TAB);
			auto expected = before;
			const bool shown = byte_of((&expected.m_r)[channel]) == i;
			if (!shown)
				(&expected.m_r)[channel] = static_cast<float>(i) / 255.f;
			FGUI_CHECK(same(stage.m_value, expected) && stage.m_trace.is(!shown, !shown, 0));
		}

	// what no byte says is left alone, also beyond the ends
	const float odd = std::numeric_limits<float>::quiet_NaN();
	for (const auto& color : { s_color{ 0.5004f, 0.1f, 0.9999f, 0.3333f }, s_color{ 4.f, -1.f, 0.5f, 2.f }, s_color{ odd, 0.5f, odd, odd } }) {
		stage.m_value = color;
		stage.m_trace = {};
		stage.frame(3);
		for (size_t field = 0; field < 5; ++field) { // opened and left
			stage.click(mid(stage.part(ui_part::field, field)));
			stage.press(VK_RETURN);
		}
		fixture.move(mid(stage.square()));
		stage.frame(3);
		FGUI_CHECK(same(stage.m_value, color) && stage.m_trace.is(0, 0, 0));
	}
	// typed as it is shown
	const s_color between{ 0.5004f, 0.1f, 0.9999f, 0.3333f };
	stage.m_value = between;
	stage.click(mid(stage.part(ui_part::field, 0)));
	stage.replace("801AFF55");
	stage.press(VK_RETURN);
	FGUI_CHECK(same(stage.m_value, between) && stage.m_trace.is(0, 0, 0));
	// changed by the application while the box is open but untouched
	stage.click(mid(stage.part(ui_part::field, 0)));
	const auto other = s_color::from_rgba8(1, 2, 3, 4);
	stage.m_value = other;
	stage.press(VK_RETURN);
	FGUI_CHECK(same(stage.m_value, other) && stage.m_trace.is(0, 0, 0));
}

// what can be typed in the box, and what it does then
FGUI_TEST(ui_color_hex) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	const auto start = s_color::from_rgba8(1, 2, 3, 77);
	stage.open_picker();
	const auto typed = [&](std::string_view text) {
		stage.m_value = start;
		stage.m_trace = {};
		stage.click(mid(stage.part(ui_part::field, 0)));
		stage.replace(text);
		stage.frame();
		FGUI_CHECK(fixture.part(ui_part::field, 0).m_editing && same(stage.m_value, start));
		const bool wrong = fixture.part(ui_part::field, 0).m_error;
		stage.press(VK_RETURN);
		return wrong;
	};
	// six keep the alpha
	FGUI_CHECK(!typed("ff8800") && is_rgb(stage.m_value, 255, 136, 0) && stage.m_value.m_a == start.m_a && stage.m_trace.is(1, 1, 0));
	FGUI_CHECK(!typed(" #FF880011 ") && is_rgb(stage.m_value, 255, 136, 0) && byte_of(stage.m_value.m_a) == 17 && stage.m_trace.is(1, 1, 0));
	// a beginning is no mistake yet, but no color either
	for (const auto text : { "", "#", "12345", "1234567" })
		FGUI_CHECK(!typed(text) && same(stage.m_value, start) && stage.m_trace.is(0, 0, 1));
	for (const auto text : { "12345g", "red", "112233445", "##1122" })
		FGUI_CHECK(typed(text) && same(stage.m_value, start) && stage.m_trace.is(0, 0, 1));

	// Escape ends the typing first, then the popup
	stage.m_trace = {};
	stage.click(mid(stage.part(ui_part::field, 0)));
	stage.replace("445566");
	FGUI_CHECK(stage.press(VK_ESCAPE) && stage.open() == 1 && same(stage.m_value, start) && stage.m_trace.is(0, 0, 1));
	FGUI_CHECK(stage.press(VK_ESCAPE) && !stage.open() && stage.m_trace.is(0, 0, 1));

	// without alpha there is no box and no bar for it, and the value of the application stays
	stage.m_alpha = false;
	stage.m_value = start;
	stage.frame();
	stage.open_picker();
	FGUI_CHECK(fixture.count(ui_part::picker_bar) == 1 && fixture.count(ui_part::field) == 5 && stage.part(ui_part::popup).width() < 250.);
	for (size_t i = 0; i < 3; ++i)
		FGUI_CHECK(fixture.part(ui_part::swatch, i).m_color.m_a == 1.f);
	FGUI_CHECK(!typed("AABBCC") && is_rgb(stage.m_value, 170, 187, 204) && stage.m_value.m_a == start.m_a);
	FGUI_CHECK(!typed("AABBCC00") && is_rgb(stage.m_value, 170, 187, 204) && stage.m_value.m_a == start.m_a);
	fixture.down(inside(stage.square(), 0.5f, 0.5f));
	stage.frame();
	stage.m_value.m_a = 0.4f; // changed meanwhile
	FGUI_CHECK(stage.press(VK_ESCAPE) && stage.m_value.m_a == 0.4f && is_rgb(stage.m_value, 170, 187, 204));
}

// two edits of it within one frame are two calls, so none of them goes unseen
FGUI_TEST(ui_color_hex_twice) {
	for (const uint8_t second_end : { uint8_t(VK_RETURN), uint8_t(VK_ESCAPE) }) {
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		stage.m_value = s_color::from_rgba8(1, 2, 3, 77);
		stage.open_picker();
		stage.click(mid(stage.part(ui_part::field, 0)));
		stage.replace("ff8800");
		fixture.key(VK_RETURN);
		fixture.key(VK_RETURN); // opens it again
		stage.replace("112233");
		fixture.key(second_end);
		stage.frame();
		FGUI_CHECK(is_rgb(stage.m_value, 255, 136, 0) && stage.m_trace.is(1, 1, 0) && stage.m_ui.output().m_redraw_after == 0.f);
		stage.frame();
		if (second_end == VK_RETURN)
			FGUI_CHECK(is_rgb(stage.m_value, 17, 34, 51) && stage.m_trace.is(2, 2, 0));
		else
			FGUI_CHECK(is_rgb(stage.m_value, 255, 136, 0) && stage.m_trace.is(1, 1, 1));
		stage.frame(40);
		FGUI_CHECK(stage.open() == 1 && !fixture.part(ui_part::field, 0).m_editing && stage.m_trace.m_committed + stage.m_trace.m_cancelled == 2);
		FGUI_CHECK(stage.m_ui.output().m_redraw_after < 0.f && !stage.m_lost);
	}
}

// what is typed is not lost with the popup (H5), but it waits for the window to come back
FGUI_TEST(ui_color_outside) {
	for (const size_t box : { 0, 2 }) {
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		stage.m_value = s_color::from_rgba8(1, 2, 3, 77);
		stage.frame();
		stage.open_picker();
		stage.click(mid(stage.part(ui_part::field, box)));
		stage.replace(box ? "136" : "ff8800");
		stage.frame();
		fixture.m_input.clear_for(input_cancel::focus_loss);
		stage.frame(3);
		FGUI_CHECK(stage.open() == 1 && stage.m_trace.is(0, 0, 0) && stage.m_ui.output().m_wants_text);
		fixture.click(nowhere);
		stage.frame();
		FGUI_CHECK(!stage.open() && stage.m_trace.is(1, 1, 0) && byte_of(stage.m_value.m_g) == 136 && byte_of(stage.m_value.m_r) == (box ? 1 : 255));
		stage.frame(2);
		FGUI_CHECK(fixture.count(ui_part::popup) == 0 && stage.m_trace.is(1, 1, 0) && stage.m_lost == 0);
	}

	// two fields: one opens in the frame in which the other one ends with something typed, and is called first
	s_stage stage;
	s_color first = s_color::from_rgba8(10, 20, 30), second = s_color::from_rgba8(40, 50, 60);
	s_ui_trace one, two;
	stage.m_draw = [&] {
		one.add(stage.m_ui.color_field("a", {}, first));
		two.add(stage.m_ui.color_field("b", {}, second));
	};
	stage.m_fixture.settle(stage);
	const auto a = mid(stage.part(ui_part::field, 0)), b = mid(stage.part(ui_part::field, 1));
	stage.click(b);
	stage.frame();
	stage.click(mid(stage.part(ui_part::field, 1))); // the hex box of b, after the field a
	stage.m_fixture.key('A', modifier_ctrl);
	stage.type("abcdef");
	stage.frame();
	one = two = {};
	stage.m_fixture.click(nowhere);
	stage.m_fixture.click(a);
	stage.frame();
	FGUI_CHECK(two.is(1, 1, 0) && is_rgb(second, 0xab, 0xcd, 0xef) && is_rgb(first, 10, 20, 30));
	stage.frame(2);
	FGUI_CHECK(stage.open() == 1 && one.is(0, 0, 0, 1) && stage.m_fixture.count(ui_part::popup) == 1 && stage.m_ui.stats().m_problem_count == 0);
	// the old color of a is that of a
	FGUI_CHECK(same(stage.m_fixture.part(ui_part::swatch, 1).m_color, first));

	// with an arrow key held in b instead, a takes the place of its popup before b is called
	for (const bool channel : { false, true }) {
		stage.click(nowhere);
		stage.frame(); // the popup of a lies over b until then
		stage.click(b);
		stage.frame();
		if (channel) {
			stage.click(mid(stage.part(ui_part::field, 2)));
			stage.press(VK_RETURN);
		}
		two = {};
		stage.m_fixture.key_down(VK_UP);
		stage.frame();
		const auto seen = second;
		stage.m_fixture.click(nowhere);
		stage.m_fixture.click(a);
		stage.frame();
		FGUI_CHECK(two.is(1, 1, 0) && same(second, seen) && stage.open() == 1);
		stage.m_fixture.key_up(VK_UP);
		stage.frame(2);
		FGUI_CHECK(two.is(1, 1, 0) && same(second, seen) && stage.m_ui.stats().m_problem_count == 0);
	}
}

// a click on the old color restores it
FGUI_TEST(ui_color_old) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	const s_color start{ 0.7001f, 0.3003f, 0.2002f, 0.5005f };
	stage.m_value = start;
	stage.frame();
	stage.open_picker();
	// the new one first, then the old one, as they are painted
	const auto shown = [&](size_t index) { return fixture.part(ui_part::swatch, index).m_color; };
	const auto old = mid(stage.part(ui_part::swatch, 1));
	FGUI_CHECK(same(shown(0), start) && same(shown(1), start) && stage.part(ui_part::swatch, 0).m_left == stage.part(ui_part::swatch, 1).m_right);
	stage.click(old);
	FGUI_CHECK(stage.m_trace.is(0, 0, 0)); // nothing to restore

	stage.click(inside(stage.square(), 0.2f, 0.2f));
	stage.click(inside(stage.bar(1), 0.5f, 0.9f));
	FGUI_CHECK(stage.m_trace.is(2, 2, 0) && same(shown(0), stage.m_value) && same(shown(1), start) && !same(stage.m_value, start));
	stage.click(old);
	FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(3, 3, 0) && stage.open() == 1 && same(shown(0), start));

	// opened again it is the one of now
	stage.click(inside(stage.square(), 0.2f, 0.2f));
	stage.click(nowhere);
	stage.open_picker();
	FGUI_CHECK(same(shown(1), stage.m_value) && !same(shown(1), start));
}

// everything without a mouse
FGUI_TEST(ui_color_keys) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	auto& state = stage.m_state;
	stage.press(VK_TAB);
	stage.press(VK_TAB);
	FGUI_CHECK(!stage.press(VK_RIGHT) && !stage.press(VK_DOWN) && !stage.open());
	FGUI_CHECK(stage.press(VK_RETURN) && stage.open() == 1);
	stage.frame();
	stage.m_trace = {};
	// square, hue, alpha, old, hex, four channels, and round
	for (size_t i = 0; i < 9; ++i) {
		FGUI_CHECK(state.m_focus == stage.id(i) && fixture.count(ui_part::focus) == 1);
		FGUI_CHECK(stage.press(VK_TAB));
	}
	FGUI_CHECK(state.m_focus == stage.id(0) && stage.press(VK_TAB, modifier_shift) && state.m_focus == stage.id(8) && stage.press(VK_TAB) && stage.m_trace.is(0, 0, 0));

	// from 200, 100, 50: saturation 0.75, value 0.784
	const auto place = [&] { return stage.hsv(); };
	const auto before = place();
	FGUI_CHECK(stage.press(VK_RIGHT) && near_to(place().m_saturation, before.m_saturation + 0.01, 1e-4) && stage.m_trace.is(1, 1, 0));
	FGUI_CHECK(stage.press(VK_UP) && near_to(place().m_value, before.m_value + 0.01, 1e-4) && stage.press(VK_NEXT) && near_to(place().m_value, before.m_value - 0.09, 1e-4));
	FGUI_CHECK(stage.press(VK_HOME) && place().m_saturation == 0.f && stage.press(VK_END) && place().m_saturation == 1.f && near_to(place().m_hue, before.m_hue, 1e-4));
	FGUI_CHECK(stage.press(VK_LEFT) && near_to(place().m_saturation, 0.99, 1e-4));

	// held: one save, or none with Escape
	stage.m_trace = {};
	const auto start = stage.m_value;
	fixture.key_down(VK_DOWN);
	stage.frame();
	for (int i = 0; i < 5; ++i) {
		fixture.key_down(VK_DOWN, 0, true);
		stage.frame();
	}
	FGUI_CHECK(stage.m_trace.is(6, 0, 0));
	fixture.key_down(VK_ESCAPE);
	stage.frame();
	FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(7, 0, 1) && stage.open() == 1);
	fixture.key_up(VK_ESCAPE);
	fixture.key_down(VK_DOWN, 0, true);
	fixture.key_up(VK_DOWN);
	stage.frame();
	FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(7, 0, 1));
	fixture.key_down(VK_DOWN);
	fixture.key_down(VK_DOWN, 0, true);
	stage.frame();
	fixture.key_up(VK_DOWN);
	stage.frame();
	FGUI_CHECK(stage.m_trace.is(8, 1, 1));

	// the bars: up and down as the marker goes
	stage.press(VK_TAB);
	const float hue = place().m_hue;
	FGUI_CHECK(stage.press(VK_DOWN) && near_to(place().m_hue, hue + 0.01, 1e-4) && stage.press(VK_RIGHT) && near_to(place().m_hue, hue + 0.02, 1e-4) && stage.press(VK_UP) && stage.press(VK_LEFT) && near_to(place().m_hue, hue, 1e-4));
	FGUI_CHECK(stage.press(VK_TAB) && stage.press(VK_DOWN) && byte_of(stage.m_value.m_a) == 252 && stage.press(VK_LEFT) && byte_of(stage.m_value.m_a) == 249 && stage.press(VK_RIGHT) && stage.press(VK_UP) && byte_of(stage.m_value.m_a) == 255);
	FGUI_CHECK(stage.press(VK_END) && stage.m_value.m_a == 0.f && stage.press(VK_HOME) && stage.m_value.m_a == 1.f);

	// the old color, then hex, then a channel with arrows and typed
	FGUI_CHECK(stage.press(VK_TAB) && stage.press(VK_RETURN) && is_rgb(stage.m_value, 200, 100, 50));
	fixture.key(VK_TAB);
	stage.type("102030");
	fixture.key(VK_TAB);
	stage.frame();
	FGUI_CHECK(is_rgb(stage.m_value, 16, 32, 48) && state.m_focus == stage.id(5));
	stage.m_trace = {};
	FGUI_CHECK(stage.press(VK_UP) && is_rgb(stage.m_value, 17, 32, 48) && stage.press(VK_PRIOR) && is_rgb(stage.m_value, 27, 32, 48) && stage.m_trace.is(2, 2, 0));
	stage.type("9");
	FGUI_CHECK(stage.press(VK_RETURN) && is_rgb(stage.m_value, 9, 32, 48) && state.m_focus == stage.id(5));
	FGUI_CHECK(stage.press(VK_RETURN) && fixture.part(ui_part::field, 1).m_editing && stage.press(VK_ESCAPE) && stage.open() == 1);
	// Escape gives back what an arrow changed, to the last bit
	stage.m_value.m_r = 0.5003f;
	stage.frame();
	fixture.key_down(VK_UP);
	stage.frame();
	FGUI_CHECK(byte_of(stage.m_value.m_r) == 129 && stage.press(VK_ESCAPE) && stage.m_value.m_r == 0.5003f && stage.open() == 1);
	fixture.key_up(VK_UP);
	stage.frame();
	// Tab changes nothing, Escape closes and the focus is where it was
	FGUI_CHECK(stage.press(VK_ESCAPE) && !stage.open() && state.m_focus == c_ui_key("c").hash(scope_hash("w", 0)));

	// closed while an arrow of a channel or the square is held: that counts
	for (const size_t box : { 1, 0 }) {
		stage.frame();
		stage.open_picker();
		if (box)
			stage.click(mid(stage.part(ui_part::field, 1)));
		stage.press(VK_RETURN);
		stage.m_trace = {};
		fixture.key_down(VK_UP);
		stage.frame();
		const auto seen = stage.m_value;
		fixture.down(nowhere);
		fixture.up(nowhere);
		stage.frame();
		FGUI_CHECK(stage.m_trace.is(1, 1, 0) && same(stage.m_value, seen) && !stage.open());
		fixture.key_up(VK_UP);
		stage.frame(2);
		FGUI_CHECK(stage.m_trace.is(1, 1, 0) && same(stage.m_value, seen));
	}
}

// a key and the pointer at once are one change
FGUI_TEST(ui_color_both) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	const auto start = stage.m_value;
	stage.open_picker();
	for (const bool escape : { false, true }) {
		stage.m_value = start;
		stage.frame();
		stage.m_trace = {};
		fixture.key_down(VK_RIGHT);
		stage.frame();
		fixture.down(inside(stage.square(), 0.5f, 0.5f));
		stage.frame();
		const auto seen = stage.m_value;
		fixture.key_down(VK_RIGHT, 0, true); // the pointer has it
		stage.frame();
		FGUI_CHECK(same(seen, stage.m_value) && stage.m_trace.is(2, 0, 0));
		if (escape)
			fixture.key(VK_ESCAPE);
		fixture.key_up(VK_RIGHT);
		stage.frame();
		fixture.up(inside(stage.square(), 0.5f, 0.5f));
		stage.frame();
		FGUI_CHECK(escape ? same(stage.m_value, start) && stage.m_trace.is(3, 0, 1) : same(stage.m_value, seen) && stage.m_trace.is(2, 1, 0));
	}
}

// a marker that is only touched does not move by a key either
FGUI_TEST(ui_color_touched) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	stage.open_picker();
	fixture.key_down(VK_RIGHT);
	stage.frame();
	fixture.down(mid(stage.marker(0)));
	stage.frame();
	const auto seen = stage.m_value;
	for (int i = 0; i < 5; ++i)
		fixture.key_down(VK_RIGHT, 0, true);
	stage.frame();
	FGUI_CHECK(same(stage.m_value, seen));
	fixture.up(mid(stage.marker(0)));
	fixture.key_up(VK_RIGHT);
	stage.frame();
	FGUI_CHECK(same(stage.m_value, seen) && stage.m_trace.is(1, 1, 0));
}

// a host that keeps bytes and decodes them in its own way gives back other bits than were written
FGUI_TEST(ui_color_host_bytes) {
	for (const bool own_way : { false, true }) {
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		uint8_t bytes[4] = { 255, 153, 0, 255 };
		int differ = 0;
		stage.m_draw = [&] {
			float* const channels[] = { &stage.m_value.m_r, &stage.m_value.m_g, &stage.m_value.m_b, &stage.m_value.m_a };
			for (int i = 0; i < 4; ++i) {
				const float decoded = own_way ? static_cast<float>(bytes[i]) * (1.f / 255.f) : static_cast<float>(bytes[i]) / 255.f;
				differ += decoded != static_cast<float>(bytes[i]) / 255.f;
				*channels[i] = decoded;
			}
			stage.m_trace.add(stage.m_ui.color_field("c", "Color", stage.m_value));
			for (int i = 0; i < 4; ++i)
				bytes[i] = static_cast<uint8_t>(byte_of(*channels[i]));
		};
		stage.frame(2);
		stage.open_picker();
		const auto square = stage.square();
		const auto hue_is = [&](double hue) { return near_to(stage.hsv().m_hue, hue, 1e-4); };
		fixture.down(inside(square, 0.9f, 0.1f));
		stage.frame();
		const float saturation = stage.hsv().m_saturation;
		// through the dark, where the bytes tell another hue, through grey, and back
		for (const auto& at : { s_pointf(0.9f, 0.5f), s_pointf(0.9f, 0.99f), s_pointf(0.9f, 0.994f), s_pointf(0.9f, 0.997f), s_pointf(0.9f, 2.f), s_pointf(-1.f, 0.5f), s_pointf(0.02f, 0.5f), s_pointf(0.9f, 0.1f) }) {
			fixture.move(inside(square, at.m_x, at.m_y));
			stage.frame(2);
			FGUI_CHECK(hue_is(0.1));
		}
		fixture.up(inside(square, 0.9f, 0.1f));
		stage.frame(2);
		FGUI_CHECK(hue_is(0.1) && stage.hsv().m_saturation == saturation && bytes[0] == 230 && bytes[1] == 147 && bytes[2] == 23 && stage.m_trace.m_committed == 1);
		FGUI_CHECK((differ != 0) == own_way);

		// one byte of the host is another color. alpha has no say in the hue
		for (int i = 0; i < 3; ++i) {
			const auto before = stage.hsv();
			bytes[i] = static_cast<uint8_t>(bytes[i] + 1);
			stage.frame();
			const auto after = stage.hsv();
			FGUI_CHECK(before.m_hue != after.m_hue || before.m_saturation != after.m_saturation || before.m_value != after.m_value);
		}
		fixture.down(inside(stage.bar(0), 0.5f, 0.1f));
		fixture.up(inside(stage.bar(0), 0.5f, 0.1f));
		stage.frame();
		fixture.down(inside(square, 0.9f, 0.1f));
		fixture.up(inside(square, 0.9f, 0.994f));
		stage.frame(2);
		const double picked = stage.hsv().m_hue;
		bytes[3] = 77;
		stage.frame(2);
		FGUI_CHECK(near_to(picked, 0.1, 0.004) && hue_is(picked) && bytes[3] == 77);
	}
}

// a channel that shows the number already is not written, whatever lies behind it
FGUI_TEST(ui_color_channel_shown) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	stage.open_picker();
	const s_color between{ 0.5004f, 0.1f, 0.9999f, 0.3333f }, wild{ 4.f, 4.f, 4.f, 4.f };
	const char* const shown[] = { "128", "26", "255", "85" };
	for (size_t i = 0; i < 4; ++i) {
		stage.m_value = between;
		stage.m_trace = {};
		stage.click(mid(stage.part(ui_part::field, 1 + i)));
		stage.type(shown[i]);
		stage.press(VK_RETURN);
		FGUI_CHECK(same(stage.m_value, between) && stage.m_trace.is(0, 0, 0));
		// there and back while keys are held is no change either
		fixture.key_down(VK_DOWN);
		stage.frame();
		FGUI_CHECK(!same(stage.m_value, between));
		fixture.key_down(VK_UP);
		stage.frame();
		fixture.key_up(VK_DOWN);
		fixture.key_up(VK_UP);
		stage.frame();
		FGUI_CHECK(same(stage.m_value, between) && stage.m_trace.is(2, 0, 0));

		stage.m_value = wild; // shows 255
		stage.m_trace = {};
		FGUI_CHECK(stage.press(VK_UP) && same(stage.m_value, wild) && stage.m_trace.is(0, 0, 0));
		FGUI_CHECK(stage.press(VK_DOWN) && byte_of((&stage.m_value.m_r)[i]) == 254 && stage.m_trace.is(1, 1, 0));
	}
}

// the picker moves in the frame of a press on a channel: the press opens the box that it was aimed at, and changes no number
FGUI_TEST(ui_color_moved_press) {
	for (const int how : { 0, 1, 2 }) { // a row above is hidden, that while another box is typed in, a wheel turn
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		bool above = true;
		stage.m_draw = [&] {
			if (above)
				stage.m_ui.button("above", "Above");
			const auto result = stage.m_ui.color_field("c", "Color", stage.m_value);
			FGUI_CHECK(!(result.m_committed && result.m_cancelled));
			stage.m_trace.add(result);
		};
		const auto bounds_of = [&](size_t part) {
			for (const auto& record : stage.m_state.m_last)
				if (record.m_id == stage.id(part))
					return record.m_bounds;
			return s_rectf{};
		};
		constexpr size_t r = 5, g = 6;
		if (how == 2)
			fixture.m_backend->m_height = 230;
		stage.open_picker();
		if (how == 2) {
			fixture.wheel(mid(stage.part(ui_part::popup)), -5.f);
			stage.frame(2);
		}
		if (how == 1) {
			stage.click(mid(bounds_of(r)));
			stage.type("136");
			stage.frame();
		}
		const auto start = stage.m_value;
		const auto at = mid(bounds_of(g));
		if (how == 2)
			fixture.wheel(at, 5.f);
		fixture.down(at);
		above = how == 2;
		stage.frame();
		FGUI_CHECK(!bounds_of(g).empty() && !bounds_of(g).contains(at) && stage.m_state.m_exclusive.m_id == stage.id(g));
		FGUI_CHECK(stage.m_value.m_g == start.m_g && byte_of(stage.m_value.m_r) == (how == 1 ? 136 : 200) && stage.m_trace.is(how == 1, how == 1, 0));
		fixture.move({ at.m_x + 9.f, at.m_y });
		stage.frame();
		fixture.up({ at.m_x + 9.f, at.m_y });
		stage.frame(2);
		FGUI_CHECK(stage.m_value.m_g == start.m_g && stage.m_trace.is(how == 1, how == 1, 0) && !stage.m_state.m_drag.m_id);
		stage.type("7");
		stage.press(VK_RETURN);
		FGUI_CHECK(byte_of(stage.m_value.m_g) == 7 && stage.m_trace.is(1 + (how == 1), 1 + (how == 1), 0) && !stage.m_lost && stage.open() == 1);
	}
}

// closed and opened again within a frame: the new picker has nothing of the old one, and the slider that is pressed meanwhile keeps its drag
FGUI_TEST(ui_color_reopened) {
	for (const bool slider_first : { true, false })
		for (const int how : { 0, 1, 2, 3, 4, 5, 6 }) { // on the square: held after a key, held, waits behind what is typed, new, released, an arrow. and typed
			s_color_stage stage;
			auto& fixture = stage.m_fixture;
			float number = 5.f;
			s_ui_trace slider;
			stage.m_draw = [&] {
				if (slider_first)
					slider.add(stage.m_ui.slider("s", {}, number, { 0.f, 100.f }));
				const auto result = stage.m_ui.color_field("c", "Color", stage.m_value);
				FGUI_CHECK(!(result.m_committed && result.m_cancelled));
				stage.m_trace.add(result);
				if (!slider_first)
					slider.add(stage.m_ui.slider("s", {}, number, { 0.f, 100.f }));
			};
			if (!slider_first)
				stage.m_bounds = s_rectf::from_edges(40.f, 360.f, 440.f, 560.f); // it opens above, or it would cover the slider
			stage.frame(3);
			const auto track = stage.part(ui_part::track);
			stage.click(mid(stage.part(ui_part::field, slider_first ? 1 : 0))); // the other one is the value of the slider
			stage.frame();
			FGUI_CHECK(stage.open() == 1 && fixture.count(ui_part::picker_square) == 1);
			const auto on_square = inside(stage.square(), 0.3f, 0.7f);
			const auto hex = [&] {
				for (const auto& record : stage.m_state.m_last)
					if (record.m_id == stage.id(4))
						return mid(record.m_bounds);
				return nowhere;
			}();
			if (how == 0)
				fixture.key(VK_UP);
			if (how == 2 || how == 5) {
				stage.click(hex);
				stage.frame();
				stage.replace("018803");
				if (how == 2)
					stage.frame();
			}
			stage.m_trace = {};
			if (how == 6)
				fixture.key_down(VK_UP);
			else if (how != 5)
				fixture.down(on_square);
			if (how < 2 || how == 4)
				stage.frame(1 + (how == 0));
			if (how == 4) {
				fixture.move(inside(stage.square(), 0.9f, 0.1f));
				fixture.up(inside(stage.square(), 0.9f, 0.1f));
			}
			auto wanted = stage.m_value;
			const int before = stage.m_trace.m_committed;
			fixture.down(nowhere, 1); // closes it
			fixture.up(nowhere, 1);
			fixture.up(nowhere);
			fixture.key(VK_SPACE);
			fixture.down(inside(track, 0.8f, 0.5f));
			stage.frame();
			if (how == 2 || how == 5) {
				FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3));
				wanted = stage.m_value;
				stage.frame();
			}
			if (how == 4) {
				FGUI_CHECK(near_to(stage.hsv().m_saturation, 0.9) && near_to(stage.hsv().m_value, 0.9));
				wanted = stage.m_value;
				stage.frame(); // what comes after a release waits
			}
			if (how == 6) {
				FGUI_CHECK(!same(stage.m_value, wanted));
				wanted = stage.m_value;
			}
			const int commits = before + (how != 3);
			FGUI_CHECK(same(stage.m_value, wanted) && stage.m_trace.m_committed == commits && !stage.m_trace.m_cancelled && stage.open() == 1);
			FGUI_CHECK(number > 70.f && slider.is(1, 0, 0) && stage.m_state.m_drag.m_id && stage.m_state.m_drag.m_id == stage.m_state.m_press);
			fixture.move(inside(track, 0.4f, 0.5f));
			stage.frame();
			FGUI_CHECK(number > 30.f && number < 50.f && slider.is(2, 0, 0));
			fixture.up(inside(track, 0.4f, 0.5f));
			stage.frame(3);
			FGUI_CHECK(slider.is(2, 1, 0) && same(stage.m_value, wanted) && stage.m_trace.m_committed == commits && !stage.m_lost && !stage.m_state.m_drag.m_id);
		}
}

// a press after a cancel in the same frame is the next change: with m_cancelled comes the old color
FGUI_TEST(ui_color_cancel_final) {
	for (const bool key : { false, true }) {
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		stage.open_picker();
		const auto start = stage.m_value;
		if (key)
			fixture.key_down(VK_DOWN);
		fixture.down(inside(stage.square(), 0.4f, 0.6f));
		stage.frame();
		FGUI_CHECK(!same(stage.m_value, start) && stage.m_trace.is(1, 0, 0, stage.m_trace.m_activated));
		fixture.m_input.cancel(input_cancel::capture_loss);
		fixture.down(inside(stage.square(), 0.9f, 0.1f));
		stage.frame();
		FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.m_cancelled == 1 && !stage.m_trace.m_committed && stage.m_ui.output().m_redraw_after == 0.f);
		stage.frame();
		fixture.up(inside(stage.square(), 0.9f, 0.1f));
		stage.frame();
		FGUI_CHECK(near_to(stage.hsv().m_saturation, 0.9) && near_to(stage.hsv().m_value, 0.9) && stage.m_trace.m_cancelled == 1 && stage.m_trace.m_committed == 1 && !stage.m_lost);
	}
}

// the release of the square waits behind a key that is let go of in a channel: where it was counts, not where the frame before ended
FGUI_TEST(ui_color_release_waits) {
	s_color_stage stage;
	auto& fixture = stage.m_fixture;
	stage.open_picker();
	stage.click(mid(stage.part(ui_part::field, 2)));
	stage.press(VK_RETURN);
	fixture.key_down(VK_UP);
	stage.frame();
	fixture.down(inside(stage.square(), 0.5f, 0.5f));
	stage.frame(2);
	stage.m_trace = {};
	fixture.key_up(VK_UP);
	fixture.move(inside(stage.square(), 0.9f, 0.1f));
	fixture.up(inside(stage.square(), 0.9f, 0.1f));
	stage.frame(3);
	FGUI_CHECK(near_to(stage.hsv().m_saturation, 0.9) && near_to(stage.hsv().m_value, 0.9) && stage.m_trace.m_committed == 1 && !stage.m_trace.m_cancelled && !stage.m_lost);
}

// alpha is switched off under a change of it: back to before, and told
FGUI_TEST(ui_color_alpha_off) {
	const s_color start{ 0.7001f, 0.3003f, 0.2002f, 0.5005f };
	for (const int what : { 0, 1, 2 }) { // the bar by the pointer and by a key, the box by a key
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		stage.m_value = start;
		stage.frame();
		stage.open_picker();
		if (what == 0) {
			fixture.down(inside(stage.bar(1), 0.5f, 0.9f));
		} else {
			for (int i = 0; i < (what == 1 ? 2 : 8); ++i)
				stage.press(VK_TAB);
			fixture.key_down(VK_DOWN);
		}
		stage.frame();
		FGUI_CHECK(stage.m_value.m_a != start.m_a && stage.m_trace.is(1, 0, 0));
		stage.m_alpha = false;
		stage.frame();
		FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(2, 0, 1) && stage.m_lost == 0 && stage.open() == 1);
		fixture.move(nowhere);
		fixture.up(nowhere);
		fixture.key_up(VK_DOWN);
		stage.frame(2);
		stage.m_alpha = true;
		stage.frame(2);
		FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(2, 0, 1) && stage.m_lost == 0);
	}
}

// what was committed stays. a change that begins in the same frame starts from it, one frame later
FGUI_TEST(ui_color_final) {
	const auto start = s_color::from_rgba8(1, 2, 3, 77);
	const auto prepare = [&](s_color_stage& stage, size_t box, std::string_view text) {
		stage.m_value = start;
		stage.frame();
		stage.open_picker();
		if (!text.empty()) {
			stage.click(mid(stage.part(ui_part::field, box)));
			stage.replace(text);
			stage.frame();
		}
		stage.m_trace = {};
	};
	// typed, and a press on the square ends that
	for (const size_t box : { 0, 2 })
		for (const bool all : { false, true }) {
			s_color_stage stage;
			auto& fixture = stage.m_fixture;
			prepare(stage, box, box ? "136" : "018803");
			fixture.down(inside(stage.square(), 0.5f, 0.5f));
			if (all)
				fixture.up(inside(stage.square(), 0.5f, 0.5f));
			stage.frame();
			FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3) && stage.m_trace.is(1, 1, 0) && stage.m_ui.output().m_redraw_after == 0.f);
			stage.frame();
			FGUI_CHECK(!is_rgb(stage.m_value, 1, 136, 3) && stage.m_trace.is(2, 1 + all, 0) && near_to(stage.hsv().m_saturation, 0.5));
			stage.press(VK_ESCAPE);
			FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3) == !all && stage.m_trace.is(2 + !all, 1 + all, !all) && stage.m_lost == 0);
		}
	// Escape, or the focus lost, in the same frame as all of it
	for (const bool escape : { true, false }) {
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "018803");
		fixture.down(inside(stage.square(), 0.5f, 0.5f));
		if (escape)
			fixture.key(VK_ESCAPE);
		else
			fixture.m_input.clear_for(input_cancel::focus_loss);
		stage.frame(3);
		FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3) && stage.m_trace.m_committed == 1 && stage.m_lost == 0 && stage.m_state.m_delayed.empty());
	}
	// the mouse lost there: the popup stays, but the press that waited is gone
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "018803");
		fixture.down(inside(stage.square(), 0.5f, 0.5f));
		fixture.m_input.cancel(input_cancel::capture_loss);
		stage.frame(3);
		FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3) && stage.m_trace.is(1, 1, 0) && stage.open() == 1 && stage.m_state.m_delayed.empty());
	}
	// a program that sleeps is woken for the press that waits, without anything else that moves
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		auto style = stage.m_ui.style();
		style.m_motion.m_enabled = false;
		stage.m_ui.set_style(style);
		prepare(stage, 0, "");
		const auto at = inside(stage.square(), 0.5f, 0.5f);
		fixture.move(at);
		stage.frame(3);
		FGUI_CHECK(stage.m_ui.output().m_redraw_after < 0.f);
		fixture.down(at);
		fixture.up(at);
		stage.frame();
		FGUI_CHECK(stage.m_ui.output().m_redraw_after < 0.f && stage.m_trace.is(1, 1, 0));
		stage.m_value = start;
		fixture.down(at);
		fixture.up(at);
		fixture.down(at);
		stage.frame();
		FGUI_CHECK(stage.m_ui.output().m_redraw_after == 0.f && stage.m_trace.is(2, 2, 0));
	}
	// an arrow in a channel, and the popup closed in the same frame
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "");
		stage.click(mid(stage.part(ui_part::field, 1)));
		stage.press(VK_RETURN);
		stage.m_trace = {};
		fixture.key_down(VK_UP);
		fixture.down(nowhere);
		stage.frame();
		FGUI_CHECK(is_rgb(stage.m_value, 2, 2, 3) && stage.m_trace.is(1, 1, 0) && !stage.open());
		stage.frame(2);
		FGUI_CHECK(is_rgb(stage.m_value, 2, 2, 3) && stage.m_trace.is(1, 1, 0) && stage.m_lost == 0);
	}
	// two drags in one frame, and Escape for the second
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "");
		fixture.down(inside(stage.square(), 0.98f, 0.02f));
		fixture.up(inside(stage.square(), 0.98f, 0.02f));
		fixture.down(inside(stage.bar(1), 0.5f, 0.5f));
		stage.frame();
		const auto first = stage.m_value;
		FGUI_CHECK(byte_of(first.m_b) > 240 && first.m_a == start.m_a && stage.m_trace.is(1, 1, 0));
		stage.frame();
		FGUI_CHECK(byte_of(stage.m_value.m_a) == 128 && stage.m_trace.is(2, 1, 0));
		stage.press(VK_ESCAPE);
		FGUI_CHECK(same(stage.m_value, first) && stage.m_trace.is(3, 1, 1));
	}
	// the old color, and a drag right after the click
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "");
		stage.click(inside(stage.square(), 0.2f, 0.2f));
		stage.m_trace = {};
		fixture.click(mid(stage.part(ui_part::swatch, 1)));
		fixture.down(inside(stage.square(), 0.5f, 0.5f));
		stage.frame();
		FGUI_CHECK(same(stage.m_value, start) && stage.m_trace.is(1, 1, 0));
		stage.frame();
		FGUI_CHECK(!same(stage.m_value, start) && stage.press(VK_ESCAPE) && same(stage.m_value, start) && stage.m_trace.is(3, 1, 1));
	}
	// an arrow is held while something else is typed: it ended when the focus left
	for (const size_t from : { 0, 1 }) { // square, R
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "");
		if (from) {
			stage.click(mid(stage.part(ui_part::field, 1)));
			stage.press(VK_RETURN);
		}
		fixture.key_down(VK_UP);
		stage.frame();
		const auto stepped = stage.m_value;
		stage.click(mid(stage.part(ui_part::field, 0)));
		FGUI_CHECK(same(stage.m_value, stepped) && stage.m_trace.is(1, 1, 0));
		stage.replace("445566");
		stage.press(VK_RETURN);
		FGUI_CHECK(is_rgb(stage.m_value, 0x44, 0x55, 0x66) && stage.m_trace.is(2, 2, 0));
		stage.press(VK_ESCAPE);
		fixture.key_up(VK_UP);
		stage.frame();
		FGUI_CHECK(is_rgb(stage.m_value, 0x44, 0x55, 0x66) && stage.m_trace.is(2, 2, 0) && stage.m_lost == 0);
	}
	// from an arrow in R to the square: R is saved before the drag, not in the middle of it
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "");
		stage.click(mid(stage.part(ui_part::field, 1)));
		stage.press(VK_RETURN);
		fixture.key_down(VK_UP);
		stage.frame();
		const auto stepped = stage.m_value;
		stage.m_trace = {};
		fixture.down(inside(stage.square(), 0.5f, 0.5f));
		stage.frame();
		FGUI_CHECK(same(stage.m_value, stepped) && stage.m_trace.is(0, 1, 0));
		stage.frame();
		fixture.key_up(VK_UP);
		stage.frame();
		FGUI_CHECK(!same(stage.m_value, stepped) && stage.m_trace.is(1, 1, 0) && stage.press(VK_ESCAPE) && same(stage.m_value, stepped) && stage.m_trace.is(2, 1, 1));
	}
}

// the application closes the popup around it, or opens another one instead: what is typed and held counts
FGUI_TEST(ui_color_closed_by_host) {
	for (const int what : { 0, 1, 2 }) // hex, G, square
		for (const bool before : { true, false }) {
			s_stage stage;
			auto& ui = stage.m_ui;
			s_color value = s_color::from_rgba8(1, 2, 3, 77);
			s_ui_trace trace;
			bool closes = false;
			int lost = 0;
			stage.m_draw = [&] {
				if (before) {
					if (ui.button("o", "Open").m_activated)
						ui.open_popup("p");
					if (auto popup = ui.popup("p")) {
						if (std::exchange(closes, false))
							ui.close_popup();
						trace.add(ui.color_field("c", {}, value));
					}
				} else {
					trace.add(ui.color_field("c", {}, value));
					if (std::exchange(closes, false))
						ui.open_popup("p");
					if (auto popup = ui.popup("p"))
						ui.button("x", "Other");
				}
			};
			const auto frame = [&](int count = 1) {
				for (int i = 0; i < count; ++i) {
					stage.frame();
					lost += ui.output().m_lost_id != 0;
				}
			};
			stage.m_fixture.settle(stage);
			if (before) {
				stage.click(mid(stage.part(ui_part::button)));
				frame(3);
			}
			stage.click(mid(stage.part(ui_part::field, stage.m_fixture.count(ui_part::field) - 1)));
			frame(2);
			trace = {};
			if (what == 2) {
				stage.m_fixture.down(inside(stage.part(ui_part::picker_square), 0.5f, 0.5f));
			} else {
				stage.click(mid(stage.part(ui_part::field, what ? 2 : 0)));
				stage.m_fixture.key('A', modifier_ctrl);
				stage.type(what ? "136" : "018803");
			}
			frame();
			const auto seen = value;
			closes = true;
			frame(4);
			FGUI_CHECK(trace.m_committed == 1 && trace.m_cancelled == 0 && (what == 2 ? same(value, seen) : is_rgb(value, 1, 136, 3)));
			// a drag is reported as lost before anybody knows that its popup only closed
			FGUI_CHECK(lost == (what == 2 && !before) && !ui.output().m_wants_text && ui.stats().m_problem_count == 0 && stage.open() == !before);
		}
}

// with an open picker, and with a recording: nothing is measured, allocated or asked for (L29)
FGUI_TEST(ui_capture_quiet) {
	for (const int which : { 0, 1, 2, 3 }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.m_ui;
		s_color color = s_color::from_rgba8(200, 100, 50, 80);
		s_ui_shortcut key{ 'K', modifier_ctrl | modifier_shift };
		stage.m_bounds = s_rectf::from_edges(10, 10, 790, 590);
		stage.m_draw = [&] {
			ui.color_field("c", "Color", color);
			ui.color_field("d", {}, color, false);
			ui.keybind("k", "Shortcut", key);
		};
		fixture.settle(stage);
		if (which == 1)
			stage.click(mid(stage.part(ui_part::field, 0)));
		if (which >= 2)
			stage.click(mid(stage.part(ui_part::field, 2)));
		if (which == 3)
			fixture.key_down(VK_CONTROL);
		stage.frame(40);
		FGUI_CHECK(stage.open() == (which == 1) && (stage.m_state.m_exclusive.m_id != 0) == (which >= 2));
		fixture.m_log = fixture.m_backend->m_keep = false;
		fixture.m_parts.clear();
#ifdef _DEBUG
		_CrtMemState before{}, after{};
		_CrtMemCheckpoint(&before);
#endif
		for (int i = 0; i < 60; ++i) {
			stage.frame();
			FGUI_CHECK(ui.stats().m_measured == 0 && ui.output().m_redraw_after < 0.f && ui.stats().m_problem_count == 0);
		}
#ifdef _DEBUG
		_CrtMemCheckpoint(&after);
		FGUI_CHECK(after.lTotalCount == before.lTotalCount);
#endif
	}
}

// shortcuts --------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_key_text) {
	const auto text = [](uint8_t key, int modifiers = 0) { return std::string(std::string_view(shortcut_text({ key, static_cast<uint8_t>(modifiers) }))); };
	FGUI_CHECK(text(0) == "None" && text(0, modifier_ctrl) == "None" && text('K') == "K" && text('7') == "7");
	FGUI_CHECK(text('K', modifier_ctrl) == "Ctrl + K" && text(VK_F12, modifier_shift | modifier_alt) == "Alt + Shift + F12" && text(VK_F1) == "F1" && text(VK_F24) == "F24");
	FGUI_CHECK(text(VK_CONTROL) == "Ctrl" && text(VK_LCONTROL) == "Ctrl" && text(VK_RMENU) == "Alt" && text(VK_CONTROL, modifier_ctrl) == "Ctrl");
	FGUI_CHECK(text(VK_NUMPAD0) == "Num 0" && text(VK_MBUTTON) == "Middle mouse" && text(VK_XBUTTON2, modifier_ctrl) == "Ctrl + Mouse 5" && text(VK_PRIOR) == "Page Up" && text(0xff) == "Key 255");
	FGUI_CHECK(text(VK_BROWSER_BACK) == "Browser Back" && text(VK_BROWSER_HOME, modifier_ctrl) == "Ctrl + Browser Home" && text(VK_SLEEP) == "Sleep" && text(VK_KANA) == "Kana" && text(VK_CONVERT) == "Convert");
	FGUI_CHECK(text(VK_LAUNCH_MAIL) == "Mail" && text(VK_MEDIA_PLAY_PAUSE) == "Play" && text(0xf0) == "Alphanumeric" && text(0xf2) == "Hiragana" && text(0x0a) == "Key 10");
	// every key has one, that fits and that the fonts can show
	for (int key = 1; key < 256; ++key) {
		const auto all = shortcut_text({ static_cast<uint8_t>(key), modifier_ctrl | modifier_shift | modifier_alt | modifier_super });
		const std::string_view view = all;
		FGUI_CHECK(view.size() > 2 && view.size() < std::size(all.m_text) && !all.m_text[all.m_size] && view.back() != ' ');
		for (const char c : text(static_cast<uint8_t>(key)))
			FGUI_CHECK(static_cast<uint8_t>(c) >= ' ' && static_cast<uint8_t>(c) < 0xc4);
	}
}

namespace {
	struct s_key_stage : s_stage {
		s_ui_shortcut m_value{ 'Q', modifier_ctrl };
		s_ui_keybind_desc m_desc;
		bool m_shown = true, m_off = false;
		s_ui_trace m_trace;
		int m_others = 0, m_lost = 0, m_contexts = 0;
		uint8_t m_taken = 0; // key that the application refuses

		s_key_stage() {
			m_desc.m_accept = [](s_ui_shortcut shortcut, void* user) { return shortcut.m_key != static_cast<s_key_stage*>(user)->m_taken; };
			m_desc.m_user = this;
			m_draw = [this] {
				m_others += m_ui.button("above", "Above").m_activated;
				if (m_shown) {
					auto locked = m_ui.disabled(m_off);
					const auto result = m_ui.keybind("k", "Shortcut", m_value, m_desc);
					FGUI_CHECK(!(result.m_committed && result.m_cancelled));
					m_trace.add(result);
					m_contexts += result.m_context;
				}
				m_others += m_ui.button("below", "Below").m_activated;
			};
			m_fixture.settle(*this);
		}
		void frame(int count = 1) {
			for (int i = 0; i < count; ++i) {
				s_stage::frame();
				m_lost += m_ui.output().m_lost_id != 0;
			}
		}
		s_pointf box() const { return m_fixture.middle(ui_part::field); }
		bool records() const { return m_state.m_exclusive.m_id != 0 && m_fixture.part(ui_part::field).m_selected; }
		void record() {
			click(box());
			FGUI_CHECK(records() && m_ui.output().m_wants_keyboard && !m_ui.output().m_wants_text);
			m_trace = {};
		}
		bool has(uint8_t key, int modifiers = 0) const { return m_value == s_ui_shortcut{ key, static_cast<uint8_t>(modifiers) }; }
	};
}

// they collect while they go down, and the first release takes them
FGUI_TEST(ui_key_capture) {
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	stage.record();
	fixture.key_down(VK_CONTROL);
	stage.frame(3);
	fixture.key_down(VK_SHIFT);
	stage.frame();
	fixture.key_down('K');
	stage.frame(3);
	FGUI_CHECK(stage.records() && stage.has('Q', modifier_ctrl) && stage.m_trace.is(0, 0, 0) && stage.m_all_used);
	fixture.key_down('K', 0, true);
	stage.type("k");
	fixture.key_down('L'); // one key, the first
	stage.frame();
	fixture.key_up(VK_SHIFT);
	stage.frame();
	FGUI_CHECK(stage.has('K', modifier_ctrl | modifier_shift) && !stage.records() && stage.m_trace.is(1, 1, 0) && stage.m_all_used);

	// all of it, until each is released, and nothing begins by it
	fixture.key_down('K', 0, true);
	stage.type("k");
	fixture.key_down('L', 0, true);
	fixture.key_up('K');
	fixture.key_up('L');
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(stage.m_all_used && !stage.records() && stage.m_trace.is(1, 1, 0) && !stage.press('K'));

	// Enter begins and is the shortcut then, its repeats and its release are not
	stage.m_trace = {};
	fixture.key_down(VK_RETURN);
	stage.frame();
	FGUI_CHECK(stage.records() && stage.m_trace.is(0, 0, 0, 1));
	fixture.key_down(VK_RETURN, 0, true);
	fixture.key_up(VK_RETURN);
	stage.frame();
	FGUI_CHECK(stage.records() && stage.m_trace.is(0, 0, 0, 1));
	fixture.key_down(VK_RETURN);
	fixture.key_down(VK_RETURN, 0, true);
	stage.frame();
	fixture.key_up(VK_RETURN);
	stage.frame(2);
	FGUI_CHECK(stage.has(VK_RETURN) && !stage.records() && stage.m_trace.is(1, 1, 0, 1) && stage.m_others == 0);

	// Tab, in one frame. the same one again is no change
	for (int i = 0; i < 2; ++i) {
		stage.record();
		fixture.key_down(VK_LCONTROL);
		fixture.key(VK_TAB);
		fixture.key_up(VK_LCONTROL);
		stage.frame();
		FGUI_CHECK(stage.has(VK_TAB, modifier_ctrl) && !stage.records() && (i ? stage.m_trace.is(0, 0, 0) : stage.m_trace.is(1, 1, 0)));
	}

	// Enter is still down when it was taken
	stage.record();
	fixture.key_down(VK_CONTROL);
	fixture.key_down(VK_RETURN);
	fixture.key_up(VK_CONTROL);
	stage.frame();
	fixture.key_down(VK_RETURN, 0, true);
	stage.frame();
	FGUI_CHECK(stage.has(VK_RETURN, modifier_ctrl) && !stage.records() && stage.m_all_used);
	fixture.key_up(VK_RETURN);

	// one modifier alone, left or right
	stage.record();
	fixture.key(VK_RSHIFT);
	stage.frame();
	FGUI_CHECK(stage.has(VK_SHIFT) && !stage.records());
	// two are no shortcut. the one that is still held goes with the next key
	stage.record();
	fixture.key_down(VK_CONTROL);
	fixture.key_down(VK_MENU);
	fixture.key_up(VK_MENU);
	stage.frame();
	FGUI_CHECK(stage.records() && stage.has(VK_SHIFT) && fixture.part(ui_part::field).m_error);
	fixture.key('J');
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(stage.has('J', modifier_ctrl) && !stage.records());

	// a source that tells modifiers only beside other keys
	stage.record();
	fixture.key('U', modifier_alt);
	stage.frame();
	FGUI_CHECK(stage.has('U', modifier_alt));
}

// L14: a key that was down before is none of its business. a modifier is one beside the next key, but not by itself
FGUI_TEST(ui_key_held) {
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	const auto letters = [&] { return glyphs_in(fixture, fixture.part(ui_part::field).m_bounds); };
	stage.record();
	const auto waiting = letters();
	stage.press(VK_ESCAPE);
	fixture.key_down('H');
	fixture.key_down(VK_CONTROL);
	stage.frame();
	stage.record();
	stage.frame();
	FGUI_CHECK(letters() != waiting); // says Ctrl already
	fixture.key_down('H', 0, true);
	stage.frame();
	fixture.key_up('H');
	stage.frame();
	FGUI_CHECK(stage.records() && stage.m_trace.is(0, 0, 0));
	fixture.key_down('G');
	stage.frame();
	fixture.key_up('G');
	stage.frame();
	FGUI_CHECK(stage.has('G', modifier_ctrl) && stage.m_trace.is(1, 1, 0));

	// let go of without a key it takes nothing. pressed again it counts by itself
	stage.record();
	fixture.key_up(VK_CONTROL);
	stage.frame(2);
	FGUI_CHECK(stage.records() && stage.m_trace.is(0, 0, 0) && !fixture.part(ui_part::field).m_error && letters() == waiting);
	fixture.key(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(stage.has(VK_CONTROL) && !stage.records());

	// the same from a source that never pushes the modifier itself, let go of before the key or not
	for (const bool kept : { true, false }) {
		s_input_event event;
		event.m_position = vec2i(static_cast<int>(stage.box().m_x), static_cast<int>(stage.box().m_y));
		event.m_has_position = true;
		event.m_modifiers = modifier_alt;
		for (const auto type : { input_event_type::mouse_down, input_event_type::mouse_up }) {
			event.m_type = type;
			fixture.m_input.push(event);
		}
		stage.frame();
		fixture.key('G', kept ? modifier_alt : 0);
		stage.frame();
		FGUI_CHECK(stage.has('G', kept ? modifier_alt : 0) && !stage.records());
	}
}

// after a refused one: what is still held goes with the next key, and takes nothing by itself
FGUI_TEST(ui_key_refused_held) {
	for (const uint8_t held : { uint8_t(VK_CONTROL), uint8_t(VK_LCONTROL), uint8_t(VK_RCONTROL) }) {
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		stage.m_taken = 'A';
		const auto refuse = [&] {
			stage.record();
			fixture.key_down(held);
			fixture.key_down('A');
			stage.frame();
			fixture.key_up('A');
			stage.frame();
			FGUI_CHECK(stage.records() && fixture.part(ui_part::field).m_error && stage.m_trace.is(0, 0, 0));
		};
		refuse();
		fixture.key_down('B');
		stage.frame();
		fixture.key_up('B');
		stage.frame();
		FGUI_CHECK(stage.has('B', modifier_ctrl) && stage.m_trace.is(1, 1, 0) && !stage.records());
		fixture.key_up(held);
		stage.frame();

		// let go of: nothing, then a plain key
		refuse();
		fixture.key_up(held);
		stage.frame();
		FGUI_CHECK(stage.records() && stage.has('B', modifier_ctrl) && stage.m_trace.is(0, 0, 0));
		fixture.key('C');
		stage.frame();
		FGUI_CHECK(stage.has('C') && !stage.records());

		// one more of them, and the first of both that goes up takes the shortcut
		refuse();
		fixture.key_down(VK_RMENU);
		fixture.key_down('D');
		stage.frame();
		fixture.key_up(held);
		stage.frame();
		FGUI_CHECK(stage.has('D', modifier_ctrl | modifier_alt) && !stage.records());
		fixture.key_up('D');
		fixture.key_up(VK_RMENU);
		stage.frame();

		// pressed again it is a shortcut by itself
		refuse();
		fixture.key_up(held);
		fixture.key(held);
		stage.frame();
		FGUI_CHECK(stage.has(VK_CONTROL) && !stage.records());

		// with the focus it is forgotten
		refuse();
		fixture.m_input.clear_for(input_cancel::focus_loss);
		stage.frame(2);
		FGUI_CHECK(!stage.records() && stage.has(VK_CONTROL) && stage.m_trace.is(0, 0, 1));
		stage.record();
		fixture.key('E');
		stage.frame();
		FGUI_CHECK(stage.has('E') && stage.m_trace.is(1, 1, 0));
	}
	// a key that is still held is not in the next one, and takes nothing
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	stage.m_taken = 'A';
	stage.record();
	fixture.key_down(VK_CONTROL);
	fixture.key_down('A');
	fixture.key_up(VK_CONTROL);
	stage.frame();
	fixture.key_down('A', 0, true);
	stage.frame();
	fixture.key_up('A');
	stage.frame();
	FGUI_CHECK(stage.records() && stage.m_trace.is(0, 0, 0));
}

// in the order of the events, also within one frame
FGUI_TEST(ui_key_order) {
	const auto focus_on = [](s_key_stage& stage, const char* key) { return stage.m_state.m_focus == c_ui_key(key).hash(scope_hash("w", 0)); };
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		fixture.key_down('H'); // of the application, before all
		stage.frame();
		fixture.click(stage.box());
		fixture.key_down('H', 0, true);
		fixture.key_up('H');
		fixture.key_down('K');
		fixture.key_down('K', 0, true);
		stage.frame();
		FGUI_CHECK(stage.used() == "1110011" && stage.records() && stage.m_trace.is(0, 0, 0, 1));
		fixture.key_down('K', 0, true);
		fixture.key_up('K');
		stage.frame();
		FGUI_CHECK(stage.has('K') && !stage.records() && stage.m_all_used && stage.m_trace.is(1, 1, 0, 1));

		// all of it in one frame, what follows is the application's
		stage.m_trace = {};
		fixture.click(stage.box());
		fixture.key_down(VK_CONTROL);
		fixture.key('L');
		fixture.key_up(VK_CONTROL);
		fixture.key('Z');
		stage.frame();
		FGUI_CHECK(stage.used() == "11111100" || stage.used() == "111111100"); // the first move can be no event
		FGUI_CHECK(stage.has('L', modifier_ctrl) && !stage.records() && stage.m_trace.is(1, 1, 0, 1));
		FGUI_CHECK(!stage.press('L') && !stage.press(VK_CONTROL));
	}
	// Tab, the middle button and Escape right after the click
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		fixture.click(stage.box());
		fixture.key(VK_TAB);
		stage.frame();
		FGUI_CHECK(stage.has(VK_TAB) && !stage.records() && focus_on(stage, "k"));

		fixture.click(stage.box());
		fixture.down(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.records() && stage.used().find('0') == std::string::npos && stage.m_ui.output().m_wants_mouse);
		fixture.wheel(stage.box(), 1.f); // the button is not one of the host
		stage.frame();
		FGUI_CHECK(stage.m_all_used);
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.has(VK_MBUTTON) && stage.m_all_used && !stage.m_ui.output().m_wants_mouse);

		stage.m_trace = {};
		fixture.click(stage.box());
		fixture.key_down('X');
		fixture.key(VK_ESCAPE);
		fixture.key_up('X');
		stage.frame();
		FGUI_CHECK(!stage.records() && !stage.m_state.m_exclusive.m_id && stage.has(VK_MBUTTON) && stage.used().find('0') == std::string::npos && stage.m_trace.is(0, 0, 1, 1));

		// a click elsewhere ends it, and does what it does
		stage.m_trace = {};
		fixture.move(stage.box());
		stage.frame();
		fixture.click(stage.box());
		fixture.key_down('X');
		fixture.click(fixture.middle(ui_part::button, 1));
		fixture.key_up('X');
		stage.frame();
		FGUI_CHECK(!stage.records() && stage.used().find('0') == std::string::npos && stage.m_trace.is(0, 0, 1, 1) && stage.m_others == 1 && focus_on(stage, "below"));
	}
	// what follows the shortcut
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		stage.record();
		fixture.key('K');
		fixture.key(VK_TAB);
		fixture.key_down('Z');
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.used() == "11110" && focus_on(stage, "below") && fixture.count(ui_part::focus) == 1);
		fixture.key_down('Z', 0, true);
		fixture.key_up('Z');
		stage.frame();
		FGUI_CHECK(stage.used() == "00");

		// what was held with it stays quiet, others do not
		stage.record();
		fixture.key_down(VK_CONTROL);
		fixture.key_down('K');
		fixture.key_up(VK_CONTROL);
		fixture.key_down('K', 0, true);
		fixture.key_down('Z');
		fixture.key_up('K');
		fixture.key_up('Z');
		fixture.down(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.has('K', modifier_ctrl) && stage.used() == "11110100" && !stage.m_ui.output().m_wants_mouse);
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.used() == "0");

		// Escape is the application's then, and Enter begins again
		stage.record();
		fixture.key('K');
		fixture.key(VK_ESCAPE);
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.used() == "1100" && stage.m_trace.is(1, 1, 0));
		stage.record();
		fixture.key('M');
		fixture.key(VK_RETURN);
		fixture.key('N');
		stage.frame();
		FGUI_CHECK(stage.has('M') && stage.used() == "111111" && !stage.records());
		stage.frame(); // the second one is told of by the next call
		FGUI_CHECK(stage.has('N') && !stage.records());
	}
	// into a text field below it
	{
		s_stage stage;
		s_ui_shortcut value{ 'Q', 0 };
		std::string name = "old";
		stage.m_draw = [&] {
			stage.m_ui.keybind("k", {}, value);
			stage.m_ui.text_field("t", {}, name);
		};
		stage.m_fixture.settle(stage);
		const auto box = mid(stage.part(ui_part::field, 0));
		stage.click(box);
		stage.m_fixture.key('K');
		stage.m_fixture.key(VK_TAB);
		stage.type("new");
		stage.frame();
		stage.press(VK_RETURN);
		FGUI_CHECK(value.m_key == 'K' && !value.m_modifiers);
		FGUI_CHECK(name == "new");

		// a Tab that opened it already cannot be taken back: the recording ends, told once
		s_ui_trace trace;
		stage.m_draw = [&] {
			trace.add(stage.m_ui.keybind("k", {}, value));
			stage.m_ui.text_field("t", {}, name);
		};
		stage.m_fixture.click(box);
		stage.m_fixture.key_down('X');
		stage.m_fixture.key(VK_TAB);
		stage.type("y");
		stage.frame();
		FGUI_CHECK(trace.is(0, 0, 1, 1) && stage.used().find('0') == std::string::npos);
		stage.press(VK_RETURN);
		FGUI_CHECK(name == "y" && stage.m_ui.stats().m_problem_count == 0);
	}
	// in a popup Escape closes that, after the shortcut
	{
		s_stage stage;
		s_ui_shortcut value{ 'Q', 0 };
		stage.m_draw = [&] {
			if (stage.m_ui.button("o", "Open").m_activated)
				stage.m_ui.open_popup("p");
			if (auto popup = stage.m_ui.popup("p"))
				stage.m_ui.keybind("k", {}, value);
		};
		stage.m_fixture.settle(stage);
		stage.click(mid(stage.part(ui_part::button)));
		stage.frame(3);
		stage.click(mid(stage.part(ui_part::field)));
		stage.m_fixture.key('K');
		stage.m_fixture.key(VK_ESCAPE);
		stage.frame();
		FGUI_CHECK(value.m_key == 'K' && !value.m_modifiers);
		FGUI_CHECK(stage.used() == "1111" && !stage.open());
	}
}

// one call tells of one recording. what begins after that waits for the next call, with all that belongs to it
FGUI_TEST(ui_key_one_report) {
	const auto focus_on = [](s_key_stage& stage, const char* key) { return stage.m_state.m_focus == c_ui_key(key).hash(scope_hash("w", 0)); };
	const auto all_used = [](s_stage& stage) { return stage.used().find('0') == std::string::npos; };
	const auto rests = [](s_stage& stage) { return !stage.m_state.m_exclusive.m_id && !waits(stage.m_state, c_ui_key("k").hash(scope_hash("w", 0))) && !stage.m_state.m_ui_buttons; };
	// recorded, begun again, and ended by a click
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		fixture.click(stage.box());
		fixture.key(VK_RETURN);
		fixture.key(VK_RETURN);
		fixture.click(stage.box());
		stage.frame();
		FGUI_CHECK(stage.has(VK_RETURN) && stage.m_trace.is(1, 1, 0, 1) && all_used(stage) && stage.m_ui.output().m_redraw_after == 0.f);
		stage.frame();
		FGUI_CHECK(stage.has(VK_RETURN) && stage.m_trace.is(1, 1, 1, 2));
		stage.frame(3);
		FGUI_CHECK(rests(stage) && stage.m_trace.is(1, 1, 1, 2) && !stage.m_lost);
	}
	// with the keyboard from the frame before
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		stage.record();
		fixture.key('K');
		fixture.key(VK_RETURN);
		fixture.key('N');
		fixture.key(VK_RETURN); // and a third one
		fixture.key_down(VK_CONTROL);
		fixture.key_down('P');
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.m_trace.is(1, 1, 0) && all_used(stage));
		stage.frame();
		FGUI_CHECK(stage.has('N') && stage.m_trace.is(2, 2, 0, 1));
		stage.frame();
		FGUI_CHECK(stage.has('N') && stage.records() && stage.m_trace.is(2, 2, 0, 2));
		fixture.key_up('P');
		fixture.key_up(VK_CONTROL);
		stage.frame();
		FGUI_CHECK(stage.has('P', modifier_ctrl) && stage.m_trace.is(3, 3, 0, 2) && all_used(stage) && rests(stage) && !stage.press('P'));
	}
	// cancelled, and begun again
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		fixture.click(stage.box());
		fixture.key(VK_ESCAPE);
		fixture.click(stage.box());
		fixture.key('N');
		stage.frame();
		FGUI_CHECK(stage.has('Q', modifier_ctrl) && stage.m_trace.is(0, 0, 1, 1) && all_used(stage));
		stage.frame();
		FGUI_CHECK(stage.has('N') && stage.m_trace.is(1, 1, 1, 2) && rests(stage));
	}
	// by the pointer: the keys and buttons after the second click are not the host's, also when they stay down
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		const auto twice = [&] {
			stage.m_value = { 'Q', 0 }; // the same one again is no change, so nothing is told and nothing has to wait
			stage.m_trace = {};
			fixture.click(stage.box());
			fixture.key('K');
			fixture.click(stage.box());
		};
		twice();
		fixture.key_down('N');
		stage.frame();
		FGUI_CHECK(stage.has('K') && all_used(stage));
		fixture.key_down('N', 0, true);
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.records() && all_used(stage));
		fixture.key_up('N');
		stage.frame();
		FGUI_CHECK(stage.has('N') && all_used(stage) && stage.m_trace.is(2, 2, 0, 2) && !stage.press('N'));

		twice();
		fixture.down(nowhere, 2);
		stage.frame();
		FGUI_CHECK(all_used(stage) && stage.m_ui.output().m_wants_mouse);
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.has(VK_MBUTTON) && all_used(stage) && rests(stage) && !stage.m_ui.output().m_wants_mouse);

		// what follows the second one: Tab goes on, a letter is not given to anybody a frame late
		twice();
		fixture.key('N');
		fixture.key_down('Z');
		fixture.key(VK_TAB);
		stage.frame();
		FGUI_CHECK(stage.has('K') && focus_on(stage, "k") && all_used(stage));
		stage.frame();
		FGUI_CHECK(stage.has('N') && focus_on(stage, "below"));
		fixture.key_up('Z');
		stage.frame();
		FGUI_CHECK(all_used(stage));

		// the same with a button that stays down
		twice();
		fixture.key('N');
		fixture.down(nowhere, 2);
		stage.frame(2);
		FGUI_CHECK(stage.has('N') && stage.m_ui.output().m_wants_mouse);
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.used() == "1" && rests(stage));

		// a third one after a click elsewhere: each has its call, and none is missing
		twice();
		fixture.click(fixture.middle(ui_part::button, 1));
		fixture.click(stage.box());
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.m_trace.is(1, 1, 0, 1) && all_used(stage));
		stage.frame(3);
		FGUI_CHECK(stage.has('K') && stage.m_trace.is(1, 1, 1, 3) && stage.records());
		fixture.key('N');
		stage.frame();
		FGUI_CHECK(stage.has('N') && stage.m_trace.is(2, 2, 1, 3) && rests(stage));

		// Escape belongs to the second one, the next is the host's
		twice();
		fixture.key(VK_ESCAPE);
		stage.frame(2);
		FGUI_CHECK(stage.has('K') && stage.m_trace.is(1, 1, 1, 2) && rests(stage) && !stage.press(VK_ESCAPE));

		// a click elsewhere ends it, and does what it does once
		twice();
		stage.m_others = 0;
		fixture.click(fixture.middle(ui_part::button, 1));
		fixture.key_down('Z');
		stage.frame();
		FGUI_CHECK(stage.has('K') && focus_on(stage, "below") && stage.used().back() == '0');
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.m_trace.m_cancelled == 1 && stage.m_others == 1 && focus_on(stage, "below") && rests(stage));
		fixture.key_up('Z');
		stage.frame();
		FGUI_CHECK(stage.used() == "0");

		// the focus lost: what comes after it is not for the recording
		twice();
		fixture.m_input.clear_for(input_cancel::focus_loss);
		fixture.key('Z');
		stage.frame();
		FGUI_CHECK(stage.used().substr(stage.used().size() - 2) == "00");
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.m_trace.m_cancelled == 1 && rests(stage));

		// not called any more: nothing waits for ever
		twice();
		fixture.key('N');
		stage.frame();
		stage.m_shown = false;
		stage.frame();
		stage.m_shown = true;
		stage.frame(2);
		FGUI_CHECK(stage.has('K') && rests(stage));
	}
	// a Tab after the second one opened a text field: that keeps the focus and gets what is typed
	{
		s_stage stage;
		s_ui_shortcut value{ 'Q', 0 };
		std::string name = "old";
		s_ui_trace trace;
		stage.m_draw = [&] {
			trace.add(stage.m_ui.keybind("k", {}, value));
			stage.m_ui.text_field("t", {}, name);
		};
		stage.m_fixture.settle(stage);
		const auto box = mid(stage.part(ui_part::field, 0));
		stage.m_fixture.click(box);
		stage.m_fixture.key('K');
		stage.m_fixture.click(box);
		stage.m_fixture.key(VK_TAB);
		stage.type("ne");
		stage.frame(2);
		FGUI_CHECK(value.m_key == 'K' && trace.is(1, 1, 1, 2) && stage.m_state.m_focus == c_ui_key("t").hash(scope_hash("w", 0)));
		stage.type("w");
		stage.press(VK_RETURN);
		FGUI_CHECK(name == "new" && value.m_key == 'K' && rests(stage));
	}
	// in a popup inside of a popup, Escape after the second one closes one of them, not two
	for (const bool began : { true, false }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.m_ui;
		s_ui_shortcut value{ 'Q', 0 };
		stage.m_draw = [&] {
			if (ui.button("o", "Open").m_activated)
				ui.open_popup("p");
			if (auto outer = ui.popup("p")) {
				if (ui.button("i", "Inner").m_activated)
					ui.open_popup("q");
				if (auto inner = ui.popup("q"))
					ui.keybind("k", {}, value);
			}
		};
		fixture.settle(stage);
		stage.click(mid(stage.part(ui_part::button)));
		stage.frame(3);
		fixture.key(VK_RETURN); // the focus is on the button in it
		stage.frame(4);
		FGUI_CHECK(stage.open() == 2);
		const auto box = mid(stage.part(ui_part::field));
		if (began)
			stage.click(box);
		else
			fixture.click(box);
		fixture.key('K');
		fixture.key(VK_RETURN);
		fixture.key('N');
		fixture.key(VK_ESCAPE);
		stage.frame();
		FGUI_CHECK(value.m_key == 'K' && all_used(stage));
		stage.frame(3);
		FGUI_CHECK(stage.open() == 1 && rests(stage) && (!began || value.m_key == 'N'));
	}
}

// several boxes that begin within one frame: the last one that was asked for records, and only that one has the keyboard
FGUI_TEST(ui_key_slots) {
	for (const bool backwards : { false, true })
		for (const bool third : { false, true }) { // it still has something to say from the frame before
			s_stage stage;
			auto& fixture = stage.m_fixture;
			auto& ui = stage.m_ui;
			s_ui_shortcut values[3] = { { 'A', 0 }, { 'B', 0 }, { 'C', 0 } };
			s_ui_trace traces[3];
			const auto box = [&](size_t i) { return mid(stage.part(ui_part::field, backwards ? 2 - i : i)); };
			const auto id = [](size_t i) { return c_ui_key(i).hash(scope_hash("w", 0)); };
			stage.m_draw = [&] {
				for (size_t n = 0; n < 3; ++n) {
					const size_t i = backwards ? 2 - n : n;
					traces[i].add(ui.keybind(i, {}, values[i]));
				}
			};
			fixture.settle(stage);
			if (third) {
				stage.click(box(2));
				fixture.key_down('N');
				stage.frame();
				fixture.key_up('N');
				fixture.click(box(1));
			} else {
				stage.click(box(1));
				stage.press(VK_ESCAPE);
				fixture.key(VK_RETURN);
			}
			for (auto& trace : traces)
				trace = {};
			fixture.click(box(0));
			stage.frame(4);
			FGUI_CHECK(stage.m_state.m_exclusive.m_id == id(0) && traces[0].is(0, 0, 0, 1) && traces[1].is(0, 0, 1, 1) && values[2].m_key == (third ? 'N' : 'C'));
			FGUI_CHECK(fixture.part(ui_part::field, backwards ? 2 : 0).m_selected && !fixture.part(ui_part::field, 1).m_selected);
			FGUI_CHECK(stage.press('K') && values[0].m_key == 'K' && values[1].m_key == 'B' && !stage.m_state.m_exclusive.m_id && !stage.press('K'));
		}
}

// the same key or button once more behind the one that was recorded a frame late: its release is not the host's
FGUI_TEST(ui_key_again) {
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	for (const bool button : { false, true })
		for (const bool held : { true, false }) {
			stage.m_value = { 'Q', 0 };
			stage.m_trace = {};
			fixture.click(stage.box());
			fixture.key('K');
			fixture.click(stage.box());
			for (int i = 0; i < 2; ++i) {
				if (button)
					fixture.down(nowhere, 2);
				else
					fixture.key_down('N');
				if (i && held)
					break;
				if (button)
					fixture.up(nowhere, 2);
				else
					fixture.key_up('N');
			}
			stage.frame();
			FGUI_CHECK(stage.has('K') && stage.used().find('0') == std::string::npos);
			stage.frame();
			FGUI_CHECK(stage.has(button ? uint8_t(VK_MBUTTON) : uint8_t('N')) && stage.m_trace.is(2, 2, 0, 2));
			if (held) {
				if (button)
					fixture.up(nowhere, 2);
				else
					fixture.key_up('N');
				stage.frame();
				FGUI_CHECK(stage.used() == "1");
			}
			FGUI_CHECK(stage.m_state.m_key_owners['N'] == ui_nobody && !stage.m_state.m_ui_buttons);
			// and from here on both are
			fixture.key('N');
			fixture.down(nowhere, 2);
			fixture.up(nowhere, 2);
			stage.frame();
			FGUI_CHECK(stage.used() == "0000");
		}
}

// pressed again in the same frame, but behind the recording: who got that press gets its release as well
FGUI_TEST(ui_key_again_elsewhere) {
	const auto last_used = [](const s_stage& stage) { return stage.used().back() == '1'; };
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		const auto below = fixture.middle(ui_part::button, 1);
		const auto release = [&](bool used) {
			stage.frame();
			FGUI_CHECK(last_used(stage) == used);
		};
		// for the host
		fixture.click(stage.box());
		fixture.key('N');
		fixture.key_down('N');
		stage.frame();
		FGUI_CHECK(stage.has('N') && !last_used(stage));
		fixture.key_up('N');
		release(false);

		// a button: the ui holds nothing, and the host goes on having it over the ui
		fixture.click(stage.box());
		fixture.down(nowhere, 2);
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(stage.has(VK_MBUTTON) && !stage.m_ui.output().m_wants_mouse);
		fixture.click(stage.box());
		fixture.down(nowhere, 2);
		fixture.up(nowhere, 2);
		fixture.down(nowhere, 2);
		fixture.move(below);
		stage.frame();
		FGUI_CHECK(!stage.m_ui.output().m_wants_mouse);
		fixture.up(below, 2);
		release(false);

		// first one for the host, then one for the ui
		stage.record();
		fixture.key('K');
		fixture.down(nowhere, 2);
		fixture.up(nowhere, 2);
		fixture.move(below);
		stage.frame();
		FGUI_CHECK(stage.has('K') && stage.m_ui.output().m_wants_mouse);
		stage.record();
		fixture.key('K');
		fixture.down(nowhere, 2);
		fixture.up(nowhere, 2);
		fixture.down(below, 2);
		stage.frame();
		FGUI_CHECK(last_used(stage) && stage.m_ui.output().m_wants_mouse);
		fixture.up(below, 2);
		release(true);

		// one that waited a frame and is up already, and a new one for the host
		stage.m_value = { 'Q', 0 };
		fixture.click(stage.box());
		fixture.key('K');
		fixture.click(stage.box());
		fixture.key('N');
		fixture.key('Z');
		stage.frame();
		fixture.key_down('Z');
		stage.frame();
		FGUI_CHECK(stage.has('N') && !last_used(stage));
		fixture.key_up('Z');
		release(false);

		// lost within the frame: with the focus all of them, with the mouse only its buttons
		fixture.click(stage.box());
		fixture.key_down('N');
		fixture.m_input.clear_for(input_cancel::focus_loss);
		stage.frame();
		FGUI_CHECK(!stage.records() && stage.m_state.m_key_owners['N'] == ui_nobody);
		stage.m_value = { 'Q', 0 };
		stage.m_trace = {};
		fixture.click(stage.box());
		fixture.down(nowhere, 2);
		fixture.m_input.cancel(input_cancel::capture_loss);
		stage.frame();
		FGUI_CHECK(!stage.records() && !stage.m_state.m_exclusive.m_id && !stage.m_ui.output().m_wants_mouse && stage.m_trace.is(0, 0, 1, 1));
		fixture.down(nowhere, 1); // the host's
		stage.frame();
		fixture.key(VK_RETURN);
		fixture.key_down('N');
		fixture.m_input.cancel(input_cancel::capture_loss);
		stage.frame();
		FGUI_CHECK(stage.records());
		fixture.key_up('N');
		release(true);
		FGUI_CHECK(stage.has('N') && !stage.records());
	}
	// for the area around it, that scrolls
	{
		s_key_stage stage;
		auto& fixture = stage.m_fixture;
		stage.m_draw = [&stage, draw = stage.m_draw] {
			draw();
			for (int i = 0; i < 20; ++i)
				stage.m_ui.label("x");
		};
		stage.frame(3);
		fixture.click(stage.box());
		fixture.key(VK_NEXT);
		fixture.key_down(VK_NEXT);
		stage.frame();
		FGUI_CHECK(stage.has(VK_NEXT) && last_used(stage));
		fixture.key_up(VK_NEXT);
		stage.frame();
		FGUI_CHECK(last_used(stage) && !stage.press(VK_F1));
	}
	// for a text field that Tab opened after the first one
	{
		s_stage stage;
		auto& fixture = stage.m_fixture;
		s_ui_shortcut value{ 'Q', 0 };
		std::string name = "old";
		stage.m_draw = [&] {
			stage.m_ui.keybind("k", {}, value);
			stage.m_ui.text_field("t", {}, name);
		};
		fixture.settle(stage);
		stage.click(mid(stage.part(ui_part::field, 0)));
		fixture.key('K');
		fixture.key('N');
		fixture.key(VK_TAB);
		fixture.key_down('N');
		stage.frame();
		FGUI_CHECK(value.m_key == 'K' && stage.used() == "1100111");
		fixture.key_up('N');
		stage.frame();
		FGUI_CHECK(stage.used() == "1");
	}
}

// asked by the program, without a loop over the events
FGUI_TEST(ui_shortcut_pressed) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	s_ui_shortcut value{ 'K', modifier_ctrl }, recorded{ 'Q', 0 };
	std::string text = "old";
	int fired = 0, asked = 1;
	bool modal = true;
	FGUI_CHECK(!ui.shortcut_pressed(value)); // before the first frame
	stage.m_draw = [&] {
		ui.keybind("k", {}, recorded);
		ui.text_field("t", {}, text);
		if (ui.button("o", "Open").m_activated)
			ui.open_popup("p");
		s_ui_popup_desc desc;
		desc.m_modal = modal;
		if (auto popup = ui.popup("p", desc))
			ui.button("x", "Close");
		for (int i = 0; i < asked; ++i)
			fired += ui.shortcut_pressed(value);
	};
	fixture.settle(stage);
	const auto fires = [&] { return std::exchange(fired, 0); };
	const auto none_used = [&] { return stage.used().find('1') == std::string::npos; };

	// once, with exactly these modifiers, also over several frames and asked several times
	asked = 2;
	fixture.key_down(VK_LCONTROL);
	fixture.key_down('K');
	stage.frame();
	FGUI_CHECK(fires() == 1 && stage.used() == "01");
	fixture.key_down('K', 0, true);
	stage.frame(2);
	FGUI_CHECK(!fires());
	fixture.key_down('K', 0, true);
	fixture.key_up('K');
	stage.frame();
	FGUI_CHECK(!fires() && stage.used() == "11");
	fixture.key('K');
	stage.frame();
	FGUI_CHECK(fires() == 1 && stage.used() == "11");
	fixture.key_down(VK_SHIFT);
	fixture.key('K');
	stage.frame();
	FGUI_CHECK(!fires() && none_used());
	fixture.key_up(VK_SHIFT);
	fixture.key_up(VK_LCONTROL);
	fixture.key('K');
	stage.frame();
	FGUI_CHECK(!fires() && none_used());

	// held already when ctrl joins it: that is no press
	fixture.key_down('K');
	stage.frame();
	fixture.key_down(VK_CONTROL);
	fixture.key_down('K', 0, true);
	stage.frame();
	FGUI_CHECK(!fires() && none_used());
	fixture.key_up(VK_CONTROL);
	fixture.key_up('K');
	stage.frame();

	// its text belongs to it, that of another key does not
	value = { 'K', 0 };
	fixture.key_down('K');
	stage.type("k");
	fixture.key_down('J');
	stage.type("j");
	fixture.key_up('K');
	fixture.key_up('J');
	stage.frame();
	FGUI_CHECK(fires() == 1 && stage.used() == "110010");
	// the focus lost while it is down
	fixture.key_down('K');
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame();
	fires();
	fixture.key('K', modifier_alt);
	stage.frame();
	FGUI_CHECK(!fires() && stage.used() == "00");

	// ctrl alone, and nothing at all
	value = { VK_CONTROL, 0 };
	fixture.key(VK_RCONTROL);
	stage.frame();
	FGUI_CHECK(fires() == 1);
	fixture.key_down(VK_SHIFT);
	fixture.key(VK_RCONTROL);
	fixture.key_up(VK_SHIFT);
	stage.frame();
	FGUI_CHECK(!fires());
	value = {};
	fixture.key('K');
	stage.frame();
	FGUI_CHECK(!fires() && none_used());

	// what the ui has: typed, recorded, on a focused button
	value = { 'K', 0 };
	stage.click(mid(stage.part(ui_part::field, 1)));
	fixture.key_down('K');
	stage.type("k");
	fixture.key_up('K');
	stage.frame();
	stage.press(VK_RETURN);
	FGUI_CHECK(!fires() && text.find('k') != std::string::npos);
	// it has the focus still and opens by what is typed, also if the text comes a frame after its key
	FGUI_CHECK(!stage.m_state.m_exclusive.m_id);
	fixture.key_down('K');
	stage.frame();
	FGUI_CHECK(!fires());
	stage.type("k");
	fixture.key_up('K');
	stage.frame();
	FGUI_CHECK(!fires() && stage.m_state.m_exclusive.m_id && stage.press(VK_ESCAPE));
	for (const auto& other : { s_ui_shortcut{ VK_F5, 0 }, s_ui_shortcut{ 'K', modifier_ctrl } }) { // by these nothing is typed
		value = other;
		fixture.key(other.m_key, other.m_modifiers);
		stage.frame();
		FGUI_CHECK(fires() == 1);
	}
	value = { 'K', 0 };
	stage.click(mid(stage.part(ui_part::field, 0)));
	fixture.key_down('K');
	stage.frame(2);
	fixture.key_up('K');
	stage.frame(2);
	FGUI_CHECK(!fires() && recorded.m_key == 'K');
	fixture.key('K');
	stage.frame();
	FGUI_CHECK(fires() == 1);
	fixture.click(mid(stage.part(ui_part::field, 0))); // all of it in one frame
	fixture.key('K');
	stage.frame();
	FGUI_CHECK(!fires() && !stage.m_state.m_exclusive.m_id);
	value = { VK_RETURN, 0 };
	stage.press(VK_RETURN); // records it
	stage.press(VK_RETURN);
	FGUI_CHECK(!fires() && recorded.m_key == VK_RETURN);

	// behind a dialog not, beside a popup that is none
	value = { 'K', 0 };
	for (const bool dialog : { true, false }) {
		modal = dialog;
		stage.click(mid(stage.part(ui_part::button, 0)));
		stage.frame(3);
		FGUI_CHECK(stage.open() == 1);
		fixture.key('K');
		stage.frame();
		FGUI_CHECK(fires() == (dialog ? 0 : 1));
		stage.press(VK_ESCAPE);
		stage.frame(20);
	}

	// the buttons: beside the ui. the program goes on getting the movement, and not the release
	value = { VK_XBUTTON1, modifier_ctrl };
	fixture.key_down(VK_CONTROL);
	fixture.move(nowhere);
	stage.frame();
	fixture.down(nowhere, 3);
	stage.frame();
	FGUI_CHECK(fires() == 1 && stage.used() == "1" && !ui.output().m_wants_mouse);
	fixture.move({ nowhere.m_x - 9.f, nowhere.m_y });
	stage.frame();
	FGUI_CHECK(stage.used() == "0" && !ui.output().m_wants_mouse);
	fixture.up({ nowhere.m_x - 9.f, nowhere.m_y }, 3);
	stage.frame();
	FGUI_CHECK(!fires() && stage.used() == "1");
	fixture.down({ nowhere.m_x - 9.f, nowhere.m_y }, 3);
	fixture.up({ nowhere.m_x - 9.f, nowhere.m_y }, 3);
	stage.frame();
	FGUI_CHECK(fires() == 1 && stage.used() == "11");
	fixture.click(mid(stage.part(ui_part::button, 0))); // the pointer over the ui
	stage.frame(3);
	stage.press(VK_ESCAPE);
	stage.frame(20);
	fixture.down(mid(stage.part(ui_part::button, 0)), 3);
	fixture.up(mid(stage.part(ui_part::button, 0)), 3);
	stage.frame();
	FGUI_CHECK(!fires());
	fixture.key_up(VK_CONTROL);

	// the left button is none that can be recorded
	value = { VK_XBUTTON2, 0 };
	fixture.click(nowhere);
	stage.frame();
	FGUI_CHECK(!fires() && none_used());

	// a release that belongs to another press: nobody asked meanwhile, or the button was lost, in a later frame or in the same one
	const s_ui_shortcut middle{ VK_MBUTTON, 0 };
	for (const int how : { 0, 1, 2 }) {
		value = middle;
		fixture.down(nowhere, 2);
		if (how == 2)
			fixture.m_input.cancel(input_cancel::capture_loss);
		stage.frame();
		FGUI_CHECK(fires() == 1);
		if (how == 1)
			fixture.m_input.cancel(input_cancel::capture_loss);
		if (how == 0) {
			fixture.up(nowhere, 2);
			asked = 0;
		}
		value = { 'X', 0 };
		stage.frame();
		fixture.down(nowhere, 2);
		stage.frame();
		asked = 2;
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(!fires() && stage.used() == "0");
	}
	FGUI_CHECK(ui.stats().m_problem_count == 0);

	// a number box takes no letters, a list jumps to them
	s_stage controls;
	float number = 5.f;
	int index = 0, letters = 0, digits = 0;
	controls.m_draw = [&] {
		controls.m_ui.slider("n", {}, number);
		controls.m_ui.list_box("l", index, { "a", "k" });
		letters += controls.m_ui.shortcut_pressed({ 'K', 0 });
		digits += controls.m_ui.shortcut_pressed({ '7', 0 });
	};
	controls.m_fixture.settle(controls);
	const auto types = [&](uint8_t key, std::string_view typed) {
		controls.m_fixture.key_down(key);
		controls.type(typed);
		controls.m_fixture.key_up(key);
		controls.frame();
	};
	const auto on = [&](const char* key) { return controls.m_state.m_focus == c_ui_key(key).hash(scope_hash("w", 0)); };
	controls.press(VK_TAB);
	FGUI_CHECK(on("n") && !controls.m_state.m_exclusive.m_id);
	types('K', "k");
	FGUI_CHECK(letters == 1 && !controls.m_state.m_exclusive.m_id);
	types('7', "7");
	FGUI_CHECK(digits == 0 && controls.m_state.m_exclusive.m_id && controls.press(VK_ESCAPE) && number == 5.f);
	controls.press(VK_TAB);
	FGUI_CHECK(on("l"));
	types('K', "k");
	FGUI_CHECK(letters == 1 && index == 1);
}

// told of when it is let go of, and only if it was pressed for itself. that is how keybind records it
FGUI_TEST(ui_shortcut_modifier) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	s_ui_shortcut recorded{ 'Q', 0 }, wanted{ VK_CONTROL, 0 };
	std::string text = "old";
	int fired = 0, shifts = 0, alts = 0, chords = 0;
	bool modal = false, opens = false, types = false;
	stage.m_draw = [&] {
		ui.keybind("k", {}, recorded);
		ui.text_field("t", {}, text);
		if (std::exchange(opens, false))
			ui.open_popup("p");
		s_ui_popup_desc desc;
		desc.m_modal = modal;
		if (auto popup = ui.popup("p", desc)) {
			if (types)
				ui.text_field("f", {}, text);
			ui.button("x", "Close");
		}
		for (int i = 0; i < 2; ++i) { // asked again it is false
			fired += ui.shortcut_pressed(wanted);
			shifts += ui.shortcut_pressed({ VK_SHIFT, 0 });
			alts += ui.shortcut_pressed({ VK_MENU, 0 });
			chords += ui.shortcut_pressed({ 'K', modifier_ctrl });
		}
	};
	fixture.settle(stage);
	const auto fires = [&] { return std::exchange(fired, 0); };
	const auto others = [&] { return std::exchange(shifts, 0) + std::exchange(alts, 0) + std::exchange(chords, 0); };

	for (const bool together : { false, true }) { // all of it in one frame, or each in its own
		const auto next = [&] {
			if (!together)
				stage.frame();
		};
		const auto tap = [&](const std::function<void()>& between, uint8_t key = VK_CONTROL) {
			fixture.key_down(key);
			next();
			const int early = together ? 0 : fires();
			between();
			next();
			fixture.key_up(key);
			stage.frame();
			FGUI_CHECK(!early && stage.used().find('1') == std::string::npos); // the program was told of the press, so it needs the release
			return fires();
		};
		FGUI_CHECK(tap([] {}) == 1 && tap([] {}, VK_RCONTROL) == 1 && !others());
		FGUI_CHECK(tap([&] {
			fixture.key_down(VK_CONTROL, 0, true);
			fixture.move({ nowhere.m_x - (together ? 3.f : 5.f), nowhere.m_y });
		}) == 1);
		FGUI_CHECK(tap([] {}, VK_SHIFT) == 0 && others() == 1);
		wanted = { VK_LCONTROL, modifier_ctrl }; // the same one
		FGUI_CHECK(tap([] {}) == 1);
		wanted = { VK_CONTROL, modifier_shift }; // nobody can record that
		FGUI_CHECK(tap([] {}) == 0);
		fixture.key_down(VK_SHIFT);
		FGUI_CHECK(tap([] {}) == 0);
		fixture.key_up(VK_SHIFT);
		stage.frame();
		wanted = { VK_CONTROL, 0 };
		FGUI_CHECK(!fires() && !others());

		// not with something else, and the next time again
		FGUI_CHECK(tap([&] { fixture.key('C'); }) == 0 && tap([] {}) == 1);
		FGUI_CHECK(tap([&] { fixture.wheel(nowhere, 1.f); }) == 0 && tap([] {}) == 1);
		FGUI_CHECK(tap([&] { fixture.click(nowhere); }) == 0 && tap([] {}) == 1);
		FGUI_CHECK(tap([&] { fixture.key(VK_SHIFT); }) == 0 && tap([] {}) == 1 && !others());
		// AltGr, and two that overlap
		FGUI_CHECK(tap([&] { fixture.key_down(VK_MENU); }) == 0);
		fixture.key_up(VK_MENU);
		stage.frame();
		FGUI_CHECK(!fires() && !others());

		// the key was there before: only its repeats come
		fixture.key_down('J');
		FGUI_CHECK(tap([&] { fixture.key_down('J', 0, true); }) == 0);
		fixture.key_up('J');
		stage.frame();

		// the mouse lost, and the focus: its release does not come then, and it is a new one afterwards
		fixture.down(nowhere, 2);
		FGUI_CHECK(tap([&] { fixture.m_input.cancel(input_cancel::capture_loss); }) == 0);
		fixture.up(nowhere, 2);
		stage.frame();
		FGUI_CHECK(tap([&] { fixture.m_input.clear_for(input_cancel::focus_loss); }) == 0 && tap([] {}) == 1);
	}
	// with a key it is that shortcut and no other
	fixture.key_down(VK_CONTROL);
	fixture.key('K');
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(!fires() && others() == 1 && stage.used() == "0110");

	// a frame that the ui did not see, with something in it
	fixture.key_down(VK_CONTROL);
	stage.frame();
	fixture.key('C');
	fixture.frame_without_ui();
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(!fires());

	// what the ui has: recorded, typed, behind a dialog
	stage.click(mid(stage.part(ui_part::field, 0)));
	fixture.key(VK_CONTROL);
	stage.frame(2);
	FGUI_CHECK(!fires() && recorded == (s_ui_shortcut{ VK_CONTROL, 0 }));
	stage.click(mid(stage.part(ui_part::field, 1)));
	fixture.key(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(!fires() && stage.m_state.m_exclusive.m_id);
	stage.press(VK_RETURN);
	modal = opens = true;
	stage.frame(3);
	FGUI_CHECK(stage.open() == 1);
	fixture.key(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(!fires());
	stage.press(VK_ESCAPE);
	stage.frame(20);
	FGUI_CHECK(!stage.open());

	// pressed for the program, but the ui has begun something until the release
	fixture.key_down(VK_CONTROL);
	stage.frame();
	opens = true;
	stage.frame(3);
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(stage.open() == 1 && !fires());
	stage.press(VK_ESCAPE);
	stage.frame(20);
	fixture.key_down(VK_CONTROL);
	stage.frame();
	modal = false;
	opens = types = true;
	stage.frame(3);
	FGUI_CHECK(stage.open() == 1 && stage.m_state.m_exclusive.m_id);
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(stage.used() == "0" && !fires() && !others());
	stage.press(VK_ESCAPE);
	stage.press(VK_ESCAPE);
	stage.frame(20);

	// begun twice: nothing happens a second time
	FGUI_CHECK(ui.stats().m_problem_count == 0);
	fixture.key(VK_CONTROL);
	fixture.begin();
	ui.begin_frame(*fixture.m_renderer, 0.f);
	FGUI_CHECK(!ui.shortcut_pressed(wanted));
	fixture.end();
}

// a drag, a camera or a key to walk with is held all the time: what a modifier does beside it is not its own shortcut
FGUI_TEST(ui_shortcut_held) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	int fired = 0;
	stage.m_draw = [&] { fired += stage.m_ui.shortcut_pressed({ VK_CONTROL, 0 }); };
	fixture.settle(stage);
	const auto tap = [&](uint8_t key = VK_CONTROL) {
		fixture.key_down(key);
		stage.frame();
		fixture.key_up(key);
		stage.frame();
		return std::exchange(fired, 0);
	};
	const s_pointf title(240.f, 30.f);
	for (const auto& at : { nowhere, title })
		for (uint8_t button = 0; button < 5; ++button) {
			fixture.down(at, button);
			stage.frame();
			FGUI_CHECK(tap() == 0 && tap(VK_RCONTROL) == 0);
			// let go of before the modifier is
			fixture.key_down(VK_CONTROL);
			stage.frame();
			fixture.up(at, button);
			fixture.key_up(VK_CONTROL);
			stage.frame();
			FGUI_CHECK(!std::exchange(fired, 0) && tap() == 1);
		}

	fixture.key_down('W');
	stage.frame();
	FGUI_CHECK(tap() == 0 && tap() == 0);
	fixture.key_down('E');
	fixture.key_up('W');
	stage.frame();
	FGUI_CHECK(tap() == 0);
	fixture.key_up('E');
	stage.frame();
	FGUI_CHECK(tap() == 1);

	// its release does not come after the focus was lost
	fixture.key_down('W');
	stage.frame();
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame();
	FGUI_CHECK(tap() == 1);

	// its press was in a frame that the ui did not see
	fixture.key_down('W');
	fixture.frame_without_ui();
	fixture.key_down(VK_CONTROL);
	stage.frame();
	fixture.key_down('W', 0, true);
	stage.frame();
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(!std::exchange(fired, 0));
	fixture.key_up('W');
	stage.frame();

	// both of one modifier are one press
	fixture.key_down(VK_LCONTROL);
	fixture.key_down(VK_RCONTROL);
	stage.frame();
	fixture.key_up(VK_LCONTROL);
	stage.frame();
	fixture.key_up(VK_RCONTROL);
	stage.frame();
	FGUI_CHECK(fired == 1);
}

// a program that asks for the state of all keys gets the left one beside the one that stands for both
FGUI_TEST(ui_shortcut_polled) {
	s_stage stage;
	int fired = 0;
	stage.m_draw = [&] {
		for (const int key : { VK_SHIFT, VK_CONTROL, VK_LSHIFT, VK_CONTROL })
			fired += stage.m_ui.shortcut_pressed({ static_cast<uint8_t>(key), 0 });
	};
	stage.m_fixture.settle(stage);
	const auto poll = [&](std::initializer_list<int> held) {
		bool keys[256]{};
		for (const int key : held)
			keys[key] = true;
		stage.m_fixture.m_input.set_keys(keys);
		stage.frame();
		return std::exchange(fired, 0);
	};
	poll({});
	FGUI_CHECK(poll({ VK_SHIFT, VK_LSHIFT }) == 0 && poll({ VK_SHIFT, VK_LSHIFT }) == 0 && poll({}) == 1 && poll({}) == 0);
	FGUI_CHECK(poll({ VK_CONTROL, VK_RCONTROL }) == 0 && poll({}) == 1);
	// with a key in the same call, whose number lies between theirs
	FGUI_CHECK(poll({ 'W' }) == 0 && poll({ 'W', VK_CONTROL, VK_LCONTROL }) == 0 && poll({ 'W' }) == 0 && poll({}) == 0);
	FGUI_CHECK(poll({ VK_CONTROL, VK_LCONTROL, 'C' }) == 0 && poll({ VK_CONTROL, VK_LCONTROL }) == 0 && poll({}) == 0);
	// from the left one over to the right one, that is one press
	FGUI_CHECK(poll({ VK_SHIFT, VK_LSHIFT }) == 0 && poll({ VK_SHIFT, VK_RSHIFT }) == 0 && poll({}) == 1);
	FGUI_CHECK(poll({ VK_SHIFT, VK_LSHIFT }) == 0 && poll({ VK_SHIFT, VK_LSHIFT, VK_RSHIFT }) == 0 && poll({ VK_SHIFT, VK_RSHIFT }) == 0 && poll({}) == 1);
}

// what a held key does in the ui, it does not do for a press that was the program's
FGUI_TEST(ui_shortcut_repeats) {
	for (const uint8_t key : { uint8_t(VK_TAB), uint8_t(VK_DOWN) }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.m_ui;
		s_ui_shortcut wanted{ key, 0 };
		int fired = 0;
		stage.m_draw = [&] {
			if (ui.shortcut_pressed(wanted)) {
				++fired;
				ui.open_popup("p");
			}
			if (auto popup = ui.popup("p"))
				for (const char* const name : { "a", "b", "c" }) // all of a menu is one stop for Tab
					key == VK_TAB ? ui.button(name, name) : ui.menu_item(name, name);
		};
		fixture.settle(stage);
		stage.click(nowhere); // or Tab goes into the window
		fixture.key_down(key);
		stage.frame(4);
		const uint64_t first = stage.m_state.m_focus;
		FGUI_CHECK(fired == 1 && stage.open() == 1 && first);
		for (int i = 0; i < 3; ++i) {
			fixture.key_down(key, 0, true);
			stage.frame();
			FGUI_CHECK(stage.used() == "1" && stage.m_state.m_focus == first);
		}
		fixture.key_up(key);
		stage.frame();
		FGUI_CHECK(stage.used() == "1" && fired == 1);

		// a press that is the ui's walks on while it is held
		fixture.key_down(key);
		stage.frame();
		const uint64_t second = stage.m_state.m_focus;
		fixture.key_down(key, 0, true);
		stage.frame();
		FGUI_CHECK(second != first && stage.m_state.m_focus != second && stage.m_state.m_focus != first && fired == 1);
		fixture.key_up(key);
		stage.frame();
	}
}

// a key that hides and shows the ui, as docs/ui.md does it
FGUI_TEST(ui_shortcut_hides) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_ui_shortcut menu_key{ VK_F1, 0 };
	std::string name = "old";
	auto bounds = s_rectf::from_edges(40.f, 20.f, 440.f, 220.f);
	bool shown = true;
	const auto draw = [&] {
		if (shown) {
			s_ui_window_desc desc;
			desc.m_placement = &bounds;
			if (auto opened = ui.window("w", "Window", desc))
				ui.text_field("t", {}, name);
		}
		if (ui.shortcut_pressed(menu_key))
			shown = !shown;
	};
	const auto press = [&](uint8_t key) {
		fixture.key(key);
		fixture.frame(draw);
		return shown;
	};
	fixture.settle(draw);
	for (int i = 0; i < 3; ++i) {
		FGUI_CHECK(!press(VK_F1));
		fixture.frame(draw);
		FGUI_CHECK(fixture.m_parts.empty() && !ui.output().m_wants_mouse && !ui.output().m_wants_keyboard);
		FGUI_CHECK(press(VK_F1));
		fixture.frame(draw);
		FGUI_CHECK(!fixture.m_parts.empty());
	}
	// a letter would be typed into what has the focus, and into nothing any more once it is hidden
	menu_key = { 'K', 0 };
	fixture.click(fixture.middle(ui_part::field));
	fixture.frame(draw);
	FGUI_CHECK(press('K') && press(VK_RETURN) && press('K'));
	shown = false;
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(press('K'));

	// without the calls the press is lost, only the input has it
	menu_key = { VK_F1, 0 };
	shown = false;
	fixture.frame(draw);
	fixture.key_down(VK_F1);
	fixture.m_renderer->begin_frame();
	FGUI_CHECK(fixture.m_input.state().key_pressed[VK_F1]);
	fixture.m_renderer->end_frame();
	fixture.key_up(VK_F1);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(!shown && ui.stats().m_problem_count == 0);
}

// the signs of the keys are asked for once per keyboard layout, not in every frame
FGUI_TEST(ui_key_signs) {
	s_key_stage stage;
	auto& known = stage.m_state.m_capture;
	const auto glyphs = [&] {
		std::vector<float> places;
		const auto field = stage.m_fixture.part(ui_part::field).m_bounds;
		for (const auto& shape : stage.m_fixture.m_backend->m_list.instances)
			if (shape.shape_type == 5 && field.contains({ shape.pos.x + shape.size.x * 0.5f, shape.pos.y + shape.size.y * 0.5f }))
				places.insert(places.end(), { shape.uv.x, shape.uv.y });
		return places;
	};
	stage.m_value = { 'X', 0 };
	stage.frame();
	const auto of_x = glyphs();
	stage.m_value = { VK_OEM_1, 0 };
	stage.frame();
	const auto of_sign = glyphs();
	FGUI_CHECK(known.m_signs[VK_OEM_1] != 0 && of_sign != of_x);
	// nobody but this test writes there, so what is shown comes from there
	known.m_signs[VK_OEM_1] = 'X';
	stage.frame(3);
	FGUI_CHECK(glyphs() == of_x);
	known.m_layout = nullptr;
	stage.frame();
	FGUI_CHECK(glyphs() == of_sign);
	// one without a sign is not asked again either
	stage.m_value = { 0x0a, 0 };
	stage.frame();
	FGUI_CHECK(known.m_signs[0x0a] == 0xffff);
}

// it says that it goes on where there is room for that, and never half a word
FGUI_TEST(ui_key_refused_text) {
	const auto visible = [](std::string_view text) {
		size_t count = 0;
		for (const char c : text)
			count += c != ' ';
		return count;
	};
	for (const float scale : { 1.f, 1.5f })
		for (const float width : { 400.f, 240.f, 150.f, 110.f, 90.f, 70.f }) {
			s_stage stage(scale);
			auto& fixture = stage.m_fixture;
			s_ui_shortcut value;
			s_ui_keybind_desc desc;
			desc.m_accept = [](s_ui_shortcut, void*) { return false; };
			float full = 0.f, brief = 0.f, wait = 0.f, none = 0.f;
			stage.m_bounds.m_right = stage.m_bounds.m_left + width;
			stage.m_draw = [&] {
				stage.m_ui.keybind("k", {}, value, desc);
				full = stage.m_ui.measure("Not allowed, try another").m_x;
				brief = stage.m_ui.measure("Not allowed").m_x;
				wait = stage.m_ui.measure("Press a key").m_x;
				none = stage.m_ui.measure("None").m_x;
			};
			fixture.settle(stage);
			const auto field = stage.part(ui_part::field);
			const auto pixels = s_rectf::from_edges(field.m_left * scale, field.m_top * scale, field.m_right * scale, field.m_bottom * scale);
			const float room = static_cast<float>(field.width()) - 2.f * stage.m_ui.metrics().m_control_padding + 1.f / scale; // every text may be a pixel wider
			FGUI_CHECK(glyphs_in(fixture, pixels) == visible(room >= none ? "None" : "-") && (width != 70.f || room < none));
			stage.click(mid(field));
			FGUI_CHECK(glyphs_in(fixture, pixels) == visible(room >= wait ? "Press a key" : ".."));
			fixture.key('A');
			stage.frame();
			FGUI_CHECK(fixture.part(ui_part::field).m_error && glyphs_in(fixture, pixels) == visible(room >= full ? "Not allowed, try another" : room >= brief ? "Not allowed" : "No"));
			FGUI_CHECK(width != 400.f || room >= full);
			FGUI_CHECK(width != 70.f || room < brief);
		}
}

// the application says no: a reason for a moment, and it goes on
FGUI_TEST(ui_key_refused) {
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	stage.m_taken = 'A';
	stage.record();
	const auto field = [&] { return fixture.part(ui_part::field); };
	FGUI_CHECK(!field().m_error);
	fixture.key_down(VK_CONTROL);
	fixture.key_down('A');
	stage.frame();
	FGUI_CHECK(!field().m_error);
	fixture.key_up('A');
	stage.frame();
	FGUI_CHECK(field().m_error && stage.records() && stage.has('Q', modifier_ctrl) && stage.m_trace.is(0, 0, 0) && stage.m_all_used);
	stage.frame(30);
	FGUI_CHECK(field().m_error && ui.output().m_redraw_after > 0.5f && ui.output().m_redraw_after < 0.8f);
	stage.frame(60);
	FGUI_CHECK(!field().m_error && stage.records() && ui.output().m_redraw_after < 0.f);

	// Ctrl is still down from the refused one and goes with the next key, that takes the reason away
	fixture.key('A');
	stage.frame();
	FGUI_CHECK(field().m_error);
	fixture.key_down('B');
	stage.frame();
	FGUI_CHECK(!field().m_error);
	fixture.key_up('B');
	stage.frame();
	FGUI_CHECK(stage.has('B', modifier_ctrl) && stage.m_trace.is(1, 1, 0) && !stage.records());
	fixture.key_up(VK_CONTROL);
	stage.frame();

	// Backspace and Delete remove it without asking, if that is allowed. with a modifier they are keys
	for (const uint8_t key : { uint8_t(VK_BACK), uint8_t(VK_DELETE) }) {
		stage.m_taken = key;
		stage.m_value = { 'Q', 0 };
		stage.record();
		fixture.key(key);
		stage.frame();
		FGUI_CHECK(stage.has(0) && stage.m_trace.is(1, 1, 0) && !stage.records());
		stage.m_taken = 0;
		stage.record();
		fixture.key(key, modifier_shift);
		stage.frame();
		FGUI_CHECK(stage.has(key, modifier_shift));
		stage.m_desc.m_clearable = false;
		stage.record();
		fixture.key(key);
		stage.frame();
		FGUI_CHECK(stage.has(key));
		stage.m_desc.m_clearable = true;
	}
	// null accepts all
	stage.m_desc.m_accept = nullptr;
	stage.record();
	fixture.key('A');
	stage.frame();
	FGUI_CHECK(stage.has('A'));
}

// the buttons 2 to 4, wherever the pointer is
FGUI_TEST(ui_key_mouse) {
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	const uint8_t keys[] = { VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
	for (uint8_t button = 2; button < 5; ++button) {
		stage.record();
		fixture.key_down(VK_CONTROL);
		fixture.down(nowhere, button);
		stage.frame();
		FGUI_CHECK(stage.records() && stage.m_ui.output().m_wants_mouse && stage.m_all_used);
		fixture.up(nowhere, button);
		stage.frame();
		FGUI_CHECK(stage.has(keys[button - 2], modifier_ctrl) && stage.m_trace.is(1, 1, 0) && stage.m_all_used);
		fixture.key_up(VK_CONTROL);
		stage.frame();
	}
	// Ctrl goes up first: the button is still used until it does
	stage.record();
	fixture.key_down(VK_CONTROL);
	fixture.down(nowhere, 2);
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(stage.has(VK_MBUTTON, modifier_ctrl) && !stage.records());
	fixture.up(nowhere, 2);
	stage.frame();
	FGUI_CHECK(stage.m_all_used);

	// the right one is neither a shortcut nor a menu, the menu key is a shortcut
	stage.record();
	fixture.down(stage.box(), 1);
	fixture.up(stage.box(), 1);
	stage.frame();
	FGUI_CHECK(stage.records() && stage.m_contexts == 0);
	fixture.key(VK_APPS);
	stage.frame();
	FGUI_CHECK(stage.has(VK_APPS) && stage.m_contexts == 0);
	fixture.down(stage.box(), 1);
	fixture.up(stage.box(), 1);
	stage.frame();
	FGUI_CHECK(stage.m_contexts == 1);

	// the left one ends it: a second click on the box, or one elsewhere, that does what it always does
	stage.record();
	stage.click(stage.box());
	FGUI_CHECK(!stage.records() && stage.m_trace.is(0, 0, 1));
	stage.record();
	stage.click(fixture.middle(ui_part::button, 1));
	FGUI_CHECK(!stage.records() && stage.m_trace.is(0, 0, 1) && stage.m_others == 1);

	// the mouse is lost: only a recording that has a button of it ends
	for (const bool with_button : { false, true }) {
		stage.record();
		if (with_button)
			fixture.down(nowhere, 3);
		else
			fixture.down(stage.box()); // or there would be nothing to lose
		stage.frame();
		fixture.m_input.cancel(input_cancel::capture_loss);
		stage.frame();
		FGUI_CHECK(stage.records() == !with_button && stage.m_trace.is(0, 0, with_button));
		stage.press(VK_ESCAPE);
	}
}

// each way out leaves the value and is told once
FGUI_TEST(ui_key_cancel) {
	s_key_stage stage;
	auto& fixture = stage.m_fixture;
	const auto kept = [&](int cancels = 1) { return stage.has('Q', modifier_ctrl) && !stage.records() && stage.m_trace.is(0, 0, cancels); };
	stage.record();
	fixture.key_down(VK_CONTROL); // with something collected
	fixture.key_down('X');
	stage.frame();
	fixture.key_down(VK_ESCAPE);
	stage.frame();
	FGUI_CHECK(kept() && stage.m_all_used);
	fixture.key_down(VK_ESCAPE, 0, true);
	fixture.key_up(VK_ESCAPE);
	fixture.key_up('X');
	fixture.key_up(VK_CONTROL);
	stage.frame();
	FGUI_CHECK(kept() && stage.m_all_used && !stage.press(VK_ESCAPE)); // the next one is the application's

	stage.record();
	fixture.key_down('X');
	stage.frame();
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame();
	FGUI_CHECK(kept());
	fixture.key('Z');
	stage.frame();
	FGUI_CHECK(kept() && !stage.m_all_used);
	// also in the frame of the click
	stage.m_trace = {};
	fixture.click(stage.box());
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame();
	FGUI_CHECK(stage.has('Q', modifier_ctrl) && !stage.m_state.m_exclusive.m_id && stage.m_trace.is(0, 0, 1, 1));

	stage.record();
	stage.m_off = true;
	stage.frame();
	stage.m_off = false;
	stage.frame();
	FGUI_CHECK(kept() && !stage.press('Y') && kept());

	stage.record();
	fixture.frame_without_ui();
	fixture.move(nowhere);
	fixture.frame_without_ui();
	stage.frame();
	FGUI_CHECK(kept());

	stage.record();
	stage.m_shown = false;
	stage.frame();
	FGUI_CHECK(stage.m_lost == 1 && !stage.m_state.m_exclusive.m_id);
	stage.m_shown = true;
	stage.frame(2);
	FGUI_CHECK(kept(0) && !fixture.part(ui_part::field).m_selected && stage.m_lost == 1 && !stage.press('Y') && kept(0));

	// a click on the box and one elsewhere in one frame
	stage.m_trace = {};
	fixture.click(stage.box());
	fixture.click(nowhere);
	stage.frame();
	FGUI_CHECK(!stage.records() && !stage.m_state.m_exclusive.m_id && stage.m_trace.m_committed == 0);
}

// from one box to another that is called before it, with something that was let go of in the same frame
FGUI_TEST(ui_key_two) {
	s_stage stage;
	s_ui_shortcut first{ 'A', 0 }, second{ 'B', 0 };
	const auto is = [](const s_ui_shortcut& shortcut, char key) { return shortcut == s_ui_shortcut{ static_cast<uint8_t>(key), 0 }; };
	s_ui_trace one, two;
	stage.m_draw = [&] {
		one.add(stage.m_ui.keybind("a", {}, first));
		two.add(stage.m_ui.keybind("b", {}, second));
	};
	stage.m_fixture.settle(stage);
	const auto a = mid(stage.part(ui_part::field, 0)), b = mid(stage.part(ui_part::field, 1));
	for (const bool finished : { false, true }) {
		one = two = {};
		stage.click(b);
		stage.m_fixture.key_down('N');
		stage.frame();
		if (finished)
			stage.m_fixture.key_up('N');
		stage.m_fixture.click(a);
		stage.frame();
		FGUI_CHECK(finished ? is(second, 'N') && two.is(1, 1, 0, 1) : is(second, 'B') && two.is(0, 0, 1, 1));
		FGUI_CHECK(one.m_activated == !finished);
		if (finished) // a new shortcut below comes first, the box above follows a frame later
			stage.frame();
		FGUI_CHECK(one.is(0, 0, 0, 1) && stage.m_fixture.part(ui_part::field, 0).m_selected && !stage.m_fixture.part(ui_part::field, 1).m_selected);
		stage.m_fixture.key_up('N');
		stage.m_fixture.key(finished ? uint8_t('M') : uint8_t(VK_ESCAPE));
		stage.frame();
		FGUI_CHECK(is(first, finished ? 'M' : 'A'));
	}
}

// on a device. compiled only, until window and device tests are allowed again ----------------------------------------

namespace {
	// the corners of the square, the ends of the bars and both swatches
	void check_picker_pixels(c_context& context, const std::function<pixels(const std::function<void()>&)>& show, UINT width) {
		c_ui_context ui;
		std::vector<s_ui_paint> parts;
		auto style = ui.style();
		style.m_painter = [](c_ui_context& drawn, const s_ui_paint& paint, void* user) {
			static_cast<std::vector<s_ui_paint>*>(user)->push_back(paint);
			drawn.paint_default(paint);
		};
		style.m_painter_user = &parts;
		ui.set_style(style);
		auto value = s_color::from_rgba8(0, 128, 0); // its marker lies on the right edge, halfway down
		auto bounds = s_rectf::from_edges(10.f, 10.f, 390.f, 110.f);
		const auto frame = [&] {
			return show([&] {
				parts.clear();
				ui.begin_frame(*context.get_renderer(), 0.f);
				s_ui_window_desc desc;
				desc.m_placement = &bounds;
				if (auto opened = ui.window("w", "Window", desc))
					ui.color_field("c", {}, value);
				ui.end_frame();
			});
		};
		const auto part = [&](ui_part which, size_t index = 0) {
			for (const auto& paint : parts)
				if (paint.m_part == which && !index--)
					return paint.m_bounds;
			FGUI_CHECK(!"no such part");
			return s_rectf{};
		};
		for (int i = 0; i < 3; ++i)
			frame();
		const auto field = mid(part(ui_part::field));
		for (const auto type : { input_event_type::mouse_down, input_event_type::mouse_up }) {
			s_input_event event;
			event.m_type = type;
			event.m_position = vec2i(static_cast<int>(field.m_x), static_cast<int>(field.m_y));
			event.m_has_position = true;
			context.get_input().push(event);
		}
		for (int i = 0; i < 3; ++i)
			frame();
		const auto image = frame();
		const auto is = [&](s_pointf at, int r, int g, int b, int tolerance = 6) {
			const auto& actual = image.at(static_cast<size_t>(at.m_y) * width + static_cast<size_t>(at.m_x));
			const int expected[] = { r, g, b };
			for (int c = 0; c < 3; ++c)
				if (std::abs(int(actual[c]) - expected[c]) > tolerance)
					return false;
			return true;
		};
		// inside of the round corners
		const auto square = part(ui_part::picker_square);
		FGUI_CHECK(is({ square.m_left + 3.5f, square.m_top + 3.5f }, 250, 255, 250, 8) && is({ square.m_right - 3.5f, square.m_top + 3.5f }, 5, 250, 5, 8));
		FGUI_CHECK(is({ square.m_left + 3.5f, square.m_bottom - 3.5f }, 5, 5, 5, 8) && is({ square.m_right - 3.5f, square.m_bottom - 3.5f }, 0, 5, 0, 8));
		FGUI_CHECK(is(inside(square, 0.5f, 0.5f), 64, 128, 64));
		const auto hue = part(ui_part::picker_bar, 0);
		FGUI_CHECK(is(inside(hue, 0.5f, 0.5f), 0, 255, 255) && is(inside(hue, 0.5f, 1.f / 6.f), 255, 255, 0) && is(inside(hue, 0.5f, 5.f / 6.f), 255, 0, 255));
		FGUI_CHECK(is(mid(part(ui_part::swatch, 0)), 0, 128, 0, 1) && is(mid(part(ui_part::swatch, 1)), 0, 128, 0, 1));
	}
}

FGUI_TEST(ui_pixels_color_dx11) {
	if (!owned_worker("ui_pixels_color_dx11"))
		return;
	c_dx11_host host;
	{
		c_context context;
		FGUI_RESULT(initialize_hosted(context, host.config()), ok);
		const auto target = host.make_target(400, 400);
		check_picker_pixels(context, [&](const std::function<void()>& draw) {
			host.clear(target, background);
			FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
			draw();
			FGUI_RESULT(end_frame_hosted(context), ok);
			return host.read(target);
		}, 400);
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
	host.finish();
}

FGUI_DX12_TEST(ui_pixels_color_dx12) {
	c_dx12_host host;
	c_dx12_ui hosted(host);
	hosted.start();
	hosted.loose();
	const auto target = host.make_target(400, 400);
	check_picker_pixels(hosted.context(), [&](const std::function<void()>& draw) { return host.read(show(host, hosted, target, draw)); }, 400);
	host.check();
	hosted.shutdown();
	finish(host);
}
