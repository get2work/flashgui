#include "pch.h"
#include "include/flashgui.h"
#include "backend.h"
#include "fonts.h"
#include "frame_pacer.h"
#include "image_decoder.h"
#include "resources.h"
#include "text_units.h"
#include <cmath>
#include <limits>

using namespace fgui;

namespace {
	// the sdf shapes measure inside a positive box, a negative size spans pos + size..pos instead
	void normalise_box(vec2i& pos, vec2i& size) {
		if (size.x < 0) {
			pos.x += size.x;
			size.x = -size.x;
		}
		if (size.y < 0) {
			pos.y += size.y;
			size.y = -size.y;
		}
	}

	constexpr double draw_limit = 1048576.;
	constexpr double min_sdf_span = 1. / 65536.;

	bool valid_scale(float scale) {
		return scale >= 0.25f && scale <= 8.f;
	}

	float window_scale(HWND hwnd) {
		// GetDpiForWindow isn't exported on the first Windows 10 releases
		using dpi_fn = UINT (WINAPI*)(HWND);
		static const auto get_dpi = reinterpret_cast<dpi_fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
		const float scale = hwnd && get_dpi ? get_dpi(hwnd) / 96.f : 0.f;
		return valid_scale(scale) ? scale : 1.f;
	}

	bool valid_width(double width) {
		return width > 0. && width <= draw_limit && static_cast<float>(width) > 0.f;
	}

	bool valid_color(const s_color& color) {
		const auto channel = [](float v) { return v >= 0.f && v <= 1.f; };
		return channel(color.m_r) && channel(color.m_g) && channel(color.m_b) && channel(color.m_a);
	}

	bool same_color(const s_color& a, const s_color& b) {
		return a.m_r == b.m_r && a.m_g == b.m_g && a.m_b == b.m_b && a.m_a == b.m_a;
	}

	bool set_paint(s_shape_instance& instance, const s_color& color, pixel_snap snap) {
		if (snap != pixel_snap::none && snap != pixel_snap::nearest)
			return false;

		if (!valid_color(color))
			return false;

		instance.clr = { color.m_r, color.m_g, color.m_b, color.m_a };
		return true;
	}

	bool store_point(double x, double y, s_pointf& out) noexcept {
		constexpr double limit = (std::numeric_limits<float>::max)();
		if (!(std::abs(x) <= limit && std::abs(y) <= limit))
			return false;
		out = { static_cast<float>(x), static_cast<float>(y) };
		return true;
	}

	void apply_transform(const s_affine2d& t, double& x, double& y) noexcept {
		const double first = t.m_xx * x + t.m_xy * y + t.m_tx;
		y = t.m_yx * x + t.m_yy * y + t.m_ty;
		x = first;
	}

	// keep scaled edges wide until after snapping and span checks
	struct s_device_point {
		double m_x, m_y;

		s_device_point(s_pointf point, double scale) : m_x(point.m_x * scale), m_y(point.m_y * scale) {}

		s_device_point(s_pointf point, double scale, const s_affine2d* local) : m_x(point.m_x), m_y(point.m_y) {
			if (local)
				apply_transform(*local, m_x, m_y);
			m_x *= scale;
			m_y *= scale;
		}

		bool resolve(pixel_snap snap, bool centres = false) {
			if (!(std::abs(m_x) <= draw_limit && std::abs(m_y) <= draw_limit))
				return false;

			if (snap == pixel_snap::nearest) {
				const auto nearest = [centres](double v) { return centres ? std::floor(v) + 0.5 : std::floor(v + 0.5); };
				m_x = nearest(m_x);
				m_y = nearest(m_y);
			}
			return true;
		}

		s_pointf packed() const { return { static_cast<float>(m_x), static_cast<float>(m_y) }; }
	};

	// the shader reconstructs the opposite edge from the packed origin and signed span
	bool set_bounds(s_shape_instance& instance, double left, double top, double right, double bottom, double minimum = 0.) {
		if (!(std::abs(left) <= draw_limit && std::abs(top) <= draw_limit &&
			std::abs(right) <= draw_limit && std::abs(bottom) <= draw_limit))
			return false;

		const double width = right - left, height = bottom - top;
		if (width == 0. || height == 0. || std::abs(width) < minimum || std::abs(height) < minimum)
			return false;

		instance.pos = { static_cast<float>(left), static_cast<float>(top) };
		instance.size = { static_cast<float>(width), static_cast<float>(height) };
		if (instance.pos.x == static_cast<float>(right) || instance.pos.y == static_cast<float>(bottom))
			return false;

		const float x = instance.pos.x + instance.size.x;
		const float y = instance.pos.y + instance.size.y;
		return x != instance.pos.x && y != instance.pos.y && std::abs(x) <= draw_limit && std::abs(y) <= draw_limit;
	}

	__forceinline bool set_box(s_shape_instance& instance, s_rectf bounds, const s_color& color, pixel_snap snap, float rotation, double scale, bool directed = false, double minimum = 0.) {
		s_device_point start({ bounds.m_left, bounds.m_top }, scale);
		s_device_point end({ bounds.m_right, bounds.m_bottom }, scale);
		if (!std::isfinite(rotation) || !set_paint(instance, color, snap) || !start.resolve(snap) || !end.resolve(snap))
			return false;

		if (!directed) {
			if (start.m_x > end.m_x)
				std::swap(start.m_x, end.m_x);
			if (start.m_y > end.m_y)
				std::swap(start.m_y, end.m_y);
		}
		if (!set_bounds(instance, start.m_x, start.m_y, end.m_x, end.m_y, minimum))
			return false;

		constexpr double turn = 6.283185307179586;
		if (std::abs(rotation) >= turn) {
			// a rounded divisor loses the phase after many turns
			const double angle = rotation;
			rotation = static_cast<float>(std::atan2(std::sin(angle), std::cos(angle)));
		}
		instance.rotation = rotation;
		return true;
	}

	// needs the final size, snapping can shrink the box
	bool set_radii(s_shape_instance& instance, const s_corner_radii& radii, double scale) {
		const double top_left = radii.m_top_left * scale, top_right = radii.m_top_right * scale;
		const double bottom_right = radii.m_bottom_right * scale, bottom_left = radii.m_bottom_left * scale;
		for (const double radius : { top_left, top_right, bottom_right, bottom_left })
			if (!std::isfinite(radius) || radius < 0.)
				return false;

		double fit = 1.;
		const auto limit = [&fit](double side, double sum) {
			if (sum > side)
				fit = (std::min)(fit, side / sum);
		};
		limit(instance.size.x, top_left + top_right);
		limit(instance.size.x, bottom_left + bottom_right);
		limit(instance.size.y, top_left + bottom_left);
		limit(instance.size.y, top_right + bottom_right);
		instance.params = { static_cast<float>(top_left * fit), static_cast<float>(top_right * fit),
			static_cast<float>(bottom_right * fit), static_cast<float>(bottom_left * fit) };
		return true;
	}

	// two 12-bit channels are the most a float holds exactly. 4080 is 16 * 255, so 8-bit colors lose nothing
	DirectX::XMFLOAT2 pack_color(const s_color& color) {
		const auto pack = [](float high, float low) {
			return std::floor(high * 4080.f + 0.5f) * 4096.f + std::floor(low * 4080.f + 0.5f);
		};
		return { pack(color.m_r, color.m_g), pack(color.m_b, color.m_a) };
	}

	template <typename t_point>
	bool valid_edge(t_point a, t_point b) {
		const double x = static_cast<double>(b.m_x) - a.m_x;
		const double y = static_cast<double>(b.m_y) - a.m_y;
		return x * x + y * y >= min_sdf_span * min_sdf_span;
	}

	template <typename t_point>
	bool valid_triangle(t_point a, t_point b, t_point c) {
		if (!valid_edge(a, b) || !valid_edge(b, c) || !valid_edge(c, a))
			return false;

		return (b.m_x - a.m_x) * (c.m_y - a.m_y) != (b.m_y - a.m_y) * (c.m_x - a.m_x);
	}

	int32_t clip_edge(double edge, double scale, double high, double low = 0.) {
		return static_cast<int32_t>(std::ceil(std::clamp(edge * scale, low, high) - 0.5));
	}

	// from here on what a draw call makes of its descriptor, shared with build_item so that a batch draws the same. the caller
	// sets shape_type. its enum is private, so functions that depend on it deduce it.
	// forced where the second caller made the compiler stop inlining, which cost each draw call 2 ns
	template <typename t_shape>
	__forceinline bool make_box(s_shape_instance& instance, t_shape type, s_rectf bounds, const s_color& color, pixel_snap snap, float width, float rotation, double scale) {
		const double stroke = static_cast<double>(width) * scale;
		if ((type == t_shape::quad_outline || type == t_shape::circle_outline) && !valid_width(stroke))
			return false;

		// sd_ellipse divides by both radii and their squares
		const double minimum = type == t_shape::circle || type == t_shape::circle_outline ? min_sdf_span : 0.;
		if (!set_box(instance, bounds, color, snap, rotation, scale, type == t_shape::image_quad, minimum))
			return false;

		instance.stroke_width = static_cast<float>(stroke);
		return true;
	}

	__forceinline bool make_rounded_quad(s_shape_instance& instance, const s_rounded_quad_desc& desc, double scale) {
		double border = static_cast<double>(desc.m_border_width) * scale;
		if (border != 0. && (!valid_width(border) || !valid_color(desc.m_border_color)))
			return false;
		if (desc.m_bottom_color && !valid_color(*desc.m_bottom_color))
			return false;

		if (!set_box(instance, desc.m_bounds, desc.m_color, desc.m_snap, desc.m_rotation_radians, scale) ||
			!set_radii(instance, desc.m_radii, scale))
			return false;

		// the inner edge is a device edge too
		if (border != 0. && desc.m_snap == pixel_snap::nearest)
			border = (std::max)(std::floor(border + 0.5), 1.);

		// a negative first value means no fade. equal ends count as none, the packed one is rounded and could band
		const bool fade = desc.m_bottom_color && !same_color(*desc.m_bottom_color, desc.m_color);
		const auto bottom = fade ? pack_color(*desc.m_bottom_color) : DirectX::XMFLOAT2(-1.f, 0.f);
		const auto rim = border != 0. ? pack_color(desc.m_border_color) : DirectX::XMFLOAT2(0.f, 0.f);
		instance.uv = { bottom.x, bottom.y, rim.x, rim.y };
		instance.stroke_width = static_cast<float>(border);
		return true;
	}

