#include "gallery.h"

#include <flashgui/effects.h>
#include <flashgui/renderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>

using namespace fgui;

namespace {
	constexpr float radians = 0.01745329252f;
	constexpr float height = 328.f; // room for the shadow at full tilt

	s_pointf center(const s_rectf& bounds) {
		return { (bounds.m_left + bounds.m_right) * 0.5f, (bounds.m_top + bounds.m_bottom) * 0.5f };
	}

	void backdrop(c_ui_context& ui, const s_ui_item& item) {
		s_ui_paint panel;
		panel.m_part = ui_part::list;
		panel.m_bounds = item.m_bounds;
		panel.m_hover = item.m_hover;
		panel.m_press = item.m_press;
		ui.paint(panel);
	}

	void caption(c_ui_context& ui, const s_ui_item& line, const char* text, bool error = false) {
		if (line.m_visible)
			ui.draw_text(line.m_bounds, text, { error ? ui_color::status_error : ui_color::text_secondary, ui_align::center, true });
	}

	template<typename t_build>
	void refresh(c_renderer& renderer, s_graphics_image& image, bool changed, t_build build) {
		const bool live = renderer.is_valid(image.m_image);
		if (!changed && image.m_renderer == &renderer && image.m_scale == renderer.dpi_scale() && (live || !image.m_image))
			return; // a failed attempt waits for an edit or reset too

		image_handle next;
		try {
			next = build();
		} catch (const std::bad_alloc&) {
			next = {};
		}
		if (live)
			renderer.unload_image(image.m_image);
		image = { &renderer, renderer.dpi_scale(), next };
	}

	// one set of local contours for every scale and tilt of the print
	bool landscape(s_graphics_page& page) {
		if (!page.m_pines.m_indices.empty())
			return true;
		if (!fill_path({ {
			{ 4, 80 }, { 36, 54 }, { 50, 63 }, { 80, 30 }, { 102, 59 }, { 111, 51 }, { 148, 88 },
			{ 164, 76 }, { 174, 80 }, { 211, 45 }, { 236, 66 }, { 236, 156 }, { 4, 156 }
		} }, fill_rule::nonzero, page.m_peaks))
			return false;
		if (!fill_path({
			{ { 54, 60 }, { 80, 30 }, { 102, 59 }, { 81, 44 }, { 74, 52 }, { 74, 46 } },
			{ { 181, 74 }, { 211, 45 }, { 231, 62 }, { 213, 54 }, { 207, 62 }, { 205, 56 } }
		}, fill_rule::nonzero, page.m_snow))
			return false;
		if (!fill_path({ {
			{ 4, 75 }, { 35, 84 }, { 71, 71 }, { 92, 79 }, { 112, 76 }, { 152, 98 }, { 172, 90 },
			{ 185, 92 }, { 236, 63 }, { 236, 156 }, { 4, 156 }
		} }, fill_rule::nonzero, page.m_shore))
			return false;

		std::vector<s_pointf> trees{ { 4, 101 } };
		const auto pine = [&](float x, float y, float size) {
			constexpr s_pointf branches[]{
				{ -11, 41 }, { -6, 35 }, { -9, 35 }, { -4, 26 }, { -7, 26 }, { -3, 16 }, { -5, 16 },
				{ 0, 0 }, { 5, 16 }, { 3, 16 }, { 7, 26 }, { 4, 26 }, { 9, 35 }, { 6, 35 }, { 11, 41 }
			};
			for (const auto p : branches)
				trees.emplace_back(x + size * p.m_x, y + size * p.m_y);
		};
		pine(22, 44, 1.5f);
		pine(51, 78, 1.f);
		pine(73, 96, 0.75f);
		trees.emplace_back(133.f, 140.f);
		pine(176, 93, 0.75f);
		pine(197, 69, 1.f);
		pine(222, 58, 1.2f);
		trees.emplace_back(236.f, 105.f);
		trees.emplace_back(236.f, 156.f);
		trees.emplace_back(4.f, 156.f);
		return fill_path({ trees }, fill_rule::nonzero, page.m_pines);
	}

