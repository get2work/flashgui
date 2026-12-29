#include "hosted_dx12_cases.h"
#include "ui_fixture.h"
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"
#include "../flashgui/ui_paint.h"
#include <crtdbg.h>
#include <cfenv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr float invalid_pitches[] = { 0.f, -1.f, 1.e-30f, (std::numeric_limits<float>::max)(),
		std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN() };
	constexpr size_t role_count = static_cast<size_t>(ui_color::count);
	constexpr ui_preset presets[] = { ui_preset::slate, ui_preset::vermilion, ui_preset::basalt, ui_preset::cinder, ui_preset::tundra, ui_preset::nebula, ui_preset::mint, ui_preset::azure, ui_preset::light };

	// in the order of ui_color, calculated apart from the library
	constexpr uint32_t expected_values[][role_count] = {
		{ // slate
			0x080A0D, 0x0A0C10, 0x0B0E12, 0x080B10, 0x070A0D, 0x0D1014, 0x0D1014, 0x181C24, 0x21252D, 0x171B23,
			0x2E323A, 0x252931, 0x14181F, 0x13171D, 0x282B2F, 0x3A3D41, 0x282B2F, 0xE2E8F0, 0x8F949B, 0x82878E,
			0x5D6267, 0x0A0E16, 0x77A1D6, 0x374A63, 0xDC80AD, 0xA7C0E1, 0x2C3B4E, 0x1B242F, 0x151920, 0x181C24,
			0x3C4E67, 0x303E52, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x090E14, 0x080C11,
			0x080B10, 0x1D2229, 0x2A2D31, 0x404349, 0x71767C, 0xFFFFFF
		},
		{ // vermilion
			0x050708, 0x07090B, 0x080A0C, 0x06090C, 0x05070A, 0x0A0C0F, 0x0A0C0F, 0x131419, 0x1C1D22, 0x121318,
			0x2A2B30, 0x202227, 0x101116, 0x0F1015, 0x27292B, 0x393B3E, 0x27292B, 0xE8ECF4, 0x92959B, 0x85888D,
			0x5E6166, 0x07090C, 0xE14C50, 0x632426, 0xE78245, 0xE49499, 0x4A1F22, 0x281418, 0x151115, 0x131419,
			0x61292D, 0x482227, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x080C11, 0x07090D,
			0x06090C, 0x191B20, 0x292B2D, 0x3F4146, 0x73757B, 0xFFFFFF
		},
		{ // basalt
			0x080808, 0x09090A, 0x0B0B0B, 0x080A0C, 0x07080A, 0x0C0C0D, 0x0C0C0D, 0x181819, 0x212122, 0x171718,
			0x2F2F30, 0x252527, 0x141415, 0x131314, 0x2A2A2A, 0x3C3C3D, 0x2A2A2A, 0xECECEF, 0x969698, 0x88888B,
			0x616162, 0x0A0A0C, 0xD2D2D5, 0x5E5E60, 0xEABF53, 0xDDDDE0, 0x474749, 0x272729, 0x171718, 0x181819,
			0x5E5E60, 0x484849, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x090D11, 0x080A0D,
			0x080A0C, 0x1E1E20, 0x2C2C2C, 0x424244, 0x767678, 0xFFFFFF
		},
		{ // cinder
			0x080504, 0x090605, 0x0B0706, 0x08080A, 0x070607, 0x0C0908, 0x0C0908, 0x16120F, 0x201B18, 0x15110E,
			0x2E2926, 0x24201C, 0x130F0C, 0x120E0B, 0x2B2725, 0x3E3A37, 0x2B2725, 0xF5ECE4, 0x9C948F, 0x8E8781,
			0x645F5B, 0x170C05, 0xDD9765, 0x63432D, 0xEDC159, 0xE7BD9E, 0x4A3323, 0x291C15, 0x18110C, 0x16120F,
			0x61442F, 0x493425, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x090B0F, 0x08090B,
			0x08080A, 0x1C1815, 0x2D2927, 0x45403C, 0x7B7470, 0xFFFFFF
		},
		{ // tundra
			0x040609, 0x05080B, 0x06090C, 0x05080D, 0x04060B, 0x070B0E, 0x070B0E, 0x0E1418, 0x171D21, 0x0D1317,
			0x252B2F, 0x1B2226, 0x0B1115, 0x0A1013, 0x25292C, 0x363B3F, 0x25292C, 0xE0F0F6, 0x8C979D, 0x7F898F,
			0x596266, 0x051116, 0x60B8C7, 0x2B525A, 0xA28CDF, 0x99D1DC, 0x213E45, 0x132327, 0x0C1418, 0x0E1418,
			0x2D525A, 0x233E45, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x070B12, 0x06090E,
			0x05080D, 0x141B1F, 0x272B2E, 0x3B4247, 0x6E777C, 0xFFFFFF
		},
		{ // nebula
			0x090411, 0x0B0514, 0x0D0718, 0x090712, 0x080510, 0x0F081A, 0x0F081A, 0x1D1230, 0x261B39, 0x1C112E,
			0x342946, 0x2B203C, 0x180F29, 0x170E27, 0x2C2734, 0x3F3A47, 0x2C2734, 0xF5F0FF, 0x9C96A7, 0x8E8899,
			0x666071, 0x061610, 0x37D29E, 0x1C5C4D, 0xDB5FFA, 0x8CDFC9, 0x1B4441, 0x14242C, 0x151326, 0x1D1230,
			0x265A59, 0x23434C, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x0A0A16, 0x090813,
			0x090712, 0x241835, 0x2E2936, 0x463F52, 0x7B7587, 0xFFFFFF
		},
		{ // mint
			0x050809, 0x070B0C, 0x070C0E, 0x060A0D, 0x05080B, 0x0A0F11, 0x0A0F11, 0x161F23, 0x1F282C, 0x151E22,
			0x2C3539, 0x232C30, 0x121A1D, 0x0F161A, 0x262A2B, 0x383C3E, 0x262A2B, 0xE5EEF1, 0x90979A, 0x83898C,
			0x5D6366, 0x061610, 0x37D29E, 0x1A5E49, 0x7AC9EE, 0x85DEC3, 0x17493B, 0x102A24, 0x0D191A, 0x161F23,
			0x226351, 0x1E4D42, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x080D12, 0x070A0E,
			0x060A0D, 0x1C2428, 0x282C2D, 0x3E4346, 0x71777A, 0xFFFFFF
		},
		{ // azure
			0x10141D, 0x141820, 0x181D27, 0x242A35, 0x1F242F, 0x141820, 0x141820, 0x222936, 0x2A313E, 0x1F2632,
			0x363D4A, 0x2C333F, 0x1D232F, 0x1B212C, 0x272A31, 0x40444D, 0x272A31, 0xE2E8F0, 0x9A9FA8, 0x8B9199,
			0x6A6F77, 0x0A0E16, 0x60A5FA, 0x32527C, 0xDC80AD, 0x9AC3F5, 0x2B4260, 0x1E2B3E, 0x1A222F, 0x222936,
			0x395880, 0x324968, 0xFFFFFF, 0x000000, 0x35D399, 0xFACC15, 0xF87171, 0x60A5FA, 0x2D333F, 0x252B36,
			0x2B323D, 0x222936, 0x2D3137, 0x444951, 0x747982, 0xE2E8F0
		},
		{ // light
			0xEDF1F6, 0xF8FAFD, 0xFFFFFF, 0xF4F5F7, 0xF8F9FA, 0xF8FAFD, 0xF8FAFD, 0xE0E9F3, 0xD6E0EA, 0xE3EBF4,
			0xC8D2DD, 0xD4DDE6, 0xE7EEF6, 0xF3F6FA, 0xBEC5CC, 0x959DA7, 0xBEC5CC, 0x172537, 0x404C5C, 0x4E5A68,
			0x6E7885, 0xFFFFFF, 0x124E97, 0x13417A, 0x8A235A, 0x143B6B, 0xBECEE2, 0xD7E1EE, 0xF5F7FA, 0xE0E9F3,
			0x91AED0, 0xAAC0DB, 0x172537, 0x000000, 0x085C3F, 0x794400, 0xA22135, 0x124E97, 0xECEFF2, 0xF3F4F7,
			0xEEF0F3, 0xE0E9F3, 0xACB3BC, 0x717B88, 0x4A5564, 0x172537
		},
	};

	uint32_t to_hex(const s_color& color) {
		const auto channel = [](float v) { return static_cast<uint32_t>(std::lround(v * 255.f)); };
		return channel(color.m_r) << 16 | channel(color.m_g) << 8 | channel(color.m_b);
	}

	double luminance(const s_color& color) {
		const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
		return 0.2126 * linear(color.m_r) + 0.7152 * linear(color.m_g) + 0.0722 * linear(color.m_b);
	}

	double contrast(const s_color& a, const s_color& b) {
		const double x = luminance(a), y = luminance(b);
		return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
	}

	struct s_pair {
		ui_color m_mark, m_plane;
		double m_least;
	};

	// text 4.5, marks 3. quiet borders are wanted, so what is under the pointer has to differ from what is not
	constexpr s_pair pairs[] = {
		{ ui_color::text_primary, ui_color::surface_panel, 4.5 }, { ui_color::text_primary, ui_color::surface_control_hot_top, 4.5 },
		{ ui_color::text_primary, ui_color::surface_edit, 4.5 }, { ui_color::text_secondary, ui_color::surface_edit, 4.5 }, { ui_color::text_header, ui_color::surface_header_hot_top, 4.5 },
		{ ui_color::text_primary, ui_color::selection, 4.5 }, { ui_color::text_primary, ui_color::primary_top, 4.5 },
		{ ui_color::text_secondary, ui_color::surface_panel, 4.5 }, { ui_color::text_secondary, ui_color::surface_popup, 4.5 },
		{ ui_color::text_secondary, ui_color::popup_hover, 4.5 }, { ui_color::text_muted, ui_color::surface_panel, 4.5 },
		{ ui_color::text_muted, ui_color::surface_inset, 4.5 }, { ui_color::text_muted, ui_color::surface_popup, 4.5 },
		{ ui_color::text_muted, ui_color::surface_hover, 4.5 }, { ui_color::text_on_accent, ui_color::accent, 4.5 },
		{ ui_color::text_muted, ui_color::surface_window, 4.5 }, { ui_color::text_secondary, ui_color::surface_chrome, 4.5 },
		{ ui_color::text_disabled, ui_color::surface_panel, 3 }, { ui_color::text_disabled, ui_color::surface_inset, 3 },
		{ ui_color::border_strong, ui_color::surface_panel, 1.7 }, { ui_color::border_strong, ui_color::surface_popup, 1.7 },
		{ ui_color::border_strong, ui_color::border_control, 1.25 }, { ui_color::surface_hover, ui_color::surface_inset, 1.05 },
		{ ui_color::accent, ui_color::surface_panel, 3 }, { ui_color::accent, ui_color::surface_inset, 3 },
		{ ui_color::accent, ui_color::surface_popup, 3 }, { ui_color::accent, ui_color::check_fill, 3 },
		{ ui_color::accent, ui_color::selection, 3 }, { ui_color::accent, ui_color::surface_header_top, 3 },
		{ ui_color::focus_ring, ui_color::surface_panel, 3 }, { ui_color::focus_ring, ui_color::surface_popup, 3 },
		{ ui_color::accent_capture, ui_color::surface_edit, 4.5 }, { ui_color::status_error, ui_color::surface_panel, 4.5 },
		{ ui_color::status_warning, ui_color::surface_panel, 4.5 }, { ui_color::status_success, ui_color::surface_chrome, 4.5 }
	};
	static_assert(std::size(pairs) == 35);

	enum state { rest, hover, pressed, focused, disabled };

	s_rectf box(float left, float top, float right, float bottom) {
		return s_rectf::from_edges(left, top, right, bottom);
	}

	s_ui_paint make(ui_part part, const s_rectf& bounds, float value = 0.f, float value_end = 0.f) {
		s_ui_paint paint;
		paint.m_part = part;
		paint.m_bounds = bounds;
		paint.m_value = value;
		paint.m_value_end = value_end;
		return paint;
	}

	s_ui_paint make_item(ui_item_look look, const s_rectf& bounds, bool selected = false) {
		auto paint = make(ui_part::item, bounds, static_cast<float>(look));
		paint.m_selected = selected;
		return paint;
	}

	s_ui_paint with_inner(s_ui_paint paint, const s_rectf& inner) {
		paint.m_inner = inner;
		return paint;
	}

	s_ui_paint colored(s_ui_paint paint, const s_color& color) {
		paint.m_color = color;
		return paint;
	}

	s_ui_paint lit(s_ui_paint paint, float hover, float press) {
		paint.m_hover = hover;
		paint.m_press = press;
		return paint;
	}

	s_ui_paint chosen(s_ui_paint paint) {
		paint.m_selected = true;
		return paint;
	}

	// every part in every state, next to the panel of the mockup at the same place
	class c_sheet {
	public:
		static constexpr float width = 1860.f, height = 850.f;

		c_sheet(c_renderer& renderer, const s_ui_style& style, bool text = true) : m_renderer(renderer), m_style(style), m_text(text) {}

		void draw() {
			panel();
			states();
			popups();
		}

	private:
		enum align { start, centre, end };

		const s_color& color(ui_color role) const { return m_style.m_theme[role]; }

		void put(s_ui_paint paint, state now = rest) {
			if (now == hover || now == pressed)
				paint.m_hover = 1.f;
			if (now == pressed)
				paint.m_press = 1.f;
			paint.m_enabled = now != disabled;
			draw_ui_part(m_renderer, m_style, paint);
			if (now == focused)
				draw_ui_part(m_renderer, m_style, make(ui_part::focus, paint.m_bounds, paint.m_part == ui_part::radio || paint.m_part == ui_part::toggle ? 1.f : 0.f));
		}

		void quad(const s_rectf& bounds, const s_color& fill) { m_renderer.draw_quad_desc({ bounds, fill, 0.f, pixel_snap::nearest }); }

		void text(const char* words, const s_rectf& bounds, ui_color role, align where = start, float size = 14.f, bool semibold = false) {
			if (!m_text)
				return;

			const float scale = m_renderer.dpi_scale();
			const int size_px = static_cast<int>(size * scale + 0.5f);
			const auto weight = semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
			const auto extent = m_renderer.measure_text(words, L"Segoe UI", size_px, weight);
			const float left = bounds.m_left * scale, right = bounds.m_right * scale, middle = (bounds.m_top + bounds.m_bottom) * 0.5f * scale;
			const float x = where == start ? left : where == end ? right - extent.x : (left + right - extent.x) * 0.5f;
			const auto& c = color(role);
			// the middle of a capital lies 0.73 em below the top of segoe ui's line
			m_renderer.draw_text(words, { static_cast<int>(std::lround(x)), static_cast<int>(std::lround(middle - 0.73f * size_px)) }, L"Segoe UI", size_px, { c.m_r, c.m_g, c.m_b, c.m_a }, weight);
		}

		void group(const char* title, const s_rectf& bounds, bool open = true, state now = rest) {
			const auto head = box(bounds.m_left, bounds.m_top, bounds.m_right, bounds.m_top + 31);
			put(with_inner(make(ui_part::group, bounds, open ? 1.f : 0.f), head), now);
			text(title, box(bounds.m_left + 16, head.m_top, head.m_right, head.m_bottom), now == disabled ? ui_color::text_disabled : ui_color::text_primary, start, 14, true);
		}

		void check_row(const char* label, const s_rectf& bounds, float value, state now = rest, ui_color role = ui_color::text_primary) {
			if (now == hover)
				put(make(ui_part::row_hover, bounds), now);
			text(label, bounds, now == disabled ? ui_color::text_disabled : role);
			const float middle = (bounds.m_top + bounds.m_bottom) * 0.5f;
			put(make(ui_part::check, box(bounds.m_right - 16, middle - 8, bounds.m_right, middle + 8), value), now);
		}

		void slider(const s_rectf& bounds, float value, state now = rest) {
			put(make(ui_part::track, bounds, 0.f, value), now);
			const float x = bounds.m_left + 2 + (float(bounds.width()) - 4) * value, y = (bounds.m_top + bounds.m_bottom) * 0.5f;
			auto blade = make(ui_part::blade, box(x - 3, y - 8, x + 3, y + 8));
			blade.m_inner = bounds;
			put(blade, now == focused ? rest : now);
		}

		void button(const char* label, const s_rectf& bounds, state now = rest, bool primary = false, float size = 14.f) {
			auto paint = make(ui_part::button, bounds);
			paint.m_selected = primary;
			put(paint, now);
			const float down = now == pressed ? 1.f : 0.f;
			text(label, box(bounds.m_left, bounds.m_top + down, bounds.m_right, bounds.m_bottom + down), now == disabled ? ui_color::text_disabled : ui_color::text_primary, centre, size);
		}

		void field(const char* words, s_ui_paint paint, state now = rest, align where = centre, ui_color role = ui_color::text_primary) {
			put(paint, now);
			const auto area = paint.m_inner.empty() ? box(paint.m_bounds.m_left + 8, paint.m_bounds.m_top, paint.m_bounds.m_right - 8, paint.m_bounds.m_bottom) : paint.m_inner;
			text(words, area, now == disabled ? ui_color::text_disabled : role, where);
		}

		static s_ui_paint make_combo(const s_rectf& bounds) {
			return with_inner(make(ui_part::field, bounds), box(bounds.m_left + 8, bounds.m_top, bounds.m_right - 27, bounds.m_bottom));
		}

		static s_ui_paint make_stepper(const s_rectf& bounds) {
			return with_inner(make(ui_part::field, bounds), box(bounds.m_left + 25, bounds.m_top, bounds.m_right - 25, bounds.m_bottom));
		}

		// coordinates of the mockup's screenshot, moved by the caller of the scene
		void panel() {
			const auto at = [](float left, float top, float right, float bottom) { return box(left - 12, top - 54, right - 12, bottom - 54); };
			quad(box(0, 0, width, height), s_color::from_rgba8(27, 29, 33));
			auto frame = with_inner(make(ui_part::window, at(22, 64, 922, 890), 1.f), at(22, 64, 922, 113));
			put(frame);
			text("Workbench", at(37, 76, 180, 98), ui_color::text_primary, start, 18, true);
			for (int i = 0; i < 4; ++i) {
				const char* names[] = { "General", "Appearance", "Shortcuts", "Statistics" };
				const float y = 144.f + 32 * i;
				put(make_item(ui_item_look::navigation, at(29, y, 184, y + 32), i == 1), i == 2 ? hover : rest);
				text(names[i], at(65, y, 184, y + 32), i == 1 || i == 2 ? ui_color::text_primary : ui_color::text_secondary, start, 14, i == 1);
			}
			for (int i = 0; i < 3; ++i) {
				const char* names[] = { "Theme", "Text", "Motion" };
				const float x = 203.f + 84 * i;
				put(with_inner(make_item(ui_item_look::tab, at(x, 65, x + 84, 112), i == 0), at(x + 6, 74, x + 78, 102)), i == 1 ? hover : rest);
				text(names[i], at(x, 74, x + 84, 102), i < 2 ? ui_color::text_primary : ui_color::text_secondary, centre, 14, i == 0);
			}

			group("Interface", at(203, 124, 548, 532));
			text("Theme", at(216, 163, 535, 191), ui_color::text_primary);
			field("Slate", chosen(make_combo(at(216, 195, 535, 219))), rest, start);
			check_row("Animate state changes", at(216, 343, 535, 371), 1.f);
			check_row("Show tooltips", at(216, 375, 535, 403), 1.f, hover);
			check_row("Follow system contrast", at(216, 407, 535, 435), 0.f, disabled);
			text("Panel opacity", at(216, 439, 535, 467), ui_color::text_primary);
			field("84 %", make(ui_part::field, at(479, 441, 535, 465)));
			slider(at(216, 476, 535, 486), 0.84f);
			text("Row height", at(216, 495, 535, 523), ui_color::text_primary);
			field("28", make_stepper(at(423, 497, 535, 521)));

			group("Presets", at(203, 548, 548, 742));
			put(make(ui_part::list, at(216, 587, 535, 647)));
			put(make_item(ui_item_look::list, at(218, 589, 533, 617), true));
			text("Default", at(228, 589, 533, 617), ui_color::text_primary);
			text("Presentation", at(228, 617, 533, 645), ui_color::text_secondary);
			button("Apply", at(216, 653, 317, 677), rest, true);
			button("Duplicate", at(325, 653, 426, 677));
			button("Delete", at(434, 653, 535, 677), disabled);
			auto wrong = make(ui_part::field, at(216, 685, 455, 709));
			wrong.m_error = true;
			field("Default", wrong, rest, start);
			button("Rename", at(463, 685, 535, 709));
			text("A preset with this name already exists.", at(216, 716, 535, 734), ui_color::status_error, start, 12);

			group("Inline settings", at(564, 124, 909, 328));
			const char* names[] = { "Tint", "Opacity", "Mode", "Shortcut", "Quick search" };
			for (int i = 0; i < 5; ++i)
				check_row(names[i], at(577, 163.f + 32 * i, 896, 191.f + 32 * i), 1.f);
			field("#77A1D6", make(ui_part::field, at(796, 165, 872, 189)));
			slider(at(649, 204, 812, 214), 0.75f);
			field("75 %", make(ui_part::field, at(820, 197, 872, 221)));
			field("Balanced", make_combo(at(649, 229, 872, 253)), rest, start);
			field("Ctrl + K", make(ui_part::field, at(746, 261, 811, 285)));
			button("Clear", at(819, 261, 872, 285));
			auto recording = chosen(make(ui_part::field, at(820, 293, 872, 317)));
			recording.m_editing = true;
			field("...", recording, rest, centre, ui_color::accent_capture);

			group("Content filter", at(564, 344, 909, 504));
			put(with_inner(make(ui_part::item, at(577, 383, 896, 411), static_cast<float>(ui_item_look::tree), 1.f), at(574, 383, 588, 411)));
			check_row("     Shapes", at(577, 383, 896, 411), 0.5f);
			check_row("Rectangles", at(595, 411, 896, 439), 1.f);
			check_row("Ellipses", at(595, 439, 896, 467), 1.f);
			check_row("Paths", at(595, 467, 896, 495), 0.f, rest, ui_color::text_secondary);

			group("States", at(564, 520, 909, 798));
			for (int i = 0; i < 5; ++i) {
				const char* states[] = { "Rest", "Hover", "Pressed", "Focus", "Disabled" };
				const float x = 577 + 65.4f * i;
				text(states[i], at(x, 559, x + 57.4f, 575), ui_color::text_muted, centre, 12);
				button("Save", at(x, 579, x + 57.4f, 603), static_cast<state>(i), false, 12);
				put(make(ui_part::check, at(x + 20.7f, 611, x + 36.7f, 627), i == 4 ? 0.f : 1.f), static_cast<state>(i));
			}
			text("Exporting", at(577, 659, 896, 687), ui_color::text_primary);
			text("62 %", at(577, 659, 896, 687), ui_color::text_secondary, end);
			put(make(ui_part::track, at(577, 691, 896, 697), 0.f, 0.62f));
			put(make(ui_part::tooltip, at(577, 735, 896, 784), 1.f));
			text("Tooltip: short help for the focused or hovered row.", at(588, 743, 896, 759), ui_color::text_primary, start, 12);
			group("Advanced", at(564, 814, 909, 846), false);

			// over the rows below it, as its layer puts it
			put(make(ui_part::popup, at(216, 221, 535, 337)));
			for (int i = 0; i < 4; ++i) {
				const char* items[] = { "Slate", "Basalt", "Cinder", "Tundra" };
				const float y = 223.f + 28 * i;
				put(make_item(ui_item_look::menu, at(218, y, 533, y + 28), i == 0), i == 1 ? hover : rest);
				text(items[i], at(228, y, 533, y + 28), i < 2 ? ui_color::text_primary : ui_color::text_secondary);
			}
		}

		void states() {
			quad(box(930, 0, 1500, height), color(ui_color::surface_panel));
			const char* names[] = { "rest", "hover", "pressed", "focus", "disabled" };
			for (int i = 0; i < 5; ++i)
				text(names[i], cell(i, 6, 16), ui_color::text_muted, centre, 12);

			float y = 28;
			const auto row = [&](const char* name, float size, const auto& each) {
				text(name, box(940, y, 1040, y + size), ui_color::text_secondary, start, 12);
				for (int i = 0; i < 5; ++i)
					each(cell(i, y, size), static_cast<state>(i));
				y += size + 8;
			};
			const auto control = [this](ui_part part, float value, float value_end, float extent) {
				return [=](const s_rectf& c, state now) {
					const float x = std::floor((c.m_left + c.m_right - extent) * 0.5f);
					put(make(part, box(x, c.m_top, x + extent, c.m_bottom), value, value_end), now);
				};
			};
			row("button", 24, [&](const s_rectf& c, state now) { button("Save", c, now); });
			row("primary", 24, [&](const s_rectf& c, state now) { button("Apply", c, now, true); });
			row("field", 24, [&](const s_rectf& c, state now) { field("Text", make(ui_part::field, c), now, start); });
			row("typing", 24, [&](const s_rectf& c, state now) { auto p = make(ui_part::field, c); p.m_editing = true; field("Text", p, now, start); });
			row("recording", 24, [&](const s_rectf& c, state now) { auto p = chosen(make(ui_part::field, c)); p.m_editing = true; field("...", p, now); });
			row("error", 24, [&](const s_rectf& c, state now) { auto p = make(ui_part::field, c); p.m_error = true; field("Text", p, now, start); });
			row("combo", 24, [&](const s_rectf& c, state now) { field("Item", make_combo(c), now, start); });
			row("combo open", 24, [&](const s_rectf& c, state now) { field("Item", chosen(make_combo(c)), now, start); });
			row("stepper", 24, [&](const s_rectf& c, state now) { field("28", make_stepper(c), now); });
			row("stepper at end", 24, [&](const s_rectf& c, state now) { auto p = make_stepper(c); p.m_value = 1.f; field("0", p, now); });
			row("check", 16, control(ui_part::check, 0, 0, 16));
			row("check on", 16, control(ui_part::check, 1, 0, 16));
			row("check mixed", 16, control(ui_part::check, 0.5f, 0, 16));
			row("radio", 16, control(ui_part::radio, 0, 0, 16));
			row("radio on", 16, control(ui_part::radio, 1, 0, 16));
			row("toggle", 16, control(ui_part::toggle, 0, 0, 28));
			row("toggle on", 16, control(ui_part::toggle, 1, 0, 28));
			row("slider", 10, [&](const s_rectf& c, state now) { slider(c, 0.15f + 0.2f * static_cast<int>(now), now); });
			row("range", 10, [&](const s_rectf& c, state now) { put(make(ui_part::track, c, 0.3f, 0.7f), now); });
			row("progress", 6, control(ui_part::track, 0, 0.62f, 62));
			row("list item", 24, [&](const s_rectf& c, state now) { put(make_item(ui_item_look::list, c), now); });
			row("selected", 24, [&](const s_rectf& c, state now) { put(make_item(ui_item_look::list, c, true), now); });
			row("menu item", 24, [&](const s_rectf& c, state now) { put(make_item(ui_item_look::menu, c), now); });
			row("current", 24, [&](const s_rectf& c, state now) { put(make_item(ui_item_look::menu, c, true), now); });
			row("navigation", 26, [&](const s_rectf& c, state now) { put(make_item(ui_item_look::navigation, c), now); });
			row("selected", 26, [&](const s_rectf& c, state now) { put(make_item(ui_item_look::navigation, c, true), now); });
			row("tab selected", 26, [&](const s_rectf& c, state now) {
				put(with_inner(make_item(ui_item_look::tab, c, true), box(c.m_left + 6, c.m_top, c.m_right - 6, c.m_bottom - 6)), now);
			});
			y = 28;
			const auto side = [](float top, float size) { return box(1420, top, 1484, top + size); };
			for (int i = 0; i < 5; ++i) {
				const auto now = static_cast<state>(i);
				put(make(ui_part::scroll_thumb, box(1420.f + 14 * i, 28, 1430.f + 14 * i, 78)), now);
				for (const float open : { 0.f, 1.f })
					put(with_inner(make(ui_part::item, side(90.f + 40 * i + 18 * open, 16), static_cast<float>(ui_item_look::tree), open), side(90.f + 40 * i + 18 * open, 16)), now == focused ? rest : now);
				group("", side(300.f + 44 * i, 38), true, now);
				group("", side(530.f + 40 * i, 32), false, now);
			}
			auto fixed = with_inner(make(ui_part::group, side(735, 38), 1.f, 1.f), side(735, 31));
			put(fixed);
			put(make(ui_part::tooltip, side(790, 24), 0.5f));
			put(make(ui_part::list, side(822, 20)), disabled);
		}

		// what lies over the rest, and the picker as its control puts it together
		void popups() {
			quad(box(1500, 0, width, height), color(ui_color::surface_panel));
			const auto& accent = color(ui_color::accent);
			put(make(ui_part::popup, box(1516, 12, 1764, 288)));
			const auto square = box(1528, 24, 1708, 204), hue = box(1718, 24, 1732, 204), alpha = box(1740, 24, 1754, 204);
			put(colored(make(ui_part::picker_square, square), { 0.f, 0.44f, 1.f }));
			put(make(ui_part::picker_bar, hue));
			put(colored(make(ui_part::picker_bar, alpha, 1.f), accent));
			put(colored(make(ui_part::picker_marker, box(1602, 47, 1616, 61)), accent));
			put(with_inner(colored(make(ui_part::picker_marker, box(1716, 124, 1734, 130), 1.f), { 0.f, 0.44f, 1.f }), hue));
			put(with_inner(colored(make(ui_part::picker_marker, box(1738, 66, 1756, 72), 1.f), accent), alpha));
			auto faint = accent;
			faint.m_a = 0.6f;
			put(colored(make(ui_part::swatch, box(1528, 214, 1564, 238)), accent));
			put(colored(make(ui_part::swatch, box(1568, 214, 1604, 238)), faint));
			field("#77A1D699", make(ui_part::field, box(1612, 214, 1754, 238)), rest, start);
			for (int i = 0; i < 4; ++i)
				field("119", make(ui_part::field, box(1528.f + 57.5f * i, 252, 1582.f + 57.5f * i, 276)));

			// swatches in every state, clear to opaque
			for (int i = 0; i < 5; ++i) {
				auto fill = color(ui_color::accent_capture);
				fill.m_a = 0.25f * i;
				put(colored(make(ui_part::swatch, box(1776, 16.f + 28 * i, 1802, 34.f + 28 * i)), fill), static_cast<state>(i));
				put(colored(chosen(make(ui_part::swatch, box(1816, 16.f + 28 * i, 1842, 34.f + 28 * i))), accent), static_cast<state>(i));
			}
			const s_color corners[] = { {}, { 1.f, 1.f, 0.f }, { 0.f, 0.f, 0.f }, { 0.5f, 0.5f, 0.5f }, accent };
			for (int i = 0; i < 5; ++i) {
				quad(box(1776, 160.f + 22 * i, 1842, 182.f + 22 * i), corners[i]);
				put(colored(make(ui_part::picker_marker, box(1782, 164.f + 22 * i, 1796, 178.f + 22 * i)), corners[i]));
				put(make(ui_part::picker_marker, box(1810, 162.f + 22 * i, 1816, 180.f + 22 * i), 1.f));
				put(make(ui_part::picker_marker, box(1822, 168.f + 22 * i, 1840, 174.f + 22 * i), 1.f));
			}

			// the same bars lying down
			put(make(ui_part::picker_bar, box(1516, 300, 1764, 314)));
			put(colored(make(ui_part::picker_bar, box(1516, 322, 1764, 336), 1.f), accent));
			put(with_inner(make(ui_part::picker_marker, box(1637, 298, 1643, 316), 1.f), box(1516, 300, 1764, 314)));

			const ui_color levels[] = { ui_color::status_info, ui_color::status_success, ui_color::status_warning, ui_color::status_error };
			const char* names[] = { "Information", "Success", "Warning", "Error" };
			for (int i = 0; i < 4; ++i) {
				const float y = 350.f + 56 * i;
				put(colored(make(ui_part::notification, box(1516, y, 1716, y + 48), i == 1 ? 0.5f : 1.f), color(levels[i])));
				if (i != 1) {
					text(names[i], box(1528, y + 6, 1712, y + 24), levels[i], start, 14, true);
					text("The profile was saved.", box(1528, y + 24, 1712, y + 42), ui_color::text_primary, start, 12);
				}
				put(colored(make(ui_part::badge, box(1730, y, 1842, y + 18)), color(levels[i])), i == 3 ? disabled : rest);
				text(i == 3 ? "Disabled" : "Not verified", box(1730, y, 1842, y + 18), i == 3 ? ui_color::text_disabled : levels[i], centre, 12);
			}

			text("Section", box(1516, 580, 1580, 600), ui_color::text_muted, start, 12);
			put(make(ui_part::separator, box(1568, 589.5f, 1842, 590.5f)));
			put(make(ui_part::separator, box(1679, 606, 1680, 700)));
			put(make(ui_part::popup, box(1516, 606, 1664, 706)));
			for (int i = 0; i < 3; ++i) {
				const char* items[] = { "Rename", "Duplicate", "Delete" };
				const float y = 608.f + 28 * i + (i == 2 ? 9 : 0);
				put(make_item(ui_item_look::menu, box(1518, y, 1662, y + 28), i == 1), i == 1 ? hover : rest);
				text(items[i], box(1528, y, 1662, y + 28), ui_color::text_primary);
			}
			put(make(ui_part::separator, box(1526, 668, 1654, 669)));
			put(make(ui_part::list, box(1696, 606, 1842, 694)));
			for (int i = 0; i < 3; ++i) {
				const float y = 608.f + 28 * i;
				put(make_item(ui_item_look::list, box(1698, y, 1828, y + 28), i == 0), i == 1 ? pressed : rest);
				text(i == 1 ? "Pressed" : "Entry", box(1708, y, 1828, y + 28), ui_color::text_primary);
			}
			put(make(ui_part::scroll_thumb, box(1830, 608, 1840, 650)));

			// half dark is still readable below a dialog
			group("Behind a dialog", box(1516, 720, 1842, 832));
			button("Save", box(1528, 760, 1620, 784), rest, true);
			check_row("Follow the system", box(1528, 792, 1830, 820), 1.f);
			put(make(ui_part::shade, box(1680, 712, width, height), 1.f));
		}

		static s_rectf cell(int column, float y, float size) {
			const float x = 1040.f + 74 * column;
			return box(x, y, x + 66, y + size);
		}

		c_renderer& m_renderer;
		const s_ui_style& m_style;
		const bool m_text;
	};

	std::string sheet_folder() {
		char value[MAX_PATH]{};
		const auto length = GetEnvironmentVariableA("FGUI_SHEETS", value, MAX_PATH);
		return length && length < MAX_PATH ? value : "";
	}

	// for the eye, only when a folder is named
	void save(const std::string& name, const pixels& image, UINT width) {
		const auto folder = sheet_folder();
		if (folder.empty())
			return;

		BITMAPFILEHEADER file{};
		BITMAPINFOHEADER info{};
		info.biSize = sizeof(info);
		info.biWidth = static_cast<LONG>(width);
		info.biHeight = -static_cast<LONG>(image.size() / width);
		info.biPlanes = 1;
		info.biBitCount = 32;
		file.bfType = 0x4D42;
		file.bfOffBits = sizeof(file) + sizeof(info);
		file.bfSize = static_cast<DWORD>(file.bfOffBits + image.size() * 4);
		auto swapped = image;
		for (auto& pixel : swapped)
			std::swap(pixel[0], pixel[2]);
		std::ofstream out(folder + "\\" + name + ".bmp", std::ios::binary);
		out.write(reinterpret_cast<const char*>(&file), sizeof(file));
		out.write(reinterpret_cast<const char*>(&info), sizeof(info));
		out.write(reinterpret_cast<const char*>(swapped.data()), static_cast<std::streamsize>(swapped.size() * 4));
		FGUI_CHECK(out.good());
	}

	class c_look_stage {
	public:
		virtual ~c_look_stage() = default;
		virtual pixels draw(UINT width, UINT height, float scale, const painting& paint) = 0; // over black
	};

	// the recording backend, and the formulas of pixel.hlsl on the cpu. shows where something lies and in which color, and
	// says nothing about what a graphics api makes of it
	class c_cpu_stage final : public c_look_stage {
	public:
		c_cpu_stage() {
			auto backend = std::make_unique<c_cpu_backend>();
			m_backend = backend.get();
			m_renderer = s_backend_access::make_renderer(std::move(backend), m_input, {});
			m_renderer->initialize();
		}

		void record(UINT width, UINT height, float scale, const painting& paint) {
			m_backend->m_width = width;
			m_backend->m_height = height;
			FGUI_CHECK(m_renderer->set_dpi_scale(scale));
			m_renderer->begin_frame();
			paint(*m_renderer);
			m_renderer->end_frame();
		}

		pixels draw(UINT width, UINT height, float scale, const painting& paint) override {
			record(width, height, scale, paint);
			pixels out(size_t(width) * height, { 0, 0, 0, 255 });
			for (const auto& cmd : m_backend->m_list.cmds) {
				const auto* const texture = cmd.texture >= 2 ? &m_backend->m_textures[cmd.texture - 2] : nullptr;
				for (uint32_t i = 0; i < cmd.instance_count; ++i)
					blend(out, int(width), cmd.scissor, m_backend->m_list.instances[cmd.first_instance + i], texture);
			}
			return out;
		}

		size_t instances() const { return m_backend->m_list.instances.size(); }

	private:
		using color4 = std::array<double, 4>; // premultiplied

		struct s_texture {
			uint32_t m_width = 0, m_height = 0;
			std::vector<uint8_t> m_pixels;
		};

		class c_cpu_backend final : public c_backend {
		public:
			void begin_frame() override { m_list.clear(); } // an empty frame is not submitted
			void submit(const s_draw_list& list) override { m_list = list; }
			void end_frame() override {}
			void abandon_frame() override {}
			void post_present() override {}
			texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* data) override {
				m_textures.push_back({ width, height, std::vector<uint8_t>(data, data + size_t(width) * height * 4) });
				return static_cast<texture_handle>(m_textures.size() + 1);
			}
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

			s_draw_list m_list;
			std::vector<s_texture> m_textures;
			uint32_t m_width = 0, m_height = 0;
		};

		static double saturate(double v) { return std::clamp(v, 0., 1.); }
		static color4 premultiply(double r, double g, double b, double a) { return { r * a, g * a, b * a, a }; }

		static color4 unpack(float x, float y) {
			const double hx = std::floor(x / 4096.), hy = std::floor(y / 4096.);
			return premultiply(hx / 4080, (x - hx * 4096) / 4080, hy / 4080, (y - hy * 4096) / 4080);
		}

		static double cover_box(double x, double y, double w, double h) {
			const auto side = [](double p, double size) { return saturate(std::min(p + 0.5, 1.) + std::min(size - p + 0.5, 1.) - 1); };
			return side(x, w) * side(y, h);
		}

		static double corner_distance(double px, double py, double w, double h, const DirectX::XMFLOAT4& r) {
			const double radii[] = { r.x, r.y, r.z, r.w }, dx[] = { px, w - px, w - px, px }, dy[] = { py, py, h - py, h - py };
			double nearest = 1e9;
			for (int i = 0; i < 4; ++i) {
				const double x = radii[i] - dx[i], y = radii[i] - dy[i];
				nearest = std::min(nearest, radii[i] - std::hypot(std::max(x, 0.), std::max(y, 0.)) - std::min(std::max(x, y), 0.));
			}
			return nearest;
		}

		static double triangle_distance(const s_shape_instance& s, double x, double y) {
			const double p[3][2] = { { s.uv.x, s.uv.y }, { s.uv.z, s.uv.w }, { s.params.x, s.params.y } };
			const auto cross = [](double ax, double ay, double bx, double by) { return ax * by - ay * bx; };
			const double sign = cross(p[1][0] - p[0][0], p[1][1] - p[0][1], p[2][0] - p[0][0], p[2][1] - p[0][1]) < 0 ? -1 : 1;
			double nearest = 1e9;
			for (int i = 0; i < 3; ++i) {
				const auto &a = p[i], &b = p[(i + 1) % 3];
				nearest = std::min(nearest, sign * cross(b[0] - a[0], b[1] - a[1], x - a[0], y - a[1]) / std::hypot(b[0] - a[0], b[1] - a[1]));
			}
			return nearest;
		}

		// sx and sy on the target, x and y in the unrotated box
		static color4 shade(const s_shape_instance& s, const s_texture* texture, double sx, double sy, double x, double y) {
			const double w = s.size.x, h = s.size.y;
			double coverage = 0;
			switch (s.shape_type) {
			case 0:
				coverage = saturate(std::min({ x, w - x, y, h - y }) + 0.5);
				break;
			case 4: {
				const double ax = s.params.x, ay = s.params.y, bx = s.params.z - ax, by = s.params.w - ay, dot = bx * bx + by * by;
				const double t = dot > 0 ? saturate(((sx - ax) * bx + (sy - ay) * by) / dot) : 0;
				coverage = saturate(0.5 * std::max(double(s.stroke_width), 1.) - std::hypot(sx - ax - bx * t, sy - ay - by * t) + 0.5) * saturate(s.stroke_width);
				break;
			}
			case 5: {
				if (!texture || x < 0 || y < 0 || x >= w || y >= h)
					return {};
				const auto column = static_cast<uint32_t>((s.uv.x + (s.uv.z - s.uv.x) * x / w) * texture->m_width), row = static_cast<uint32_t>((s.uv.y + (s.uv.w - s.uv.y) * y / h) * texture->m_height);
				coverage = texture->m_pixels[(size_t(std::min(row, texture->m_height - 1)) * texture->m_width + std::min(column, texture->m_width - 1)) * 4 + 3] / 255.;
				break;
			}
			case 6:
				coverage = saturate(triangle_distance(s, sx, sy) + 0.5);
				break;
			case 8: {
				const double width = s.stroke_width, d = corner_distance(x, y, w, h, s.params);
				const double outer = std::min(cover_box(x, y, w, h), saturate(d + 0.5));
				const double inner = std::min(cover_box(x - width, y - width, w - 2 * width, h - 2 * width), saturate(d - width + 0.5));
				auto fill = premultiply(s.clr.x, s.clr.y, s.clr.z, s.clr.w);
				const auto border = unpack(s.uv.z, s.uv.w), bottom = unpack(s.uv.x, s.uv.y);
				for (int c = 0; c < 4; ++c) {
					if (s.uv.x >= 0)
						fill[c] += (bottom[c] - fill[c]) * saturate(y / h);
					fill[c] = fill[c] * inner + border[c] * (outer - inner);
				}
				return fill;
			}
			default:
				FGUI_CHECK(!"a shape the painter does not use");
			}
			return premultiply(s.clr.x, s.clr.y, s.clr.z, s.clr.w * coverage);
		}

		static void blend(pixels& out, int width, const s_rect& scissor, const s_shape_instance& s, const s_texture* texture) {
			const double cx = s.pos.x + s.size.x * 0.5, cy = s.pos.y + s.size.y * 0.5, sine = std::sin(double(s.rotation)), cosine = std::cos(double(s.rotation));
			const double reach_x = (std::abs(cosine) * s.size.x + std::abs(sine) * s.size.y) * 0.5 + 1, reach_y = (std::abs(sine) * s.size.x + std::abs(cosine) * s.size.y) * 0.5 + 1;
			const int left = std::max(scissor.left, int(std::floor(cx - reach_x))), right = std::min(scissor.right, int(std::ceil(cx + reach_x)));
			const int top = std::max(scissor.top, int(std::floor(cy - reach_y))), bottom = std::min(scissor.bottom, int(std::ceil(cy + reach_y)));
			for (int y = top; y < bottom; ++y)
				for (int x = left; x < right; ++x) {
					const double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
					const auto source = shade(s, texture, x + 0.5, y + 0.5, cosine * dx + sine * dy + s.size.x * 0.5, cosine * dy - sine * dx + s.size.y * 0.5);
					auto& pixel = out[size_t(y) * width + x];
					for (int c = 0; c < 4; ++c)
						pixel[c] = static_cast<uint8_t>(saturate(source[c] + pixel[c] / 255. * (1 - source[3])) * 255 + 0.5);
				}
		}

		c_input m_input;
		c_cpu_backend* m_backend = nullptr;
		std::unique_ptr<c_renderer> m_renderer;
	};

	class c_dx11_stage final : public c_look_stage {
	public:
		c_dx11_stage() { FGUI_RESULT(initialize_hosted(m_context, m_host.config()), ok); }

		pixels draw(UINT width, UINT height, float scale, const painting& paint) override {
			const auto target = m_host.make_target(width, height);
			m_host.clear(target, { 0, 0, 0, 255 });
			auto& renderer = *m_context.get_renderer();
			FGUI_CHECK(renderer.set_dpi_scale(scale));
			FGUI_RESULT(begin_frame_hosted(m_context, target.frame()), ok);
			paint(renderer);
			FGUI_RESULT(end_frame_hosted(m_context), ok);
			return m_host.read(target);
		}

		void finish() {
			FGUI_RESULT(shutdown_hosted(m_context), ok);
			m_host.check_messages();
			m_host.finish();
		}

	private:
		c_dx11_host m_host;
		c_context m_context;
	};

	struct s_view {
		const pixels& m_pixels;
		int m_width;

		const rgba& at(int x, int y) const { return m_pixels.at(size_t(y) * m_width + x); }
	};

	rgba to_rgba(const s_color& color) {
		const uint32_t hex = to_hex(color);
		return { uint8_t(hex >> 16), uint8_t(hex >> 8), uint8_t(hex), 255 };
	}

	int distance(const rgba& a, const rgba& b) {
		int worst = 0;
		for (int c = 0; c < 4; ++c)
			worst = std::max(worst, std::abs(a[c] - b[c]));
		return worst;
	}

	struct s_margins {
		int m_left = 1000, m_top = 1000, m_right = 1000, m_bottom = 1000;
	};

	// how far a mark stays away from the edges of its box. faint edges do not count
	s_margins find_mark(const s_view& view, int left, int top, int right, int bottom, const rgba& mark) {
		s_margins margins;
		for (int y = top; y < bottom; ++y)
			for (int x = left; x < right; ++x)
				if (distance(view.at(x, y), mark) < 60) {
					margins.m_left = std::min(margins.m_left, x - left);
					margins.m_top = std::min(margins.m_top, y - top);
					margins.m_right = std::min(margins.m_right, right - 1 - x);
					margins.m_bottom = std::min(margins.m_bottom, bottom - 1 - y);
				}
		return margins;
	}

	// in double like the renderer, 20.4f * 1.25f would be a tie
	int to_pixel(float units, float scale) {
		return static_cast<int>(std::floor(static_cast<double>(units) * scale + 0.5 + 1. / 256.)); // ties like the painter
	}

	// one unit of a border, a divider or the line below a header
	int thin_line(float scale) {
		return scale < 2.f ? 1 : 2;
	}

	void check_shapes(c_look_stage& stage, float scale, ui_density density) {
		s_ui_style style;
		style.m_metrics = make_metrics(density);
		const auto& theme = style.m_theme;
		const auto role = [&](ui_color which) { return to_rgba(theme[which]); };
		constexpr float width = 200, height = 120;
		const float side = style.m_metrics.m_check;
		const int border = thin_line(scale), ring = to_pixel(2, scale), columns = to_pixel(width, scale);
		// odd places, so that edges fall between pixels at every fractional scale
		const auto button = box(11, 7, 74, 31), check = box(90.3f, 9.6f, 90.3f + side, 9.6f + side), mixed = box(120.7f, 9.1f, 120.7f + side, 9.1f + side);
		const auto radio = box(150.4f, 9.2f, 150.4f + side, 9.2f + side), head = box(11, 50, 111, 90), combo = box(121, 50, 186, 74);
		const auto draw = [&](c_renderer& renderer) {
			renderer.draw_quad_desc({ box(0, 0, width, height), theme[ui_color::surface_panel] });
			const auto put = [&](const s_ui_paint& paint) { draw_ui_part(renderer, style, paint); };
			put(make(ui_part::button, button));
			put(make(ui_part::focus, button));
			put(make(ui_part::check, check, 1.f));
			put(make(ui_part::focus, check));
			put(make(ui_part::check, mixed, 0.5f));
			put(make(ui_part::radio, radio, 1.f));
			put(with_inner(make(ui_part::group, head, 1.f), box(11, 50, 111, 81)));
			put(with_inner(make(ui_part::field, combo), box(129, 50, 159, 74)));
		};
		const auto frame = stage.draw(columns, to_pixel(height, scale), scale, draw);
		const s_view view{ frame, columns };

		// the ring touches the button on all sides and is solid, then one sharp border
		const int left = to_pixel(button.m_left, scale), top = to_pixel(button.m_top, scale), right = to_pixel(button.m_right, scale), bottom = to_pixel(button.m_bottom, scale);
		const int x = (left + right) / 2, y = (top + bottom) / 2;
		const auto edge = [&](int distance_out, const rgba& expected) {
			FGUI_CHECK(view.at(x, top - 1 - distance_out) == expected && view.at(x, bottom + distance_out) == expected);
			FGUI_CHECK(view.at(left - 1 - distance_out, y) == expected && view.at(right + distance_out, y) == expected);
		};
		edge(ring, role(ui_color::surface_panel));
		for (int i = 0; i < ring; ++i)
			edge(i, role(ui_color::focus_ring));
		for (int i = 0; i < border; ++i)
			edge(-1 - i, role(ui_color::border_button));
		FGUI_CHECK(view.at(x, top + border) != role(ui_color::border_button) && view.at(left + border, y) != role(ui_color::border_button));

		// marks sit in the middle to the pixel
		const int size = to_pixel(side, scale);
		int number = 0;
		for (const auto& bounds : { check, mixed, radio }) {
			const int l = to_pixel(bounds.m_left, scale), t = to_pixel(bounds.m_top, scale), in = border + 1;
			// an even circle has no pixel that its edge covers completely
			const int tolerance = number == 2 ? 6 : 0;
			for (const auto& pixel : { view.at(l + size / 2, t), view.at(l + size / 2, t + size - 1), view.at(l, t + size / 2), view.at(l + size - 1, t + size / 2) }) {
				if (distance(pixel, role(ui_color::accent)) > tolerance)
					std::printf("mark %d at %.2f: border [%d,%d,%d]\n", number, scale, pixel[0], pixel[1], pixel[2]);
				FGUI_CHECK(distance(pixel, role(ui_color::accent)) <= tolerance);
			}
			const auto m = find_mark(view, l + in, t + in, l + size - in, t + size - in, role(ui_color::accent));
			if (m.m_left != m.m_right || m.m_top != m.m_bottom || m.m_left > size / 2)
				std::printf("mark %d at %.2f: margins %d %d %d %d in %d\n", number, scale, m.m_left, m.m_top, m.m_right, m.m_bottom, size);
			FGUI_CHECK(m.m_left == m.m_right && m.m_top == m.m_bottom && m.m_left <= size / 2);
			++number;
		}
		// the ring of a small box follows it as well
		const int cl = to_pixel(check.m_left, scale), ct = to_pixel(check.m_top, scale);
		FGUI_CHECK(view.at(cl - 1, ct + size / 2) == role(ui_color::focus_ring) && view.at(cl + size, ct + size / 2) == role(ui_color::focus_ring));
		FGUI_CHECK(view.at(cl + size / 2, ct - 1) == role(ui_color::focus_ring) && view.at(cl + size / 2, ct + size) == role(ui_color::focus_ring));

		// a triangle is its own mirror image, and as far from the top as from the bottom but for the odd pixel
		// the arcs of the field have nearly its color, so stay clear of them
		const int clear = to_pixel(4, scale), fl = to_pixel(159, scale) + clear, fr = to_pixel(combo.m_right, scale) - border - clear;
		const int ft = to_pixel(combo.m_top, scale) + clear, fb = to_pixel(combo.m_bottom, scale) - clear;
		const auto m = find_mark(view, fl, ft, fr, fb, role(ui_color::text_secondary));
		FGUI_CHECK(m.m_left < 1000 && std::abs(m.m_left - m.m_right) <= 1 && std::abs(m.m_top - m.m_bottom) <= 1);
		for (int row = ft; row < fb; ++row)
			for (int i = 0; fl + m.m_left + i < fr - 1 - m.m_right - i; ++i)
				FGUI_CHECK(distance(view.at(fl + m.m_left + i, row), view.at(fr - 1 - m.m_right - i, row)) <= 1);

		// the header ends with one line, the body starts below it
		const int hx = to_pixel(60, scale), line = to_pixel(81, scale) - 1;
		for (int i = 0; i < border; ++i)
			FGUI_CHECK(view.at(hx, line - i) == role(ui_color::border_subtle));
		FGUI_CHECK(view.at(hx, line + 1) == role(ui_color::surface_panel) && view.at(hx, line - border) != role(ui_color::border_subtle));
	}

	// the same size at every position, or a blade breathes while it is dragged and a check box while its window moves
	void check_blade(c_look_stage& stage, float scale) {
		s_ui_style style;
		const int columns = to_pixel(140, scale);
		for (int step = 0; step < 24; ++step) {
			const float x = 60 + step * 0.17f;
			const auto track = box(10.3f, 20.4f, 130, 30.4f);
			auto blade = make(ui_part::blade, box(x - 3, 17.4f, x + 3, 33.4f));
			blade.m_inner = track;
			const auto frame = stage.draw(columns, to_pixel(80, scale), scale, [&](c_renderer& renderer) {
				draw_ui_part(renderer, style, make(ui_part::check, box(x, 40.3f, x + 18, 58.3f)));
				draw_ui_part(renderer, style, make(ui_part::track, track, 0.f, 0.f));
				draw_ui_part(renderer, style, blade);
			});
			const s_view view{ frame, columns };
			const int row = to_pixel(25, scale), border = thin_line(scale);
			int white_count = 0, check_width = 0, high = 0, low = 0;
			for (int i = 0; i < columns; ++i) {
				white_count += view.at(i, row) == rgba{ 255, 255, 255, 255 };
				check_width += view.at(i, to_pixel(49, scale)) != rgba{ 0, 0, 0, 255 };
			}
			FGUI_CHECK(check_width == to_pixel(18, scale));
			FGUI_CHECK(white_count == to_pixel(6, scale) - 2 * border);
			const int middle = to_pixel(x, scale) - (to_pixel(6, scale) & 1 ? 0 : 1), top = to_pixel(track.m_top, scale), bottom = to_pixel(track.m_bottom, scale);
			for (int i = 1; view.at(middle, top - i) == rgba{ 255, 255, 255, 255 }; ++i)
				++high;
			for (int i = 0; view.at(middle, bottom + i) == rgba{ 255, 255, 255, 255 }; ++i)
				++low;
			if (high != low || !high)
				std::printf("blade at %.2f, %.2f: %d above, %d below\n", x, scale, high, low);
			FGUI_CHECK(high == low && high > 0);
		}
	}

	constexpr float line_scales[] = { 1.f, 1.25f, 1.5f, 1.75f, 2.f };
	constexpr float lines_width = 320, lines_height = 280;

	struct s_line_case {
		const char* m_name;
		s_ui_paint m_paint;
		ui_color m_line;
	};

	// multiples of four units, so that every edge is a whole pixel at all of these scales
	std::vector<s_line_case> line_cases() {
		std::vector<s_line_case> cases{
			{ "button", make(ui_part::button, box(8, 8, 72, 32)), ui_color::border_button },
			{ "primary", chosen(make(ui_part::button, box(88, 8, 152, 32))), ui_color::accent },
			{ "field", make(ui_part::field, box(168, 8, 232, 32)), ui_color::border_control },
			{ "check", make(ui_part::check, box(248, 8, 264, 24)), ui_color::border_check },
			{ "check on", make(ui_part::check, box(272, 8, 288, 24), 1.f), ui_color::accent },
			{ "radio", make(ui_part::radio, box(296, 8, 312, 24)), ui_color::border_check },
			{ "list", make(ui_part::list, box(8, 44, 72, 76)), ui_color::border_control },
			{ "popup", make(ui_part::popup, box(88, 44, 152, 76)), ui_color::border_strong },
			{ "tooltip", make(ui_part::tooltip, box(168, 44, 232, 76), 1.f), ui_color::border_strong },
			{ "toggle", make(ui_part::toggle, box(248, 44, 276, 60)), ui_color::border_control },
			{ "track", make(ui_part::track, box(248, 68, 312, 80)), ui_color::border_strong },
			{ "blade", make(ui_part::blade, box(292, 44, 300, 60)), ui_color::surface_window },
			{ "group", with_inner(make(ui_part::group, box(8, 88, 104, 188), 1.f), box(8, 88, 104, 119)), ui_color::border_subtle },
			{ "closed group", with_inner(make(ui_part::group, box(120, 88, 216, 120)), box(120, 88, 216, 120)), ui_color::border_subtle },
			{ "window", with_inner(make(ui_part::window, box(120, 128, 216, 192)), box(120, 128, 216, 152)), ui_color::border_strong },
			{ "stepper", with_inner(make(ui_part::field, box(232, 88, 312, 112)), box(256, 88, 288, 112)), ui_color::border_control },
			{ "notification", colored(make(ui_part::notification, box(8, 204, 104, 236), 1.f), { 1.f, 0.f, 0.f }), ui_color::border_strong },
			{ "swatch", colored(make(ui_part::swatch, box(120, 204, 152, 228)), { 1.f, 0.f, 0.f }), ui_color::border_strong },
			{ "open swatch", chosen(colored(make(ui_part::swatch, box(168, 204, 200, 228)), { 1.f, 0.f, 0.f, 0.5f })), ui_color::accent },
			{ "picker square", colored(make(ui_part::picker_square, box(216, 204, 280, 268)), { 1.f, 0.f, 0.f }), ui_color::border_strong },
			{ "hue", make(ui_part::picker_bar, box(296, 204, 312, 268)), ui_color::border_strong },
			{ "alpha", colored(make(ui_part::picker_bar, box(8, 252, 104, 268), 1.f), { 1.f, 0.f, 0.f }), ui_color::border_strong }
		};
		return cases;
	}

	void draw_lines(c_renderer& renderer) {
		const s_ui_style style;
		renderer.draw_quad_desc({ box(0, 0, lines_width, lines_height), style.m_theme[ui_color::surface_panel] });
		for (const auto& each : line_cases())
			draw_ui_part(renderer, style, each.m_paint);
		draw_ui_part(renderer, style, make(ui_part::focus, box(240, 140, 304, 164)));
	}

	// reports every wrong line before it fails
	void check_lines(const char* api, const pixels& frame, float scale) {
		const s_ui_theme theme = s_ui_style().m_theme;
		const s_view view{ frame, to_pixel(lines_width, scale) };
		const auto role = [&](ui_color which) { return to_rgba(theme[which]); };
		int wrong = 0;
		// counts from the pixel at x, y on
		const auto run = [&](int x, int y, int step_x, int step_y, ui_color color, int tolerance = 1) {
			int length = 0;
			for (; length < 16 && distance(view.at(x, y), role(color)) <= tolerance; ++length, x += step_x, y += step_y) {}
			return length;
		};
		const auto expect = [&](const char* name, const char* place, int length, int wanted) {
			if (length != wanted) {
				std::printf("%s %.2f, %s %s: %d pixels instead of %d\n", api, scale, name, place, length, wanted);
				++wrong;
			}
		};

		const int thin = thin_line(scale);
		for (const auto& each : line_cases()) {
			const auto& bounds = each.m_paint.m_bounds;
			const int left = to_pixel(bounds.m_left, scale), top = to_pixel(bounds.m_top, scale), right = to_pixel(bounds.m_right, scale), bottom = to_pixel(bounds.m_bottom, scale);
			const int x = (left + right) / 2, y = (top + bottom) / 2;
			// the top of an even circle is not covered completely
			const int tolerance = each.m_paint.m_part == ui_part::radio || each.m_paint.m_part == ui_part::toggle ? 6 : 1;
			expect(each.m_name, "left", run(left, y, 1, 0, each.m_line, tolerance), thin);
			expect(each.m_name, "right", run(right - 1, y, -1, 0, each.m_line, tolerance), thin);
			expect(each.m_name, "top", run(x, top, 0, 1, each.m_line, tolerance), thin);
			expect(each.m_name, "bottom", run(x, bottom - 1, 0, -1, each.m_line, tolerance), thin);
		}

		// lines inside of a part end where the part below begins
		const int header = to_pixel(119, scale) - 1, title = to_pixel(152, scale) - 1, stepper = to_pixel(100, scale) - to_pixel(8, scale);
		expect("header", "line", run(to_pixel(56, scale), header, 0, -1, ui_color::border_subtle), thin);
		expect("title bar", "line", run(to_pixel(168, scale), title, 0, -1, ui_color::border_subtle), thin);
		expect("stepper", "left divider", run(to_pixel(256, scale) - 1, stepper, -1, 0, ui_color::border_subtle), thin);
		expect("stepper", "right divider", run(to_pixel(288, scale), stepper, 1, 0, ui_color::border_subtle), thin);
		int sign = 0;
		for (int y = to_pixel(92, scale); y < to_pixel(108, scale); ++y)
			sign += view.at(to_pixel(244, scale), y) == role(ui_color::text_primary);
		expect("stepper", "minus", sign, to_pixel(1.15f, scale)); // as heavy as text, not as thin as a line
		FGUI_CHECK(view.at(to_pixel(56, scale), header + 1) == role(ui_color::surface_panel));

		// the header fills its container up to the border, the panel's color in between would be a gap
		const int head_left = to_pixel(8, scale) + thin, head_right = to_pixel(104, scale) - thin, head_top = to_pixel(88, scale) + thin;
		const int bar = (head_top + header + 1) / 2, closed_bottom = to_pixel(120, scale) - thin;
		FGUI_CHECK(view.at(head_left, bar) == role(ui_color::accent) && view.at(to_pixel(120, scale) + thin, bar) == role(ui_color::border_strong));
		FGUI_CHECK(distance(view.at(head_right - 1, bar), view.at(head_right - 8, bar)) == 0);
		for (int y = head_top; y <= header; ++y)
			FGUI_CHECK(view.at(to_pixel(56, scale), y) != role(ui_color::surface_panel));
		for (int y = head_top; y < closed_bottom; ++y)
			FGUI_CHECK(view.at(to_pixel(168, scale), y) != role(ui_color::surface_panel));

		// the ring is no thin line
		const int ring = to_pixel(2, scale);
		expect("focus", "left", run(to_pixel(240, scale) - 1, to_pixel(152, scale), -1, 0, ui_color::focus_ring), ring);
		expect("focus", "top", run(to_pixel(272, scale), to_pixel(140, scale) - 1, 0, -1, ui_color::focus_ring), ring);
		FGUI_CHECK(!wrong);
	}

	rgba over(const rgba& below, const s_color& top) {
		const auto channel = [&](int below_channel, float v) { return static_cast<uint8_t>(std::lround(v * top.m_a * 255 + below_channel * (1 - top.m_a))); };
		return { channel(below[0], top.m_r), channel(below[1], top.m_g), channel(below[2], top.m_b), 255 };
	}

	struct s_frame_view {
		pixels m_pixels;
		s_view m_view;
		float m_scale;

		s_frame_view(c_look_stage& stage, float width, float height, float scale, const std::function<void(const std::function<void(const s_ui_paint&)>&)>& paint, const s_ui_style& style = {})
			: m_pixels(stage.draw(to_pixel(width, scale), to_pixel(height, scale), scale, [&](c_renderer& renderer) {
				renderer.draw_quad_desc({ box(0, 0, width, height), style.m_theme[ui_color::surface_panel], 0.f, pixel_snap::nearest });
				paint([&](const s_ui_paint& part) { draw_ui_part(renderer, style, part); });
			})), m_view{ m_pixels, to_pixel(width, scale) }, m_scale(scale) {}
		s_frame_view(const s_frame_view&) = delete;

		const rgba& at(int x, int y) const { return m_view.at(x, y); }

		// the first and last column and row with anything in them
		std::array<int, 4> extent(const rgba& empty) const {
			std::array<int, 4> e{ 1 << 20, 1 << 20, -1, -1 };
			for (int y = 0; y < int(m_pixels.size()) / m_view.m_width; ++y)
				for (int x = 0; x < m_view.m_width; ++x)
					if (at(x, y) != empty)
						e = { std::min(e[0], x), std::min(e[1], y), std::max(e[2], x), std::max(e[3], y) };
			return e;
		}
	};

	void expect(const char* what, float scale, const rgba& color, const rgba& wanted, int tolerance = 0) {
		if (distance(color, wanted) > tolerance)
			std::printf("%s at %.2f: %d %d %d instead of %d %d %d\n", what, scale, color[0], color[1], color[2], wanted[0], wanted[1], wanted[2]);
		FGUI_CHECK(distance(color, wanted) <= tolerance);
	}

	s_color pure_hue(double hue) {
		const auto channel = [hue](double shift) { return static_cast<float>(std::clamp(std::abs(std::fmod(hue * 6 + shift, 6.) - 3) - 1, 0., 1.)); };
		return { channel(0), channel(4), channel(2) };
	}

	void check_colors(c_look_stage& stage, float scale) {
		const s_ui_style style;
		const auto role = [&](ui_color which) { return to_rgba(style.m_theme[which]); };
		const auto panel = role(ui_color::surface_panel), light = role(ui_color::text_muted), dark = role(ui_color::border_strong);
		const s_color tint{ 0.9f, 0.3f, 0.1f };
		const int border = thin_line(scale);

		// every color of the square is the one that its place stands for, also if it is none
		for (const auto& bounds : { box(7.3f, 5.6f, 107.3f, 105.6f), box(7.3f, 5.6f, 107.3f, 79.2f) })
			for (const s_color& hue : { s_color(0.f, 0.5f, 1.f), s_color(1.f, 0.f, 0.f) }) {
				const s_frame_view view(stage, 120, 120, scale, [&](const auto& put) { put(colored(make(ui_part::picker_square, bounds), hue)); });
				const auto e = view.extent(panel);
				const int columns = e[2] - e[0] + 1, rows = e[3] - e[1] + 1, corner = to_pixel(4, scale);
				FGUI_CHECK(e[0] == to_pixel(bounds.m_left, scale) && e[1] == to_pixel(bounds.m_top, scale));
				FGUI_CHECK(std::abs(columns - bounds.width() * scale) <= 1 && std::abs(rows - bounds.height() * scale) <= 1);
				for (int y = border; y < rows - border; ++y)
					for (int x = border; x < columns - border; ++x) {
						if ((x < corner || x >= columns - corner) && (y < corner || y >= rows - corner))
							continue;
						const double saturation = (x + 0.5) / columns, value = 1 - (y + 0.5) / rows;
						const auto channel = [&](float v) { return static_cast<float>(value * (1 + (v - 1) * saturation)); };
						expect("square", scale, view.at(e[0] + x, e[1] + y), to_rgba({ channel(hue.m_r), channel(hue.m_g), channel(hue.m_b) }), 2);
					}
			}

		for (const bool down : { true, false }) {
			const auto bounds = down ? box(9.3f, 6.6f, 23.3f, 186.6f) : box(6.6f, 9.3f, 186.6f, 23.3f);
			const s_frame_view hues(stage, 200, 200, scale, [&](const auto& put) { put(make(ui_part::picker_bar, bounds)); });
			const s_frame_view fade(stage, 200, 200, scale, [&](const auto& put) { put(colored(make(ui_part::picker_bar, bounds, 1.f), tint)); });
			const auto e = hues.extent(panel);
			FGUI_CHECK(fade.extent(panel) == e);
			const int length = (down ? e[3] - e[1] : e[2] - e[0]) + 1, across = (down ? e[2] - e[0] : e[3] - e[1]) + 1, corner = to_pixel(3, scale);
			FGUI_CHECK(length == to_pixel(180, scale) && std::abs(across - 14 * scale) <= 1);
			for (int i = corner; i < length - corner; ++i)
				for (int j = border; j < across - border; ++j) {
					const int x = down ? e[0] + j : e[0] + i, y = down ? e[1] + i : e[1] + j;
					const float share = (i + 0.5f) / length;
					// a corner of the hue can lie half a pixel off
					expect("hue", scale, hues.at(x, y), to_rgba(pure_hue(share)), static_cast<int>(255 * 6 * 0.5 / length) + 2);
					const s_color top{ tint.m_r, tint.m_g, tint.m_b, 1 - share };
					const int off = std::min(distance(fade.at(x, y), over(light, top)), distance(fade.at(x, y), over(dark, top)));
					if (off > 2)
						std::printf("alpha at %.2f, %d of %d: off by %d\n", scale, i, length, off);
					FGUI_CHECK(off <= 2);
				}
		}

		// one flat color, or the same over two kinds of cells, and none of it past the rim
		const auto place = box(10.3f, 8.7f, 36.3f, 26.7f);
		const auto swatch = [&](const s_color& color) {
			return std::make_unique<s_frame_view>(stage, 50.f, 40.f, scale, [&](const auto& put) { put(colored(make(ui_part::swatch, place), color)); });
		};
		const auto warm = swatch({ 1.f, 0.f, 0.f }), cold = swatch({ 0.f, 0.f, 1.f }), half = swatch({ 1.f, 0.f, 0.f, 0.5f }), clear = swatch({ 1.f, 0.f, 0.f, 0.f });
		const auto e = warm->extent(panel);
		FGUI_CHECK(cold->extent(panel) == e && half->extent(panel) == e && clear->extent(panel) == e);
		int lights = 0, darks = 0, cells = 0;
		for (int y = e[1]; y <= e[3]; ++y)
			for (int x = e[0]; x <= e[2]; ++x) {
				const int edge = std::min({ x - e[0], e[2] - x, y - e[1], e[3] - y });
				if (edge < border)
					FGUI_CHECK(distance(warm->at(x, y), cold->at(x, y)) <= 8 && distance(clear->at(x, y), warm->at(x, y)) <= 8);
				const int corner = to_pixel(4, scale);
				// the arc of a corner leaves pixels empty that lie further in than the rim is wide
				const double radius = 4. * scale, px = radius - 0.5 - std::min(x - e[0], e[2] - x), py = radius - 0.5 - std::min(y - e[1], e[3] - y);
				if (px > 0 && py > 0 && std::hypot(px, py) > radius - 0.5) {
					const int leak = std::max(distance(warm->at(x, y), cold->at(x, y)), distance(clear->at(x, y), warm->at(x, y)));
					if (leak > 20)
						std::printf("corner at %.2f, %d %d: %d of the content\n", scale, x - e[0], y - e[1], leak);
					FGUI_CHECK(leak <= 20);
				}
				if (edge < border || (std::min(x - e[0], e[2] - x) < corner && std::min(y - e[1], e[3] - y) < corner))
					continue;
				expect("swatch", scale, warm->at(x, y), { 255, 0, 0, 255 });
				const bool is_light = clear->at(x, y) == light;
				++cells;
				lights += is_light;
				darks += clear->at(x, y) == dark;
				expect("half swatch", scale, half->at(x, y), over(is_light ? light : dark, { 1.f, 0.f, 0.f, 0.5f }), 1);
			}
		FGUI_CHECK(lights > 0 && darks > 0 && lights + darks == cells && std::min(lights, darks) * 2 > std::max(lights, darks));

		// capsule: a tint inside, and a rim that contains it
		const s_frame_view badge(stage, 90, 40, scale, [&](const auto& put) { put(colored(make(ui_part::badge, box(10, 10, 74, 28)), tint)); });
		const int bx = to_pixel(42, scale), by = to_pixel(19, scale), top = to_pixel(10, scale), left = to_pixel(10, scale);
		expect("badge", scale, badge.at(bx, by), over(panel, { tint.m_r, tint.m_g, tint.m_b, 0.14f }), 1);
		for (int i = 0; i < border; ++i)
			expect("badge rim", scale, badge.at(bx, top + i), over(over(panel, { tint.m_r, tint.m_g, tint.m_b, 0.14f }), { tint.m_r, tint.m_g, tint.m_b, 0.6f }), 2);
		expect("badge", scale, badge.at(bx, top + border), badge.at(bx, by));
		expect("outside a badge", scale, badge.at(left, top), panel);

		// a window that fills the target reaches into every corner and has no rim. its title bar as well, down to the same line
		for (const bool fills : { true, false })
			for (const bool titled : { true, false }) {
				const s_frame_view filled(stage, 80, 60, scale, [&](const auto& put) {
					auto part = make(ui_part::window, box(0, 0, 80, 60), 0.f, fills ? 1.f : 0.f);
					put(titled ? with_inner(part, box(0, 0, 80, 32)) : part);
				});
				const int right = to_pixel(80, scale) - 1, bottom = to_pixel(60, scale) - 1, line = to_pixel(32, scale) - 1;
				const auto above = role(titled ? ui_color::surface_chrome : ui_color::surface_window), below = role(ui_color::surface_window);
				if (fills) {
					for (int x = 0; x <= right; ++x) {
						expect("upper edge of a filling window", scale, filled.at(x, 0), above);
						expect("lower edge of a filling window", scale, filled.at(x, bottom), below);
					}
					for (int y = 0; y <= bottom; ++y)
						if (!titled || y <= line - border || y > line)
							for (const int x : { 0, right })
								expect("side of a filling window", scale, filled.at(x, y), y < line ? above : below);
				} else {
					expect("rim of a window", scale, filled.at(right / 2, bottom), role(ui_color::border_strong));
					FGUI_CHECK(filled.at(0, 0) != role(ui_color::border_strong) && filled.at(0, 0) != above);
				}
				if (titled)
					for (const int x : { fills ? 0 : border, right / 2 })
						expect("line of a title bar", scale, filled.at(x, line), role(ui_color::border_subtle));
			}

		// a disabled button is flat, and looks the same whatever its hover and press are
		const auto button_at = [&](bool enabled, float lit) {
			auto part = make(ui_part::button, box(10, 10, 74, 34));
			part.m_enabled = enabled;
			part.m_hover = part.m_press = lit;
			return std::make_unique<s_frame_view>(stage, 90.f, 44.f, scale, [&](const auto& put) { put(part); });
		};
		const auto off = button_at(false, 0.f), off_lit = button_at(false, 1.f), on = button_at(true, 0.f);
		const int first = to_pixel(10, scale) + border, final = to_pixel(34, scale) - border - 1;
		for (int y = first; y <= final; ++y) {
			expect("disabled button", scale, off->at(bx, y), role(ui_color::surface_control_off));
			expect("disabled button", scale, off_lit->at(bx, y), role(ui_color::surface_control_off));
		}
		expect("rim of a disabled button", scale, off->at(bx, first - 1), role(ui_color::border_subtle));
		FGUI_CHECK(on->at(bx, first) != off->at(bx, first) && on->at(bx, final) != off->at(bx, final));

		// the thumb is wider under the pointer, on both sides, and as long as before
		const auto see_thumb = [&](float hover, float press) {
			auto part = make(ui_part::scroll_thumb, box(10, 10, 20, 90));
			part.m_hover = hover;
			part.m_press = press;
			return std::make_unique<s_frame_view>(stage, 30.f, 100.f, scale, [&](const auto& put) { put(part); });
		};
		const auto thumb_at = [&](float hover, float press) { return see_thumb(hover, press)->extent(panel); };
		auto faint = style.m_theme[ui_color::text_muted];
		faint.m_a = 0.6f;
		const int thumb_x = to_pixel(15, scale), thumb_y = to_pixel(50, scale);
		expect("thumb at rest", scale, see_thumb(0.f, 0.f)->at(thumb_x, thumb_y), over(panel, faint), 1);
		expect("thumb under the pointer", scale, see_thumb(1.f, 0.f)->at(thumb_x, thumb_y), role(ui_color::text_secondary), 1);
		expect("thumb that is held", scale, see_thumb(1.f, 1.f)->at(thumb_x, thumb_y), role(ui_color::accent), 1);
		const auto quiet = thumb_at(0.f, 0.f);
		const int wider = to_pixel(1, scale);
		FGUI_CHECK(quiet[2] - quiet[0] + 1 == to_pixel(4, scale) && std::abs((quiet[0] - to_pixel(10, scale)) - (to_pixel(20, scale) - 1 - quiet[2])) <= 1);
		for (const auto& lit : { thumb_at(1.f, 0.f), thumb_at(0.f, 1.f) })
			FGUI_CHECK(lit[0] == quiet[0] - wider && lit[2] == quiet[2] + wider && lit[1] == quiet[1] && lit[3] == quiet[3]);

		// in full, half gone, gone
		const auto notice = box(10, 10, 110, 58);
		const auto notice_at = [&](float opacity) {
			return std::make_unique<s_frame_view>(stage, 120.f, 70.f, scale, [&](const auto& put) { put(colored(make(ui_part::notification, notice, opacity), tint)); });
		};
		const auto full = notice_at(1.f), fading = notice_at(0.5f), gone = notice_at(0.f);
		const int nx = left + border, ny = to_pixel(34, scale), bar = to_pixel(4, scale);
		for (int i = 0; i < bar; ++i)
			expect("level", scale, full->at(nx + i, ny), to_rgba(tint), 1);
		expect("notification", scale, full->at(nx + bar, ny), role(ui_color::surface_popup));
		expect("above the level", scale, full->at(nx, to_pixel(17, scale)), role(ui_color::surface_popup));
		FGUI_CHECK(distance(fading->at(nx + bar, ny), panel) < distance(full->at(nx + bar, ny), panel) + 1 && fading->at(nx, ny) != full->at(nx, ny));
		FGUI_CHECK(gone->extent(panel)[2] == -1);

		// half dark in full, whatever the shadows of the theme are
		for (const float opacity : { 1.f, 0.5f, 0.f, 7.f }) {
			const s_frame_view shade(stage, 20, 20, scale, [&](const auto& put) { put(make(ui_part::shade, box(0, 0, 20, 20), opacity)); });
			expect("shade", scale, shade.at(3, 3), over(panel, { 0.f, 0.f, 0.f, 0.5f * std::min(opacity, 1.f) }), 1);
		}

		// the marker shows its color between two rings
		const s_frame_view ring(stage, 40, 40, scale, [&](const auto& put) { put(colored(make(ui_part::picker_marker, box(10.4f, 10.4f, 24.4f, 24.4f)), tint)); });
		const auto r = ring.extent(panel);
		const int middle = (r[1] + r[3]) / 2;
		expect("marker", scale, ring.at((r[0] + r[2]) / 2, middle), to_rgba(tint), 1);
		expect("marker", scale, ring.at(r[0], middle), role(ui_color::surface_window), 12);
		expect("marker", scale, ring.at(r[0] + border, middle), { 255, 255, 255, 255 }, 40);
	}

	// parts that a list, a menu, tabs, navigation, a tree and a scroll bar are made of
	void check_items(c_look_stage& stage, float scale) {
		const s_ui_style style;
		const auto role = [&](ui_color which) { return to_rgba(style.m_theme[which]); };
		const auto panel = role(ui_color::surface_panel), accent = role(ui_color::accent);
		const int border = thin_line(scale), bar = to_pixel(4, scale);

		// rows two units inside leave the rim alone
		for (const auto part : { ui_part::list, ui_part::popup })
			for (const float x : { 8.f, 9.f, 10.f, 11.f }) {
				const s_frame_view view(stage, 120, 80, scale, [&](const auto& put) { put(make(part, box(x, x, x + 90, x + 60))); });
				const auto inside = role(part == ui_part::list ? ui_color::surface_inset : ui_color::surface_popup);
				for (int py = to_pixel(x + 2, scale); py < to_pixel(x + 58, scale); ++py)
					for (int px = to_pixel(x + 2, scale); px < to_pixel(x + 88, scale); ++px)
						FGUI_CHECK(distance(view.at(px, py), inside) <= 8);
			}

		const auto row = box(9.3f, 7.4f, 109.3f, 35.4f);
		const int left = to_pixel(row.m_left, scale), top = to_pixel(row.m_top, scale), right = to_pixel(row.m_right, scale), bottom = to_pixel(row.m_bottom, scale);
		const int x = (left + right) / 2, y = (top + bottom) / 2;
		const auto draw = [&](const s_ui_paint& paint) {
			return std::make_unique<s_frame_view>(stage, 120.f, 48.f, scale, [&](const auto& put) { put(paint); });
		};
		const auto picked = draw(make_item(ui_item_look::list, row, true)), current = draw(lit(make_item(ui_item_look::menu, row, true), 1.f, 0.f));
		expect("selected row", scale, picked->at(x, y), role(ui_color::selection));
		expect("current entry", scale, current->at(x, y), role(ui_color::popup_hover));
		for (const auto* each : { picked.get(), current.get() }) {
			FGUI_CHECK(each->at(left, y) == accent && each->at(left + bar - 1, y) == accent && each->at(left + bar, y) != accent && each->at(left - 1, y) == panel);
			FGUI_CHECK((each->extent(panel) == std::array<int, 4>{ left, top, right - 1, bottom - 1 }));
		}
		auto off = make_item(ui_item_look::list, row, true);
		off.m_enabled = false;
		expect("disabled row", scale, draw(off)->at(x, y), role(ui_color::surface_control_off));

		// an entry in the corner of its list stays clear of the rim, however round that is
		for (const float radius : { 4.f, 7.f, 10.f }) {
			s_ui_style round;
			round.m_metrics.m_radius_control = radius;
			const auto frame = box(8, 8, 88, 64), entry = box(10, 10, 86, 38);
			const auto list_with = [&](const std::function<void(const std::function<void(const s_ui_paint&)>&)>& more) {
				return std::make_unique<s_frame_view>(stage, 100.f, 72.f, scale, [&](const auto& put) { put(make(ui_part::list, frame)); more(put); }, round);
			};
			const auto empty = list_with([](const auto&) {});
			const auto marked = list_with([&](const auto& put) { put(make_item(ui_item_look::list, entry, true)); });
			const auto hot = list_with([&](const auto& put) { put(lit(make_item(ui_item_look::menu, entry, true), 1.f, 0.f)); });
			const int from = to_pixel(8, scale), end = to_pixel(88, scale), corner = to_pixel(radius, scale);
			for (int py = 0; py < corner; ++py)
				for (int px = 0; px < corner; ++px)
					if (std::hypot(corner - px - 0.5, corner - py - 0.5) > corner - border + 0.5)
						for (const auto* each : { marked.get(), hot.get() })
							for (const int place : { from + px, end - 1 - px })
								expect("rim beside an entry", scale, each->at(place, from + py), empty->at(place, from + py));
		}

		// what reacts to the pointer shows the press as well
		const auto plate = box(15.3f, 10.4f, 103.3f, 32.4f);
		for (const auto look : { ui_item_look::list, ui_item_look::navigation, ui_item_look::tab }) {
			const auto item = with_inner(make_item(look, row), plate);
			FGUI_CHECK(draw(item)->extent(panel)[2] == -1);
			expect("hovered", scale, draw(lit(item, 1.f, 0.f))->at(x, y), role(ui_color::surface_hover));
			expect("pressed", scale, draw(lit(item, 1.f, 1.f))->at(x, y), role(ui_color::surface_control_down));
		}

		// the plate of the navigation keeps a unit to its neighbors, its bar sits in the middle
		const auto place = draw(make_item(ui_item_look::navigation, row, true));
		const int gap = to_pixel(1, scale);
		FGUI_CHECK((place->extent(panel) == std::array<int, 4>{ left, top + gap, right - 1, bottom - 1 - gap }));
		const auto &plain = style.m_theme[ui_color::nav_selected], &strong = style.m_theme[ui_color::accent];
		const auto rim = [](float from, float to) { return from + (to - from) * 0.6f; };
		expect("rim of the chosen page", scale, place->at(x, top + gap), to_rgba({ rim(plain.m_r, strong.m_r), rim(plain.m_g, strong.m_g), rim(plain.m_b, strong.m_b) }), 1);
		const auto m = find_mark(place->m_view, left + border, top + gap, left + border + bar, bottom - gap, accent);
		FGUI_CHECK(m.m_left == 0 && m.m_right == 0 && m.m_top == m.m_bottom && m.m_top > border);

		const auto tab = draw(with_inner(make_item(ui_item_look::tab, row, true), plate));
		const int inset = to_pixel(5, scale), line = to_pixel(2, scale);
		FGUI_CHECK((tab->extent(panel) == std::array<int, 4>{ left + inset, to_pixel(plate.m_top, scale), right - inset - 1, bottom - 1 }));
		expect("tab", scale, tab->at(x, bottom - line), accent);
		const auto &hot = style.m_theme[ui_color::surface_hover], &tint = style.m_theme[ui_color::accent];
		const auto tinted = [](float from, float to) { return from + (to - from) * 0.14f; };
		expect("plate of a tab", scale, tab->at(x, y), over(panel, { tinted(hot.m_r, tint.m_r), tinted(hot.m_g, tint.m_g), tinted(hot.m_b, tint.m_b), 0.55f }), 1);

		// the triangle of a tree row is its own mirror image, open and closed, and stays inside its cell
		const auto cell = box(12.3f, 7.4f, 26.3f, 35.4f);
		for (const float open : { 0.f, 1.f }) {
			const auto view = draw(with_inner(make(ui_part::item, row, static_cast<float>(ui_item_look::tree), open), cell));
			const auto e = view->extent(panel);
			const int cl = to_pixel(cell.m_left, scale), cr = to_pixel(cell.m_right, scale);
			FGUI_CHECK(e[0] >= cl && e[2] < cr && std::abs((e[0] - cl) - (cr - 1 - e[2])) <= 2 && std::abs((e[1] - top) - (bottom - 1 - e[3])) <= 2);
			for (int py = e[1]; py <= e[3]; ++py)
				for (int px = e[0]; px <= e[2]; ++px)
					FGUI_CHECK(distance(view->at(px, py), open ? view->at(e[0] + e[2] - px, py) : view->at(px, e[1] + e[3] - py)) <= 1);
		}

		// a rest that is only padding stays empty, whatever is in front of the text
		c_cpu_stage recorder;
		const auto shapes = [&](const s_rectf& inner) {
			recorder.record(to_pixel(120, scale), to_pixel(48, scale), scale, [&](c_renderer& renderer) { draw_ui_part(renderer, style, with_inner(make(ui_part::field, box(10, 10, 110, 34)), inner)); });
			return recorder.instances();
		};
		FGUI_CHECK(shapes({}) == 1 && shapes(box(18, 10, 102, 34)) == 1 && shapes(box(44, 10, 102, 34)) == 1);
		FGUI_CHECK(shapes(box(18, 10, 83, 34)) == 2);  // a triangle
		FGUI_CHECK(shapes(box(35, 10, 85, 34)) == 7);  // two dividers, minus, and plus in three pieces
	}

	// at rest a control has a quiet rim, under the pointer a stronger one and another surface, disabled neither
	void check_states(c_look_stage& stage, float scale) {
		const auto place = box(8, 8, 72, 32), square = box(8, 8, 32, 32);
		const int border = thin_line(scale), left = to_pixel(8, scale), y = to_pixel(20, scale), inside = to_pixel(14, scale);
		for (const auto preset : presets) {
			s_ui_style style;
			style.m_theme = make_theme(make_palette(preset));
			for (const auto plane : { ui_color::surface_panel, ui_color::surface_window, ui_color::surface_popup, ui_color::surface_inset })
				FGUI_CHECK(contrast(style.m_theme[ui_color::border_check], style.m_theme[plane]) >= 1.8);
			FGUI_CHECK(contrast(style.m_theme[ui_color::border_check_hot], style.m_theme[ui_color::surface_hover]) >= 3.);
			const auto role = [&](ui_color which) { return to_rgba(style.m_theme[which]); };
			const auto draw = [&](s_ui_paint paint, state now) {
				paint.m_enabled = now != disabled;
				paint.m_hover = now == hover || now == disabled ? 1.f : 0.f;
				return std::make_unique<s_frame_view>(stage, 80.f, 40.f, scale, [&](const auto& put) { put(paint); }, style);
			};
			auto typing = make(ui_part::field, place);
			typing.m_editing = true;
			struct s_look {
				const char* m_name;
				s_ui_paint m_paint;
				ui_color m_rim, m_fill;
				state m_state;
			};
			const s_look looks[] = {
				{ "field", make(ui_part::field, place), ui_color::border_control, ui_color::surface_inset, rest },
				{ "field under the pointer", make(ui_part::field, place), ui_color::border_strong, ui_color::surface_hover, hover },
				{ "disabled field", make(ui_part::field, place), ui_color::border_control, ui_color::surface_inset, disabled },
				{ "field with a caret", typing, ui_color::accent, ui_color::surface_edit, rest },
				{ "open combo", chosen(make(ui_part::field, place)), ui_color::accent, ui_color::surface_inset, rest },
				{ "check box", make(ui_part::check, square), ui_color::border_check, ui_color::surface_inset, rest },
				{ "check box under the pointer", make(ui_part::check, square), ui_color::border_check_hot, ui_color::surface_hover, hover },
				{ "disabled check box", make(ui_part::check, square), ui_color::border_control, ui_color::surface_inset, disabled },
				{ "radio button", make(ui_part::radio, square), ui_color::border_check, ui_color::surface_inset, rest },
				{ "radio button under the pointer", make(ui_part::radio, square), ui_color::border_check_hot, ui_color::surface_hover, hover },
				{ "disabled radio button", make(ui_part::radio, square), ui_color::border_control, ui_color::surface_inset, disabled },
				{ "list", make(ui_part::list, place), ui_color::border_control, ui_color::surface_inset, rest },
				{ "popup", make(ui_part::popup, place), ui_color::border_strong, ui_color::surface_popup, rest },
			};
			for (const auto& look : looks) {
				const auto view = draw(look.m_paint, look.m_state);
				const int tolerance = look.m_paint.m_part == ui_part::radio ? 6 : 1; // the side of an even circle is not covered completely
				expect(look.m_name, scale, view->at(left, y), role(look.m_rim), tolerance);
				expect(look.m_name, scale, view->at(left + border, y), role(look.m_fill), tolerance);
			}

			// the empty part of a slider can be seen, and disabled ones keep a trace of their color
			const auto slider = make(ui_part::track, box(8, 12, 72, 22), 0.f, 0.5f);
			const int low = to_pixel(15, scale), end = to_pixel(66, scale);
			expect("empty part of a slider", scale, draw(slider, rest)->at(end, low), role(ui_color::surface_edit), 1);
			const auto off = draw(slider, disabled)->at(inside, low);
			FGUI_CHECK(distance(off, role(ui_color::surface_edit)) > 12 && distance(off, draw(slider, rest)->at(inside, low)) > 24);

			for (const auto now : { rest, disabled })
				expect("well of a slider", scale, draw(slider, now)->at(left + border, to_pixel(17, scale)), role(ui_color::surface_window), 1);

			// the mark of a disabled control is a paler accent, and so is its rim
			const auto &accent = style.m_theme[ui_color::accent], &field = style.m_theme[ui_color::surface_inset];
			const auto pale = [](float from, float to) { return from + (to - from) * 0.62f; };
			const auto faded = to_rgba({ pale(accent.m_r, field.m_r), pale(accent.m_g, field.m_g), pale(accent.m_b, field.m_b) });
			const auto ticked = draw(make(ui_part::check, square, 1.f), disabled), mixed = draw(make(ui_part::check, square, 0.5f), disabled), dotted = draw(make(ui_part::radio, square, 1.f), disabled);
			expect("rim of a disabled check box", scale, ticked->at(left, y), faded, 1);
			expect("disabled check box in between", scale, mixed->at(y, y), faded, 1);
			expect("disabled radio button that is chosen", scale, dotted->at(y, y), faded, 1);
			int closest = 255;
			for (int py = left + 2 * border; py < to_pixel(32, scale) - 2 * border; ++py)
				for (int px = left + 2 * border; px < to_pixel(32, scale) - 2 * border; ++px)
					closest = std::min(closest, static_cast<int>(distance(ticked->at(px, py), faded)));
			FGUI_CHECK(closest <= 2);

			// the glint is in the middle of the header, and only where the preset has one
			const auto header = [&](state now) { return draw(with_inner(make(ui_part::group, box(8, 4, 72, 36), 1.f), box(8, 4, 72, 26)), now); };
			const auto quiet = header(rest), lit = header(hover);
			const int top = to_pixel(4, scale), middle = to_pixel(40, scale);
			expect("glint", scale, quiet->at(middle, top + border), role(ui_color::surface_header_glint), 1);
			FGUI_CHECK(distance(quiet->at(to_pixel(18, scale), top + border), role(ui_color::surface_header_top)) <= 1);
			expect("rim of a group", scale, quiet->at(middle, top), role(ui_color::border_subtle), 1);
			expect("rim of a group under the pointer", scale, lit->at(middle, top), role(ui_color::border_strong), 1);
			FGUI_CHECK(distance(lit->at(middle, top + border), role(ui_color::surface_header_hot_top)) <= 1);
		}
	}

	// a size that depends on the place is a flicker while something is dragged or scrolled
	void check_moving(c_look_stage& stage, float scale) {
		const s_ui_style style;
		const auto panel = to_rgba(style.m_theme[ui_color::surface_panel]);
		struct s_mover {
			const char* m_name;
			ui_part m_part;
			float m_width, m_height, m_value;
			bool m_sideways;
		};
		const s_mover movers[] = {
			{ "ring", ui_part::picker_marker, 14, 14, 0, true }, { "ring", ui_part::picker_marker, 14, 14, 0, false },
			{ "marker", ui_part::picker_marker, 18, 6, 1, false }, { "marker", ui_part::picker_marker, 6, 18, 1, true },
			{ "thumb", ui_part::scroll_thumb, 10, 37, 0, false }, { "thumb", ui_part::scroll_thumb, 10, 37, 0, true },
			{ "line", ui_part::separator, 50, 1, 0, false }, { "line", ui_part::separator, 1, 50, 0, true }
		};
		for (const auto& mover : movers) {
			int width = 0, height = 0;
			for (int step = 0; step < 24; ++step) {
				const float x = 10 + (mover.m_sideways ? step * 0.17f : 0.f), y = 10 + (mover.m_sideways ? 0.f : step * 0.17f);
				const s_frame_view view(stage, 80, 80, scale, [&](const auto& put) { put(make(mover.m_part, box(x, y, x + mover.m_width, y + mover.m_height), mover.m_value)); });
				const auto e = view.extent(panel);
				const int now_wide = e[2] - e[0] + 1, now_high = e[3] - e[1] + 1;
				if (step && (now_wide != width || now_high != height))
					std::printf("%s at %.2f, step %d: %d x %d instead of %d x %d\n", mover.m_name, scale, step, now_wide, now_high, width, height);
				FGUI_CHECK(!step || (now_wide == width && now_high == height));
				width = now_wide;
				height = now_high;
				// not more than half a pixel from where it belongs, one with what the rounding adds
				FGUI_CHECK(std::abs((e[0] + e[2] + 1) * 0.5 - (x + mover.m_width * 0.5) * scale) <= 0.51 && std::abs((e[1] + e[3] + 1) * 0.5 - (y + mover.m_height * 0.5) * scale) <= 0.51);
			}
			if (mover.m_part == ui_part::separator)
				FGUI_CHECK(std::min(width, height) == thin_line(scale));
		}

		// across a bar it reaches as far on one side as on the other
		for (const float x : { 10.f, 10.3f, 10.6f, 10.9f }) {
			const auto bar = box(x, 6, x + 14, 70), lying = box(6, x, 70, x + 14);
			const s_frame_view up(stage, 80, 80, scale, [&](const auto& put) { put(with_inner(make(ui_part::picker_marker, box(x - 2, 30, x + 16, 36), 1.f), bar)); });
			const s_frame_view flat(stage, 80, 80, scale, [&](const auto& put) { put(with_inner(make(ui_part::picker_marker, box(30, x - 2, 36, x + 16), 1.f), lying)); });
			const auto a = up.extent(panel), b = flat.extent(panel);
			const int from = to_pixel(x, scale), to = to_pixel(x + 14, scale);
			FGUI_CHECK(from - a[0] == a[2] + 1 - to && from > a[0] && from - b[1] == b[3] + 1 - to && from > b[1]);
		}
	}

	// nothing of an application's makes a part vanish or fail
	void check_odd_values() {
		c_cpu_stage stage;
		const s_ui_style style;
		const auto count = [&](const s_ui_paint& paint) {
			stage.record(100, 100, 1.f, [&](c_renderer& renderer) { draw_ui_part(renderer, style, paint); });
			return stage.instances();
		};
		const float nan = std::numeric_limits<float>::quiet_NaN();
		for (int i = static_cast<int>(ui_part::shade); i <= static_cast<int>(ui_part::separator); ++i) {
			const auto part = static_cast<ui_part>(i);
			const auto good = count(colored(make(part, box(10, 10, 60, 50), 1.f), { 1.f, 0.5f, 0.f }));
			FGUI_CHECK(good > 0 && good < 300);
			FGUI_CHECK(count(colored(make(part, box(10, 10, 60, 50), 1.f), { 7.f, nan, -1.f, 2.f })) == good);
			count(make(part, box(10, 10, 11, 11), 1.f));
			count(make(part, box(10, 10, 60, 50), nan));
		}
		for (int i = 0; i <= static_cast<int>(ui_part::separator); ++i)
			for (const auto& nothing : { s_rectf(), box(10, 10, 10, 50), box(10, 10, 10, 10), box(20, 10, 10, 50), box(10, 10, nan, 50) })
				FGUI_CHECK(count(lit(make(static_cast<ui_part>(i), nothing, 1.f), 1.f, 0.f)) == 0);
		// a swatch as large as a window is no thousands of cells
		FGUI_CHECK(count(colored(make(ui_part::swatch, box(0, 0, 4000, 4000)), { 1.f, 1.f, 1.f, 0.5f })) < 2100);
	}

	std::string sheet_name(const char* api, const char* preset, float scale) {
		return std::string("look_") + api + "_" + preset + "_" + std::to_string(static_cast<int>(scale * 100 + 0.5f));
	}

	struct s_sheet_run {
		const char* m_name;
		ui_preset m_preset;
		float m_scale;
	};

	constexpr s_sheet_run sheet_runs[] = {
		{ "azure", ui_preset::azure, 1.f }, { "azure", ui_preset::azure, 1.5f },
		{ "slate", ui_preset::slate, 1.f }, { "slate", ui_preset::slate, 1.25f }, { "slate", ui_preset::slate, 1.5f }, { "slate", ui_preset::slate, 1.75f }, { "slate", ui_preset::slate, 2.f },
		{ "vermilion", ui_preset::vermilion, 1.f }
	};

	int allocations = 0;

	int count_allocation(int, void*, size_t, int, long, const unsigned char*, int) {
		++allocations;
		return TRUE;
	}

	// a second time in the same frame everything has its place already
	void draw_quietly(c_renderer& renderer, const s_ui_style& style) {
		c_sheet sheet(renderer, style);
		sheet.draw();
		c_sheet shapes(renderer, style, false);
		for (int i = 0; i < 4; ++i)
			shapes.draw();
		renderer.push_clip_rect({ 0, 0 }, { 0, 0 });
		allocations = 0;
#ifdef _DEBUG
		const auto previous = _CrtSetAllocHook(count_allocation);
#endif
		shapes.draw();
#ifdef _DEBUG
		_CrtSetAllocHook(previous);
#endif
		renderer.pop_clip_rect();
		FGUI_CHECK(allocations == 0);
	}
}

