#include "bench.h"
#include "../exe_demo/images/logo.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

// every scene is a function of the seed, the arguments and the frame index. nothing here reads a clock or input, and the
// draw functions format no text and allocate nothing, so the per-frame allocation counts belong to the renderer

namespace {
	using namespace fgui;
	using namespace fgui::bench;
	using colour = DirectX::XMFLOAT4;

	const colour white{ 1.f, 1.f, 1.f, 1.f };
	const colour muted{ 0.62f, 0.66f, 0.72f, 1.f };
	const colour accent{ 0.22f, 0.52f, 0.96f, 1.f };

	class c_random {
	public:
		explicit c_random(uint64_t seed) : m_state(seed) {}

		// splitmix64, the same sequence on every standard library
		uint64_t next() {
			uint64_t z = (m_state += 0x9E3779B97F4A7C15ull);
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
			return z ^ (z >> 31);
		}

		uint32_t below(uint32_t bound) { return static_cast<uint32_t>(((next() >> 32) * bound) >> 32); }
		float unit() { return static_cast<float>(next() >> 40) / 16777216.f; }

	private:
		uint64_t m_state;
	};

	struct s_list_row {
		std::string m_label;
		uint32_t m_icon;
		bool m_enabled;
	};

	struct s_quad {
		vec2i m_pos;
		colour m_colour;
	};

	struct s_state {
		vec2i m_size;
		bool m_animated = false;
		std::array<font_handle, 3> m_fonts{};
		std::vector<image_handle> m_images;
		std::vector<std::string> m_lines;
		std::vector<std::string> m_values;
		std::vector<s_list_row> m_rows;
		std::vector<s_quad> m_quads;
		std::vector<std::vector<uint8_t>> m_pixels;
		uint32_t m_edge = 0;
		c_draw_batch m_batch;
		std::vector<c_batch_item> m_states;
		size_t m_active = 0;
	};

	s_state state;

	constexpr std::string_view words[] = {
		"render", "target", "buffer", "sample", "anisotropy", "shadow", "quality", "texture", "filter", "latency",
		"volume", "master", "ambient", "effects", "bloom", "exposure", "contrast", "language", "subtitle", "controller",
		"sensitivity", "invert", "profile", "network", "region", "caf\xC3\xA9", "na\xC3\xAFve", "\xC3\x85ngstr\xC3\xB6m"
	};

	uint32_t count_or_default(const s_options& options, uint32_t fallback) {
		return options.m_count ? options.m_count : fallback;
	}

	std::string make_text(c_random& random, uint32_t word_count) {
		std::string text;
		for (uint32_t i = 0; i < word_count; ++i) {
			if (i)
				text += ' ';
			text += words[random.below(static_cast<uint32_t>(std::size(words)))];
		}
		return text;
	}

	font_handle require_font(const wchar_t* family, int size_px, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
		if (const font_handle font = render->get_font(family, size_px, weight))
			return font;

		const auto families = render->get_font_families();
		if (std::find(families.begin(), families.end(), family) == families.end()) {
			std::string name;
			for (const wchar_t* ch = family; *ch; ++ch)
				name += static_cast<char>(*ch);
			throw s_skip{ "font family not installed: " + name };
		}
		throw std::runtime_error("an installed font could not be built");
	}

	// an opaque disc on a transparent square, so sampling and blending both do work
	void fill_pixels(c_random& random, uint32_t edge, std::vector<uint8_t>& pixels) {
		pixels.resize(size_t(edge) * edge * 4);
		const uint8_t base[3] = { static_cast<uint8_t>(64 + random.below(192)), static_cast<uint8_t>(64 + random.below(192)),
			static_cast<uint8_t>(64 + random.below(192)) };
		const float centre = edge * 0.5f;
		for (uint32_t y = 0; y < edge; ++y) {
			for (uint32_t x = 0; x < edge; ++x) {
				uint8_t* pixel = &pixels[(size_t(y) * edge + x) * 4];
				const float dx = x + 0.5f - centre, dy = y + 0.5f - centre;
				const bool inside = dx * dx + dy * dy <= centre * centre;
				for (int c = 0; c < 3; ++c)
					pixel[c] = static_cast<uint8_t>(base[c] - random.below(48));
				pixel[3] = inside ? 255 : 0;
			}
		}
	}

