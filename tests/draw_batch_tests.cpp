#include "test.h"
#include <flashgui.h>
#include <flashgui/path.h>
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"
#include <crtdbg.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <optional>
#include <random>
#include <stdexcept>
#include <thread>

// repeated draws and parts of an image on a recording cpu backend. the oracle is the same content through the draw calls
namespace {
	using namespace fgui;

	constexpr int target_width = 800, target_height = 600;
	constexpr uint32_t quad = 0, circle_outline = 3, line = 4, text_quad = 5, triangle = 6, image_quad = 7, rounded_quad = 8;
	constexpr uint32_t linear_image_quad = 10, nearest_image_quad = 11;
	constexpr float not_a_number = std::numeric_limits<float>::quiet_NaN();
	constexpr s_color bad_color{ 2.f, 0.f, 0.f };
	constexpr float scales[] = { 1.f, 1.25f, 1.5f, 2.f };

	bool samples_texture(uint32_t type) {
		return type == text_quad || type == image_quad || type == linear_image_quad || type == nearest_image_quad;
	}

	class c_recorder final : public c_backend {
	public:
		explicit c_recorder(s_draw_list& last) : m_last(last) {}

		void begin_frame() override {}
		void submit(const s_draw_list& list) override {
			m_last = list;
			++m_submits;
		}
		void end_frame() override {}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override {
			if (m_throws)
				throw std::runtime_error("no texture");
			++m_uploads;
			if (m_free.empty())
				return m_next_texture++;
			const auto texture = m_free.back();
			m_free.pop_back();
			return texture;
		}
		void destroy_texture(texture_handle texture) override {
			m_free.push_back(texture);
			++m_frees;
		}
		uint32_t texture_free_count() const override { return m_frees; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return m_width; }
		uint32_t get_height() const override { return m_height; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

		void stop(bool stopped) { m_stopped = m_uploads_stopped = stopped; }
		void stop_uploads(bool stopped) { m_uploads_stopped = stopped; }

		uint32_t m_uploads = 0, m_submits = 0;
		uint32_t m_width = target_width, m_height = target_height;
		bool m_throws = false;

	private:
		s_draw_list& m_last;
		std::vector<texture_handle> m_free;
		texture_handle m_next_texture = 2;
		uint32_t m_frees = 0;
	};

	class c_fixture {
	public:
		s_draw_list m_last;
		c_renderer m_renderer;
		image_handle m_images[2]; // 64 x 32

		c_fixture() : m_renderer(std::make_unique<c_recorder>(m_last)) {
			m_renderer.initialize();
			for (auto& image : m_images)
				image = load();
		}
		~c_fixture() { m_renderer.abandon_frame(); }

		image_handle load() {
			const std::vector<uint8_t> pixels(64 * 32 * 4, 255);
			const auto image = m_renderer.load_image(pixels.data(), 64, 32);
			FGUI_CHECK(image);
			return image;
		}
		c_recorder& backend() { return dynamic_cast<c_recorder&>(*s_backend_access::get(&m_renderer)); }
		const s_draw_list& open_list() const { return s_backend_access::draws(m_renderer); }

		s_draw_list shot(const std::function<void(c_renderer&)>& draw) {
			m_last.clear();
			m_renderer.begin_frame();
			draw(m_renderer);
			m_renderer.end_frame();
			return m_last;
		}
		s_draw_list shot(c_draw_batch& batch, s_pointf offset = {}, float opacity = 1.f) {
			return shot([&](c_renderer& r) { r.draw_batch(batch, offset, opacity); });
		}
	};

	bool same(const s_draw_list& a, const s_draw_list& b) {
		if (a.instances.size() != b.instances.size() || a.cmds.size() != b.cmds.size()) {
			std::printf("%zu instances in %zu commands instead of %zu in %zu\n", a.instances.size(), a.cmds.size(), b.instances.size(), b.cmds.size());
			return false;
		}
		for (size_t i = 0; i < a.instances.size(); ++i) {
			if (!std::memcmp(&a.instances[i], &b.instances[i], sizeof(s_shape_instance)))
				continue;
			const auto &x = a.instances[i], &y = b.instances[i];
			std::printf("instance %zu of type %u: at (%g,%g) %gx%g instead of type %u (%g,%g) %gx%g\n", i, x.shape_type, x.pos.x, x.pos.y, x.size.x, x.size.y,
				y.shape_type, y.pos.x, y.pos.y, y.size.x, y.size.y);
			return false;
		}
		for (size_t i = 0; i < a.cmds.size(); ++i) {
			const auto &x = a.cmds[i], &y = b.cmds[i];
			if (x.texture != y.texture || x.scissor != y.scissor || x.first_instance != y.first_instance || x.instance_count != y.instance_count) {
				std::printf("command %zu: texture %u, %u from %u, scissor %d %d %d %d instead of texture %u, %u from %u, scissor %d %d %d %d\n", i,
					x.texture, x.instance_count, x.first_instance, x.scissor.left, x.scissor.top, x.scissor.right, x.scissor.bottom,
					y.texture, y.instance_count, y.first_instance, y.scissor.left, y.scissor.top, y.scissor.right, y.scissor.bottom);
				return false;
			}
		}
		return true;
	}

	enum class kind { quad, circle, quad_outline, circle_outline, rounded, line, triangle, image, text, count };

	// one draw of any kind, for the draw calls and for a batch
	struct s_item {
		kind m_kind = kind::quad;
		s_fill_desc m_fill;
		s_outline_desc m_outline;
		s_rounded_quad_desc m_rounded;
		s_line_desc m_line;
		s_triangle_desc m_triangle;
		s_image_desc m_image;
		s_text_desc m_text;
		std::string m_string;

		void draw(c_renderer& r) const {
			switch (m_kind) {
			case kind::quad: return r.draw_quad_desc(m_fill);
			case kind::circle: return r.draw_circle_desc(m_fill);
			case kind::quad_outline: return r.draw_quad_outline_desc(m_outline);
			case kind::circle_outline: return r.draw_circle_outline_desc(m_outline);
			case kind::rounded: return r.draw_rounded_quad_desc(m_rounded);
			case kind::line: return r.draw_line_desc(m_line);
			case kind::triangle: return r.draw_triangle_desc(m_triangle);
			case kind::image: return r.draw_image_desc(m_image);
			default: return r.draw_text_desc(m_string, m_text);
			}
		}

		c_batch_item add(c_draw_batch& batch) const {
			switch (m_kind) {
			case kind::quad: return batch.add_quad(m_fill);
			case kind::circle: return batch.add_circle(m_fill);
			case kind::quad_outline: return batch.add_quad_outline(m_outline);
			case kind::circle_outline: return batch.add_circle_outline(m_outline);
			case kind::rounded: return batch.add_rounded_quad(m_rounded);
			case kind::line: return batch.add_line(m_line);
			case kind::triangle: return batch.add_triangle(m_triangle);
			case kind::image: return batch.add_image(m_image);
			default: return batch.add_text(m_string, m_text);
			}
		}

		bool set(c_draw_batch& batch, c_batch_item item) const {
			switch (m_kind) {
			case kind::quad: return batch.set_quad(item, m_fill);
			case kind::circle: return batch.set_circle(item, m_fill);
			case kind::quad_outline: return batch.set_quad_outline(item, m_outline);
			case kind::circle_outline: return batch.set_circle_outline(item, m_outline);
			case kind::rounded: return batch.set_rounded_quad(item, m_rounded);
			case kind::line: return batch.set_line(item, m_line);
			case kind::triangle: return batch.set_triangle(item, m_triangle);
			case kind::image: return batch.set_image(item, m_image);
			default: return batch.set_text(item, m_string, m_text);
			}
		}

		void move(float dx, float dy) {
			for (auto* bounds : { &m_fill.m_bounds, &m_outline.m_bounds, &m_rounded.m_bounds, &m_image.m_bounds })
				*bounds = s_rectf::from_edges(bounds->m_left + dx, bounds->m_top + dy, bounds->m_right + dx, bounds->m_bottom + dy);
			for (auto* point : { &m_line.m_start, &m_line.m_end, &m_triangle.m_p1, &m_triangle.m_p2, &m_triangle.m_p3, &m_text.m_pos })
				*point = { point->m_x + dx, point->m_y + dy };
		}

		void fade(float opacity) {
			for (auto* color : { &m_fill.m_color, &m_outline.m_color, &m_rounded.m_color, &m_rounded.m_border_color, &m_line.m_color, &m_triangle.m_color, &m_image.m_tint, &m_text.m_color })
				color->m_a *= opacity;
			if (m_rounded.m_bottom_color)
				m_rounded.m_bottom_color->m_a *= opacity;
		}
	};

	class c_random {
	public:
		explicit c_random(unsigned seed) : m_engine(seed) {}
		uint32_t pick(uint32_t n) { return static_cast<uint32_t>(m_engine() % n); }
		bool once_in(uint32_t n) { return pick(n) == 0; }
		// eighths, so that adding a whole offset is exact
		float between(int low, int high) { return static_cast<float>(low) + static_cast<float>(pick(static_cast<uint32_t>(high - low) * 8)) / 8.f; }
		float unit() { return static_cast<float>(pick(256)) / 255.f; }
		s_color color() { return { unit(), unit(), unit(), unit() }; }

	private:
		std::mt19937 m_engine;
	};

	constexpr const char* texts[] = { "Offline", "Online", "Hamburg gyjpq", "two\nlines", "a\tb", "caf\xC3\xA9 \xE2\x82\xAC", "  ", "", "x" };

	s_item make_item(c_random& random, const c_fixture& fixture, kind which, bool snapped, int low = 150, int high = 420) {
		s_item item;
		item.m_kind = which;
		const auto snap = snapped || random.once_in(2) ? pixel_snap::nearest : pixel_snap::none;
		const auto point = [&] { return s_pointf(random.between(low, high), random.between(low, high)); };
		const auto start = point();
		const auto bounds = s_rectf::from_extent(start, { random.between(-40, 90), random.between(-40, 90) });
		const float rotation = random.once_in(3) ? random.between(-7, 7) : 0.f;

		item.m_fill = { bounds, random.color(), rotation, snap };
		item.m_outline.m_bounds = bounds;
		item.m_outline.m_color = random.color();
		item.m_outline.m_width = random.between(1, 5);
		item.m_outline.m_rotation_radians = rotation;
		item.m_outline.m_snap = snap;
		item.m_rounded.m_bounds = bounds;
		item.m_rounded.m_color = random.color();
		item.m_rounded.m_radii = { random.between(0, 9), random.between(0, 9), random.between(0, 60), 0.f };
		if (random.once_in(2))
			item.m_rounded.m_bottom_color = random.color();
		item.m_rounded.m_border_width = random.once_in(2) ? random.between(1, 4) : 0.f;
		item.m_rounded.m_border_color = random.color();
		item.m_rounded.m_rotation_radians = rotation;
		item.m_rounded.m_snap = snap;
		item.m_line = { start, random.once_in(9) ? start : point(), random.color(), random.between(0, 5) + 0.25f, snap };
		item.m_triangle = { start, point(), point(), random.color(), snap };
		item.m_image = { fixture.m_images[random.pick(2)], bounds, random.color(), snap };
		if (random.once_in(2))
			item.m_image.m_source = s_rectf::from_edges(random.between(0, 30), random.between(0, 14), random.between(31, 64), random.between(15, 32));
		item.m_text = { random.once_in(2) ? L"Segoe UI" : L"Verdana", 12.f + 4.f * static_cast<float>(random.pick(2)), start, random.color() };
		item.m_string = texts[random.pick(static_cast<uint32_t>(std::size(texts)))];
		if (random.once_in(12)) { // what every draw call refuses
			item.m_fill.m_color = item.m_outline.m_color = item.m_rounded.m_color = item.m_line.m_color = item.m_triangle.m_color = item.m_image.m_tint = item.m_text.m_color = bad_color;
		}
		return item;
	}
	s_item make_item(c_random& random, const c_fixture& fixture, bool snapped) {
		return make_item(random, fixture, static_cast<kind>(random.pick(static_cast<uint32_t>(kind::count))), snapped);
	}

	struct s_step {
		enum class what { item, push, pop } m_what = what::item;
		s_item m_item;
		s_rectf m_clip{};
	};
	using steps = std::vector<s_step>;

	steps make_steps(c_random& random, const c_fixture& fixture, bool snapped) {
		steps out;
		for (uint32_t left = 4 + random.pick(20); left; --left) {
			s_step step;
			const auto action = random.pick(10);
			if (action < 7) {
				step.m_item = make_item(random, fixture, snapped);
			} else if (action < 9) {
				step.m_what = s_step::what::push;
				step.m_clip = s_rectf::from_edges(random.between(110, 300), random.between(110, 300), random.between(280, 560), random.between(280, 560));
				if (random.once_in(12))
					std::swap(step.m_clip.m_left, step.m_clip.m_right);
			} else {
				step.m_what = s_step::what::pop;
			}
			out.push_back(step);
		}
		return out;
	}

	void fill(c_draw_batch& batch, const steps& content) {
		for (const auto& step : content) {
			if (step.m_what == s_step::what::item)
				step.m_item.add(batch);
			else if (step.m_what == s_step::what::push)
				batch.push_clip(step.m_clip);
			else
				batch.pop_clip();
		}
	}

	void draw(c_renderer& r, const steps& content) {
		int open = 0;
		for (const auto& step : content) {
			if (step.m_what == s_step::what::item) {
				step.m_item.draw(r);
			} else if (step.m_what == s_step::what::push) {
				r.push_clip_rect_f(step.m_clip);
				++open;
			} else if (open) {
				r.pop_clip_rect();
				--open;
			}
		}
		while (open--)
			r.pop_clip_rect();
	}

	// the box that the vertex shader lets the rasterizer look at
	s_rectf raster_box(const s_shape_instance& shape) {
		double x = std::abs(shape.size.x) / 2. + 1, y = std::abs(shape.size.y) / 2. + 1;
		if (shape.rotation != 0.f)
			x = y = std::sqrt(x * x + y * y);
		const double middle_x = shape.pos.x + shape.size.x / 2., middle_y = shape.pos.y + shape.size.y / 2.;
		return s_rectf::from_edges(float(middle_x - x), float(middle_y - y), float(middle_x + x), float(middle_y + y));
	}
	bool meets(const s_rectf& box, const s_rect& r) { return box.m_left < r.right && box.m_right > r.left && box.m_top < r.bottom && box.m_bottom > r.top; }