FGUI_TEST(ui_style_values) {
	static_assert(std::size(expected_values) == std::size(presets));
	for (size_t i = 0; i < std::size(presets); ++i) {
		const auto theme = make_theme(make_palette(presets[i]));
		for (size_t role = 0; role < role_count; ++role) {
			const auto& color = theme[static_cast<ui_color>(role)];
			if (to_hex(color) != expected_values[i][role])
				std::printf("preset %zu role %zu: %06X instead of %06X\n", i, role, to_hex(color), expected_values[i][role]);
			FGUI_CHECK(to_hex(color) == expected_values[i][role]);
			FGUI_CHECK(color.m_a == (static_cast<ui_color>(role) == ui_color::shadow ? 0.18f : 1.f));
		}
	}

	const s_ui_style style;
	FGUI_CHECK(to_hex(style.m_theme[ui_color::accent]) == 0x60A5FA);
	FGUI_CHECK(to_hex(make_theme(make_palette(static_cast<ui_preset>(200)))[ui_color::accent]) == 0x60A5FA);
	// another accent changes nothing else
	auto palette = make_palette(ui_preset::azure);
	palette.m_accent = make_palette(ui_preset::vermilion).m_accent;
	const auto other = make_theme(palette);
	for (const auto role : { ui_color::surface_window, ui_color::surface_panel, ui_color::surface_header_top, ui_color::surface_inset, ui_color::border_control, ui_color::text_muted })
		FGUI_CHECK(to_hex(other[role]) == to_hex(style.m_theme[role]));
	FGUI_CHECK(to_hex(other[ui_color::accent]) == 0xE14C50 && to_hex(other[ui_color::selection]) != to_hex(style.m_theme[ui_color::selection]));

	// a palette of the application's may hold anything, the theme can still be drawn
	s_ui_palette broken;
	broken.m_accent = { std::numeric_limits<float>::quiet_NaN(), -3.f, std::numeric_limits<float>::infinity() };
	const auto theme = make_theme(broken);
	for (const auto& color : theme.m_colors)
		for (const float channel : { color.m_r, color.m_g, color.m_b, color.m_a })
			FGUI_CHECK(channel >= 0.f && channel <= 1.f);
}