	bool make_line(s_shape_instance& instance, const s_line_desc& desc, double scale) {
		const double width = static_cast<double>(desc.m_width) * scale;
		if (!valid_width(width))
			return false;

		s_device_point a(desc.m_start, scale), b(desc.m_end, scale);
		const bool centres = desc.m_snap == pixel_snap::nearest && (static_cast<int>(std::floor(width + 0.5)) & 1);
		if (!set_paint(instance, desc.m_color, desc.m_snap) || !a.resolve(desc.m_snap, centres) || !b.resolve(desc.m_snap, centres))
			return false;

		const double reach = 0.5 * (std::max)(width, 1.) + 1.;
		if (!set_bounds(instance,
			std::floor((std::min)(a.m_x, b.m_x) - reach), std::floor((std::min)(a.m_y, b.m_y) - reach),
			std::ceil((std::max)(a.m_x, b.m_x) + reach), std::ceil((std::max)(a.m_y, b.m_y) + reach)))
			return false;

		const auto start = a.packed(), end = b.packed();
		instance.stroke_width = static_cast<float>(width);
		instance.params = { start.m_x, start.m_y, end.m_x, end.m_y };
		return true;
	}

	__forceinline bool make_triangle(s_shape_instance& instance, const s_triangle_desc& desc, double scale, const s_affine2d* local = nullptr) {
		s_device_point a(desc.m_p1, scale, local), b(desc.m_p2, scale, local), c(desc.m_p3, scale, local);
		if (!set_paint(instance, desc.m_color, desc.m_snap) || !a.resolve(desc.m_snap) ||
			!b.resolve(desc.m_snap) || !c.resolve(desc.m_snap) || !valid_triangle(a, b, c))
			return false;

		// a scaled triangle can collapse when narrowed to the shader's inputs
		const auto p1 = a.packed(), p2 = b.packed(), p3 = c.packed();
		if (!valid_triangle(p1, p2, p3))
			return false;

		if (!set_bounds(instance,
			std::floor(std::min({ a.m_x, b.m_x, c.m_x }) - 1.), std::floor(std::min({ a.m_y, b.m_y, c.m_y }) - 1.),
			std::ceil(std::max({ a.m_x, b.m_x, c.m_x }) + 1.), std::ceil(std::max({ a.m_y, b.m_y, c.m_y }) + 1.)))
			return false;

		instance.uv = { p1.m_x, p1.m_y, p2.m_x, p2.m_y };
		instance.params = { p3.m_x, p3.m_y, 0.f, 0.f };
		return true;
	}

	bool settle_source(double& edge, double extent) {
		// a view that ends at the border can miss it a little when it was computed in floats
		constexpr double slack = 1. / 256.;
		const bool inside = edge >= -slack && edge <= extent + slack;
		edge = inside ? std::clamp(edge, 0., extent) : edge;
		return inside;
	}

	// size: of the whole image. params are how far from each border the outermost sample may lie
	bool set_source(s_shape_instance& instance, s_rectf part, s_pointf size) {
		const double width = size.m_x, height = size.m_y;
		double left = part.m_left, top = part.m_top, right = part.m_right, bottom = part.m_bottom;
		if (!settle_source(left, width) || !settle_source(right, width) || !settle_source(top, height) || !settle_source(bottom, height) || left == right || top == bottom)
			return false;

		instance.uv = { static_cast<float>(left / width), static_cast<float>(top / height),
			static_cast<float>(right / width), static_cast<float>(bottom / height) };
		instance.params = {
			static_cast<float>((std::floor((std::min)(left, right)) + 0.5) / width), static_cast<float>((std::floor((std::min)(top, bottom)) + 0.5) / height),
			static_cast<float>((width - std::ceil((std::max)(left, right)) + 0.5) / width), static_cast<float>((height - std::ceil((std::max)(top, bottom)) + 0.5) / height)
		};
		return true;
	}

	template <typename t_shape>
	bool set_sampling(t_shape& type, image_sampling sampling) {
		if (sampling == image_sampling::linear)
			type = t_shape::linear_image_quad;
		else if (sampling == image_sampling::nearest)
			type = t_shape::nearest_image_quad;
		else if (sampling != image_sampling::legacy_linear)
			return false;
		return true;
	}

	template <typename t_shape>
	bool make_image(s_shape_instance& instance, t_shape type, const s_image_desc& desc, const c_resources& resources, double scale) {
		if (!make_box(instance, type, desc.m_bounds, desc.m_tint, desc.m_snap, 0.f, desc.m_rotation_radians, scale) || !set_sampling(type, desc.m_sampling))
			return false;
		instance.shape_type = type;
		if (!desc.m_source && desc.m_sampling == image_sampling::legacy_linear)
			return true;
		const auto size = resources.size(desc.m_image);
		return set_source(instance, desc.m_source.value_or(s_rectf::from_edges(0, 0, size.m_x, size.m_y)), size);
	}

	struct s_slice_axis {
		struct s_span {
			float m_pos, m_size, m_from, m_to;
		};
		s_span m_spans[3]{};

		bool split(double start, double end, double from, double to, double extent, double first, double last, double scale, pixel_snap snap, int32_t offset) {
			if (!settle_source(from, extent) || !settle_source(to, extent) || !(first >= 0. && last >= 0. && first + last < std::abs(to - from)))
				return false;
			const double direction = to < from ? -1. : 1.;
			if (to < from)
				std::swap(first, last);
			const float source[]{ static_cast<float>(from), static_cast<float>(from + direction * first),
				static_cast<float>(to - direction * last), static_cast<float>(to) };
			if (source[1] == source[2] || (first > 0. && source[0] == source[1]) || (last > 0. && source[2] == source[3]))
				return false;

			double edges[]{ start * scale, 0., 0., end * scale };
			if (!(std::abs(edges[0]) <= draw_limit && std::abs(edges[3]) <= draw_limit) || start == end)
				return false;
			if (std::abs(end - start) <= first + last) {
				// use one cut even if the two computed ends would round differently
				edges[1] = edges[2] = last == 0. ? edges[3] : (start + (end - start) * first / (first + last)) * scale;
			} else {
				const double sign = end < start ? -1. : 1.;
				edges[1] = (start + sign * first) * scale;
				edges[2] = (end - sign * last) * scale;
			}
			if (snap == pixel_snap::nearest)
				for (auto& edge : edges)
					edge = std::floor(edge + 0.5);
			if (edges[0] == edges[3])
				return false;

			// the next span starts exactly where the vertex shader ends this one, even after translation
			float pos = static_cast<float>(edges[0] + offset);
			for (int i = 0; i < 3; ++i) {
				if (edges[i] == edges[i + 1])
					continue;
				const float target = static_cast<float>(edges[i + 1] + offset);
				const float span = target - pos;
				const float reached = pos + span;
				if (end > start ? reached <= pos : reached >= pos)
					return false;
				// if only the opposite direction can hit the outer edge, reverse both the span and its UVs
				if (edges[i + 1] == edges[3] && reached != target && target - span == pos)
					m_spans[i] = { target, -span, source[i + 1], source[i] };
				else {
					if (std::abs(reached - double(offset)) > draw_limit)
						return false;
					m_spans[i] = { pos, span, source[i], source[i + 1] };
				}
				pos = reached;
			}
			return true;
		}
	};

	template <typename t_shape>
	uint32_t make_nine_slice(s_shape_instance (&parts)[9], t_shape type, const s_nine_slice_desc& desc, s_pointf size, double scale, int32_t dx = 0, int32_t dy = 0) {
		const auto source = desc.m_source.value_or(s_rectf::from_edges(0, 0, size.m_x, size.m_y));
		const auto& bounds = desc.m_bounds;
		s_slice_axis x, y;
		if (!set_sampling(type, desc.m_sampling) || !set_paint(parts[0], desc.m_tint, desc.m_snap) ||
			!x.split(bounds.m_left, bounds.m_right, source.m_left, source.m_right, size.m_x, desc.m_left, desc.m_right, scale, desc.m_snap, dx) ||
			!y.split(bounds.m_top, bounds.m_bottom, source.m_top, source.m_bottom, size.m_y, desc.m_top, desc.m_bottom, scale, desc.m_snap, dy))
			return 0;

		uint32_t count = 0;
		for (const auto& row : y.m_spans) {
			for (const auto& col : x.m_spans) {
				if (col.m_size == 0.f || row.m_size == 0.f)
					continue;
				auto& cell = parts[count++];
				cell.shape_type = type;
				cell.clr = parts[0].clr;
				cell.pos = { col.m_pos, row.m_pos };
				cell.size = { col.m_size, row.m_size };
				if (!set_source(cell, s_rectf::from_edges(col.m_from, row.m_from, col.m_to, row.m_to), size))
					return 0;
			}
		}
		return count;
	}

	const s_font_atlas* text_atlas(c_fonts& fonts, const s_text_desc& desc, double scale, s_pointf& pos, font_handle* used = nullptr) {
		if (!desc.m_family || !*desc.m_family || !valid_color(desc.m_color) || desc.m_weight < 1 || desc.m_weight > 999)
			return nullptr;

		const double pixels = std::floor(desc.m_size * scale + 0.5);
		s_device_point origin(desc.m_pos, scale);
		if (!(pixels >= 1. && pixels <= 512.) || !origin.resolve(pixel_snap::nearest))
			return nullptr;

		pos = origin.packed();
		const auto font = fonts.get_or_create_font(desc.m_family, static_cast<DWRITE_FONT_WEIGHT>(desc.m_weight), DWRITE_FONT_STYLE_NORMAL, static_cast<int>(pixels));
		if (used)
			*used = font;
		return fonts.find_atlas(font);
	}

	// the one layout pass behind draw_text and measure_text. emit(glyph, pen_x, line_top) per drawn codepoint, relative to the text's pos
	template <typename t_offset = int, typename fn>
	vec2f layout_text(const s_font_atlas& atlas, std::string_view text, fn&& emit) {
		const float tab = 4.f * atlas.glyph(' ').advance;

		float pen_x = 0.f;
		float width = 0.f;
		t_offset line_top = 0;

		for (size_t i = 0; i < text.size();) {
			const uint32_t cp = detail::decode_utf8(text, i);

			if (cp == '\n') {
				width = (std::max)(width, pen_x);
				pen_x = 0.f;
				line_top += atlas.line_height;
			}
			else if (cp == '\t') {
				if (tab > 0.f)
					pen_x = (std::floor(pen_x / tab) + 1.f) * tab;
			}
			else if (cp != '\r') {
				const s_font_glyph_info& glyph = atlas.glyph(cp);
				emit(glyph, pen_x, line_top);
				pen_x += glyph.advance;
			}
		}

		return { (std::max)(width, pen_x), static_cast<float>(line_top + atlas.line_height) };
	}