	// the draw calls one by one, without the items that lie outside of their clip
	s_draw_list drawn_singly(c_fixture& fixture, const steps& content, const std::function<void(c_renderer&)>& before = {}, const std::function<void(c_renderer&)>& after = {}, uint32_t* missing = nullptr) {
		s_draw_list out;
		uint32_t none = 0;
		const auto& list = fixture.open_list();
		const auto copy = [&](const std::function<void(c_renderer&)>& call, bool cull) {
			const size_t first = list.instances.size();
			if (call)
				call(fixture.m_renderer);
			// a text goes as a whole
			auto hull = first < list.instances.size() ? raster_box(list.instances[first]) : s_rectf();
			for (size_t i = first; i < list.instances.size(); ++i) {
				const auto each = raster_box(list.instances[i]);
				hull = s_rectf::from_edges((std::min)(hull.m_left, each.m_left), (std::min)(hull.m_top, each.m_top), (std::max)(hull.m_right, each.m_right), (std::max)(hull.m_bottom, each.m_bottom));
			}
			if (!cull || (first < list.instances.size() && meets(hull, list.cmds.back().scissor)))
				for (size_t i = first; i < list.instances.size(); ++i) {
					const auto type = list.instances[i].shape_type;
					out.push(list.instances[i], samples_texture(type) ? list.cmds.back().texture : texture_handle(0), list.cmds.back().scissor);
				}
			return list.instances.size() != first;
		};
		fixture.shot([&](c_renderer& r) {
			copy(before, false);
			int open = 0;
			for (const auto& step : content) {
				if (step.m_what == s_step::what::item) {
					const bool any = copy([&](c_renderer& each) { step.m_item.draw(each); }, true);
					if (any)
						continue;
					// drawn once more without a clip, which tells an invalid item from a hidden one
					r.begin_layer(9);
					const size_t size = list.instances.size();
					step.m_item.draw(r);
					const bool empty_text = step.m_item.m_kind == kind::text && (step.m_item.m_string.empty() || step.m_item.m_text.m_color.m_r <= 1.f);
					none += list.instances.size() == size && !empty_text;
					r.end_layer();
				} else if (step.m_what == s_step::what::push) {
					r.push_clip_rect_f(step.m_clip);
					++open;
				} else if (open) {
					r.pop_clip_rect();
					--open;
				}
			}
			while (open--)
				r.pop_clip_rect();
			copy(after, false);
		});
		if (missing)
			*missing = none;
		return out;
	}

	// the table of design section 4: every position of an instance and nothing else
	s_draw_list shifted(s_draw_list list, int dx, int dy, const s_rect& whole) {
		const float x = static_cast<float>(dx), y = static_cast<float>(dy);
		for (auto& shape : list.instances) {
			shape.pos = { shape.pos.x + x, shape.pos.y + y };
			if (shape.shape_type == line)
				shape.params = { shape.params.x + x, shape.params.y + y, shape.params.z + x, shape.params.w + y };
			if (shape.shape_type == triangle) {
				shape.uv = { shape.uv.x + x, shape.uv.y + y, shape.uv.z + x, shape.uv.w + y };
				shape.params = { shape.params.x + x, shape.params.y + y, 0.f, 0.f };
			}
		}
		for (auto& cmd : list.cmds)
			if (cmd.scissor != whole)
				cmd.scissor = { cmd.scissor.left + dx, cmd.scissor.top + dy, cmd.scissor.right + dx, cmd.scissor.bottom + dy };
		return list;
	}

	// one of each kind, all inside of the target
	std::vector<s_item> one_of_each(c_random& random, const c_fixture& fixture, bool snapped = false) {
		std::vector<s_item> out;
		for (int i = 0; i < int(kind::count); ++i) {
			auto item = make_item(random, fixture, kind(i), snapped);
			while (item.m_fill.m_color.m_r > 1.f || std::abs(item.m_fill.m_bounds.width()) < 4. || std::abs(item.m_fill.m_bounds.height()) < 4.)
				item = make_item(random, fixture, kind(i), snapped);
			item.m_string = "Offline";
			out.push_back(item);
		}
		return out;
	}
	s_draw_list drawn(c_fixture& fixture, const std::vector<s_item>& items) {
		return fixture.shot([&](c_renderer& r) {
			for (const auto& item : items)
				item.draw(r);
		});
	}
	std::vector<c_batch_item> add_all(c_draw_batch& batch, const std::vector<s_item>& items) {
		std::vector<c_batch_item> ids;
		for (const auto& item : items)
			ids.push_back(item.add(batch));
		return ids;
	}

	s_fill_desc box(float left, float top, float width = 8.f, float height = 8.f) {
		return { s_rectf::from_extent({ left, top }, { width, height }), {}, 0.f, pixel_snap::nearest };
	}
}

FGUI_TEST(draw_batch_same) {
	c_fixture fixture;
	auto& backend = fixture.backend();
	size_t shapes = 0, culled = 0, missing_total = 0;
	for (unsigned seed = 1; seed <= 2000; ++seed) {
		c_random random(seed);
		const bool snapped = random.once_in(2);
		const float scale = scales[random.pick(4)];
		FGUI_CHECK(fixture.m_renderer.set_dpi_scale(scale));
		const auto content = make_steps(random, fixture, snapped);
		c_draw_batch batch;
		fill(batch, content);

		// between other draws, sometimes inside of a clip of the renderer
		const s_rectf outer = s_rectf::from_edges(random.between(0, 260), random.between(0, 260), random.between(270, 700), random.between(270, 500));
		const bool clipped = random.once_in(2);
		const auto neighbour = make_item(random, fixture, kind(random.pick(uint32_t(kind::count))), snapped, 300, 320);
		const auto before = [&](c_renderer& r) {
			neighbour.draw(r);
			if (clipped)
				r.push_clip_rect_f(outer);
		};
		const auto after = [&](c_renderer& r) {
			if (clipped)
				r.pop_clip_rect();
			neighbour.draw(r);
		};
		uint32_t missing = 0;
		const auto expected = drawn_singly(fixture, content, before, after, &missing);
		const auto replayed = [&] {
			return fixture.shot([&](c_renderer& r) {
				before(r);
				r.draw_batch(batch);
				after(r);
			});
		};
		for (int round = 0; round < 2; ++round) {
			const bool equal = same(replayed(), expected) && batch.missing_items() == missing;
			if (!equal)
				std::printf("seed %u, round %d, scale %g: %u missing instead of %u\n", seed, round, scale, batch.missing_items(), missing);
			FGUI_CHECK(equal);
		}
		shapes += expected.instances.size();
		missing_total += missing;

		// an offset moves everything by the same whole number of pixels
		backend.m_width = backend.m_height = 4096;
		const s_pointf offset(random.between(0, 900), random.between(0, 900));
		const int dx = int(std::floor(double(offset.m_x) * scale + 0.5)), dy = int(std::floor(double(offset.m_y) * scale + 0.5));
		const auto still = drawn_singly(fixture, content);
		FGUI_CHECK(same(fixture.shot(batch, offset), shifted(still, dx, dy, { 0, 0, 4096, 4096 })));
		if (snapped && scale == 1.f) {
			auto moved = content;
			for (auto& step : moved) {
				step.m_item.move(float(dx), float(dy));
				auto& clip = step.m_clip;
				clip = s_rectf::from_edges(clip.m_left + float(dx), clip.m_top + float(dy), clip.m_right + float(dx), clip.m_bottom + float(dy));
			}
			FGUI_CHECK(same(fixture.shot(batch, { float(dx), float(dy) }), drawn_singly(fixture, moved)));
		}
		const auto all = fixture.shot([&](c_renderer& r) { draw(r, content); });
		culled += all.instances.size() - still.instances.size();
		backend.m_width = target_width;
		backend.m_height = target_height;
	}
	std::printf("2000 streams, %zu instances, %zu outside of their own clip, %zu items that draw nothing\n", shapes, culled, missing_total);
	FGUI_CHECK(culled > 1000 && missing_total > 1000);
}

FGUI_TEST(draw_batch_order) {
	c_fixture fixture;
	c_random random(7);
	const auto items = one_of_each(random, fixture);
	c_draw_batch batch;
	add_all(batch, items);
	const auto scene = [&](c_renderer& r, bool batched) {
		const auto content = [&] {
			if (batched)
				return r.draw_batch(batch);
			for (const auto& item : items)
				item.draw(r);
		};
		const auto single = [&](int i) { items[i].draw(r); };
		single(0);
		content();
		single(0);
		content(); // twice in a row
		content();
		r.begin_layer(2);
		content();
		r.begin_layer(1);
		single(7);
		content();
		r.end_layer();
		content();
		r.end_layer();
		content();
		r.merge_layers();
		content();
		single(8);
		r.begin_layer(3);
		content();
		r.end_layer();
	};
	const auto expected = fixture.shot([&](c_renderer& r) { scene(r, false); });
	FGUI_CHECK(same(fixture.shot([&](c_renderer& r) { scene(r, true); }), expected));

	// what has no texture joins the runs on both sides, and an image joins what follows it
	c_draw_batch plain;
	plain.add_quad(box(20, 20));
	const auto joined = fixture.shot([&](c_renderer& r) {
		r.draw_image(fixture.m_images[0], { 0, 0 }, { 8, 8 });
		r.draw_batch(plain);
		r.draw_image(fixture.m_images[0], { 8, 0 }, { 8, 8 });
	});
	FGUI_CHECK(joined.cmds.size() == 1 && joined.cmds[0].instance_count == 3);
	c_draw_batch pictures;
	pictures.add_quad(box(20, 20));
	pictures.add_image({ fixture.m_images[1], s_rectf::from_edges(40, 40, 60, 60) });
	const auto upgraded = fixture.shot([&](c_renderer& r) {
		r.draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
		r.draw_batch(pictures);
		r.draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 });
	});
	FGUI_CHECK(upgraded.cmds.size() == 1 && upgraded.cmds[0].instance_count == 4 && upgraded.cmds[0].texture == s_backend_access::resources(fixture.m_renderer).resolve(fixture.m_images[1]));

	c_draw_batch nothing;
	const auto alone = fixture.shot(nothing);
	FGUI_CHECK(alone.cmds.empty() && alone.instances.empty() && nothing.empty() && !nothing.missing_items());
}

FGUI_TEST(draw_batch_clips) {
	c_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const s_rect whole{ 0, 0, target_width, target_height };
	c_draw_batch batch;
	const auto mark = [&](int i) { batch.add_quad(box(20.f + float(i), 20.f, 60.f, 60.f)); };
	batch.pop_clip(); // one too many
	mark(0);
	batch.push_clip(s_rectf::from_edges(10.25f, 10.5f, 60.75f, 70.f));
	mark(1);
	batch.push_clip(s_rectf::from_edges(30, 0, 200, 50));
	mark(2);
	batch.pop_clip();
	mark(3);
	batch.push_clip(s_rectf::from_edges(60, 10, 30, 50)); // reversed
	mark(4);
	batch.push_clip(s_rectf::from_edges(0, 0, 100, 100)); // inside of nothing
	mark(5);
	batch.pop_clip();
	batch.pop_clip();
	batch.push_clip(s_rectf::from_edges(500, 500, 600, 600)); // nothing in common with the one around it
	mark(6);
	batch.pop_clip();
	batch.pop_clip();
	batch.pop_clip();
	mark(7);
	batch.push_clip(s_rectf::from_edges(not_a_number, 0, 500, 500));
	mark(8);
	batch.pop_clip();
	batch.push_clip(s_rectf::from_edges(-3e9f, -3e9f, 3e9f, 40)); // farther than any target
	mark(9); // left open

	struct s_seen {
		float m_x;
		s_rect m_scissor;
	};
	const auto check = [&](const s_draw_list& list, const std::vector<s_seen>& expected) {
		std::vector<s_seen> got;
		for (const auto& cmd : list.cmds)
			for (uint32_t i = 0; i < cmd.instance_count; ++i)
				got.push_back({ list.instances[cmd.first_instance + i].pos.x, cmd.scissor });
		for (const auto& each : got)
			std::printf("%g in %d %d %d %d\n", each.m_x, each.m_scissor.left, each.m_scissor.top, each.m_scissor.right, each.m_scissor.bottom);
		FGUI_CHECK(std::equal(got.begin(), got.end(), expected.begin(), expected.end(), [](const s_seen& a, const s_seen& b) { return a.m_x == b.m_x && a.m_scissor == b.m_scissor; }));
	};
	const s_rect outer{ 10, 10, 61, 70 };
	check(fixture.shot(batch), { { 20, whole }, { 21, outer }, { 22, { 30, 10, 61, 50 } }, { 23, outer }, { 27, whole }, { 29, { 0, 0, target_width, 40 } } });
	FGUI_CHECK(!batch.missing_items());

	// what is added later goes on in the open one
	mark(10);
	check(fixture.shot(batch, { 100, 5 }), { { 120, whole }, { 121, { 110, 15, 161, 75 } }, { 122, { 130, 15, 161, 55 } }, { 123, { 110, 15, 161, 75 } }, { 127, whole },
		{ 129, { 0, 0, target_width, 45 } }, { 130, { 0, 0, target_width, 45 } } });

	// cut by the clip of the renderer, which stays as it is, and by the target
	const auto cut = fixture.shot([&](c_renderer& r) {
		r.push_clip_rect({ 0, 0 }, { 50, 30 });
		r.draw_batch(batch, { -25, 0 });
		r.pop_clip_rect();
	});
	check(cut, { { -5, { 0, 0, 50, 30 } }, { -4, { 0, 10, 36, 30 } }, { -3, { 5, 10, 36, 30 } }, { -2, { 0, 10, 36, 30 } }, { 2, { 0, 0, 50, 30 } }, { 4, { 0, 0, 50, 30 } }, { 5, { 0, 0, 50, 30 } } });
	const auto hidden = fixture.shot([&](c_renderer& r) {
		r.push_clip_rect({ 0, 0 }, { 0, 0 });
		r.draw_batch(batch);
	});
	FGUI_CHECK(hidden.instances.empty() && hidden.cmds.empty());

	// clear forgets the open clip as well
	batch.clear();
	mark(0);
	check(fixture.shot(batch), { { 20, whole } });
	batch.push_clip(s_rectf::from_edges(5, 5, 40, 40));
	mark(1);
	check(fixture.shot(batch), { { 20, whole }, { 21, { 5, 5, 40, 40 } } });
	batch.clear();
	mark(0);
	FGUI_CHECK(renderer.set_dpi_scale(1.5f));
	batch.push_clip(s_rectf::from_edges(10, 10, 31, 31));
	mark(1);
	check(fixture.shot(batch), { { 30, whole }, { 32, { 15, 15, 46, 46 } } });
}