// programs store both numbers. a new one goes to the end, of the enum and of this list
FGUI_TEST(ui_style_numbers) {
	constexpr ui_color roles[] = {
		ui_color::surface_window, ui_color::surface_chrome, ui_color::surface_panel, ui_color::surface_header_top, ui_color::surface_header_bottom,
		ui_color::surface_inset, ui_color::surface_popup, ui_color::surface_hover, ui_color::surface_control_top, ui_color::surface_control_bottom,
		ui_color::surface_control_hot_top, ui_color::surface_control_hot_bottom, ui_color::surface_control_down, ui_color::surface_control_off, ui_color::border_subtle,
		ui_color::border_strong, ui_color::border_control, ui_color::text_primary, ui_color::text_secondary, ui_color::text_muted,
		ui_color::text_disabled, ui_color::text_on_accent, ui_color::accent, ui_color::accent_deep, ui_color::accent_capture,
		ui_color::focus_ring, ui_color::selection, ui_color::check_fill, ui_color::nav_selected, ui_color::popup_hover,
		ui_color::primary_top, ui_color::primary_bottom, ui_color::blade, ui_color::shadow, ui_color::status_success,
		ui_color::status_warning, ui_color::status_error, ui_color::status_info, ui_color::surface_header_hot_top, ui_color::surface_header_hot_bottom,
		ui_color::surface_header_glint, ui_color::surface_edit, ui_color::border_button, ui_color::border_check, ui_color::border_check_hot,
		ui_color::text_header
	};
	FGUI_CHECK(std::size(roles) == role_count && default_ui_preset == ui_preset::azure);
	for (size_t i = 0; i < std::size(roles); ++i) {
		if (static_cast<size_t>(roles[i]) != i)
			std::printf("role %zu has the number %d\n", i, int(roles[i]));
		FGUI_CHECK(static_cast<size_t>(roles[i]) == i);
	}
	for (size_t i = 0; i < std::size(presets); ++i)
		FGUI_CHECK(static_cast<size_t>(presets[i]) == i);
}