	image_handle require_image(const std::vector<uint8_t>& pixels, uint32_t edge) {
		const image_handle image = render->load_image(pixels.data(), edge, edge);
		if (!image)
			throw std::runtime_error("a raw image could not be loaded");
		return image;
	}

	void make_images(c_random& random, uint32_t count, uint32_t edge) {
		std::vector<uint8_t> pixels;
		for (uint32_t i = 0; i < count; ++i) {
			fill_pixels(random, edge, pixels);
			state.m_images.push_back(require_image(pixels, edge));
		}
	}

	void begin_setup(const s_options& options) {
		state = {};
		state.m_size = vec2i(static_cast<int>(options.m_width), static_cast<int>(options.m_height));
	}

	void setup_empty(const s_options& options) {
		begin_setup(options);
	}

	void draw_empty(uint64_t) {}

	void setup_ui(const s_options& options, bool animated) {
		begin_setup(options);
		state.m_animated = animated;
		c_random random(options.m_seed);
		state.m_fonts = { require_font(L"Verdana", 14), require_font(L"Verdana", 16, DWRITE_FONT_WEIGHT_BOLD), 0 };
		make_images(random, 6, 16);

		const uint32_t rows = count_or_default(options, 200);
		for (uint32_t i = 0; i < rows; ++i)
			state.m_rows.push_back({ make_text(random, 2 + random.below(2)), random.below(6), random.below(2) == 1 });
		for (uint32_t i = 0; i < 8; ++i)
			state.m_lines.push_back(make_text(random, 1));

		// what a settings screen would format per frame, done once so the frame loop only draws
		for (uint32_t i = 0; i < 64; ++i)
			state.m_values.push_back(std::to_string(random.below(1000)) + (i % 3 ? " ms" : " %"));
	}

	void setup_ui_static(const s_options& options) { setup_ui(options, false); }
	void setup_ui_scroll(const s_options& options) { setup_ui(options, true); }

	void draw_popup(vec2i size) {
		auto& r = *render;
		const vec2i popup_size(320, 150);
		const vec2i pos((size.x - popup_size.x) / 2, (size.y - popup_size.y) / 2);
		r.draw_quad({ 0, 0 }, size, { 0.f, 0.f, 0.f, 0.35f });
		r.draw_quad(pos, popup_size, { 0.16f, 0.17f, 0.21f, 0.92f });
		r.draw_quad_outline(pos, popup_size, { 0.35f, 0.38f, 0.45f, 1.f });
		r.draw_text("Apply changes?", pos + vec2i(16, 12), state.m_fonts[1], white);
		r.draw_text("The display will restart.\nUnsaved profiles are kept.", pos + vec2i(16, 44), state.m_fonts[0], muted);
		r.draw_quad(pos + vec2i(120, 108), { 88, 28 }, accent);
		r.draw_text("Apply", pos + vec2i(144, 113), state.m_fonts[0], white);
		r.draw_quad_outline(pos + vec2i(216, 108), { 88, 28 }, muted);
		r.draw_text("Cancel", pos + vec2i(236, 113), state.m_fonts[0], white);
	}