namespace {
	// what pixel.hlsl gives a pixel, 0 where it draws nothing
	double coverage(const s_shape_instance& shape, int x, int y) {
		const double px = x + 0.5, py = y + 0.5;
		const double w = std::abs(shape.size.x), h = std::abs(shape.size.y);
		const double middle_x = shape.pos.x + shape.size.x / 2., middle_y = shape.pos.y + shape.size.y / 2.;
		const double c = std::cos(shape.rotation), s = std::sin(shape.rotation);
		const double local_x = (px - middle_x) * c + (py - middle_y) * s + w / 2, local_y = -(px - middle_x) * s + (py - middle_y) * c + h / 2;
		const double inside = (std::min)((std::min)(local_x, w - local_x), (std::min)(local_y, h - local_y));
		const auto length = [](double a, double b) { return std::sqrt(a * a + b * b); };
		if (shape.shape_type == line) {
			const auto& p = shape.params;
			const double bx = p.z - p.x, by = p.w - p.y, dot = bx * bx + by * by;
			const double t = dot > 0 ? std::clamp(((px - p.x) * bx + (py - p.y) * by) / dot, 0., 1.) : 0.;
			return (std::max)(shape.stroke_width, 1.f) / 2. - length(px - p.x - bx * t, py - p.y - by * t) + 0.5;
		}
		if (shape.shape_type == triangle) {
			const double p[3][2] = { { shape.uv.x, shape.uv.y }, { shape.uv.z, shape.uv.w }, { shape.params.x, shape.params.y } };
			const double area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);
			double nearest = 1e9;
			for (int i = 0; i < 3; ++i) {
				const auto &a = p[i], &b = p[(i + 1) % 3];
				const double cross = (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]);
				nearest = (std::min)(nearest, (area > 0 ? cross : -cross) / length(b[0] - a[0], b[1] - a[1]));
			}
			// the rasterizer only gets the box
			return inside > 0 ? nearest + 0.5 : 0;
		}
		if (samples_texture(shape.shape_type))
			return inside;
		if (shape.shape_type == 2 || shape.shape_type == circle_outline) {
			const double rx = w / 2, ry = h / 2, ex = local_x - rx, ey = local_y - ry;
			const double k = length(ex / rx, ey / ry), g = length(ex / (rx * rx), ey / (ry * ry));
			return inside > -1 ? (g > 0 ? (1 - k) * k / g : (std::min)(rx, ry)) + 0.5 : 0;
		}
		return inside + 0.5;
	}
}

FGUI_TEST(draw_batch_culled) {
	c_fixture fixture;
	const s_rect clip{ 300, 300, 330, 330 };
	size_t touching = 0, away = 0;
	for (unsigned seed = 1; seed <= 6000; ++seed) {
		c_random random(seed);
		const auto which = kind(seed % uint32_t(kind::count));
		// around the clip, so that most of them end near one of its edges
		auto item = make_item(random, fixture, which, false, 235, 340);
		c_draw_batch batch;
		item.add(batch);
		s_shape_instance shape;
		std::vector<s_shape_instance> all = fixture.shot([&](c_renderer& r) { item.draw(r); }).instances;
		const auto seen = fixture.shot([&](c_renderer& r) {
			r.push_clip_rect({ clip.left, clip.top }, { clip.right - clip.left, clip.bottom - clip.top });
			r.draw_batch(batch);
			r.pop_clip_rect();
		}).instances;
		if (all.empty())
			continue;

		bool visible = false;
		for (const auto& each : all)
			for (int y = clip.top; y < clip.bottom && !visible; ++y)
				for (int x = clip.left; x < clip.right && !visible; ++x)
					visible = coverage(each, x, y) > 0;
		touching += visible;
		if (visible && seen.empty())
			std::printf("seed %u, type %u at (%g,%g) %gx%g turned by %g was left out\n", seed, all[0].shape_type, all[0].pos.x, all[0].pos.y, all[0].size.x, all[0].size.y, all[0].rotation);
		FGUI_CHECK(!visible || seen.size() == all.size());
		away += seen.empty();
	}
	std::printf("%zu items touch the clip, %zu were left out\n", touching, away);
	FGUI_CHECK(touching > 1000 && away > 1000);

	// each edge to the pixel. antialiasing reaches one pixel out, so a box that ends at the clip is still copied
	const auto count = [&](const s_fill_desc& desc) {
		c_draw_batch batch;
		batch.add_quad(desc);
		return fixture.shot([&](c_renderer& r) {
			r.push_clip_rect({ 300, 300 }, { 30, 30 });
			r.draw_batch(batch);
		}).instances.size();
	};
	FGUI_CHECK(count(box(292, 310)) == 1 && count(box(291, 310)) == 0 && count(box(330, 310)) == 1 && count(box(331, 310)) == 0);
	FGUI_CHECK(count(box(310, 292)) == 1 && count(box(310, 291)) == 0 && count(box(310, 330)) == 1 && count(box(310, 331)) == 0);

	// a turned bar reaches where its box does not, a mirrored image to the left of its position
	auto bar = box(215, 311, 200, 4);
	bar.m_bounds = s_rectf::from_edges(215, 211, 415, 215);
	FGUI_CHECK(count(bar) == 0);
	bar.m_rotation_radians = 1.5707964f;
	FGUI_CHECK(count(bar) == 1);
	c_draw_batch mirrored;
	mirrored.add_image({ fixture.m_images[0], s_rectf::from_edges(340, 340, 320, 320) });
	mirrored.add_line({ { 100, 100 }, { 700, 550 } });
	const auto both = fixture.shot([&](c_renderer& r) {
		r.push_clip_rect({ 300, 300 }, { 30, 30 });
		r.draw_batch(mirrored);
	});
	FGUI_CHECK(both.instances.size() == 2);
}

namespace {
#ifdef _DEBUG
	size_t live_bytes() {
		_CrtMemState state;
		_CrtMemCheckpoint(&state);
		return state.lSizes[_NORMAL_BLOCK];
	}
#endif
}

FGUI_TEST(draw_batch_changes) {
	c_fixture fixture;
	c_draw_batch batch, other;
	for (unsigned seed = 1; seed <= 40; ++seed) {
		c_random random(seed);
		auto items = one_of_each(random, fixture);
		const auto original = items;
		batch.clear();
		const auto ids = add_all(batch, items);
		other.clear();
		const auto others = add_all(other, items);
		FGUI_CHECK(batch.size() == items.size() && same(fixture.shot(batch), drawn(fixture, items)));
		for (size_t i = 0; i < items.size(); ++i) {
			auto replacement = one_of_each(random, fixture)[i];
			replacement.m_string = texts[seed % std::size(texts)];
			for (size_t k = 0; k < items.size(); ++k)
				FGUI_CHECK(replacement.set(batch, ids[k]) == (k == i)); // another kind is refused
			FGUI_CHECK(!replacement.set(batch, others[i]) && !replacement.set(batch, {}));
			items[i] = replacement;
			FGUI_CHECK(same(fixture.shot(batch), drawn(fixture, items)));
		}
		FGUI_CHECK(same(fixture.shot(other), drawn(fixture, original)));
	}

	batch.clear();
	c_random random(3);
	auto items = one_of_each(random, fixture);
	const auto ids = add_all(batch, items);
	auto& text = items[size_t(kind::text)];
	const auto text_id = ids[size_t(kind::text)];
	for (const char* string : { "Offline", "Online", "Offline and more than there was room for", "O", "", "   ", "Offline", "Offline" }) {
		text.m_string = string;
		FGUI_CHECK(batch.set_text(text_id, string) && same(fixture.shot(batch), drawn(fixture, items)) && !batch.missing_items());
	}
	FGUI_CHECK(!batch.set_text(ids[0], "x") && !batch.set_text({}, "x"));

	// hidden, changed while hidden, shown again. visibility and clip survive a change
	for (size_t i = 0; i < items.size(); ++i) {
		FGUI_CHECK(batch.set_visible(ids[i], false));
		auto rest = items;
		rest.erase(rest.begin() + std::ptrdiff_t(i));
		FGUI_CHECK(same(fixture.shot(batch), drawn(fixture, rest)));
		items[i] = one_of_each(random, fixture)[i];
		FGUI_CHECK(items[i].set(batch, ids[i]) && same(fixture.shot(batch), drawn(fixture, rest)));
		FGUI_CHECK(batch.set_visible(ids[i], true) && same(fixture.shot(batch), drawn(fixture, items)));
	}
	c_draw_batch clipped;
	clipped.push_clip(s_rectf::from_edges(0, 0, 30, 30));
	const auto inside = clipped.add_quad(box(10, 10));
	fixture.shot(clipped);
	FGUI_CHECK(clipped.set_quad(inside, box(12, 12)) && fixture.shot(clipped).cmds.at(0).scissor == s_rect({ 0, 0, 30, 30 }));

	// ids
	const auto before_clear = ids[0];
	FGUI_CHECK(before_clear && before_clear == ids[0] && before_clear != ids[1] && !c_batch_item() && c_batch_item() == c_batch_item());
	batch.add_quad({});
	fixture.shot(batch);
	FGUI_CHECK(batch.missing_items() == 1);
	batch.clear();
	FGUI_CHECK(batch.empty() && !batch.missing_items() && !batch.set_visible(before_clear, false) && !batch.set_quad(before_clear, box(0, 0)));
	const auto first = batch.add_quad(box(0, 0));
	FGUI_CHECK(first != before_clear && !batch.set_quad(before_clear, box(5, 5)) && !batch.set_visible({}, true));
	FGUI_CHECK(fixture.shot(batch).instances.at(0).pos.x == 0);

#ifdef _DEBUG
	// changes back and forth do not pile up
	c_draw_batch busy;
	std::vector<c_batch_item> rows;
	const std::string longest(120, 'x');
	for (int i = 0; i < 20; ++i)
		rows.push_back(busy.add_text(longest, { L"Verdana", 12, { 1, float(i * 20) } }));
	fixture.shot(busy);
	const size_t start = live_bytes();
	size_t most = 0;
	for (int i = 0; i < 10000; ++i) {
		busy.set_text(rows[size_t(i) % rows.size()], std::string_view(longest).substr(0, size_t(i * 7) % 120));
		fixture.m_renderer.begin_frame();
		fixture.m_renderer.draw_batch(busy);
		fixture.m_renderer.abandon_frame();
		if (i % 100 == 0)
			most = (std::max)(most, live_bytes());
	}
	// three times what is live, and what always may stay
	const size_t bound = (3 * longest.size() * rows.size() + 1024) * sizeof(s_shape_instance);
	std::printf("10000 changes: %zu bytes more at most, %zu allowed\n", most > start ? most - start : 0, bound);
	FGUI_CHECK(most < start + bound);
#endif
}

// after long texts the room they leave is given back
FGUI_TEST(draw_batch_shrinks) {
#ifdef _DEBUG
	c_fixture fixture;
	c_draw_batch batch;
	std::vector<c_batch_item> ids;
	const std::string longest(1000, 'x');
	const auto refill = [&] {
		batch.clear();
		ids.clear();
		for (int i = 0; i < 40; ++i)
			ids.push_back(batch.add_text(longest, { L"Verdana", 12, { 1, float(i * 12) } }));
		batch.add_quad(box(0, 0));
		fixture.shot(batch);
	};
	// what was there at another scale does not count
	refill();
	for (const float scale : { 1.25f, 1.f }) {
		FGUI_CHECK(fixture.m_renderer.set_dpi_scale(scale));
		fixture.shot(batch);
	}
	const size_t start = live_bytes();
	std::vector<s_item> items;
	for (size_t i = 0; i < ids.size(); ++i) {
		batch.set_text(ids[i], "ab");
		s_item item;
		item.m_kind = kind::text;
		item.m_string = "ab";
		item.m_text = { L"Verdana", 12, { 1, float(i * 12) } };
		items.push_back(item);
	}
	items.emplace_back().m_fill = box(0, 0);
	const auto expected = drawn(fixture, items);
	FGUI_CHECK(same(fixture.shot(batch), expected) && same(fixture.shot(batch), expected));
	const size_t end = live_bytes();
	std::printf("%zu bytes given back\n", start > end ? start - end : 0);
	FGUI_CHECK(start > end && start - end > 30000 * sizeof(s_shape_instance));
	// and the places are right for what comes next
	FGUI_CHECK(batch.set_text(ids[3], "longer than before"));
	items[3].m_string = "longer than before";
	const auto longer = drawn(fixture, items);
	FGUI_CHECK(same(fixture.shot(batch), longer));

	// long texts that get short together with another scale
	for (const auto& id : ids)
		batch.set_text(id, longest);
	fixture.shot(batch);
	for (size_t i = 0; i < 15; ++i)
		batch.set_text(ids[i], "ab");
	fixture.shot(batch);
	for (const auto& id : ids)
		batch.set_text(id, "ab");
	items[3].m_string = "ab";
	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.25f));
	const auto larger = drawn(fixture, items);
	FGUI_CHECK(same(fixture.shot(batch), larger) && same(fixture.shot(batch), larger));

	// nor what was there before a clear
	refill();
	refill();
	const size_t filled = live_bytes();
	for (const auto& id : ids)
		batch.set_text(id, "ab");
	FGUI_CHECK(same(fixture.shot(batch), larger));
	const size_t left = live_bytes();
	FGUI_CHECK(filled > left && filled - left > 30000 * sizeof(s_shape_instance));
#else
	FGUI_SKIP("the size of the heap needs the debug library");
#endif
}