	image_handle make_print(c_renderer& renderer, s_graphics_page& page) {
		if (!landscape(page))
			return {};

		const auto& settings = page.m_print;
		const float scale = (std::min)(renderer.dpi_scale(), 2.f);
		const auto unit = static_cast<uint32_t>(std::round(scale * 80.f));
		const float pixel = static_cast<float>(unit) / 80.f;
		const s_pointf sun{ 150.f * pixel, 56.f * pixel };
		const std::vector<s_gradient_stop> stops{
			{ 0.f, s_color::from_rgba8(255, 221, 148) }, { 0.35f, settings.m_dusk },
			{ 0.72f, s_color::from_rgba8(121, 88, 157) }, { 1.f, s_color::from_rgba8(43, 48, 105) }
		};
		s_effect_image sky;
		const bool ready = settings.m_gradient == 0 ? radial_gradient(unit * 3, unit * 2, sun, 154.f * pixel, stops, sky) :
			linear_gradient(unit * 3, unit * 2, { 134.f * pixel, 92.f * pixel }, { 95.f * pixel, 0.f }, stops, sky);
		if (!ready)
			return {};
		if (settings.m_shadow && !drop_shadow(sky, static_cast<uint32_t>(std::round(static_cast<float>(settings.m_radius) * pixel)), 0,
			static_cast<int32_t>(std::round(7.f * pixel)), s_color::from_rgba8(4, 8, 22, 205), sky))
			return {};

		page.m_paper = s_rectf::from_extent({ static_cast<float>(sky.m_origin_x) / pixel, static_cast<float>(sky.m_origin_y) / pixel },
			{ static_cast<float>(sky.m_width) / pixel, static_cast<float>(sky.m_height) / pixel });
		return renderer.load_image(sky.m_pixels.data(), sky.m_width, sky.m_height);
	}

	bool draw_print(c_renderer& renderer, const s_graphics_page& page, const s_rectf& box) {
		const float angle = static_cast<float>(page.m_tilt) * radians;
		const float fit = (std::min)(1.f, static_cast<float>(box.width()) / 360.f);
		const auto pivot = center(box);
		// the padded image turns around its own centre, which is below the centre of the print
		s_pointf image_center, sun;
		auto transform = s_affine2d::translation(pivot.m_x, pivot.m_y);
		if (!transform.compose(s_affine2d::rotation(angle), transform) || !transform.compose(s_affine2d::scale(fit, fit), transform) ||
			!transform.compose(s_affine2d::translation(-120, -80), transform) || !transform.map(center(page.m_paper), image_center) ||
			!transform.map({ 150, 56 }, sun) || !renderer.push_local_transform(transform))
			return false;

		const float w = static_cast<float>(page.m_paper.width()) * fit * 0.5f, h = static_cast<float>(page.m_paper.height()) * fit * 0.5f;
		s_image_desc sky;
		sky.m_image = page.m_poster.m_image;
		sky.m_bounds = s_rectf::from_edges(image_center.m_x - w, image_center.m_y - h, image_center.m_x + w, image_center.m_y + h);
		sky.m_rotation_radians = angle;
		renderer.draw_image_desc(sky);

		const float radius = fit * 22.f;
		const auto ivory = s_color::from_rgba8(255, 246, 214);
		renderer.draw_circle_desc({ s_rectf::from_edges(sun.m_x - radius, sun.m_y - radius, sun.m_x + radius, sun.m_y + radius), ivory });
		const bool complete = renderer.draw_local_path(page.m_peaks, s_color::from_rgba8(116, 90, 157)) &&
			renderer.draw_local_path(page.m_snow, s_color::from_rgba8(249, 191, 172)) &&
			renderer.draw_local_path(page.m_shore, s_color::from_rgba8(59, 62, 121)) &&
			renderer.draw_local_path(page.m_pines, s_color::from_rgba8(22, 30, 64));
		renderer.pop_local_transform();

		s_outline_desc frame;
		frame.m_bounds = s_rectf::from_edges(pivot.m_x - 120 * fit, pivot.m_y - 80 * fit, pivot.m_x + 120 * fit, pivot.m_y + 80 * fit);
		frame.m_rotation_radians = angle;
		frame.m_color = ivory;
		frame.m_width = fit * 6.f;
		renderer.draw_quad_outline_desc(frame);
		return complete;
	}

	bool same(const s_print_settings& a, const s_print_settings& b) {
		return a.m_gradient == b.m_gradient && a.m_dusk.m_r == b.m_dusk.m_r && a.m_dusk.m_g == b.m_dusk.m_g &&
			a.m_dusk.m_b == b.m_dusk.m_b && a.m_dusk.m_a == b.m_dusk.m_a && a.m_shadow == b.m_shadow && (!a.m_shadow || a.m_radius == b.m_radius);
	}