	// title bar, icon navigation and a clipped list inside a clipped panel: the draw order a hand-written screen has, so
	// icon and glyph textures alternate row by row
	void draw_ui(uint64_t frame) {
		auto& r = *render;
		if (!state.m_animated)
			frame = 0;

		const vec2i size = state.m_size;
		const font_handle text = state.m_fonts[0];
		const font_handle bold = state.m_fonts[1];

		r.draw_quad({ 0, 0 }, size, { 0.09f, 0.10f, 0.12f, 1.f });
		r.draw_quad({ 0, 0 }, { size.x, 32 }, { 0.13f, 0.14f, 0.17f, 1.f });
		r.draw_text("Settings", { 12, 6 }, bold, white);

		const int nav_width = 180;
		const size_t selected = (frame / 240) % state.m_lines.size();
		for (size_t i = 0; i < state.m_lines.size(); ++i) {
			const int y = 44 + static_cast<int>(i) * 34;
			if (i == selected)
				r.draw_quad({ 8, y }, { nav_width - 16, 30 }, { 0.22f, 0.52f, 0.96f, 0.35f });
			r.draw_image(state.m_images[i % state.m_images.size()], { 16, y + 7 }, { 16, 16 });
			r.draw_text(state.m_lines[i], { 40, y + 6 }, text, i == selected ? white : muted);
		}

		const vec2i panel_pos(nav_width + 8, 40);
		const vec2i panel_size(size.x - panel_pos.x - 8, size.y - panel_pos.y - 8);
		r.draw_quad(panel_pos, panel_size, { 0.12f, 0.13f, 0.16f, 1.f });
		r.draw_quad_outline(panel_pos, panel_size, { 0.25f, 0.27f, 0.32f, 1.f });
		r.push_clip_rect(panel_pos, panel_size);
		r.draw_text("Graphics", panel_pos + vec2i(14, 10), bold, white);
		r.draw_line({ panel_pos.x + 12, panel_pos.y + 38 }, { panel_pos.x + panel_size.x - 12, panel_pos.y + 38 }, { 0.25f, 0.27f, 0.32f, 1.f });

		const vec2i list_pos(panel_pos.x + 12, panel_pos.y + 46);
		const vec2i list_size(panel_size.x - 36, panel_size.y - 58);
		const int row_height = 28;
		const int row_count = static_cast<int>(state.m_rows.size());
		const int range = row_count * row_height - list_size.y;

		// a triangle wave of the frame index, three pixels a frame
		int scroll = 0;
		if (range > 0) {
			const int phase = static_cast<int>(frame * 3 % (2 * uint64_t(range)));
			scroll = phase < range ? phase : 2 * range - phase;
		}

		const int first = scroll / row_height;
		const int last = (std::min)(row_count - 1, (scroll + list_size.y - 1) / row_height);
		const int hovered = first + static_cast<int>(frame / 6 % 12);

		r.push_clip_rect(list_pos, list_size);
		for (int i = first; i <= last; ++i) {
			const s_list_row& row = state.m_rows[i];
			const int y = list_pos.y + i * row_height - scroll;
			if (i == hovered)
				r.draw_quad({ list_pos.x, y }, { list_size.x, row_height }, { 0.22f, 0.52f, 0.96f, 0.25f });
			else if (i & 1)
				r.draw_quad({ list_pos.x, y }, { list_size.x, row_height }, { 1.f, 1.f, 1.f, 0.03f });

			r.draw_image(state.m_images[row.m_icon], { list_pos.x + 6, y + 6 }, { 16, 16 });
			r.draw_text(row.m_label, { list_pos.x + 30, y + 5 }, text, white);

			// right aligned, so every visible row measures before it draws
			const std::string& value = state.m_values[(uint64_t(i) + frame / 8) % state.m_values.size()];
			const vec2f extent = r.measure_text(value, text);
			r.draw_text(value, { list_pos.x + list_size.x - 70 - static_cast<int>(std::ceil(extent.x)), y + 5 }, text, muted);

			const vec2i toggle(list_pos.x + list_size.x - 54, y + 7);
			r.draw_quad(toggle, { 30, 14 }, row.m_enabled ? accent : colour{ 0.3f, 0.32f, 0.36f, 1.f });
			r.draw_circle({ toggle.x + (row.m_enabled ? 17 : 1), toggle.y + 1 }, { 12, 12 }, white);
		}
		r.pop_clip_rect();

		const vec2i track(list_pos.x + list_size.x + 8, list_pos.y);
		r.draw_quad(track, { 6, list_size.y }, { 1.f, 1.f, 1.f, 0.06f });
		if (range > 0) {
			const int thumb = (std::max)(24, list_size.y * list_size.y / (row_count * row_height));
			r.draw_quad({ track.x, track.y + static_cast<int>(int64_t(scroll) * (list_size.y - thumb) / range) }, { 6, thumb }, muted);
		}
		r.pop_clip_rect();

		// the static scene keeps it up, the scrolling one opens and closes it every 180 frames
		if (!state.m_animated || frame / 180 % 2 == 1)
			draw_popup(size);
	}