FGUI_TEST(draw_batch_copies) {
	c_fixture fixture;
	c_random random(11);
	auto items = one_of_each(random, fixture);
	c_draw_batch batch;
	std::vector<c_batch_item> ids;
	{
		// neither the family nor the text outlives the call
		std::wstring family = L"Verdana";
		std::string string = "Offline";
		auto& text = items[size_t(kind::text)];
		text.m_text.m_family = L"Verdana";
		ids = add_all(batch, items);
		auto borrowed = text;
		borrowed.m_text.m_family = family.c_str();
		FGUI_CHECK(batch.set_text(ids[size_t(kind::text)], string, borrowed.m_text));
		family.assign(7, L'?');
		string.assign(7, '?');
	}
	const auto expected = drawn(fixture, items);
	c_draw_batch early(batch); // before anything was converted
	FGUI_CHECK(same(fixture.shot(batch), expected) && same(fixture.shot(early), expected));

	c_draw_batch copy(batch), assigned;
	const auto lost = assigned.add_quad(box(0, 0));
	assigned = batch;
	FGUI_CHECK(!assigned.set_quad(lost, box(1, 1)) && same(fixture.shot(copy), expected) && same(fixture.shot(assigned), expected));

	// the ids name the same item in each, a change stays in the one it was made in
	auto changed = items;
	changed[0].m_fill = box(5, 5);
	FGUI_CHECK(copy.set_quad(ids[0], changed[0].m_fill) && copy.set_visible(ids[1], false));
	changed.erase(changed.begin() + 1);
	const auto other = drawn(fixture, changed);
	FGUI_CHECK(same(fixture.shot(copy), other) && same(fixture.shot(batch), expected));

	auto& self = assigned;
	assigned = self;
	FGUI_CHECK(same(fixture.shot(assigned), expected));

	const auto check_empty = [&](c_draw_batch& left) {
		FGUI_CHECK(left.empty() && !left.size() && !left.missing_items() && !left.set_quad(ids[0], box(1, 1)) && fixture.shot(left).instances.empty());
		const auto id = left.add_quad(box(3, 3)); // usable like a new one, without a clip that was open
		const auto list = fixture.shot(left);
		FGUI_CHECK(list.instances.size() == 1 && list.cmds[0].scissor == s_rect({ 0, 0, target_width, target_height }) && id != ids[0]);
	};
	batch.push_clip(s_rectf::from_edges(0, 0, 1, 1));
	copy.push_clip(s_rectf::from_edges(0, 0, 1, 1));
	c_draw_batch moved(std::move(batch));
	FGUI_CHECK(same(fixture.shot(moved), expected) && moved.set_quad(ids[0], items[0].m_fill));
	check_empty(batch);
	moved = std::move(copy);
	FGUI_CHECK(same(fixture.shot(moved), other));
	check_empty(copy);
	auto& same_one = moved;
	moved = std::move(same_one);
	FGUI_CHECK(same(fixture.shot(moved), other) && moved.set_visible(ids[1], true));
}

// from before a copy an id fits both batches, from after it only the one that made it
FGUI_TEST(draw_batch_ids) {
	c_fixture fixture;
	using places = std::vector<float>;
	const auto shown = [&](c_draw_batch& batch) {
		places out;
		for (const auto& shape : fixture.shot(batch).instances)
			out.push_back(shape.pos.x);
		return out;
	};
	const auto refused = [&](c_draw_batch& batch, c_batch_item id) {
		const auto before = shown(batch);
		return !batch.set_quad(id, box(700, 500)) && !batch.set_visible(id, false) && shown(batch) == before;
	};

	c_draw_batch a;
	const auto first = a.add_quad(box(10, 10));
	const auto label = a.add_text("x", { L"Verdana", 12, { 50, 10 } });
	FGUI_CHECK(a.set_visible(label, false));
	c_draw_batch b(a);
	FGUI_CHECK(b.set_quad(first, box(20, 10)) && shown(a) == places({ 10 }) && shown(b) == places({ 20 }));
	FGUI_CHECK(a.set_quad(first, box(30, 10)) && b.set_quad(first, box(21, 10)) && shown(a) == places({ 30 }) && shown(b) == places({ 21 })); // still known after a change
	FGUI_CHECK(a.set_text(label, "y") && b.set_text(label, "z") && b.set_visible(label, false));

	const auto of_a = a.add_quad(box(100, 10)), of_b = b.add_quad(box(200, 10));
	FGUI_CHECK(of_a != of_b && refused(b, of_a) && refused(a, of_b));
	FGUI_CHECK(a.set_quad(of_a, box(101, 10)) && b.set_quad(of_b, box(201, 10)) && shown(a) == places({ 30, 101 }) && shown(b) == places({ 21, 201 }));

	// a copy of the copy takes what that one knew
	c_draw_batch c(b);
	const auto later = b.add_quad(box(300, 10));
	c.add_quad(box(400, 10));
	FGUI_CHECK(c.set_quad(first, box(22, 10)) && c.set_quad(of_b, box(202, 10)) && refused(c, of_a) && refused(c, later));
	FGUI_CHECK(shown(b) == places({ 21, 201, 300 }) && shown(c) == places({ 22, 202, 400 }));

	// the same for an assignment, and what was in there before is gone
	c_draw_batch d;
	const auto lost = d.add_quad(box(1, 1));
	d.add_quad(box(2, 1));
	d = a;
	FGUI_CHECK(refused(d, lost) && d.set_quad(first, box(31, 10)) && d.set_quad(of_a, box(102, 10)));
	const auto after_a = a.add_quad(box(500, 10)), after_d = d.add_quad(box(600, 10));
	FGUI_CHECK(refused(d, after_a) && refused(a, after_d) && a.set_quad(after_a, box(501, 10)) && d.set_quad(after_d, box(601, 10)));
	auto& self = d;
	d = self;
	FGUI_CHECK(d.set_quad(first, box(32, 10)) && d.set_quad(after_d, box(602, 10)) && shown(d) == places({ 32, 102, 602 }));

	// a move takes all of them along
	c_draw_batch e(std::move(d));
	const auto of_d = d.add_quad(box(5, 5));
	FGUI_CHECK(e.set_quad(first, box(33, 10)) && e.set_quad(after_d, box(603, 10)) && refused(e, of_d) && !d.set_quad(first, box(0, 0)) && shown(d) == places({ 5 }));

	// clear only ends those of its own batch
	b.clear();
	const auto fresh = b.add_quad(box(7, 10));
	b.add_quad(box(8, 10));
	FGUI_CHECK(refused(b, first) && refused(b, of_b) && refused(b, later) && refused(a, fresh) && refused(c, fresh) && b.set_quad(fresh, box(9, 10)));
	FGUI_CHECK(a.set_quad(first, box(34, 10)) && c.set_quad(of_b, box(203, 10)) && shown(b) == places({ 9, 8 }));

	// a clip that is open goes on in the copy
	c_draw_batch open;
	open.push_clip(s_rectf::from_edges(0, 0, 90, 90));
	c_draw_batch goes_on(open);
	goes_on.add_quad(box(3, 3));
	FGUI_CHECK(fixture.shot(goes_on).cmds.at(0).scissor == s_rect({ 0, 0, 90, 90 }) && fixture.shot(open).instances.empty());
}

FGUI_TEST(draw_batch_remove) {
	c_fixture fixture;
	c_draw_batch batch;
	batch.push_clip(s_rectf::from_edges(0, 0, 80, 80));
	const auto only = batch.add_quad(box(1, 1));
	FGUI_CHECK(!batch.remove({}) && batch.remove(only) && batch.empty() && batch.size() == 0);
	FGUI_CHECK(fixture.shot(batch).instances.empty());
	const auto first = batch.add_quad(box(2, 2));
	FGUI_CHECK(first != only && !batch.remove(only) && !batch.set_quad(only, {}) && !batch.set_visible(only, true));
	FGUI_CHECK(fixture.shot(batch).cmds.at(0).scissor == s_rect({ 0, 0, 80, 80 }));
	const auto label = batch.add_text("x", { L"Verdana", 12, { 10, 10 } });
	FGUI_CHECK(batch.set_visible(label, false));
	c_draw_batch copy(batch);
	FGUI_CHECK(batch.remove(first) && batch.set_text(label, "y") && batch.set_visible(label, true));
	FGUI_CHECK(copy.remove(label) && !copy.set_text(label, "z") && copy.set_quad(first, box(3, 3)));
	const auto here = batch.add_quad(box(4, 4)), there = copy.add_quad(box(5, 5));
	FGUI_CHECK(here != there && !copy.remove(here) && !batch.remove(there) && !batch.remove(first));
	FGUI_CHECK(fixture.shot(copy).instances.at(0).pos.x == 3 && fixture.shot(batch).instances.at(1).pos.x == 4);
	copy = batch;
	c_draw_batch moved(std::move(batch));
	FGUI_CHECK(!batch.remove(here) && moved.remove(label) && copy.remove(here) && !copy.remove(there));
	FGUI_CHECK(moved.set_quad(here, box(6, 6)) && fixture.shot(moved).instances.at(0).pos.x == 6);
	FGUI_CHECK(copy.set_text(label, "zz") && fixture.shot(copy).instances.size() == 2);
	const auto added = moved.add_quad(box(7, 7));
	FGUI_CHECK(added != only && !moved.remove(only) && !copy.remove(added));
	batch = std::move(moved);
	FGUI_CHECK(batch.remove(here) && !moved.remove(here) && batch.remove(added) && fixture.shot(batch).instances.empty());
	batch.clear();
	FGUI_CHECK(batch.add_quad(box(7, 7)) != first && !batch.remove(first) && !batch.remove(here));
}

FGUI_TEST(draw_batch_remove_replay) {
	c_fixture fixture, other;
	c_draw_batch batch;
	const auto outer = s_rectf::from_edges(0, 0, 150, 100), inner = s_rectf::from_edges(10, 10, 220, 90);
	const auto first = batch.add_quad(box(1, 1));
	batch.push_clip(s_rectf::from_edges(0, 0, 80, 60));
	batch.push_clip(inner);
	const auto text = batch.add_text("x", { L"Verdana", 12, { 10, 10 } });
	batch.pop_clip();
	batch.pop_clip();
	batch.push_clip(outer);
	batch.push_clip(inner);
	const auto last = batch.add_quad(box(20, 20));
	const auto image = batch.add_image({ fixture.m_images[0], inner });
	const auto waiting = batch.add_text("x", { L"No such family", 12 });
	const auto during = fixture.shot([&](c_renderer& r) {
		r.draw_batch(batch);
		FGUI_CHECK(batch.missing_items() == 1 && batch.set_quad(last, box(30, 30)));
		FGUI_CHECK(batch.set_text(text, "pending") && batch.set_quad(first, box(2, 2)));
		FGUI_CHECK(batch.remove(text) && batch.remove(waiting) && batch.remove(image));
		FGUI_CHECK(batch.size() == 2 && !batch.set_text(text, "x") && !batch.set_image(image, {}));
		r.draw_batch(batch);
	});
	FGUI_CHECK(during.instances.size() == 6 && during.instances[1].shape_type == text_quad && during.instances[3].shape_type == image_quad);
	FGUI_CHECK(!batch.missing_items() && during.instances[4].pos.x == 2 && during.instances[5].pos.x == 30);
	FGUI_CHECK(during.cmds.back().scissor == s_rect({ 10, 10, 150, 90 }));
	fixture.m_renderer.unload_image(fixture.m_images[0]);
	fixture.m_renderer.unload_font(fixture.m_renderer.get_font(L"Verdana", 12));
	batch.add_circle(box(40, 40));
	batch.pop_clip();
	batch.add_quad(box(50, 50));
	batch.pop_clip();
	batch.add_quad(box(60, 60));
	for (auto* target : { &fixture, &other, &fixture }) {
		const auto uploads = target->backend().m_uploads;
		for (const float scale : scales) {
			FGUI_CHECK(target->m_renderer.set_dpi_scale(scale) && batch.set_quad(last, box(30, 30)));
			const auto expected = target->shot([&](c_renderer& r) {
				r.draw_quad_desc(box(2, 2));
				r.push_clip_rect_f(outer);
				r.push_clip_rect_f(inner);
				r.draw_quad_desc(box(30, 30));
				r.draw_circle_desc(box(40, 40));
				r.pop_clip_rect();
				r.draw_quad_desc(box(50, 50));
				r.pop_clip_rect();
				r.draw_quad_desc(box(60, 60));
			});
			FGUI_CHECK(same(target->shot(batch), expected) && same(target->shot(batch), expected));
			FGUI_CHECK(!batch.missing_items() && target->backend().m_uploads == uploads);
		}
	}
}

FGUI_TEST(draw_batch_remove_churn) {
	c_fixture fixture;
	c_draw_batch batch;
	const auto anchor = batch.add_quad(box(1, 1));
	const std::string long_text(4096, 'x');
	const auto text = batch.add_text(long_text, { L"Verdana", 12, { 10, 10 } });
	FGUI_CHECK(fixture.shot(batch).instances.size() == 1 + long_text.size());
#ifdef _DEBUG
	const size_t full = live_bytes();
#endif
	FGUI_CHECK(batch.remove(text));
#ifdef _DEBUG
	FGUI_CHECK(live_bytes() + long_text.size() <= full);
#endif
	FGUI_CHECK(fixture.shot(batch).instances.size() == 1);
#ifdef _DEBUG
	const size_t start = live_bytes();
	FGUI_CHECK(start + long_text.size() * sizeof(s_shape_instance) <= full);
#endif
	c_batch_item previous;
	for (int i = 0; i < 20000; ++i) {
		batch.push_clip(s_rectf::from_edges(0, 0, 50, 50));
		const auto fresh = batch.add_quad(box(3, 3));
		if (i % 2)
			batch.pop_clip();
		FGUI_CHECK(!batch.remove(previous) && batch.size() == 2 && batch.set_quad(anchor, box(2, 2)));
		if (i % 5 == 0)
			FGUI_CHECK(fixture.shot(batch).instances.size() == 2);
		FGUI_CHECK(batch.remove(fresh));
		if (!(i % 2))
			batch.pop_clip();
		previous = fresh;
	}
	FGUI_CHECK(batch.size() == 1 && !batch.remove(text) && fixture.shot(batch).instances.at(0).pos.x == 2);
#ifdef _DEBUG
	FGUI_CHECK(live_bytes() < start + 256 * 1024);
#endif
}

// what waits for the next draw is gone too
FGUI_TEST(draw_batch_cleared) {
	c_fixture fixture;
	c_draw_batch batch;
	c_batch_item last;
	for (int i = 0; i < 6; ++i)
		last = batch.add_quad(box(float(i * 10), 0));
	FGUI_CHECK(fixture.shot(batch).instances.size() == 6 && batch.set_quad(last, box(70, 70)));
	batch.clear();
	batch.add_quad(box(1, 1));
	const auto list = fixture.shot(batch);
	FGUI_CHECK(list.instances.size() == 1 && list.instances[0].pos.x == 1 && !batch.missing_items());

	// a text stays listed until its font is there
	batch.add_quad(box(9, 0));
	batch.add_text("x", { L"No such family", 12 });
	FGUI_CHECK(fixture.shot(batch).instances.size() == 2 && batch.missing_items() == 1);
	batch.clear();
	batch.add_quad(box(2, 2));
	FGUI_CHECK(fixture.shot(batch).instances.size() == 1 && !batch.missing_items());
}