	// emit(instance) per glyph with ink. pos is the snapped one of text_atlas
	template <typename fn>
	void make_text(s_shape_instance& instance, const s_font_atlas& atlas, std::string_view text, const s_text_desc& desc, s_pointf pos, fn&& emit) {
		instance.clr = { desc.m_color.m_r, desc.m_color.m_g, desc.m_color.m_b, desc.m_color.m_a };

		// long lines and runs of newlines can exceed integer pixel offsets
		layout_text<double>(atlas, text, [&](const s_font_glyph_info& glyph, float pen_x, double line_top) {
			if (glyph.w <= 0 || glyph.h <= 0)
				return;

			// the pen is nonnegative. all four edges are whole pixels, exact in a float within draw_limit
			const double x = pos.m_x + std::floor(static_cast<double>(pen_x) + 0.5) + glyph.bearing_x;
			const double y = line_top + pos.m_y + atlas.ascent + glyph.bearing_y;
			if (!(x >= -draw_limit && y >= -draw_limit && x + glyph.w <= draw_limit && y + glyph.h <= draw_limit))
				return;

			instance.pos = { static_cast<float>(x), static_cast<float>(y) };
			instance.size = { static_cast<float>(glyph.w), static_cast<float>(glyph.h) };
			instance.uv = { glyph.u0, glyph.v0, glyph.u1, glyph.v1 };
			emit(instance);
		});
	}

	// all that these can touch. the vertex shader grows a box by a pixel, then it turns
	s_rectf area_of(const s_shape_instance* shapes, uint32_t count) {
		if (!count)
			return {};

		constexpr double far_away = (std::numeric_limits<float>::max)();
		double left = far_away, top = far_away, right = -far_away, bottom = -far_away;
		for (uint32_t i = 0; i < count; ++i) {
			const auto& shape = shapes[i];
			double reach_x = std::abs(shape.size.x) / 2. + 1., reach_y = std::abs(shape.size.y) / 2. + 1.;
			if (shape.rotation != 0.f)
				reach_x = reach_y = std::hypot(reach_x, reach_y);
			const double x = shape.pos.x + shape.size.x / 2., y = shape.pos.y + shape.size.y / 2.;
			left = (std::min)(left, x - reach_x);
			top = (std::min)(top, y - reach_y);
			right = (std::max)(right, x + reach_x);
			bottom = (std::max)(bottom, y + reach_y);
		}
		return s_rectf::from_edges(static_cast<float>(left), static_cast<float>(top), static_cast<float>(right), static_cast<float>(bottom));
	}

	bool touches(const s_rectf& area, int32_t dx, int32_t dy, const s_rect& scissor) {
		return area.m_left + dx < scissor.right && area.m_right + dx > scissor.left && area.m_top + dy < scissor.bottom && area.m_bottom + dy > scissor.top;
	}

	bool offset_pixels(float offset, double scale, int32_t& out) {
		const double pixels = std::floor(offset * scale + 0.5);
		if (!(std::abs(pixels) <= draw_limit))
			return false;

		out = static_cast<int32_t>(pixels);
		return true;
	}

	// uv and params of the other shapes are no positions
	template <typename t_shape>
	void move_shapes(s_shape_instance* shapes, uint32_t count, t_shape type, float dx, float dy) {
		for (auto* shape = shapes; shape != shapes + count; ++shape) {
			shape->pos.x += dx;
			shape->pos.y += dy;
			if (type == t_shape::line) {
				shape->params = { shape->params.x + dx, shape->params.y + dy, shape->params.z + dx, shape->params.w + dy };
			} else if (type == t_shape::triangle) {
				shape->uv = { shape->uv.x + dx, shape->uv.y + dy, shape->uv.z + dx, shape->uv.w + dy };
				shape->params.x += dx;
				shape->params.y += dy;
			}
		}
	}

	template <typename t_shape>
	void fade_shapes(s_shape_instance* shapes, uint32_t count, t_shape type, float opacity) {
		// alpha is the low channel, see pack_color
		const auto fade = [opacity](float& packed) {
			const float high = std::floor(packed / 4096.f) * 4096.f;
			packed = high + std::floor((packed - high) * opacity + 0.5f);
		};
		for (auto* shape = shapes; shape != shapes + count; ++shape) {
			shape->clr.w *= opacity;
			if (type == t_shape::rounded_quad) {
				fade(shape->uv.w);
				if (shape->uv.x >= 0.f)
					fade(shape->uv.y);
			}
		}
	}

	template <typename t>
	void make_room(std::vector<t>& list, size_t count = 1) {
		if (list.capacity() - list.size() < count)
			list.reserve(std::max({ list.size() * 2, list.size() + count, size_t(8) }));
	}

	// a uniform change of units must not overflow the determinant or turn a good inverse into a singular one
	bool valid_transform(const s_affine2d& t, double& magnitude, double& det) noexcept {
		if (!std::isfinite(t.m_xx) || !std::isfinite(t.m_xy) || !std::isfinite(t.m_tx) ||
			!std::isfinite(t.m_yx) || !std::isfinite(t.m_yy) || !std::isfinite(t.m_ty))
			return false;
		magnitude = std::max({ std::abs(t.m_xx), std::abs(t.m_xy), std::abs(t.m_yx), std::abs(t.m_yy) });
		if (!magnitude)
			return false;
		det = (t.m_xx / magnitude) * (t.m_yy / magnitude) - (t.m_xy / magnitude) * (t.m_yx / magnitude);
		return std::abs(det) > 1e-6;
	}

	bool valid_transform(const s_affine2d& t) noexcept {
		double magnitude, det;
		return valid_transform(t, magnitude, det);
	}

	constexpr double path_limit = 2097152.;

	bool clockwise(s_pointf a, s_pointf b, s_pointf c) noexcept {
		// anchor at the horizontal edge so even the narrow end of a trapezoid retains its width
		if (b.m_y == c.m_y)
			return (double(c.m_x) - b.m_x) * (double(a.m_y) - b.m_y) > 0.;
		const double left = (double(b.m_x) - a.m_x) * (double(c.m_y) - a.m_y);
		const double right = (double(b.m_y) - a.m_y) * (double(c.m_x) - a.m_x);
		if (std::abs(left - right) > 1.e-15 * (std::abs(left) + std::abs(right)))
			return left > right;

		// float products are exact in double. retain each addition's roundoff when the determinant cancels
		double parts[6];
		size_t count = 0;
		for (double term : { double(a.m_x) * b.m_y, double(b.m_x) * c.m_y, double(c.m_x) * a.m_y,
			-double(a.m_y) * b.m_x, -double(b.m_y) * c.m_x, -double(c.m_y) * a.m_x }) {
			size_t out = 0;
			for (size_t i = 0; i < count; ++i) {
				const double sum = term + parts[i];
				const double delta = sum - term;
				const double error = (term - (sum - delta)) + (parts[i] - delta);
				if (error != 0.)
					parts[out++] = error;
				term = sum;
			}
			if (term != 0.)
				parts[out++] = term;
			count = out;
		}
		return count && parts[count - 1] > 0.;
	}

	bool valid_path(const s_path_mesh& mesh) {
		const auto& v = mesh.m_vertices;
		const auto& indices = mesh.m_indices;
		if (v.size() < 3 || v.size() > s_path_mesh::max_vertices || indices.empty() ||
			indices.size() > s_path_mesh::max_indices || indices.size() % 3)
			return false;

		auto low = v.front(), high = low;
		for (const auto point : v) {
			if (!(std::abs(point.m_x) <= path_limit && std::abs(point.m_y) <= path_limit))
				return false;
			low.m_x = (std::min)(low.m_x, point.m_x);
			low.m_y = (std::min)(low.m_y, point.m_y);
			high.m_x = (std::max)(high.m_x, point.m_x);
			high.m_y = (std::max)(high.m_y, point.m_y);
		}
		const auto& bounds = mesh.m_bounds;
		if (bounds.m_left != low.m_x || bounds.m_top != low.m_y || bounds.m_right != high.m_x || bounds.m_bottom != high.m_y)
			return false;

		for (size_t i = 0; i < indices.size(); i += 3) {
			const auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
			if (a >= v.size() || b >= v.size() || c >= v.size() || !clockwise(v[a], v[b], v[c]))
				return false;
		}
		return true;
	}

	bool transform_path(const s_path_mesh& mesh, double scale, const s_affine2d* local, bool reverse, std::vector<s_pointf>& points) {
		points.clear();
		make_room(points, mesh.m_vertices.size());
		for (const auto point : mesh.m_vertices) {
			const s_device_point device(point, scale, local);
			if (!(std::abs(device.m_x) <= path_limit && std::abs(device.m_y) <= path_limit))
				return false;
			points.push_back(device.packed());
		}
		// reject a collapse or a change of winding from narrowing to float
		const auto& indices = mesh.m_indices;
		for (size_t i = 0; i < indices.size(); i += 3) {
			if (!clockwise(points[indices[i]], points[indices[i + (reverse ? 2 : 1)]], points[indices[i + (reverse ? 1 : 2)]]))
				return false;
		}
		return true;
	}

	bool joins_path(const s_draw_list& list, const s_draw_cmd& last, const s_rect& scissor, size_t first, const s_shape_instance& paint) {
		if (!last.index_count || last.scissor != scissor || size_t(last.first_index) + last.index_count != first)
			return false;
		const auto& color = list.instances[last.first_instance].clr;
		return color.x == paint.clr.x && color.y == paint.clr.y && color.z == paint.clr.z && color.w == paint.clr.w;
	}

	// a joined path needs one paint, not an unused instance that backends would count as dropped
	void compact_paints(std::vector<s_shape_instance>& instances, std::vector<s_draw_cmd>& cmds, std::vector<uint32_t>& removed) {
		std::sort(removed.begin(), removed.end());
		for (auto& cmd : cmds) {
			const auto before = std::lower_bound(removed.begin(), removed.end(), cmd.first_instance);
			cmd.first_instance -= static_cast<uint32_t>(before - removed.begin());
		}
		size_t out = removed.front();
		for (size_t i = 0; i < removed.size(); ++i) {
			const size_t end = i + 1 < removed.size() ? removed[i + 1] : instances.size();
			for (size_t j = size_t(removed[i]) + 1; j < end; ++j)
				instances[out++] = instances[j];
		}
		instances.resize(out);
	}
}

