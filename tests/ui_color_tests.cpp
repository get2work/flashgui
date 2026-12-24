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
					m_trace.add(m_ui.color_field("c", "Color", m_value, m_alpha));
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
		FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3) && stage.m_trace.m_committed == 1 && stage.m_lost == 0 && stage.m_state.m_delayed_count == 0);
	}
	// the mouse lost there: the popup stays, but the press that waited is gone
	{
		s_color_stage stage;
		auto& fixture = stage.m_fixture;
		prepare(stage, 0, "018803");
		fixture.down(inside(stage.square(), 0.5f, 0.5f));
		fixture.m_input.cancel(input_cancel::capture_loss);
		stage.frame(3);
		FGUI_CHECK(is_rgb(stage.m_value, 1, 136, 3) && stage.m_trace.is(1, 1, 0) && stage.open() == 1 && stage.m_state.m_delayed_count == 0);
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
		FGUI_CHECK(stage.has('N') && stage.used() == "111111" && !stage.records());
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
			const float room = static_cast<float>(field.width()) - 2.f * stage.m_ui.metrics().m_control_padding;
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
