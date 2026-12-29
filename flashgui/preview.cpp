#include "pch.h"
#include "include/flashgui/preview.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <new>
#include <utility>

using namespace fgui;

namespace {
	bool bounded(float value, float limit = 1.e6f) {
		return std::isfinite(value) && std::abs(value) <= limit;
	}

	bool valid(const s_preview_mesh& mesh) {
		if (mesh.m_vertices.empty() || mesh.m_vertices.size() > mesh.max_vertices || mesh.m_indices.empty() ||
			mesh.m_indices.size() > 3 * mesh.max_faces || mesh.m_indices.size() % 3)
			return false;

		const auto w = mesh.m_texture_width, h = mesh.m_texture_height;
		if (w > 2048 || h > 2048 || (w == 0) != (h == 0) || mesh.m_rgba.size() != w * h * 4)
			return false;
		for (const auto& v : mesh.m_vertices)
			if (!bounded(v.m_x) || !bounded(v.m_y) || !bounded(v.m_z) || !bounded(v.m_u) || !bounded(v.m_v))
				return false;
		for (auto index : mesh.m_indices)
			if (index >= mesh.m_vertices.size())
				return false;
		return true;
	}

	struct s_point {
		double m_x, m_y, m_z;
	};

	struct s_vertex {
		s_point m_view;
		int64_t m_x, m_y;
		double m_q, m_u, m_v;
	};

	// even at maximum zoom and pan, edge products fit in 64 bits
	constexpr int subpixel = 256;

	struct s_projection {
		s_point m_center;
		double m_radius, m_cy, m_sy, m_cp, m_sp, m_scale, m_x, m_y;
		bool m_orthographic;

		s_vertex project(const s_preview_vertex& v) const {
			const double x = (v.m_x - m_center.m_x) / m_radius;
			const double y = (v.m_y - m_center.m_y) / m_radius;
			const double z = (v.m_z - m_center.m_z) / m_radius;
			const double along = m_sy * x + m_cy * z;
			const s_point p{ m_cy * x - m_sy * z, m_cp * y - m_sp * along, m_sp * y + m_cp * along };

			// eye three radii away; zoom changes focal length, never crosses the eye plane
			const double q = m_orthographic ? 1. : 1. / (1. - p.m_z / 3.);
			return { p, std::llround((m_x + m_scale * p.m_x * q) * subpixel),
				std::llround((m_y - m_scale * p.m_y * q) * subpixel), q, v.m_u, v.m_v };
		}
	};

	s_projection fit(const s_preview_mesh& mesh, const s_preview_camera& camera, uint32_t width, uint32_t height) {
		auto lo = mesh.m_vertices.front(), hi = lo;
		for (const auto& v : mesh.m_vertices) {
			lo.m_x = (std::min)(lo.m_x, v.m_x);
			lo.m_y = (std::min)(lo.m_y, v.m_y);
			lo.m_z = (std::min)(lo.m_z, v.m_z);
			hi.m_x = (std::max)(hi.m_x, v.m_x);
			hi.m_y = (std::max)(hi.m_y, v.m_y);
			hi.m_z = (std::max)(hi.m_z, v.m_z);
		}
		const double dx = double(hi.m_x) - lo.m_x, dy = double(hi.m_y) - lo.m_y, dz = double(hi.m_z) - lo.m_z;
		return {
			{ lo.m_x + dx * .5, lo.m_y + dy * .5, lo.m_z + dz * .5 }, std::sqrt(dx * dx + dy * dy + dz * dz) * .5,
			std::cos(double(camera.m_yaw)), std::sin(double(camera.m_yaw)),
			std::cos(double(camera.m_pitch)), std::sin(double(camera.m_pitch)),
			.45 * (std::min)(width, height) * camera.m_zoom,
			width * .5 + camera.m_pan_x, height * .5 + camera.m_pan_y, camera.m_orthographic
		};
	}

