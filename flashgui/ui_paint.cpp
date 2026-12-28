#include "pch.h"
#include "ui_paint.h"
#include "include/flashgui/renderer.h"
#include <cmath>

using namespace fgui;

namespace {
	// lengths of the marks in logical units, everything else is a metric
	constexpr float band_reach = 5.f; // a lit row past its content
	constexpr float shadow_spread = 1.f, shadow_drop = 2.f;
	constexpr float triangle_half = 4.f, triangle_height = 4.5f;
	constexpr float sign_reach = 3.f; // plus and minus, from the middle
	constexpr float sign_width = 1.15f; // a second pixel from 150 % on, like the strokes of the text beside them
	constexpr float tick_width = 1.45f;
	constexpr float grip_pitch = 5.f; // at most, its three dots fit beside the content
	constexpr float thumb_growth = 1.f;    // to both sides, under the pointer
	constexpr float thumb_opacity = 0.6f;  // at rest
	constexpr float tab_inset = 5.f;
	constexpr float entry_gap = 1.f; // between an entry and the rim of its list
	constexpr float band_opacity = 0.7f;
	constexpr float off_ink = 0.62f; // marks of a disabled control, on their way to the color of a field
	constexpr float nav_rim = 0.6f, tab_tint = 0.14f, tab_opacity = 0.55f;
	constexpr float shade_opacity = 0.5f;
	constexpr float badge_fill = 0.14f, badge_rim = 0.6f;
	constexpr float notice_bar_inset = 8.f; // past the round corners
	constexpr float checker_size = 4.f;
	constexpr float marker_ring = 1.5f;
	constexpr float least_field_button = 12.f; // a narrower rest of a field is only padding
	constexpr float quarter_turn = 1.5707963f;

	s_color mix(const s_color& a, const s_color& b, float t) {
		return { a.m_r + (b.m_r - a.m_r) * t, a.m_g + (b.m_g - a.m_g) * t, a.m_b + (b.m_b - a.m_b) * t, a.m_a + (b.m_a - a.m_a) * t };
	}

	s_color fade(s_color color, float opacity) {
		color.m_a *= opacity;
		return color;
	}

	float clamp_unit(float v) {
		return v > 0.f ? (std::min)(v, 1.f) : 0.f;
	}

	// pure and opaque, 0 and 1 are red
	s_color hue_color(float hue) {
		const auto channel = [hue](float shift) { return clamp_unit(std::abs(std::fmod(hue * 6.f + shift, 6.f) - 3.f) - 1.f); };
		return { channel(0.f), channel(4.f), channel(2.f) };
	}

	float nearest(double v) {
		return static_cast<float>(std::floor(v + 0.5));
	}

	// lengths come from differences of edges. without it 7.5 pixels are sometimes 7 and sometimes 8 while something moves
	constexpr double tie_slack = 1. / 256.;

	// closest to the wanted length that leaves the same on both sides
	float nearest_like(double v, float outer) {
		const float parity = std::fmod(outer, 2.f);
		return 2.f * nearest((v - parity) * 0.5 + tie_slack) + parity;
	}

	// target pixels, the edges are whole ones. marks are centred in here: snapping their edges one by one would shift them
	struct s_box {
		float m_left = 0.f, m_top = 0.f, m_right = 0.f, m_bottom = 0.f;

		float width() const { return m_right - m_left; }
		float height() const { return m_bottom - m_top; }
		bool empty() const { return !(m_right > m_left && m_bottom > m_top); }

		s_box inset(float x, float y) const { return { m_left + x, m_top + y, m_right - x, m_bottom - y }; }
		s_box inset(float all) const { return inset(all, all); }

		// both sizes with the parity of this one
		s_box centred(float width, float height) const {
			const float x = m_left + std::floor((this->width() - width) * 0.5f), y = m_top + std::floor((this->height() - height) * 0.5f);
			return { x, y, x + width, y + height };
		}
	};

	struct s_face {
		s_color m_top{}, m_bottom{}, m_border{};
	};

	s_face mix(const s_face& a, const s_face& b, float t) {
		return { mix(a.m_top, b.m_top, t), mix(a.m_bottom, b.m_bottom, t), mix(a.m_border, b.m_border, t) };
	}

	enum class direction : uint8_t { up, down, right };

	class c_painter {
	public:
		c_painter(c_renderer& renderer, const s_ui_style& style, const s_ui_paint& paint)
			: m_renderer(renderer), m_metrics(style.m_metrics), m_theme(style.m_theme), m_paint(paint), m_scale(renderer.dpi_scale()),
			m_border(m_metrics.m_border > 0.f ? thin_pixels(m_metrics.m_border) : 0.f), m_hover(clamp_unit(paint.m_hover)), m_press(clamp_unit(paint.m_press)) {
			m_bounds = to_pixels(paint.m_bounds);
			if (!paint.m_inner.empty())
				m_inner = to_pixels(paint.m_inner);
			if (!paint.m_enabled)
				m_hover = m_press = 0.f;
		}

		void draw();

	private:
		const s_color& color(ui_color role) const { return m_theme[role]; }
		s_color lit(ui_color rest, ui_color hot, ui_color down) const { return mix(mix(color(rest), color(hot), m_hover), color(down), m_press); }
		s_color lit(ui_color rest, ui_color hot) const { return lit(rest, hot, hot); }
		s_color faded(ui_color role) const { return mix(color(role), color(ui_color::surface_inset), off_ink); }