	void setup_text(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		state.m_fonts = { require_font(L"Verdana", 14), require_font(L"Verdana", 16, DWRITE_FONT_WEIGHT_BOLD), require_font(L"Verdana", 22) };
		const uint32_t lines = count_or_default(options, 48);
		for (uint32_t i = 0; i < lines; ++i) {
			std::string line = make_text(random, 6 + random.below(6));
			if (i % 6 == 5)
				line += "\n\t" + make_text(random, 4 + random.below(4));
			state.m_lines.push_back(std::move(line));
		}
	}

	struct s_text_style {
		int m_size_px;
		DWRITE_FONT_WEIGHT m_weight;
	};

	constexpr s_text_style text_styles[3] = { { 14, DWRITE_FONT_WEIGHT_NORMAL }, { 16, DWRITE_FONT_WEIGHT_BOLD }, { 22, DWRITE_FONT_WEIGHT_NORMAL } };

	// fills the target with measured lines, rotating which line leads so no frame repeats the previous one
	template <typename t_measure, typename t_draw>
	void draw_lines(uint64_t frame, t_measure&& measure, t_draw&& draw) {
		render->draw_quad({ 0, 0 }, state.m_size, { 0.07f, 0.08f, 0.10f, 1.f });
		int y = 8;
		for (size_t i = 0; i < state.m_lines.size() && y < state.m_size.y; ++i) {
			const size_t style = i % 3;
			const std::string& line = state.m_lines[(i + frame) % state.m_lines.size()];
			const vec2f extent = measure(line, style);
			const int x = i & 1 ? state.m_size.x - 12 - static_cast<int>(std::ceil(extent.x)) : 12;
			draw(line, vec2i(x, y), style, i % 4 == 0 ? colour{ 0.f, 1.f, 1.f, 1.f } : white);
			y += static_cast<int>(std::ceil(extent.y)) + 2;
		}
	}

	void draw_text_handles(uint64_t frame) {
		draw_lines(frame,
			[](const std::string& line, size_t style) { return render->measure_text(line, state.m_fonts[style]); },
			[](const std::string& line, vec2i pos, size_t style, colour clr) { render->draw_text(line, pos, state.m_fonts[style], clr); });
	}

	// the same pixels through the family overloads, which look the font up by key on every call
	void draw_text_family(uint64_t frame) {
		draw_lines(frame,
			[](const std::string& line, size_t style) {
				return render->measure_text(line, L"Verdana", text_styles[style].m_size_px, text_styles[style].m_weight);
			},
			[](const std::string& line, vec2i pos, size_t style, colour clr) {
				render->draw_text(line, pos, L"Verdana", text_styles[style].m_size_px, clr, text_styles[style].m_weight);
			});
	}

	constexpr size_t live_images = 8;

	void setup_image_churn(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		state.m_edge = count_or_default(options, 64);
		state.m_pixels.resize(16);
		for (auto& pixels : state.m_pixels)
			fill_pixels(random, state.m_edge, pixels);
		for (size_t i = 0; i < live_images; ++i)
			state.m_images.push_back(require_image(state.m_pixels[i], state.m_edge));
	}

	// one cold raw upload and one retirement inside every frame, the retired image still draws in the frame that unloads it
	void draw_image_churn(uint64_t frame) {
		auto& r = *render;
		r.draw_quad({ 0, 0 }, state.m_size, { 0.07f, 0.08f, 0.10f, 1.f });

		const size_t slot = frame % live_images;
		r.unload_image(state.m_images[slot]);
		const image_handle fresh = r.load_image(state.m_pixels[frame % state.m_pixels.size()].data(), state.m_edge, state.m_edge);
		if (!fresh)
			throw std::runtime_error("image churn: a raw image could not be loaded");

		const int edge = static_cast<int>(state.m_edge);
		for (size_t i = 0; i < live_images; ++i)
			r.draw_image(state.m_images[i], { 16 + static_cast<int>(i) * (edge + 8), 16 }, { edge, edge });
		r.draw_image(fresh, { 16, 32 + edge }, { edge * 2, edge * 2 });
		state.m_images[slot] = fresh;
	}

