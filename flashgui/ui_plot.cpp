#include "pch.h"
#include "ui_state.h"
#include <cmath>

using namespace fgui;

namespace {
	constexpr size_t column_limit = 2048;

	struct s_sample {
		size_t m_index = 0, m_run = 0;
		float m_value = 0.f;
	};

	struct s_column {
		s_sample m_first, m_low, m_high, m_last;
	};

	// the index after the last gap identifies a run, even when several runs fit into one pixel
	bool reduce(s_column& column, const float* samples, size_t begin, size_t end, size_t& run) {
		bool any = false;
		for (size_t i = begin; i < end; ++i) {
			const float value = samples[i];
			if (!std::isfinite(value)) {
				run = i + 1;
				continue;
			}
			column.m_last = { i, run, value };
			if (!any) {
				column.m_first = column.m_low = column.m_high = column.m_last;
				any = true;
			} else if (value < column.m_low.m_value) {
				column.m_low = column.m_last;
			} else if (value > column.m_high.m_value) {
				column.m_high = column.m_last;
			}
		}
		return any;
	}

	bool limits(s_ui_plot_range& range, const float* samples, size_t count, const s_ui_plot_desc& desc) {
		size_t first = 0;
		while (first < count && !std::isfinite(samples[first]))
			++first;
		if (first == count)
			return false;
		if (desc.m_range) {
			range = *desc.m_range;
			return true;
		}
		const float base = desc.m_kind == ui_plot_kind::bars ? 0.f : samples[first];
		range = { base, base };
		for (size_t i = first; i < count; ++i) {
			const float value = samples[i];
			if (std::isfinite(value)) {
				range.m_min = (std::min)(range.m_min, value);
				range.m_max = (std::max)(range.m_max, value);
			}
		}
		return true;
	}

	struct s_chart {
		c_renderer& m_renderer;
		s_rectf m_box;
		s_ui_plot_range m_range;
		size_t m_count;
		float m_pixel;
		s_color m_ink, m_marker;

		float x(size_t index) const {
			const double t = m_count > 1 ? double(index) / double(m_count - 1) : 0.5;
			return static_cast<float>(m_box.m_left + 0.5 * m_pixel + t * (m_box.width() - m_pixel));
		}

		float y(float value, float inset = 0.f) const {
			const double height = double(m_range.m_max) - m_range.m_min;
			const double t = height ? (double(m_range.m_max) - value) / height : 0.5;
			return static_cast<float>(m_box.m_top + double(inset) + std::clamp(t, 0., 1.) * (m_box.height() - 2. * inset));
		}

		void segment(s_sample a, s_sample b) const {
			const auto low = m_range.m_min, high = m_range.m_max;
			if ((a.m_value < low && b.m_value < low) || (a.m_value > high && b.m_value > high))
				return;
			// intersect in sample space, before a large value divided by a small range would overflow
			const float left = x(a.m_index), right = x(b.m_index);
			const auto point = [&](float at, float value) {
				const float inside = std::clamp(value, low, high);
				if (value != inside) {
					const double t = (double(inside) - a.m_value) / (double(b.m_value) - a.m_value);
					at = static_cast<float>(left + t * (right - left));
				}
				return s_pointf{ at, y(inside, m_pixel * 0.5f) };
			};
			m_renderer.draw_line_desc({ point(left, a.m_value), point(right, b.m_value), m_ink, (std::max)(1.5f, m_pixel) });
		}

		void bar(float left, float right, float a, float b, const s_color& color) const {
			const float top = y((std::max)(a, b)), bottom = y((std::min)(a, b));
			if (bottom > top)
				m_renderer.draw_quad_desc({ s_rectf::from_edges(left, top, right, bottom), color, 0.f, pixel_snap::nearest });
		}
	};

	struct s_trace {
		const s_chart& m_chart;
		s_sample m_previous{};
		bool m_any = false, m_single = false;

		void finish() const {
			if (m_single)
				m_chart.segment(m_previous, m_previous);
		}
		void add(s_sample next) {
			if (m_any && next.m_index == m_previous.m_index)
				return;
			if (m_any && next.m_run == m_previous.m_run) {
				m_chart.segment(m_previous, next);
				m_single = false;
			} else {
				finish();
				m_single = true;
			}
			m_any = true;
			m_previous = next;
		}
	};