		// at least one
		float pixels(float units) const { return (std::max)(nearest(static_cast<double>(units) * m_scale + tie_slack), 1.f); }

		// for every line of one unit: 1.5 pixels are 1 as in browsers, 2 would make a control look heavy
		float thin_pixels(float units) const { return (std::max)(static_cast<float>(std::floor(static_cast<double>(units) * m_scale + tie_slack)), 1.f); }

		s_box to_pixels(const s_rectf& bounds) const {
			const double scale = m_scale;
			s_box box{ nearest(bounds.m_left * scale + tie_slack), nearest(bounds.m_top * scale + tie_slack),
				nearest(bounds.m_right * scale + tie_slack), nearest(bounds.m_bottom * scale + tie_slack) };
			// a check box stays square wherever it lies
			if (std::abs(bounds.width() - bounds.height()) < 1. / 64.) {
				const float side = pixels(static_cast<float>(bounds.width()));
				box.m_right = box.m_left + side;
				box.m_bottom = box.m_top + side;
			}
			return box;
		}

		// for what moves: with both edges rounded on their own its size would change by a pixel on the way
		s_box steady_box() const { return steady_box(m_paint.m_bounds); }
		s_box steady_box(const s_rectf& bounds) const {
			const float width = pixels(static_cast<float>(bounds.width())), height = pixels(static_cast<float>(bounds.height()));
			const float left = nearest((static_cast<double>(bounds.m_left) + bounds.m_right) * 0.5 * m_scale - width * 0.5 + tie_slack);
			const float top = nearest((static_cast<double>(bounds.m_top) + bounds.m_bottom) * 0.5 * m_scale - height * 0.5 + tie_slack);
			return { left, top, left + width, top + height };
		}

		// the application's, a value out of range would drop the whole draw
		s_color own_color() const {
			const auto& c = m_paint.m_color;
			return { clamp_unit(c.m_r), clamp_unit(c.m_g), clamp_unit(c.m_b), clamp_unit(c.m_a) };
		}
		s_color own_opaque_color() const {
			auto c = own_color();
			c.m_a = 1.f;
			return c;
		}

		s_rectf to_units(const s_box& box) const {
			return s_rectf::from_edges(box.m_left / m_scale, box.m_top / m_scale, box.m_right / m_scale, box.m_bottom / m_scale);
		}

		// radii in units, border in pixels
		void plate(const s_box& box, const s_corner_radii& radii, const s_face& face, float border) const {
			if (box.empty())
				return;

			s_rounded_quad_desc desc;
			desc.m_bounds = to_units(box);
			desc.m_radii = radii;
			desc.m_color = face.m_top;
			desc.m_bottom_color = face.m_bottom;
			desc.m_border_width = border / m_scale;
			desc.m_border_color = face.m_border;
			desc.m_snap = pixel_snap::nearest;
			m_renderer.draw_rounded_quad_desc(desc);
		}

		void plate(const s_box& box, const s_corner_radii& radii, const s_color& fill) const {
			if (box.empty())
				return;

			s_rounded_quad_desc desc;
			desc.m_bounds = to_units(box);
			desc.m_radii = radii;
			desc.m_color = fill;
			desc.m_snap = pixel_snap::nearest;
			m_renderer.draw_rounded_quad_desc(desc);
		}

		// from the left to the right. the fade only runs downwards, so the box is turned
		void sideways_plate(const s_box& box, const s_corner_radii& radii, const s_color& left, const s_color& right) const {
			if (box.empty())
				return;

			const float x = (box.m_left + box.m_right) * 0.5f, y = (box.m_top + box.m_bottom) * 0.5f;
			const float across = box.height() * 0.5f, along = box.width() * 0.5f;
			s_rounded_quad_desc desc;
			desc.m_bounds = to_units({ x - across, y - along, x + across, y + along });
			desc.m_radii = { radii.m_top_right, radii.m_bottom_right, radii.m_bottom_left, radii.m_top_left };
			desc.m_color = right;
			desc.m_bottom_color = left;
			desc.m_rotation_radians = quarter_turn;
			// its edges are whole pixels after the turn. before it they are halves, unless both sides are odd or both are even
			desc.m_snap = std::fmod(box.width() - box.height(), 2.f) == 0.f ? pixel_snap::nearest : pixel_snap::none;
			m_renderer.draw_rounded_quad_desc(desc);
		}

		void quad(const s_box& box, const s_color& fill) const {
			if (!box.empty())
				m_renderer.draw_quad_desc({ to_units(box), fill, 0.f, pixel_snap::nearest });
		}

		void line(s_pointf from, s_pointf to, const s_color& stroke, float width) const {
			m_renderer.draw_line_desc({ { from.m_x / m_scale, from.m_y / m_scale }, { to.m_x / m_scale, to.m_y / m_scale }, stroke, width / m_scale, pixel_snap::nearest });
		}

		// inside a border, so that both arcs have the same centre
		float inner_radius(float radius) const { return (std::max)(radius - m_border / m_scale, 0.f); }

		// for content below a rim that is drawn over it: past the inner arc, not past the outer one
		float covered_radius(float radius) const { return (std::max)(radius - 2.f * m_border / m_scale, 0.f); }

		void triangle(const s_box& cell, direction to, const s_color& fill) const;
		void accent_bar(const s_box& box, const s_color& fill) const;
		void header(const s_box& box, float radius, const s_face& face, bool open) const;
		void glint(const s_box& head, const s_color& around) const;
		void shadow(float radius, float opacity) const;
		void bubble(float opacity) const;
		void checkers(const s_box& box, float radius, float cell) const;
		void rim(float radius) const;

