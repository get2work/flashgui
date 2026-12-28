#include "pch.h"
#include "ui_paint.h"
#include <cmath>
#include <iterator>

using namespace fgui;

namespace {
	// 0..255, cut to whole numbers after every step, rounding would give other colors by one
	struct s_shade {
		int m_r, m_g, m_b;
	};

	constexpr s_shade black{ 0, 0, 0 }, white{ 255, 255, 255 }, grey{ 144, 144, 144 };
	constexpr s_shade navy{ 24, 38, 58 }, light_slate{ 148, 163, 184 };

	s_shade to_shade(const s_color& color) {
		// also turns nan into 0
		const auto channel = [](float v) { return v > 0.f ? static_cast<int>((std::min)(v, 1.f) * 255.f + 0.5f) : 0; };
		return { channel(color.m_r), channel(color.m_g), channel(color.m_b) };
	}

	s_color to_color(const s_shade& shade) {
		return s_color::from_rgba8(static_cast<uint8_t>(shade.m_r), static_cast<uint8_t>(shade.m_g), static_cast<uint8_t>(shade.m_b));
	}

	s_shade mix(const s_shade& a, const s_shade& b, double t) {
		// a product can lie a hair below the whole number that it stands for
		const auto channel = [t](int from, int to) { return static_cast<int>(from + (to - from) * t + 1e-6); };
		return { channel(a.m_r, b.m_r), channel(a.m_g, b.m_g), channel(a.m_b, b.m_b) };
	}

	double luminance(const s_shade& shade) {
		const auto linear = [](int v) { return v <= 10 ? v / 255. / 12.92 : std::pow((v / 255. + 0.055) / 1.055, 2.4); };
		return 0.2126 * linear(shade.m_r) + 0.7152 * linear(shade.m_g) + 0.0722 * linear(shade.m_b);
	}

	bool readable(const s_shade& text, const s_shade& plane) {
		const double a = luminance(text), b = luminance(plane);
		return (std::max)(a, b) + 0.05 >= 4.5 * ((std::min)(a, b) + 0.05);
	}

	// a fifth of the way to grey, then darker
	s_shade to_surface(const s_shade& shade) {
		const int middle = (2 * (shade.m_r + shade.m_g + shade.m_b) + 3) / 6;
		return mix(mix(shade, { middle, middle, middle }, 0.2), black, 0.2);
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
		{ hex(0x10141D), hex(0x141820), hex(0x181D27), hex(0x222936), hex(0xE2E8F0), hex(0x60A5FA), hex(0x0A0E16), hex(0xDC80AD), true },
		{ hex(0xEDF1F6), hex(0xF8FAFD), hex(0xFFFFFF), hex(0xE0E9F3), hex(0x172537), hex(0x124E97), hex(0xFFFFFF), hex(0x8A235A), true, true },
	};
	static_assert(std::size(palettes) == static_cast<size_t>(ui_preset::light) + 1);

	// what was drawn with the second before the first existed
	constexpr struct {
		ui_color m_role, m_older;
	} stand_ins[] = {
		{ ui_color::surface_header_hot_top, ui_color::surface_control_top }, { ui_color::surface_header_hot_bottom, ui_color::surface_control_bottom },
		{ ui_color::surface_header_glint, ui_color::surface_header_top }, { ui_color::surface_edit, ui_color::surface_inset },
		{ ui_color::border_button, ui_color::border_strong }, { ui_color::border_check, ui_color::border_control },
		{ ui_color::border_check_hot, ui_color::text_secondary }, { ui_color::text_header, ui_color::text_primary }
	};
	static_assert(std::size(stand_ins) == static_cast<size_t>(ui_color::count) - static_cast<size_t>(ui_color::surface_header_hot_top));
}

void fgui::complete_theme(s_ui_theme& theme) noexcept {
	for (const auto& each : stand_ins)
		if (!(theme[each.m_role].m_a >= 0.f))
			theme[each.m_role] = theme[each.m_older];
}

s_ui_palette fgui::make_palette(ui_preset preset) noexcept {
	const auto index = static_cast<size_t>(preset);
	return palettes[index < std::size(palettes) ? index : static_cast<size_t>(default_ui_preset)];
}

