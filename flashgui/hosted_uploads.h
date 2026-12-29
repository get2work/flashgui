#pragma once
#include <array>
#include <cstdint>

#include "hosted_frames.h"
#include "include/flashgui/handles.h"

namespace fgui {
	// which frames use a texture and which copy it. no frame relies on a copy in another frame that has not been reported.
	// no d3d, no lock, never blocks. bit n of a mask is frame slot n
	class c_hosted_uploads {
	public:
		static constexpr uint32_t first_texture = 2; // the two below hold null descriptors
		static constexpr uint32_t capacity = first_texture + texture_capacity;

		// where a frame samples a texture
		enum class source : uint8_t { dead, missing, own_copy, resident };

		// what the caller may release now
		struct s_released {
			bool m_copy = false;    // the frame's own destination, unless it became the resident one
			bool m_staging = false;
			bool m_texture = false; // the whole slot, it can be loaded again
		};

		// 0 if all are taken
		uint32_t find_free() const noexcept {
			for (uint32_t i = first_texture; i < capacity; ++i) {
				if (m_textures[i].m_state == state::free)
					return i;
			}
			return 0;
		}

		void load(uint32_t texture) noexcept {
			m_textures[texture] = { state::pending };
			++m_pending;
		}

		// managed targets have no staging copy. draw pins the writer too, even for a clear alone
		void load_resident(uint32_t texture) noexcept {
			m_textures[texture] = { state::resident };
		}

		s_released unload(uint32_t texture) noexcept {
			if (!loaded(texture))
				return {};

			auto& entry = m_textures[texture];
			m_pending -= entry.m_state == state::pending;
			entry.m_state = entry.m_used ? state::retired : state::free;
			return { false, !entry.m_copied, !entry.m_used };
		}

		bool pending(uint32_t texture) const noexcept { return texture < capacity && m_textures[texture].m_state == state::pending; }
		uint32_t pending_count() const noexcept { return m_pending; }

		uint32_t retired_count() const noexcept {
			uint32_t count = 0;
			for (const auto& entry : m_textures)
				count += entry.m_state == state::retired;
			return count;
		}

		// one copy per frame that draws it, and one so that a texture nobody draws gets resident too
		bool needs_copy(uint32_t texture, uint32_t frame, bool drawn) const noexcept {
			const auto& entry = m_textures[texture];
			return entry.m_state == state::pending && !(entry.m_copied & bit(frame)) && (drawn || !entry.m_copied);
		}

		void copied(uint32_t texture, uint32_t frame) noexcept {
			m_textures[texture].m_used |= bit(frame);
			m_textures[texture].m_copied |= bit(frame);
		}

		source draw(uint32_t texture, uint32_t frame) noexcept {
			if (!loaded(texture))
				return source::dead;

			auto& entry = m_textures[texture];
			if (entry.m_copied & bit(frame))
				return source::own_copy;
			if (entry.m_state == state::pending)
				return source::missing;
			entry.m_used |= bit(frame);
			return source::resident;
		}

		// the frame's lists were submitted, so later ones can rely on its copies. publish(texture) for each that got resident
		template <typename fn>
		void executed(uint32_t frame, fn&& publish) noexcept {
			for (uint32_t i = first_texture; m_pending && i < capacity; ++i) {
				auto& entry = m_textures[i];
				if (entry.m_state != state::pending || !(entry.m_copied & bit(frame)))
					continue;
				entry.m_state = state::resident;
				--m_pending;
				publish(i);
			}
		}

		// nothing uses the frame's memory any more. release(texture, s_released) for each texture that it used
		template <typename fn>
		void resolved(uint32_t frame, fn&& release) noexcept {
			for (uint32_t i = first_texture; i < capacity; ++i) {
				auto& entry = m_textures[i];
				if (!(entry.m_used & bit(frame)))
					continue;

				s_released released;
				released.m_copy = entry.m_copied & bit(frame);
				entry.m_used &= ~bit(frame);
				entry.m_copied &= ~bit(frame);
				released.m_staging = released.m_copy && !entry.m_copied && entry.m_state != state::pending;
				released.m_texture = entry.m_state == state::retired && !entry.m_used;
				if (released.m_texture)
					entry.m_state = state::free;
				release(i, released);
			}
		}

	private:
		enum class state : uint8_t { free, pending, resident, retired };

		struct s_texture {
			state m_state = state::free;
			uint16_t m_used = 0;
			uint16_t m_copied = 0; // part of m_used
		};
		static_assert(c_hosted_frames::capacity <= 16);

		static constexpr uint16_t bit(uint32_t frame) noexcept { return static_cast<uint16_t>(1u << frame); }

		bool loaded(uint32_t texture) const noexcept { return pending(texture) || (texture < capacity && m_textures[texture].m_state == state::resident); }

		std::array<s_texture, capacity> m_textures{};
		uint32_t m_pending = 0;
	};
}