	void draw_series(const s_chart& chart, const float* samples, bool bars, const s_color& deep, float pointer, s_ui_plot_result& result) {
		const auto& box = chart.m_box;
		const double pixels = std::round(box.width() / chart.m_pixel);
		const size_t count = chart.m_count;
		const size_t columns = (std::min)(count, static_cast<size_t>((std::min)(pixels, double(column_limit))));
		if (!columns)
			return;

		s_trace trace{ chart };
		size_t run = 0, begin = 0, hit = count;
		float marker = 0.f;
		if (!bars && pointer >= 0.f) {
			const double t = pixels > 1 ? std::clamp(pointer / (pixels - 1.), 0., 1.) : 0.5;
			hit = (std::min)(count - 1, static_cast<size_t>(t * double(count - 1) + 0.5));
			marker = chart.x(hit);
		}
		for (size_t i = 0; i < columns; ++i) {
			// floor((i + 1) * count / columns), without overflowing the product
			const size_t end = (i + 1) * (count / columns) + (i + 1) * (count % columns) / columns;
			s_column column;
			const size_t first = begin;
			begin = end;
			if (!reduce(column, samples, first, end, run))
				continue;
			if (!bars) {
				if (column.m_low.m_index > column.m_high.m_index)
					std::swap(column.m_low, column.m_high);
				trace.add(column.m_first);
				trace.add(column.m_low);
				trace.add(column.m_high);
				trace.add(column.m_last);
				continue;
			}

			const auto edge = [&](size_t n) { return std::round(pixels * double(n) / double(columns)); };
			const double start = edge(i), stop = edge(i + 1);
			const float left = static_cast<float>(box.m_left + start * chart.m_pixel);
			const float gap = stop - start >= 4. && count == columns ? chart.m_pixel : 0.f;
			const float right = static_cast<float>(box.m_left + stop * chart.m_pixel - gap);
			const float low = column.m_low.m_value, high = column.m_high.m_value;
			const float near_zero = std::clamp(0.f, low, high);
			chart.bar(left, right, 0.f, near_zero, low == high ? chart.m_ink : deep);
			chart.bar(left, right, low, high, chart.m_ink);
			if (pointer >= start && pointer < stop) {
				const double t = (pointer + 0.5 - start) / (stop - start);
				hit = (std::min)(end - 1, first + static_cast<size_t>(t * double(end - first)));
				marker = (left + right) * 0.5f;
			}
		}
		trace.finish();
		if (hit < count && std::isfinite(samples[hit])) {
			result.m_hovered = true;
			result.m_index = hit;
			result.m_value = samples[hit];
			const s_pointf point{ marker, chart.y(result.m_value, chart.m_pixel * 0.5f) };
			chart.m_renderer.draw_line_desc({ point, point, chart.m_marker, 7.f });
			chart.m_renderer.draw_line_desc({ point, point, chart.m_ink, 4.f });
		}
	}
}

s_ui_plot_result c_ui_context::plot(c_ui_key key, const float* samples, size_t count, const s_ui_plot_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};
	const auto& metrics = state.m_style.m_metrics;
	const float height = std::isfinite(desc.m_height) ? (std::min)(desc.m_height, 4096.f) : 0.f;
	const auto bounds = state.place((std::max)(height, metrics.m_row));
	state.ask_width(metrics.m_inline_min);
	const auto item = state.add_item(key, ui_role::none, bounds, bounds);
	if (item.m_id)
		state.m_records.back().m_flags &= ~record_press;
	const bool valid = !desc.m_range || (std::isfinite(desc.m_range->m_min) && std::isfinite(desc.m_range->m_max) &&
		desc.m_range->m_min < desc.m_range->m_max);
	if (!valid)
		state.report(ui_problem::bad_range, item.m_id, key);
	if (!item.m_visible)
		return {};

	const float pad = metrics.m_control_padding;
	const auto box = s_rectf::from_edges(state.snap(bounds.m_left + pad), state.snap(bounds.m_top + pad),
		state.snap(bounds.m_right - pad), state.snap(bounds.m_bottom - pad));
	s_ui_paint face;
	face.m_part = ui_part::list;
	face.m_bounds = bounds;
	face.m_inner = box;
	face.m_enabled = item.m_enabled;
	state.paint(face);
	s_ui_plot_result result;
	if (!valid || !samples || count > SIZE_MAX / sizeof(float) || !state.visible(box) || !limits(result.m_range, samples, count, desc))
		return {};
	result.m_has_data = true;
	const auto ink = item.m_enabled ? ui_color::accent : ui_color::text_disabled;
	s_chart chart{ *state.m_renderer, box, result.m_range, count, 1.f / state.m_scale, color(ink), color(ui_color::text_primary) };
	chart.m_renderer.push_clip_rect_f(box);
	const bool bars = desc.m_kind == ui_plot_kind::bars;
	if ((result.m_range.m_min < 0.f && result.m_range.m_max > 0.f) || (bars && result.m_range.m_min == result.m_range.m_max)) {
		const float zero = state.snap(chart.y(0.f));
		chart.m_renderer.draw_quad_desc({ s_rectf::from_edges(box.m_left, zero, box.m_right, zero + chart.m_pixel), color(ui_color::border_strong) });
	}
	float pointer = -1.f;
	if (item.m_hovered && box.contains(state.m_pointer) && state.m_layout.m_clip.contains(state.m_pointer) &&
		(!state.m_popups.top() || state.m_popups.top() == state.m_layout.m_surface))
		pointer = std::round((state.m_pointer.m_x - box.m_left) * state.m_scale);
	draw_series(chart, samples, bars, color(item.m_enabled ? ui_color::accent_deep : ink), pointer, result);
	chart.m_renderer.pop_clip_rect();
	return result;
}