		void window() const;
		void group() const;
		void button() const;
		void field() const;
		void check() const;
		void radio() const;
		void toggle() const;
		void track() const;
		void blade() const;
		void band() const;
		void item() const;
		void scroll_thumb() const;
		void focus() const;
		void notification() const;
		void badge() const;
		void swatch() const;
		void picker_square() const;
		void picker_bar() const;
		void picker_marker() const;
		void separator() const;

		c_renderer& m_renderer;
		const s_ui_metrics& m_metrics;
		const s_ui_theme& m_theme;
		const s_ui_paint& m_paint;
		const float m_scale;
		const float m_border; // pixels
		float m_hover, m_press;
		s_box m_bounds, m_inner;
	};

	// always an even width: the tip has to lie on a pixel edge like the other corners, or it leans to one side
	void c_painter::triangle(const s_box& cell, direction to, const s_color& fill) const {
		const float wide = pixels(triangle_half), high = pixels(triangle_height), half = std::floor(high * 0.5f);
		const float x = std::floor((cell.m_left + cell.m_right) * 0.5f), y = std::floor((cell.m_top + cell.m_bottom) * 0.5f);
		s_pointf a, b, tip;
		if (to == direction::right) {
			a = { x - half, y - wide };
			b = { x - half, y + wide };
			tip = { x - half + high, y };
		} else {
			const float base = to == direction::down ? y - half : y - half + high;
			a = { x - wide, base };
			b = { x + wide, base };
			tip = { x, to == direction::down ? base + high : base - high };
		}
		const auto units = [this](s_pointf p) { return s_pointf(p.m_x / m_scale, p.m_y / m_scale); };
		m_renderer.draw_triangle_desc({ units(a), units(b), units(tip), fill, pixel_snap::nearest });
	}

	// at the left edge of box
	void c_painter::accent_bar(const s_box& box, const s_color& fill) const {
		const float height = nearest_like(static_cast<double>(m_metrics.m_accent_bar_height) * m_scale, box.height());
		s_box bar = box.centred(box.width(), (std::min)(height, box.height()));
		bar.m_right = bar.m_left + pixels(m_metrics.m_accent_bar_width);
		quad(bar, fill);
	}

	// box lies inside the border of its container
	void c_painter::header(const s_box& box, float radius, const s_face& face, bool open) const {
		s_box fill = box;
		if (open)
			fill.m_bottom -= m_border;
		plate(fill, open ? s_corner_radii(radius, radius, 0.f, 0.f) : s_corner_radii(radius), face, 0.f);
		if (open)
			quad({ box.m_left, fill.m_bottom, box.m_right, box.m_bottom }, face.m_border);
	}

	// light on the middle of its upper edge, gone before the corners
	void c_painter::glint(const s_box& head, const s_color& around) const {
		const auto &light = color(ui_color::surface_header_glint), &rest = color(ui_color::surface_header_top);
		if (light.m_r == rest.m_r && light.m_g == rest.m_g && light.m_b == rest.m_b)
			return;
		const auto now = mix(light, around, (std::max)(m_hover, m_press));
		// lengths that keep whole pixels when they are turned
		const float half = nearest_like(head.width() * 0.5 - pixels(m_metrics.m_panel_padding), m_border);
		const float middle = head.m_left + std::floor(head.width() * 0.5f), bottom = head.m_top + m_border;
		sideways_plate({ middle - half, head.m_top, middle, bottom }, 0.f, around, now);
		sideways_plate({ middle, head.m_top, middle + half, bottom }, 0.f, now, around);
	}

	void c_painter::shadow(float radius, float opacity) const {
		const float spread = pixels(shadow_spread), drop = pixels(shadow_drop);
		s_box box = m_bounds.inset(-spread);
		box.m_top += drop;
		box.m_bottom += drop;
		plate(box, radius + spread / m_scale, fade(color(ui_color::shadow), opacity));
	}

	// a panel over everything that does not take input
	void c_painter::bubble(float opacity) const {
		const auto fill = fade(color(ui_color::surface_popup), opacity);
		shadow(m_metrics.m_radius_container, opacity);
		plate(m_bounds, m_metrics.m_radius_container, { fill, fill, fade(color(ui_color::border_strong), opacity) }, m_border);
	}

	// whole cells only, they share what is left over. cell in pixels
	void c_painter::checkers(const s_box& box, float radius, float cell) const {
		cell = (std::max)({ cell, box.width() / 64.f, box.height() / 64.f });
		const int columns = (std::max)(static_cast<int>(nearest(box.width() / cell)), 1), rows = (std::max)(static_cast<int>(nearest(box.height() / cell)), 1);
		plate(box, radius, color(ui_color::border_strong));

		const auto& light = color(ui_color::text_muted);
		const auto edge = [](float start, float length, int i, int count) { return start + nearest(static_cast<double>(length) * i / count); };
		for (int row = 0; row < rows; ++row)
			for (int column = (row + 1) % 2; column < columns; column += 2) {
				const s_box square{ edge(box.m_left, box.width(), column, columns), edge(box.m_top, box.height(), row, rows),
					edge(box.m_left, box.width(), column + 1, columns), edge(box.m_top, box.height(), row + 1, rows) };
				const bool left = column == 0, top = row == 0, right = column + 1 == columns, bottom = row + 1 == rows;
				if ((left || right) && (top || bottom))
					plate(square, { left && top ? radius : 0.f, right && top ? radius : 0.f, right && bottom ? radius : 0.f, left && bottom ? radius : 0.f }, light);
				else
					quad(square, light);
			}
	}

