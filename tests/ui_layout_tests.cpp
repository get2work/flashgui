#include "ui_fixture.h"
#include "hosted_dx12_cases.h"
#include "../flashgui/ui_state.h"

#include <algorithm>
#include <cstdio>
#include <crtdbg.h>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>

// rows, columns, areas and the frame of windows. nothing but the ui_pixels_ cases at the end needs a device
namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using track = s_ui_track;

	constexpr uint32_t text_quad = 5; // s_shape_instance::shape_type
	constexpr s_pointf nowhere(795.f, 595.f);
	constexpr s_ui_range percent(0.f, 100.f, 1.f, " %");
	constexpr float scales[] = { 1.f, 1.25f, 1.5f, 1.75f, 2.f };
	constexpr ui_density densities[] = { ui_density::normal, ui_density::compact };

	bool near_to(double a, double b, double tolerance = 0.01) { return std::abs(a - b) <= tolerance; }
	bool same(const s_rectf& a, const s_rectf& b, double tolerance = 0.01) {
		return near_to(a.m_left, b.m_left, tolerance) && near_to(a.m_top, b.m_top, tolerance) && near_to(a.m_right, b.m_right, tolerance) && near_to(a.m_bottom, b.m_bottom, tolerance);
	}
	s_pointf at(s_pointf p, float x, float y = 0.f) { return { p.m_x + x, p.m_y + y }; }

	uint64_t id_of(std::initializer_list<c_ui_key> path) {
		uint64_t id = 0;
		for (const auto& key : path)
			id = &key + 1 == path.end() ? key.hash(id) : scope_hash(key, id);
		return id;
	}
	uint64_t scope_of(std::initializer_list<c_ui_key> path) {
		uint64_t id = 0;
		for (const auto& key : path)
			id = scope_hash(key, id);
		return id;
	}

	// edges in target pixels, like the painter
	struct s_box {
		int m_left, m_top, m_right, m_bottom;
	};

	struct s_stage {
		c_ui_fixture m_fixture;
		float m_scale;
		s_rectf m_bounds;
		s_ui_window_desc m_desc{};

		explicit s_stage(float scale = 1.f, const s_rectf& bounds = s_rectf::from_edges(20.f, 20.f, 620.f, 560.f), ui_density density = ui_density::normal)
			: m_fixture(scale), m_scale(scale), m_bounds(bounds) {
			auto style = ui().style();
			style.m_metrics = make_metrics(density);
			ui().set_style(style);
		}

		c_ui_context& ui() { return m_fixture.m_ui; }
		s_ui_state& state() { return s_ui_access::state(m_fixture.m_ui); }

		template <typename fn>
		void window(fn&& content) {
			m_desc.m_placement = &m_bounds;
			if (auto opened = ui().window("w", "Window", m_desc))
				content();
		}

		const s_ui_record& record(uint64_t id, size_t index = 0) {
			for (const auto& each : state().m_last)
				if (each.m_id == id && !index--)
					return each;
			FGUI_CHECK(!"no record of this id");
			return state().m_last.front();
		}
		const s_rectf& bounds_of(uint64_t id) { return record(id).m_bounds; }
		s_ui_entry& entry(uint64_t id) {
			auto* const found = state().find(id);
			FGUI_CHECK(found);
			return *found;
		}
		s_ui_entry& body() { return entry(piece_id(scope_of({ "w" }), ui_piece::body)); }

		int pixel(double v) const { return static_cast<int>(std::floor(v * m_scale + 0.5 + 1. / 256.)); }
		s_box pixels(const s_rectf& r) const { return { pixel(r.m_left), pixel(r.m_top), pixel(r.m_right), pixel(r.m_bottom) }; }

		// true if a shape with these pixels was drawn, and nothing of it was cut off
		bool whole(const s_box& box) const {
			const auto& list = m_fixture.m_backend->m_list;
			for (const auto& cmd : list.cmds)
				for (uint32_t i = 0; i < cmd.instance_count; ++i) {
					const auto& shape = list.instances[cmd.first_instance + i];
					if (shape.pos.x == static_cast<float>(box.m_left) && shape.pos.y == static_cast<float>(box.m_top) && shape.pos.x + shape.size.x == static_cast<float>(box.m_right) &&
						shape.pos.y + shape.size.y == static_cast<float>(box.m_bottom))
						return cmd.scissor.left <= box.m_left && cmd.scissor.top <= box.m_top && cmd.scissor.right >= box.m_right && cmd.scissor.bottom >= box.m_bottom;
				}
			std::printf("nothing was drawn at %d, %d, %d, %d\n", box.m_left, box.m_top, box.m_right, box.m_bottom);
			return false;
		}
		bool whole_ring() const {
			const auto& bounds = m_fixture.part(ui_part::focus).m_bounds;
			auto box = pixels(bounds);
			if (near_to(bounds.width(), bounds.height())) { // a check box is square wherever it lies
				box.m_right = box.m_left + pixel(bounds.width());
				box.m_bottom = box.m_top + pixel(bounds.width());
			}
			const int width = std::max(pixel(2.), 1);
			return whole({ box.m_left - width, box.m_top - width, box.m_right + width, box.m_bottom + width });
		}
	};

	// the bar itself, its part is as wide as the space that it lies in
	s_box drawn_bar(const s_stage& stage, size_t index = 0) {
		const auto lane = stage.pixels(stage.m_fixture.part(ui_part::scroll_thumb, index).m_bounds);
		for (const auto& shape : stage.m_fixture.m_backend->m_list.instances) {
			const s_box box{ static_cast<int>(shape.pos.x), static_cast<int>(shape.pos.y), static_cast<int>(shape.pos.x + shape.size.x), static_cast<int>(shape.pos.y + shape.size.y) };
			if (shape.shape_type != text_quad && box.m_left >= lane.m_left - 1 && box.m_right <= lane.m_right + 1 && std::abs(box.m_top - lane.m_top) <= 1 && std::abs(box.m_bottom - lane.m_bottom) <= 1)
				return box;
		}
		FGUI_CHECK(!"no bar was drawn");
		return {};
	}

	int allocations = 0;
	int count_allocation(int, void*, size_t, int, long, const unsigned char*, int) {
		++allocations;
		return TRUE;
	}

	// every container of this file, in a window that has room for two columns
	class c_everything {
	public:
		explicit c_everything(s_stage& stage) : m_stage(stage) {}

		void operator()() {
			auto& ui = m_stage.ui();
			m_stage.window([&] {
				ui.item("above", ui_role::none, { 0.f, 40.f });
				if (auto columns = ui.columns(2)) {
					if (auto group = ui.group("left", "Left")) {
						if (auto row = ui.row("row", { track::flex(), track::content(), track::fixed(45.f) })) {
							ui.button("a", "One");
							ui.button("b", "Natural");
							ui.button("c", "C");
						}
						if (auto row = ui.check_row("tint", "Tint", m_checked, { track::content() }))
							ui.button("edit", "Edit");
						ui.slider("slider", "Slider", m_value, percent);
					}
					if (auto group = ui.group("right", "Right", { 1 }))
						if (auto area = ui.scroll_area("area", 120.f))
							for (int i = 0; i < 9; ++i)
								ui.checkbox(i, "Check", m_checked);
				}
				if (auto row = ui.row("areas", { track::flex(1.f), track::flex(2.f) })) {
					if (auto group = ui.group("beside", "Beside"))
						ui.label("Text");
					if (auto outer = ui.scroll_area("outer", 150.f)) {
						if (auto group = ui.group("in", "Inside"))
							if (auto inner = ui.scroll_area("inner", 90.f))
								for (int i = 0; i < 6; ++i)
									ui.checkbox(i, "Check", m_checked);
						ui.item("rest", ui_role::none, { 0.f, 200.f });
					}
				}
				ui.item("below", ui_role::none, { 0.f, 500.f });
			});
		}

		s_stage& m_stage;
		bool m_checked = true;
		float m_value = 37.f;
	};
}

// rows ------------------------------------------------------------------------------------------------------------

// rules 1 to 5 of the design
FGUI_TEST(ui_tracks) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(20.3f, 20.f, 620.3f, 560.f), density);
			auto& ui = stage.ui();
			const float gap = make_metrics(density).m_control_gap, pixel = 1.f / scale + 0.01f;
			std::vector<s_rectf> cells;
			s_rectf all;
			float asked = 0.f;
			const auto cell = [&](c_ui_key key) { cells.push_back(ui.item(key, ui_role::none).m_bounds); };
			const auto natural = [&](c_ui_key key, const char* text) {
				ui.button(key, text);
				cells.push_back(stage.state().m_records.back().m_bounds);
				asked = ui.measure(text).m_x + 2.f * ui.metrics().m_control_padding;
			};
			const auto run = [&](std::initializer_list<track> tracks, auto&& content, int frames = 4) {
				for (int i = 0; i < frames; ++i) {
					cells.clear();
					stage.m_fixture.frame([&] {
						stage.window([&] {
							all = ui.item("ruler", ui_role::none).m_bounds;
							if (auto row = ui.row("row", tracks))
								content();
						});
					});
				}
			};
			const auto width = [&](size_t i) { return static_cast<float>(cells[i].width()); };
			const auto edges = [&](size_t count) {
				FGUI_CHECK(cells[0].m_left == all.m_left && cells[count - 1].m_right == all.m_right);
				for (size_t i = 1; i < count; ++i)
					FGUI_CHECK(near_to(cells[i].m_left - cells[i - 1].m_right, gap, 0.001));
			};

			// content is at its minimum in the first frame, and as wide as it wants to be in the next
			const auto mixed = [&] {
				cell(0);
				cell(1);
				natural(2, "A natural width");
				cell(3);
			};
			const std::initializer_list<track> kinds = { track::fixed(150.f), track::flex(1.f), track::content(30.f), track::flex(2.f, 100.f) };
			run(kinds, mixed, 1);
			FGUI_CHECK(near_to(width(2), 30.) && ui.output().m_redraw_after == 0.f);
			run(kinds, mixed, 1);
			FGUI_CHECK(near_to(width(0), 150.) && asked > 80.f && near_to(width(2), asked));
			const float rest = static_cast<float>(all.width()) - 3.f * gap - 150.f - asked;
			FGUI_CHECK(near_to(width(1), rest / 3.f, pixel) && near_to(width(3), rest * 2.f / 3.f, pixel));
			edges(4);

			// a minimum counts before the weights, and one that takes effect can bring in the next
			run({ track::flex(1.f), track::flex(1.f, 300.f), track::flex(2.f) }, [&] { cell(0), cell(1), cell(2); });
			const float left_over = static_cast<float>(all.width()) - 2.f * gap - 300.f;
			FGUI_CHECK(near_to(width(1), 300., pixel) && near_to(width(0), left_over / 3.f, pixel) && near_to(width(2), left_over * 2.f / 3.f, pixel));
			edges(3);
			run({ track::flex(1.f, 110.f), track::flex(1.f, 300.f), track::flex(2.f) }, [&] { cell(0), cell(1), cell(2); });
			FGUI_CHECK(near_to(width(0), 110., pixel) && near_to(width(1), 300., pixel) && near_to(width(2), left_over - 110.f, pixel));
			edges(3);

			// too little room: content gives way down to its minimum, before anything is reported
			const char* const endless = "A text that has no room in half of this window, not even in the small size of the compact look, so it is cut";
			run({ track::content(40.f), track::content(120.f), track::fixed(100.f), track::flex(1.f, 60.f) }, [&] { natural(0, endless), natural(1, endless), cell(2), cell(3); });
			FGUI_CHECK(width(0) > 40.f && width(1) > 120.f && width(0) < asked && near_to(width(2), 100.) && near_to(width(3), 60.) && ui.stats().m_problem_count == 0);
			edges(4);
			run({ track::content(40.f), track::content(120.f) }, [&] { natural(0, endless), natural(1, endless); });
			edges(2);

			// caps release width for other tracks, even one that would have hit its minimum
			const auto three = [&] { cell(0), cell(1), cell(2); };
			run({ track::flex(8.f, 0.f, 80.f), track::flex(1.f, 120.f), track::flex() }, three);
			FGUI_CHECK(near_to(width(0), 80.) && near_to(width(1), width(2), pixel));
			edges(3);
			// the reverse: a minimum leaves too little to reach what looked like a cap
			run({ track::flex(8.f, 0.f, 300.f), track::flex(1.f, 300.f), track::flex() }, three);
			FGUI_CHECK(near_to(width(1), 300.) && near_to(width(0), left_over * 8.f / 9.f, pixel));
			edges(3);
			run({ track::flex(1.f, 0.f, 100.f), track::flex(1.f, 0.f, 190.f), track::flex() }, three);
			FGUI_CHECK(near_to(width(0), 100.) && near_to(width(1), 190.));
			edges(3);
			run({ track::content(30.f, 47.f), track::flex(), track::fixed(20.f) }, [&] { natural(0, endless), cell(1), cell(2); });
			FGUI_CHECK(near_to(width(0), 47.) && near_to(width(2), 20.));
			edges(3);
			// minima win, unused space stays at the end, even if the last cell is fixed
			run({ track::content(60.f, 30.f), track::flex(1.f, 50.f, 0.f), track::fixed(10.f) }, [&] { natural(0, endless), cell(1), cell(2); });
			FGUI_CHECK(near_to(width(0), 60.) && near_to(width(1), 50.) && near_to(width(2), 10.) && cells[0].m_left == all.m_left);
			run({ track::flex(0.f, 40.f, 100.f), track::flex(1.f, 0.f, 0.f), track::flex(1.f, 10.f, 70.5f) }, three);
			FGUI_CHECK(near_to(width(0), 40.) && near_to(width(1), 0.) && near_to(width(2), 70.5));
			run({ track::flex(1e30f, 0.f, 75.f), track::flex(1.f, 0.f, std::numeric_limits<float>::quiet_NaN()), track::flex() }, three);
			FGUI_CHECK(near_to(width(0), 75.) && near_to(width(1), width(2), pixel));
			edges(3);
			run({ track::content(300.f, 10.f), track::flex(1.f, 300.f, 60.f) }, [&] { cell(0), cell(1); });
			FGUI_CHECK(near_to(width(0), 300.) && near_to(width(1), 300.) && ui.problem(0).m_problem == ui_problem::row_too_wide);

			// more children than tracks
			run({ track::fixed(100.f), track::flex(), track::flex() }, [&] {
				for (int i = 0; i < 7; ++i)
					cell(i);
			});
			FGUI_CHECK(ui.stats().m_problem_count == 0 && near_to(cells[0].m_top, all.m_bottom + ui.metrics().m_row_gap));
			for (size_t i = 3; i < 7; ++i)
				FGUI_CHECK(cells[i].m_left == cells[i - 3].m_left && cells[i].m_right == cells[i - 3].m_right && near_to(cells[i].m_top, cells[i - 3].m_bottom + ui.metrics().m_row_gap));
		}
}

// weights and minimums that nobody would write: every cell has a width, stays in its container, and comes to rest
FGUI_TEST(ui_odd_tracks) {
	const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
	const float values[] = { 0.f, -5.f, nan, infinity, -infinity, 1e30f, 0.3f, 1.f, 2.f, 24.f, 50.f, 100.f, 333.3f, 1e-30f };
	const float widths[] = { 60.f, 120.3f, 300.f, 477.7f, 700.f };
	std::mt19937 random(7);
	const auto pick = [&](const auto& from) { return from[random() % std::size(from)]; };
	for (const float scale : scales) {
		c_ui_fixture fixture(scale);
		auto& ui = fixture.m_ui;
		for (int round = 0; round <= 400; ++round) {
			std::vector<track> tracks(random() % 13);
			for (auto& each : tracks) {
				each.m_kind = static_cast<track::kind>(random() % 3);
				each.m_size = pick(values);
				each.m_min = pick(values);
			}
			float natural[8], width = pick(widths);
			for (auto& each : natural)
				each = pick(values);
			if (!round) { // the last share is less than half a pixel, and the one before it rounds up
				tracks = { track::flex(50.f, 100.f), track::flex(333.3f), track::flex(333.3f, 1.f), track::fixed(0.3f), track::flex(0.3f) };
				width = 300.f;
			}
			auto bounds = s_rectf::from_edges(10.3f, 10.f, 10.3f + width, 500.f);
			const size_t count = std::clamp(tracks.size(), size_t(1), size_t(8));
			std::vector<s_rectf> cells(count), before;
			s_rectf all;
			for (int i = 0; i < 5; ++i) {
				before = cells;
				fixture.frame([&] {
					s_ui_window_desc desc;
					desc.m_placement = &bounds;
					if (auto opened = ui.window("w", "Window", desc)) {
						all = ui.item("ruler", ui_role::none).m_bounds;
						if (auto row = ui.row(round, std::initializer_list<track>(tracks.data(), tracks.data() + tracks.size())))
							for (size_t c = 0; c < count; ++c) {
								ui.item(c, ui_role::none, { natural[c], 20.f });
								const auto& layout = s_ui_access::state(ui).m_layout; // an item can be narrower than its cell
								cells[c] = s_rectf::from_edges(layout.m_left, 0.f, layout.m_right, 0.f);
							}
					}
				});
			}
			bool right = ui.output().m_redraw_after < 0.f;
			for (size_t c = 0; c < count; ++c) {
				const auto& cell = cells[c];
				right &= std::isfinite(cell.m_left) && std::isfinite(cell.m_right) && cell.m_right >= cell.m_left && cell.m_left >= all.m_left - 0.001f;
				right &= cell.m_left == before[c].m_left && cell.m_right == before[c].m_right && (!c || cell.m_left >= cells[c - 1].m_right);
				// one that is too wide is reported and cut
				right &= ui.stats().m_problem_count != 0 || cell.m_right <= all.m_right + 0.01f;
			}
			if (!right) {
				std::printf("scale %g, round %d, %g..%g, %u problems\n", scale, round, all.m_left, all.m_right, ui.stats().m_problem_count);
				for (const auto& each : tracks)
					std::printf("    kind %d, size %g, least %g\n", static_cast<int>(each.m_kind), each.m_size, each.m_min);
				for (const auto& cell : cells)
					std::printf("    %.4f..%.4f\n", cell.m_left, cell.m_right);
			}
			FGUI_CHECK(right);
		}
	}
}