	void setup_font_churn(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		for (uint32_t i = 0; i < 4; ++i)
			state.m_lines.push_back(make_text(random, 6));

		// no size the frames ask for may stay cached
		render->unload_font(require_font(L"Verdana", 12));
	}

	// a different size every frame and nothing kept: each frame rasterizes a whole atlas, uploads it and retires it
	void draw_font_churn(uint64_t frame) {
		auto& r = *render;
		r.draw_quad({ 0, 0 }, state.m_size, { 0.07f, 0.08f, 0.10f, 1.f });

		const int size_px = 12 + static_cast<int>(frame % 24);
		const font_handle font = r.get_font(L"Verdana", size_px);
		if (!font)
			throw std::runtime_error("font churn: a font could not be built");

		for (size_t i = 0; i < state.m_lines.size(); ++i)
			r.draw_text(state.m_lines[i], { 16, 16 + static_cast<int>(i) * (size_px + 8) }, font, white);
		r.unload_font(font);
	}

	// a fixed grid that wraps once the count exceeds its cells, so the covered area stays put while the count sweeps
	void make_grid(c_random& random, uint32_t count, int cell) {
		const int columns = (std::max)(1, state.m_size.x / cell);
		const int rows = (std::max)(1, state.m_size.y / cell);
		for (uint32_t i = 0; i < count; ++i) {
			const int index = static_cast<int>(i % (uint32_t(columns) * uint32_t(rows)));
			state.m_quads.push_back({ vec2i(index % columns * cell, index / columns * cell),
				colour{ 0.3f + 0.7f * random.unit(), 0.3f + 0.7f * random.unit(), 0.3f + 0.7f * random.unit(), 1.f } });
		}
	}

	void setup_alt_textures(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		make_images(random, 2, 16);
		make_grid(random, count_or_default(options, 512), 14);
	}

	// neighbours never share a texture: one draw call and one bind per instance
	void draw_alt_textures(uint64_t) {
		for (size_t i = 0; i < state.m_quads.size(); ++i)
			render->draw_image(state.m_images[i & 1], state.m_quads[i].m_pos, { 12, 12 }, state.m_quads[i].m_colour);
	}

	void setup_alt_clips(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		make_grid(random, count_or_default(options, 512), 14);
	}

	// the same grid untextured, neighbours alternate between two overlapping clips that both contain them
	void draw_alt_clips(uint64_t) {
		auto& r = *render;
		const vec2i clip_size(state.m_size.x - 1, state.m_size.y);
		for (size_t i = 0; i < state.m_quads.size(); ++i) {
			r.push_clip_rect({ static_cast<int>(i & 1), 0 }, clip_size);
			r.draw_quad(state.m_quads[i].m_pos + vec2i(1, 0), { 12, 12 }, state.m_quads[i].m_colour);
			r.pop_clip_rect();
		}
	}

	void setup_quads_large(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		const uint32_t count = count_or_default(options, 20000);
		for (uint32_t i = 0; i < count; ++i) {
			// separate statements, the order of two calls in one argument list is not specified
			const int x = static_cast<int>(random.below(options.m_width - 6));
			const int y = static_cast<int>(random.below(options.m_height - 6));
			state.m_quads.push_back({ vec2i(x, y), colour{ random.unit(), random.unit(), random.unit(), 1.f } });
		}
	}

	// one texture, one scissor, one draw call
	void draw_quads_large(uint64_t) {
		for (const s_quad& quad : state.m_quads)
			render->draw_quad(quad.m_pos, { 6, 6 }, quad.m_colour);
	}

