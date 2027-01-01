#pragma once
#include <Windows.h>
#include <array>
#include <stdexcept>
#include <type_traits>

#include "include/flashgui/renderer.h"

#pragma comment(lib, "advapi32.lib")

namespace fgui {
	// for handles and hosted tickets. boot-local ids survive independently linked copies and module reloads
	inline uint64_t acquire_owner() {
		LUID id{};
		if (!AllocateLocallyUniqueId(&id) || (!id.HighPart && !id.LowPart))
			throw std::runtime_error("Failed to allocate a resource owner identity");
		return (static_cast<uint64_t>(static_cast<uint32_t>(id.HighPart)) << 32) | id.LowPart;
	}

	// every initialization checks all values, also those that its mode does not use
	inline bool valid_config(const s_context_config& config) noexcept {
		constexpr uint32_t longest_wait_ms = 600000, most_attempts = 16;
		return config.m_resource_capacity && config.m_resource_capacity <= texture_capacity &&
			config.m_wait_timeout_ms && config.m_wait_timeout_ms <= longest_wait_ms &&
			config.m_recovery_attempts && config.m_recovery_attempts <= most_attempts && config.m_memory_limit;
	}

	class c_resources {
	public:
		explicit c_resources(s_context_config config = {}) : m_capacity(config.m_resource_capacity) {
			if (!m_capacity || m_capacity > texture_capacity)
				throw std::invalid_argument("Resource capacity must be between 1 and 254");
			m_owner = acquire_owner();
		}

		c_resources(const c_resources&) = delete;
		c_resources& operator=(const c_resources&) = delete;

		// resource calls are serialized; the candidate stays private until upload succeeds
		template <typename t_handle>
		t_handle candidate() const noexcept {
			static_assert(std::is_same_v<t_handle, image_handle> || std::is_same_v<t_handle, font_handle> || std::is_same_v<t_handle, target_handle>);
			for (uint16_t i = 0; i < m_capacity; ++i) {
				const auto& slot = m_slots[i];
				if (!slot.m_texture && !slot.m_exhausted)
					return t_handle(m_owner, slot.m_generation, static_cast<uint16_t>(i + 1));
			}
			return 0;
		}

		// also accepts the current candidate, not a substitute for resolve on live handles
		template <resource_kind kind>
		uint16_t index(c_handle<kind> handle) const noexcept {
			if (handle.m_owner != m_owner || handle.m_kind != kind || !handle.m_index || handle.m_index > m_capacity)
				return 0;

			const auto& slot = m_slots[handle.m_index - 1];
			if (slot.m_generation != handle.m_generation || slot.m_exhausted || (slot.m_texture && slot.m_kind != kind))
				return 0;
			return handle.m_index;
		}

		template <resource_kind kind>
		void commit(c_handle<kind> handle, texture_handle texture, uint32_t width = 0, uint32_t height = 0) noexcept {
			const auto i = index(handle);
			if (!i || texture < 2 || texture >= texture_capacity + 2 || m_slots[i - 1].m_texture)
				return;

			auto& slot = m_slots[i - 1];
			slot.m_kind = kind;
			slot.m_texture = texture;
			slot.m_width = width;
			slot.m_height = height;
		}

		template <resource_kind kind>
		texture_handle resolve(c_handle<kind> handle) const noexcept {
			const auto i = index(handle);
			return i ? m_slots[i - 1].m_texture : 0;
		}

		template <resource_kind kind>
		s_pointf size(c_handle<kind> handle) const noexcept {
			static_assert(kind == resource_kind::image || kind == resource_kind::target);
			if (!resolve(handle))
				return {};
			const auto& slot = m_slots[handle.m_index - 1];
			return { static_cast<float>(slot.m_width), static_cast<float>(slot.m_height) };
		}

		// no other table ever has it, an address can repeat
		uint64_t owner() const noexcept { return m_owner; }

		// as long as it stays the same, every texture that was resolved is still the right one
		uint64_t removals() const noexcept { return m_removals; }
		uint64_t font_removals() const noexcept { return m_font_removals; }