// neighbours without a gap share an edge, and it only goes to the right while the window grows
FGUI_TEST(ui_shared_edges) {
	for (const float scale : scales) {
		s_stage stage(scale);
		auto& ui = stage.ui();
		s_rectf all;
		const auto draw = [&] {
			stage.window([&] {
				all = ui.item("ruler", ui_role::none).m_bounds;
				auto gap = ui.override_metric(&s_ui_metrics::m_control_gap, 0.f);
				if (auto row = ui.row("row", { track::flex(1.f), track::flex(1.f), track::fixed(33.3f), track::flex(3.f), track::content(20.7f), track::flex(1.f) }))
					for (int i = 0; i < 6; ++i) {
						s_ui_paint face;
						face.m_part = ui_part::field;
						face.m_bounds = ui.item(i, ui_role::none).m_bounds;
						ui.paint(face);
					}
			});
		};
		int last[7]{};
		for (int step = 0; step < 90; ++step) {
			stage.m_bounds.m_right = 500.f + static_cast<float>(step) / scale;
			stage.m_fixture.frame(draw);
			int edges[7]{ stage.pixel(all.m_left) };
			for (size_t i = 0; i < 6; ++i) {
				const auto box = stage.pixels(stage.m_fixture.part(ui_part::field, i).m_bounds);
				FGUI_CHECK(box.m_left == edges[i] && box.m_right > box.m_left && stage.whole(box));
				edges[i + 1] = box.m_right;
			}
			FGUI_CHECK(edges[6] == stage.pixel(all.m_right));
			for (int i = 0; step && i < 7; ++i)
				FGUI_CHECK(edges[i] - last[i] == 0 || edges[i] - last[i] == 1);
			std::copy(std::begin(edges), std::end(edges), last);
		}

		// tiny slack on both sides of a share: rounding one up must not steal from the next
		for (const auto bounded : { track::flex(1.f, 31.1f, 31.21f), track::content(31.1f, 31.21f) }) {
			s_rectf cells[4];
			stage.m_fixture.settle([&] {
				stage.window([&] {
					all = ui.item("ruler", ui_role::none).m_bounds;
					auto gap = ui.override_metric(&s_ui_metrics::m_control_gap, 0.f);
					if (auto row = ui.row("bounded", { bounded, bounded, bounded, track::fixed(static_cast<float>(all.width()) - 93.6f) }))
						for (int i = 0; i < 4; ++i) {
							s_ui_paint face;
							face.m_part = ui_part::field;
							face.m_bounds = cells[i] = ui.item(i, ui_role::none, { 1000.f, 0.f }).m_bounds;
							ui.paint(face);
						}
				});
			});
			for (int i = 0; i < 3; ++i) {
				FGUI_CHECK(cells[i].width() >= 31.099 && cells[i].width() <= 31.211);
				FGUI_CHECK(cells[i].m_right == cells[i + 1].m_left && stage.whole(stage.pixels(cells[i])));
			}
			FGUI_CHECK(cells[3].m_right == all.m_right && near_to(cells[3].width(), all.width() - 93.6));
		}
	}
}

// L22, L23: said, cut where the row ends, and nobody else moves
FGUI_TEST(ui_too_wide) {
	s_stage stage;
	auto& ui = stage.ui();
	bool wide = false;
	int clicks = 0, others = 0;
	const auto draw = [&] {
		stage.window([&] {
			if (auto columns = ui.columns(2)) {
				if (auto group = ui.group("a", "A")) {
					if (auto row = ui.row("row", { track::fixed(wide ? 200.f : 50.f), track::fixed(wide ? 200.f : 50.f) })) {
						ui.button("first", "First");
						clicks += ui.button("second", "Second").m_activated;
					}
					ui.button("after", "After");
				}
				if (auto group = ui.group("b", "B", { 1 }))
					others += ui.button("other", "Other").m_activated;
			}
		});
	};
	stage.m_fixture.settle(draw);
	const auto a = stage.m_fixture.part(ui_part::group, 0).m_bounds, b = stage.m_fixture.part(ui_part::group, 1).m_bounds;
	const auto other = stage.bounds_of(id_of({ "w", "b", "other" })), after = stage.bounds_of(id_of({ "w", "a", "after" }));
	FGUI_CHECK(b.m_left > a.m_right);

	wide = true;
	for (int i = 0; i < 3; ++i)
		stage.m_fixture.frame(draw);
	const auto problem = ui.problem(0);
	FGUI_CHECK(ui.stats().m_problem_count == 1 && problem.m_problem == ui_problem::row_too_wide && std::string_view(problem.m_key) == "row");
	FGUI_CHECK(near_to(problem.m_needed, 408.) && near_to(problem.m_available, a.width() - 24.));
	FGUI_CHECK(same(stage.m_fixture.part(ui_part::group, 0).m_bounds, a) && same(stage.m_fixture.part(ui_part::group, 1).m_bounds, b));
	FGUI_CHECK(same(stage.bounds_of(id_of({ "w", "b", "other" })), other) && same(stage.bounds_of(id_of({ "w", "a", "after" })), after));
	// the cells keep their size, what is past the group neither shows nor reacts
	const auto& second = stage.record(id_of({ "w", "a", "row", "second" }));
	FGUI_CHECK(near_to(second.m_bounds.width(), 200.) && second.m_bounds.m_right > b.m_left && second.m_hit.m_right < b.m_left && !stage.whole(stage.pixels(second.m_bounds)));
	stage.m_fixture.click({ b.m_left + 4.f, stage.m_fixture.middle(second.m_bounds).m_y });
	stage.m_fixture.click({ second.m_hit.m_left + 20.f, stage.m_fixture.middle(second.m_bounds).m_y });
	stage.m_fixture.frame(draw);
	FGUI_CHECK(clicks == 1);

	// L24: a text with a line break stays in its row
	s_rectf line, next;
	stage.m_fixture.settle([&] {
		stage.window([&] {
			if (auto row = ui.row("row", { track::flex(), track::flex() })) {
				ui.label("two\nlines");
				line = stage.state().m_layout.m_named_bounds;
				ui.label("one");
			}
			next = ui.item("next", ui_role::none).m_bounds;
		});
	});
	FGUI_CHECK(near_to(line.height(), ui.metrics().m_row) && near_to(next.m_top, line.m_bottom + ui.metrics().m_row_gap));
}

// a minimized window has no width at all. that is no mistake, and moves nothing (L-j)
FGUI_TEST(ui_layout_minimized) {
	s_stage stage;
	auto& ui = stage.ui();
	stage.m_desc.m_fill_target = true;
	const auto draw = [&] {
		stage.window([&] {
			if (auto row = ui.row("row", { track::fixed(200.f), track::content() })) {
				ui.button("a", "A");
				ui.button("b", "Natural");
			}
			if (auto area = ui.scroll_area("area", 100.f))
				ui.item("x", ui_role::none, { 0.f, 400.f });
			ui.item("rest", ui_role::none, { 0.f, 2000.f });
		});
	};
	stage.m_fixture.settle(draw);
	stage.m_fixture.wheel({ 100.f, 150.f }, -1.f);
	stage.m_fixture.wheel({ 100.f, 500.f }, -2.f);
	stage.m_fixture.frame(draw);
	const float inner = stage.entry(scope_of({ "w", "area" })).m_values[0], outer = stage.body().m_values[0];
	const auto natural = stage.bounds_of(id_of({ "w", "row", "b" }));
	FGUI_CHECK(inner > 90.f && outer > 180.f);
	stage.m_fixture.m_backend->m_width = stage.m_fixture.m_backend->m_height = 0;
	for (int i = 0; i < 5; ++i) {
		stage.m_fixture.frame(draw);
		FGUI_CHECK(ui.stats().m_problem_count == 0);
	}
	stage.m_fixture.m_backend->m_width = 800;
	stage.m_fixture.m_backend->m_height = 600;
	stage.m_fixture.settle(draw);
	FGUI_CHECK(stage.entry(scope_of({ "w", "area" })).m_values[0] == inner && stage.body().m_values[0] == outer && same(stage.bounds_of(id_of({ "w", "row", "b" })), natural));
}

// H7, L-m: a content cell knows its width also while nobody sees it, and grows back after it was cut
FGUI_TEST(ui_content_width) {
	s_stage stage;
	auto& ui = stage.ui();
	const char* text = "A natural width";
	const uint64_t button = id_of({ "w", "row", "b" });
	const auto draw = [&] {
		stage.window([&] {
			if (auto row = ui.row("row", { track::flex(), track::content() })) {
				ui.label("Label");
				ui.button("b", text);
			}
			ui.item("rest", ui_role::none, { 0.f, 3000.f });
		});
	};
	stage.m_fixture.settle(draw);
	const double wanted = stage.bounds_of(button).width();
	FGUI_CHECK(wanted > 80.);
	stage.m_fixture.wheel({ 200.f, 300.f }, -10.f);
	for (int i = 0; i < 6; ++i) {
		stage.m_fixture.frame(draw);
		FGUI_CHECK(stage.record(button).m_hit.empty() && stage.bounds_of(button).width() == wanted);
	}
	FGUI_CHECK(ui.output().m_redraw_after < 0.f && ui.stats().m_measured == 0);
	stage.m_fixture.wheel({ 200.f, 300.f }, 100.f);
	stage.m_fixture.frame(draw);
	FGUI_CHECK(!stage.record(button).m_hit.empty() && stage.bounds_of(button).width() == wanted);

	stage.m_bounds.m_right = stage.m_bounds.m_left + 130.f;
	stage.m_fixture.settle(draw);
	FGUI_CHECK(stage.bounds_of(button).width() < wanted);
	stage.m_bounds.m_right = stage.m_bounds.m_left + 600.f;
	stage.m_fixture.frame(draw);
	FGUI_CHECK(near_to(stage.bounds_of(button).width(), wanted));

	// a row in a content cell asks for all of its cells, a group for the widest thing in it
	text = "x";
	stage.m_fixture.settle([&] {
		stage.window([&] {
			if (auto row = ui.row("outer", { track::flex(), track::content() })) {
				ui.label("Label");
				if (auto inner = ui.row("inner", { track::fixed(50.f), track::flex(1.f, 10.f), track::content() })) {
					ui.item("a", ui_role::none);
					ui.item("b", ui_role::none, { 70.f, 0.f });
					ui.item("c", ui_role::none, { 40.f, 0.f });
				}
			}
			if (auto row = ui.row("other", { track::flex(), track::content() })) {
				ui.label("Label");
				if (auto group = ui.group("group", "G"))
					if (auto check = ui.check_row("check", {}, stage.m_desc.m_title_bar, { track::fixed(200.f) }))
						ui.item("d", ui_role::none);
			}
		});
	});
	const auto a = stage.bounds_of(id_of({ "w", "outer", "inner", "a" })), c = stage.bounds_of(id_of({ "w", "outer", "inner", "c" }));
	const auto d = stage.bounds_of(id_of({ "w", "other", "group", "check", "d" }));
	FGUI_CHECK(near_to(d.width(), 200.) && near_to(c.width(), 40.) && near_to(a.width(), 50.) && near_to(c.m_left - a.m_right, 8. + 70. + 8.));
	// the label of a check row is never less than 24
	FGUI_CHECK(near_to(stage.m_fixture.part(ui_part::group).m_bounds.width(), 24. + 8. + 200. + 8. + 16. + 24.));

	// the parent gets the capped request, not the full natural width. uncapping uses the measurement already made
	float limit = 50.f;
	const auto nested = [&] {
		stage.window([&] {
			if (auto row = ui.row("outer", { track::flex(), track::content() })) {
				ui.label("Label");
				if (auto inner = ui.row("inner", { track::flex(1.f, 0.f, 40.f), track::content(0.f, limit) })) {
					ui.item("a", ui_role::none, { 200.f, 0.f });
					ui.item("c", ui_role::none, { 100.f, 0.f });
				}
			}
		});
	};
	for (const float maximum : { 50.f, -1.f }) {
		limit = maximum;
		stage.m_fixture.settle(nested);
		const auto first = stage.bounds_of(id_of({ "w", "outer", "inner", "a" })), last = stage.bounds_of(id_of({ "w", "outer", "inner", "c" }));
		FGUI_CHECK(near_to(first.width(), 40.) && near_to(last.width(), maximum > 0.f ? 50. : 100.) && near_to(last.m_right, c.m_right));
	}
}

// a program that sleeps is told when a size is only known now, or it would show the old one until the next input
FGUI_TEST(ui_late_sizes) {
	s_stage stage(1.f, s_rectf::from_edges(20.f, 20.f, 700.f, 560.f));
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	const double around = ui.metrics().m_group_header + 2. * ui.metrics().m_panel_padding;
	float natural = 40.f, inside = 60.f;
	bool second = false;
	const auto draw = [&] {
		stage.window([&] {
			if (auto row = ui.row("row", { track::flex(), track::content() })) {
				ui.item("rest", ui_role::none);
				ui.item("natural", ui_role::none, { natural, 0.f });
			}
			if (auto columns = ui.columns(2)) {
				if (auto group = ui.group("tall", "Tall"))
					ui.item("tall", ui_role::none, { 0.f, 300.f }); // the window is as high as this one, so it asks for nothing itself
				if (auto group = ui.group("group", "Group", { 1 }))
					ui.item("inside", ui_role::none, { 0.f, inside });
				if (second)
					if (auto group = ui.group("second", "Second", { 1 }))
						ui.item("inside", ui_role::none, { 0.f, 30.f });
			}
		});
	};
	const auto width = [&] { return stage.bounds_of(id_of({ "w", "row", "natural" })).width(); };
	const auto height = [&](size_t index) { return fixture.part(ui_part::group, index).m_bounds.height(); };
	const auto awake = [&] { return ui.output().m_redraw_after == 0.f; };
	fixture.settle(draw);
	FGUI_CHECK(!awake() && near_to(width(), 40.) && near_to(height(1), around + 60.));

	natural = 90.f;
	fixture.frame(draw);
	FGUI_CHECK(awake() && near_to(width(), 40.));
	fixture.frame(draw);
	FGUI_CHECK(!awake() && near_to(width(), 90.));

	inside = 100.f;
	fixture.frame(draw);
	FGUI_CHECK(awake() && near_to(height(1), around + 60.));
	fixture.frame(draw);
	FGUI_CHECK(!awake() && near_to(height(1), around + 100.));

	// a new one shows only its header at first
	second = true;
	fixture.frame(draw);
	FGUI_CHECK(awake() && near_to(height(2), ui.metrics().m_group_header));
	fixture.frame(draw);
	FGUI_CHECK(!awake() && near_to(height(2), around + 30.));
}

FGUI_TEST(ui_space) {
	const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 620.f, 560.f), density);
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			const auto metrics = make_metrics(density);
			const float gap = metrics.m_row_gap, group_gap = metrics.m_group_gap, padding = static_cast<float>(stage.pixel(metrics.m_panel_padding)) / scale;
			s_rectf a, b, c, d;
			float start = 0.f; // of the window's content
			const auto item = [&](c_ui_key key) { return ui.item(key, ui_role::none, { 0.f, 20.f }).m_bounds; };
			const auto draw = [&](auto&& content) {
				fixture.settle([&] { stage.window(content); });
				FGUI_CHECK(ui.output().m_redraw_after < 0.f);
			};
			const auto header = [&](size_t index) { return fixture.part(ui_part::group, index).m_inner.m_top; };

			// its height and the gap that is there without it
			for (const auto& [height, real] : { std::pair(37.5f, 37.5f), std::pair(1.f, 1.f), std::pair(0.f, 0.f), std::pair(-20.f, 0.f), std::pair(nan, 0.f), std::pair(infinity, 0.f), std::pair(-infinity, 0.f) }) {
				draw([&, height = height] {
					a = item("a");
					ui.space(height);
					b = item("b");
					ui.space(height);
					ui.space(height);
					c = item("c");
				});
				start = a.m_top;
				FGUI_CHECK(near_to(b.m_top - a.m_bottom, gap + real) && near_to(c.m_top - b.m_bottom, gap + 2.f * real));
			}

			// before and after groups, and in one: at its start only the height, at its end it is part of it
			draw([&] {
				ui.space(30.f);
				if (auto group = ui.group("first", "First")) {
					ui.space(10.f);
					a = item("a");
					ui.space(25.f);
				}
				ui.space(15.f);
				if (auto group = ui.group("second", "Second")) {
					ui.space(12.f);
					if (auto inner = ui.group("inner", "Inner"))
						b = item("b");
				}
				ui.space(5.f);
				c = item("c");
			});
			const auto& first = fixture.part(ui_part::group, 0), &second = fixture.part(ui_part::group, 1);
			FGUI_CHECK(near_to(header(0) - start, 30.f));
			FGUI_CHECK(near_to(a.m_top - first.m_inner.m_bottom, padding + 10.f) && near_to(first.m_bounds.m_bottom - a.m_bottom, 25.f + padding));
			FGUI_CHECK(near_to(second.m_bounds.m_top - first.m_bounds.m_bottom, group_gap + 15.f) && near_to(header(2) - second.m_inner.m_bottom, padding + 12.f));
			FGUI_CHECK(near_to(c.m_top - second.m_bounds.m_bottom, group_gap + 5.f));

			// one cell of a row, whatever its height is
			for (const float height : { 50.f, 0.f, nan }) {
				draw([&, height = height] {
					a = item("a");
					if (auto row = ui.row("row", { track::flex(), track::content(35.f), track::flex() })) {
						b = item("b");
						ui.space(height);
						c = item("c");
						item("next line");
					}
					d = item("d");
				});
				const auto next = stage.bounds_of(id_of({ "w", "row", "next line" }));
				const float line = height > 20.f ? height : 20.f;
				FGUI_CHECK(near_to(c.m_left - b.m_right, 35.f + 2.f * metrics.m_control_gap) && c.m_top == b.m_top && near_to(c.m_right, a.m_right));
				FGUI_CHECK(next.m_left == b.m_left && near_to(next.m_top - b.m_top, line + gap) && near_to(d.m_top - next.m_bottom, gap));
			}

			// in the column that was used last, and in an area: the height can be scrolled to
			draw([&] {
				if (auto columns = ui.columns(2)) {
					if (auto group = ui.group("left", "Left"))
						item("a");
					ui.space(20.f);
					if (auto group = ui.group("below", "Below"))
						item("a");
					if (auto group = ui.group("right", "Right", { 1 }))
						item("a");
				}
				a = item("a");
				if (auto area = ui.scroll_area("area", 100.f)) {
					b = item("b");
					ui.space(300.f);
				}
			});
			FGUI_CHECK(near_to(header(1) - fixture.part(ui_part::group, 0).m_bounds.m_bottom, group_gap + 20.f) && header(2) == header(0));
			const float above = static_cast<float>(b.m_top - stage.record(scope_of({ "w", "area" })).m_bounds.m_top);
			FGUI_CHECK(near_to(stage.entry(scope_of({ "w", "area" })).m_values[1], above + 20.f + 300.f + 2.f * metrics.m_focus));
		}
}