	// over its content, so that no color of it shows at the outer edge
	void c_painter::rim(float radius) const {
		const s_color none{ 0.f, 0.f, 0.f, 0.f };
		const auto line = !m_paint.m_enabled ? color(ui_color::border_control)
			: m_paint.m_selected ? color(ui_color::accent) : lit(ui_color::border_strong, ui_color::text_primary);
		if (m_border > 0.f)
			plate(m_bounds, radius, { none, none, line }, m_border);
	}

	void c_painter::window() const {
		const auto& fill = color(ui_color::surface_window);
		const bool fills = m_paint.m_value_end >= 1.f;
		const float border = fills ? 0.f : m_border;
		plate(m_bounds, fills ? 0.f : m_metrics.m_radius_container, { fill, fill, color(ui_color::border_strong) }, border);

		const s_box inside = m_bounds.inset(border);
		if (!m_inner.empty()) {
			const auto& chrome = color(ui_color::surface_chrome);
			header({ inside.m_left, inside.m_top, inside.m_right, (std::min)(m_inner.m_bottom, inside.m_bottom) }, fills ? 0.f : inner_radius(m_metrics.m_radius_container), { chrome, chrome, color(ui_color::border_subtle) }, true);
		}

		if (m_paint.m_value >= 1.f) {
			const auto dots = lit(ui_color::text_muted, ui_color::text_secondary, ui_color::accent);
			const float beside = static_cast<float>(std::floor(static_cast<double>(m_metrics.m_panel_padding) * m_scale / 3. + tie_slack));
			const float pitch = (std::min)((std::max)(beside, 3.f), pixels(grip_pitch)), dot = pixels(1.5f);
			for (int row = 0; row < 3; ++row)
				for (int column = 0; column <= row; ++column) {
					const float right = inside.m_right - pitch * (column + 1) + dot, bottom = inside.m_bottom - pitch * (3 - row) + dot;
					quad({ right - dot, bottom - dot, right, bottom }, dots);
				}
		}
	}

	void c_painter::group() const {
		const bool open = m_paint.m_value > 0.5f, enabled = m_paint.m_enabled;
		const auto& panel = color(ui_color::surface_panel);
		plate(m_bounds, m_metrics.m_radius_container, { panel, panel, lit(ui_color::border_subtle, ui_color::border_strong) }, m_border);
		if (m_inner.empty())
			return;

		s_box head = m_bounds.inset(m_border);
		if (open)
			head.m_bottom = (std::min)(m_inner.m_bottom, head.m_bottom);
		const auto top = lit(ui_color::surface_header_top, ui_color::surface_header_hot_top, ui_color::surface_control_down);
		const auto bottom = lit(ui_color::surface_header_bottom, ui_color::surface_header_hot_bottom, ui_color::surface_control_down);
		header(head, inner_radius(m_metrics.m_radius_container), { top, bottom, color(ui_color::border_subtle) }, open);
		glint(head, top);

		// the line below it counts for the middle, or bar and triangle would jump when the group closes
		accent_bar(head, color(open && enabled ? ui_color::accent : ui_color::border_strong));

		if (m_paint.m_value_end < 1.f) {
			const float right = head.m_right - pixels(m_metrics.m_panel_padding);
			triangle({ right - 2.f * pixels(triangle_half), head.m_top, right, head.m_bottom }, open ? direction::up : direction::down,
				enabled ? lit(ui_color::text_muted, ui_color::text_primary) : color(ui_color::text_disabled));
		}
	}

	void c_painter::button() const {
		const auto face = [this](ui_color top, ui_color bottom, ui_color border) { return s_face{ color(top), color(bottom), color(border) }; };
		s_face look;
		if (!m_paint.m_enabled) {
			look = face(ui_color::surface_control_off, ui_color::surface_control_off, ui_color::border_subtle);
		} else if (m_paint.m_selected) {
			look = mix(face(ui_color::primary_top, ui_color::primary_bottom, ui_color::accent), face(ui_color::primary_top, ui_color::primary_top, ui_color::focus_ring), m_hover);
			look = mix(look, face(ui_color::primary_bottom, ui_color::primary_bottom, ui_color::focus_ring), m_press);
		} else {
			look = mix(face(ui_color::surface_control_top, ui_color::surface_control_bottom, ui_color::border_button),
				face(ui_color::surface_control_hot_top, ui_color::surface_control_hot_bottom, ui_color::border_strong), m_hover);
			look = mix(look, face(ui_color::surface_control_down, ui_color::surface_control_down, ui_color::border_strong), m_press);
		}
		plate(m_bounds, m_metrics.m_radius_control, look, m_border);
	}