	void draw_effects(c_ui_context& ui, s_gallery& gallery) {
		s_ui_group_desc second;
		second.m_column = 1;
		auto group = ui.group("effects", "Paths and effects", second);
		if (!group)
			return;

		auto& page = gallery.m_graphics;
		auto& settings = page.m_print;
		const auto item = ui.item("print", ui_role::none, { 0.f, height });
		const auto line = ui.item("caption", ui_role::none);
		note(gallery, "Gradient", ui.combo("gradient", "Gradient", settings.m_gradient, { "Radial", "Linear" }));
		note(gallery, "Dusk color", ui.color_field("dusk", "Dusk color", settings.m_dusk, false));
		note(gallery, "Tilt", ui.slider("tilt", "Tilt", page.m_tilt, { -24, 24, 1, "°" }));
		note(gallery, "Soft shadow", ui.leading_checkbox("shadow", "Soft shadow", settings.m_shadow));
		{
			auto off = ui.disabled(!settings.m_shadow, "Turn on the shadow first");
			note(gallery, "Blur radius", ui.slider("radius", "Blur radius", settings.m_radius, { 1, 24, 1, " px" }));
		}
		if (note(gallery, "Reset print", ui.button("reset", "Reset print")).m_activated) {
			settings = {};
			page.m_tilt = -9;
			if (!page.m_poster.m_image)
				page.m_poster = {};
		}

		if (item.m_visible) {
			auto& renderer = ui.renderer();
			backdrop(ui, item);
			refresh(renderer, page.m_poster, !same(settings, page.m_rendered_print), [&] { return make_print(renderer, page); });
			page.m_rendered_print = settings;
			if (page.m_poster.m_image) {
				renderer.push_clip_rect_f(item.m_bounds);
				const bool complete = draw_print(renderer, page, item.m_bounds);
				renderer.pop_clip_rect();
				if (!complete) {
					caption(ui, line, "Path drawing failed", true);
					return;
				}
			} else {
				caption(ui, item, "Print unavailable. Try Reset print.", true);
			}
		}
		caption(ui, line, "4 indexed paths  ·  4 color stops");
	}

	s_preview_mesh trefoil() {
		constexpr uint32_t rings = 72, sides = 10;
		s_preview_mesh mesh;
		mesh.m_vertices.reserve((rings + 1) * sides);
		mesh.m_indices.reserve(rings * sides * 6);
		mesh.m_texture_width = 18;
		mesh.m_texture_height = 1;
		mesh.m_rgba = {
			48, 191, 207, 255, 63, 216, 211, 255, 107, 235, 208, 255, 162, 244, 208, 255,
			255, 230, 160, 255, 246, 164, 96, 255, 253, 126, 101, 255, 246, 98, 120, 255,
			225, 102, 156, 255, 207, 126, 216, 255, 195, 156, 246, 255, 166, 139, 248, 255,
			131, 122, 248, 255, 106, 117, 232, 255, 79, 143, 245, 255, 62, 159, 234, 255,
			59, 175, 228, 255, 54, 183, 218, 255
		};

		// sweep a decagon in the plane normal to the tangent. repeat the first ring at u = 1
		for (uint32_t i = 0; i <= rings; ++i) {
			const float t = static_cast<float>(i % rings) * (360.f * radians / rings);
			const float x = std::sin(t) + 2.f * std::sin(2.f * t), y = std::cos(t) - 2.f * std::cos(2.f * t), z = -std::sin(3.f * t);
			const float dx = std::cos(t) + 4.f * std::cos(2.f * t), dy = -std::sin(t) + 4.f * std::sin(2.f * t), dz = -3.f * std::cos(3.f * t);
			const float xy = std::hypot(dx, dy), length = std::hypot(xy, dz);
			const float nx = dy / xy, ny = -dx / xy;
			for (uint32_t j = 0; j < sides; ++j) {
				const float angle = static_cast<float>(j) * (360.f * radians / sides);
				const float a = 0.55f * std::cos(angle), b = 0.55f * std::sin(angle) / length;
				mesh.m_vertices.push_back({ x + a * nx - b * dz * ny, y + a * ny + b * dz * nx, z - b * xy, static_cast<float>(i) / rings, 0.f });
				if (i < rings) {
					const uint32_t p = i * sides + j, q = i * sides + (j + 1) % sides;
					mesh.m_indices.insert(mesh.m_indices.end(), { p, q, q + sides, p, q + sides, p + sides });
				}
			}
		}
		return mesh;
	}