// it is nobody: no record, no Tab stop, no name for a tooltip, and nothing to do in a quiet frame
FGUI_TEST(ui_space_quiet) {
	s_stage stage;
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	bool spaced = false;
	uint64_t named = 0;
	const auto draw = [&] {
		stage.window([&] {
			ui.button("a", "A");
			if (spaced)
				ui.space(20.f);
			named = stage.state().m_layout.m_named;
			if (auto row = ui.row("row", { track::flex(), track::flex() })) {
				if (spaced)
					ui.space(40.f);
				ui.button("b", "B");
			}
		});
	};
	fixture.settle(draw);
	const size_t records = stage.state().m_last.size(), parts = fixture.m_parts.size();
	const uint32_t items = ui.stats().m_items;
	spaced = true;
	fixture.settle(draw);
	FGUI_CHECK(stage.state().m_last.size() == records && fixture.m_parts.size() == parts && ui.stats().m_items == items && named == id_of({ "w", "a" }));
	for (const uint64_t expected : { id_of({ "w", "a" }), id_of({ "w", "row", "b" }), id_of({ "w", "a" }) }) {
		fixture.key(VK_TAB);
		fixture.frame(draw);
		FGUI_CHECK(stage.state().m_focus == expected);
	}

	for (int i = 0; i < 30; ++i)
		fixture.frame(draw);
	fixture.m_log = fixture.m_backend->m_keep = false;
	fixture.frame(draw);
	allocations = 0;
#ifdef _DEBUG
	const auto previous = _CrtSetAllocHook(count_allocation);
#endif
	uint32_t measured = 0;
	for (int i = 0; i < 30; ++i) {
		fixture.frame(draw);
		measured += ui.stats().m_measured;
	}
#ifdef _DEBUG
	_CrtSetAllocHook(previous);
#endif
	FGUI_CHECK(!allocations && !measured && ui.output().m_redraw_after < 0.f);

	// outside of a window it is a mistake like any other call
	fixture.frame([&] { ui.space(10.f); });
	FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::frame_misuse);
}

// L-l, R2: groups in groups, rows and columns are right in the second frame
FGUI_TEST(ui_layout_settles) {
	s_stage stage;
	stage.m_bounds.m_right = 700.f;
	c_everything draw(stage);
	stage.m_fixture.frame(draw);
	stage.m_fixture.frame(draw);
	const auto second = stage.m_fixture.m_parts;
	const auto shapes = stage.m_fixture.m_backend->m_list.instances;
	for (int i = 0; i < 4; ++i) {
		stage.m_fixture.frame(draw);
		FGUI_CHECK(stage.m_fixture.m_parts.size() >= second.size() && stage.m_fixture.m_backend->m_list.instances.size() == shapes.size());
	}
	FGUI_CHECK(stage.ui().output().m_redraw_after < 0.f && stage.ui().stats().m_problem_count == 0);
	for (size_t i = 0; i < second.size(); ++i)
		FGUI_CHECK(second[i].m_part == stage.m_fixture.m_parts[i].m_part && same(second[i].m_bounds, stage.m_fixture.m_parts[i].m_bounds, 0.));
}

// the gap before and after a group is the same in a row as outside of one
FGUI_TEST(ui_row_gaps) {
	for (const auto density : densities) {
		s_stage stage(1.f, s_rectf::from_edges(20.f, 20.f, 620.f, 560.f), density);
		auto& ui = stage.ui();
		s_rectf before, side, after;
		bool in_row = false;
		const auto draw = [&] {
			stage.window([&] {
				before = ui.item("before", ui_role::none).m_bounds;
				if (auto row = ui.row("empty", { track::flex() })) {} // is not there
				if (in_row) {
					if (auto row = ui.row("row", { track::flex(), track::flex() })) {
						if (auto group = ui.group("group", "Group"))
							ui.label("x");
						side = ui.item("side", ui_role::none).m_bounds;
					}
				} else if (auto group = ui.group("group", "Group"))
					ui.label("x");
				if (auto row = ui.row("empty too", { track::flex() })) {}
				after = ui.item("after", ui_role::none).m_bounds;
			});
		};
		for (const bool row : { false, true }) {
			in_row = row;
			stage.m_fixture.settle(draw);
			const auto group = stage.m_fixture.part(ui_part::group).m_bounds;
			FGUI_CHECK(near_to(group.m_top - before.m_bottom, ui.metrics().m_group_gap) && near_to(after.m_top - group.m_bottom, ui.metrics().m_group_gap));
			FGUI_CHECK(!row || near_to(side.m_top, group.m_top));
		}
	}
}

// check rows ------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_check_rows) {
	s_stage stage;
	auto& ui = stage.ui();
	bool value = false, off = false, plain = false;
	int edits = 0;
	s_ui_result result;
	s_ui_trace trace;
	const auto draw = [&] {
		stage.window([&] {
			auto locked = ui.disabled(off, "Not now");
			ui.checkbox("plain", "Plain", plain);
			if (auto row = ui.check_row("tint", "Tint", value, { track::content(), track::fixed(60.f) }, &result)) {
				FGUI_CHECK(stage.state().m_layout.m_named == id_of({ "w", "tint" }));
				edits += ui.button("edit", "Edit").m_activated;
				ui.item("value", ui_role::none);
			}
			// a tooltip or popup after it is that of the check row
			FGUI_CHECK(stage.state().m_layout.m_named == id_of({ "w", "tint" }) && near_to(stage.state().m_layout.m_named_bounds.m_left, 33.));
			trace.add(result);
			ui.button("after", "After");
		});
	};
	auto& fixture = stage.m_fixture;
	fixture.settle(draw);

	// the box where that of an ordinary check box is, the cells before it
	const auto box = fixture.part(ui_part::check, 1).m_bounds, above = fixture.part(ui_part::check, 0).m_bounds;
	const auto edit = stage.bounds_of(id_of({ "w", "tint", "edit" })), cell = stage.bounds_of(id_of({ "w", "tint", "value" }));
	FGUI_CHECK(near_to(box.m_left, above.m_left) && near_to(box.m_right, above.m_right) && near_to(box.width(), 16.) && near_to(box.height(), 16.));
	FGUI_CHECK(near_to(cell.m_right, box.m_left - 8.) && near_to(cell.width(), 60.) && near_to(edit.m_right, cell.m_left - 8.));
	FGUI_CHECK(near_to(stage.bounds_of(id_of({ "w", "after" })).m_top, stage.bounds_of(id_of({ "w", "tint" })).m_bottom + 4. + 2.));

	// label and box react, the cells between them do not
	const float line = fixture.middle(box).m_y;
	const auto click = [&](float x) {
		trace = {};
		fixture.click({ x, line });
		fixture.frame(draw);
		return trace.is(1, 1, 0, 1);
	};
	FGUI_CHECK(click(40.f) && value && click(fixture.middle(box).m_x) && !value);
	FGUI_CHECK(!click(fixture.middle(cell).m_x) && !click(fixture.middle(edit).m_x) && edits == 1 && !value);
	// down on one half and up on the other is a click on the same control
	trace = {};
	fixture.down({ 40.f, line });
	fixture.up(fixture.middle(box));
	fixture.frame(draw);
	FGUI_CHECK(trace.is(1, 1, 0, 1) && value);
	// the band lies behind the whole row
	fixture.move({ 40.f, line });
	fixture.frame(draw);
	FGUI_CHECK(result.m_hovered && fixture.count(ui_part::row_hover) == 1 && near_to(fixture.part(ui_part::row_hover).m_bounds.m_right, box.m_right));
	fixture.move(fixture.middle(edit));
	fixture.frame(draw);
	FGUI_CHECK(!result.m_hovered && fixture.count(ui_part::row_hover) == 0);

	// M5: one stop of Tab, in both directions
	const auto& records = stage.state().m_last;
	FGUI_CHECK(std::count_if(records.begin(), records.end(), [](const s_ui_record& each) { return each.m_id == id_of({ "w", "tint" }) && (each.m_flags & record_tab_stop); }) == 1);
	fixture.click({ 300.f, 400.f });
	const auto tab = [&](uint8_t modifiers = 0) {
		fixture.key(VK_TAB, modifiers);
		fixture.frame(draw);
		return stage.state().m_focus;
	};
	const uint64_t stops[] = { id_of({ "w", "plain" }), id_of({ "w", "tint" }), id_of({ "w", "tint", "edit" }), id_of({ "w", "after" }) };
	for (const uint64_t stop : stops)
		FGUI_CHECK(tab() == stop);
	FGUI_CHECK(tab(modifier_shift) == stops[2] && tab(modifier_shift) == stops[1] && fixture.count(ui_part::focus) == 1);
	trace = {};
	fixture.key(VK_SPACE);
	fixture.frame(draw);
	FGUI_CHECK(trace.is(1, 1, 0, 1) && !value);

	off = true;
	fixture.settle(draw);
	FGUI_CHECK(!click(40.f) && !click(fixture.middle(box).m_x) && !value && edits == 1);

	fixture.settle([&] {
		stage.window([&] {
			if (auto row = ui.check_row("capped", "Tint", value, { track::content(30.f, 48.f), track::flex(3.f, 0.f, 60.f) })) {
				ui.item("a", ui_role::none, { 120.f, 0.f });
				ui.item("b", ui_role::none);
			}
		});
	});
	const auto a = stage.bounds_of(id_of({ "w", "capped", "a" })), b = stage.bounds_of(id_of({ "w", "capped", "b" }));
	FGUI_CHECK(near_to(a.width(), 48.) && near_to(b.width(), 60.) && near_to(b.m_right + 8., box.m_left));
	FGUI_CHECK(near_to(fixture.part(ui_part::check).m_bounds.m_right, box.m_right));
}

// columns ---------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_columns) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 640.f, 560.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		s_rectf before, after;
		int count = 2;
		const auto draw = [&] {
			stage.window([&] {
				before = ui.item("before", ui_role::none).m_bounds;
				if (auto columns = ui.columns(count)) {
					const int rows[] = { 1, 3, 1, 1 }, place[] = { 0, 1, 0, 7 };
					for (int g = 0; g < 4; ++g)
						if (auto group = ui.group(g, "Group", { place[g] }))
							for (int i = 0; i < rows[g]; ++i)
								ui.button(i, "x");
				}
				after = ui.item("after", ui_role::none).m_bounds;
			});
		};
		const auto part = [&](size_t i) { return fixture.part(ui_part::group, i).m_bounds; };
		const float gap = 16.f;
		fixture.settle(draw);
		FGUI_CHECK(near_to(part(0).m_top, before.m_bottom + gap) && near_to(part(1).m_top, part(0).m_top) && near_to(part(1).m_left, part(0).m_right + gap));
		FGUI_CHECK(near_to(part(0).width(), part(1).width(), 1.01 / scale) && part(0).m_left == before.m_left && part(1).m_right == before.m_right);
		// each column goes on below its own content, a number that is too high is the last one
		FGUI_CHECK(near_to(part(2).m_left, part(0).m_left) && near_to(part(2).m_top, part(0).m_bottom + gap));
		FGUI_CHECK(near_to(part(3).m_left, part(1).m_left) && near_to(part(3).m_top, part(1).m_bottom + gap));
		FGUI_CHECK(near_to(after.m_top, part(3).m_bottom + gap) && near_to(after.width(), before.width()));

		// three have no room, whatever is asked for. a narrow window has one, in the order of the calls
		count = 4;
		fixture.settle(draw);
		FGUI_CHECK(near_to(part(1).m_left, part(0).m_right + gap));
		stage.m_bounds.m_right = 500.f;
		fixture.settle(draw);
		for (size_t i = 1; i < 4; ++i)
			FGUI_CHECK(part(i).m_left == part(0).m_left && near_to(part(i).m_top, part(i - 1).m_bottom + gap));
	}
}

// 260 and the gap for each, 24 of padding, a pixel of rim on both sides: that is exactly enough, wherever the window lies
FGUI_TEST(ui_column_limit) {
	for (const float scale : { 1.f, 1.1f, 1.25f }) {
		s_stage stage(scale);
		auto& ui = stage.ui();
		s_rectf bounds[2];
		for (int i = 0; i < 230; ++i) {
			stage.m_bounds = s_rectf::from_extent({ 5.f + static_cast<float>(i) / scale, 20.f }, { 560.f + 2.f / scale, 540.f });
			stage.m_fixture.frame([&] {
				stage.window([&] {
					if (auto columns = ui.columns(2))
						for (int c = 0; c < 2; ++c)
							if (auto group = ui.group(c, "Group", { c }))
								bounds[c] = ui.item("x", ui_role::none).m_bounds;
				});
			});
			FGUI_CHECK(bounds[1].m_left > bounds[0].m_right);
		}
	}
}

// scroll areas ----------------------------------------------------------------------------------------------------

// what is in an area begins where its neighbours outside of it begin, and is whole at each edge
FGUI_TEST(ui_area_edges) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 620.f, 580.f), density);
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			bool checked = true, control_above = false;
			const auto draw = [&] {
				stage.window([&] {
					if (control_above)
						ui.button("control", "Control");
					else if (auto group = ui.group("above", "Above"))
						ui.label("x");
					if (auto area = ui.scroll_area("area", 150.f)) {
						if (auto group = ui.group("first", "First"))
							ui.checkbox("check", "Check", checked);
						ui.checkbox("bare", "Bare", checked);
						for (int i = 0; i < 5; ++i)
							ui.button(i, "x");
						ui.group("last", "Last", { 0, true, false }).close();
					}
					if (auto row = ui.row("row", { track::flex(), track::flex() })) {
						if (auto group = ui.group("left", "Left"))
							ui.label("x");
						if (auto area = ui.scroll_area("side", 120.f)) {
							if (auto group = ui.group("in", "In"))
								ui.checkbox("deep", "Deep", checked);
							ui.item("tall", ui_role::none, { 0.f, 200.f });
						}
					}
				});
			};
			const auto header = [&](std::initializer_list<c_ui_key> path) { return stage.pixels(stage.bounds_of(scope_of(path))); };
			fixture.settle(draw);
			const auto above = header({ "w", "above" }), first = header({ "w", "area", "first" }), left = header({ "w", "row", "left" }), in = header({ "w", "row", "side", "in" });
			FGUI_CHECK(first.m_left == above.m_left && in.m_top == left.m_top);
			FGUI_CHECK(near_to(stage.bounds_of(scope_of({ "w", "area", "first" })).m_top - fixture.part(ui_part::group).m_bounds.m_bottom, ui.metrics().m_group_gap));

			// the bars lie in the free space beside the boxes, not on them
			FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 2);
			for (size_t i = 0; i < 2; ++i) {
				const auto thumb = fixture.part(ui_part::scroll_thumb, i).m_bounds;
				const auto box = i ? stage.bounds_of(id_of({ "w", "row", "side", "in", "deep" })) : stage.bounds_of(id_of({ "w", "area", "bare" }));
				FGUI_CHECK(thumb.m_left - box.m_right >= -0.01f && drawn_bar(stage, i).m_left - stage.pixel(box.m_right) >= stage.pixel(2.));
			}

			// rings of the first and the last, and of what stands at the edge
			fixture.click({ 21.f, 575.f });
			std::vector<uint64_t> seen;
			for (int i = 0; i < 14; ++i) {
				fixture.key(VK_TAB);
				fixture.frame(draw);
				fixture.frame(draw);
				if (!stage.whole_ring())
					std::printf("%g %s: the ring of stop %d is cut\n", scale, density == ui_density::normal ? "normal" : "compact", i);
				FGUI_CHECK(stage.whole_ring());
				const auto& record = stage.record(stage.state().m_focus);
				FGUI_CHECK(record.m_hit.m_left == record.m_bounds.m_left && record.m_hit.m_right == record.m_bounds.m_right && record.m_hit.m_top == record.m_bounds.m_top && record.m_hit.m_bottom == record.m_bounds.m_bottom);
				seen.push_back(record.m_id);
			}
			for (const uint64_t id : { scope_of({ "w", "area", "first" }), scope_of({ "w", "area", "last" }), scope_of({ "w", "row", "side", "in" }) })
				FGUI_CHECK(std::find(seen.begin(), seen.end(), id) != seen.end());

			// and the band of a lit row, 5 units past it
			fixture.wheel({ 100.f, stage.record(scope_of({ "w", "area" })).m_hit.m_top + 60.f }, 100.f);
			fixture.wheel({ 40.f, 575.f }, 100.f);
			fixture.frame(draw);
			fixture.move(fixture.middle(stage.bounds_of(id_of({ "w", "area", "bare" }))));
			fixture.frame(draw);
			auto band = stage.pixels(fixture.part(ui_part::row_hover).m_bounds);
			band.m_left -= stage.pixel(5.);
			band.m_right += stage.pixel(5.);
			FGUI_CHECK(stage.whole(band));
			fixture.move(nowhere);

			// without a gap above there is nothing to reach into: the content moves, and the row above keeps all of its place
			control_above = true;
			fixture.settle(draw);
			const auto control = stage.record(id_of({ "w", "control" })).m_bounds;
			const auto& area = stage.record(scope_of({ "w", "area" }));
			const float row_end = control.m_bottom + (ui.metrics().m_row - ui.metrics().m_control) * 0.5f;
			FGUI_CHECK(area.m_hit.m_top >= row_end - 0.01f);
			FGUI_CHECK(near_to(stage.bounds_of(scope_of({ "w", "area", "first" })).m_top - row_end, 4.));
		}
}