// a palette of the program's own, dark on light
FGUI_TEST(ui_style_light) {
	const s_ui_palette palette{ s_color::from_rgba8(0xF4, 0xF5, 0xF7), s_color::from_rgba8(0xEC, 0xEE, 0xF1), s_color::from_rgba8(0xFF, 0xFF, 0xFF), s_color::from_rgba8(0xE6, 0xE8, 0xEC),
		s_color::from_rgba8(0x1A, 0x1D, 0x23), s_color::from_rgba8(0x25, 0x63, 0xEB), s_color::from_rgba8(0xFF, 0xFF, 0xFF), s_color::from_rgba8(0xB4, 0x23, 0x6C) };
	const auto theme = make_theme(palette);
	const auto check = [&](ui_color mark, std::initializer_list<ui_color> planes, double least) {
		for (const auto plane : planes) {
			const double ratio = contrast(theme[mark], theme[plane]);
			if (ratio < least)
				std::printf("role %d on %d has %.2f\n", int(mark), int(plane), ratio);
			FGUI_CHECK(ratio >= least);
		}
	};
	check(ui_color::text_header, { ui_color::surface_header_top, ui_color::surface_header_bottom, ui_color::surface_header_glint, ui_color::surface_header_hot_top, ui_color::surface_header_hot_bottom, ui_color::surface_control_down }, 4.5);
	check(ui_color::border_check, { ui_color::surface_window, ui_color::surface_panel, ui_color::surface_inset, ui_color::surface_popup }, 1.5);
	check(ui_color::border_check_hot, { ui_color::surface_hover }, 2.);
	FGUI_CHECK(to_hex(theme[ui_color::text_header]) == 0x1A1D23);
	for (const auto preset : presets)
		FGUI_CHECK(to_hex(make_theme(make_palette(preset))[ui_color::text_header]) == (preset == ui_preset::light ? 0x172537u : preset == ui_preset::azure ? 0xE2E8F0u : 0xFFFFFFu));
}