	bool same(const s_view_settings& a, const s_view_settings& b) {
		return a.m_yaw == b.m_yaw && a.m_pitch == b.m_pitch && a.m_zoom == b.m_zoom && a.m_pan_x == b.m_pan_x && a.m_pan_y == b.m_pan_y;
	}

	s_pointf client(vec2i pos) {
		return { static_cast<float>(pos.x), static_cast<float>(pos.y) };
	}

	void move_view(s_graphics_page& page, s_pointf mouse) {
		const float x = mouse.m_x - page.m_anchor.m_x, y = mouse.m_y - page.m_anchor.m_y;
		const auto adjust = [](int start, float delta, int limit) {
			const float bound = static_cast<float>(limit);
			return static_cast<int>(std::round(std::clamp(static_cast<float>(start) + delta, -bound, bound)));
		};
		if (page.m_panning) {
			page.m_view.m_pan_x = adjust(page.m_start.m_pan_x, x, 100);
			page.m_view.m_pan_y = adjust(page.m_start.m_pan_y, y, 100);
		} else {
			page.m_view.m_yaw = adjust(page.m_start.m_yaw, -x, 180);
			page.m_view.m_pitch = adjust(page.m_start.m_pitch, y, 90);
		}
	}

	void drag_view(c_ui_context& ui, const s_ui_item& item, s_graphics_page& page) {
		page.m_view_called = true;
		auto& renderer = ui.renderer();
		size_t cursor = 0;
		s_input_event event;
		auto& view = page.m_view;
		while (ui.next_viewport_event(item, cursor, event)) {
			const auto type = event.m_type;
			if (type == input_event_type::cancel) {
				page.cancel_drag();
			} else if (type == input_event_type::mouse_down) {
				page.cancel_drag();
				page.m_anchor = renderer.client_to_logical(client(event.m_position));
				page.m_start = page.m_view;
				page.m_panning = event.m_button == 1 || (event.m_modifiers & modifier_shift) != 0;
				page.m_dragging = true;
			} else if (page.m_dragging && (type == input_event_type::mouse_move || type == input_event_type::mouse_up)) {
				move_view(page, renderer.client_to_logical(client(event.m_position)));
				page.m_dragging = type != input_event_type::mouse_up;
			}
			if (type == input_event_type::wheel) {
				const float zoom = static_cast<float>(view.m_zoom) + 5.f * event.m_wheel.y;
				view.m_zoom = static_cast<int>(std::round(std::clamp(zoom, 50.f, 250.f)));
				if (page.m_dragging)
					page.m_start.m_zoom = view.m_zoom; // cancelling the drag must not undo the wheel
				continue;
			}
			if (type != input_event_type::key_down)
				continue;
			switch (event.m_key) {
			case VK_LEFT: view.m_yaw = (std::max)(view.m_yaw - 5, -180); break;
			case VK_RIGHT: view.m_yaw = (std::min)(view.m_yaw + 5, 180); break;
			case VK_UP: view.m_pitch = (std::max)(view.m_pitch - 5, -90); break;
			case VK_DOWN: view.m_pitch = (std::min)(view.m_pitch + 5, 90); break;
			case VK_PRIOR: view.m_zoom = (std::min)(view.m_zoom + 5, 250); break;
			case VK_NEXT: view.m_zoom = (std::max)(view.m_zoom - 5, 50); break;
			case VK_HOME: view.m_zoom = 50; break;
			case VK_END: view.m_zoom = 250; break;
			}
		}
		if (!item.m_active)
			page.cancel_drag();
	}

	image_handle make_preview(c_renderer& renderer, s_graphics_page& page, s_pointf extent) {
		if (page.m_knot.m_vertices.empty())
			page.m_knot = trefoil();
		const auto& view = page.m_view;
		const float scale = (std::min)({ renderer.dpi_scale(), 576.f / extent.m_x, 384.f / extent.m_y });
		const auto width = static_cast<uint32_t>(std::round(extent.m_x * scale));
		const auto rows = static_cast<uint32_t>(std::round(extent.m_y * scale));
		s_preview_camera camera;
		camera.m_yaw = static_cast<float>(view.m_yaw) * radians;
		camera.m_pitch = static_cast<float>(view.m_pitch) * radians;
		camera.m_zoom = static_cast<float>(view.m_zoom) * 0.01f;
		camera.m_pan_x = static_cast<float>(view.m_pan_x) * scale;
		camera.m_pan_y = static_cast<float>(view.m_pan_y) * scale;
		camera.m_cull_back_faces = true;
		if (!page.m_preview.render(page.m_knot, camera, width, rows))
			return {};
		return renderer.load_image(page.m_preview.rgba().data(), width, rows);
	}