// an area without a height ends with the window, which then has nothing to scroll itself
FGUI_TEST(ui_area_rest) {
	for (const float scale : { 1.f, 1.1f, 1.25f, 1.5f, 1.75f, 2.f })
		for (int i = 0; i < 60; ++i) {
			s_stage stage(scale, s_rectf::from_extent({ 20.f + i * 1.37f, 10.f + i * 0.73f }, { 400.f + i * 0.91f, 300.f + i * 1.13f }));
			auto& ui = stage.ui();
			const auto draw = [&] {
				stage.window([&] {
					ui.button("above", "Above");
					if (auto row = ui.row("row", { track::flex(), track::flex() })) {
						if (auto left = ui.scroll_area("left"))
							ui.item("x", ui_role::none, { 0.f, 900.f });
						if (auto right = ui.scroll_area("right"))
							ui.item("x", ui_role::none, { 0.f, 20.f });
					}
				});
			};
			for (int frame = 0; frame < 3; ++frame)
				stage.m_fixture.frame(draw);
			FGUI_CHECK(stage.m_fixture.count(ui_part::scroll_thumb) == 1 && ui.output().m_redraw_after < 0.f);
			const auto &body = stage.bounds_of(piece_id(scope_of({ "w" }), ui_piece::body)), &left = stage.bounds_of(scope_of({ "w", "row", "left" })), &right = stage.bounds_of(scope_of({ "w", "row", "right" }));
			FGUI_CHECK(near_to(left.m_bottom, body.m_bottom - stage.pixel(12.) / static_cast<double>(scale)) && near_to(right.m_bottom, left.m_bottom));
		}
}

// the same gap at the right as at the left, with and without a bar, and content that never gets narrower
FGUI_TEST(ui_bar_insets) {
	enum place { window, filled, area, grouped, popup, places };
	constexpr const char* names[] = { "window", "filled window", "area", "area in a group", "popup" };
	static_assert(std::size(names) == places);
	int wrong[places]{};
	for (const float scale : scales)
		for (const auto density : densities)
			for (int where = 0; where < places; ++where) {
				s_stage stage(scale, s_rectf::from_edges(20.3f, 20.f, 480.3f, 420.f), density);
				stage.m_desc.m_fill_target = where == filled;
				auto& ui = stage.ui();
				auto& fixture = stage.m_fixture;
				int rows = 2;
				s_rectf inner;
				const auto content = [&] {
					for (int i = 0; i < rows; ++i)
						inner = ui.item(i, ui_role::none, { 0.f, 40.f }).m_bounds;
				};
				const auto draw = [&] {
					stage.window([&] {
						if (where == window || where == filled) {
							content();
						} else if (where == area) {
							if (auto opened = ui.scroll_area("area", 200.f))
								content();
						} else if (where == grouped) {
							if (auto group = ui.group("group", "Group"))
								if (auto opened = ui.scroll_area("area", 200.f))
									content();
						} else {
							if (!stage.state().m_popups.m_count)
								ui.open_popup("popup");
							s_ui_popup_desc desc;
							desc.m_width = 240.f;
							desc.m_modal = true;
							if (auto opened = ui.popup("popup", desc))
								content();
						}
					});
				};
				fixture.settle(draw);
				const auto part = where == grouped ? ui_part::group : where == popup ? ui_part::popup : ui_part::window;
				const auto outer = stage.pixels(fixture.part(part).m_bounds);
				const auto quiet = inner;
				const auto gaps = [&] {
					const auto box = stage.pixels(inner);
					if (box.m_left - outer.m_left != outer.m_right - box.m_right)
						std::printf("%g %s, %s, %d rows: %d left, %d right\n", scale, density == ui_density::normal ? "normal" : "compact", names[where], rows, box.m_left - outer.m_left, outer.m_right - box.m_right);
					wrong[where] += box.m_left - outer.m_left != outer.m_right - box.m_right;
				};
				gaps();
				FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 0);

				rows = 40;
				fixture.settle(draw);
				gaps();
				wrong[where] += inner.m_left != quiet.m_left || inner.m_right != quiet.m_right;
				FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 1);
				// it takes the whole gap inside of the rim, and lies in the middle of that
				const auto lane = stage.pixels(fixture.part(ui_part::scroll_thumb).m_bounds), bar = drawn_bar(stage);
				const int rim = where == window || where == area || where == popup ? stage.pixel(1.) : 0;
				wrong[where] += lane.m_left != stage.pixel(inner.m_right) || std::abs(lane.m_right - (outer.m_right - rim)) > (where == area ? stage.pixel(1.) : 0);
				wrong[where] += bar.m_right - bar.m_left != stage.pixel(4.) || std::abs((bar.m_left - lane.m_left) - (lane.m_right - bar.m_right)) > 1;
			}
	for (int where = 0; where < places; ++where) {
		if (wrong[where])
			std::printf("%s: %d wrong\n", names[where], wrong[where]);
		FGUI_CHECK(!wrong[where]);
	}
}

// the bar comes while a window gets lower. nothing in it moves sideways in any step
FGUI_TEST(ui_bar_appears) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 620.f, 420.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		std::vector<s_rectf> places;
		const auto draw = [&] {
			places.clear();
			stage.window([&] {
				const auto row = [&](c_ui_key key) { places.push_back(ui.item(key, ui_role::none, { 0.f, 30.f }).m_bounds); };
				row("first");
				if (auto columns = ui.columns(2))
					for (int c = 0; c < 2; ++c)
						if (auto group = ui.group(c, "Group", { c }))
							for (int i = 0; i < 3; ++i)
								row(i);
				if (auto opened = ui.scroll_area("area", 100.f))
					for (int i = 0; i < 3; ++i)
						row(i);
			});
		};
		fixture.settle(draw);
		FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 0);
		const auto first = places;
		size_t bars = 0;
		for (int height = 400; height >= 120; height -= 4) {
			stage.m_bounds.m_bottom = 20.f + static_cast<float>(height);
			fixture.frame(draw);
			bars = (std::max)(bars, fixture.count(ui_part::scroll_thumb));
			FGUI_CHECK(places.size() == first.size());
			for (size_t i = 0; i < places.size(); ++i)
				FGUI_CHECK(places[i].m_left == first[i].m_left && places[i].m_right == first[i].m_right);
		}
		FGUI_CHECK(bars == 1);
	}
}

// all of the gap takes the mouse. a press beside the thumb is a page, and the thumb is never too short to be hit
FGUI_TEST(ui_bar_press) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 520.f, 420.f), density);
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			float height = 1000.f;
			s_rectf inner;
			const auto draw = [&] {
				stage.window([&] {
					if (auto group = ui.group("group", "Group"))
						if (auto opened = ui.scroll_area("area", 200.f))
							inner = ui.item("tall", ui_role::none, { 0.f, height }).m_bounds;
				});
			};
			fixture.settle(draw);
			const auto thumb = [&] { return fixture.part(ui_part::scroll_thumb).m_bounds; };
			const auto view = stage.record(scope_of({ "w", "group", "area" })).m_hit;
			const float start = inner.m_top, middle = fixture.middle(thumb()).m_y, pixel = 1.f / scale;
			const float edges[] = { inner.m_right + pixel, fixture.part(ui_part::group).m_bounds.m_right - 1.5f * pixel };
			FGUI_CHECK(thumb().m_top - view.m_top >= 2. && thumb().m_top - view.m_top <= 6. && thumb().height() >= 24.);

			const auto slim = drawn_bar(stage);
			for (const float x : edges)
				for (const float y : { middle, view.m_bottom - 20.f }) {
					fixture.move({ x, y });
					fixture.frame(draw);
					FGUI_CHECK(fixture.part(ui_part::scroll_thumb).m_hover == 1.f && ui.output().m_redraw_after < 0.f);
					const auto wide = drawn_bar(stage);
					FGUI_CHECK(slim.m_left - wide.m_left == wide.m_right - slim.m_right && wide.m_left < slim.m_left && wide.m_top == slim.m_top);
				}
			fixture.move({ inner.m_right - 2.f, middle });
			fixture.frame(draw);
			FGUI_CHECK(fixture.part(ui_part::scroll_thumb).m_hover == 0.f && drawn_bar(stage).m_left == slim.m_left);

			for (const float x : edges) {
				// down by a page of the area, and back
				fixture.click({ x, view.m_bottom - 10.f });
				fixture.frame(draw);
				const float moved = start - inner.m_top;
				FGUI_CHECK(near_to(moved, view.height() - ui.metrics().m_row, pixel + 0.01));
				fixture.click({ x, view.m_bottom - 10.f });
				fixture.click({ x, view.m_bottom - 10.f });
				fixture.frame(draw);
				FGUI_CHECK(near_to(start - inner.m_top, 3. * moved, 2. * pixel));
				for (int i = 0; i < 4; ++i)
					fixture.click({ x, view.m_top + 6.f });
				fixture.frame(draw);
				FGUI_CHECK(near_to(inner.m_top, start));

				// a press on the thumb moves nothing, and then it follows
				fixture.down({ x, middle });
				fixture.frame(draw);
				FGUI_CHECK(near_to(inner.m_top, start));
				fixture.move({ x, middle + 30.f });
				fixture.frame(draw);
				FGUI_CHECK(inner.m_top < start - 100.f && fixture.part(ui_part::scroll_thumb).m_press == 1.f);
				fixture.move({ x, middle });
				fixture.up({ x, middle });
				fixture.frame(draw);
				FGUI_CHECK(near_to(inner.m_top, start, 0.1));
			}
			height = 100000.f;
			fixture.settle(draw);
			FGUI_CHECK(near_to(thumb().height(), 24.));
			fixture.wheel(fixture.middle(view), -10000.f);
			fixture.frame(draw);
			FGUI_CHECK(view.m_bottom - thumb().m_bottom >= 2. && view.m_bottom - thumb().m_bottom <= 6.);
		}
}

// nothing to see below: a padding, the space at the end of a page, a pixel lost in rounding. then the wheel is not for this area
FGUI_TEST(ui_bar_none) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 520.f, 420.f), density);
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			float height = 0.f, space = 0.f;
			const auto draw = [&] {
				stage.window([&] {
					if (auto opened = ui.scroll_area("area", 200.f)) {
						ui.item("content", ui_role::none, { 0.f, height });
						ui.space(space);
					}
					ui.item("below", ui_role::none, { 0.f, 600.f });
				});
			};
			const uint64_t area = scope_of({ "w", "area" });
			height = 100.f;
			fixture.settle(draw);
			const auto view = stage.record(area).m_hit;
			const float room = static_cast<float>(view.height());
			const auto bars = [&](float content, float below) {
				height = content;
				space = below;
				fixture.settle(draw);
				const bool shown = fixture.count(ui_part::scroll_thumb) == 2; // the window has one as well
				// either the area takes the wheel, or the window around it
				const float before = stage.body().m_values[0];
				fixture.wheel(fixture.middle(view), -20.f / 96.f);
				fixture.frame(draw);
				const bool inner = stage.entry(area).m_values[0] > 0.f, outer = stage.body().m_values[0] > before;
				FGUI_CHECK(inner == shown && (outer || inner) && stage.entry(area).m_values[0] <= stage.entry(area).m_values[1]);
				fixture.wheel(fixture.middle(view), 100.f);
				fixture.wheel({ 24.f, 410.f }, 100.f);
				fixture.settle(draw);
				return shown;
			};
			const float gap = ui.metrics().m_panel_padding, pixel = 1.f / scale;
			const float free = 2.f; // of the 4 units below the content, the others are for the ring of a control at the end
			FGUI_CHECK(!bars(room - 8.f, 0.f) && !bars(room - 8.f + free, 0.f) && bars(room - 8.f + free + pixel, 0.f));
			FGUI_CHECK(!bars(room - 8.f, gap) && !bars(room - 8.f + free, gap) && bars(room - 6.f, 60.f));
			FGUI_CHECK(bars(room, 0.f) && bars(room, gap) && bars(room + 40.f, 0.f));

			// one without a bar leaves all of a step to the window, not only what it does not need itself
			const auto step = [&](float content) {
				height = content;
				space = 0.f;
				fixture.settle(draw);
				const float before = stage.body().m_values[0];
				fixture.wheel(fixture.middle(view), -20.f / 96.f);
				fixture.frame(draw);
				const float moved = stage.body().m_values[0] - before;
				fixture.wheel({ 24.f, 410.f }, 100.f);
				fixture.settle(draw);
				return moved;
			};
			const float full = step(100.f);
			FGUI_CHECK(full > 10.f && near_to(step(room - 8.f + free), full));
			bars(room + 40.f, 0.f);
			// the end of what scrolls is free again, all of it
			fixture.wheel(fixture.middle(view), -100.f);
			fixture.settle(draw);
			FGUI_CHECK(near_to(stage.bounds_of(id_of({ "w", "area", "content" })).m_bottom, stage.bounds_of(area).m_bottom - 4., pixel));
		}
}

// whether there is a bar or not, the ring of the last control has its 2 units. where they are no whole pixels it can be drawn thicker
FGUI_TEST(ui_bar_ring) {
	for (const float scale : scales) {
		int quiet = 0;
		for (float over = -2.f; over <= 14.f; over += 0.5f) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 320.f, 520.f));
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			const auto draw = [&] {
				stage.window([&] {
					for (int i = 0; i < 8; ++i) {
						const auto item = ui.item(i, ui_role::button, { 0.f, 24.f });
						if (!item.m_show_focus)
							continue;
						s_ui_paint ring;
						ring.m_part = ui_part::focus;
						ring.m_bounds = item.m_bounds;
						ui.paint(ring);
					}
				});
			};
			fixture.settle(draw);
			const uint64_t body = piece_id(scope_of({ "w" }), ui_piece::body);
			stage.m_bounds.m_bottom += stage.body().m_values[1] - static_cast<float>(stage.bounds_of(body).height()) - over;
			fixture.settle(draw);
			fixture.settle(draw);
			quiet += !fixture.count(ui_part::scroll_thumb);
			fixture.key(VK_TAB, modifier_shift);
			fixture.frame(draw);
			fixture.frame(draw);
			fixture.frame(draw);
			FGUI_CHECK(stage.state().m_focus == id_of({ "w", 7 }));
			const double room = stage.bounds_of(body).m_bottom - fixture.part(ui_part::focus).m_bounds.m_bottom;
			if (room < 1.98)
				std::printf("%g: %g units for the ring with %g too much\n", scale, room, over);
			FGUI_CHECK(room >= 1.98 && (stage.pixel(2.) != 2. * scale || stage.whole_ring()));
		}
		FGUI_CHECK(quiet >= 20 && quiet <= 26); // up to about 10 units
	}
}

// in a low area the thumb can still be moved and pressed beside. in one that is too low for that only the wheel moves it
FGUI_TEST(ui_bar_low) {
	for (const float scale : scales)
		for (const float height : { 6.f, 10.f, 14.f, 18.f, 24.f, 30.f, 44.f, 60.f }) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 420.f, 420.f));
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			const auto draw = [&] {
				stage.window([&] {
					if (auto group = ui.group("group", "Group"))
						if (auto opened = ui.scroll_area("area", height))
							ui.item("tall", ui_role::none, { 0.f, 500.f });
				});
			};
			fixture.settle(draw);
			const uint64_t area = scope_of({ "w", "group", "area" });
			const auto view = stage.record(area).m_hit;
			const auto offset = [&] { return stage.entry(area).m_values[0]; };
			const auto thumb = [&] { return fixture.part(ui_part::scroll_thumb).m_bounds; };
			const double lane = view.height() - 8.;
			FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 1 && near_to(thumb().height(), std::min(lane * 0.5, 24.)));
			FGUI_CHECK(near_to(thumb().m_top, view.m_top + 4.));

			const float x = fixture.middle(thumb()).m_x, end = view.m_bottom - 5.f;
			const auto grip = fixture.middle(thumb());
			fixture.click({ x, end });
			fixture.frame(draw);
			const bool takes = lane >= 16.;
			FGUI_CHECK(takes == (offset() > 0.f));
			fixture.wheel(fixture.middle(view), 100.f);
			fixture.frame(draw);
			fixture.frame(draw);

			// to the end and back with the thumb
			fixture.down(grip);
			fixture.frame(draw);
			FGUI_CHECK(offset() == 0.f);
			fixture.move({ x, grip.m_y + 100.f });
			fixture.frame(draw);
			fixture.frame(draw);
			FGUI_CHECK(takes ? near_to(offset(), 508. - view.height(), 0.1) && near_to(thumb().m_bottom, view.m_bottom - 4.) : offset() == 0.f);
			fixture.move(grip);
			fixture.up(grip);
			fixture.frame(draw);
			FGUI_CHECK(near_to(offset(), 0., 0.1));

			fixture.wheel(fixture.middle(view), -100.f);
			fixture.frame(draw);
			fixture.frame(draw);
			FGUI_CHECK(near_to(offset(), 508. - view.height(), 0.1) && near_to(thumb().m_bottom, view.m_bottom - 4.));
		}
}