s_affine2d s_affine2d::rotation(double radians, s_pointf pivot) noexcept {
	if (!std::isfinite(radians))
		return { radians };
	const double c = std::cos(radians), s = std::sin(radians);
	return { c, -s, (1. - c) * pivot.m_x + s * pivot.m_y, s, c, (1. - c) * pivot.m_y - s * pivot.m_x };
}

bool s_affine2d::map(s_pointf point, s_pointf& out) const noexcept {
	if (!valid_transform(*this))
		return false;
	double x = point.m_x, y = point.m_y;
	apply_transform(*this, x, y);
	return store_point(x, y, out);
}

bool s_affine2d::compose(const s_affine2d& child, s_affine2d& out) const noexcept {
	if (!valid_transform(*this) || !valid_transform(child))
		return false;
	s_affine2d product{
		m_xx * child.m_xx + m_xy * child.m_yx, m_xx * child.m_xy + m_xy * child.m_yy, child.m_tx,
		m_yx * child.m_xx + m_yy * child.m_yx, m_yx * child.m_xy + m_yy * child.m_yy, child.m_ty
	};
	apply_transform(*this, product.m_tx, product.m_ty);
	if (!valid_transform(product))
		return false;
	out = product;
	return true;
}

bool s_affine2d::inverse(s_affine2d& out) const noexcept {
	double magnitude, det;
	if (!valid_transform(*this, magnitude, det))
		return false;
	const double factor = (1. / det) / magnitude;
	s_affine2d result{
		(m_yy / magnitude) * factor, (-m_xy / magnitude) * factor, 0.,
		(-m_yx / magnitude) * factor, (m_xx / magnitude) * factor, 0.
	};
	result.m_tx = -(result.m_xx * m_tx + result.m_xy * m_ty);
	result.m_ty = -(result.m_yx * m_tx + result.m_yy * m_ty);
	if (!valid_transform(result))
		return false;
	out = result;
	return true;
}

s_rectf s_rectf::from_extent(s_pointf origin, s_pointf extent) noexcept {
	if (!std::isfinite(origin.m_x) || !std::isfinite(origin.m_y) || !std::isfinite(extent.m_x) || !std::isfinite(extent.m_y))
		return {};

	const double right = static_cast<double>(origin.m_x) + extent.m_x;
	const double bottom = static_cast<double>(origin.m_y) + extent.m_y;
	constexpr double limit = (std::numeric_limits<float>::max)();
	if (!(std::abs(right) <= limit && std::abs(bottom) <= limit))
		return {};

	return from_edges(origin.m_x, origin.m_y, static_cast<float>(right), static_cast<float>(bottom));
}

bool s_rectf::empty() const noexcept {
	return !(m_left < m_right && m_top < m_bottom && std::isfinite(m_left) && std::isfinite(m_top) &&
		std::isfinite(m_right) && std::isfinite(m_bottom));
}

c_renderer::c_renderer(std::unique_ptr<c_backend> backend)
	: c_renderer(std::move(backend), window.get(), fgui::input, {}) {}

c_renderer::c_renderer(std::unique_ptr<c_backend> backend, c_window& target, c_input& source, s_context_config config)
	: c_renderer(std::move(backend), &target, source, config) {}

c_renderer::c_renderer(std::unique_ptr<c_backend> backend, c_window* target, c_input& source, s_context_config config)
	: m_window(target), m_input(source), m_backend(std::move(backend)) {
	if (!m_backend)
		throw std::invalid_argument("Renderer needs a backend");

	try {
		m_resources = std::make_unique<c_resources>(config);
		m_fonts = std::make_unique<c_fonts>();
		// a frame can queue every native slot even with a smaller logical capacity
		m_released_textures.reserve(texture_capacity);
		m_pacer = std::make_shared<c_frame_pacer>(target ? target->handle : nullptr, target && target->m_owns_window);
		if (target)
			target->attach_pacer(m_pacer);
	} catch (...) {
		m_backend->shutdown();
		throw;
	}
}

c_renderer::~c_renderer() {
	if (m_backend && m_backend->process_exiting()) {
		// the loader lock is held and other threads are gone, their native objects are left to the os
		(void)m_fonts.release();
		(void)m_backend.release();
		c_frame_pacer::leave_to_os();
		return;
	}

	if (m_backend)
		m_backend->shutdown();
}

// throws, fgui::initialize reports it
void c_renderer::initialize() {
	m_fonts->initialize(m_backend.get(), *m_resources);

	update_target_rect();
}

c_window* c_renderer::target_window() const noexcept {
	return m_backend->window_gone() ? nullptr : m_window;
}

void c_renderer::update_target_rect() {
	const auto width = m_backend->get_width();
	const auto height = m_backend->get_height();
	m_target_rect = { 0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height) };

	// attached windows don't receive WM_SIZE here
	c_window* const target = target_window();
	if (target && !target->m_owns_window && width && height && (target->width != width || target->height != height))
		target->set_size(width, height);
}

void c_renderer::release_resources() {
	const s_call_mark mark(m_pacer->use());
	m_backend->release_resources();
}

void c_renderer::create_resources() {
	const s_call_mark mark(m_pacer->use());
	const c_window* const target = target_window();
	m_backend->resize(target ? target->width : 0, target ? target->height : 0);
}

int c_renderer::get_fps() const {
	return m_fps;
}

bool c_renderer::is_valid(image_handle img) const noexcept {
	return m_resources->resolve(img) != 0;
}

bool c_renderer::is_valid(font_handle font) const noexcept {
	return m_resources->resolve(font) != 0;
}

bool c_renderer::is_valid(target_handle target) const noexcept {
	return m_resources->resolve(target) != 0;
}

s_resource_stats c_renderer::get_resource_stats() const noexcept {
	return m_resources->stats(static_cast<uint32_t>(m_released_textures.size()));
}

bool c_renderer::set_dpi_scale(float scale) noexcept {
	if (!valid_scale(scale))
		return false;

	m_requested_scale = scale;
	return true;
}

void c_renderer::use_window_dpi() noexcept {
	m_requested_scale = 0.f;
}

float c_renderer::dpi_scale() const noexcept {
	return m_dpi_scale;
}

s_pointf c_renderer::target_size() const noexcept {
	return { m_target_rect.right / m_dpi_scale, m_target_rect.bottom / m_dpi_scale };
}

bool c_renderer::map_client(s_pointf client, const s_rect* clip, double& x, double& y) const noexcept {
	x = client.m_x;
	y = client.m_y;
	// attached windows cache the target dimensions, not necessarily the client size
	RECT rect{};
	const c_window* const target = target_window();
	if (target && target->handle && !m_target_rect.empty() && GetClientRect(target->handle, &rect) && rect.right > 0 && rect.bottom > 0) {
		x = x * m_target_rect.right / rect.right;
		y = y * m_target_rect.bottom / rect.bottom;
	}

	if (clip && !(x >= clip->left && x < clip->right && y >= clip->top && y < clip->bottom))
		return false;
	x /= m_dpi_scale;
	y /= m_dpi_scale;
	return std::isfinite(x) && std::isfinite(y);
}

s_pointf c_renderer::client_to_logical(s_pointf client) const noexcept {
	double x, y;
	s_pointf point;
	if (!map_client(client, nullptr, x, y) || !store_point(x, y, point))
		return {};
	return point;
}

bool c_renderer::client_to_local(s_pointf client, s_pointf& out) const noexcept {
	if (!local_frame())
		return false;
	const auto& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	double x, y;
	if (!map_client(client, &scissor, x, y))
		return false;
	if (m_transforms.size() > local_root())
		apply_transform(m_transforms.back().m_inverse, x, y);
	return store_point(x, y, out);
}

s_pointf c_renderer::logical_mouse_position() const noexcept {
	const auto& pos = m_input.state().mouse_pos;
	return client_to_logical({ static_cast<float>(pos.x), static_cast<float>(pos.y) });
}

c_input& c_renderer::input() const noexcept {
	return m_input;
}

void c_renderer::set_frame_stats(bool enabled) {
	m_backend->m_stats_enabled = enabled;
}

bool c_renderer::get_frame_stats(s_frame_stats& out) const {
	if (!m_backend->m_last_stats.m_frame_id)
		return false;

	out = m_backend->m_last_stats;
	return true;
}

void c_backend::begin_stats() noexcept {
	++m_stats_frame_id;
	m_stats_active = m_stats_enabled;
	if (!m_stats_active) {
		m_last_stats.m_frame_id = 0;
		return;
	}

	m_stats_start = std::chrono::steady_clock::now();
	m_stats = {};
	m_stats.m_frame_id = m_stats_frame_id;
	m_stats.m_gpu_missing = m_last_stats.m_gpu_missing;
}

void c_backend::begin_record_stats() noexcept {
	if (m_stats_active)
		m_phase_start = std::chrono::steady_clock::now();
}

void c_backend::end_record_stats(const s_draw_list& list, const s_draw_list& producer) noexcept {
	if (!m_stats_active)
		return;

	const auto now = std::chrono::steady_clock::now();
	m_stats.m_record_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_phase_start).count();
	m_phase_start = now;
	const auto commands = [](const s_draw_list& draws) {
		return std::count_if(draws.cmds.begin(), draws.cmds.end(), [](const s_draw_cmd& cmd) { return cmd.instance_count != 0; });
	};
	const auto capacity = [](const s_draw_list& draws) {
		return draws.instances.capacity() * sizeof(s_shape_instance) + draws.cmds.capacity() * sizeof(s_draw_cmd) +
			draws.vertices.capacity() * sizeof(s_pointf) + draws.indices.capacity() * sizeof(uint32_t);
	};
	m_stats.m_instances = list.instances.size() + producer.instances.size();
	m_stats.m_commands = commands(list) + commands(producer);
	m_stats.m_draw_list_capacity_bytes = capacity(list) + capacity(producer);
}

void c_backend::end_submit_stats() noexcept {
	if (!m_stats_active)
		return;

	const auto now = std::chrono::steady_clock::now();
	m_stats.m_submit_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_phase_start).count();
	m_phase_start = now;
}