	int64_t edge(const s_vertex& a, const s_vertex& b, int64_t x, int64_t y) {
		return (x - a.m_x) * (b.m_y - a.m_y) - (y - a.m_y) * (b.m_x - a.m_x);
	}

	bool top_left(const s_vertex& a, const s_vertex& b) {
		return a.m_y != b.m_y ? a.m_y < b.m_y : a.m_x > b.m_x;
	}

	struct s_triangle {
		s_vertex m_a, m_b, m_c;
		int64_t m_area;
		s_preview_clip m_bounds;

		uint32_t prepare(const s_projection& projection, const s_preview_mesh& mesh, size_t start,
			bool cull, int width, int height) {
			m_a = projection.project(mesh.m_vertices[mesh.m_indices[start]]);
			m_b = projection.project(mesh.m_vertices[mesh.m_indices[start + 1]]);
			m_c = projection.project(mesh.m_vertices[mesh.m_indices[start + 2]]);
			m_area = edge(m_a, m_b, m_c.m_x, m_c.m_y);
			if (!m_area || (m_area < 0 && cull))
				return 0;
			if (m_area < 0) {
				std::swap(m_b, m_c);
				m_area = -m_area;
			}
			// cyclic permutations of the same face must interpolate in the same order
			const auto before = [](const s_vertex& a, const s_vertex& b) {
				return a.m_y != b.m_y ? a.m_y < b.m_y : a.m_x < b.m_x;
			};
			if (before(m_b, m_a) && before(m_b, m_c)) {
				std::swap(m_a, m_b);
				std::swap(m_b, m_c);
			} else if (before(m_c, m_a)) {
				std::swap(m_a, m_c);
				std::swap(m_b, m_c);
			}
			const auto clip = [](int64_t value, int limit) {
				return std::clamp(int(value / subpixel), 0, limit);
			};
			m_bounds = {
				clip((std::min)({ m_a.m_x, m_b.m_x, m_c.m_x }), width),
				clip((std::min)({ m_a.m_y, m_b.m_y, m_c.m_y }), height),
				clip((std::max)({ m_a.m_x, m_b.m_x, m_c.m_x }) + subpixel - 1, width),
				clip((std::max)({ m_a.m_y, m_b.m_y, m_c.m_y }) + subpixel - 1, height)
			};
			return (m_bounds.m_right - m_bounds.m_left) * (m_bounds.m_bottom - m_bounds.m_top);
		}
	};

	double lighting(s_point a, s_point b, s_point c) {
		const s_point u{ b.m_x - a.m_x, b.m_y - a.m_y, b.m_z - a.m_z };
		const s_point v{ c.m_x - a.m_x, c.m_y - a.m_y, c.m_z - a.m_z };
		const double x = u.m_y * v.m_z - u.m_z * v.m_y;
		const double y = u.m_z * v.m_x - u.m_x * v.m_z;
		const double z = u.m_x * v.m_y - u.m_y * v.m_x;
		const double length = std::sqrt(x * x + y * y + z * z);
		if (!length)
			return 0.;
		return .28 + .72 * std::clamp((-.36 * x + .48 * y + .8 * z) / length, 0., 1.);
	}

	uint32_t texel(double uv, uint32_t size) {
		return (std::min)(uint32_t(std::clamp(uv, 0., 1.) * size), size - 1);
	}
}