	void c_painter::field() const {
		const bool enabled = m_paint.m_enabled, editing = m_paint.m_editing && enabled, selected = m_paint.m_selected && enabled;
		const auto border = !enabled ? color(ui_color::border_control)
			: m_paint.m_error ? color(ui_color::status_error)
			: editing && selected ? color(ui_color::accent_capture)
			: editing || selected ? color(ui_color::accent) : lit(ui_color::border_control, ui_color::border_strong);
		const auto fill = editing ? color(ui_color::surface_edit) : lit(ui_color::surface_inset, ui_color::surface_hover, ui_color::surface_control_down);
		plate(m_bounds, m_metrics.m_radius_control, { fill, fill, border }, m_border);
		if (m_inner.empty())
			return;

		const s_box inside = m_bounds.inset(m_border);
		const s_box left{ inside.m_left, inside.m_top, m_inner.m_left, inside.m_bottom }, right{ m_inner.m_right, inside.m_top, inside.m_right, inside.m_bottom };
		if (right.width() < pixels(least_field_button))
			return;
		if (left.width() < right.width() * 0.5f) { // only the padding of the text
			triangle(right, direction::down, enabled ? lit(ui_color::text_secondary, ui_color::text_primary) : color(ui_color::text_disabled));
			return;
		}

		const auto& divider = color(ui_color::border_subtle);
		quad({ left.m_right - m_border, left.m_top, left.m_right, left.m_bottom }, divider);
		quad({ right.m_left, right.m_top, right.m_left + m_border, right.m_bottom }, divider);

		const float thick = pixels(sign_width), length = thick + 2.f * pixels(sign_reach);
		const auto sign = [&](bool at_end) -> const s_color& { return color(at_end || !enabled ? ui_color::text_disabled : ui_color::text_primary); };
		const s_box minus = s_box{ left.m_left, left.m_top, left.m_right - m_border, left.m_bottom }.centred(length, length);
		const s_box plus = s_box{ right.m_left + m_border, right.m_top, right.m_right, right.m_bottom }.centred(length, length);
		const float middle = (length - thick) * 0.5f;
		quad(minus.inset(0.f, middle), sign(m_paint.m_value >= 1.f));
		const auto& ink = sign(m_paint.m_value_end >= 1.f);
		// three pieces, an override could make the ink translucent
		quad(plus.inset(0.f, middle), ink);
		quad({ plus.m_left + middle, plus.m_top, plus.m_right - middle, plus.m_top + middle }, ink);
		quad({ plus.m_left + middle, plus.m_bottom - middle, plus.m_right - middle, plus.m_bottom }, ink);
	}

	void c_painter::check() const {
		const bool enabled = m_paint.m_enabled, marked = m_paint.m_value > 0.f;
		s_color fill = color(ui_color::surface_inset), mark = faded(ui_color::accent), border = marked ? mark : color(ui_color::border_control);
		if (enabled) {
			fill = marked ? lit(ui_color::check_fill, ui_color::check_fill, ui_color::surface_control_down)
				: lit(ui_color::surface_inset, ui_color::surface_hover, ui_color::surface_control_down);
			mark = lit(ui_color::accent, ui_color::focus_ring);
			border = marked ? mark : lit(ui_color::border_check, ui_color::border_check_hot);
		}
		plate(m_bounds, m_metrics.m_radius_mark, { fill, fill, border }, m_border);
		if (!marked)
			return;

		const float side = m_bounds.width();
		if (m_paint.m_value < 1.f) {
			const float square = nearest_like(side * 0.44, side);
			plate(m_bounds.centred(square, square), 1.f, mark);
			return;
		}

		// both strokes at 45 degrees through pixel centres or corners, whichever the renderer snaps this width to
		const float width = tick_width * m_scale;
		const float low = nearest_like(side * 0.3, side + std::fmod(nearest(width), 2.f)), short_leg = nearest_like(side * 0.17, 0.f);
		const float x = (m_bounds.m_left + m_bounds.m_right - low - short_leg) * 0.5f, y = (m_bounds.m_top + m_bounds.m_bottom + low) * 0.5f;
		const s_pointf corner(x + short_leg, y);
		line({ x, y - short_leg }, corner, mark, width);
		line(corner, { corner.m_x + low, y - low }, mark, width);
	}

	void c_painter::radio() const {
		const bool enabled = m_paint.m_enabled, marked = m_paint.m_value > 0.f;
		s_color fill = color(ui_color::surface_inset), mark = faded(ui_color::accent), border = marked ? mark : color(ui_color::border_control);
		if (enabled) {
			fill = marked ? lit(ui_color::check_fill, ui_color::check_fill, ui_color::surface_control_down)
				: lit(ui_color::surface_inset, ui_color::surface_hover, ui_color::surface_control_down);
			mark = lit(ui_color::accent, ui_color::focus_ring);
			border = marked ? mark : lit(ui_color::border_check, ui_color::border_check_hot);
		}
		const float round = m_bounds.width();
		plate(m_bounds, round, { fill, fill, border }, m_border);
		if (marked) {
			const float dot = nearest_like(round * 0.44, round);
			plate(m_bounds.centred(dot, dot), round, mark);
		}
	}

	void c_painter::toggle() const {
		const bool enabled = m_paint.m_enabled;
		const float value = clamp_unit(m_paint.m_value), round = m_bounds.height();
		s_color fill = color(ui_color::surface_inset), border = mix(color(ui_color::border_control), faded(ui_color::accent), value), knob = mix(color(ui_color::text_disabled), faded(ui_color::accent), value);
		if (enabled) {
			fill = mix(lit(ui_color::surface_inset, ui_color::surface_hover, ui_color::surface_control_down),
				lit(ui_color::check_fill, ui_color::check_fill, ui_color::surface_control_down), value);
			border = mix(lit(ui_color::border_control, ui_color::border_strong), lit(ui_color::accent, ui_color::focus_ring), value);
			knob = mix(color(ui_color::text_secondary), color(ui_color::accent), value);
		}
		plate(m_bounds, round, { fill, fill, border }, m_border);

		const s_box lane = m_bounds.inset(m_border + pixels(2.f));
		const float left = lane.m_left + nearest(static_cast<double>(lane.width() - lane.height()) * value);
		plate({ left, lane.m_top, left + lane.height(), lane.m_bottom }, round, knob);
	}