	// a row is a plate, an icon and two texts, 21 instances. those beyond the target start again at its top, so none is culled
	constexpr std::string_view online = "Online", active = "Active";

	s_pointf row_place(size_t row, float x) { return { x, static_cast<float>(row % static_cast<size_t>(state.m_size.y / 24) * 24) }; }
	s_fill_desc row_plate(size_t row) { return { s_rectf::from_extent(row_place(row, 8.f), { 380.f, 20.f }), { 0.2f, 0.3f, 0.4f, 1.f }, 0.f, pixel_snap::nearest }; }
	s_image_desc row_icon(size_t row) { return { state.m_images[0], s_rectf::from_extent(row_place(row, 12.f), { 16.f, 16.f }), {}, pixel_snap::nearest }; }
	s_text_desc row_text(size_t row, float x) { return { L"Verdana", 14.f, row_place(row, x) }; }

	void setup_rows(const s_options& options) {
		begin_setup(options);
		c_random random(options.m_seed);
		make_images(random, 1, 16);
		require_font(L"Verdana", 14);
		const uint32_t rows = count_or_default(options, 200);
		for (uint32_t i = 0; i < rows; ++i)
			state.m_lines.push_back("Row number " + std::to_string(1000 + i % 9000));

		state.m_batch.reserve(size_t(rows) * 4);
		for (size_t i = 0; i < rows; ++i) {
			state.m_batch.add_quad(row_plate(i));
			state.m_batch.add_image(row_icon(i));
			state.m_batch.add_text(state.m_lines[i], row_text(i, 40.f));
			state.m_states.push_back(state.m_batch.add_text(i ? online : active, row_text(i, 300.f)));
		}
	}

	void draw_rows(size_t active_row) {
		auto& r = *render;
		for (size_t i = 0; i < state.m_lines.size(); ++i) {
			r.draw_quad_desc(row_plate(i));
			r.draw_image_desc(row_icon(i));
			r.draw_text_desc(state.m_lines[i], row_text(i, 40.f));
			r.draw_text_desc(i == active_row ? active : online, row_text(i, 300.f));
		}
	}

	void draw_rows_single(uint64_t) { draw_rows(0); }
	void draw_rows_batch(uint64_t) { render->draw_batch(state.m_batch); }

	// another row is the active one in every frame, so two short texts change
	void draw_rows_single_change(uint64_t frame) { draw_rows(frame % state.m_lines.size()); }
	void draw_rows_batch_change(uint64_t frame) {
		state.m_batch.set_text(state.m_states[state.m_active], online);
		state.m_active = frame % state.m_states.size();
		state.m_batch.set_text(state.m_states[state.m_active], active);
		render->draw_batch(state.m_batch);
	}

	void setup_test_card(const s_options& options) {
		begin_setup(options);
		state.m_fonts = { require_font(L"Verdana", 20, DWRITE_FONT_WEIGHT_BOLD), require_font(L"Verdana", 15), require_font(L"Impact", 28) };
		if (!render->get_font(L"Verdana", 14))
			throw std::runtime_error("test card: Verdana 14 could not be built");

		const std::vector<uint8_t> pixels(64 * 64 * 4, 255);
		state.m_images.push_back(require_image(pixels, 64));
		const image_handle logo = render->load_image_from_memory(logo_png, logo_png_size);
		if (!logo)
			throw std::runtime_error("test card: the logo could not be decoded");
		state.m_images.push_back(logo);
	}

	void draw_measured_text(std::string_view text, vec2i pos, font_handle font, colour clr) {
		const vec2f measured = render->measure_text(text, font);
		const vec2i size(static_cast<int>(std::ceil(measured.x)), static_cast<int>(std::ceil(measured.y)));
		render->draw_quad_outline(pos - 1, size + 2, { 1.f, 0.3f, 0.3f, 0.8f });
		render->draw_text(text, pos, font, clr);
	}