void c_backend::end_stats(bool abandoned) noexcept {
	if (!m_stats_active)
		return;

	const auto now = std::chrono::steady_clock::now();
	m_stats.m_end_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_phase_start).count();
	m_stats.m_cpu_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_stats_start).count();
	// an exception after execute can precede the backend's stats update
	m_stats.m_submitted = m_stats.m_submitted || m_frame_result.m_issued;
	m_stats.m_abandoned = abandoned;
	m_stats.m_skipped = !abandoned && !m_stats.m_submitted;
	m_last_stats = m_stats;
	m_stats_active = false;
}

void c_backend::resize_fits() noexcept {
	if (m_resize_retry.failing()) {
		constexpr const char* message = "[flashgui] The swapchain has the size of its window again\n";
		OutputDebugStringA(message);
		std::cerr << message;
	}
	m_resize_retry.done();
}

void c_renderer::wait_for_gpu() {
	m_backend->wait_for_gpu();
}

void c_renderer::begin_frame() {
	const s_call_mark mark(m_pacer->use(), &m_frame_open);
	const auto waits = m_backend->share_waits();

	// backend begin discards any unfinished recording after the cpu drain
	if (m_frame_open)
		finish_frame(drain::forgotten);

	m_backend->begin_stats();
	try {
		const c_window* const target = target_window();
		m_dpi_scale = m_requested_scale != 0.f ? m_requested_scale : window_scale(target ? target->handle : nullptr);
		m_input.begin_frame();
	} catch (...) {
		// backend begin won't get to discard the previous recording
		const auto& previous = m_backend->frame_result();
		if (!previous.m_issued && previous.m_recording == frame_recording::recording)
			m_backend->abandon_frame();
		throw;
	}

	auto now = std::chrono::steady_clock::now();

	++m_frame_count;

	if (now - m_last_fps_update >= std::chrono::seconds(1)) {
		m_fps = static_cast<int>(m_frame_count);
		m_frame_count = 0;
		m_last_fps_update = now;
	}

	const auto waited = m_pacer->begin(now);
	if (m_backend->m_stats_active) {
		m_backend->m_stats.m_pace_wait_ns = waited.m_ns;
		m_backend->m_stats.m_pace = waited.m_pace;
	}

	// latch WM_SIZE before begin_frame so a later message cannot change which frame is skipped. cleared before the backend reads
	// the size: one that another thread writes meanwhile is handled next frame
	c_window* const target = target_window();
	m_skip_frame = m_resize_frame = target && target->needs_resize();
	if (m_skip_frame)
		target->resize_complete();
	if (target)
		target->publish_state(m_pacer->covered());

	// a program that drops its minimized frames never comes to the wait in end_frame
	m_backend->m_paced = std::exchange(m_ended, false) && m_pacer->pacing().m_minimized_fps != 0.f;
	m_backend->m_window_resized = m_skip_frame;
	m_backend->begin_frame();
	m_backend->m_window_resized = false;

	if (m_skip_frame)
		m_backend->abandon_frame();
	m_skip_frame = m_skip_frame || m_backend->stopped();

	update_target_rect();
	m_clip_stack.clear();
	m_transforms.clear();
	m_layers.clear();
	m_scope_started = false;
	m_frame_open = true;
	m_backend->begin_record_stats();
}

//TODO: optimize by multithreading upload and draw calls, optimize draws as well
void c_renderer::end_frame() {
	const s_call_mark mark(m_pacer->use(), &m_frame_open);
	if (m_target_open) {
		finish_frame(drain::abandoned);
		throw std::logic_error("A managed target is still open at frame end");
	}
	const bool open = m_frame_open;
	finish_frame(drain::ended);
	if (!open)
		return;

	// the program reads its messages next, so what it waits here does not make the input older
	const auto mode = m_backend->mode();
	const auto& result = m_backend->frame_result();
	const bool presents = mode == render_mode::standalone || mode == render_mode::caller_window;
	s_frame_end frame;
	frame.m_stopped = m_backend->stopped() || m_backend->is_device_lost();
	frame.m_retry = m_resize_frame;
	frame.m_occluded = result.m_present_hr == DXGI_STATUS_OCCLUDED;
	frame.m_failed = presents && result.m_present != frame_present::presented && result.m_present != frame_present::other_status;
	if (presents && m_backend->resize_failing())
		frame.m_next_try = std::chrono::milliseconds(m_backend->m_resize_retry.left(GetTickCount64()));
	frame.m_may_wait = presents;
	m_ended = true;
	m_pacer->end(frame);
}

void c_renderer::abandon_frame() {
	const s_call_mark mark(m_pacer->use(), &m_frame_open);
	finish_frame(drain::abandoned);
}

void c_renderer::finish_frame(drain action) {
	if (!m_frame_open)
		return;

	const auto waits = m_backend->share_waits();
	if (m_drain == drain::none) {
		const auto& result = m_backend->frame_result();
		if (result.m_issued)
			action = drain::ended;
		else {
			if (action == drain::ended)
				merge_layers();
			m_backend->end_record_stats(m_draw_list, m_producer);
			if (action == drain::abandoned)
				m_backend->abandon_frame();
			else if (action == drain::ended && !m_skip_frame && !m_backend->stopped()) {
				if (m_target_texture)
					m_backend->submit_target(m_target_texture, m_producer, m_draw_list);
				else
					m_backend->submit(m_draw_list);
				m_backend->end_submit_stats();
				m_backend->end_frame();
			}
		}
		if (m_target_texture) {
			if (m_target_open)
				swap_target();
			m_producer.clear();
			m_target_texture = 0;
		}
		m_draw_list.clear();
		m_layer_runs.clear();
		m_transforms.clear();
		m_drain = action;
	} else if (m_drain == drain::forgotten && action != drain::forgotten) {
		// the interrupted begin never reached the backend's implicit discard
		m_backend->abandon_frame();
		m_drain = drain::abandoned;
	}

	destroy_released_textures();
	m_frame_open = false;
	m_input.end_frame();
	m_backend->end_stats(m_drain != drain::ended);
	m_drain = drain::none;
}

bool c_renderer::set_frame_pacing(const s_frame_pacing& pacing) noexcept {
	return m_pacer->set_pacing(pacing);
}

const s_frame_pacing& c_renderer::frame_pacing() const noexcept {
	return m_pacer->pacing();
}

void c_renderer::redraw_after(float seconds) noexcept {
	m_pacer->redraw_after(seconds);
}

float c_renderer::time_to_next_frame() const noexcept {
	return m_pacer->time_left();
}

void c_renderer::wake() noexcept {
	m_pacer->wake();
}

void c_renderer::release_texture(texture_handle texture) {
	if (!texture)
		return;

	// this frame's draw list may still reference it, and a mid-frame load must not get its slot
	if (m_frame_open)
		m_released_textures.push_back(texture);
	else
		m_backend->destroy_texture(texture);
}

void c_renderer::destroy_released_textures() {
	auto next = m_released_textures.begin();
	try {
		for (; next != m_released_textures.end(); ++next)
			m_backend->destroy_texture(*next);
	} catch (...) {
		// completed slots can be reused before the caller retries cleanup
		m_released_textures.erase(m_released_textures.begin(), next);
		m_skip_frame = true;
		throw;
	}
	m_released_textures.clear();
}

void c_renderer::post_present() {
	m_backend->post_present();
}

void c_renderer::push_instance(const s_shape_instance& instance, texture_handle texture) {
	const s_rect& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();

	// fully clipped, it would only add a draw with an empty scissor
	if (!m_frame_open || scissor.empty())
		return;

	m_draw_list.push(instance, texture, scissor);
}

font_handle c_renderer::get_font(std::wstring_view family, int size_px, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style) {
	return m_fonts->get_or_create_font(family, weight, style, size_px);
}

void c_renderer::unload_font(font_handle font) {
	release_texture(m_fonts->unload_font(font));
}

void c_renderer::push_clip_rect(vec2i pos, vec2i size) {
	if (!m_frame_open)
		return;

	const s_rect rect{ pos.x, pos.y, pos.x + size.x, pos.y + size.y };
	const s_rect& parent = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();

	m_clip_stack.push_back(rect.intersect(parent));
	m_scope_started = true;
}

void c_renderer::push_clip_rect_f(s_rectf bounds) {
	if (!m_frame_open || m_skip_frame || m_target_rect.empty())
		return;

	const s_rect& parent = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	if (parent.empty() || bounds.empty()) {
		m_clip_stack.push_back({});
		m_scope_started = true;
		return;
	}

	const s_rect rect{
		clip_edge(bounds.m_left, m_dpi_scale, m_target_rect.right), clip_edge(bounds.m_top, m_dpi_scale, m_target_rect.bottom),
		clip_edge(bounds.m_right, m_dpi_scale, m_target_rect.right), clip_edge(bounds.m_bottom, m_dpi_scale, m_target_rect.bottom)
	};
	m_clip_stack.push_back(rect.intersect(parent));
	m_scope_started = true;
}

void c_renderer::pop_clip_rect() {
	const size_t kept = m_layers.empty() ? 0 : m_layers.back().m_clips + 1;
	if (m_frame_open && m_clip_stack.size() > kept)
		m_clip_stack.pop_back();
}

bool c_renderer::local_frame() const noexcept {
	return m_frame_open && !m_skip_frame && !m_target_rect.empty() && !m_backend->stopped();
}

size_t c_renderer::local_root() const noexcept {
	return m_layers.empty() ? 0 : m_layers.back().m_transforms;
}

bool c_renderer::push_local_transform(const s_affine2d& child) {
	if (!local_frame())
		return false;
	s_transform next{ child, {} };
	if (m_transforms.size() > local_root() && !m_transforms.back().m_forward.compose(child, next.m_forward))
		return false;
	if (!next.m_forward.inverse(next.m_inverse))
		return false;
	make_room(m_transforms);
	m_transforms.push_back(next);
	m_scope_started = true;
	return true;
}

void c_renderer::pop_local_transform() noexcept {
	if (local_frame() && m_transforms.size() > local_root())
		m_transforms.pop_back();
}

// an empty command: the next draw joins it or starts its own, never one of the run before
void c_renderer::start_run(uint32_t order) {
	auto& cmds = m_draw_list.cmds;
	make_room(cmds);
	make_room(m_layer_runs);
	m_layer_runs.push_back({ static_cast<uint32_t>(cmds.size()), 0, order });
	cmds.push_back({ 0, m_target_rect, static_cast<uint32_t>(m_draw_list.instances.size()), 0 });
}

void c_renderer::begin_layer(uint32_t order) {
	if (!m_frame_open || m_skip_frame)
		return;

	make_room(m_clip_stack);
	make_room(m_layers);
	start_run(order);
	m_layers.push_back({ order, m_clip_stack.size(), m_transforms.size() });
	m_clip_stack.push_back(m_target_rect);
	m_scope_started = true;
}