// a thickness that cannot be, or that is more than there is room for: the content keeps about half of its width at least, and the bar lies beside it
FGUI_TEST(ui_bar_width) {
	const float usual = s_ui_metrics().m_scrollbar, nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
	const std::pair<float, float> widths[] = { { nan, usual }, { infinity, usual }, { -infinity, usual }, { -3.f, 0.f }, { 0.f, 0.f }, { 1000.f, 32.f }, { 16.f, 16.f } };
	for (const auto& [given, used] : widths)
		for (const float narrow : { 30.f, 200.f }) {
			s_stage stage(1.f, s_rectf::from_edges(20.f, 20.f, 420.f, 320.f));
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			auto style = ui.style();
			style.m_metrics.m_scrollbar = given;
			ui.set_style(style);
			FGUI_CHECK(ui.style().m_metrics.m_scrollbar == used);
			s_rectf inner;
			int index = 0;
			const std::vector<std::string> entries(30, "Entry");
			const auto draw = [&] {
				stage.window([&] {
					if (auto row = ui.row("row", { track::fixed(narrow), track::fixed(narrow * 0.5f + 20.f) })) {
						if (auto opened = ui.scroll_area("area", 100.f))
							inner = ui.item("tall", ui_role::none, { 0.f, 900.f }).m_bounds;
						ui.list_box("list", index, entries, 3);
					}
				});
			};
			fixture.settle(draw);
			for (int i = 0; i < 8; ++i)
				fixture.frame(draw);
			FGUI_CHECK(ui.output().m_redraw_after < 0.f && fixture.count(ui_part::scroll_thumb) == 2);
			FGUI_CHECK(inner.width() >= narrow * 0.4 && (used > 4.f || inner.width() == narrow));
			const auto list = fixture.part(ui_part::list).m_bounds, entry = fixture.part(ui_part::item).m_bounds;
			for (size_t i = 0; i < 2; ++i) {
				const auto lane = fixture.part(ui_part::scroll_thumb, i).m_bounds;
				// texts end 10 units before their entries
				FGUI_CHECK(near_to(lane.m_left, i ? entry.m_right - 10. : inner.m_right) && lane.m_right <= (i ? list.m_right : list.m_left) + 0.01f);
				if (used > 0.f)
					FGUI_CHECK(near_to(drawn_bar(stage, i).m_right - drawn_bar(stage, i).m_left, std::min<double>(used, lane.width()), 1.));
			}
			fixture.frame([&] {
				{
					auto thin = ui.override_metric(&s_ui_metrics::m_scrollbar, -5.f);
					FGUI_CHECK(ui.metrics().m_scrollbar == 0.f);
				}
				FGUI_CHECK(ui.metrics().m_scrollbar == used);
				draw();
			});
		}
}

// an area in a cell: its bar lies in the gap to the next cell, and that of the last one in the padding of the window
FGUI_TEST(ui_bar_cells) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 520.f, 320.f), density);
			auto& ui = stage.ui();
			auto& fixture = stage.m_fixture;
			s_rectf above[2], inner[2];
			const auto draw = [&] {
				stage.window([&] {
					for (int line = 0; line < 2; ++line)
						if (auto row = ui.row(line, { track::flex(), track::fixed(150.f) }))
							for (int i = 0; i < 2; ++i)
								if (!line)
									above[i] = ui.item(i, ui_role::none).m_bounds;
								else if (auto area = ui.scroll_area(i, 150.f))
									inner[i] = ui.item("tall", ui_role::none, { 0.f, 900.f }).m_bounds;
				});
			};
			fixture.settle(draw);
			FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 2);
			const float ends[] = { above[1].m_left, stage.bounds_of(piece_id(scope_of({ "w" }), ui_piece::body)).m_right };
			for (size_t i = 0; i < 2; ++i) {
				const auto lane = fixture.part(ui_part::scroll_thumb, i).m_bounds;
				FGUI_CHECK(inner[i].m_left == above[i].m_left && inner[i].m_right == above[i].m_right);
				FGUI_CHECK(lane.m_left == inner[i].m_right && near_to(lane.m_right, ends[i], 1.01 / scale));
			}
		}
}

// at the edge of an area that scrolls itself there is no free space left. the inner one gives way, only while it has a bar, and
// comes to rest also with content that gets lower the narrower it is
FGUI_TEST(ui_bar_nested) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 520.f, 420.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		float ratio = 0.f, height = 40.f, below = 600.f;
		s_rectf beside, inner;
		int moves = 0;
		const auto draw = [&] {
			stage.window([&] {
				beside = ui.item("beside", ui_role::none).m_bounds;
				if (auto opened = ui.scroll_area("area", 200.f)) {
					const auto before = inner;
					const float width = stage.state().m_layout.m_right - stage.state().m_layout.m_left;
					inner = ui.item("content", ui_role::none, { 0.f, height + ratio * width }).m_bounds;
					moves += inner.m_right != before.m_right;
				}
				ui.item("below", ui_role::none, { 0.f, below });
			});
		};
		const auto rest = [&] {
			fixture.settle(draw);
			fixture.settle(draw);
			moves = 0;
			for (int i = 0; i < 20; ++i)
				fixture.frame(draw);
			FGUI_CHECK(!moves && ui.output().m_redraw_after < 0.f);
			return fixture.count(ui_part::scroll_thumb);
		};
		// no bar of its own: as wide as what stands above it
		FGUI_CHECK(rest() == 1 && inner.m_left == beside.m_left && inner.m_right == beside.m_right);
		height = 400.f;
		FGUI_CHECK(rest() == 2 && near_to(beside.m_right - inner.m_right, 8.) && inner.m_left == beside.m_left);
		FGUI_CHECK(drawn_bar(stage, 0).m_left >= stage.pixel(inner.m_right) + stage.pixel(1.) && drawn_bar(stage, 0).m_right <= stage.pixel(beside.m_right));
		FGUI_CHECK(drawn_bar(stage, 1).m_left >= stage.pixel(beside.m_right));
		// and all of it again in the free space of the window, once that has no bar
		below = 40.f;
		FGUI_CHECK(rest() == 1 && inner.m_right == beside.m_right);

		// fits beside a bar, and would not fit without one
		below = 600.f;
		height = 0.f;
		const float width = static_cast<float>(beside.width()), view = static_cast<float>(stage.record(scope_of({ "w", "area" })).m_bounds.height());
		for (int i = -8; i <= 8; ++i) {
			ratio = (view - 6.f + static_cast<float>(i) * 0.5f) / (width - 4.f);
			const auto bars = rest();
			FGUI_CHECK(bars == 1 || bars == 2);
		}
	}

	// a second list with the same key has no bar, and does not paint that of the window either
	s_stage stage(1.f, s_rectf::from_edges(20.f, 20.f, 520.f, 180.f));
	int index = 0;
	for (int frame = 0; frame < 4; ++frame)
		stage.m_fixture.frame([&] {
			stage.window([&] {
				for (int i = 0; i < 2; ++i)
					stage.ui().list_box("list", index, { "one", "two", "three", "four" }, 3);
			});
		});
	FGUI_CHECK(stage.ui().stats().m_problem_count == 1 && stage.ui().problem(0).m_problem == ui_problem::duplicate_id);
	FGUI_CHECK(stage.m_fixture.count(ui_part::list) == 2 && stage.m_fixture.count(ui_part::scroll_thumb) == 2);
}

// the bar comes before what the area holds, so a press on it waits until the typed number is written, and then counts once
FGUI_TEST(ui_bar_after_edit) {
	for (const bool on_thumb : { false, true }) {
		s_stage stage(1.f, s_rectf::from_edges(20.f, 20.f, 420.f, 220.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		float value = 20.f, top = 0.f;
		int commits = 0;
		const auto draw = [&] {
			stage.window([&] {
				commits += ui.slider("s", "Slider", value, { 0.f, 100.f, 1.f }).m_committed;
				top = ui.item("tall", ui_role::none, { 0.f, 1000.f }).m_bounds.m_top;
			});
		};
		fixture.settle(draw);
		const float start = top;
		const auto thumb = fixture.part(ui_part::scroll_thumb).m_bounds;
		fixture.click(fixture.middle(ui_part::field));
		fixture.frame(draw);
		fixture.key('A', modifier_ctrl);
		for (int i = 0; i < 2; ++i)
			fixture.m_input.add_text(L'7');
		const auto middle = fixture.middle(thumb);
		const s_pointf place(middle.m_x, on_thumb ? middle.m_y : 200.f);
		fixture.move(place);
		fixture.down(place);
		if (!on_thumb)
			fixture.up(place);
		fixture.frame(draw);
		FGUI_CHECK(value == 77.f && commits == 1 && top == start && ui.output().m_redraw_after == 0.f);
		fixture.frame(draw);
		FGUI_CHECK(on_thumb ? top == start : top < start - 100.f);
		if (on_thumb) {
			fixture.move({ place.m_x, place.m_y + 30.f });
			fixture.frame(draw);
			FGUI_CHECK(top < start - 100.f);
			fixture.up({ place.m_x, place.m_y + 30.f });
		}
		const float moved = top;
		for (int i = 0; i < 3; ++i)
			fixture.frame(draw);
		FGUI_CHECK(near_to(top, moved) && value == 77.f && commits == 1 && !ui.output().m_lost_id);
	}
}

// in a narrow window the label is above its control, equally close for all kinds
FGUI_TEST(ui_narrow_labels) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 260.f, 420.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		const auto& metrics = ui.metrics();
		const float pixel = 1.f / scale, start = 20.f + metrics.m_title_bar + metrics.m_panel_padding;
		int index = 0;
		std::string text;
		s_color color{};
		s_ui_shortcut shortcut{};
		float value = 0.f;
		const std::function<void()> kinds[] = {
			[&] { ui.combo("c", "Label", index, { "a", "b" }); },
			[&] { ui.text_field("c", "Label", text); },
			[&] { ui.color_field("c", "Label", color); },
			[&] { ui.keybind("c", "Label", shortcut); }
		};
		double first = 0.;
		for (const auto& kind : kinds) {
			double next = 0.;
			fixture.settle([&] { stage.window([&] { kind(); next = ui.item("next", ui_role::none).m_bounds.m_top; }); });
			const auto field = fixture.part(ui_part::field).m_bounds;
			if (!first)
				first = field.m_top;
			FGUI_CHECK(near_to(field.m_top, first, pixel) && first - start < metrics.m_row && first - start > metrics.m_text);
			FGUI_CHECK(next - field.m_bottom > first - start - metrics.m_text * 1.5 + pixel); // closer to its label than to what follows
			FGUI_CHECK(near_to(next - field.m_bottom, metrics.m_control_gap, pixel));
			ui.set_style(ui.style());
		}
		// an error belongs to the field above it, and what follows keeps its distance from both
		double next = 0.;
		s_ui_text_field_desc desc;
		desc.m_error = "Bad";
		fixture.settle([&] { stage.window([&] { ui.text_field("c", "Label", text, desc); next = ui.item("next", ui_role::none).m_bounds.m_top; }); });
		FGUI_CHECK(near_to(next - fixture.part(ui_part::field).m_bounds.m_bottom, metrics.m_row_gap + metrics.m_text_small * 1.5 + metrics.m_control_gap, pixel));
		fixture.settle([&] { stage.window([&] { ui.slider("c", "Label", value); }); });
		const float line = start + metrics.m_row;
		FGUI_CHECK(near_to(fixture.middle(ui_part::track).m_y, line + metrics.m_control * 0.5f, pixel) && fixture.middle(ui_part::field).m_y < line);
	}
}

// tooltip() and open_popup() refer to nothing outside of an area, and after it to nothing that may be scrolled out
FGUI_TEST(ui_area_named) {
	s_stage stage;
	auto& ui = stage.ui();
	auto& layout = stage.state().m_layout;
	const auto none = [&] { return !layout.m_named && layout.m_named_bounds.empty(); };
	const auto tip = [&] { return std::string_view(stage.state().m_tip.m_text, stage.state().m_tip.m_id ? stage.state().m_tip.m_size : 0); };
	const std::string long_text(200, 'm');
	const auto draw = [&] {
		stage.window([&] {
			ui.button("before", "Before");
			const uint64_t before = id_of({ "w", "before" });
			if (auto area = ui.scroll_area("area", 60.f)) {
				FGUI_CHECK(none());
				for (int i = 0; i < 4; ++i)
					ui.button(i, "x");
				FGUI_CHECK(layout.m_named == id_of({ "w", "area", 3 }));
			}
			FGUI_CHECK(none());

			// rows and columns are no things of their own
			ui.button("next", "Next");
			const uint64_t next = id_of({ "w", "next" });
			FGUI_CHECK(next != before && layout.m_named == next);
			if (auto columns = ui.columns(2)) {
				FGUI_CHECK(layout.m_named == next);
				if (auto row = ui.row("row", { track::flex(), track::flex() })) {
					FGUI_CHECK(layout.m_named == next);
					ui.button("in", "In");
				}
			}
			FGUI_CHECK(layout.m_named == id_of({ "w", "row", "in" }));
		});
	};
	stage.m_fixture.settle(draw);
	FGUI_CHECK(tip().empty());
}

// each area takes what it can and passes on the rest, the innermost first
FGUI_TEST(ui_nested_scroll) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 620.f, 420.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		float inner_height = 300.f, outer_rest = 400.f;
		s_rectf inner_item, rest;
		const auto draw = [&] {
			stage.window([&] {
				if (auto row = ui.row("row", { track::flex(), track::flex() })) {
					if (auto group = ui.group("left", "Left"))
						ui.label("Text");
					if (auto outer = ui.scroll_area("outer", 200.f)) {
						ui.item("top", ui_role::none, { 0.f, 40.f });
						if (auto group = ui.group("group", "Group"))
							if (auto inner = ui.scroll_area("inner", 100.f))
								inner_item = ui.item("x", ui_role::none, { 0.f, inner_height }).m_bounds;
						rest = ui.item("rest", ui_role::none, { 0.f, outer_rest }).m_bounds;
					}
				}
				ui.item("below", ui_role::none, { 0.f, 700.f });
			});
		};
		fixture.settle(draw);
		auto& inner = stage.entry(scope_of({ "w", "row", "outer", "group", "inner" }));
		auto& outer = stage.entry(scope_of({ "w", "row", "outer" }));
		auto& body = stage.body();
		const auto limit = [](const s_ui_entry& entry) { return entry.m_values[1] - entry.m_values[2]; };
		const auto turn = [&](float units) {
			// wherever it is now
			fixture.wheel(fixture.middle(stage.record(scope_of({ "w", "row", "outer", "group", "inner" })).m_hit), -units / 96.f);
			fixture.frame(draw);
		};
		const float inside = limit(inner), around = limit(outer);
		FGUI_CHECK(near_to(inside, 204.) && around > 100.f);
		turn(100.f);
		FGUI_CHECK(near_to(inner.m_values[0], 100.) && outer.m_values[0] == 0.f && body.m_values[0] == 0.f);
		turn(inside - 100.f + 30.f);
		FGUI_CHECK(near_to(inner.m_values[0], inside) && near_to(outer.m_values[0], 30.) && body.m_values[0] == 0.f);
		turn(around - 30.f + 20.f > 60.f ? 60.f : 10.f);
		const float outer_now = outer.m_values[0];
		FGUI_CHECK(outer_now > 30.f && near_to(inner.m_values[0], inside));
		turn(-20.f);
		FGUI_CHECK(near_to(inner.m_values[0], inside - 20.) && outer.m_values[0] == outer_now);
		turn(-inside - 10.f);
		FGUI_CHECK(inner.m_values[0] == 0.f && near_to(outer.m_values[0], outer_now - 30.));

		// through all three in one turn
		turn(inside + around - outer.m_values[0] + 50.f);
		FGUI_CHECK(near_to(inner.m_values[0], inside) && near_to(outer.m_values[0], around) && near_to(body.m_values[0], 50.));
		// the end of what is scrolled lies above the padding of its area
		const auto& inner_view = stage.record(scope_of({ "w", "row", "outer", "group", "inner" })).m_bounds;
		FGUI_CHECK(near_to(inner_item.m_bottom, inner_view.m_bottom - 4., 0.51 / scale + 0.01));

		// what is in both gets shorter: the ends follow. too short for one frame only, and the place is kept
		inner_height = 150.f;
		fixture.frame(draw);
		inner_height = 300.f;
		fixture.settle(draw);
		FGUI_CHECK(near_to(inner.m_values[0], inside));
		inner_height = 150.f;
		outer_rest = 250.f;
		fixture.settle(draw);
		FGUI_CHECK(near_to(inner.m_values[0], 54.) && near_to(outer.m_values[0], around - 150.));
		FGUI_CHECK(near_to(rest.m_bottom, stage.record(scope_of({ "w", "row", "outer" })).m_bounds.m_bottom - 4., 0.51 / scale + 0.01));
		inner_height = 50.f;
		fixture.settle(draw);
		FGUI_CHECK(inner.m_values[0] == 0.f && ui.output().m_redraw_after < 0.f);
	}
}