bool c_model_preview::render(const s_preview_mesh& mesh, const s_preview_camera& camera, uint32_t width, uint32_t height) noexcept {
	clear();
	if (!width || !height || width > max_side || height > max_side || !bounded(camera.m_yaw, 1024) ||
		!bounded(camera.m_pitch, 1024) || !bounded(camera.m_zoom, 16) || camera.m_zoom < .0625f ||
		!bounded(camera.m_pan_x, 16384) || !bounded(camera.m_pan_y, 16384) || !valid(mesh))
		return false;
	const auto projection = fit(mesh, camera, width, height);
	if (!projection.m_radius)
		return false;

	// preflight before growing buffers, without a second copy of the mesh
	s_triangle triangle;
	const auto prepare = [&](size_t start) {
		return triangle.prepare(projection, mesh, start, camera.m_cull_back_faces, int(width), int(height));
	};
	uint32_t remaining = 16 * 1024 * 1024;
	for (size_t i = 0; i < mesh.m_indices.size(); i += 3) {
		const auto cost = prepare(i);
		if (cost > remaining)
			return false;
		remaining -= cost;
	}
	try {
		const auto count = width * height;
		m_rgba.resize(count * 4);
		m_depth.assign(count, -2.);
		m_faces.resize(count);
	} catch (const std::bad_alloc&) {
		clear();
		return false;
	}

	constexpr uint8_t white[] = { 255, 255, 255, 255 };
	for (uint32_t i = 0; i < mesh.m_indices.size(); i += 3) {
		if (!prepare(i))
			continue;
		const auto& [a, b, c, area, bounds] = triangle;
		const double light = lighting(a.m_view, b.m_view, c.m_view);
		if (!light)
			continue;
		const int ab = !top_left(a, b), bc = !top_left(b, c), ca = !top_left(c, a);
		const double z = c.m_view.m_z * c.m_q;
		const double da = (a.m_view.m_z * a.m_q - z) / double(area);
		const double db = (b.m_view.m_z * b.m_q - z) / double(area);
		for (int y = bounds.m_top; y < bounds.m_bottom; ++y) {
			const int py = y * subpixel + subpixel / 2;
			for (int x = bounds.m_left; x < bounds.m_right; ++x) {
				const int px = x * subpixel + subpixel / 2;
				const auto wa = edge(b, c, px, py), wb = edge(c, a, px, py), wc = area - wa - wb;
				if (wa < bc || wb < ca || wc < ab)
					continue;
				const auto pixel = y * width + x;
				const double depth = z + double(wa) * da + double(wb) * db;
				if (depth <= m_depth[pixel])
					continue;

				const uint8_t* color = white;
				if (!mesh.m_rgba.empty()) {
					const double u = double(wa) * a.m_q, v = double(wb) * b.m_q, w = double(wc) * c.m_q;
					const double q = u + v + w;
					const auto tx = texel((u * a.m_u + v * b.m_u + w * c.m_u) / q, mesh.m_texture_width);
					const auto ty = texel((u * a.m_v + v * b.m_v + w * c.m_v) / q, mesh.m_texture_height);
					color = mesh.m_rgba.data() + 4 * (ty * mesh.m_texture_width + tx);
					if (color[3] < 128)
						continue;
				}
				m_depth[pixel] = depth;
				m_faces[pixel] = i / 3;
				for (int channel = 0; channel < 3; ++channel)
					m_rgba[4 * pixel + channel] = uint8_t(color[channel] * light + .5);
				m_rgba[4 * pixel + 3] = 255;
			}
		}
	}
	m_width = width;
	m_height = height;
	return true;
}

void c_model_preview::clear() noexcept {
	m_width = m_height = 0;
	m_rgba.clear();
	m_depth.clear();
	m_faces.clear();
}

std::optional<uint32_t> c_model_preview::pick(int x, int y, s_preview_clip clip) const noexcept {
	if (x < 0 || y < 0 || x >= int(m_width) || y >= int(m_height) ||
		x < clip.m_left || x >= clip.m_right || y < clip.m_top || y >= clip.m_bottom)
		return std::nullopt;
	const auto pixel = y * m_width + x;
	if (!m_rgba[4 * pixel + 3])
		return std::nullopt;
	return m_faces[pixel];
}

namespace {
	std::string_view token(std::string_view& line) {
		constexpr auto whitespace = " \t\r";
		const auto start = line.find_first_not_of(whitespace);
		if (start == line.npos)
			return {};
		const auto end = line.find_first_of(whitespace, start);
		const auto word = line.substr(start, end - start);
		line.remove_prefix(start + word.size());
		return word;
	}

