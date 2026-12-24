#include "pch.h"
#include "include/flashgui/ui_style.h"
#include <cmath>
#include <iterator>

using namespace fgui;

namespace {
	// 0..255, unrounded until the role is finished, or the steps below would add up their rounding
	struct s_shade {
		double m_r, m_g, m_b;
	};

	s_shade to_shade(const s_color& color) {
		return { color.m_r * 255., color.m_g * 255., color.m_b * 255. };
	}

	s_color to_color(const s_shade& shade) {
		// also turns nan into 0
		const auto channel = [](double v) { return static_cast<uint8_t>(v > 0. ? std::floor((std::min)(v, 255.) + 0.5) : 0.); };
		return s_color::from_rgba8(channel(shade.m_r), channel(shade.m_g), channel(shade.m_b));
	}

	s_shade mix(const s_shade& a, const s_shade& b, double t) {
		return { a.m_r + (b.m_r - a.m_r) * t, a.m_g + (b.m_g - a.m_g) * t, a.m_b + (b.m_b - a.m_b) * t };
	}

	// a fifth of the way to grey, then darker
	s_shade to_surface(const s_shade& shade) {
		const double grey = (shade.m_r + shade.m_g + shade.m_b) / 3.;
		const auto muted = mix(shade, { grey, grey, grey }, 0.2);
		return { muted.m_r * 0.8, muted.m_g * 0.8, muted.m_b * 0.8 };
	}

	constexpr s_color hex(uint32_t rgb) {
		return s_color::from_rgba8(static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb));
	}

	// in the order of ui_preset
	constexpr s_ui_palette palettes[] = {
		{ hex(0x0A0D12), hex(0x10141B), hex(0x151A22), hex(0x1D242F), hex(0xE2E8F0), hex(0x77A1D6), hex(0x0A0E16), hex(0xDC80AD) },
		{ hex(0x07090C), hex(0x0D1014), hex(0x111319), hex(0x171A22), hex(0xE8ECF4), hex(0xE14C50), hex(0x07090C), hex(0xE78245) },
		{ hex(0x0A0A0C), hex(0x101012), hex(0x151517), hex(0x1E1E21), hex(0xECECEF), hex(0xD2D2D5), hex(0x0A0A0C), hex(0xEABF53) },
		{ hex(0x0B0705), hex(0x100C0A), hex(0x150F0C), hex(0x1E1712), hex(0xF5ECE4), hex(0xDD9765), hex(0x170C05), hex(0xEDC159) },
		{ hex(0x05080D), hex(0x080E13), hex(0x0B1317), hex(0x111B21), hex(0xE0F0F6), hex(0x60B8C7), hex(0x051116), hex(0xA28CDF) },
		{ hex(0x0C0519), hex(0x130924), hex(0x1A0C2F), hex(0x251341), hex(0xF5F0FF), hex(0x37D29E), hex(0x061610), hex(0xDB5FFA) },
		{ hex(0x070A0D), hex(0x0C1417), hex(0x0E181D), hex(0x1A282E), hex(0xE5EEF1), hex(0x37D29E), hex(0x061610), hex(0x7AC9EE) },
	};
	static_assert(std::size(palettes) == static_cast<size_t>(ui_preset::mint) + 1);
}

s_ui_palette fgui::make_palette(ui_preset preset) noexcept {
	const auto index = static_cast<size_t>(preset);
	return palettes[index < std::size(palettes) ? index : 0];
}

s_ui_theme fgui::make_theme(const s_ui_palette& palette) noexcept {
	const auto canvas = to_shade(palette.m_canvas), ink = to_shade(palette.m_ink), accent = to_shade(palette.m_accent);
	const auto window = to_surface(canvas), sidebar = to_surface(to_shade(palette.m_sidebar));
	const auto panel = to_surface(to_shade(palette.m_surface)), raised = to_surface(to_shade(palette.m_raised));

	s_ui_theme theme;
	const auto set = [&theme](ui_color role, const s_shade& shade) { theme[role] = to_color(shade); };

	set(ui_color::surface_window, window);
	set(ui_color::surface_chrome, mix(window, sidebar, 0.43));
	set(ui_color::surface_panel, panel);
	set(ui_color::surface_header_top, mix(panel, ink, 0.055));
	set(ui_color::surface_header_bottom, mix(panel, ink, 0.025));
	set(ui_color::surface_inset, window);
	set(ui_color::surface_popup, raised);
	set(ui_color::surface_hover, mix(raised, ink, 0.03));
	set(ui_color::surface_control_top, mix(raised, ink, 0.085));
	set(ui_color::surface_control_bottom, mix(raised, ink, 0.03));
	set(ui_color::surface_control_hot_top, mix(raised, ink, 0.15));
	set(ui_color::surface_control_hot_bottom, mix(raised, ink, 0.1));
	set(ui_color::surface_control_down, mix(sidebar, raised, 0.7));
	set(ui_color::surface_control_off, mix(raised, panel, 0.62));

	set(ui_color::border_subtle, mix(window, ink, 0.15));
	set(ui_color::border_strong, mix(window, ink, 0.23));
	set(ui_color::border_control, mix(canvas, ink, 0.45));

	set(ui_color::text_primary, ink);
	set(ui_color::text_secondary, mix(canvas, ink, 0.66));
	set(ui_color::text_muted, mix(canvas, ink, 0.58));
	set(ui_color::text_disabled, mix(panel, ink, 0.4));
	set(ui_color::text_on_accent, to_shade(palette.m_accent_ink));

	set(ui_color::accent, accent);
	set(ui_color::accent_deep, mix(accent, window, 0.57));
	set(ui_color::accent_capture, to_shade(palette.m_accent_second));
	set(ui_color::focus_ring, mix(accent, ink, 0.45));
	set(ui_color::selection, mix(window, accent, 0.3));
	set(ui_color::check_fill, mix(window, accent, 0.14));
	set(ui_color::nav_selected, mix(panel, accent, 0.08));
	set(ui_color::popup_hover, mix(raised, ink, 0.08));
	set(ui_color::primary_top, mix(raised, accent, 0.38));
	set(ui_color::primary_bottom, mix(raised, accent, 0.26));

	// the same in every preset
	theme[ui_color::blade] = {};
	theme[ui_color::shadow] = { 0.f, 0.f, 0.f, 0.18f };
	theme[ui_color::status_success] = hex(0x35D399);
	theme[ui_color::status_warning] = hex(0xFACC15);
	theme[ui_color::status_error] = hex(0xF87171);
	theme[ui_color::status_info] = hex(0x60A5FA);
	return theme;
}

s_ui_metrics fgui::make_metrics(ui_density density) noexcept {
	s_ui_metrics metrics;
	if (density != ui_density::compact)
		return metrics;

	metrics.m_text = 12.f;
	metrics.m_text_small = 11.f;
	metrics.m_text_title = 16.f;
	metrics.m_row = 30.f;
	metrics.m_row_gap = 0.f;
	metrics.m_control = 23.f;
	metrics.m_combo = 30.f;
	metrics.m_item = 35.f;
	metrics.m_panel_padding = 10.f;
	metrics.m_group_gap = 10.f;
	metrics.m_nav_item = 38.f;
	metrics.m_check = 18.f;
	metrics.m_value_min = 56.f;
	return metrics;
}