// whatever the palette: if its ink can be read on its canvas, the title of a group can be read in every state
FGUI_TEST(ui_style_titles) {
	constexpr ui_color planes[] = { ui_color::surface_header_top, ui_color::surface_header_bottom, ui_color::surface_header_glint, ui_color::surface_header_hot_top, ui_color::surface_header_hot_bottom, ui_color::surface_control_down };
	const auto color = [](uint32_t rgb) { return s_color::from_rgba8(static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb)); };
	const auto palette_of = [&](uint32_t canvas, uint32_t sidebar, uint32_t surface, uint32_t raised, uint32_t ink) {
		return s_ui_palette{ color(canvas), color(sidebar), color(surface), color(raised), color(ink), color(0x2563EB), color(0xFFFFFF), color(0xB4236C) };
	};
	int judged = 0;
	const auto check = [&](s_ui_palette palette) {
		if (contrast(palette.m_ink, palette.m_canvas) < 4.5)
			return;
		for (const bool lifted : { false, true }) {
			palette.m_lifted = lifted;
			const auto theme = make_theme(palette);
			for (const auto plane : planes) {
				const double ratio = contrast(theme[ui_color::text_header], theme[plane]);
				if (ratio < 4.499)
					std::printf("ink %06X on canvas %06X, lifted %d: the title has %.2f on role %d\n", to_hex(palette.m_ink), to_hex(palette.m_canvas), lifted, ratio, int(plane));
				FGUI_CHECK(ratio >= 4.499);
			}
		}
		++judged;
	};
	const auto soft = palette_of(0xF4F5F7, 0xECEEF1, 0xFFFFFF, 0xE6E8EC, 0x4A5058);
	check(soft);
	check(palette_of(0xF4F5F7, 0xECEEF1, 0xFFFFFF, 0xE6E8EC, 0x6C7076)); // hardly on the canvas itself
	check(palette_of(0x8A8A8A, 0x7E7E7E, 0x969696, 0x747474, 0x101010));
	check(palette_of(0x00FF00, 0x00E000, 0x20FF20, 0x00C000, 0x0000FF)); // the sum of the channels says nothing about what is lighter
	FGUI_CHECK(judged == 4);
	uint32_t next = 1;
	const auto any = [&] { return (next = next * 1664525u + 1013904223u) >> 8; };
	for (int i = 0; i < 4000; ++i) {
		const uint32_t canvas = any(), sidebar = any(), surface = any(), raised = any();
		check(palette_of(canvas, sidebar, surface, raised, any()));
	}
	FGUI_CHECK(judged > 300);

	// the pointer can still be seen, and one that can be read keeps its colors
	const auto theme = make_theme(soft);
	FGUI_CHECK(to_hex(theme[ui_color::text_header]) == 0x4A5058 && contrast(theme[ui_color::surface_header_top], theme[ui_color::surface_header_hot_top]) >= 1.05);
	const auto light = make_theme(palette_of(0xF4F5F7, 0xECEEF1, 0xFFFFFF, 0xE6E8EC, 0x1A1D23));
	constexpr uint32_t kept[] = { 0xACAFB2, 0xB5B7B8, 0xACAFB2, 0x9DA1A5, 0xA9ACAF, 0xB9BABD };
	for (size_t i = 0; i < std::size(planes); ++i)
		FGUI_CHECK(to_hex(light[planes[i]]) == kept[i]);
}