// what public_api.md says about the offset
FGUI_TEST(draw_batch_offset) {
	c_fixture fixture;
	std::vector<s_item> items(3);
	items[0].m_fill = { s_rectf::from_extent({ 10.3f, 10.3f }, { 20.4f, 9.4f }), {}, 0.f, pixel_snap::nearest };
	items[1].m_kind = kind::text;
	items[1].m_string = "Offline";
	items[1].m_text = { L"Verdana", 12, { 10.3f, 40.3f } };
	items[2].m_fill = items[0].m_fill;
	items[2].m_fill.m_snap = pixel_snap::none;
	c_draw_batch batch;
	add_all(batch, items);
	const auto moved = [&](s_pointf offset, size_t count) {
		std::vector<s_item> out(items.begin(), items.begin() + std::ptrdiff_t(count));
		for (auto& item : out)
			item.move(offset.m_x, offset.m_y);
		return drawn(fixture, out);
	};
	for (const float scale : scales) {
		FGUI_CHECK(fixture.m_renderer.set_dpi_scale(scale));
		float snapped = 0.f, loose = 0.f;
		int beside = 0;
		for (int k = 0; k < 400; ++k) {
			const s_pointf offset(float(k) * 0.37f, float(k) * 0.11f);
			const auto got = fixture.shot(batch, offset), expected = moved(offset, items.size());
			FGUI_CHECK(got.instances.size() == expected.instances.size());
			float worst = 0.f;
			for (size_t i = 0; i < got.instances.size(); ++i) {
				const auto &a = got.instances[i].pos, &b = expected.instances[i].pos;
				const float distance = (std::max)(std::abs(a.x - b.x), std::abs(a.y - b.y));
				float& most = i + 1 == got.instances.size() ? loose : worst;
				most = (std::max)(most, distance);
			}
			snapped = (std::max)(snapped, worst);
			beside += worst > 0.f;
		}
		std::printf("scale %g: %d of 400 offsets beside the draw calls, at most %g pixels, %g if nothing snaps\n", scale, beside, snapped, loose);
		FGUI_CHECK(beside && snapped == 1.f && loose <= 0.501f);
	}
	// but not for a whole offset at scale 1
	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.f));
	batch.clear();
	add_all(batch, { items[0], items[1] });
	for (int k = 0; k < 200; ++k)
		FGUI_CHECK(same(fixture.shot(batch, { float(k), float(k / 2) }), moved({ float(k), float(k / 2) }, 2)));
}

FGUI_TEST(draw_batch_scale) {
	c_fixture fixture;
	c_random random(5);
	auto content = make_steps(random, fixture, false);
	s_step narrow;
	narrow.m_what = s_step::what::push;
	narrow.m_clip = s_rectf::from_edges(30, 30, 250.5f, 260);
	content.insert(content.begin(), narrow);
	c_draw_batch batch;
	fill(batch, content);
	for (const float scale : { 1.f, 1.5f, 1.f, 2.f, 1.25f, 1.f, 0.25f, 8.f }) {
		FGUI_CHECK(fixture.m_renderer.set_dpi_scale(scale));
		const auto expected = drawn_singly(fixture, content);
		FGUI_CHECK(same(fixture.shot(batch), expected) && same(fixture.shot(batch), expected));
	}

	// only the size of the target changes: nothing is converted, the clip follows
	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.f));
	c_draw_batch one;
	one.add_quad(box(0, 0));
	fixture.shot(one);
	fixture.backend().m_width = 90;
	FGUI_CHECK(fixture.shot(one).cmds.at(0).scissor == s_rect({ 0, 0, 90, target_height }));
}

FGUI_TEST(draw_batch_resources) {
	c_fixture fixture;
	auto& renderer = fixture.m_renderer;
	auto& backend = fixture.backend();
	c_draw_batch batch;
	const auto victim = fixture.load();
	const s_image_desc picture{ victim, s_rectf::from_edges(10, 10, 74, 42) };
	const auto id = batch.add_image(picture);
	batch.add_image({ fixture.m_images[0], s_rectf::from_edges(100, 10, 164, 42) });
	s_item text;
	text.m_kind = kind::text;
	text.m_text = { L"Segoe UI", 15, { 10, 60 } };
	text.m_string = "Offline";
	text.add(batch);
	const size_t letters = 7;
	FGUI_CHECK(fixture.shot(batch).instances.size() == 2 + letters && !batch.missing_items());

	// gone at once, also for the rest of the frame in which it was unloaded
	const auto slot = s_backend_access::resources(renderer).resolve(victim);
	const auto during = fixture.shot([&](c_renderer& r) {
		r.draw_batch(batch);
		r.unload_image(victim);
		r.draw_batch(batch);
	});
	FGUI_CHECK(during.instances.size() == 3 + 2 * letters && during.cmds.at(0).texture == slot && batch.missing_items() == 1);

	// its texture slot has a new owner now, which must not show
	const auto stranger = fixture.load();
	FGUI_CHECK(s_backend_access::resources(renderer).resolve(stranger) == slot);
	for (int i = 0; i < 2; ++i) {
		const auto list = fixture.shot(batch);
		FGUI_CHECK(list.instances.size() == 1 + letters && batch.missing_items() == 1);
		for (const auto& cmd : list.cmds)
			FGUI_CHECK(cmd.texture != slot);
	}
	auto replacement = picture;
	replacement.m_image = stranger;
	FGUI_CHECK(batch.set_image(id, replacement) && fixture.shot(batch).cmds.at(0).texture == slot && !batch.missing_items());

	// a font comes back by itself, with one upload, also if its slot went to an image meanwhile
	const auto font = renderer.get_font(L"Segoe UI", 15);
	const auto uploads = backend.m_uploads;
	const auto font_slot = s_backend_access::resources(renderer).resolve(font);
	renderer.unload_font(font);
	const auto squatter = fixture.load();
	FGUI_CHECK(s_backend_access::resources(renderer).resolve(squatter) == font_slot);
	const auto again = fixture.shot(batch);
	FGUI_CHECK(again.instances.size() == 2 + letters && backend.m_uploads == uploads + 2 && again.cmds.back().texture != font_slot);
	FGUI_CHECK(again.cmds.back().texture == s_backend_access::resources(renderer).resolve(renderer.get_font(L"Segoe UI", 15)));
	fixture.shot(batch);
	FGUI_CHECK(backend.m_uploads == uploads + 2);

	// no uploads for a while
	renderer.unload_font(renderer.get_font(L"Segoe UI", 15));
	backend.stop_uploads(true);
	for (int i = 0; i < 2; ++i)
		FGUI_CHECK(fixture.shot(batch).instances.size() == 2 && batch.missing_items() == 1);
	backend.stop_uploads(false);
	FGUI_CHECK(fixture.shot(batch).instances.size() == 2 + letters && !batch.missing_items());

	// an exception while the atlas is made: nothing is lost
	renderer.unload_font(renderer.get_font(L"Segoe UI", 15));
	backend.m_throws = true;
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 4, 4 }, { 1, 1, 1, 1 });
	bool thrown = false;
	try {
		renderer.draw_batch(batch);
	} catch (const std::runtime_error&) {
		thrown = true;
	}
	FGUI_CHECK(thrown && fixture.open_list().instances.size() == 1 && fixture.open_list().cmds.size() == 1 && fixture.open_list().cmds[0].texture == 0);
	backend.m_throws = false;
	renderer.draw_batch(batch);
	FGUI_CHECK(fixture.open_list().instances.size() == 3 + letters);
	renderer.end_frame();

	// never there
	c_draw_batch odd;
	odd.add_text("x", { L"No such family", 12 });
	odd.add_text("x", { nullptr, 12 });
	odd.add_text("x", { L"", 12 });
	odd.add_text("", { L"No such family", 12 });
	odd.add_text(" ", { L"Verdana", 12 });
	odd.add_image({});
	odd.add_quad({});
	const auto invisible = odd.add_quad({});
	for (int i = 0; i < 2; ++i)
		FGUI_CHECK(fixture.shot(odd).instances.empty() && odd.missing_items() == 6);
	FGUI_CHECK(odd.set_visible(invisible, false) && fixture.shot(odd).instances.empty() && odd.missing_items() == 5);
}

FGUI_TEST(draw_batch_owners) {
	c_fixture first, second;
	FGUI_CHECK(second.m_renderer.set_dpi_scale(1.f));
	// other slots than in the first one
	second.load();
	c_draw_batch batch;
	batch.add_quad(box(10, 10));
	batch.add_text("Offline", { L"Verdana", 14, { 40, 10 } });
	const auto picture = batch.add_image({ first.m_images[1], s_rectf::from_edges(100, 100, 120, 120) });
	const auto texture_of = [](const s_draw_list& list, uint32_t type) {
		for (const auto& cmd : list.cmds)
			for (uint32_t i = 0; i < cmd.instance_count; ++i)
				if (list.instances[cmd.first_instance + i].shape_type == type)
					return cmd.texture;
		return texture_handle(0);
	};
	const auto slot_of = [](c_fixture& fixture) { return s_backend_access::resources(fixture.m_renderer).resolve(fixture.m_renderer.get_font(L"Verdana", 14)); };
	for (int i = 0; i < 3; ++i) {
		const auto here = first.shot(batch), there = second.shot(batch);
		FGUI_CHECK(here.instances.size() == 9 && texture_of(here, text_quad) == slot_of(first));
		FGUI_CHECK(there.instances.size() == 8 && batch.missing_items() == 1 && texture_of(there, text_quad) == slot_of(second) && slot_of(first) != slot_of(second));
	}

	// a new renderer in the place of the old one. the batch outlives it, or goes while its draws are still open
	s_draw_list last;
	std::optional<c_renderer> renderer;
	std::vector<texture_handle> seen;
	const void* place = nullptr;
	for (int round = 0; round < 2; ++round) {
		renderer.emplace(std::make_unique<c_recorder>(last));
		FGUI_CHECK(!place || place == &*renderer);
		place = &*renderer;
		renderer->initialize();
		const uint8_t pixel[4]{};
		for (int i = 0; i < round * 3; ++i)
			FGUI_CHECK(renderer->load_image(pixel, 1, 1));
		renderer->begin_frame();
		renderer->draw_batch(batch);
		renderer->end_frame();
		FGUI_CHECK(last.instances.size() == 8 && batch.missing_items() == 1);
		seen.push_back(texture_of(last, text_quad));
		renderer.reset();
	}
	FGUI_CHECK(seen[0] != seen[1]);
	FGUI_CHECK(batch.set_image(picture, { first.m_images[0], s_rectf::from_edges(100, 100, 120, 120) }) && first.shot(batch).instances.size() == 9);

	auto brief = std::make_unique<c_draw_batch>(batch);
	const auto kept = first.shot([&](c_renderer& r) {
		r.draw_batch(*brief);
		brief.reset();
	});
	FGUI_CHECK(same(kept, first.shot(batch)));
}

FGUI_TEST(draw_batch_frames) {
	c_fixture fixture;
	auto& renderer = fixture.m_renderer;
	auto& backend = fixture.backend();
	c_draw_batch batch;
	batch.add_text("Hi", { L"Verdana", 17, { 10, 10 } });
	const auto id = batch.add_quad(box(50, 50));
	batch.add_quad({}); // draws nothing
	const auto uploads = backend.m_uploads;

	// nothing is converted where nothing is drawn
	renderer.draw_batch(batch);
	backend.stop(true);
	renderer.begin_frame();
	renderer.draw_batch(batch);
	FGUI_CHECK(fixture.open_list().instances.empty());
	renderer.end_frame();
	backend.stop(false);
	backend.m_width = 0;
	fixture.shot(batch);
	backend.m_width = target_width;
	fixture.shot([&](c_renderer& r) {
		r.push_clip_rect({ 5, 5 }, { 0, 9 });
		r.draw_batch(batch);
	});
	fixture.shot(batch, {}, 0.f);
	FGUI_CHECK(backend.m_uploads == uploads && !batch.missing_items());

	const auto whole = fixture.shot(batch);
	FGUI_CHECK(whole.instances.size() == 3 && backend.m_uploads == uploads + 1 && batch.missing_items() == 1);
	renderer.draw_batch(batch, { 1, 1 }); // no frame, the last answer stays
	FGUI_CHECK(batch.missing_items() == 1);

	// abandoned, forgotten, stopped in the middle
	renderer.begin_frame();
	renderer.draw_batch(batch);
	renderer.abandon_frame();
	FGUI_CHECK(same(fixture.shot(batch), whole));
	renderer.begin_frame();
	renderer.draw_batch(batch);
	FGUI_CHECK(same(fixture.shot(batch), whole));
	const auto submits = backend.m_submits;
	renderer.begin_frame();
	renderer.draw_batch(batch);
	backend.stop(true);
	renderer.draw_batch(batch);
	renderer.end_frame();
	backend.stop(false);
	FGUI_CHECK(backend.m_submits == submits && same(fixture.shot(batch), whole) && backend.m_uploads == uploads + 1);

	// each draw shows the batch as it was at its call
	const auto twice = fixture.shot([&](c_renderer& r) {
		r.draw_batch(batch);
		batch.set_quad(id, box(70, 70));
		r.draw_batch(batch, { 100, 0 });
		batch.clear();
	});
	FGUI_CHECK(twice.instances.size() == 6 && twice.instances[2].pos.x == 50 && twice.instances[5].pos.x == 170 && twice.instances[5].pos.y == 70);

	// the counts know nothing of batches
	batch.add_quad(box(1, 1));
	renderer.set_frame_stats(true);
	fixture.shot(batch);
	s_frame_stats stats{};
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_instances == 1 && stats.m_commands == 1);
}