// Tab brings its control into view through all areas around it, forwards and back
FGUI_TEST(ui_nested_reveal) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 620.f, 320.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		const auto draw = [&] {
			stage.window([&] {
				for (int i = 0; i < 8; ++i)
					ui.button(i, "x");
				if (auto row = ui.row("row", { track::flex(), track::flex() })) {
					ui.button("beside", "Beside");
					if (auto outer = ui.scroll_area("outer", 180.f)) {
						for (int i = 0; i < 5; ++i)
							ui.button(i, "x");
						if (auto group = ui.group("group", "Group"))
							if (auto inner = ui.scroll_area("inner", 80.f))
								for (int i = 0; i < 6; ++i)
									ui.button(i, "x");
						ui.button("last", "Last");
					}
				}
				for (int i = 10; i < 18; ++i)
					ui.button(i, "x");
			});
		};
		fixture.settle(draw);
		for (const uint8_t modifiers : { uint8_t(0), uint8_t(modifier_shift) })
			for (int i = 0; i < 30; ++i) {
				fixture.key(VK_TAB, modifiers);
				fixture.frame(draw);
				const auto& record = stage.record(stage.state().m_focus);
				const bool shown = record.m_hit.m_top == record.m_bounds.m_top && record.m_hit.m_bottom == record.m_bounds.m_bottom && record.m_hit.m_left == record.m_bounds.m_left && record.m_hit.m_right == record.m_bounds.m_right;
				if (!shown || !stage.whole_ring())
					std::printf("%g: stop %d is not whole\n", scale, i);
				FGUI_CHECK(shown && stage.whole_ring());
			}

		// manual placement neither advances the cursor nor replaces the nested scroll origins and clips
		s_ui_item own;
		int clicks = 0;
		const auto manual = [&] {
			stage.window([&] {
				if (auto outer = ui.scroll_area("outside", 120.f)) {
					ui.space(72.f);
					if (auto inner = ui.scroll_area("inside", 90.f)) {
						const auto origin = ui.item("origin", ui_role::none, { 0.f, 360.f }).m_bounds;
						own = ui.item_at("manual", ui_role::button, s_rectf::from_edges(4.f, 112.f, 90.f, 142.f));
						FGUI_CHECK(near_to(own.m_bounds.m_top, origin.m_top + 112.) && near_to(own.m_bounds.m_left, origin.m_left + 4.));
						clicks += ui.button_behavior(own).m_activated;
						if (own.m_visible) {
							s_ui_paint face;
							face.m_part = ui_part::field;
							face.m_bounds = own.m_bounds;
							ui.paint(face);
						}
					}
				}
			});
		};
		fixture.settle(manual);
		FGUI_CHECK(!own.m_visible && stage.record(own.m_id).m_hit.empty());
		fixture.click(fixture.middle(own.m_bounds));
		fixture.frame(manual);
		FGUI_CHECK(clicks == 0 && ui.event_used(1)); // outside both areas, but still in the window
		fixture.key(VK_TAB);
		fixture.frame(manual);
		FGUI_CHECK(own.m_show_focus && own.m_visible && ui.event_used(0));
		FGUI_CHECK(same(stage.record(own.m_id).m_hit, own.m_bounds) && stage.whole(stage.pixels(own.m_bounds)));
		fixture.click(fixture.middle(own.m_bounds));
		fixture.frame(manual);
		FGUI_CHECK(clicks == 1);
	}
}

// movement --------------------------------------------------------------------------------------------------------

// drawn shapes and clips move by the same whole pixels as the window, whatever cell or area they are in
FGUI_TEST(ui_layout_drag) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(30.3f, 25.f, 670.3f, 545.f), density);
			c_everything draw(stage);
			auto& fixture = stage.m_fixture;
			fixture.settle(draw);
			fixture.wheel(fixture.middle(stage.record(scope_of({ "w", "right", "area" })).m_hit), -0.37f);
			fixture.frame(draw);
			const s_pointf grab(200.f, 40.f);
			fixture.down(grab);
			fixture.frame(draw);
			const auto first = fixture.m_backend->m_list;
			FGUI_CHECK(fixture.count(ui_part::group) == 4 && first.instances.size() > 100);
			for (int step = 1; step <= 60; ++step) {
				fixture.move(at(grab, step / scale, step / scale * 0.5f));
				fixture.frame(draw);
				const auto& now = fixture.m_backend->m_list;
				FGUI_CHECK(now.instances.size() == first.instances.size() && now.cmds.size() == first.cmds.size());
				const float x = now.instances[0].pos.x - first.instances[0].pos.x, y = now.instances[0].pos.y - first.instances[0].pos.y;
				FGUI_CHECK(x == static_cast<float>(step));
				int wrong = 0;
				for (size_t i = 0; i < now.instances.size(); ++i) {
					const auto &a = now.instances[i], &b = first.instances[i];
					wrong += a.pos.x != b.pos.x + x || a.pos.y != b.pos.y + y || a.size.x != b.size.x || a.size.y != b.size.y;
				}
				for (size_t i = 0; i < now.cmds.size(); ++i) {
					const auto &a = now.cmds[i].scissor, &b = first.cmds[i].scissor;
					if (b.left > 0)
						wrong += a.left != b.left + static_cast<int>(x) || a.right != b.right + static_cast<int>(x) || a.top != b.top + static_cast<int>(y) || a.bottom != b.bottom + static_cast<int>(y);
				}
				if (wrong)
					std::printf("%g %s, step %d: %d shapes and clips moved by another distance\n", scale, density == ui_density::normal ? "normal" : "compact", step, wrong);
				FGUI_CHECK(!wrong);
			}
		}
}

// an area in a cell scrolls as a whole, in thirds of a pixel
FGUI_TEST(ui_layout_scroll) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(30.3f, 25.f, 670.3f, 545.f));
		c_everything draw(stage);
		auto& fixture = stage.m_fixture;
		fixture.settle(draw);
		const uint64_t area = scope_of({ "w", "right", "area" });
		const auto view = stage.record(area).m_hit;
		const s_pointf over(view.m_right - 14.f, view.m_top + 50.f); // beside the rows
		const auto positions = [&] {
			std::vector<s_box> boxes;
			for (int i = 0; i < 9; ++i)
				boxes.push_back(stage.pixels(stage.bounds_of(id_of({ "w", "right", "area", i }))));
			return boxes;
		};
		const auto first = positions();
		int moved = 0;
		for (int step = 1; step <= 90; ++step) {
			fixture.wheel(over, -1.f / 3.f / scale / 96.f);
			fixture.frame(draw);
			const auto now = positions();
			moved = first[0].m_top - now[0].m_top;
			FGUI_CHECK(std::abs(moved - step / 3.f) <= 1.f);
			for (size_t i = 0; i < now.size(); ++i)
				FGUI_CHECK(first[i].m_top - now[i].m_top == moved && first[i].m_bottom - now[i].m_bottom == moved && first[i].m_left == now[i].m_left);
		}
		FGUI_CHECK(moved >= 29);
	}
}

// the corner goes with the pointer. what stands left in a cell keeps its distance to that side, what stands right to the other
FGUI_TEST(ui_layout_resize) {
	for (const float scale : scales)
		for (const auto density : densities) {
			s_stage stage(scale, s_rectf::from_edges(30.3f, 25.f, 670.3f, 545.f), density);
			c_everything draw(stage);
			auto& fixture = stage.m_fixture;
			fixture.settle(draw);
			const s_pointf corner(stage.m_bounds.m_right - 5.f, stage.m_bounds.m_bottom - 5.f);
			fixture.move(corner);
			fixture.down(corner);
			fixture.frame(draw);

			struct s_look {
				std::vector<s_box> m_parts;
				s_box m_window, m_group, m_right_group;
				std::vector<int> m_labels; // left edges of the glyphs of the check boxes in the right column
				std::vector<s_box> m_checks;
			};
			const auto look = [&] {
				s_look result;
				for (const auto& part : fixture.m_parts)
					result.m_parts.push_back(stage.pixels(part.m_bounds));
				result.m_window = stage.pixels(fixture.part(ui_part::window).m_bounds);
				result.m_group = stage.pixels(fixture.part(ui_part::group, 0).m_bounds);
				result.m_right_group = stage.pixels(fixture.part(ui_part::group, 1).m_bounds);
				const auto view = stage.pixels(stage.record(scope_of({ "w", "right", "area" })).m_hit);
				for (const auto& shape : fixture.m_backend->m_list.instances)
					if (shape.shape_type == text_quad && shape.pos.x > view.m_left && shape.pos.x < view.m_left + 60.f * scale && shape.pos.y > view.m_top && shape.pos.y < view.m_bottom)
						result.m_labels.push_back(static_cast<int>(shape.pos.x));
				for (size_t i = 1; i < fixture.count(ui_part::check); ++i)
					if (const auto box = stage.pixels(fixture.part(ui_part::check, i).m_bounds); box.m_top < view.m_bottom && box.m_left > result.m_right_group.m_left)
						result.m_checks.push_back(box);
				return result;
			};
			auto before = look();
			const auto origin = before;
			FGUI_CHECK(!before.m_labels.empty() && !before.m_checks.empty());
			for (int step = 1; step <= 80; ++step) {
				const int way = step <= 50 ? 1 : -1, distance = step <= 50 ? step : 100 - step;
				fixture.move(at(corner, distance / scale, distance / scale * 0.5f));
				fixture.frame(draw);
				const auto now = look();
				FGUI_CHECK(now.m_window.m_left == origin.m_window.m_left && now.m_window.m_top == origin.m_window.m_top && now.m_window.m_right == origin.m_window.m_right + distance);
				FGUI_CHECK(now.m_parts.size() == before.m_parts.size() && now.m_labels.size() == before.m_labels.size() && now.m_checks.size() == before.m_checks.size());
				// nothing goes back, or faster than the pointer
				for (size_t i = 0; i < now.m_parts.size(); ++i) {
					const auto &a = now.m_parts[i], &b = before.m_parts[i];
					for (const int by : { a.m_left - b.m_left, a.m_right - b.m_right, a.m_bottom - b.m_bottom, a.m_top - b.m_top }) {
						if (by * way < 0 || by * way > 1)
							std::printf("%g, step %d: part %zu moved by %d\n", scale, step, i, by);
						// the length of a thumb is the share that is seen, it can take two at once
						FGUI_CHECK(by * way >= 0 && by * way <= (fixture.m_parts[i].m_part == ui_part::scroll_thumb ? 2 : 1));
					}
				}
				FGUI_CHECK(now.m_group.m_left == origin.m_group.m_left && now.m_window.m_right - now.m_right_group.m_right == origin.m_window.m_right - origin.m_right_group.m_right);
				for (size_t i = 0; i < now.m_labels.size(); ++i)
					FGUI_CHECK(now.m_labels[i] - now.m_right_group.m_left == origin.m_labels[i] - origin.m_right_group.m_left);
				for (size_t i = 0; i < now.m_checks.size(); ++i)
					FGUI_CHECK(now.m_right_group.m_right - now.m_checks[i].m_right == origin.m_right_group.m_right - origin.m_checks[i].m_right && now.m_checks[i].m_right - now.m_checks[i].m_left == origin.m_checks[i].m_right - origin.m_checks[i].m_left);
				before = now;
			}
			fixture.up(at(corner, 20.f / scale, 20.f / scale * 0.5f));
			fixture.frame(draw);

			// the application sets any width, and the rim is as thick as before
			for (int step = 0; step < 40; ++step) {
				stage.m_bounds.m_right += 0.13f / scale;
				fixture.frame(draw);
				const auto now = look();
				FGUI_CHECK(now.m_window.m_right - now.m_right_group.m_right == origin.m_window.m_right - origin.m_right_group.m_right);
			}
		}
}

// windows ---------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_resize) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(100.f, 100.f, 500.f, 400.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		int clicks = 0;
		const auto draw = [&] {
			stage.window([&] {
				for (int i = 0; i < 20; ++i)
					clicks += ui.button(i, "As wide as the window").m_activated;
			});
		};
		const auto is = [&](float width, float height) {
			const auto& b = stage.m_bounds;
			if (!near_to(b.width(), width) || !near_to(b.height(), height))
				std::printf("%g: %g x %g instead of %g x %g\n", scale, b.width(), b.height(), width, height);
			return near_to(b.m_left, 100.) && near_to(b.m_top, 100.) && near_to(b.width(), width) && near_to(b.height(), height);
		};
		fixture.settle(draw);
		FGUI_CHECK(fixture.part(ui_part::window).m_value == 1.f && ui.output().m_cursor == ui_cursor::arrow);

		const s_pointf corner(494.f, 394.f);
		fixture.move(corner);
		fixture.frame(draw);
		FGUI_CHECK(ui.output().m_cursor == ui_cursor::resize && fixture.part(ui_part::window).m_hover == 1.f && is(400.f, 300.f));
		fixture.down(corner);
		fixture.frame(draw);
		FGUI_CHECK(is(400.f, 300.f) && fixture.part(ui_part::window).m_press == 1.f);
		fixture.move(at(corner, 52.f, 28.f));
		fixture.frame(draw);
		FGUI_CHECK(is(452.f, 328.f) && ui.output().m_cursor == ui_cursor::resize);

		// at the limits it stops, and the corner is under the pointer again on the way back
		fixture.move({ 0.f, 0.f });
		fixture.frame(draw);
		FGUI_CHECK(is(240.f, 160.f));
		fixture.move({ 5000.f, 5000.f });
		fixture.frame(draw);
		FGUI_CHECK(is(700.f, 500.f));
		fixture.move(at(corner, -20.f, 16.f));
		fixture.frame(draw);
		FGUI_CHECK(is(380.f, 316.f));
		fixture.up(at(corner, 12.f, 8.f));
		fixture.move(at(corner, 100.f, 60.f));
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(is(412.f, 308.f) && ui.output().m_cursor == ui_cursor::arrow && clicks == 0);

		// Escape lets go, a click changes nothing, and what lies below the corner never gets it (M14)
		stage.m_bounds = s_rectf::from_edges(100.f, 100.f, 500.f, 400.f);
		fixture.frame(draw);
		fixture.move(corner);
		fixture.down(corner);
		fixture.frame(draw);
		fixture.key(VK_ESCAPE);
		fixture.move(at(corner, 80.f, 80.f));
		fixture.frame(draw);
		fixture.up(at(corner, 80.f, 80.f));
		fixture.frame(draw);
		FGUI_CHECK(is(400.f, 300.f));
		for (int i = 0; i < 9; ++i) {
			fixture.click({ 485.2f, 385.2f });
			fixture.frame(draw);
			fixture.wheel({ 200.f, 200.f }, -4.f / 96.f);
			fixture.frame(draw);
		}
		FGUI_CHECK(clicks == 0 && is(400.f, 300.f));
		// nor does the thumb at the end of its way
		fixture.wheel({ 200.f, 200.f }, -100.f);
		fixture.frame(draw);
		const auto thumb = fixture.part(ui_part::scroll_thumb).m_bounds;
		FGUI_CHECK(thumb.m_bottom <= 400.f - 16.f + 0.51f && thumb.m_bottom > 400.f - 18.f);
		// the content is at its end, and stays there while the window gets taller
		fixture.down(corner);
		fixture.move(at(corner, 0.f, 48.f));
		fixture.frame(draw);
		const auto last = stage.bounds_of(id_of({ "w", 19 }));
		FGUI_CHECK(is(400.f, 348.f) && near_to(last.m_bottom, 448. - 1. - 12. - 2., 1.));
		fixture.up(at(corner, 0.f, 48.f));
		fixture.frame(draw);

		// the application may take it back in any frame
		stage.m_bounds = s_rectf::from_edges(100.f, 100.f, 460.f, 380.f);
		fixture.frame(draw);
		FGUI_CHECK(is(360.f, 280.f));
	}
}

// the scale changes while the corner is held: at rest nothing happens, and a movement in that frame counts
FGUI_TEST(ui_resize_rescale) {
	s_stage stage(1.f, s_rectf::from_edges(100.f, 100.f, 400.f, 300.f));
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	const auto draw = [&] { stage.window([&] { ui.button("b", "B"); }); };
	const auto rescale = [&](float scale) {
		FGUI_CHECK(fixture.m_renderer->set_dpi_scale(scale));
		fixture.m_backend->m_width = static_cast<uint32_t>(800 * scale);
		fixture.m_backend->m_height = static_cast<uint32_t>(600 * scale);
	};
	fixture.settle(draw);
	const s_pointf corner(394.f, 294.f); // the fixture goes on sending pixels
	fixture.move(corner);
	fixture.down(corner);
	fixture.move(at(corner, 30.f, 30.f));
	fixture.frame(draw);
	FGUI_CHECK(near_to(stage.m_bounds.m_right, 430.) && near_to(stage.m_bounds.m_bottom, 330.));
	for (const float scale : { 1.5f, 1.25f, 1.75f }) {
		rescale(scale);
		for (int i = 0; i < 3; ++i) {
			fixture.frame(draw);
			FGUI_CHECK(near_to(stage.m_bounds.m_right, 430.) && near_to(stage.m_bounds.m_bottom, 330.));
		}
	}
	rescale(1.5f);
	fixture.move(at(corner, 60.f, 30.f));
	fixture.frame(draw);
	FGUI_CHECK(near_to(stage.m_bounds.m_right, 450.) && near_to(stage.m_bounds.m_bottom, 330.));
	fixture.move(at(corner, 60.f, 60.f));
	fixture.up(at(corner, 60.f, 60.f));
	fixture.frame(draw);
	FGUI_CHECK(near_to(stage.m_bounds.m_right, 450.) && near_to(stage.m_bounds.m_bottom, 350.));
}