		static bool advance_generation(uint32_t& generation) noexcept {
			if (generation == UINT32_MAX)
				return false;
			++generation;
			return true;
		}

		template <resource_kind kind>
		texture_handle remove(c_handle<kind> handle) noexcept {
			const auto i = index(handle);
			if (!i || !m_slots[i - 1].m_texture)
				return 0;

			auto& slot = m_slots[i - 1];
			const auto texture = slot.m_texture;
			slot.m_texture = 0;
			slot.m_kind = resource_kind::none;
			slot.m_exhausted = !advance_generation(slot.m_generation);
			++m_removals;
			if constexpr (kind == resource_kind::font)
				++m_font_removals;
			return texture;
		}

		s_resource_stats stats(uint32_t pending) const noexcept {
			s_resource_stats result{};
			result.m_capacity = m_capacity;
			result.m_pending_releases = pending;
			for (uint32_t i = 0; i < m_capacity; ++i) {
				const auto& slot = m_slots[i];
				if (slot.m_kind == resource_kind::image)
					++result.m_live_images;
				else if (slot.m_kind == resource_kind::font)
					++result.m_live_fonts;
				else if (slot.m_kind == resource_kind::target)
					++result.m_live_targets;
				else if (slot.m_exhausted)
					++result.m_exhausted_slots;
			}
			return result;
		}

	private:
		struct s_slot {
			uint32_t m_generation = 1;
			texture_handle m_texture = 0;
			resource_kind m_kind = resource_kind::none;
			bool m_exhausted = false;
			uint32_t m_width = 0; // of an image or target, in pixels
			uint32_t m_height = 0;
		};

		uint32_t m_capacity;
		uint64_t m_owner = 0;
		uint64_t m_removals = 0;
		uint64_t m_font_removals = 0;
		std::array<s_slot, texture_capacity> m_slots{};
	};

	class c_context;
	struct s_window_desc;

	struct s_backend_access {
		static c_backend* get(c_renderer* renderer) noexcept {
			return renderer ? renderer->m_backend.get() : nullptr;
		}

		static const c_resources& resources(const c_renderer& renderer) noexcept {
			return *renderer.m_resources;
		}

		static c_resources& writable_resources(c_renderer& renderer) noexcept {
			return *renderer.m_resources;
		}

		static bool frame_open(const c_renderer& renderer) noexcept {
			return renderer.m_frame_open;
		}

		static const std::shared_ptr<c_frame_pacer>& pacer(const c_renderer& renderer) noexcept {
			return renderer.m_pacer;
		}

		/*
		* @brief Another thread draws with this renderer or waits in it, so nothing may be freed. Tells so on std::cerr. In flashgui.cpp.
		*/
		static bool refuses_shutdown(const c_renderer& renderer) noexcept;

		/*
		* @param desc - null for the fixed window.
		* @param hwnd - null to create one, else a window of the host.
		* @brief A context whose window is real and whose backend is not, for tests without a graphics device. In flashgui.cpp.
		*/
		static bool start_window(c_context& context, const s_window_desc* desc, HWND hwnd, std::unique_ptr<c_backend> (*make)(c_window& target));

		// the list currently being drawn into
		static const s_draw_list& draws(const c_renderer& renderer) noexcept {
			return renderer.m_draw_list;
		}

		// explicit uploads can come on either side of end_target, which swaps the lists
		static const s_draw_list& root_draws(const c_renderer& renderer) noexcept {
			return renderer.m_target_open ? renderer.m_producer : renderer.m_draw_list;
		}

		static const s_draw_list* producer_draws(const c_renderer& renderer) noexcept {
			if (!renderer.m_target_texture)
				return nullptr;
			return renderer.m_target_open ? &renderer.m_draw_list : &renderer.m_producer;
		}

		// without a window. defined in hosted.cpp, this header is also compiled without a complete c_backend
		static std::unique_ptr<c_renderer> make_renderer(std::unique_ptr<c_backend> backend, c_input& source, s_context_config config);
	};
}