FGUI_TEST(ui_light_preset) {
	const auto theme = make_theme(make_palette(ui_preset::light));
	FGUI_CHECK(theme[ui_color::surface_window].m_r > 0.9f && theme[ui_color::text_primary].m_r < 0.2f);
	for (const auto plane : { ui_color::surface_panel, ui_color::surface_window, ui_color::surface_inset, ui_color::surface_hover }) {
		for (const auto mark : { ui_color::status_info, ui_color::status_success, ui_color::status_error, ui_color::status_warning, ui_color::text_muted, ui_color::accent })
			FGUI_CHECK(contrast(theme[mark], theme[plane]) >= 4.5);
		for (const auto mark : { ui_color::blade, ui_color::border_check, ui_color::focus_ring })
			FGUI_CHECK(contrast(theme[mark], theme[plane]) >= 3.);
	}
}

FGUI_TEST(ui_style_contrast) {
	double least_text = 21, least_mark = 21;
	for (const auto preset : presets) {
		const auto theme = make_theme(make_palette(preset));
		for (const auto& pair : pairs) {
			const double ratio = contrast(theme[pair.m_mark], theme[pair.m_plane]);
			if (ratio < pair.m_least)
				std::printf("preset %d: role %d on %d has %.2f\n", int(preset), int(pair.m_mark), int(pair.m_plane), ratio);
			FGUI_CHECK(ratio >= pair.m_least);
			if (pair.m_least >= 3) {
				auto& least = pair.m_least > 4 ? least_text : least_mark;
				least = std::min(least, ratio);
			}
		}
	}
	std::printf("lowest: text %.2f, marks %.2f\n", least_text, least_mark);
}

