#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace fgui {
	struct s_preview_vertex {
		float m_x = 0.f, m_y = 0.f, m_z = 0.f;
		float m_u = 0.f, m_v = 0.f;
	};

	/*
	* @brief Right-handed, +Y up, CCW front. Components within +/-1e6. Zero-based triangle list.
	* Optional tightly packed straight RGBA8 (1..2048 per side), nearest clamp, (0,0) top left.
	* Alpha below 128 discards; other texels opaque. No texture: white.
	*/
	struct s_preview_mesh {
		static constexpr std::size_t max_vertices = 65536, max_faces = 32768;
		std::vector<s_preview_vertex> m_vertices;
		std::vector<std::uint32_t> m_indices;
		std::uint32_t m_texture_width = 0, m_texture_height = 0;
		std::vector<std::uint8_t> m_rgba;
	};

	/*
	* @brief ASCII OBJ up to 4 MiB: # comments, v x y z, vt u v (flips v), triangular f i or f i/t.
	* Positive references to earlier records only; numbers up to 64 bytes. Expands corners within mesh limits.
	* @return Replaces out on success, leaves it unchanged on failure.
	*/
	bool parse_preview_obj(std::string_view text, s_preview_mesh& out) noexcept;

	/*
	* @brief Fit all vertices, perspective from +Z at three bounds radii. Orbit in radians
	* toward +X (yaw), +Y (pitch), +/-1024 each.
	* Zoom 1/16..16; pan in local pixels right/down, +/-16384. Reset with {}.
	*/
	struct s_preview_camera {
		float m_yaw = 0.f, m_pitch = 0.f, m_zoom = 1.f;
		float m_pan_x = 0.f, m_pan_y = 0.f;
		bool m_orthographic = false, m_cull_back_faces = false;
	};

	struct s_preview_clip {
		int m_left = 0, m_top = 0, m_right = 1024, m_bottom = 1024;
	};

	/* @brief Synchronous CPU preview. One thread per view; no capture, image or device ownership. */
	class c_model_preview {
	public:
		static constexpr std::uint32_t max_side = 1024;
		c_model_preview() = default;
		c_model_preview(const c_model_preview&) = delete;
		c_model_preview& operator=(const c_model_preview&) = delete;

		/*
		* @brief Borrow inputs for this call. Flat ambient + directional light, transparent background.
		* Size 1..1024 per side. Empty lists and zero extent in all axes fail; edge-on faces skipped.
		* @return False and clear on invalid input, hidden (zero extent), allocation failure or over
		* 16 Mi clipped triangle bounding-box pixels. Call clear on cancellation; retains capacity.
		*/
		bool render(const s_preview_mesh& mesh, const s_preview_camera& camera, std::uint32_t width, std::uint32_t height) noexcept;
		void clear() noexcept;
		std::uint32_t width() const noexcept { return m_width; }
		std::uint32_t height() const noexcept { return m_height; }
		/* @return Straight RGBA8 for load_image until render, clear or destruction. */
		const std::vector<std::uint8_t>& rgba() const noexcept { return m_rgba; }

		/* @return Visible zero-based face at a top-left local pixel inside the half-open clip. First wins depth ties. */
		std::optional<std::uint32_t> pick(int x, int y, s_preview_clip clip = {}) const noexcept;

	private:
		std::uint32_t m_width = 0, m_height = 0;
		std::vector<std::uint8_t> m_rgba;
		std::vector<double> m_depth;
		std::vector<std::uint32_t> m_faces;
	};
}