	void c_painter::track() const {
		// a slider's track has room for a gap, a progress bar has none
		const bool enabled = m_paint.m_enabled, slim = m_bounds.height() <= nearest(static_cast<double>(m_metrics.m_progress) * m_scale) + 1.f;
		const auto& well = color(slim ? ui_color::surface_inset : ui_color::surface_window);
		plate(m_bounds, m_metrics.m_radius_mark, { well, well, color(slim || !enabled ? ui_color::border_control : ui_color::border_strong) }, m_border);
		const float gap = slim ? m_border : m_border + pixels(1.f);
		s_box fill = m_bounds.inset(gap);
		const float from = clamp_unit(m_paint.m_value), to = clamp_unit(m_paint.m_value_end), left = fill.m_left;
		const double width = fill.width();
		fill.m_left = left + nearest(width * from);
		fill.m_right = left + nearest(width * to);
		const float radius = (std::max)(m_metrics.m_radius_mark - gap / m_scale, 0.f);
		if (!slim)
			plate(m_bounds.inset(gap), radius, color(ui_color::surface_edit));
		if (!enabled)
			plate(fill, radius, faded(ui_color::accent));
		else if (slim)
			plate(fill, radius, color(ui_color::accent));
		else
			plate(fill, radius, { color(ui_color::accent), color(ui_color::accent_deep), {} }, 0.f);
	}

	void c_painter::blade() const {
		// one width along the whole track, rounding both edges alone makes it breathe while it moves
		const float width = pixels(static_cast<float>(m_paint.m_bounds.width()));
		s_box box = m_bounds;
		box.m_left = nearest((static_cast<double>(m_paint.m_bounds.m_left) + m_paint.m_bounds.m_right) * 0.5 * m_scale - width * 0.5 + tie_slack);
		box.m_right = box.m_left + width;
		if (!m_inner.empty()) {
			const float height = nearest_like(m_paint.m_bounds.height() * m_scale, m_inner.height());
			box.m_top = m_inner.m_top - (height - m_inner.height()) * 0.5f;
			box.m_bottom = box.m_top + height;
		}

		const auto fill = m_paint.m_enabled ? mix(color(ui_color::blade), color(ui_color::focus_ring), m_press) : color(ui_color::text_disabled);
		// its dark rim sets it off from the filled part, so it has to come back while the blade is held
		plate(box, 2.f, { fill, fill, lit(ui_color::surface_window, ui_color::accent, ui_color::surface_window) }, m_border);
	}

	void c_painter::band() const {
		if (m_hover > 0.f)
			plate(m_bounds.inset(-pixels(band_reach), 0.f), m_metrics.m_radius_control, fade(color(ui_color::surface_hover), band_opacity * m_hover));
	}

	void c_painter::item() const {
		const bool selected = m_paint.m_selected;
		const auto look = static_cast<ui_item_look>(static_cast<int>(clamp_unit(m_paint.m_value / 4.f) * 4.f + 0.5f));
		const auto& mark = color(m_paint.m_enabled ? ui_color::accent : ui_color::text_disabled);

		// from the look under the pointer to the pressed one, both over whatever lies below
		const auto touched = [&](ui_color hot) { return fade(mix(color(hot), color(ui_color::surface_control_down), m_press), (std::max)(m_hover, m_press)); };
		const bool is_touched = m_hover > 0.f || m_press > 0.f;

		// the first and last one lie in the round corners of their list
		const float entry_radius = (std::max)(m_metrics.m_radius_control - m_metrics.m_border - entry_gap, 0.f);

		// full height but for a few pixels, and for the corners if they are very round
		const auto edge_bar = [&] {
			s_box bar = m_bounds.inset(0.f, pixels((std::max)(3.f, entry_radius * 0.5f)));
			bar.m_right = bar.m_left + pixels(m_metrics.m_accent_bar_width);
			quad(bar, mark);
		};

		switch (look) {
		case ui_item_look::list:
			if (selected)
				plate(m_bounds, entry_radius, color(m_paint.m_enabled ? ui_color::selection : ui_color::surface_control_off));
			else if (is_touched)
				plate(m_bounds, entry_radius, touched(ui_color::surface_hover));
			if (selected)
				edge_bar();
			break;

		case ui_item_look::menu:
			if (m_hover > 0.f)
				plate(m_bounds, entry_radius, fade(color(ui_color::popup_hover), m_hover));
			if (selected)
				edge_bar();
			break;

		case ui_item_look::navigation: {
			const s_box box = m_bounds.inset(0.f, pixels(1.f));
			if (selected) {
				const auto& fill = color(ui_color::nav_selected);
				const s_color none{ 0.f, 0.f, 0.f, 0.f };
				sideways_plate(box.inset(m_border), covered_radius(m_metrics.m_radius_container), fill, color(ui_color::surface_inset));
				plate(box, m_metrics.m_radius_container, { none, none, mix(fill, mark, nav_rim) }, m_border);
				accent_bar(box.inset(m_border), mark);
			} else if (is_touched) {
				plate(box, m_metrics.m_radius_container, touched(ui_color::surface_hover));
			}
			break;
		}

		case ui_item_look::tab:
			if (selected)
				plate(m_inner, m_metrics.m_radius_control, fade(mix(color(ui_color::surface_hover), mark, tab_tint), tab_opacity));
			if (is_touched)
				plate(m_inner, m_metrics.m_radius_control, touched(ui_color::surface_hover));
			if (selected) {
				s_box bar = m_bounds.inset(pixels(tab_inset), 0.f);
				bar.m_top = bar.m_bottom - pixels(2.f);
				quad(bar, mark);
			}
			break;

		case ui_item_look::tree:
			band();
			if (!m_inner.empty())
				triangle(m_inner, m_paint.m_value_end > 0.5f ? direction::down : direction::right,
					m_paint.m_enabled ? lit(ui_color::text_secondary, ui_color::text_primary) : color(ui_color::text_disabled));
			break;
		}
	}