	// exe_demo/winmain.cpp's frame with its input and counter readouts frozen to the strings below, and INSERT not held
	void draw_test_card(uint64_t) {
		auto& r = *render;
		const font_handle verdanab20 = state.m_fonts[0];
		const font_handle verdana15 = state.m_fonts[1];
		const font_handle impact28 = state.m_fonts[2];
		const image_handle test_img = state.m_images[0];
		const image_handle logo_handle = state.m_images[1];

		r.draw_quad({ 0, 0 }, state.m_size, { 0.05f, 0.05f, 0.1f, 1.f });
		r.draw_text("flashgui test card   FPS: 5881", { 10, 8 }, verdanab20, { 0.f, 1.f, 1.f, 1.f });

		const vec2i dirs[8] = { { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 } };
		for (const auto& d : dirs) {
			r.draw_line({ 60, 100 }, { 60 + d.x * 40, 100 + d.y * 40 }, white, 1.f);
			r.draw_line({ 160, 100 }, { 160 + d.x * 40, 100 + d.y * 40 }, { 1.f, 0.8f, 0.3f, 1.f }, 2.f);
		}

		r.draw_quad({ 220, 60 }, { 60, 1 }, white);
		r.draw_quad({ 290, 60 }, { 60, 2 }, white);
		r.draw_quad({ 220, 70 }, { 1, 60 }, white);
		r.draw_quad({ 230, 70 }, { 50, 50 }, { 0.3f, 0.3f, 0.8f, 1.f });
		r.draw_quad_outline({ 230, 70 }, { 50, 50 }, white, 1.f);
		r.draw_quad({ 290, 70 }, { 50, 50 }, { 0.3f, 0.3f, 0.8f, 1.f });
		r.draw_quad_outline({ 290, 70 }, { 50, 50 }, white, 2.f);

		r.draw_quad({ 365, 70 }, { 60, 36 }, { 0.3f, 0.9f, 0.5f, 1.f }, 0.4f);
		r.draw_quad_outline({ 445, 70 }, { 60, 36 }, { 0.3f, 0.9f, 0.5f, 1.f }, 2.f, -0.4f);

		r.draw_triangle({ 530, 60 }, { 610, 60 }, { 570, 135 }, { 0.7f, 0.7f, 1.f, 1.f });
		r.draw_triangle({ 630, 135 }, { 690, 55 }, { 780, 120 }, { 1.f, 0.5f, 0.7f, 1.f });

		r.draw_circle({ 20, 160 }, { 60, 60 }, { 1.f, 0.5f, 0.f, 1.f });
		r.draw_circle_outline({ 95, 160 }, { 60, 60 }, { 1.f, 0.7f, 0.7f, 1.f }, 0.f, 1.f);
		r.draw_circle_outline({ 170, 160 }, { 60, 60 }, { 1.f, 0.7f, 0.7f, 1.f }, 0.f, 4.f);
		r.draw_quad_outline({ 170, 160 }, { 60, 60 }, { 1.f, 1.f, 1.f, 0.3f });
		r.draw_circle({ 245, 170 }, { 80, 40 }, { 0.5f, 0.8f, 1.f, 1.f }, 0.5f);
		r.draw_circle_outline({ 335, 170 }, { 80, 40 }, { 0.5f, 0.8f, 1.f, 1.f }, -0.5f, 2.f);

		r.draw_image(logo_handle, { 430, 150 }, { 120, 120 });
		r.draw_image(test_img, { 560, 150 }, { 64, 64 }, { 1.f, 0.5f, 0.5f, 0.8f });

		r.draw_quad({ 570, 240 }, { 210, 120 }, { 0.2f, 0.2f, 0.3f, 1.f });
		r.push_clip_rect({ 570, 240 }, { 210, 120 });
		r.draw_circle({ 720, 300 }, { 120, 120 }, { 1.f, 0.5f, 0.f, 1.f });
		r.draw_text("clipped to the panel", { 580, 270 }, impact28, white);
		r.push_clip_rect({ 600, 320 }, { 300, 300 });
		r.draw_quad({ 590, 310 }, { 300, 300 }, { 0.3f, 0.9f, 0.3f, 0.6f });
		r.pop_clip_rect();
		r.pop_clip_rect();

		draw_measured_text("multi-line text, measured\n"
			"Latin-1: caf\xC3\xA9 na\xC3\xAFve \xC3\x85ngstr\xC3\xB6m \xC2\xA9 \xC2\xB1 \xC3\x9F \xC2\xBD\n"
			"\ttab, fallback: \xE2\x82\xAC \xE6\x97\xA5", { 20, 250 }, verdana15, white);
		draw_measured_text("Impact gyjpq \xC3\x80\xC3\x89", { 20, 330 }, impact28, { 1.f, 1.f, 0.f, 1.f });
		draw_measured_text("Mouse wheel: 0", { 300, 330 }, impact28, white);

		r.draw_text("mouse pos: 400, 300   lmb: 0 rmb: 0 mmb: 0   clicks: 0 long presses: 0", { 20, 390 }, verdana15, { 1.f, 1.f, 0.f, 1.f });
		r.draw_text("input: window messages (F2: polled GetAsyncKeyState)", { 20, 415 }, L"Verdana", 14, white);
		r.draw_text("typed: ", { 20, 435 }, L"Verdana", 14, white);
		r.draw_text("Hold INSERT to draw the logo at full size", { 20, 455 }, L"Verdana", 14, white);
	}