FGUI_TEST(ui_style_metrics) {
	const auto normal = make_metrics(ui_density::normal), compact = make_metrics(ui_density::compact);
	FGUI_CHECK(normal.m_text == 14 && normal.m_text_small == 12 && normal.m_row == 28 && normal.m_row_gap == 4 && normal.m_control == 24 && normal.m_check == 16);
	FGUI_CHECK(compact.m_text == 12 && compact.m_text_small == 11 && compact.m_text_title == 16 && compact.m_row == 30 && compact.m_row_gap == 0);
	FGUI_CHECK(compact.m_control == 23 && compact.m_combo == 30 && compact.m_item == 35 && compact.m_panel_padding == 10);
	FGUI_CHECK(compact.m_group_gap == 10 && compact.m_check == 18 && compact.m_nav_item == 38);
	FGUI_CHECK(normal.m_value_min == 64 && compact.m_value_min == 56);
	// both keep the shapes of the look, only text and pitches differ
	FGUI_CHECK(compact.m_group_header == normal.m_group_header && compact.m_radius_control == normal.m_radius_control && compact.m_track == normal.m_track);
	for (const auto& metrics : { normal, compact }) {
		// the ring of a control fits into its row together with the gap
		FGUI_CHECK(metrics.m_control + 2 * metrics.m_focus <= metrics.m_row);
		FGUI_CHECK(metrics.m_blade_height + 2 * metrics.m_focus <= metrics.m_row && metrics.m_check < metrics.m_row);
	}
}

FGUI_TEST(ui_style_scopes) {
	c_ui_fixture fixture, other;
	auto& ui = fixture.m_ui;
	fixture.begin();
	other.begin();
	const auto& active = ui.current_style();
	const auto old = active;
	auto color = ui.override_color(ui_color::accent, { 1.f, 0.f, 0.f });
	auto row = ui.override_metric(&s_ui_metrics::m_row, 40.f);
	FGUI_CHECK(to_hex(active.m_theme[ui_color::accent]) == 0xff0000 && active.m_metrics.m_row == 40.f);
	auto style = old;
	style.m_theme = make_theme(make_palette(ui_preset::light));
	style.m_theme[ui_color::text_header].m_a = -1.f;
	style.m_metrics = make_metrics(ui_density::compact);
	style.m_metrics.m_scrollbar = 70.f;
	style.m_motion.m_enabled = false;
	style.m_family = L"Verdana";
	const auto base = ui.measure("Text");
	auto scope = ui.override_style(style);
	auto moved = std::move(scope);
	scope.close();
	style.m_metrics.m_row = 99.f;
	FGUI_CHECK(!scope && moved && ui.metrics().m_row == 30.f && active.m_metrics.m_scrollbar == 32.f);
	FGUI_CHECK(!active.m_motion.m_enabled && active.m_family == old.m_family && ui.measure("Text").m_y < base.m_y);
	FGUI_CHECK(to_hex(ui.color(ui_color::accent)) == 0x124e97 && to_hex(ui.color(ui_color::text_header)) == 0x172537);
	FGUI_CHECK(ui.style().m_metrics.m_row == 28.f && other.m_ui.current_style().m_metrics.m_row == 28.f);
	{
		auto another = ui.override_style(ui.current_style());
		auto metric = ui.override_metric(&s_ui_metrics::m_row, 16.f);
		FGUI_CHECK(active.m_metrics.m_row == 16.f);
	}
	FGUI_CHECK(active.m_metrics.m_row == 30.f);
	ui.set_style(style);
	moved.close();
	FGUI_CHECK(active.m_metrics.m_row == 40.f && active.m_motion.m_enabled && to_hex(ui.color(ui_color::accent)) == 0xff0000);
	color.close(); // closes the row as well
	FGUI_CHECK(active.m_metrics.m_row == 28.f && ui.style().m_metrics.m_row == 99.f);
	const auto measured = ui.stats().m_measured;
	FGUI_CHECK(ui.measure("Text").m_y == base.m_y && ui.stats().m_measured == measured);
	fixture.end();
	other.end();
	fixture.frame([&] {
		FGUI_CHECK(active.m_metrics.m_row == 99.f && std::wstring_view(active.m_family) == L"Verdana");
		ui.measure("Text");
		FGUI_CHECK(ui.stats().m_measured > 0);
	});

	const s_ui_metrics usual;
	for (const float pitch : invalid_pitches) {
		auto bad = old;
		bad.m_metrics.m_item = bad.m_metrics.m_nav_item = bad.m_metrics.m_popup_items = pitch;
		ui.set_style(bad);
		FGUI_CHECK(ui.style().m_metrics.m_item == usual.m_item && ui.style().m_metrics.m_nav_item == usual.m_nav_item);
		fixture.frame([&] {
			auto custom = ui.override_metric(&s_ui_metrics::m_item, 27.25f);
			{
				auto scoped = ui.override_style(bad);
				FGUI_CHECK(ui.metrics().m_item == usual.m_item && ui.metrics().m_nav_item == usual.m_nav_item);
				FGUI_CHECK(std::isfinite(ui.metrics().m_popup_items) && ui.metrics().m_popup_items >= 1.f);
			}
			FGUI_CHECK(ui.metrics().m_item == 27.25f);
			auto single = ui.override_metric(&s_ui_metrics::m_item, pitch);
			if (std::isfinite(pitch))
				FGUI_CHECK(single && ui.metrics().m_item == usual.m_item);
			else
				FGUI_CHECK(!single && ui.metrics().m_item == 27.25f && ui.problem(0).m_problem == ui_problem::frame_misuse);
		});
		FGUI_CHECK(ui.metrics().m_item == usual.m_item);
	}
}

FGUI_TEST(ui_style_unwind) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_ui_style style;
	style.m_metrics.m_row = 50.f;
	const auto refused = [](const c_ui_scope& scope) { return !scope; };
	FGUI_CHECK(refused(ui.override_style(style)) && refused(ui.override_painter(nullptr)));
	FGUI_CHECK(ui.stats().m_problem_count == 2 && ui.problem(0).m_problem == ui_problem::frame_misuse);
	fixture.begin();
	auto stale = ui.override_style(style);
	fixture.m_renderer->abandon_frame();
	fixture.begin();
	FGUI_CHECK(ui.metrics().m_row == 28.f);
	auto open = ui.override_style(style);
	stale.close();
	FGUI_CHECK(ui.metrics().m_row == 50.f);
	fixture.end();
	FGUI_CHECK(ui.metrics().m_row == 28.f && ui.problem(0).m_problem == ui_problem::frame_misuse);
	fixture.frame([&] {
		try {
			auto scoped = ui.override_style(style);
			auto painter = ui.override_painter([](c_ui_context&, const s_ui_paint&, void*) { throw ui_part::button; });
			ui.paint(make(ui_part::button, box(0, 0, 20, 20)));
			FGUI_CHECK(false);
		} catch (ui_part part) {
			FGUI_CHECK(part == ui_part::button);
		}
		FGUI_CHECK(ui.metrics().m_row == 28.f && ui.current_style().m_painter_user == &fixture);
		std::vector<c_ui_scope> stack;
		for (int i = 0; i < 64; ++i)
			stack.push_back(ui.override_style(style));
		open.close();
		FGUI_CHECK(stack.back() && refused(ui.override_style({})) && refused(ui.override_painter(nullptr)));
		FGUI_CHECK(ui.metrics().m_row == 50.f && ui.problem(0).m_problem == ui_problem::entries_full);
		stack.front().close();
		auto next = ui.override_style(style);
		stack.clear();
		FGUI_CHECK(ui.metrics().m_row == 50.f);
	});
	FGUI_CHECK(ui.stats().m_problem_count == 2 && ui.metrics().m_row == 28.f);
}

FGUI_TEST(ui_style_painters) {
	int buttons = 0, marks = 0, all = 0;
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	const auto count = [](c_ui_context& context, const s_ui_paint& paint, void* user) {
		++*static_cast<int*>(user);
		context.paint_default(paint);
	};
	auto style = ui.style();
	style.set_painter(ui_part::button, count, &buttons);
	style.set_painter(ui_part::sort_mark, count, &marks);
	style.set_painter(static_cast<ui_part>(255), count, &all);
	ui.set_style(style);
	style.set_painter(ui_part::button, nullptr);
	const auto face = make(ui_part::button, box(10, 10, 50, 40));
	fixture.frame([&] {
		ui.paint(face);
		ui.paint(make(ui_part::sort_mark, face.m_bounds));
		ui.paint(make(ui_part::field, face.m_bounds));
		FGUI_CHECK(buttons == 1 && marks == 1 && fixture.count(ui_part::field) == 1 && !fixture.count(ui_part::button));
		{
			auto painter = ui.override_painter(count, &all);
			ui.paint(face);
			{
				auto builtin = ui.override_painter(nullptr);
				ui.paint(face);
				FGUI_CHECK(!ui.current_style().m_painter && !ui.current_style().m_painter_user);
			}
			ui.paint(face);
			FGUI_CHECK(all == 2 && buttons == 1);
		}
		ui.paint(face);
		auto cleared = ui.override_style(style);
		ui.paint(face);
		FGUI_CHECK(buttons == 2 && fixture.count(ui_part::button) == 1);
	});
	const auto painted = fixture.m_backend->m_list.instances;
	fixture.frame([&] {
		ui.paint_default(face);
		ui.paint_default(make(ui_part::sort_mark, face.m_bounds));
		ui.paint_default(make(ui_part::field, face.m_bounds));
		for (int i = 0; i < 5; ++i)
			ui.paint_default(face);
	});
	const auto& expected = fixture.m_backend->m_list.instances;
	FGUI_CHECK(!painted.empty() && expected.size() == painted.size() && buttons == 2 && marks == 1);
	FGUI_CHECK(!std::memcmp(expected.data(), painted.data(), painted.size() * sizeof(s_shape_instance)));
}