	void c_painter::scroll_thumb() const {
		auto bounds = m_paint.m_bounds;
		const float spare = (std::max)((static_cast<float>(bounds.width()) - m_metrics.m_scrollbar) * 0.5f, 0.f);
		bounds.m_left += spare;
		bounds.m_right -= spare;
		s_box box = steady_box(bounds);
		// wider at once, half a step would be a blurred edge
		if (m_hover > 0.5f || m_press > 0.5f)
			box = box.inset(-(std::min)(pixels(thumb_growth), std::floor(spare * m_scale)), 0.f);
		const auto rest = fade(color(m_paint.m_enabled ? ui_color::text_muted : ui_color::text_disabled), thumb_opacity);
		plate(box, box.width(), mix(mix(rest, color(ui_color::text_secondary), m_hover), color(ui_color::accent), m_press));
	}

	void c_painter::focus() const {
		// only marks are that small, their corners are tighter
		const bool tight = (std::min)(m_paint.m_bounds.width(), m_paint.m_bounds.height()) <= m_metrics.m_check + 0.5;
		const float width = pixels(m_metrics.m_focus), units = width / m_scale;
		const float radius = m_paint.m_value >= 1.f ? m_bounds.height() : (tight ? m_metrics.m_radius_mark : m_metrics.m_radius_control) + units;
		const s_color none{ 0.f, 0.f, 0.f, 0.f };
		plate(m_bounds.inset(-width), radius, { none, none, color(ui_color::focus_ring) }, width);
	}

	void c_painter::notification() const {
		const float opacity = clamp_unit(m_paint.m_value);
		if (opacity <= 0.f)
			return;

		bubble(opacity);
		s_box bar = m_bounds.inset(m_border, pixels(notice_bar_inset));
		bar.m_right = bar.m_left + pixels(m_metrics.m_accent_bar_width);
		quad(bar, fade(own_color(), opacity));
	}

	void c_painter::badge() const {
		const auto tint = m_paint.m_enabled ? own_color() : color(ui_color::text_disabled);
		const auto fill = fade(tint, badge_fill);
		// the rim replaces the fill, so it has to contain it
		const float over = badge_rim * tint.m_a;
		auto line = tint;
		line.m_a = over + fill.m_a * (1.f - over);
		plate(m_bounds, m_bounds.height(), { fill, fill, line }, m_border);
	}

	void c_painter::swatch() const {
		const s_box inside = m_bounds.inset(m_border);
		const float radius = covered_radius(m_metrics.m_radius_control);
		const auto fill = own_color();
		if (fill.m_a < 1.f)
			checkers(inside, radius, checker_size * m_scale);
		plate(inside, radius, fill);
		rim(m_metrics.m_radius_control);
	}

	// the ends of a fade lie below the rim, what is visible starts a little later
	void c_painter::picker_square() const {
		const s_box inside = m_bounds.inset(m_border);
		const float radius = covered_radius(m_metrics.m_radius_control);
		const float x = m_border / m_bounds.width(), y = m_border / m_bounds.height();
		const s_color white, hue = own_opaque_color();
		sideways_plate(inside, radius, mix(white, hue, x), mix(white, hue, 1.f - x));
		plate(inside, radius, { { 0.f, 0.f, 0.f, y }, { 0.f, 0.f, 0.f, 1.f - y }, {} }, 0.f);
		rim(m_metrics.m_radius_control);
	}

	void c_painter::picker_bar() const {
		const s_box inside = m_bounds.inset(m_border);
		const bool down = m_bounds.height() >= m_bounds.width();
		const float start = down ? m_bounds.m_top : m_bounds.m_left, length = down ? m_bounds.height() : m_bounds.width();
		const float first = start + m_border, last = start + length - m_border, radius = covered_radius(m_metrics.m_radius_mark);
		const auto share = [&](float at) { return (at - start) / length; };
		const auto piece = [&](float from, float to, const s_color& a, const s_color& b) {
			const float head = from == first ? radius : 0.f, tail = to == last ? radius : 0.f;
			if (down)
				plate({ inside.m_left, from, inside.m_right, to }, { head, head, tail, tail }, { a, b, {} }, 0.f);
			else
				sideways_plate({ from, inside.m_top, to, inside.m_bottom }, { head, tail, tail, head }, a, b);
		};

		if (m_paint.m_value > 0.5f) {
			const auto fill = own_opaque_color();
			checkers(inside, radius, (down ? inside.width() : inside.height()) * 0.5f);
			piece(first, last, fade(fill, 1.f - share(first)), fade(fill, 1.f - share(last)));
		} else {
			float from = first;
			for (int i = 1; i <= 6; ++i) {
				const float to = i < 6 ? start + nearest(static_cast<double>(length) * i / 6.) : last;
				piece(from, to, hue_color(share(from)), hue_color(share(to)));
				from = to;
			}
		}
		rim(m_metrics.m_radius_mark);
	}