	const s_workload table[] = {
		{ "empty", "begin_frame and end_frame with no draws", 0, 0, "", setup_empty, draw_empty },
		{ "ui_static", "settings screen: icon navigation, nested clips, a list of icon, label, measured value and toggle rows, a translucent popup; identical every frame", 200, 100000, "list rows", setup_ui_static, draw_ui },
		{ "ui_scroll", "the ui_static assets with the list scrolling 3 px a frame, hover and values changing and the popup toggling every 180 frames", 200, 100000, "list rows", setup_ui_scroll, draw_ui },
		{ "text_handles", "warmed text: a target full of measured, multi-line utf-8 lines in three cached fonts through font handles", 48, 10000, "source lines", setup_text, draw_text_handles },
		{ "text_family", "the text_handles frame through the family-name overloads of measure_text and draw_text", 48, 10000, "source lines", setup_text, draw_text_family },
		{ "image_churn", "cold images: one raw rgba load and one unload inside every frame, eight images live", 64, 1024, "image edge in pixels", setup_image_churn, draw_image_churn },
		{ "font_churn", "cold text: a new font size built, drawn and unloaded inside every frame", 0, 0, "", setup_font_churn, draw_font_churn },
		{ "alt_textures", "a fixed grid of image quads alternating between two textures, one draw call each", 512, 1000000, "instances", setup_alt_textures, draw_alt_textures },
		{ "alt_clips", "a fixed grid of untextured quads alternating between two clip rectangles, one draw call each", 512, 1000000, "instances", setup_alt_clips, draw_alt_clips },
		{ "quads_large", "large homogeneous batch: untextured 6x6 quads at seeded positions in one draw call", 20000, 1000000, "instances", setup_quads_large, draw_quads_large },
		{ "rows_single", "rows of plate, icon and two texts through the descriptor calls, identical every frame", 200, 100000, "rows, 21 instances each", setup_rows, draw_rows_single },
		{ "rows_batch", "the rows_single frame as one c_draw_batch", 200, 100000, "rows, 21 instances each", setup_rows, draw_rows_batch },
		{ "rows_single_change", "rows_single with another active row in every frame", 200, 100000, "rows, 21 instances each", setup_rows, draw_rows_single_change },
		{ "rows_batch_change", "the rows_single_change frame as one c_draw_batch, two texts of it change", 200, 100000, "rows, 21 instances each", setup_rows, draw_rows_batch_change },
		{ "test_card", "the exe_demo test card with its fps, input and counter labels frozen", 0, 0, "", setup_test_card, draw_test_card },
	};
}

namespace fgui::bench {
	const s_workload* workloads(size_t& count) {
		count = std::size(table);
		return table;
	}

	const s_workload* find_workload(std::string_view name) {
		for (const s_workload& workload : table) {
			if (name == workload.m_name)
				return &workload;
		}
		return nullptr;
	}
}