void c_renderer::end_layer() {
	if (!m_frame_open || m_skip_frame || m_layers.empty())
		return;

	start_run(m_layers.size() > 1 ? m_layers[m_layers.size() - 2].m_order : 0);
	m_clip_stack.resize(m_layers.back().m_clips);
	m_transforms.resize(local_root());
	m_layers.pop_back();
}

void c_renderer::merge_layers() {
	if (m_layer_runs.empty())
		return;

	auto& cmds = m_draw_list.cmds;
	m_merged_cmds.clear();
	m_joined_paths.clear();
	m_joined_paths.reserve((std::min)(cmds.size(), m_draw_list.indices.size() / 3));
	m_merged_cmds.reserve(cmds.size() + 1); // nothing below allocates

	for (size_t i = 0; i < m_layer_runs.size(); ++i)
		m_layer_runs[i].m_end = i + 1 < m_layer_runs.size() ? m_layer_runs[i + 1].m_first : static_cast<uint32_t>(cmds.size());
	m_merged_cmds.assign(cmds.begin(), cmds.begin() + m_layer_runs.front().m_first);
	std::sort(m_layer_runs.begin(), m_layer_runs.end(), [](const s_layer_run& a, const s_layer_run& b) {
		return a.m_order != b.m_order ? a.m_order < b.m_order : a.m_first < b.m_first;
	});

	for (const auto& run : m_layer_runs) {
		for (uint32_t i = run.m_first; i < run.m_end; ++i) {
			const auto& cmd = cmds[i];
			if (!cmd.instance_count)
				continue;

			if (!m_merged_cmds.empty()) {
				auto& last = m_merged_cmds.back();
				if (cmd.index_count) {
					if (joins_path(m_draw_list, last, cmd.scissor, cmd.first_index, m_draw_list.instances[cmd.first_instance])) {
						last.index_count += cmd.index_count;
						m_joined_paths.push_back(cmd.first_instance);
						continue;
					}
				} else if (!last.index_count && last.scissor == cmd.scissor && last.first_instance + last.instance_count == cmd.first_instance &&
					(!last.texture || !cmd.texture || last.texture == cmd.texture)) {
					last.texture = last.texture ? last.texture : cmd.texture;
					last.instance_count += cmd.instance_count;
					continue;
				}
			}
			m_merged_cmds.push_back(cmd);
		}
	}

	if (!m_joined_paths.empty())
		compact_paints(m_draw_list.instances, m_merged_cmds, m_joined_paths);

	// push counts on a last command that ends where the stream ends
	const auto end = static_cast<uint32_t>(m_draw_list.instances.size());
	const bool moved = !m_merged_cmds.empty() && m_merged_cmds.back().first_instance + m_merged_cmds.back().instance_count != end;
	m_layer_runs.clear();
	if (!m_layers.empty())
		m_layer_runs.push_back({ static_cast<uint32_t>(m_merged_cmds.size()), 0, m_layers.back().m_order }); // still open
	if (moved || !m_layers.empty())
		m_merged_cmds.push_back({ 0, m_target_rect, end, 0 });
	cmds.swap(m_merged_cmds);
}

std::vector<std::wstring> c_renderer::get_font_families() const {
	return m_fonts->enumerate_families();
}

void c_renderer::draw_quad(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float rotation) {
	if (m_skip_frame)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, rotation, 0.f, shape_type::quad));
}

void c_renderer::draw_line(vec2i start, vec2i end, DirectX::XMFLOAT4 clr, float width) {
	if (m_skip_frame || width <= 0.f)
		return;

	const float centre = (std::lround(width) & 1) ? 0.5f : 0.f;
	const DirectX::XMFLOAT4 endpoints(start.x + centre, start.y + centre, end.x + centre, end.y + centre);

	// the segment's box grown by the cap radius and a pixel for anti-aliasing, the pixel shader measures against the endpoints
	const float reach = 0.5f * (std::max)(width, 1.f) + 1.f;
	const vec2i min_corner(static_cast<int>(std::floor((std::min)(endpoints.x, endpoints.z) - reach)),
		static_cast<int>(std::floor((std::min)(endpoints.y, endpoints.w) - reach)));
	const vec2i max_corner(static_cast<int>(std::ceil((std::max)(endpoints.x, endpoints.z) + reach)),
		static_cast<int>(std::ceil((std::max)(endpoints.y, endpoints.w) + reach)));

	push_instance(s_shape_instance(min_corner, max_corner - min_corner, clr, 0.f, width, shape_type::line, { 0.f, 0.f, 1.f, 1.f }, endpoints));
}

void c_renderer::draw_quad_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float width, float rotation) {
	if (m_skip_frame || width <= 0.f)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, rotation, width, shape_type::quad_outline));
}

void c_renderer::draw_circle(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle) {
	if (m_skip_frame)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, angle, 0.f, shape_type::circle));
}

void c_renderer::draw_circle_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle, float width) {
	if (m_skip_frame || width <= 0.f)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, angle, width, shape_type::circle_outline));
}

void c_renderer::draw_text(std::string_view text, vec2i pos, const wchar_t* font_family, int px_size, DirectX::XMFLOAT4 clr, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style) {
	if (!m_frame_open || m_skip_frame || !font_family)
		return;
	draw_text(text, pos, get_font(font_family, px_size, weight, style), clr);
}

void c_renderer::draw_text(std::string_view text, vec2i pos, font_handle font, DirectX::XMFLOAT4 clr) {
	if (!m_frame_open || m_skip_frame)
		return;

	// unknown or failed font
	const s_font_atlas* atlas = m_fonts->find_atlas(font);
	if (!atlas)
		return;

	const int baseline = pos.y + atlas->ascent;

	layout_text(*atlas, text, [&](const s_font_glyph_info& glyph, float pen_x, int line_top) {
		if (glyph.w == 0)
			return;

		// whole pixels, so the point sampled atlas maps texel to pixel
		const vec2i ink(pos.x + static_cast<int>(std::lround(pen_x)) + glyph.bearing_x, baseline + line_top + glyph.bearing_y);

		push_instance(s_shape_instance(ink, vec2i(glyph.w, glyph.h), clr, 0.f, 0.f, shape_type::text_quad,
			DirectX::XMFLOAT4(glyph.u0, glyph.v0, glyph.u1, glyph.v1)), atlas->texture);
	});
}

void c_renderer::draw_triangle(vec2i p1, vec2i p2, vec2i p3, DirectX::XMFLOAT4 clr) {
	if (m_skip_frame)
		return;

	// bounding box plus a pixel for anti-aliasing, the pixel shader tests against the vertices
	const vec2i min_corner(std::min({ p1.x, p2.x, p3.x }) - 1, std::min({ p1.y, p2.y, p3.y }) - 1);
	const vec2i max_corner(std::max({ p1.x, p2.x, p3.x }) + 1, std::max({ p1.y, p2.y, p3.y }) + 1);

	push_instance(s_shape_instance(
		min_corner, max_corner - min_corner, clr,
		0.f, 0.f,
		shape_type::triangle,
		DirectX::XMFLOAT4(
			static_cast<float>(p1.x), static_cast<float>(p1.y),
			static_cast<float>(p2.x), static_cast<float>(p2.y)
		),
		DirectX::XMFLOAT4(static_cast<float>(p3.x), static_cast<float>(p3.y), 0.f, 0.f)
	));
}

void c_renderer::record_box(shape_type type, s_rectf bounds, const s_color& color, pixel_snap snap, float width, float rotation) {
	if (!m_frame_open || m_skip_frame)
		return;

	s_shape_instance instance{};
	instance.shape_type = type;
	if (make_box(instance, type, bounds, color, snap, width, rotation, m_dpi_scale))
		push_instance(instance);
}

void c_renderer::draw_quad_desc(const s_fill_desc& desc) {
	record_box(quad, desc.m_bounds, desc.m_color, desc.m_snap, 0.f, desc.m_rotation_radians);
}

void c_renderer::draw_circle_desc(const s_fill_desc& desc) {
	record_box(circle, desc.m_bounds, desc.m_color, desc.m_snap, 0.f, desc.m_rotation_radians);
}

void c_renderer::draw_quad_outline_desc(const s_outline_desc& desc) {
	record_box(quad_outline, desc.m_bounds, desc.m_color, desc.m_snap, desc.m_width, desc.m_rotation_radians);
}

void c_renderer::draw_circle_outline_desc(const s_outline_desc& desc) {
	record_box(circle_outline, desc.m_bounds, desc.m_color, desc.m_snap, desc.m_width, desc.m_rotation_radians);
}

void c_renderer::draw_rounded_quad_desc(const s_rounded_quad_desc& desc) {
	if (!m_frame_open || m_skip_frame)
		return;

	s_shape_instance instance{};
	instance.shape_type = rounded_quad;
	if (make_rounded_quad(instance, desc, m_dpi_scale))
		push_instance(instance);
}

void c_renderer::draw_line_desc(const s_line_desc& desc) {
	if (!m_frame_open || m_skip_frame)
		return;

	s_shape_instance instance{};
	instance.shape_type = line;
	if (make_line(instance, desc, m_dpi_scale))
		push_instance(instance);
}

void c_renderer::draw_local_triangle_desc(const s_triangle_desc& desc) {
	if (!local_frame())
		return;

	const auto* local = m_transforms.size() > local_root() ? &m_transforms.back().m_forward : nullptr;
	s_shape_instance instance{};
	instance.shape_type = triangle;
	if (make_triangle(instance, desc, m_dpi_scale, local))
		push_instance(instance);
}

void c_renderer::draw_triangle_desc(const s_triangle_desc& desc) {
	if (!m_frame_open || m_skip_frame)
		return;

	s_shape_instance instance{};
	instance.shape_type = triangle;
	if (make_triangle(instance, desc, m_dpi_scale))
		push_instance(instance);
}

bool c_renderer::draw_path(const s_path_mesh& mesh, const s_color& color) {
	return record_path(mesh, color, 1., nullptr);
}

bool c_renderer::draw_local_path(const s_path_mesh& mesh, const s_color& color) {
	const auto* local = m_transforms.size() > local_root() ? &m_transforms.back().m_forward : nullptr;
	return record_path(mesh, color, m_dpi_scale, local);
}