	void c_painter::picker_marker() const {
		const auto& light = color(ui_color::blade);
		const auto& dark = color(ui_color::surface_window);
		s_box box = steady_box();
		if (m_paint.m_value > 0.5f) {
			if (!m_inner.empty()) {
				if (box.width() > box.height()) {
					const float width = nearest_like(m_paint.m_bounds.width() * m_scale, m_inner.width());
					box.m_left = m_inner.m_left - (width - m_inner.width()) * 0.5f;
					box.m_right = box.m_left + width;
				} else {
					const float height = nearest_like(m_paint.m_bounds.height() * m_scale, m_inner.height());
					box.m_top = m_inner.m_top - (height - m_inner.height()) * 0.5f;
					box.m_bottom = box.m_top + height;
				}
			}
			plate(box, 2.f, { light, light, dark }, m_border);
			return;
		}

		// light and dark side by side, one of them stands out from any color
		plate(box, box.height(), { light, light, dark }, m_border);
		plate(box.inset(m_border + pixels(marker_ring)), box.height(), own_opaque_color());
	}

	// one unit can lie on two pixels or on none, so only its middle counts
	void c_painter::separator() const {
		const auto& bounds = m_paint.m_bounds;
		const bool across = bounds.width() >= bounds.height();
		const float thick = thin_pixels(static_cast<float>(across ? bounds.height() : bounds.width()));
		const auto start = [&](float from, float to) { return nearest((static_cast<double>(from) + to) * 0.5 * m_scale - thick * 0.5 + tie_slack); };
		s_box box = m_bounds;
		if (across) {
			box.m_top = start(bounds.m_top, bounds.m_bottom);
			box.m_bottom = box.m_top + thick;
		} else {
			box.m_left = start(bounds.m_left, bounds.m_right);
			box.m_right = box.m_left + thick;
		}
		quad(box, color(ui_color::border_subtle));
	}

	void c_painter::draw() {
		// only a line may be thinner than a pixel
		if (m_paint.m_bounds.empty() || (m_bounds.empty() && m_paint.m_part != ui_part::separator))
			return;

		switch (m_paint.m_part) {
		case ui_part::window: window(); break;
		case ui_part::popup: {
			const auto& fill = color(ui_color::surface_popup);
			shadow(m_metrics.m_radius_control, 1.f);
			plate(m_bounds, m_metrics.m_radius_control, { fill, fill, color(ui_color::border_strong) }, m_border);
			break;
		}
		case ui_part::group: group(); break;
		case ui_part::button: button(); break;
		case ui_part::field: field(); break;
		case ui_part::check: check(); break;
		case ui_part::radio: radio(); break;
		case ui_part::toggle: toggle(); break;
		case ui_part::track: track(); break;
		case ui_part::blade: blade(); break;
		case ui_part::list: {
			const auto& fill = color(ui_color::surface_inset);
			plate(m_bounds, m_metrics.m_radius_control, { fill, fill, color(ui_color::border_control) }, m_border);
			break;
		}
		case ui_part::row_hover: band(); break;
		case ui_part::item: item(); break;
		case ui_part::scroll_thumb: scroll_thumb(); break;
		case ui_part::focus: focus(); break;
		case ui_part::tooltip:
			if (m_paint.m_value > 0.f)
				bubble(clamp_unit(m_paint.m_value));
			break;
		case ui_part::shade:
			if (m_paint.m_value > 0.f) {
				auto dark = color(ui_color::shadow);
				dark.m_a = shade_opacity * clamp_unit(m_paint.m_value);
				quad(m_bounds, dark);
			}
			break;
		case ui_part::notification: notification(); break;
		case ui_part::badge: badge(); break;
		case ui_part::swatch: swatch(); break;
		case ui_part::picker_square: picker_square(); break;
		case ui_part::picker_bar: picker_bar(); break;
		case ui_part::picker_marker: picker_marker(); break;
		case ui_part::separator: separator(); break;
		case ui_part::sort_mark:
			triangle(m_bounds, m_paint.m_value > 0.5f ? direction::down : direction::up,
				color(m_paint.m_enabled ? ui_color::text_primary : ui_color::text_disabled));
			break;
		}
	}

	// true while it has not arrived
	bool advance(float& progress, bool on, float in, float out, float elapsed) {
		const float target = on ? 1.f : 0.f, duration = on ? in : out;
		const float from = clamp_unit(progress), step = duration > 0.f ? elapsed / duration : 1.f;
		progress = on ? (std::min)(from + step, target) : (std::max)(from - step, target);
		return progress != target;
	}
}

void fgui::draw_ui_part(c_renderer& renderer, const s_ui_style& style, const s_ui_paint& paint) {
	c_painter(renderer, style, paint).draw();
}

bool fgui::advance_transition(s_ui_transition& transition, const s_ui_motion& motion, bool hovered, bool pressed, float elapsed_seconds) noexcept {
	if (!motion.m_enabled) {
		transition = { hovered ? 1.f : 0.f, pressed ? 1.f : 0.f };
		return false;
	}

	const float elapsed = elapsed_seconds > 0.f ? (std::min)(elapsed_seconds, 0.1f) * 1000.f : 0.f;
	const bool hovering = advance(transition.m_hover, hovered, motion.m_hover_in, motion.m_hover_out, elapsed);
	const bool pressing = advance(transition.m_press, pressed, motion.m_press_in, motion.m_press_out, elapsed);
	return hovering || pressing;
}