FGUI_TEST(draw_batch_values) {
	c_fixture fixture;
	c_draw_batch batch;
	batch.add_quad(box(10, 10));
	const float far_away = 1048576.f;
	batch.add_quad(box(100 - far_away, 100 - far_away));
	const auto count = [&](s_pointf offset, float opacity = 1.f) { return fixture.shot(batch, offset, opacity).instances.size(); };
	FGUI_CHECK(count({ 0, 0 }) == 1 && count({ far_away, far_away }) == 1);
	FGUI_CHECK(fixture.shot(batch, { far_away, far_away }).instances[0].pos.x == 100);
	const float beyond = far_away + 1, infinite = std::numeric_limits<float>::infinity();
	for (const float bad : { not_a_number, infinite, -infinite, beyond, -beyond })
		FGUI_CHECK(!count({ bad, 0 }) && !count({ 0, bad }));
	for (const float bad : { not_a_number, infinite, -0.1f, 0.f, 1.1f })
		FGUI_CHECK(!count({ 0, 0 }, bad));
	FGUI_CHECK(!count({ beyond, beyond }) && !count({ beyond, far_away }) && !count({ far_away, beyond }));
	// ignored means that not even the count of missing items changes
	c_draw_batch ignored;
	ignored.add_quad({});
	for (const s_pointf bad : { s_pointf(not_a_number, 0), s_pointf(0, not_a_number), s_pointf(infinite, 0), s_pointf(beyond, 0) }) {
		fixture.shot(ignored, bad);
		FGUI_CHECK(!ignored.missing_items());
	}
	fixture.shot(ignored);
	FGUI_CHECK(ignored.missing_items() == 1);
	FGUI_CHECK(count({ 0, 0 }, 1e-6f) == 1);

	// halves go up, on both sides of zero
	const auto left = [&](float offset) { return fixture.shot(batch, { offset, 0 }).instances.at(0).pos.x; };
	FGUI_CHECK(left(0.49f) == 10 && left(0.5f) == 11 && left(-0.5f) == 10 && left(-0.51f) == 9);
	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.5f) && left(1.f) == 17 && left(-1.f) == 14);
	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.f));

	// faded like single draws whose alpha is multiplied, but for the rounding of packed colors
	const auto low = [](float packed) { return packed - std::floor(packed / 4096.f) * 4096.f; };
	int packed = 0;
	for (unsigned seed = 1; seed <= 400; ++seed) {
		c_random random(seed);
		auto items = one_of_each(random, fixture);
		const float opacity = (float(random.pick(255)) + 1.f) / 256.f;
		c_draw_batch faded;
		add_all(faded, items);
		auto got = fixture.shot(faded, {}, opacity);
		const auto whole = fixture.shot(faded);
		for (auto& item : items)
			item.fade(opacity);
		auto expected = drawn(fixture, items);
		FGUI_CHECK(got.instances.size() == expected.instances.size());
		for (size_t i = 0; i < got.instances.size(); ++i) {
			auto &a = got.instances[i], &b = expected.instances[i];
			if (a.shape_type != rounded_quad)
				continue;
			// red, green and blue stay, and so does the mark of no fade
			const auto &old = whole.instances[i];
			FGUI_CHECK(a.uv.x == old.uv.x && a.uv.z == old.uv.z && a.uv.y - low(a.uv.y) == old.uv.y - low(old.uv.y) && a.uv.w - low(a.uv.w) == old.uv.w - low(old.uv.w));
			FGUI_CHECK(std::abs(low(a.uv.w) - low(b.uv.w)) <= 1.f && (a.uv.x < 0.f ? a.uv.y == b.uv.y : std::abs(low(a.uv.y) - low(b.uv.y)) <= 1.f));
			packed += a.uv.w > 0.f && low(a.uv.w) < low(old.uv.w);
			a.uv = b.uv;
		}
		FGUI_CHECK(same(got, expected));
	}
	FGUI_CHECK(packed > 50);
}

#ifdef _DEBUG
namespace {
	long countdown = 0;
	size_t allocations = 0;

	// a move of a debug container allocates 16 bytes for its iterators and is noexcept all the same, so those have to succeed
	constexpr size_t debug_proxy = 16;

	struct s_refusal {
		explicit s_refusal(long nth) {
			countdown = nth;
			_CrtSetAllocHook([](int operation, void*, size_t size, int type, long, const unsigned char*, int) -> int {
				return operation != _HOOK_ALLOC || type == _CRT_BLOCK || size == debug_proxy || --countdown != 0;
			});
		}
		~s_refusal() { _CrtSetAllocHook(nullptr); }
	};

	bool refused(long nth, const std::function<void()>& call) {
		const s_refusal refusal(nth);
		try {
			call();
			return false;
		} catch (const std::bad_alloc&) {
			return true;
		}
	}

	size_t allocated_by(const std::function<void()>& call) {
		allocations = 0;
		const auto previous = _CrtSetAllocHook([](int operation, void*, size_t, int type, long, const unsigned char*, int) -> int {
			allocations += (operation == _HOOK_ALLOC || operation == _HOOK_REALLOC) && type != _CRT_BLOCK;
			return TRUE;
		});
		call();
		_CrtSetAllocHook(previous);
		return allocations;
	}
}
#endif

FGUI_TEST(draw_batch_out_of_memory) {
#ifdef _DEBUG
	struct s_change {
		const char* m_name;
		std::function<void(c_draw_batch&, const std::vector<c_batch_item>&)> m_apply;
	};
	c_fixture fixture;
	c_random random(21);
	const auto items = one_of_each(random, fixture);
	const std::string more = "a text that is far longer than the one before it";
	c_draw_batch source;
	for (int i = 0; i < 9; ++i) {
		source.push_clip(s_rectf::from_edges(0, 0, float(400 + i), 400));
		source.add_text(more, { L"Verdana", 12, { 5, float(i * 20) } });
	}
	const std::vector<s_change> changes{
		{ "add_text", [&](auto& batch, auto&) { batch.add_text(more, { L"a family name beyond the short ones", 14, { 5, 5 } }); } },
		{ "add_quad", [&](auto& batch, auto&) { batch.add_quad(box(1, 1)); } },
		{ "set_quad", [&](auto& batch, auto& ids) { FGUI_CHECK(batch.set_quad(ids[0], box(1, 1))); } },
		{ "set_text", [&](auto& batch, auto& ids) { FGUI_CHECK(batch.set_text(ids[size_t(kind::text)], more, { L"Verdana", 14, { 5, 5 } })); } },
		{ "set_text, only the text", [&](auto& batch, auto& ids) { FGUI_CHECK(batch.set_text(ids[size_t(kind::text)], more)); } },
		{ "push_clip", [&](auto& batch, auto&) {
			batch.push_clip(s_rectf::from_edges(0, 0, 5, 5));
			batch.add_quad(box(1, 1));
		} },
		{ "assignment", [&](auto& batch, auto&) { batch = source; } },
		{ "copy", [&](auto& batch, auto&) { const c_draw_batch copy(batch); } },
		{ "reserve", [&](auto& batch, auto&) { batch.reserve(500); } },
	};
	const auto picture = [&](c_draw_batch& batch) { return fixture.shot(batch); };
	for (const auto& change : changes) {
		int failures = 0;
		// more and more items, so that each list is full once
		for (int extra = 0; extra < 14; ++extra) {
			for (long nth = 1;; ++nth) {
				FGUI_CHECK(nth < 100);
				c_draw_batch prepared;
				const auto ids = add_all(prepared, items);
				for (int i = 0; i < extra; ++i) {
					prepared.push_clip(s_rectf::from_edges(0, 0, float(600 + i), 500));
					prepared.add_quad(box(float(i * 10), 0));
				}
				// some of them already converted, some not. a copy has no room to spare in its lists
				if (extra % 2)
					picture(prepared);
				c_draw_batch batch(prepared), untouched(prepared);
				const auto before = picture(untouched);
				if (!refused(nth, [&] { change.m_apply(batch, ids); }))
					break;
				++failures;
				FGUI_CHECK(batch.size() == untouched.size() && same(picture(batch), before) && batch.set_visible(ids[0], true));

				// and it works afterwards
				change.m_apply(batch, ids);
				change.m_apply(untouched, ids);
				const auto wanted = picture(untouched);
				FGUI_CHECK(same(picture(batch), wanted));
			}
		}
		std::printf("%s: %d refusals\n", change.m_name, failures);
		FGUI_CHECK(failures);
	}

	// the draw itself, into a list that gets full at another place each time
	int failures = 0;
	for (int state = 0; state < 4; ++state) {
		for (int fill_up = 0; fill_up < 10; ++fill_up) {
			for (long nth = 1;; ++nth) {
				FGUI_CHECK(nth < 60);
				c_fixture fresh;
				auto& r = fresh.m_renderer;
				FGUI_CHECK(r.get_font(L"Verdana", 12) && r.get_font(L"Verdana", 14));
				c_draw_batch prepared;
				std::vector<c_batch_item> ids;
				for (int i = 0; i < 12; ++i) {
					if (i % 3 == 1)
						prepared.push_clip(s_rectf::from_edges(0, 0, float(500 + i), 500));
					ids.push_back(i % 4 == 2 ? prepared.add_text("Offline", { L"Verdana", 14, { 5, float(i * 20) } }) : i % 4 == 3 ?
						prepared.add_image({ fresh.m_images[i / 4 % 2], s_rectf::from_edges(50, float(i * 20), 70, float(i * 20 + 15)) }) : prepared.add_quad(box(1, float(i * 20))));
				}
				if (state) {
					fresh.shot(prepared);
					prepared.set_text(ids[2], more);
					prepared.set_text(ids[6], state == 1 ? "On" : more + more);
					prepared.set_quad(ids[0], box(30, 30));
				}
				if (state == 3) // everything again
					FGUI_CHECK(r.set_dpi_scale(12.f / 14.f));
				c_draw_batch batch(prepared), reference(prepared); // a copy has no room to spare in its lists
				const auto others = [&] {
					for (int i = 0; i < fill_up; ++i) {
						r.push_clip_rect({ i, 0 }, { 700, 500 });
						r.draw_quad({ i, 0 }, { 4, 4 }, { 1, 1, 1, 1 });
						r.pop_clip_rect();
					}
					if (fill_up % 2) // the batch joins this one
						r.draw_quad({ 0, 0 }, { 4, 4 }, { 1, 1, 1, 1 });
				};
				r.begin_frame();
				others();
				const auto before = fresh.open_list();
				const bool failed = refused(nth, [&] { r.draw_batch(batch, { 3, 3 }); });
				if (failed) {
					FGUI_CHECK(same(fresh.open_list(), before));
					r.draw_batch(batch, { 3, 3 });
				}
				r.end_frame();
				const auto got = fresh.m_last;
				const auto wanted = fresh.shot([&](c_renderer& again) {
					others();
					again.draw_batch(reference, { 3, 3 });
				});
				FGUI_CHECK(same(got, wanted) && got.instances.size() > size_t(fill_up) + 12);
				if (!failed)
					break;
				++failures;
			}
		}
	}
	std::printf("draw_batch: %d refusals\n", failures);
	FGUI_CHECK(failures > 40);
#else
	FGUI_SKIP("refused allocations need the debug heap");
#endif
}

FGUI_TEST(draw_batch_allocations) {
#ifdef _DEBUG
	c_fixture fixture;
	c_random random(4);
	c_draw_batch batch;
	const auto ids = add_all(batch, one_of_each(random, fixture));
	batch.push_clip(s_rectf::from_edges(0, 0, 300, 300));
	const auto name = batch.add_text("a name of some length", { L"Verdana", 14, { 5, 5 } });
	auto& r = fixture.m_renderer;
	const auto frame = [&](float x = 0.f) {
		r.begin_frame();
		r.draw_batch(batch, { x, 0 }, x != 0.f ? 0.5f : 1.f);
		r.draw_batch(batch, { x, 9 });
		r.abandon_frame();
	};
	frame();
	FGUI_CHECK(allocated_by([&] { frame(); }) == 0);
	FGUI_CHECK(allocated_by([&] { frame(20.f); }) == 0);
	FGUI_CHECK(allocated_by([&] {
		batch.set_text(name, "a name");
		frame();
		batch.set_text(name, "a name");
		batch.set_visible(ids[0], false);
		frame();
		batch.set_quad(ids[0], box(3, 3));
		frame();
	}) == 0);
	FGUI_CHECK(allocated_by([&] { // back and forth in the same place
		for (int i = 0; i < 300; ++i) {
			batch.set_text(name, i % 2 ? "a name" : "a name of some length");
			frame();
		}
	}) == 0);
	batch.clear(); // keeps its memory
	FGUI_CHECK(allocated_by([&] {
		for (int i = 0; i < 9; ++i)
			batch.add_quad(box(float(i), 1));
		frame();
	}) == 0);

	// an item is listed once, however often it changes before the next draw
	const auto busy = batch.add_quad(box(0, 0));
	frame();
	batch.set_quad(busy, box(1, 1));
	FGUI_CHECK(allocated_by([&] {
		for (int i = 0; i < 100000; ++i)
			batch.set_quad(busy, box(float(i % 50), 1));
	}) == 0);
	FGUI_CHECK(fixture.shot(batch).instances.back().pos.x == 49);

	// the clips from before a clear do not pile up
	const auto refill = [&](int count) {
		for (int i = 0; i < count; ++i) {
			batch.clear();
			batch.push_clip(s_rectf::from_edges(0, 0, float(100 + i % 7), 100));
			batch.add_quad(box(5, 5));
			frame();
		}
	};
	refill(20);
	FGUI_CHECK(allocated_by([&] { refill(2000); }) == 0);
#else
	FGUI_SKIP("counted allocations need the debug heap");
#endif
}

FGUI_TEST(draw_batch_thread) {
	c_fixture fixture;
	c_random random(8);
	const auto items = one_of_each(random, fixture);
	c_draw_batch batch;
	std::vector<c_batch_item> ids;
	std::thread([&] {
		c_draw_batch filled;
		ids = add_all(filled, items);
		batch = std::move(filled);
	}).join();
	FGUI_CHECK(same(fixture.shot(batch), drawn(fixture, items)) && batch.set_visible(ids[0], false));
}