bool c_renderer::record_path(const s_path_mesh& mesh, const s_color& color, double scale, const s_affine2d* local) {
	const auto& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	s_shape_instance paint;
	if (!local_frame() || scissor.empty())
		return false;
	if (m_backend->mode() != render_mode::none &&
		(m_backend->is_device_lost() || m_backend->frame_result().m_recording != frame_recording::recording))
		return false;
	if (!set_paint(paint, color, pixel_snap::none) || !valid_path(mesh))
		return false;
	paint.shape_type = indexed_path;
	paint.size = { 1.f, 1.f };

	auto& list = m_draw_list;
	auto& cmds = list.cmds;
	const bool join = !cmds.empty() && joins_path(list, cmds.back(), scissor, list.indices.size(), paint);
	const bool marker = !cmds.empty() && !cmds.back().instance_count;
	const size_t bytes = mesh.m_vertices.size() * sizeof(s_pointf) + mesh.m_indices.size() * sizeof(uint32_t) + (join ? 0 : sizeof(paint));
	if (list.upload_bytes() > UINT32_MAX - bytes)
		return false;

	double magnitude, det = 1.;
	if (local && !valid_transform(*local, magnitude, det))
		return false;
	const bool reverse = det < 0., transform = local || scale != 1.;
	try {
		if (transform && !transform_path(mesh, scale, local, reverse, m_path_points))
			return false;
		make_room(list.vertices, mesh.m_vertices.size());
		make_room(list.indices, mesh.m_indices.size());
		if (!join) {
			make_room(list.instances);
			if (!marker)
				make_room(cmds);
		}
	} catch (const std::bad_alloc&) {
		return false;
	}

	const auto base = static_cast<uint32_t>(list.vertices.size());
	const auto first = static_cast<uint32_t>(list.indices.size());
	const auto& points = transform ? m_path_points : mesh.m_vertices;
	list.vertices.insert(list.vertices.end(), points.begin(), points.end());
	const auto& indices = mesh.m_indices;
	for (size_t i = 0; i < indices.size(); i += 3) {
		list.indices.push_back(base + indices[i]);
		list.indices.push_back(base + indices[i + (reverse ? 2 : 1)]);
		list.indices.push_back(base + indices[i + (reverse ? 1 : 2)]);
	}
	const auto count = static_cast<uint32_t>(indices.size());
	if (join) {
		cmds.back().index_count += count;
	} else {
		const s_draw_cmd cmd{ 0, scissor, static_cast<uint32_t>(list.instances.size()), 1, first, count };
		list.instances.push_back(paint);
		if (marker)
			cmds.back() = cmd;
		else
			cmds.push_back(cmd);
	}
	return true;
}

void c_renderer::draw_image_desc(const s_image_desc& desc) {
	if (!m_frame_open || m_skip_frame)
		return;

	const auto texture = m_resources->resolve(desc.m_image);
	if (!texture)
		return;

	s_shape_instance instance{};
	if (make_image(instance, image_quad, desc, *m_resources, m_dpi_scale))
		push_instance(instance, texture);
}

void c_renderer::draw_nine_slice(const s_nine_slice_desc& desc) {
	const auto& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	if (!m_frame_open || m_skip_frame || scissor.empty())
		return;
	const auto texture = m_resources->resolve(desc.m_image);
	if (!texture)
		return;

	s_shape_instance parts[9];
	const auto count = make_nine_slice(parts, image_quad, desc, m_resources->size(desc.m_image), m_dpi_scale);
	if (!count)
		return;

	// grow before append can change the preceding command's texture
	auto& instances = m_draw_list.instances;
	if (instances.capacity() - instances.size() < count)
		instances.reserve((std::max)(instances.size() * 2, instances.size() + count));
	m_draw_list.append(parts, count, texture, scissor);
}

void c_renderer::draw_text_desc(std::string_view text, const s_text_desc& desc) {
	if (!m_frame_open || m_skip_frame || text.empty() || m_target_rect.empty() || (!m_clip_stack.empty() && m_clip_stack.back().empty()))
		return;

	s_pointf pos;
	const auto* atlas = text_atlas(*m_fonts, desc, m_dpi_scale, pos);
	if (!atlas)
		return;

	s_shape_instance instance{};
	instance.shape_type = text_quad;
	// all the ink shares one texture and clip. no command at all for a blank or out-of-range text
	const auto& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	bool first = true;
	make_text(instance, *atlas, text, desc, pos, [&](const s_shape_instance& glyph) {
		if (first) {
			m_draw_list.push(glyph, atlas->texture, scissor);
			first = false;
		} else {
			m_draw_list.instances.push_back(glyph);
			++m_draw_list.cmds.back().instance_count;
		}
	});
}

s_pointf c_renderer::measure_text_desc(std::string_view text, const s_text_desc& desc) const {
	s_pointf pos;
	const auto* atlas = text_atlas(*m_fonts, desc, m_dpi_scale, pos);
	if (!atlas)
		return {};

	const auto extent = layout_text<double>(*atlas, text, [](const s_font_glyph_info&, float, double) {});
	return { extent.x / m_dpi_scale, extent.y / m_dpi_scale };
}

bool c_renderer::get_text_metrics(const s_text_desc& desc, s_text_metrics& out) const {
	s_pointf pos;
	const auto* atlas = text_atlas(*m_fonts, desc, m_dpi_scale, pos);
	if (!atlas)
		return false;

	out = { atlas->ascent / m_dpi_scale, atlas->m_cap_height / m_dpi_scale, atlas->line_height / m_dpi_scale };
	return true;
}

void c_renderer::build_item(c_draw_batch& batch, uint32_t index) {
	auto& item = batch.m_items[index];
	auto& range = batch.m_ranges[index];
	auto& built = batch.m_built;
	auto& shapes = built.m_instances;
	const auto type = static_cast<shape_type>(item.m_type);

	// in its old place as long as it fits, then at the end
	const auto end = static_cast<uint32_t>(shapes.size());
	uint32_t first = range.m_first, count = 0;
	const auto emit = [&](const s_shape_instance& shape) {
		if (first != end && count == range.m_room) {
			shapes.resize(size_t(end) + count);
			std::copy_n(shapes.begin() + first, count, shapes.begin() + end);
			first = end;
		}
		if (first == end)
			shapes.push_back(shape);
		else
			shapes[size_t(first) + count] = shape;
		++count;
	};

	s_shape_instance shape{};
	shape.shape_type = type;
	texture_handle texture = 0;
	bool made = false;
	if (const auto* text = std::get_if<c_draw_batch::s_text>(&item.m_desc)) {
		auto desc = text->m_desc;
		desc.m_family = text->m_family.c_str();
		item.m_font = {};
		if (!text->m_text.empty()) {
			s_pointf pos;
			const auto* atlas = text_atlas(*m_fonts, desc, m_dpi_scale, pos, &item.m_font);
			if (!atlas)
				return; // stays listed, the font can become available
			texture = atlas->texture;
			make_text(shape, *atlas, text->m_text, desc, pos, emit);
		}
		made = true;
	} else if (const auto* panel = std::get_if<s_nine_slice_desc>(&item.m_desc)) {
		texture = m_resources->resolve(panel->m_image);
		if (texture) {
			s_shape_instance parts[9];
			const auto total = make_nine_slice(parts, image_quad, *panel, m_resources->size(panel->m_image), m_dpi_scale);
			for (uint32_t i = 0; i < total; ++i)
				emit(parts[i]);
			made = total != 0;
		}
	} else {
		if (const auto* fill = std::get_if<s_fill_desc>(&item.m_desc))
			made = make_box(shape, type, fill->m_bounds, fill->m_color, fill->m_snap, 0.f, fill->m_rotation_radians, m_dpi_scale);
		else if (const auto* outline = std::get_if<s_outline_desc>(&item.m_desc))
			made = make_box(shape, type, outline->m_bounds, outline->m_color, outline->m_snap, outline->m_width, outline->m_rotation_radians, m_dpi_scale);
		else if (const auto* rounded = std::get_if<s_rounded_quad_desc>(&item.m_desc))
			made = make_rounded_quad(shape, *rounded, m_dpi_scale);
		else if (const auto* segment = std::get_if<s_line_desc>(&item.m_desc))
			made = make_line(shape, *segment, m_dpi_scale);
		else if (const auto* corners = std::get_if<s_triangle_desc>(&item.m_desc))
			made = make_triangle(shape, *corners, m_dpi_scale);
		else if (const auto* image = std::get_if<s_image_desc>(&item.m_desc)) {
			texture = m_resources->resolve(image->m_image);
			made = texture && make_image(shape, type, *image, *m_resources, m_dpi_scale);
		}
		if (made)
			emit(shape);
	}

	// up to here an exception leaves the item listed, and what it wrote is room to spare
	built.m_live = built.m_live - range.m_count + count;
	if (first == end)
		range.m_room = count;
	range.m_first = first;
	range.m_count = count;
	range.m_texture = texture;
	range.m_area = area_of(shapes.data() + first, count);
	range.m_state = made ? c_draw_batch::item_state::ready : c_draw_batch::item_state::missing;
}