	void draw_model(c_ui_context& ui, s_graphics_page& page, const s_ui_item& item) {
		auto& renderer = ui.renderer();
		backdrop(ui, item);
		const auto middle = center(item.m_bounds);
		const float w = (std::min)(static_cast<float>(item.m_bounds.width()) - 16.f, 480.f);
		const float h = height - 16.f;
		if (w < 1.f)
			return;
		const auto bounds = s_rectf::from_extent({ middle.m_x - w * 0.5f, middle.m_y - h * 0.5f }, { w, h });
		const bool changed = page.m_extent.m_x != w || page.m_extent.m_y != h || !same(page.m_view, page.m_rendered_view);
		refresh(renderer, page.m_model, changed, [&] { return make_preview(renderer, page, { w, h }); });
		page.m_extent = { w, h };
		page.m_rendered_view = page.m_view;
		if (!page.m_model.m_image) {
			page.m_preview.clear();
			caption(ui, item, "Preview unavailable. Try Reset view.", true);
			return;
		}

		s_image_desc model;
		model.m_image = page.m_model.m_image;
		model.m_bounds = bounds;
		renderer.draw_image_desc(model);
		const auto& events = renderer.input().events();
		const auto pos = events.m_count ? events.end()[-1].m_position : events.m_position;
		s_pointf pointer;
		if (!item.m_hovered || !renderer.client_to_local(client(pos), pointer) || !bounds.contains(pointer))
			return;
		const int x = static_cast<int>((pointer.m_x - bounds.m_left) * static_cast<float>(page.m_preview.width()) / w);
		const int y = static_cast<int>((pointer.m_y - bounds.m_top) * static_cast<float>(page.m_preview.height()) / h);
		if (const auto face = page.m_preview.pick(x, y))
			page.m_face = static_cast<int>(*face);
	}

	void draw_view(c_ui_context& ui, s_gallery& gallery) {
		auto& page = gallery.m_graphics;
		auto group = ui.group("model", "3D preview");
		if (!group)
			return;

		auto& view = page.m_view;
		const auto item = ui.item("knot", ui_role::viewport, { 0.f, height });
		const auto line = ui.item("caption", ui_role::none);
		drag_view(ui, item, page);
		note(gallery, "Yaw", ui.slider("yaw", "Yaw", view.m_yaw, { -180, 180, 1, "°" }));
		note(gallery, "Pitch", ui.slider("pitch", "Pitch", view.m_pitch, { -90, 90, 1, "°" }));
		note(gallery, "Zoom", ui.slider("zoom", "Zoom", view.m_zoom, { 50, 250, 5, " %" }));
		note(gallery, "Pan X", ui.slider("pan_x", "Pan X", view.m_pan_x, { -100, 100, 1, " px" }));
		note(gallery, "Pan Y", ui.slider("pan_y", "Pan Y", view.m_pan_y, { -100, 100, 1, " px" }));
		if (note(gallery, "Reset view", ui.button("reset", "Reset view")).m_activated) {
			page.m_dragging = false;
			view = {};
			if (!page.m_model.m_image)
				page.m_model = {};
		}

		if (item.m_visible) {
			draw_model(ui, page, item);
			if (item.m_show_focus) {
				s_ui_paint ring;
				ring.m_part = ui_part::focus;
				ring.m_bounds = item.m_bounds;
				ui.paint(ring);
			}
		}
		char text[64];
		if (page.m_face < 0)
			std::snprintf(text, sizeof(text), "Trefoil knot  ·  %zu triangles", page.m_knot.m_indices.size() / 3);
		else
			std::snprintf(text, sizeof(text), "Trefoil knot  ·  Face %d of %zu", page.m_face + 1, page.m_knot.m_indices.size() / 3);
		caption(ui, line, text);
	}
}

void draw_graphics(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_view(ui, gallery);
	draw_effects(ui, gallery);
}