FGUI_TEST(draw_batch_image_rotation) {
	c_fixture fixture;
	auto& r = fixture.m_renderer;
	const auto bounds = s_rectf::from_edges(415.25f, 210.75f, 215.f, 215.25f);
	const auto source = s_rectf::from_edges(8, 16, 40, 0);
	s_image_desc image{ fixture.m_images[0], bounds, { .25f, 1, .5f, .75f }, pixel_snap::nearest, source };
	c_draw_batch batch;
	const auto id = batch.add_image(image);
	const auto immediate = [&] { return fixture.shot([&](c_renderer& each) { each.draw_image_desc(image); }); };
	const auto clipped = [&] {
		return fixture.shot([&](c_renderer& each) {
			each.push_clip_rect({ 300, 300 }, { 30, 30 });
			each.draw_batch(batch);
		});
	};
	FGUI_CHECK(!image.m_rotation_radians && clipped().instances.empty());
	image.m_rotation_radians = 1.5707964f;
	FGUI_CHECK(batch.set_image(id, image));
	const auto turned = clipped();
	const auto& shape = turned.instances.at(0);
	FGUI_CHECK(shape.rotation == image.m_rotation_radians && shape.pos.x == 415 && shape.pos.y == 211 && shape.size.x == -200 && shape.size.y == 4);
	FGUI_CHECK(shape.uv.x == .125f && shape.uv.y == .5f && shape.uv.z == .625f && !shape.uv.w);
	FGUI_CHECK(same(fixture.shot(batch), immediate()));
	const auto moved = fixture.shot(batch, { 7, -8 }, .5f);
	FGUI_CHECK(moved.instances.at(0).rotation == shape.rotation && moved.instances[0].pos.x == 422 && moved.instances[0].clr.w == .375f);
	FGUI_CHECK(r.set_dpi_scale(1.25f) && same(fixture.shot(batch), immediate()));
	for (float angle : { not_a_number, std::numeric_limits<float>::infinity() }) {
		image.m_rotation_radians = angle;
		FGUI_CHECK(batch.set_image(id, image) && immediate().instances.empty());
		FGUI_CHECK(fixture.shot(batch).instances.empty() && batch.missing_items() == 1);
	}
	image.m_rotation_radians = -7.5f;
	FGUI_CHECK(batch.set_image(id, image));
	const auto reduced = immediate();
	FGUI_CHECK(std::abs(reduced.instances.at(0).rotation + 1.2168147f) < .00001f && same(reduced, fixture.shot(batch)));
	FGUI_CHECK(!batch.missing_items());

	s_path_mesh mesh;
	FGUI_CHECK(stroke_path({ { 10, 8 }, { 40, 8 } }, {}, mesh));
	const auto mixed = fixture.shot([&](c_renderer& each) {
		FGUI_CHECK(each.draw_path(mesh, {}));
		each.draw_batch(batch);
		FGUI_CHECK(each.draw_path(mesh, {}));
		each.unload_image(image.m_image);
		each.draw_batch(batch);
		FGUI_CHECK(each.draw_path(mesh, {}));
	});
	FGUI_CHECK(batch.missing_items() == 1 && mixed.cmds.size() == 3 && mixed.instances.size() == 3);
	FGUI_CHECK(mixed.cmds[0].index_count == mesh.m_indices.size() && !mixed.cmds[0].texture);
	FGUI_CHECK(mixed.cmds[1].texture && !mixed.cmds[1].index_count && mixed.instances[1].rotation == reduced.instances[0].rotation);
	FGUI_CHECK(mixed.cmds[2].index_count == 2 * mesh.m_indices.size() && !mixed.cmds[2].texture);
	FGUI_CHECK(fixture.load() && fixture.shot(batch).instances.empty() && batch.missing_items() == 1);
}

FGUI_TEST(image_part_values) {
	c_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto image = fixture.m_images[0]; // 64 x 32
	const auto bounds = s_rectf::from_edges(10, 20, 42, 36);
	const auto draw_part = [&](std::optional<s_rectf> part, s_rectf where) {
		s_image_desc desc{ image, where, { 1.f, 0.5f, 0.25f, 0.75f } };
		desc.m_source = part;
		return fixture.shot([&](c_renderer& r) { r.draw_image_desc(desc); }).instances;
	};
	const auto check = [&](s_rectf part, DirectX::XMFLOAT4 uv, DirectX::XMFLOAT4 params) {
		const auto got = draw_part(part, bounds), whole = draw_part({}, bounds);
		FGUI_CHECK(got.size() == 1 && whole.size() == 1);
		auto expected = whole[0];
		expected.uv = uv;
		expected.params = params;
		const auto& a = got[0];
		if (std::memcmp(&a, &expected, sizeof(a)))
			std::printf("uv %g %g %g %g, params %g %g %g %g\n", a.uv.x, a.uv.y, a.uv.z, a.uv.w, a.params.x, a.params.y, a.params.z, a.params.w);
		FGUI_CHECK(!std::memcmp(&a, &expected, sizeof(a)));
	};
	const float w = 1.f / 64, h = 1.f / 32;
	check(s_rectf::from_edges(16, 0, 32, 16), { 16 * w, 0, 32 * w, 16 * h }, { 16.5f * w, 0.5f * h, 32.5f * w, 16.5f * h });
	check(s_rectf::from_edges(32, 16, 16, 0), { 32 * w, 16 * h, 16 * w, 0 }, { 16.5f * w, 0.5f * h, 32.5f * w, 16.5f * h }); // reversed
	check(s_rectf::from_edges(3.25f, 4.5f, 7.75f, 9), { 3.25f * w, 4.5f * h, 7.75f * w, 9 * h }, { 3.5f * w, 4.5f * h, 56.5f * w, 23.5f * h }); // the texels it touches
	check(s_rectf::from_edges(0, 0, 64, 32), { 0, 0, 1, 1 }, { 0.5f * w, 0.5f * h, 0.5f * w, 0.5f * h });
	const float little = 1.f / 512, much = 1.f / 64;
	check(s_rectf::from_edges(-little, -little, 64 + little, 32 + little), { 0, 0, 1, 1 }, { 0.5f * w, 0.5f * h, 0.5f * w, 0.5f * h });

	// without a part the instance is what it was before there were parts
	const auto plain = draw_part({}, bounds);
	const s_shape_instance old({ 10, 20 }, { 32, 16 }, { 1.f, 0.5f, 0.25f, 0.75f }, 0.f, 0.f, image_quad);
	FGUI_CHECK(!std::memcmp(&plain.at(0), &old, sizeof(old)));

	const float infinite = std::numeric_limits<float>::infinity();
	for (const auto& bad : { s_rectf::from_edges(-much, 0, 8, 8), s_rectf::from_edges(0, -much, 8, 8), s_rectf::from_edges(0, 0, 64 + much, 8), s_rectf::from_edges(0, 0, 8, 32 + much),
		s_rectf::from_edges(8, 0, -much, 8), s_rectf::from_edges(4, 0, 4, 8), s_rectf::from_edges(0, 5, 8, 5), s_rectf::from_edges(not_a_number, 0, 8, 8),
		s_rectf::from_edges(0, 0, 8, not_a_number), s_rectf::from_edges(0, 0, infinite, 8), s_rectf::from_edges(-little, 0, 0, 8), s_rectf() }) {
		FGUI_CHECK(draw_part(bad, bounds).empty());
		c_draw_batch batch;
		s_image_desc desc{ image, bounds };
		desc.m_source = bad;
		batch.add_image(desc);
		FGUI_CHECK(fixture.shot(batch).instances.empty() && batch.missing_items() == 1);
	}

	const auto is = [](s_pointf size, float x, float y) { return size.m_x == x && size.m_y == y; };
	c_fixture other;
	const auto gone = fixture.load();
	FGUI_CHECK(is(renderer.image_size(image), 64, 32) && is(renderer.image_size(gone), 64, 32));
	renderer.unload_image(gone);
	FGUI_CHECK(is(renderer.image_size(gone), 0, 0) && is(renderer.image_size({}), 0, 0) && is(renderer.image_size(other.m_images[0]), 0, 0));
	const std::vector<uint8_t> pixels(5 * 7 * 4);
	const auto next = renderer.load_image(pixels.data(), 5, 7);
	FGUI_CHECK(is(renderer.image_size(next), 5, 7) && is(renderer.image_size(gone), 0, 0));
	auto stale = s_image_desc{ gone, bounds };
	stale.m_source = s_rectf::from_edges(0, 0, 4, 4);
	FGUI_CHECK(fixture.shot([&](c_renderer& r) { r.draw_image_desc(stale); }).instances.empty());
}

FGUI_TEST(image_part_sampling) {
	c_fixture fixture;
	const auto image = fixture.m_images[0];
	const auto bounds = s_rectf::from_edges(10, 20, 42, 36);
	s_image_desc desc{ image, bounds };
	s_nine_slice_desc panel{ image, bounds };
	FGUI_CHECK(desc.m_sampling == image_sampling::legacy_linear && panel.m_sampling == image_sampling::legacy_linear);
	const auto whole = fixture.shot([&](c_renderer& r) {
		r.draw_image(image, { 10, 20 }, { 32, 16 });
		r.draw_image_desc(desc);
		r.draw_nine_slice(panel);
		for (auto sampling : { image_sampling::linear, image_sampling::nearest }) {
			desc.m_sampling = sampling;
			r.draw_image_desc(desc);
		}
	});
	FGUI_CHECK(whole.instances.size() == 5 && whole.cmds.size() == 1 && whole.cmds[0].texture && whole.cmds[0].instance_count == 5);
	const float w = 1.f / 64, h = 1.f / 32;
	s_shape_instance expected({ 10, 20 }, { 32, 16 }, { 1, 1, 1, 1 }, 0, 0, image_quad);
	for (size_t i = 0; i < whole.instances.size(); ++i) {
		if (i == 2)
			expected.params = { .5f * w, .5f * h, .5f * w, .5f * h };
		if (i >= 3)
			expected.shape_type = i == 3 ? linear_image_quad : nearest_image_quad;
		FGUI_CHECK(!std::memcmp(&whole.instances[i], &expected, sizeof(expected)));
	}

	desc.m_sampling = static_cast<image_sampling>(255);
	const auto invalid = fixture.shot([&](c_renderer& r) {
		r.draw_quad_desc(box(10, 20));
		r.draw_image_desc(desc);
	});
	FGUI_CHECK(invalid.instances.size() == 1 && invalid.cmds.size() == 1 && !invalid.cmds[0].texture);

	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.5f));
	desc.m_bounds = s_rectf::from_edges(46.5f, 8.25f, 10.25f, 28.5f);
	desc.m_snap = pixel_snap::nearest;
	desc.m_source = s_rectf::from_edges(3.25f, 9, 7.75f, 8.25f);
	desc.m_rotation_radians = .375f;
	for (auto sampling : { image_sampling::legacy_linear, image_sampling::linear, image_sampling::nearest }) {
		desc.m_sampling = sampling;
		const auto part = fixture.shot([&](c_renderer& r) { r.draw_image_desc(desc); });
		const auto& shape = part.instances.at(0);
		const auto type = sampling == image_sampling::legacy_linear ? image_quad : sampling == image_sampling::linear ? linear_image_quad : nearest_image_quad;
		FGUI_CHECK(shape.shape_type == type && shape.rotation == .375f);
		FGUI_CHECK(shape.pos.x == 70 && shape.pos.y == 12 && shape.size.x == -55 && shape.size.y == 31);
		FGUI_CHECK(shape.uv.x == 3.25f * w && shape.uv.y == 9 * h && shape.uv.z == 7.75f * w && shape.uv.w == 8.25f * h);
		FGUI_CHECK(shape.params.x == 3.5f * w && shape.params.y == 8.5f * h && shape.params.z == 56.5f * w && shape.params.w == 23.5f * h);
	}
}

FGUI_TEST(draw_batch_sampling) {
	c_fixture fixture;
	const auto bounds = s_rectf::from_edges(50.25f, 10.5f, 20, 30);
	const auto source = s_rectf::from_edges(30, 20, 2.5f, 4);
	const auto clip = s_rectf::from_edges(25, 12, 45, 28);
	s_image_desc image{ fixture.m_images[0], bounds, {}, pixel_snap::nearest, source, .25f, image_sampling::linear };
	s_nine_slice_desc panel{ image.m_image, bounds, 3, 2, 5, 6, {}, pixel_snap::none, source, image_sampling::nearest };
	c_draw_batch batch;
	batch.push_clip(clip);
	const auto icon = batch.add_image(image);
	const auto slices = batch.add_nine_slice(panel);
	batch.pop_clip();
	const auto immediate = [&] {
		return fixture.shot([&](c_renderer& r) {
			r.push_clip_rect_f(clip);
			r.draw_image_desc(image);
			r.draw_nine_slice(panel);
			r.pop_clip_rect();
		});
	};
	const auto check = [&](uint32_t icon_type, uint32_t cell_type) {
		const auto direct = immediate();
		FGUI_CHECK(direct.instances.size() == 10 && direct.cmds.size() == 1 && direct.cmds[0].instance_count == 10 && direct.cmds[0].texture);
		FGUI_CHECK(direct.cmds[0].scissor == s_rect({ 37, 18, 67, 42 }));
		FGUI_CHECK(direct.instances[0].shape_type == icon_type && direct.instances[0].size.x < 0 && direct.instances[0].rotation == .25f);
		const float low_x[]{ 25.5f, 5.5f, 2.5f }, high_x[]{ 29.5f, 24.5f, 5.5f };
		const float low_y[]{ 14.5f, 6.5f, 4.5f }, high_y[]{ 19.5f, 13.5f, 5.5f };
		for (int i = 0; i < 9; ++i) {
			const auto& cell = direct.instances[1 + i];
			FGUI_CHECK(cell.shape_type == cell_type && cell.size.x < 0 && cell.uv.x > cell.uv.z && cell.uv.y > cell.uv.w);
			FGUI_CHECK(cell.params.x == low_x[i % 3] / 64 && cell.params.z == 1 - high_x[i % 3] / 64);
			FGUI_CHECK(cell.params.y == low_y[i / 3] / 32 && cell.params.w == 1 - high_y[i / 3] / 32);
		}
		FGUI_CHECK(same(fixture.shot(batch), direct) && !batch.missing_items());
		auto moved = shifted(direct, 6, -3, { 0, 0, target_width, target_height });
		for (auto& shape : moved.instances)
			shape.clr.w *= .5f;
		FGUI_CHECK(same(fixture.shot(batch, { 4, -2 }, .5f), moved) && !batch.missing_items());
	};
	FGUI_CHECK(fixture.m_renderer.set_dpi_scale(1.5f));
	check(linear_image_quad, nearest_image_quad);
	image.m_sampling = image_sampling::nearest;
	panel.m_sampling = image_sampling::linear;
	panel.m_snap = pixel_snap::nearest;
	FGUI_CHECK(batch.set_image(icon, image) && batch.set_nine_slice(slices, panel));
	check(nearest_image_quad, linear_image_quad);

	const auto reject = [&] {
		FGUI_CHECK(batch.set_image(icon, image) && batch.set_nine_slice(slices, panel));
		FGUI_CHECK(immediate().instances.empty());
		const auto list = fixture.shot(batch, { 4, -2 });
		FGUI_CHECK(list.instances.empty() && list.cmds.empty() && batch.missing_items() == 2);
	};
	image.m_sampling = panel.m_sampling = static_cast<image_sampling>(3);
	reject();
	image.m_sampling = panel.m_sampling = image_sampling::linear;
	for (float bad : { not_a_number, std::numeric_limits<float>::infinity() }) {
		image.m_source->m_bottom = panel.m_source->m_bottom = bad;
		reject();
		image.m_source = panel.m_source = source;
		image.m_bounds.m_right = panel.m_bounds.m_right = bad;
		reject();
		image.m_bounds = panel.m_bounds = bounds;
	}
	FGUI_CHECK(batch.set_image(icon, image) && batch.set_nine_slice(slices, panel));
	check(linear_image_quad, linear_image_quad);
	fixture.m_renderer.unload_image(image.m_image);
	FGUI_CHECK(fixture.load() && fixture.shot(batch).instances.empty() && batch.missing_items() == 2);
}