void c_renderer::build_batch(c_draw_batch& batch) {
	using item_state = c_draw_batch::item_state;
	auto& ranges = batch.m_ranges;
	auto& changed = batch.m_changed;
	auto& built = batch.m_built;

	const auto owner = m_resources->owner(), removals = m_resources->removals();
	if (built.m_owner != owner || built.m_scale != m_dpi_scale) {
		changed.reserve(ranges.size()); // nothing after it throws, or a part would keep the old scale
		changed.clear();
		for (uint32_t i = 0; i < ranges.size(); ++i) {
			ranges[i].m_first = ranges[i].m_count = ranges[i].m_room = 0;
			ranges[i].m_state = item_state::changed;
			changed.push_back(i);
		}
		built.m_instances.clear();
		built.m_clips.clear();
		built.m_live = 0;
		built.m_owner = owner;
		built.m_scale = m_dpi_scale;
	} else if (built.m_removals != removals) {
		changed.reserve(ranges.size());
		for (uint32_t i = 0; i < ranges.size(); ++i) {
			if (ranges[i].m_state != item_state::ready)
				continue;

			// a dead image stays dead, an atlas can be built again
			const auto& item = batch.m_items[i];
			if (const auto* image = std::get_if<s_image_desc>(&item.m_desc)) {
				if (!m_resources->resolve(image->m_image))
					ranges[i].m_state = item_state::missing;
			} else if (const auto* panel = std::get_if<s_nine_slice_desc>(&item.m_desc)) {
				if (!m_resources->resolve(panel->m_image))
					ranges[i].m_state = item_state::missing;
			} else if (item.m_font && !m_resources->resolve(item.m_font)) {
				ranges[i].m_state = item_state::changed;
				changed.push_back(i);
			}
		}
	}
	built.m_removals = removals;

	while (built.m_clips.size() < batch.m_clips.size()) {
		const auto& clip = batch.m_clips[built.m_clips.size()];
		const auto& bounds = clip.m_bounds;
		const auto parent = clip.m_parent;
		s_rect rect;
		if (!bounds.empty())
			rect = { clip_edge(bounds.m_left, m_dpi_scale, draw_limit, -draw_limit), clip_edge(bounds.m_top, m_dpi_scale, draw_limit, -draw_limit),
				clip_edge(bounds.m_right, m_dpi_scale, draw_limit, -draw_limit), clip_edge(bounds.m_bottom, m_dpi_scale, draw_limit, -draw_limit) };
		built.m_clips.push_back(parent ? rect.intersect(built.m_clips[parent - 1]) : rect);
	}

	if (!changed.empty()) {
		// each once, also after an exception
		const auto unlist = [&] {
			changed.erase(std::remove_if(changed.begin(), changed.end(), [&](uint32_t i) { return ranges[i].m_state != item_state::changed; }), changed.end());
		};
		try {
			for (const uint32_t index : changed)
				build_item(batch, index);
		} catch (...) {
			unlist();
			throw;
		}
		unlist();
	}

	constexpr size_t always_kept = 1024;
	if (built.m_instances.size() > built.m_live * 2 && built.m_instances.size() > built.m_live + always_kept) {
		std::vector<s_shape_instance> packed;
		packed.reserve(built.m_live);
		for (auto& range : ranges) {
			const auto from = built.m_instances.begin() + range.m_first;
			range.m_first = static_cast<uint32_t>(packed.size());
			range.m_room = range.m_count;
			packed.insert(packed.end(), from, from + range.m_count);
		}
		built.m_instances.swap(packed);
	}
}

void c_renderer::draw_batch(c_draw_batch& batch, s_pointf offset, float opacity) {
	if (!m_frame_open || m_skip_frame || !(opacity > 0.f && opacity <= 1.f))
		return;

	const s_rect outer = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	int32_t dx = 0, dy = 0;
	if (outer.empty() || !offset_pixels(offset.m_x, m_dpi_scale, dx) || !offset_pixels(offset.m_y, m_dpi_scale, dy))
		return;

	build_batch(batch);

	const size_t shape_count = m_draw_list.instances.size(), cmd_count = m_draw_list.cmds.size();
	const s_draw_cmd last_cmd = cmd_count ? m_draw_list.cmds.back() : s_draw_cmd{};
	uint32_t missing = 0, clip = 0;
	s_rect scissor = outer;
	try {
		for (size_t i = 0; i < batch.m_ranges.size(); ++i) {
			const auto& range = batch.m_ranges[i];
			if (!range.m_visible)
				continue;
			if (range.m_state != c_draw_batch::item_state::ready) {
				++missing;
				continue;
			}
			if (range.m_clip != clip) {
				clip = range.m_clip;
				scissor = outer;
				if (clip) {
					const s_rect& own = batch.m_built.m_clips[clip - 1];
					scissor = s_rect{ own.left + dx, own.top + dy, own.right + dx, own.bottom + dy }.intersect(outer);
				}
			}
			if (!range.m_count || scissor.empty() || !touches(range.m_area, dx, dy, scissor))
				continue;

			const auto type = static_cast<shape_type>(batch.m_items[i].m_type);
			const auto* panel = (dx || dy) && type == image_quad ? std::get_if<s_nine_slice_desc>(&batch.m_items[i].m_desc) : nullptr;
			s_shape_instance* shapes;
			if (panel && panel->m_snap == pixel_snap::none) {
				s_shape_instance parts[9];
				if (make_nine_slice(parts, type, *panel, m_resources->size(panel->m_image), m_dpi_scale, dx, dy) != range.m_count) {
					++missing;
					continue;
				}
				shapes = m_draw_list.append(parts, range.m_count, range.m_texture, scissor);
			} else {
				shapes = m_draw_list.append(&batch.m_built.m_instances[range.m_first], range.m_count, range.m_texture, scissor);
				if (dx || dy)
					move_shapes(shapes, range.m_count, type, static_cast<float>(dx), static_cast<float>(dy));
			}
			if (opacity != 1.f)
				fade_shapes(shapes, range.m_count, type, opacity);
		}
	} catch (...) {
		m_draw_list.instances.resize(shape_count);
		m_draw_list.cmds.resize(cmd_count);
		if (cmd_count)
			m_draw_list.cmds.back() = last_cmd;
		throw;
	}
	batch.m_built.m_missing = missing;
}

target_handle c_renderer::create_target(const s_target_desc& desc) {
	constexpr uint32_t limit = 16384;
	if (m_frame_open || !desc.m_width || !desc.m_height || desc.m_width > limit || desc.m_height > limit ||
		m_backend->stopped() || m_backend->is_device_lost())
		return 0;

	const auto target = m_resources->candidate<target_handle>();
	if (!target)
		return 0;

	const auto texture = m_backend->create_target(desc.m_width, desc.m_height);
	m_resources->commit(target, texture, desc.m_width, desc.m_height);
	return is_valid(target) ? target : target_handle{};
}

bool c_renderer::destroy_target(target_handle target) {
	const auto texture = m_resources->remove(target);
	release_texture(texture);
	return texture != 0;
}

void c_renderer::swap_target() noexcept {
	m_draw_list.instances.swap(m_producer.instances);
	m_draw_list.cmds.swap(m_producer.cmds);
	m_draw_list.vertices.swap(m_producer.vertices);
	m_draw_list.indices.swap(m_producer.indices);
	std::swap(m_target_rect, m_other_rect);
	m_target_open = !m_target_open;
	m_clip_stack.clear();
	m_transforms.clear();
	m_layers.clear();
	m_layer_runs.clear();
}

bool c_renderer::begin_target(target_handle target) {
	if (!local_frame() || m_target_texture || m_scope_started || !m_draw_list.cmds.empty() ||
		m_backend->is_device_lost() || !m_backend->accepts_target())
		return false;

	const auto texture = m_resources->resolve(target);
	if (!texture)
		return false;

	const auto size = m_resources->size(target);
	m_other_rect = { 0, 0, static_cast<int32_t>(size.m_x), static_cast<int32_t>(size.m_y) };
	m_target_texture = texture;
	swap_target();
	return true;
}

bool c_renderer::end_target() {
	if (!m_target_open)
		return false;

	merge_layers();
	swap_target();
	return true;
}

bool c_renderer::draw_target(target_handle target, s_rectf bounds, s_color tint) {
	if (!local_frame() || m_target_open || !m_target_texture || m_backend->is_device_lost() ||
		m_resources->resolve(target) != m_target_texture)
		return false;

	const auto& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();
	s_shape_instance instance;
	if (scissor.empty() || !make_box(instance, image_quad, bounds, tint, pixel_snap::none, 0.f, 0.f, m_dpi_scale))
		return false;
	instance.shape_type = image_quad;

	// open_command can turn an untextured run into a textured one
	try {
		make_room(m_draw_list.instances);
		m_draw_list.push(instance, m_target_texture, scissor);
	} catch (const std::bad_alloc&) {
		return false;
	}
	return true;
}

image_handle c_renderer::create_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height) {
	const auto img = m_resources->candidate<image_handle>();
	if (!img)
		return 0;

	const auto texture = m_backend->create_texture(width, height, rgba_pixels);
	m_resources->commit(img, texture, width, height);
	return is_valid(img) ? img : image_handle{};
}

image_handle c_renderer::upload_image(uint8_t* rgba_pixels, uint32_t width, uint32_t height) {
	// callers and stb hand straight alpha, the blend state is premultiplied (and linear filtering wants it too)
	const size_t bytes = size_t(width) * size_t(height) * 4ull;
	for (size_t i = 0; i < bytes; i += 4) {
		const uint32_t a = rgba_pixels[i + 3];
		for (size_t c = 0; c < 3; ++c)
			rgba_pixels[i + c] = static_cast<uint8_t>((rgba_pixels[i + c] * a + 127) / 255);
	}

	return create_image(rgba_pixels, width, height);
}

image_handle c_renderer::load_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height) {
	// the backend reports the bad arguments
	if (!rgba_pixels || width == 0 || height == 0)
		return create_image(rgba_pixels, width, height);

	std::vector<uint8_t> pixels(rgba_pixels, rgba_pixels + size_t(width) * size_t(height) * 4ull);
	return upload_image(pixels.data(), width, height);
}

void c_renderer::unload_image(image_handle img) {
	release_texture(m_resources->remove(img));
}

s_pointf c_renderer::image_size(image_handle img) const noexcept {
	return m_resources->size(img);
}

void c_renderer::draw_image(image_handle img, vec2i pos, vec2i size, DirectX::XMFLOAT4 tint) {
	if (!m_frame_open || m_skip_frame)
		return;

	const auto texture = m_resources->resolve(img);
	if (!texture)
		return;

	// Full UV rect [0,0]->[1,1] covers the entire image texture
	push_instance(s_shape_instance(
		pos, size, tint,
		0.f, 0.f,
		shape_type::image_quad,
		DirectX::XMFLOAT4(0.f, 0.f, 1.f, 1.f)
	), texture);
}

vec2f c_renderer::measure_text(std::string_view text, font_handle font) const {
	const s_font_atlas* atlas = m_fonts->find_atlas(font);
	if (!atlas)
		return {};

	return layout_text(*atlas, text, [](const s_font_glyph_info&, float, int) {});
}

vec2f c_renderer::measure_text(std::string_view text, const wchar_t* font_family, int px_size, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style) const {
	if (!font_family)
		return {};
	return measure_text(text, m_fonts->get_or_create_font(font_family, weight, style, px_size));
}

image_handle c_renderer::load_image(const std::string& path) {
	auto image = detail::decode_image_file(path);
	if (!image.m_pixels)
		return 0;
	return upload_image(image.m_pixels.get(), image.m_width, image.m_height);
}

image_handle c_renderer::load_image_from_memory(const unsigned char* img_data, int img_size) {
	auto image = detail::decode_image_memory(img_data, img_size);
	if (!image.m_pixels)
		return 0;
	return upload_image(image.m_pixels.get(), image.m_width, image.m_height);
}