s_ui_theme fgui::make_theme(const s_ui_palette& palette) noexcept {
	// two sets of shares, the lifted one is for lighter surfaces
	const bool lifted = palette.m_lifted;
	const auto share = [lifted](double lighter, double darker) { return lifted ? lighter : darker; };
	const auto surface = [lifted](const s_shade& shade) { return lifted ? shade : to_surface(shade); };

	const auto canvas = to_shade(palette.m_canvas), raised = to_shade(palette.m_raised);
	const auto ink = to_shade(palette.m_ink), accent = to_shade(palette.m_accent);
	const auto window = surface(canvas), inset = surface(to_shade(palette.m_sidebar)), group = surface(to_shade(palette.m_surface)), hover = surface(raised);
	const auto panel = mix(window, group, share(1., 0.42));
	// a light palette of the program's own. darker headers would take the contrast from its titles
	const bool dark_ink = luminance(ink) < luminance(canvas);
	const auto below_header = lifted ? panel : dark_ink ? window : mix(window, black, 0.2), header = lifted ? light_slate : navy;
	const auto border = lifted ? mix(window, grey, 0.18) : mix(window, ink, 0.15), strong = mix(window, ink, 0.23);
	const auto control_top = mix(hover, ink, 0.045), control_bottom = mix(hover, inset, share(0.15, 0.05));

	s_ui_theme theme;
	const auto set = [&theme](ui_color role, const s_shade& shade) { theme[role] = to_color(shade); };

	set(ui_color::surface_window, window);
	set(ui_color::surface_chrome, mix(window, inset, share(1., 0.43)));
	set(ui_color::surface_panel, panel);
	set(ui_color::surface_header_top, mix(below_header, header, share(0.1, 0.13)));
	set(ui_color::surface_header_bottom, mix(below_header, header, share(0.058, 0.08)));
	set(ui_color::surface_header_hot_top, mix(below_header, header, share(0.17, 0.22)));
	set(ui_color::surface_header_hot_bottom, mix(below_header, header, share(0.11, 0.15)));
	set(ui_color::surface_header_glint, mix(below_header, header, share(0.157, 0.13)));
	set(ui_color::surface_inset, inset);
	set(ui_color::surface_edit, surface(mix(raised, ink, share(0., 0.04))));
	set(ui_color::surface_popup, inset);
	set(ui_color::surface_hover, hover);
	set(ui_color::surface_control_top, control_top);
	set(ui_color::surface_control_bottom, control_bottom);
	set(ui_color::surface_control_hot_top, mix(control_top, ink, 0.07));
	set(ui_color::surface_control_hot_bottom, mix(control_bottom, ink, 0.07));
	set(ui_color::surface_control_down, mix(inset, hover, 0.7));
	set(ui_color::surface_control_off, mix(hover, group, 0.62));

	set(ui_color::border_subtle, border);
	set(ui_color::border_strong, strong);
	set(ui_color::border_control, border);
	set(ui_color::border_button, lifted ? mix(window, grey, 0.234) : mix(border, strong, 0.15));

	const auto& below_check = dark_ink ? window : canvas; // the canvas itself is as light as the check boxes would be then
	set(ui_color::border_check, mix(below_check, ink, 0.25));
	set(ui_color::border_check_hot, mix(below_check, ink, 0.48));

	// darker greys were too dark to read on lifted surfaces
	set(ui_color::text_primary, ink);
	set(ui_color::text_secondary, mix(canvas, ink, share(0.66, 0.62)));
	set(ui_color::text_muted, mix(canvas, ink, share(0.59, 0.56)));
	set(ui_color::text_disabled, mix(ink, inset, share(0.58, 0.62)));
	const auto& title = lifted || dark_ink ? ink : white;
	set(ui_color::text_header, title);
	set(ui_color::text_on_accent, to_shade(palette.m_accent_ink));

	set(ui_color::accent, accent);
	set(ui_color::accent_deep, mix(accent, window, 0.57));
	set(ui_color::accent_capture, to_shade(palette.m_accent_second));
	set(ui_color::focus_ring, mix(accent, ink, 0.45));
	set(ui_color::selection, lifted ? mix(panel, accent, 0.273) : mix(inset, accent, 0.3));
	set(ui_color::check_fill, mix(inset, accent, 0.14));
	set(ui_color::nav_selected, mix(group, accent, 0.04));
	set(ui_color::popup_hover, hover);
	set(ui_color::primary_top, mix(hover, accent, 0.38));
	set(ui_color::primary_bottom, mix(hover, accent, 0.26));

	// where a title could be read on the canvas but not here, what lies below it goes back to the canvas as far as it has to.
	// all states of a header by the same share, so that they still differ
	const auto clear_up = [&](std::initializer_list<ui_color> planes) {
		constexpr int steps = 16;
		for (int i = 0; i <= steps; ++i) {
			const auto moved = [&](ui_color role) { return mix(to_shade(theme[role]), canvas, static_cast<double>(i) / steps); };
			if (!std::all_of(planes.begin(), planes.end(), [&](ui_color role) { return readable(title, moved(role)); }))
				continue;
			for (const auto role : planes)
				set(role, moved(role));
			return;
		}
	};
	if (readable(title, canvas)) {
		clear_up({ ui_color::surface_header_top, ui_color::surface_header_bottom, ui_color::surface_header_glint, ui_color::surface_header_hot_top, ui_color::surface_header_hot_bottom });
		clear_up({ ui_color::surface_control_down });
	}

	theme[ui_color::shadow] = { 0.f, 0.f, 0.f, 0.18f };
	if (palette.m_light) {
		// light surfaces need darker marks, also on selection and hover
		set(ui_color::border_subtle, mix(window, ink, 0.215));
		set(ui_color::border_control, mix(window, ink, 0.215));
		set(ui_color::border_strong, mix(window, ink, 0.41));
		set(ui_color::border_button, mix(window, ink, 0.3));
		set(ui_color::border_check, mix(window, ink, 0.575));
		set(ui_color::border_check_hot, mix(window, ink, 0.76));
		set(ui_color::text_secondary, mix(canvas, ink, 0.805));
		set(ui_color::text_muted, mix(canvas, ink, 0.74));
		set(ui_color::text_disabled, mix(canvas, ink, 0.59));
		set(ui_color::accent_deep, mix(accent, ink, 0.3));
		set(ui_color::blade, ink);
		theme[ui_color::status_success] = hex(0x085C3F);
		theme[ui_color::status_warning] = hex(0x794400);
		theme[ui_color::status_error] = hex(0xA22135);
		theme[ui_color::status_info] = hex(0x124E97);
	} else {
		theme[ui_color::blade] = {};
		theme[ui_color::status_success] = hex(0x35D399);
		theme[ui_color::status_warning] = hex(0xFACC15);
		theme[ui_color::status_error] = hex(0xF87171);
		theme[ui_color::status_info] = hex(0x60A5FA);
	}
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