// nothing jumps when the window was not as it should be before
FGUI_TEST(ui_resize_odd) {
	const auto hold = [](s_stage& stage, s_pointf corner, auto&& draw) {
		stage.m_fixture.settle(draw);
		stage.m_fixture.move(corner);
		stage.m_fixture.down(corner);
		stage.m_fixture.frame(draw);
	};
	{
		// taller than the target: its corner is at the lower edge. touched it keeps its height, moved it takes the one that is seen
		s_stage stage(1.f, s_rectf::from_edges(100.f, 0.f, 400.f, 520.f));
		stage.m_fixture.m_backend->m_height = 400;
		const auto draw = [&] { stage.window([&] { stage.ui().button("b", "B"); }); };
		const s_pointf corner(394.f, 394.f);
		hold(stage, corner, draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_bottom, 520.));
		stage.m_fixture.move(at(corner, 10.f));
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_right, 410.) && near_to(stage.m_bounds.m_bottom, 520.));
		stage.m_fixture.move(at(corner, 10.f, -50.f));
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_bottom, 350.));
	}
	{
		// smaller than its minimum, as the application wanted it
		s_stage stage(1.f, s_rectf::from_edges(100.f, 100.f, 280.f, 220.f));
		const auto draw = [&] { stage.window([&] { stage.ui().button("b", "B"); }); };
		const s_pointf corner(274.f, 214.f);
		hold(stage, corner, draw);
		stage.m_fixture.move(at(corner, 1.f, -1.f));
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.width(), 181.) && near_to(stage.m_bounds.height(), 120.));
	}
	{
		// partly outside: the edge is not pulled in, and the window is not pushed away from the left one
		s_stage stage(1.f, s_rectf::from_edges(500.f, 100.f, 806.f, 400.f));
		const auto draw = [&] { stage.window([&] { stage.ui().button("b", "B"); }); };
		const s_pointf corner(796.f, 394.f);
		hold(stage, corner, draw);
		stage.m_fixture.move(at(corner, 0.f, 10.f));
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_right, 806.) && near_to(stage.m_bounds.m_bottom, 410.));

		stage.m_fixture.move(at(corner, -1.f, 10.f));
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_right, 805.));
		stage.m_fixture.up(at(corner, 0.f, 10.f));
		stage.m_fixture.frame(draw);
		stage.m_bounds = s_rectf::from_edges(-300.f, 100.f, 100.f, 400.f);
		stage.m_fixture.settle(draw);
		stage.m_fixture.down({ 94.f, 394.f });
		stage.m_fixture.move({ 4.f, 394.f });
		stage.m_fixture.frame(draw);
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_left, -300.) && near_to(stage.m_bounds.m_right, 48.));
	}
	{
		// values that are none
		s_stage stage(1.f, s_rectf::from_edges(100.f, 100.f, 400.f, 400.f));
		stage.m_desc.m_min_size = { std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::infinity() };
		const auto draw = [&] { stage.window([&] { stage.ui().button("b", "B"); }); };
		hold(stage, { 394.f, 394.f }, draw);
		stage.m_fixture.move({ 0.f, 0.f });
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.width(), 48.) && near_to(stage.m_bounds.height(), 40. + 56.));
	}
	for (const bool filled : { false, true }) {
		s_stage stage(1.f, s_rectf::from_edges(100.f, 100.f, 400.f, 400.f));
		stage.m_desc.m_resizable = filled;
		stage.m_desc.m_fill_target = filled;
		const auto draw = [&] { stage.window([&] { stage.ui().button("b", "B"); }); };
		const s_pointf corner = filled ? s_pointf(794.f, 594.f) : s_pointf(394.f, 394.f);
		hold(stage, corner, draw);
		stage.m_fixture.move(at(corner, -50.f, -50.f));
		stage.m_fixture.frame(draw);
		FGUI_CHECK(near_to(stage.m_bounds.m_right, 400.) && stage.m_fixture.part(ui_part::window).m_value == 0.f && stage.ui().output().m_cursor == ui_cursor::arrow);
	}
}

// it is the program window: no rim and no round corner, or the clear color would show there. what is in it stays where it was
FGUI_TEST(ui_filled_edges) {
	for (const float scale : scales)
		for (const bool titled : { false, true }) {
			s_stage stage(scale, s_rectf::from_edges(0.f, 0.f, 800.f, 600.f));
			stage.m_desc.m_title_bar = titled;
			s_rectf inside[2];
			for (const bool filled : { false, true }) {
				stage.m_desc.m_fill_target = filled;
				stage.m_fixture.settle([&] { stage.window([&] { inside[filled] = stage.ui().item("inside", ui_role::none).m_bounds; }); });
				const auto& list = stage.m_fixture.m_backend->m_list;
				const auto& face = list.instances[list.cmds[0].first_instance]; // the first shape of the lowest window
				FGUI_CHECK(face.pos.x == 0.f && face.pos.y == 0.f && face.size.x == 800.f * scale && face.size.y == 600.f * scale);
				const auto& radii = face.params;
				const bool square = radii.x == 0.f && radii.y == 0.f && radii.z == 0.f && radii.w == 0.f && face.stroke_width == 0.f;
				FGUI_CHECK(square == filled && stage.m_fixture.part(ui_part::window).m_value_end == (filled ? 1.f : 0.f));
			}
			FGUI_CHECK(same(inside[0], inside[1], 0.));
		}
}

// H6: it is as large as the target in every frame, and all others lie on it
FGUI_TEST(ui_filled_layout) {
	for (const float scale : scales) {
		s_stage stage(scale);
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		auto tool = s_rectf::from_edges(300.f, 200.f, 600.f, 400.f);
		int main_clicks = 0;
		const auto draw = [&] {
			s_ui_window_desc desc;
			desc.m_placement = &tool;
			if (auto opened = ui.window("tool", "Tool", desc))
				ui.button("t", "T");
			desc.m_placement = nullptr;
			desc.m_fill_target = true;
			desc.m_title_bar = false;
			if (auto opened = ui.window("main", "Main", desc)) {
				if (auto columns = ui.columns(3))
					for (int i = 0; i < 3; ++i)
						if (auto group = ui.group(i, "Group", { i }))
							for (int b = 0; b < 30; ++b)
								main_clicks += ui.button(b, "x").m_activated;
			}
		};
		const auto resize = [&](float width, float height) {
			fixture.m_backend->m_width = static_cast<uint32_t>(width * scale);
			fixture.m_backend->m_height = static_cast<uint32_t>(height * scale);
			fixture.settle(draw);
			const auto whole = s_rectf::from_edges(0.f, 0.f, width, height);
			FGUI_CHECK(same(fixture.part(ui_part::window, 1).m_bounds, whole) && fixture.drawn_before(tool) > fixture.drawn_before(whole));
			size_t columns = 1;
			for (size_t i = 1; i < 3; ++i)
				columns += stage.bounds_of(scope_of({ "main", i })).m_left > stage.bounds_of(scope_of({ "main", i - 1 })).m_right;
			return columns;
		};
		FGUI_CHECK(resize(1000.f, 600.f) == 3 && resize(800.f, 600.f) == 2 && resize(500.f, 440.f) == 1);

		// pressed, scrolled and used it stays below
		fixture.click({ 100.f, fixture.middle(ui_part::button, 1).m_y });
		fixture.wheel({ 100.f, 100.f }, -1.f);
		fixture.frame(draw);
		FGUI_CHECK(main_clicks == 1 && stage.state().active_window()->m_filled && resize(800.f, 600.f) == 2);
		FGUI_CHECK(stage.entry(piece_id(scope_of({ "main" }), ui_piece::body)).m_values[0] > 90.f);
		// and the corner of the other one works above it
		fixture.move({ 595.f, 395.f });
		fixture.down({ 595.f, 395.f });
		fixture.move({ 643.f, 419.f });
		fixture.up({ 643.f, 419.f });
		fixture.frame(draw);
		FGUI_CHECK(near_to(tool.m_right, 648.) && near_to(tool.m_bottom, 424.) && main_clicks == 1 && resize(800.f, 600.f) == 2);
	}
}

// L32: the application keeps the place, and it can come back as anything
FGUI_TEST(ui_placements) {
	constexpr float nan = std::numeric_limits<float>::quiet_NaN(), infinite = std::numeric_limits<float>::infinity();
	const auto draw_in = [](s_stage& stage) { return [&stage] { stage.window([&] { stage.ui().button("b", "B"); }); }; };
	for (const auto& broken : { s_rectf{}, s_rectf::from_edges(nan, 0.f, 300.f, 300.f), s_rectf::from_edges(0.f, 0.f, 300.f, nan), s_rectf::from_edges(-infinite, 0.f, 300.f, 300.f),
			s_rectf::from_edges(0.f, 0.f, infinite, 300.f), s_rectf::from_edges(400.f, 400.f, 100.f, 100.f), s_rectf::from_edges(100.f, 100.f, 400.f, 100.f), s_rectf::from_edges(100.f, 100.f, 101.f, 101.f),
			s_rectf::from_edges(1e30f, 100.f, 1.1e30f, 400.f), s_rectf::from_edges(-1e9f, -1e9f, 1e9f, 1e9f) }) {
		s_stage stage(1.f, broken);
		stage.m_fixture.settle(draw_in(stage));
		FGUI_CHECK(same(stage.m_fixture.part(ui_part::window).m_bounds, s_rectf::from_edges(160.f, 120.f, 640.f, 480.f)));
		// not written before the user moves it
		FGUI_CHECK(!std::memcmp(&stage.m_bounds, &broken, sizeof(broken)));
		stage.m_fixture.down({ 300.f, 140.f });
		stage.m_fixture.move({ 330.f, 150.f });
		stage.m_fixture.up({ 330.f, 150.f });
		stage.m_fixture.frame(draw_in(stage));
		FGUI_CHECK(same(stage.m_bounds, s_rectf::from_edges(190.f, 130.f, 670.f, 490.f)));
	}

	// far away, from a monitor that is gone: the title can be reached
	for (const auto& [away, reached] : { std::pair(s_rectf::from_edges(5000.f, 3000.f, 5400.f, 3300.f), s_pointf(752.f, 560.f)), { s_rectf::from_edges(-5000.f, -3000.f, -4600.f, -2700.f), s_pointf(-352.f, 0.f) } }) {
		s_stage stage(1.f, away);
		stage.m_fixture.settle(draw_in(stage));
		const auto shown = stage.m_fixture.part(ui_part::window).m_bounds;
		FGUI_CHECK(near_to(shown.m_left, reached.m_x) && near_to(shown.m_top, reached.m_y) && near_to(shown.width(), 400.) && near_to(shown.height(), 300.));
		FGUI_CHECK(stage.m_bounds.m_left == away.m_left);
	}

	// what it stores comes back, also in a ui that knows nothing yet. one that breaks later leaves the window where it is
	s_stage stage(1.5f, s_rectf::from_edges(100.f, 100.f, 400.f, 300.f));
	stage.m_fixture.settle(draw_in(stage));
	stage.m_fixture.down({ 394.f, 294.f });
	stage.m_fixture.move({ 427.f, 329.f });
	stage.m_fixture.up({ 427.f, 329.f });
	stage.m_fixture.frame(draw_in(stage));
	const auto stored = stage.m_bounds;
	FGUI_CHECK(near_to(stored.m_right, 433., 0.34) && near_to(stored.m_bottom, 335., 0.34));
	s_stage later(1.5f, stored);
	later.m_fixture.settle(draw_in(later));
	stage.m_fixture.frame(draw_in(stage));
	FGUI_CHECK(same(later.m_fixture.part(ui_part::window).m_bounds, stage.m_fixture.part(ui_part::window).m_bounds, 0.));
	const auto shown = later.m_fixture.part(ui_part::window).m_bounds;
	later.m_bounds = {};
	later.m_fixture.settle(draw_in(later));
	FGUI_CHECK(same(later.m_fixture.part(ui_part::window).m_bounds, shown, 0.));
}

// dragged narrow by its corner: controls go below their labels, columns below each other, and nothing is reported
FGUI_TEST(ui_narrow_window) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 660.f, 560.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		float value = 40.f;
		bool checked = true;
		const auto draw = [&] {
			stage.window([&] {
				ui.slider("bare", "Bare", value, percent);
				if (auto columns = ui.columns(2)) {
					if (auto group = ui.group("a", "A"))
						ui.slider("in", "In", value, percent);
					if (auto group = ui.group("b", "B", { 1 }))
						if (auto row = ui.check_row("tint", "Tint", checked, { track::content() }))
							ui.button("edit", "Edit");
				}
			});
		};
		const auto below = [&](size_t i) { return fixture.part(ui_part::track, i).m_bounds.m_top >= fixture.part(ui_part::field, i).m_bounds.m_bottom; };
		const auto one_column = [&] { return fixture.part(ui_part::group, 1).m_bounds.m_left == fixture.part(ui_part::group, 0).m_bounds.m_left; };
		fixture.settle(draw);
		FGUI_CHECK(!below(0) && !one_column());

		const s_pointf corner(655.f, 555.f);
		fixture.move(corner);
		fixture.down(corner);
		bool was_below[2]{}, was_one = false;
		for (int width = 640; width >= 240; width -= 4) {
			fixture.move(at(corner, static_cast<float>(width - 640)));
			fixture.frame(draw);
			FGUI_CHECK(ui.stats().m_problem_count == 0);
			// once each on the way
			for (size_t i = 0; i < 2; ++i) {
				const bool right = below(i) || !was_below[i] || (i && one_column() && !was_one);
				if (!right)
					std::printf("%g: slider %zu is beside its label again at %d\n", scale, i, width);
				FGUI_CHECK(right);
				was_below[i] = below(i);
			}
			FGUI_CHECK(one_column() || !was_one);
			was_one = one_column();
			for (size_t i = 0; i < 2; ++i)
				FGUI_CHECK(fixture.part(ui_part::track, i).m_bounds.width() >= 47.9);
		}
		FGUI_CHECK(was_below[0] && was_below[1] && was_one && near_to(stage.m_bounds.width(), 240.));
		fixture.move(corner);
		fixture.up(corner);
		fixture.settle(draw);
		FGUI_CHECK(!below(0) && !one_column());
	}
}

// L29
FGUI_TEST(ui_layout_quiet) {
	for (const float scale : { 1.f, 1.25f, 1.75f }) {
		s_stage stage(scale, s_rectf::from_edges(30.3f, 25.f, 670.3f, 545.f));
		c_everything draw(stage);
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		fixture.settle(draw);
		fixture.m_log = fixture.m_backend->m_keep = false;
		fixture.frame(draw);
		uint32_t measured = 0;
		allocations = 0;
#ifdef _DEBUG
		const auto previous = _CrtSetAllocHook(count_allocation);
#endif
		for (int i = 0; i < 60; ++i) {
			fixture.move({ 50.f + i * 11.f, 60.f + i * 8.f });
			fixture.frame(draw);
			measured += ui.stats().m_measured;
		}
#ifdef _DEBUG
		_CrtSetAllocHook(previous);
#endif
		if (measured || allocations)
			std::printf("%g: %u measured, %d allocations\n", scale, measured, allocations);
		FGUI_CHECK(!measured && !allocations && ui.stats().m_problem_count == 0);
		fixture.move(nowhere);
		for (int i = 0; i < 30; ++i)
			fixture.frame(draw);
		FGUI_CHECK(ui.output().m_redraw_after < 0.f);
	}
}

// scopes that end late, are left open or never begin
FGUI_TEST(ui_layout_misuse) {
	s_stage stage;
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	const auto refused = [](const c_ui_scope& scope) { return !scope; };
	fixture.frame([&] {
		FGUI_CHECK(refused(ui.row("row", { track::flex() })) && refused(ui.columns(2)) && refused(ui.scroll_area("area")));
		bool value = true;
		s_ui_result result;
		result.m_changed = true;
		FGUI_CHECK(refused(ui.check_row("check", "Check", value, { track::flex() }, &result)) && !result.m_changed);
	});
	FGUI_CHECK(ui.stats().m_problem_count == 4);

	s_rectf after, usual;
	const auto draw = [&](bool odd) {
		stage.window([&] {
			if (odd) {
				if (auto none = ui.row("none", {}))
					ui.item("x", ui_role::none);
				if (auto many = ui.row("many", { track::fixed(9.f), track::fixed(9.f), track::fixed(9.f), track::fixed(9.f), track::fixed(9.f), track::fixed(9.f), track::fixed(9.f), track::fixed(9.f), track::fixed(9.f) }))
					for (int i = 0; i < 9; ++i)
						ui.item(i, ui_role::none);
				const float nan = std::numeric_limits<float>::quiet_NaN();
				if (auto values = ui.row("values", { track::fixed(nan), track::flex(-1.f), track::flex(nan, nan), track::content(-5.f), track::flex() }))
					for (int i = 0; i < 5; ++i) {
						const auto item = ui.item(i, ui_role::none);
						FGUI_CHECK(std::isfinite(item.m_bounds.m_left) && std::isfinite(item.m_bounds.m_right) && item.m_bounds.m_right >= item.m_bounds.m_left);
					}
				if (auto zero = ui.columns(0))
					ui.item("in", ui_role::none);
			}
			after = ui.item("after", ui_role::none).m_bounds;
		});
	};
	fixture.frame([&] { draw(false); });
	usual = after;
	for (int i = 0; i < 3; ++i)
		fixture.frame([&] { draw(true); });
	FGUI_CHECK(ui.stats().m_problem_count == 0 && after.m_left == usual.m_left && after.m_right == usual.m_right);

	// an exception in a cell: the next frame is as if nothing had been
	const auto clean = [&] {
		c_everything everything(stage);
		fixture.settle(everything);
		return fixture.m_backend->m_list.instances.size();
	};
	const size_t shapes = clean();
	fixture.begin();
	try {
		stage.window([&] {
			auto columns = ui.columns(2);
			auto group = ui.group("left", "Left", { 1 });
			auto row = ui.row("row", { track::content(), track::flex() });
			ui.button("b", "B");
			throw std::runtime_error("content");
		});
	} catch (const std::runtime_error&) {}
	FGUI_CHECK(stage.state().m_depth == 0 && !stage.state().m_layout.m_order);
	fixture.end();
	FGUI_CHECK(clean() == shapes);
}

// H7: a wrapped text has its height also while it is not seen, so what is above and below it does not swing
FGUI_TEST(ui_wrap_scrolls) {
	const std::string text = "A longer text that has to be broken into several lines in a cell of this width, and that decides how high the content is.";
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 420.f, 420.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		s_ui_label_desc wrapped;
		wrapped.m_wrap = true;
		const auto draw = [&] {
			stage.window([&] {
				if (auto area = ui.scroll_area("area", 150.f))
					for (int i = 0; i < 4; ++i) {
						auto id = ui.push_id(i);
						ui.button("b", "Button");
						if (auto row = ui.row("row", { track::flex(), track::flex() })) {
							ui.label(text, wrapped);
							if (auto group = ui.group("group", "Group"))
								ui.label(text, wrapped);
						}
						ui.label(text, wrapped);
					}
				for (int i = 0; i < 12; ++i)
					ui.label(text, wrapped);
			});
		};
		fixture.settle(draw);
		FGUI_CHECK(ui.output().m_redraw_after < 0.f);
		auto& area = stage.entry(scope_of({ "w", "area" }));
		auto& body = stage.body();
		const float content = area.m_values[1], whole = body.m_values[1];
		FGUI_CHECK(content > 500.f && whole > 500.f);
		const auto still = [&](int frames) {
			const float inner = area.m_values[0], outer = body.m_values[0];
			for (int i = 0; i < frames; ++i) {
				fixture.frame(draw);
				FGUI_CHECK(area.m_values[0] == inner && body.m_values[0] == outer && near_to(area.m_values[1], content, 0.02) && near_to(body.m_values[1], whole, 0.02));
				FGUI_CHECK(ui.stats().m_measured == 0 && ui.output().m_redraw_after < 0.f && ui.stats().m_problem_count == 0);
			}
		};
		// a line at a time through the area, then the window, down to the lower end
		for (int step = 0; step < 90; ++step) {
			fixture.wheel({ 200.f, 150.f }, -13.7f / 96.f);
			fixture.frame(draw);
			fixture.move(nowhere);
			for (int i = 0; i < 12; ++i)
				fixture.frame(draw);
			still(4);
		}
		fixture.wheel({ 200.f, 150.f }, -100.f);
		fixture.frame(draw);
		FGUI_CHECK(near_to(area.m_values[0], content - 154., 0.1) && body.m_values[0] > 100.f);
		fixture.move(nowhere);
		for (int i = 0; i < 12; ++i)
			fixture.frame(draw);
		still(60);
	}
}

