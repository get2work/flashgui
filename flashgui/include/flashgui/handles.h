#pragma once
#include <cstddef>
#include <cstdint>

namespace fgui {
	// backend slots 0 and 1 are white and transparent, images and atlases share the rest
	using texture_handle = uint16_t;
	constexpr uint32_t texture_capacity = 254;

	struct s_context_config {
		uint32_t m_resource_capacity = texture_capacity; // live images and fonts together, 1..254
	};

	struct s_resource_stats {
		uint32_t m_capacity = 0;
		uint32_t m_live_images = 0;
		uint32_t m_live_fonts = 0;
		uint32_t m_pending_releases = 0; // queued on the cpu, not a gpu completion count
		uint32_t m_exhausted_slots = 0;
	};

	enum class resource_kind : uint8_t { none, image, font };

	/*
	* @brief Opaque renderer-local identity. Literal 0 and nullptr are empty. A nonempty handle
	* may have been unloaded; use the renderer's is_valid to check liveness.
	*/
	template <resource_kind kind>
	class c_handle {
	public:
		constexpr c_handle() noexcept = default;
		constexpr c_handle(std::nullptr_t) noexcept {}
		explicit constexpr operator bool() const noexcept { return m_owner != 0; }

		friend constexpr bool operator==(const c_handle& a, const c_handle& b) noexcept {
			return a.m_owner == b.m_owner && a.m_generation == b.m_generation && a.m_index == b.m_index && a.m_kind == b.m_kind;
		}

		friend constexpr bool operator!=(const c_handle& a, const c_handle& b) noexcept { return !(a == b); }

	private:
		friend class c_resources;
		constexpr c_handle(uint64_t owner, uint32_t generation, uint16_t index) noexcept
			: m_owner(owner), m_generation(generation), m_index(index), m_kind(kind) {}

		uint64_t m_owner = 0;
		uint32_t m_generation = 0;
		uint16_t m_index = 0;
		resource_kind m_kind = resource_kind::none;
	};

	using image_handle = c_handle<resource_kind::image>;
	using font_handle = c_handle<resource_kind::font>;
}
