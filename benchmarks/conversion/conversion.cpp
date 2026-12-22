#include "../bench.h"
#include <backend.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
	using namespace fgui;
	using namespace fgui::bench;

	constexpr int instances = 4096;
	constexpr int warmup = 24;
	constexpr int frames = 63;
	constexpr std::string_view label = "FlashGUI-Test123";
	constexpr auto family = L"Verdana";
	constexpr float stroke = 1.875f;
	static_assert(label.size() == 16 && sizeof(s_shape_instance) == 76 && std::is_trivially_copyable_v<s_shape_instance>);

	void check(bool ok, const char* why) {
		if (!ok)
			throw std::runtime_error(why);
	}

	int64_t ticks() {
		LARGE_INTEGER t{};
		check(QueryPerformanceCounter(&t) != 0, "QPC failed");
		return t.QuadPart;
	}

	class c_sink final : public c_backend {
	public:
		bool m_first = true;
		bool m_text = false;
		size_t m_capacity = 0;
		uint64_t m_hash = 0;
		bool m_received = false;
		std::vector<s_shape_instance> m_reference = std::vector<s_shape_instance>(instances);

		void begin_frame() override { m_received = false; }
		void submit(const s_draw_list& list) override {
			check(!m_received && list.instances.size() == instances && list.cmds.size() == 1, "wrong stream length");
			m_received = true;
			const auto& cmd = list.cmds.front();
			check(cmd.texture == (m_text ? 2 : 0) && cmd.first_instance == 0 && cmd.instance_count == instances &&
				cmd.scissor == s_rect{ 0, 0, 800, 600 }, "wrong command");
			const auto capacity = list.instances.capacity() * sizeof(s_shape_instance) + list.cmds.capacity() * sizeof(s_draw_cmd);
			check(!m_capacity || m_capacity == capacity, "capacity changed");
			m_capacity = capacity;
			constexpr size_t bytes = instances * sizeof(s_shape_instance);
			if (m_first) {
				std::memcpy(m_reference.data(), list.instances.data(), bytes);
				const auto* data = reinterpret_cast<const unsigned char*>(m_reference.data());
				m_hash = 14695981039346656037ull;
				for (size_t i = 0; i < bytes; ++i)
					m_hash = (m_hash ^ data[i]) * 1099511628211ull;
				m_first = false;
			} else {
				check(!std::memcmp(m_reference.data(), list.instances.data(), bytes), "stream changed");
			}
		}
		void end_frame() override { check(m_received, "missing submit"); }
		texture_handle create_texture(uint32_t w, uint32_t h, const uint8_t* data) override {
			check(!m_prepared && w && h && data, "unexpected atlas");
			m_prepared = true;
			return 2;
		}
		uint32_t texture_free_count() const override { return 0; }
		void destroy_texture(texture_handle) override { throw std::runtime_error("texture release"); }
		void abandon_frame() override {}
		void post_present() override { throw std::runtime_error("presentation"); }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override { throw std::runtime_error("resize"); }
		void wait_for_gpu() override { throw std::runtime_error("gpu wait"); }
		void shutdown() override {}
		uint32_t get_width() const override { return 800; }
		uint32_t get_height() const override { return 600; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override { throw std::runtime_error("vsync"); }
	private:
		bool m_prepared = false;
	};

	struct s_args {
		vec2i m_pos, m_end;
#ifdef pre_p04
		// match the descriptor build's argument stride and alignment
		uint64_t m_padding[21]{};
#else
		s_fill_desc m_fill;
		s_line_desc m_line;
		s_outline_desc m_outline;
		s_text_desc m_text;
#endif
	};

	using ring = std::array<s_args, 64>;

	ring prepare(float scale, bool nearest) {
		ring args{};
		int i = 0;
		for (auto& a : args) {
			a.m_pos = { 15 + (i % 8) * 60, 15 + (i / 8) * 45 };
			a.m_end = a.m_pos + vec2i(30, 15);
			++i;
#ifdef pre_p04
			check(scale == 1.f && !nearest, "unsupported baseline request");
#else
			const s_pointf p{ static_cast<float>(a.m_pos.x) / scale, static_cast<float>(a.m_pos.y) / scale };
			const s_pointf q{ static_cast<float>(a.m_end.x) / scale, static_cast<float>(a.m_end.y) / scale };
			a.m_fill.m_bounds = a.m_outline.m_bounds = s_rectf::from_edges(p.m_x, p.m_y, q.m_x, q.m_y);
			a.m_line.m_start = p;
			a.m_line.m_end = q;
			a.m_line.m_width = a.m_outline.m_width = stroke / scale;
			a.m_line.m_snap = a.m_outline.m_snap = a.m_fill.m_snap = nearest ? pixel_snap::nearest : pixel_snap::none;
			a.m_text = { family, 15.f / scale, p, {} };
#endif
		}
		return args;
	}

	template <typename fn>
	void repeat(const ring& args, int calls, fn draw) {
		for (int i = 0; i < calls; ++i)
			draw(args[i % args.size()]);
	}

	void record(c_renderer& r, const ring& args, font_handle font, char cell) {
		const DirectX::XMFLOAT4 color{ 1.f, 1.f, 1.f, 1.f };
		constexpr int strings = instances / 16;
		switch (cell) {
		case 'q': repeat(args, instances, [&](const auto& a) { r.draw_quad(a.m_pos, { 30, 15 }, color); }); break;
		case 'l': repeat(args, instances, [&](const auto& a) { r.draw_line(a.m_pos, a.m_end, color, stroke); }); break;
		case 'c': repeat(args, instances, [&](const auto& a) { r.draw_circle(a.m_pos, { 30, 15 }, color); }); break;
		case 'o': repeat(args, instances, [&](const auto& a) { r.draw_quad_outline(a.m_pos, { 30, 15 }, color, stroke); }); break;
		case 't': repeat(args, strings, [&](const auto& a) { r.draw_text(label, a.m_pos, font, color); }); break;
		case 'f': repeat(args, strings, [&](const auto& a) { r.draw_text(label, a.m_pos, family, 15, color); }); break;
#ifndef pre_p04
		case 'Q': case '1': repeat(args, instances, [&](const auto& a) { r.draw_quad_desc(a.m_fill); }); break;
		case 'L': case '2': repeat(args, instances, [&](const auto& a) { r.draw_line_desc(a.m_line); }); break;
		case 'C': case '3': repeat(args, instances, [&](const auto& a) { r.draw_circle_desc(a.m_fill); }); break;
		case 'O': case '4': repeat(args, instances, [&](const auto& a) { r.draw_quad_outline_desc(a.m_outline); }); break;
		case 'T': repeat(args, strings, [&](const auto& a) { r.draw_text_desc(label, a.m_text); }); break;
#endif
		default: throw std::runtime_error("bad cell");
		}
	}

	static_assert(sizeof(s_args) == 184 && alignof(s_args) == 8);

#ifndef pre_p04
	void probe(c_renderer& r, c_sink& sink, font_handle font) {
		check(r.set_dpi_scale(1.5f), "bad probe scale");
		r.begin_frame();
		check(r.set_dpi_scale(2.f) && r.dpi_scale() == 1.5f, "scale not latched");
		auto args = prepare(1.5f, true);
		args[0].m_fill.m_bounds.m_left = 10.5f;
		const auto px = r.measure_text(label, font);
		const auto logical = r.measure_text_desc(label, args[0].m_text);
		check(px.x / 1.5f == logical.m_x && px.y / 1.5f == logical.m_y, "measurement changed");
		record(r, args, font, '1');
		r.end_frame();
		check(sink.m_received && sink.m_reference[0].pos.x == 16.f && sink.m_reference[0].size.x == 29.f,
			"snap or scale mismatch");
		r.begin_frame();
		check(r.dpi_scale() == 2.f, "pending scale not applied");
		r.abandon_frame();
	}
#endif

	struct s_row {
		char m_cell;
		int m_frame;
		int64_t m_start, m_end;
		uint64_t m_hash, m_capacity, m_allocs, m_bytes;
	};

	void run(std::string_view factor, std::string_view order, bool validate) {
		const float scale = factor == "100" ? 1.f : factor == "125" ? 1.25f : factor == "150" ? 1.5f : factor == "200" ? 2.f : 0.f;
		check(scale != 0.f && order.size() && order.size() <= 15, "bad job");
		check(SetThreadAffinityMask(GetCurrentThread(), 1ull << 6) != 0, "affinity failed");
		LARGE_INTEGER hz{};
		check(QueryPerformanceFrequency(&hz) && hz.QuadPart > 0, "bad QPC clock");
		check(!window && !render, "unexpected default renderer");
		auto backend = std::make_unique<c_sink>();
		auto& sink = *backend;
		c_renderer r(std::move(backend));
		r.initialize();
		const auto font = r.get_font(family, 15);
		check(r.is_valid(font), "missing Verdana");
#ifndef pre_p04
		if (validate)
			probe(r, sink, font);
		check(r.set_dpi_scale(scale), "scale rejected");
#endif
		std::vector<s_row> rows;
		rows.reserve(order.size() * (warmup + frames));
		for (const char cell : order) {
			const auto args = prepare(scale, cell >= '1' && cell <= '4');
			sink.m_first = true;
			sink.m_text = cell == 'f' || cell == 't' || cell == 'T';
			for (int i = 0; i < (validate ? 2 : warmup + frames); ++i) {
				r.begin_frame();
#ifndef pre_p04
				check(r.dpi_scale() == scale, "wrong scale");
#endif
				const auto before = alloc_counters();
				const auto start = validate ? 0 : ticks();
				record(r, args, font, cell);
				const auto end = validate ? 0 : ticks();
				const auto after = alloc_counters();
				r.end_frame();
				const auto count = after.m_count - before.m_count, bytes = after.m_bytes - before.m_bytes;
				check(validate || !rows.empty() || (count && bytes), "counter inactive");
				check(sink.m_received && (rows.empty() || (!count && !bytes)), "skipped or allocating frame");
				rows.push_back({ cell, i, start, end, sink.m_hash, sink.m_capacity, count, bytes });
			}
		}
		std::puts("scale,cell,frame,hz,start,end,hash,capacity,allocs,bytes,compiler");
		for (const auto& row : rows)
			std::printf("%s,%c,%d,%lld,%lld,%lld,%llu,%llu,%llu,%llu,%d\n", factor.data(), row.m_cell, row.m_frame,
				hz.QuadPart, row.m_start, row.m_end, row.m_hash, row.m_capacity, row.m_allocs, row.m_bytes, _MSC_FULL_VER);
		check(!std::fflush(stdout) && !std::ferror(stdout), "CSV output failed");
	}
}

int main(int argc, char** argv) {
	try {
		check(argc == 4 && (std::string_view(argv[3]) == "validate" || std::string_view(argv[3]) == "time"), "bad arguments");
		run(argv[1], argv[2], std::string_view(argv[3]) == "validate");
		return 0;
	} catch (const std::exception& e) {
		std::fprintf(stderr, "conversion: %s\n", e.what());
		return 1;
	}
}