FGUI_TEST(draw_batch_nine) {
	c_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto bounds = s_rectf::from_edges(10.25f, 12.5f, 50.75f, 40.25f);
	const auto source = s_rectf::from_edges(2.5f, 4, 30, 20);
	s_nine_slice_desc panel{ fixture.m_images[0], bounds, 3, 2, 5, 6 };
	panel.m_tint = { 0.25f, 0.5f, 1.f, 0.75f };
	panel.m_source = source;
	c_draw_batch batch;
	const auto id = batch.add_nine_slice(panel);
	FGUI_CHECK(id && batch.size() == 1 && !batch.set_image(id, {}));
	const auto check = [&](const float (&x)[4], const float (&y)[4], const float (&u)[4], const float (&v)[4], size_t count) {
		const auto expected = fixture.shot([&](c_renderer& r) {
			for (int j = 0; j < 3; ++j)
				for (int i = 0; i < 3; ++i) {
					const auto cell = s_rectf::from_edges(x[i], y[j], x[i + 1], y[j + 1]);
					const auto part = s_rectf::from_edges(u[i], v[j], u[i + 1], v[j + 1]);
					r.draw_image_desc({ panel.m_image, cell, panel.m_tint, panel.m_snap, part });
				}
		});
		FGUI_CHECK(expected.instances.size() == count && expected.cmds.size() == 1);
		FGUI_CHECK(same(fixture.shot([&](c_renderer& r) { r.draw_nine_slice(panel); }), expected));
		FGUI_CHECK(same(fixture.shot(batch), expected) && !batch.missing_items());
	};
	const float u[]{ 2.5f, 5.5f, 25, 30 }, v[]{ 4, 6, 14, 20 };
	for (const auto snap : { pixel_snap::none, pixel_snap::nearest }) {
		panel.m_snap = snap;
		FGUI_CHECK(batch.set_nine_slice(id, panel));
		for (const auto scale : scales) {
			FGUI_CHECK(renderer.set_dpi_scale(scale));
			check({ 10.25f, 13.25f, 45.75f, 50.75f }, { 12.5f, 14.5f, 34.25f, 40.25f }, u, v, 9);
		}
	}
	FGUI_CHECK(renderer.set_dpi_scale(1.f));
	panel.m_snap = pixel_snap::none;
	panel.m_source = s_rectf::from_edges(30, 20, 2.5f, 4);
	panel.m_bounds = s_rectf::from_edges(50, 10, 20, 30);
	FGUI_CHECK(batch.set_nine_slice(id, panel));
	check({ 50, 45, 23, 20 }, { 10, 16, 28, 30 }, { 30, 25, 5.5f, 2.5f }, { 20, 14, 6, 4 }, 9);

	panel.m_source = source;
	panel.m_bounds = s_rectf::from_edges(14, 10, 10, 12);
	FGUI_CHECK(batch.set_nine_slice(id, panel));
	check({ 14, 12.5f, 12.5f, 10 }, { 10, 10.5f, 10.5f, 12 }, u, v, 4);
	panel.m_snap = pixel_snap::nearest;
	panel.m_bounds = s_rectf::from_edges(10, 10, 11, 40);
	FGUI_CHECK(batch.set_nine_slice(id, panel));
	check({ 10, 10, 10, 11 }, { 10, 12, 34, 40 }, u, v, 3);
	panel = { fixture.m_images[1], bounds, 0, 3, 4, 0 };
	FGUI_CHECK(batch.set_nine_slice(id, panel));
	check({ 10.25f, 10.25f, 46.75f, 50.75f }, { 12.5f, 15.5f, 40.25f, 40.25f }, { 0, 0, 60, 64 }, { 0, 3, 32, 32 }, 4);

	const auto clip = s_rectf::from_edges(10, 10, 45, 35);
	c_draw_batch clipped;
	clipped.push_clip(clip);
	const auto marked = clipped.add_nine_slice(panel);
	clipped.pop_clip();
	const auto image = clipped.add_image({ fixture.m_images[0], bounds });
	FGUI_CHECK(!clipped.set_nine_slice(image, panel) && !clipped.set_nine_slice(id, panel));
	const auto scene = [&](bool replay) {
		return fixture.shot([&](c_renderer& r) {
			r.begin_layer(3);
			r.push_clip_rect({ 21, 12 }, { 35, 30 });
			if (replay) {
				r.draw_batch(clipped, { 5, 4 }, 0.5f);
			} else {
				auto moved = panel;
				moved.m_bounds = s_rectf::from_edges(15.25f, 16.5f, 55.75f, 44.25f);
				moved.m_tint.m_a = 0.5f;
				r.push_clip_rect({ 15, 14 }, { 35, 25 });
				r.draw_nine_slice(moved);
				r.pop_clip_rect();
				r.draw_image_desc({ fixture.m_images[0], moved.m_bounds, moved.m_tint });
			}
			r.pop_clip_rect();
			r.end_layer();
			r.begin_layer(1);
			r.draw_quad_desc(box(10, 10));
			r.end_layer();
		});
	};
	const auto expected = scene(false);
	FGUI_CHECK(expected.cmds.size() == 4 && !expected.cmds.back().instance_count);
	FGUI_CHECK(expected.cmds[0].first_instance == 5 && expected.cmds[1].instance_count == 4 && expected.cmds[1].scissor == s_rect({ 21, 14, 50, 39 }));
	FGUI_CHECK(same(scene(true), expected));
	FGUI_CHECK(clipped.set_visible(marked, false) && fixture.shot(clipped).instances.size() == 1);
	FGUI_CHECK(clipped.set_nine_slice(marked, { fixture.m_images[0], bounds, 2, 2, 2, 2 }));
	FGUI_CHECK(fixture.shot(clipped).instances.size() == 1 && clipped.set_visible(marked, true));
	FGUI_CHECK(fixture.shot(clipped).instances.size() == 10 && clipped.remove(marked));
	FGUI_CHECK(!clipped.set_nine_slice(marked, panel) && fixture.shot(clipped).instances.size() == 1);

	const auto adjacent = fixture.shot([&](c_renderer& r) {
		r.draw_batch(batch);
		FGUI_CHECK(batch.set_nine_slice(id, { panel.m_image, bounds }));
		r.draw_batch(batch);
		r.draw_image_desc({ panel.m_image, bounds });
	});
	FGUI_CHECK(adjacent.cmds.size() == 1 && adjacent.cmds.front().instance_count == 6);
	FGUI_CHECK(adjacent.instances[0].size.y == 3 && adjacent.instances[4].size.y == 27.75f);
#ifdef _DEBUG
	const auto frame = [&] {
		renderer.begin_frame();
		renderer.draw_nine_slice(panel);
		batch.set_nine_slice(id, panel);
		renderer.draw_batch(batch);
		renderer.abandon_frame();
	};
	frame();
	FGUI_CHECK(allocated_by(frame) == 0);
#endif
}

FGUI_TEST(draw_batch_nine_edges) {
	c_fixture fixture;
	const auto check = [&](float left, float top, float end, float offset) {
		s_nine_slice_desc panel{ fixture.m_images[0], s_rectf::from_edges(left, top, end, end), 0, 0, 1, 1 };
		c_draw_batch batch;
		batch.add_nine_slice(panel);
		const auto edges = [&](const s_draw_list& list, const s_rectf& bounds) {
			const auto& cells = list.instances;
			FGUI_CHECK(cells.size() == 4);
			for (int i = 0; i < 2; ++i) {
				const auto& a = cells[2 * i];
				const auto& b = cells[2 * i + 1];
				const auto& c = cells[i];
				const auto& d = cells[i + 2];
				// reconstruct vertex.hlsl's endpoints, not the descriptor's ideal cuts
				FGUI_CHECK(a.pos.x == bounds.m_left && a.pos.x + a.size.x == b.pos.x && b.pos.x + b.size.x == bounds.m_right);
				FGUI_CHECK(c.pos.y == bounds.m_top && c.pos.y + c.size.y == d.pos.y && d.pos.y + d.size.y == bounds.m_bottom);
				FGUI_CHECK(std::abs(b.size.x - 1.f) < 0.1f && std::abs(d.size.y + 1.f) < 0.1f);
			}
		};
		edges(fixture.shot([&](c_renderer& r) { r.draw_nine_slice(panel); }), panel.m_bounds);
		edges(fixture.shot(batch), panel.m_bounds);
		panel.m_bounds = s_rectf::from_edges(left + offset, top - offset, end + offset, end - offset);
		const auto translated = fixture.shot(batch, { offset, -offset });
		edges(translated, panel.m_bounds);
		const auto direct = fixture.shot([&](c_renderer& r) { r.draw_nine_slice(panel); });
		edges(direct, panel.m_bounds);
		FGUI_CHECK(same(translated, direct) && !batch.missing_items());
	};
	check(-524288.f, 524288.f, 11.515625f, 3.f);
	// a two-pixel translation crosses a power of two, so moving only the origins would reopen the join
	check(-524287.96875f, 524287.96875f, 11.5f, -2.f);
	check(-53.7f, 89.6f, 14.3f, 4.f);

	// the long span itself ends at the outer edge; only its opposite direction can reach both ends
	const s_nine_slice_desc panel{ fixture.m_images[0], s_rectf::from_edges(-524289, 5, 11.515625f, 15), 1 };
	c_draw_batch batch;
	batch.add_nine_slice(panel);
	const auto direct = fixture.shot([&](c_renderer& r) { r.draw_nine_slice(panel); });
	FGUI_CHECK(direct.instances.size() == 2 && same(fixture.shot(batch), direct));
	const auto& first = direct.instances[0];
	const auto& last = direct.instances[1];
	FGUI_CHECK(first.pos.x == -524289.f && first.pos.x + first.size.x == last.pos.x + last.size.x);
	FGUI_CHECK(last.pos.x == 11.515625f && last.uv.x == 1.f && last.uv.z == first.uv.z);
}

FGUI_TEST(draw_batch_nine_invalid) {
	c_fixture fixture, other;
	const auto bounds = s_rectf::from_edges(10, 10, 90, 60);
	s_nine_slice_desc panel{ fixture.m_images[0], bounds, 2, 4, 6, 8 };
	c_draw_batch batch;
	const auto id = batch.add_nine_slice(panel);
	const auto bad = [&](const s_nine_slice_desc& desc) {
		FGUI_CHECK(fixture.shot([&](c_renderer& r) { r.draw_nine_slice(desc); }).instances.empty());
		FGUI_CHECK(batch.set_nine_slice(id, desc));
		FGUI_CHECK(fixture.shot(batch).instances.empty() && batch.missing_items() == 1);
	};
	for (float value : { -1.f, not_a_number, std::numeric_limits<float>::infinity(), 32.f }) {
		auto invalid = panel;
		invalid.m_bottom = value;
		bad(invalid);
	}
	auto invalid = panel;
	invalid.m_tint = bad_color;
	bad(invalid);
	invalid = panel;
	invalid.m_snap = static_cast<pixel_snap>(42);
	bad(invalid);
	invalid.m_snap = pixel_snap::nearest;
	invalid.m_bounds = s_rectf::from_edges(10, 10, 10.25f, 20);
	bad(invalid);
	invalid.m_bounds = s_rectf::from_edges(10, 10, 90, not_a_number);
	bad(invalid);
	invalid.m_bounds = s_rectf::from_edges(10, 10, 1048577, 60);
	bad(invalid);
	invalid = panel;
	invalid.m_bounds.m_bottom = 1048576;
	invalid.m_bottom = 0.01f; // only the final row collapses on packing
	bad(invalid);
	invalid = panel;
	for (const auto part : { s_rectf::from_edges(0, 0, 65, 32), s_rectf::from_edges(10, 0, 2, 32),
		s_rectf::from_edges(0, 0, 64, 11), s_rectf::from_edges(0, 0, not_a_number, 32), s_rectf() }) {
		invalid.m_source = part;
		bad(invalid);
	}
	invalid = panel;
	invalid.m_image = {};
	bad(invalid);
	FGUI_CHECK(batch.set_nine_slice(id, panel));
	FGUI_CHECK(other.shot(batch).instances.empty() && batch.missing_items() == 1);
	const auto expected = fixture.shot(batch);
	FGUI_CHECK(expected.instances.size() == 9 && !batch.missing_items());
	const auto before = fixture.shot([&](c_renderer& r) {
		r.draw_batch(batch);
		r.unload_image(panel.m_image);
		r.draw_batch(batch);
		r.draw_nine_slice(panel);
	});
	FGUI_CHECK(same(before, expected) && batch.missing_items() == 1);
	panel.m_image = fixture.load();
	FGUI_CHECK(fixture.shot(batch).instances.empty() && batch.missing_items() == 1);
	FGUI_CHECK(batch.set_visible(id, false) && fixture.shot(batch).instances.empty() && !batch.missing_items());
	FGUI_CHECK(batch.set_visible(id, true) && batch.set_nine_slice(id, panel));
	FGUI_CHECK(fixture.shot(batch).instances.size() == 9 && !batch.missing_items());
}