	template<typename T>
	bool number(std::string_view word, T& value) {
		if (word.empty() || word.size() > 64)
			return false;
		const auto end = word.data() + word.size();
		const auto result = std::from_chars(word.data(), end, value);
		return result.ec == std::errc{} && result.ptr == end;
	}

	struct s_uv {
		float m_u, m_v;
	};

	struct s_obj_counts {
		uint32_t m_positions = 0, m_uvs = 0, m_corners = 0;
	};

	struct s_obj_data {
		std::vector<s_preview_vertex> m_positions;
		std::vector<s_uv> m_uvs;
		s_preview_mesh m_mesh;
	};

	bool parse(std::string_view text, s_obj_counts& count, s_obj_data* data) {
		count = {};
		while (!text.empty()) {
			const auto end = text.find('\n');
			auto line = text.substr(0, end);
			text.remove_prefix(line.size() + (end != text.npos));
			line = line.substr(0, line.find('#'));
			const auto kind = token(line);
			if (kind.empty())
				continue;
			if (kind == "v") {
				s_preview_vertex vertex;
				if (++count.m_positions > s_preview_mesh::max_vertices || !number(token(line), vertex.m_x) ||
					!number(token(line), vertex.m_y) || !number(token(line), vertex.m_z) ||
					!bounded(vertex.m_x) || !bounded(vertex.m_y) || !bounded(vertex.m_z))
					return false;
				if (data)
					data->m_positions.push_back(vertex);
			} else if (kind == "vt") {
				s_uv uv;
				if (++count.m_uvs > s_preview_mesh::max_vertices || !number(token(line), uv.m_u) ||
					!number(token(line), uv.m_v) || !bounded(uv.m_u) || !bounded(uv.m_v) || !bounded(1.f - uv.m_v))
					return false;
				if (data)
					data->m_uvs.push_back({ uv.m_u, 1.f - uv.m_v });
			} else if (kind == "f") {
				if (count.m_corners + 3 > s_preview_mesh::max_vertices || count.m_corners / 3 >= s_preview_mesh::max_faces)
					return false;
				bool textured = false;
				for (int i = 0; i < 3; ++i) {
					const auto word = token(line);
					const auto slash = word.find('/');
					if (!i)
						textured = slash != word.npos;
					uint32_t position = 0, texture = 0;
					if (textured != (slash != word.npos) || !number(word.substr(0, slash), position) ||
						!position || position > count.m_positions)
						return false;
					if (textured && (!number(word.substr(slash + 1), texture) || !texture || texture > count.m_uvs))
						return false;
					if (data) {
						auto vertex = data->m_positions[position - 1];
						if (textured) {
							const auto uv = data->m_uvs[texture - 1];
							vertex.m_u = uv.m_u;
							vertex.m_v = uv.m_v;
						}
						data->m_mesh.m_vertices.push_back(vertex);
						data->m_mesh.m_indices.push_back(count.m_corners);
					}
					++count.m_corners;
				}
			} else {
				return false;
			}
			if (!token(line).empty())
				return false;
		}
		return count.m_corners != 0;
	}
}

bool fgui::parse_preview_obj(std::string_view text, s_preview_mesh& out) noexcept {
	if (text.size() > 4 * 1024 * 1024)
		return false;
	for (unsigned char ch : text)
		if ((ch < ' ' && ch != '\t' && ch != '\r' && ch != '\n') || ch > '~')
			return false;

	s_obj_counts count;
	if (!parse(text, count, nullptr))
		return false;
	try {
		s_obj_data data;
		data.m_positions.reserve(count.m_positions);
		data.m_uvs.reserve(count.m_uvs);
		data.m_mesh.m_vertices.reserve(count.m_corners);
		data.m_mesh.m_indices.reserve(count.m_corners);
		if (!parse(text, count, &data))
			return false;
		out = std::move(data.m_mesh);
		return true;
	} catch (const std::bad_alloc&) {
		return false;
	}
}