FGUI_TEST(ui_style_controls) {
	c_ui_fixture fixture(1.5f);
	auto& ui = fixture.m_ui;
	auto style = ui.style();
	style.m_metrics.m_control = 36.f;
	style.m_metrics.m_row_gap = 10.f;
	style.m_motion.m_enabled = false;
	style.m_theme[ui_color::accent] = { 0.f, 1.f, 0.f };
	s_ui_paint button;
	style.set_painter(ui_part::button, [](c_ui_context& context, const s_ui_paint& paint, void* user) {
		*static_cast<s_ui_paint*>(user) = paint;
		context.renderer().draw_quad_desc({ paint.m_bounds, context.color(ui_color::accent), 0.f, pixel_snap::nearest });
	}, &button);
	s_ui_result result, check;
	bool value = false;
	const auto draw = [&] {
		auto panel = ui.window("w", "Window");
		{
			auto scoped = ui.override_style(style);
			result = ui.button("button", "Save");
		}
		check = ui.checkbox("check", "Enabled", value);
	};
	fixture.settle(draw);
	FGUI_CHECK(button.m_bounds.height() == 36 && fixture.middle(ui_part::check).m_y - button.m_bounds.m_bottom == 26.f);
	const auto& shape = fixture.m_backend->m_list.instances.at(fixture.drawn_before(button.m_bounds));
	FGUI_CHECK(shape.clr.x == 0.f && shape.clr.y == 1.f && shape.clr.z == 0.f);
	fixture.click(c_ui_fixture::middle(button.m_bounds));
	fixture.frame(draw);
	FGUI_CHECK(result.m_focused && result.m_activated && button.m_hover == 1.f && !value);
	fixture.click(fixture.middle(ui_part::check));
	fixture.frame(draw);
	FGUI_CHECK(check.m_focused && check.m_committed && value);
	auto next = ui.style();
	next.m_theme = make_theme(make_palette(ui_preset::light));
	next.set_painter(ui_part::check, [](c_ui_context&, const s_ui_paint&, void*) {});
	ui.set_style(next);
	fixture.frame(draw);
	FGUI_CHECK(check.m_focused && !check.m_changed && value && !fixture.count(ui_part::check));
	fixture.key(VK_SPACE);
	fixture.frame(draw);
	FGUI_CHECK(check.m_focused && check.m_committed && !value && ui.event_used(0));
	fixture.settle(draw);
	allocations = 0;
#ifdef _DEBUG
	const auto previous = _CrtSetAllocHook(count_allocation);
#endif
	fixture.frame(draw);
#ifdef _DEBUG
	_CrtSetAllocHook(previous);
#endif
	FGUI_CHECK(!allocations && !ui.stats().m_measured && !ui.stats().m_problem_count);
}

FGUI_TEST(ui_combined_theme) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_ui_paint face;
	s_ui_result result;
	const auto draw = [&] {
		auto panel = ui.window("w", "Window");
		{
			auto accent = ui.override_color(ui_color::accent, { 0.f, 1.f, 0.f });
			auto painter = ui.override_painter([](c_ui_context& context, const s_ui_paint& paint, void* user) {
				if (paint.m_part == ui_part::button) {
					FGUI_CHECK(to_hex(context.color(ui_color::accent)) == 0x00ff00);
					*static_cast<s_ui_paint*>(user) = paint;
				}
				context.paint_default(paint);
			}, &face);
			result = ui.button("apply", "Apply");
		}
		FGUI_CHECK(to_hex(ui.color(ui_color::accent)) == to_hex(ui.style().m_theme[ui_color::accent]));
		ui.button("other", "Other");
	};
	fixture.settle(draw);
	FGUI_CHECK(to_hex(ui.color(ui_color::accent)) == 0x60a5fa && face.m_bounds.height() == 24.f);
	fixture.key(VK_TAB);
	fixture.move(fixture.middle(face.m_bounds));
	fixture.frame(draw);
	fixture.frame(draw);
	const float shown = face.m_hover;
	FGUI_CHECK(result.m_focused && shown > 0.f && shown < 1.f);

	auto style = ui.style();
	style.m_theme = make_theme(make_palette(ui_preset::light));
	style.m_metrics = make_metrics(ui_density::compact);
	ui.set_style(style);
	fixture.move({ 790.f, 590.f });
	fixture.frame(draw);
	FGUI_CHECK(result.m_focused && !result.m_hovered && face.m_hover == shown && face.m_bounds.height() == 23.f);
	FGUI_CHECK(to_hex(ui.color(ui_color::accent)) == 0x124e97 && fixture.count(ui_part::button) == 1);
	fixture.frame(draw);
	FGUI_CHECK(face.m_hover > 0.f && face.m_hover < shown && ui.output().m_redraw_after == 0.f);
	fixture.m_elapsed = 0.f; // only switching off motion can finish this fade
	style.m_motion.m_enabled = false;
	ui.set_style(style);
	fixture.key(VK_SPACE);
	fixture.frame(draw);
	FGUI_CHECK(result.m_focused && result.m_activated && face.m_hover == 0.f && !ui.stats().m_transitions);
	fixture.frame(draw);
	FGUI_CHECK(!result.m_activated && result.m_focused && ui.output().m_redraw_after < 0.f && !ui.stats().m_problem_count);
}

FGUI_TEST(ui_style_choice_pitch) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	for (const auto role : { ui_role::list, ui_role::radio_group, ui_role::nav_list, ui_role::tab_list }) {
		int selected = -1;
		auto style = ui.style();
		const auto draw = [&] {
			auto panel = ui.window("w", "Window");
			auto scoped = ui.override_style(style);
			const s_ui_nav_item items[] = { { "A" }, { "B" }, { "C" } };
			if (role == ui_role::list)
				ui.list_box(role, selected, { "A", "B", "C" }, 3);
			else if (role == ui_role::radio_group)
				ui.radio(role, selected, { "A", "B", "C" });
			else if (role == ui_role::nav_list)
				ui.nav_list(role, selected, items, std::size(items));
			else
				ui.tabs(role, selected, { "A", "B", "C" });
		};
		fixture.settle(draw);
		const auto part = role == ui_role::radio_group ? ui_part::radio : ui_part::item;
		fixture.click(fixture.middle(part, 2));
		style.m_metrics.m_item *= 2.f;
		style.m_metrics.m_row *= 2.f;
		style.m_metrics.m_nav_item *= 2.f;
		style.m_metrics.m_control_padding *= 4.f;
		fixture.frame(draw);
		FGUI_CHECK(selected == -1); // a click aimed at the old layout must not choose another row
		fixture.click(fixture.middle(part, 2));
		style.m_theme = make_theme(make_palette(ui_preset::light));
		fixture.frame(draw);
		FGUI_CHECK(selected == 2);
		fixture.key(VK_HOME);
		style.m_metrics = {};
		fixture.frame(draw);
		FGUI_CHECK(selected == 0 && !ui.stats().m_problem_count);
		if (role == ui_role::radio_group) {
			style.m_metrics.m_row_gap = 70000.f;
			fixture.settle(draw);
			FGUI_CHECK(fixture.middle(part, 2).m_y - fixture.middle(part).m_y == 64.f);
			fixture.click(fixture.middle(part, 2));
			fixture.frame(draw);
			FGUI_CHECK(selected == 2); // the hit area includes the last row at the fallback pitch
		}
	}

	auto style = ui.style();
	int selected = 0, rows = 3;
	bool combo = false;
	const auto draw = [&] {
		auto panel = ui.window("choices", "Choices");
		auto scoped = ui.override_style(style);
		constexpr int errors = FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW;
		std::feclearexcept(errors);
		if (combo)
			ui.combo("combo", {}, selected, { "A", "B", "C" });
		else
			ui.list_box("list", selected, { "A", "B", "C" }, rows);
		const int raised = std::fetestexcept(errors);
		if (raised)
			std::printf("%s: pitch %g, rows %d, floating-point exceptions %d\n", combo ? "combo" : "list", ui.metrics().m_item, rows, raised);
		FGUI_CHECK(!raised);
	};
	style.m_metrics.m_item = 0.f;
	fixture.settle(draw);
	FGUI_CHECK(fixture.part(ui_part::item).m_bounds.height() == 28.f);
	rows = (std::numeric_limits<int>::max)();
	fixture.frame(draw);
	combo = true;
	style.m_metrics.m_item = 28.f;
	fixture.settle(draw);
	fixture.click(fixture.middle(ui_part::field));
	fixture.frame(draw);
	FGUI_CHECK(fixture.count(ui_part::popup) == 1);
	for (const float pitch : invalid_pitches) {
		style.m_metrics.m_item = pitch;
		style.m_metrics.m_popup_items = pitch;
		fixture.frame(draw);
		FGUI_CHECK(fixture.count(ui_part::popup) == 1 && fixture.part(ui_part::item).m_bounds.height() == 28.f);
	}
	fixture.key(VK_END);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(selected == 2 && !ui.stats().m_problem_count);
}

FGUI_TEST(ui_transitions) {
	const s_ui_motion motion;
	const auto run = [&](s_ui_transition from, bool hovered, bool down, float seconds, int frames) {
		for (int i = 0; i < frames; ++i)
			advance_transition(from, motion, hovered, down, seconds / frames);
		return from;
	};
	const auto near_to = [](float a, float b) { return std::abs(a - b) < 1e-4f; };

	// the same after the same time, whatever the frame rate
	for (const float seconds : { 0.013f, 0.04f, 0.071f }) {
		const auto once = run({}, true, true, seconds, 1);
		for (const int frames : { 2, 5, 17, 100 }) {
			const auto many = run({}, true, true, seconds, frames);
			FGUI_CHECK(near_to(once.hover(), many.hover()) && near_to(once.press(), many.press()));
		}
	}
	FGUI_CHECK(near_to(run({}, true, false, 0.04f, 3).hover(), 0.5f)); // half of 80 ms
	FGUI_CHECK(run({}, true, false, 0.0801f, 4).m_hover == 1.f && run({}, false, true, 0.0301f, 2).m_press == 1.f);
	FGUI_CHECK(run({ 1.f, 1.f }, false, false, 0.139f, 4).m_hover > 0.f && run({ 1.f, 1.f }, false, false, 0.141f, 4).m_hover == 0.f);

	// turning around goes on from what is shown, in both directions
	auto turning = run({}, true, false, 0.05f, 5);
	const float shown = turning.hover();
	FGUI_CHECK(advance_transition(turning, motion, false, false, 0.f) && turning.hover() == shown);
	float last = shown;
	for (int i = 0; i < 6; ++i) {
		advance_transition(turning, motion, false, false, 0.01f);
		FGUI_CHECK(turning.hover() < last && last - turning.hover() < 0.12f);
		last = turning.hover();
	}
	advance_transition(turning, motion, true, false, 0.001f);
	FGUI_CHECK(turning.hover() > last && turning.hover() - last < 0.03f);

	// says when it has arrived, so nothing is redrawn for it any more
	s_ui_transition moving;
	FGUI_CHECK(!advance_transition(moving, motion, false, false, 0.016f));
	FGUI_CHECK(advance_transition(moving, motion, true, false, 0.016f) && !advance_transition(moving, motion, true, false, 0.1f));

	// a frame that took a second is a tenth of one, a broken clock is none
	s_ui_motion slow;
	slow.m_hover_in = 200.f;
	s_ui_transition late;
	advance_transition(late, slow, true, false, 1.f);
	FGUI_CHECK(near_to(late.m_hover, 0.5f));
	for (const float invalid : { -1.f, 0.f, std::numeric_limits<float>::quiet_NaN() })
		advance_transition(late, slow, true, false, invalid);
	FGUI_CHECK(near_to(late.m_hover, 0.5f));

	// off, or without a duration: at the end at once
	slow.m_enabled = false;
	FGUI_CHECK(!advance_transition(late, slow, true, true, 0.f) && late.hover() == 1.f && late.press() == 1.f);
	FGUI_CHECK(!advance_transition(late, slow, false, false, 0.f) && late.hover() == 0.f && late.press() == 0.f);
	slow.m_enabled = true;
	slow.m_hover_in = 0.f;
	FGUI_CHECK(!advance_transition(late, slow, true, false, 0.f) && late.hover() == 1.f);
}

// ui_paint_*: no window and no device, the pictures come from the cpu
FGUI_TEST(ui_paint_shapes) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		for (const auto density : { ui_density::normal, ui_density::compact })
			check_shapes(stage, scale, density);
}

FGUI_TEST(ui_paint_blade) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		check_blade(stage, scale);
}

FGUI_TEST(ui_paint_lines) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		check_lines("cpu", stage.draw(to_pixel(lines_width, scale), to_pixel(lines_height, scale), scale, draw_lines), scale);
}

FGUI_TEST(ui_paint_colors) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		check_colors(stage, scale);
}

FGUI_TEST(ui_paint_items) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		check_items(stage, scale);
}

FGUI_TEST(ui_paint_states) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		check_states(stage, scale);
}

FGUI_TEST(ui_paint_moving) {
	c_cpu_stage stage;
	for (const float scale : line_scales)
		check_moving(stage, scale);
}

FGUI_TEST(ui_paint_odd_values) {
	check_odd_values();
}

// the whole sheet, its pictures only when a folder is named
FGUI_TEST(ui_paint_sheet) {
	c_cpu_stage stage;
	stage.record(1860, 850, 1.f, [](c_renderer& renderer) { draw_quietly(renderer, s_ui_style{}); });
	if (sheet_folder().empty())
		return;
	for (const auto& run : sheet_runs) {
		s_ui_style style;
		style.m_theme = make_theme(make_palette(run.m_preset));
		const UINT width = to_pixel(c_sheet::width, run.m_scale), height = to_pixel(c_sheet::height, run.m_scale);
		save(sheet_name("cpu", run.m_name, run.m_scale), stage.draw(width, height, run.m_scale, [&](c_renderer& renderer) { c_sheet(renderer, style).draw(); }), width);
	}
}

// ui_look_*: the same on warp, so they need a private desktop and a device
FGUI_TEST(ui_look_parts_dx11) {
	if (!owned_worker("ui_look_parts_dx11"))
		return;

	c_dx11_stage stage;
	for (const float scale : line_scales) {
		check_colors(stage, scale);
		check_items(stage, scale);
		check_moving(stage, scale);
	}
	stage.finish();
}

FGUI_TEST(ui_look_dx11) {
	if (!owned_worker("ui_look_dx11"))
		return;

	c_dx11_stage stage;
	for (const float scale : line_scales) {
		for (const auto density : { ui_density::normal, ui_density::compact })
			check_shapes(stage, scale, density);
	}
	stage.finish();
}

FGUI_TEST(ui_look_blade_dx11) {
	if (!owned_worker("ui_look_blade_dx11"))
		return;

	c_dx11_stage stage;
	for (const float scale : line_scales)
		check_blade(stage, scale);
	stage.finish();
}

// at 1.5 most of all: a line of one unit is one pixel there, not two
FGUI_DX12_TEST(ui_look_lines) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	std::vector<pixels> frames;
	for (const float scale : line_scales) {
		const auto target = host.make_target(to_pixel(lines_width, scale), to_pixel(lines_height, scale));
		FGUI_CHECK(ui.renderer().set_dpi_scale(scale));
		frames.push_back(host.read(show(host, ui, target, [&] { draw_lines(ui.renderer()); })));
	}
	host.check();
	ui.shutdown();
	finish(host);

	const c_host_scope scope;
	c_dx11_stage stage;
	for (size_t i = 0; i < std::size(line_scales); ++i) {
		const float scale = line_scales[i];
		frames.push_back(stage.draw(to_pixel(lines_width, scale), to_pixel(lines_height, scale), scale, draw_lines));
	}
	stage.finish();
	for (size_t i = 0; i < frames.size(); ++i)
		check_lines(i < std::size(line_scales) ? "dx12" : "dx11", frames[i], line_scales[i % std::size(line_scales)]);
}

// the whole sheet on both backends. compared without its words, glyphs are not the painter's
FGUI_DX12_TEST(ui_look_dx12) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	std::vector<pixels> frames;
	for (const auto& run : sheet_runs) {
		s_ui_style style;
		style.m_theme = make_theme(make_palette(run.m_preset));
		const UINT width = to_pixel(c_sheet::width, run.m_scale), height = to_pixel(c_sheet::height, run.m_scale);
		const auto target = host.make_target(width, height);
		FGUI_CHECK(ui.renderer().set_dpi_scale(run.m_scale));
		save(sheet_name("dx12", run.m_name, run.m_scale), host.read(show(host, ui, target, [&] { c_sheet(ui.renderer(), style).draw(); })), width);
		frames.push_back(host.read(show(host, ui, target, [&] { c_sheet(ui.renderer(), style, false).draw(); })));
	}
	host.check();
	ui.shutdown();
	finish(host);

	const c_host_scope scope;
	c_dx11_stage stage;
	for (size_t i = 0; i < std::size(sheet_runs); ++i) {
		const auto& run = sheet_runs[i];
		s_ui_style style;
		style.m_theme = make_theme(make_palette(run.m_preset));
		const UINT width = to_pixel(c_sheet::width, run.m_scale), height = to_pixel(c_sheet::height, run.m_scale);
		save(sheet_name("dx11", run.m_name, run.m_scale), stage.draw(width, height, run.m_scale, [&](c_renderer& renderer) { c_sheet(renderer, style).draw(); }), width);
		const auto frame = stage.draw(width, height, run.m_scale, [&](c_renderer& renderer) { c_sheet(renderer, style, false).draw(); });
		int worst = 0;
		FGUI_CHECK(frame.size() == frames[i].size());
		for (size_t p = 0; p < frame.size(); ++p)
			worst = std::max(worst, distance(frame[p], frames[i][p]));
		std::printf("%s %.2f: worst difference between the backends %d of 255\n", run.m_name, run.m_scale, worst);
		FGUI_CHECK(worst <= 1);
	}
	stage.draw(1860, 850, 1.f, [](c_renderer& renderer) { draw_quietly(renderer, s_ui_style{}); });
	stage.finish();
}