// together with the other controls ---------------------------------------------------------------------------------

// content that goes on below the edge of the window leaves all six dots of the resize handle free
FGUI_TEST(ui_handle_free) {
	for (const auto density : densities)
		for (const float scale : scales) {
			s_stage stage(scale, s_rectf::from_edges(20.3f, 20.f, 330.3f, 260.f), density);
			auto& ui = stage.ui();
			const auto draw = [&] {
				stage.window([&] {
					if (auto group = ui.group("group", "Group"))
						ui.item("tall", ui_role::none, { 0.f, 900.f });
				});
			};
			stage.m_fixture.settle(draw);
			const auto frame = stage.pixels(stage.m_fixture.part(ui_part::window).m_bounds), group = stage.pixels(stage.m_fixture.part(ui_part::group).m_bounds);
			FGUI_CHECK(group.m_bottom > frame.m_bottom);
			const auto& muted = ui.color(ui_color::text_muted);
			int dots = 0, free = 0;
			for (const auto& shape : stage.m_fixture.m_backend->m_list.instances) {
				if (shape.size.x > static_cast<float>(stage.pixel(2.)) || shape.size.x != shape.size.y || shape.clr.x != muted.m_r || shape.clr.y != muted.m_g ||
					shape.pos.x < static_cast<float>(frame.m_right - stage.pixel(16.)) || shape.pos.y < static_cast<float>(frame.m_bottom - stage.pixel(16.)))
					continue;
				++dots;
				free += shape.pos.x >= static_cast<float>(group.m_right);
			}
			if (dots != 6 || free != 6)
				std::printf("density %d, scale %g: %d of %d dots are free\n", static_cast<int>(density), scale, free, dots);
			FGUI_CHECK(dots == 6 && free == 6);
		}
}

// rows with a value in columns and nested areas: Tab shows each one whole, typing and dragging reach it there
FGUI_TEST(ui_values_in_areas) {
	for (const float scale : scales) {
		s_stage stage(scale, s_rectf::from_edges(20.f, 20.f, 740.f, 320.f));
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		constexpr int count = 6;
		float values[count]{}, plain = 10.f, low = 20.f, high = 80.f, steps = 5.f, first = 5.f;
		std::string name = "name", last = "last";
		s_ui_trace traces[count];
		const auto draw = [&] {
			stage.window([&] {
				if (auto columns = ui.columns(2)) {
					if (auto group = ui.group("left", "Left")) {
						ui.slider("plain", "Slider", plain, percent);
						ui.range_slider("range", "Range", low, high, percent);
						ui.stepper("stepper", "Stepper", steps, percent);
						ui.text_field("name", "Text", name);
					}
					if (auto group = ui.group("right", "Right", { 1 }))
						if (auto outer = ui.scroll_area("outer", 170.f)) {
							ui.stepper("first", "First", first, percent);
							if (auto inside = ui.group("group", "Inside"))
								if (auto inner = ui.scroll_area("inner", 84.f))
									for (int i = 0; i < count; ++i)
										traces[i].add(ui.slider(i, "Value", values[i], percent));
							ui.text_field("last", "Last", last);
						}
				}
				ui.item("tall", ui_role::none, { 0.f, 300.f });
				ui.button("end", "End");
			});
		};
		const auto type = [&](char c) {
			s_input_event event;
			event.m_type = input_event_type::text;
			event.m_codepoint = static_cast<unsigned char>(c);
			fixture.m_input.push(event);
			fixture.frame(draw);
		};
		fixture.settle(draw);

		std::vector<uint64_t> stops{ id_of({ "w", "left", "plain" }), id_of({ "w", "left", "range" }), id_of({ "w", "left", "stepper" }), id_of({ "w", "left", "name" }),
			id_of({ "w", "right", "outer", "first" }) };
		for (int i = 0; i < count; ++i)
			stops.push_back(id_of({ "w", "right", "outer", "group", "inner", i }));
		stops.insert(stops.end(), { id_of({ "w", "right", "outer", "last" }), id_of({ "w", "end" }) });

		for (const uint8_t modifiers : { uint8_t(0), uint8_t(modifier_shift) }) {
			std::vector<uint64_t> visited;
			for (int i = 0; i < 40 && visited.size() < stops.size(); ++i) {
				fixture.key(VK_TAB, modifiers);
				fixture.frame(draw);
				const uint64_t focus = stage.state().m_focus;
				if (!stage.whole_ring())
					std::printf("%g: stop %d is not whole\n", scale, i);
				FGUI_CHECK(stage.whole_ring());
				if (std::find(stops.begin(), stops.end(), focus) != stops.end())
					visited.push_back(focus); // the headers of the groups are stops as well
			}
			if (modifiers) {
				// it began at the last one, so that comes at the end
				std::reverse(visited.begin(), visited.end());
				std::rotate(visited.begin(), visited.begin() + 1, visited.end());
			}
			FGUI_CHECK(visited == stops);
		}

		// typed where it is
		const auto focus = [&](uint64_t id) {
			for (int i = 0; i < 40 && stage.state().m_focus != id; ++i) {
				fixture.key(VK_TAB);
				fixture.frame(draw);
			}
			FGUI_CHECK(stage.state().m_focus == id);
		};
		for (int i = 0; i < count; ++i) {
			const uint64_t id = id_of({ "w", "right", "outer", "group", "inner", i });
			focus(id);
			traces[i] = {};
			type('7');
			type(static_cast<char>('0' + i));
			FGUI_CHECK(stage.whole_ring() && ui.output().m_wants_text && values[i] == 0.f);
			fixture.key(VK_RETURN);
			fixture.frame(draw);
			FGUI_CHECK(values[i] == 70.f + static_cast<float>(i) && traces[i].is(1, 1, 0) && stage.state().m_focus == id && !ui.output().m_wants_text);

			// and dragged, on the part of the track that is seen
			traces[i] = {};
			const auto track = stage.record(id).m_hit;
			const auto middle = c_ui_fixture::middle(track);
			fixture.move(middle);
			fixture.down(middle);
			fixture.frame(draw);
			fixture.move({ track.m_left - 50.f, middle.m_y });
			fixture.frame(draw);
			fixture.up({ track.m_left - 50.f, middle.m_y });
			fixture.frame(draw);
			fixture.move(nowhere);
			fixture.frame(draw);
			FGUI_CHECK(values[i] == 0.f && traces[i].m_committed == 1 && traces[i].m_cancelled == 0);
		}

		// a press into what is seen of a box moves nothing
		for (int i = count - 2; i-- > 0;) {
			const uint64_t id = id_of({ "w", "right", "outer", "group", "inner", i });
			focus(id);
			const auto box = stage.record(id, 1).m_hit;
			FGUI_CHECK(!box.empty());
			const float before = stage.entry(scope_of({ "w", "right", "outer", "group", "inner" })).m_values[0];
			fixture.click(c_ui_fixture::middle(box));
			fixture.frame(draw);
			fixture.frame(draw);
			FGUI_CHECK(ui.output().m_wants_text && stage.entry(scope_of({ "w", "right", "outer", "group", "inner" })).m_values[0] == before);
			fixture.key(VK_ESCAPE);
			fixture.move(nowhere);
			fixture.frame(draw);
		}
		FGUI_CHECK(plain == 10.f && low == 20.f && high == 80.f && steps == 5.f && first == 5.f && name == "name" && last == "last" && ui.stats().m_problem_count == 0);
	}
}

// lists and dialogs from an area of a filled window, with a window over it
FGUI_TEST(ui_choices_in_areas) {
	for (const float scale : scales) {
		s_stage stage(scale);
		stage.m_desc.m_fill_target = true;
		auto& ui = stage.ui();
		auto& fixture = stage.m_fixture;
		constexpr int count = 7;
		int chosen[count]{}, tool_pressed = 0;
		auto tool = s_rectf::from_edges(420.f, 60.f, 780.f, 580.f);
		const auto draw = [&] {
			stage.window([&] {
				if (ui.button("ask", "Ask").m_activated)
					ui.open_popup("dialog");
				s_ui_popup_desc modal;
				modal.m_modal = true;
				if (auto dialog = ui.popup("dialog", modal)) {
					ui.label("Really?");
					if (ui.button("yes", "Yes").m_activated)
						ui.close_popup();
				}
				ui.item("space", ui_role::none, { 0.f, 300.f });
				if (auto area = ui.scroll_area("area", 110.f))
					for (int i = 0; i < count; ++i)
						ui.combo(i, "Choice", chosen[i], { "One", "Two", "Three" });
				ui.item("tall", ui_role::none, { 0.f, 400.f });
			});
			s_ui_window_desc desc;
			desc.m_placement = &tool;
			if (auto opened = ui.window("tool", "Tool", desc))
				tool_pressed += ui.button("press", "Press").m_activated;
		};
		fixture.settle(draw);
		const uint64_t area = scope_of({ "w", "area" });
		// the filled window is not the active one, a press brings the keyboard there
		fixture.click({ 8.f, 300.f });
		fixture.frame(draw);
		for (int i = 0; i < count; ++i) {
			const uint64_t id = id_of({ "w", "area", i });
			for (int k = 0; k < 20 && stage.state().m_focus != id; ++k) {
				fixture.key(VK_TAB);
				fixture.frame(draw);
			}
			FGUI_CHECK(stage.state().m_focus == id && stage.whole_ring());
			const size_t bars = fixture.count(ui_part::scroll_thumb);

			for (const bool outside : { true, false }) {
				fixture.key(VK_RETURN);
				fixture.frame(draw);
				fixture.frame(draw);
				fixture.frame(draw);
				const auto list = fixture.part(ui_part::popup).m_bounds;
				const float scrolled = stage.entry(area).m_values[0];
				FGUI_CHECK(list.m_left >= 0.f && list.m_top >= 0.f && list.m_right <= 800.f && list.m_bottom <= 600.f && fixture.count(ui_part::scroll_thumb) == bars);
				FGUI_CHECK(fixture.drawn_before(list) > fixture.drawn_before(fixture.part(ui_part::window, 1).m_bounds));
				fixture.wheel(c_ui_fixture::middle(stage.bounds_of(id)), -3.f);
				fixture.frame(draw);
				FGUI_CHECK(stage.entry(area).m_values[0] == scrolled && stage.state().m_popups.m_count == 1);
				if (outside) {
					fixture.click(c_ui_fixture::middle(stage.bounds_of(id_of({ "tool", "press" }))));
					fixture.frame(draw);
					FGUI_CHECK(tool_pressed == 0 && chosen[i] == 0);
				} else {
					fixture.key(VK_DOWN);
					fixture.key(VK_RETURN);
					fixture.frame(draw);
					FGUI_CHECK(chosen[i] == 1);
				}
				fixture.frame(draw);
				FGUI_CHECK(!stage.state().m_popups.m_count && stage.state().m_focus == id);
			}
		}

		// a dialog that fits has no bar of its own, and lies over both windows
		fixture.wheel({ 200.f, 100.f }, 100.f);
		fixture.settle(draw);
		const size_t bars = fixture.count(ui_part::scroll_thumb);
		fixture.click(c_ui_fixture::middle(stage.bounds_of(id_of({ "w", "ask" }))));
		for (int i = 0; i < 4; ++i)
			fixture.frame(draw);
		const auto dialog = fixture.part(ui_part::popup).m_bounds;
		FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == bars && fixture.count(ui_part::shade) == 1 && fixture.drawn_before(dialog) > fixture.drawn_before(fixture.part(ui_part::window, 1).m_bounds));
		fixture.click(c_ui_fixture::middle(stage.bounds_of(id_of({ "tool", "press" }))));
		fixture.frame(draw);
		FGUI_CHECK(tool_pressed == 0 && stage.state().m_popups.m_count == 1);
		fixture.click(c_ui_fixture::middle(stage.bounds_of(id_of({ "w", "dialog", "yes" }))));
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(!stage.state().m_popups.m_count && ui.stats().m_problem_count == 0);
	}
}

// pixels ----------------------------------------------------------------------------------------------------------

namespace {
	constexpr UINT stage_width = 480, stage_height = 420; // logical

	// edges of cells, the clip of an area and the corner, as a backend draws them
	void layout_pixels(c_renderer& renderer, float scale, const std::function<pixels(const std::function<void()>&)>& show) {
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		c_ui_context ui;
		auto placement = s_rectf::from_edges(20.f, 20.f, 440.f, 390.f);
		std::vector<s_rectf> cells;
		s_rectf view{}, below{};
		const s_color colors[] = { { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } };
		const auto draw = [&] {
			ui.begin_frame(renderer, 1.f);
			cells.clear();
			s_ui_window_desc desc;
			desc.m_placement = &placement;
			if (auto opened = ui.window("w", "Window", desc)) {
				{
					auto gap = ui.override_metric(&s_ui_metrics::m_control_gap, 0.f);
					if (auto row = ui.row("row", { track::flex(), track::flex(), track::flex() }))
						for (int i = 0; i < 3; ++i) {
							cells.push_back(ui.item(i, ui_role::none).m_bounds);
							renderer.draw_quad_desc({ cells.back(), colors[i], 0.f, pixel_snap::nearest });
						}
				}
				if (auto area = ui.scroll_area("area", 100.f)) {
					const auto item = ui.item("tall", ui_role::none, { 0.f, 400.f });
					view = item.m_bounds;
					renderer.draw_quad_desc({ item.m_bounds, colors[0], 0.f, pixel_snap::nearest });
				}
				below = ui.item("last", ui_role::none).m_bounds;
			}
			ui.end_frame();
		};
		pixels picture;
		for (int i = 0; i < 4; ++i)
			picture = show(draw);
		FGUI_CHECK(ui.stats().m_problem_count == 0);
		const auto pixel = [&](float v) { return static_cast<int>(std::floor(v * scale + 0.5f + 1.f / 256.f)); };
		const int pitch = static_cast<int>(stage_width * scale);
		const auto is = [&](int x, int y, const s_color& color) {
			const auto& actual = picture.at(static_cast<size_t>(y) * pitch + x);
			return std::abs(actual[0] - color.m_r * 255.f) <= 1.f && std::abs(actual[1] - color.m_g * 255.f) <= 1.f && std::abs(actual[2] - color.m_b * 255.f) <= 1.f;
		};
		const auto& panel = ui.color(ui_color::surface_window);
		const int line = pixel(cells[0].m_top + 14.f);
		FGUI_CHECK(is(pixel(cells[0].m_left) - 1, line, panel) && is(pixel(cells[2].m_right), line, panel));
		for (int x = pixel(cells[0].m_left); x < pixel(cells[2].m_right); ++x)
			FGUI_CHECK(is(x, line, colors[x < pixel(cells[1].m_left) ? 0 : x < pixel(cells[2].m_left) ? 1 : 2]));

		// the area ends 100 units below its first line, and begins where the row does
		const int column = pixel(view.m_left);
		FGUI_CHECK(column == pixel(cells[0].m_left) && is(column, pixel(view.m_top), colors[0]) && is(column - 1, pixel(view.m_top + 50.f), panel));
		FGUI_CHECK(is(column, pixel(view.m_top + 100.f) - 1, colors[0]) && is(column, pixel(view.m_top + 100.f), panel) && below.m_top > view.m_top + 100.f);

		// the dots of the corner
		const int right = pixel(placement.m_right), bottom = pixel(placement.m_bottom);
		int dots = 0;
		for (int y = bottom - pixel(16.f); y < bottom - 1; ++y)
			for (int x = right - pixel(16.f); x < right - 1; ++x)
				dots += is(x, y, ui.color(ui_color::text_muted));
		FGUI_CHECK(dots >= 6);
	}

	void layout_pixels_dx11(c_dx11_host& host) {
		c_context context;
		FGUI_RESULT(initialize_hosted(context, host.config()), ok);
		for (const float scale : { 1.f, 1.25f, 1.5f }) {
			auto target = host.make_target(static_cast<UINT>(stage_width * scale), static_cast<UINT>(stage_height * scale));
			layout_pixels(*context.get_renderer(), scale, [&](const std::function<void()>& draw) {
				host.clear(target, background);
				FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
				draw();
				FGUI_RESULT(end_frame_hosted(context), ok);
				return host.read(target);
			});
		}
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
}

FGUI_TEST(ui_pixels_layout_dx11) {
	if (!owned_worker("ui_pixels_layout_dx11"))
		return;
	c_dx11_host host;
	layout_pixels_dx11(host);
	host.finish();
}

FGUI_DX12_TEST(ui_pixels_layout_dx12) {
	c_dx12_host host;
	c_dx12_ui hosted(host);
	hosted.start();
	hosted.loose();
	for (const float scale : { 1.f, 1.25f, 1.5f }) {
		auto target = host.make_target(static_cast<UINT>(stage_width * scale), static_cast<UINT>(stage_height * scale));
		layout_pixels(hosted.renderer(), scale, [&](const std::function<void()>& draw) { return host.read(show(host, hosted, target, draw)); });
	}
	host.check();
	hosted.shutdown();
	finish(host);
}
