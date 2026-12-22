#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>

#include "include/flashgui/hosted.h"

namespace fgui {
	// which frames a host's lists may still use. only the host's reports and passed fences free one, never time or demand.
	// no d3d, no lock, never blocks. bit n of a mask is slot n
	class c_hosted_frames {
	public:
		static constexpr uint32_t capacity = 16;
		enum class state : uint8_t { free, recording, recorded, submitted, unknown };

		struct s_change {
			hosted_status m_status = hosted_status::ok;
			uint32_t m_executed = 0; // left recorded because it was submitted
			uint32_t m_resolved = 0; // now free
		};

		// owner is new for every lifetime, or tickets of an earlier one would be accepted. 0 would make every ticket empty
		c_hosted_frames(uint64_t owner, uint32_t slots) : m_owner(owner), m_count(slots < capacity ? slots : capacity) {
			if (!owner)
				throw std::invalid_argument("Ticket owner must not be 0");
		}

		// the caller hands in proven points through passed() before every other call except cancel and end

		// ok, busy, unreported, frame_open, or failed once no serial is left. all but ok change nothing
		hosted_status begin(uint32_t& slot, c_hosted_ticket& ticket) noexcept {
			if (any(state::recording))
				return hosted_status::frame_open;
			if (m_last_serial == UINT64_MAX) // the next one would be 0, which marks a free slot
				return hosted_status::failed;

			for (uint32_t i = 0; i < m_count; ++i) {
				if (m_slots[i].m_state != state::free)
					continue;

				m_slots[i].m_serial = ++m_last_serial;
				m_slots[i].m_state = state::recording;
				slot = i;
				ticket = c_hosted_ticket(m_owner, m_last_serial);
				return hosted_status::ok;
			}
			return blocked();
		}

		// begin failed later on, no report is owed
		void cancel(uint32_t slot) noexcept {
			if (get_state(slot) == state::recording)
				m_slots[slot] = {};
		}

		// also for an abandoned frame. recorded is true if a host list got anything from it, even if only record_uploads_hosted
		// did. false still waits for its report, but frees the memory with any of them and never holds up a shutdown
		void end(uint32_t slot, bool recorded) noexcept {
			if (get_state(slot) != state::recording)
				return;

			m_slots[slot].m_state = state::recorded;
			m_slots[slot].m_in_list = recorded;
		}

		s_change submit(c_hosted_ticket ticket, bool has_point) noexcept {
			uint32_t slot = capacity;
			s_change change{ locate(ticket, slot) };
			if (slot == capacity)
				return change;

			auto& frame = m_slots[slot];
			if (frame.m_state == state::unknown && !has_point) {
				change.m_status = hosted_status::already_reported;
				return change;
			}

			if (frame.m_state == state::recorded) {
				change.m_executed = 1u << slot;
				if (!frame.m_in_list) {
					release(slot, change);
					return change;
				}
			}
			// a point that has not passed may be replaced or withdrawn, its Signal can have failed
			frame.m_state = has_point ? state::submitted : state::unknown;
			return change;
		}

		s_change complete(c_hosted_ticket ticket) noexcept {
			uint32_t slot = capacity;
			s_change change{ locate(ticket, slot) };
			if (slot == capacity)
				return change;

			// only the fence counts once there is one
			if (m_slots[slot].m_state == state::submitted) {
				change.m_status = hosted_status::already_reported;
				return change;
			}

			if (m_slots[slot].m_state == state::recorded)
				change.m_executed = 1u << slot;
			release(slot, change);
			return change;
		}

		s_change discard(c_hosted_ticket ticket) noexcept {
			uint32_t slot = capacity;
			s_change change{ locate(ticket, slot) };
			if (slot == capacity)
				return change;

			if (m_slots[slot].m_state != state::recorded) {
				change.m_status = hosted_status::already_reported;
				return change;
			}
			release(slot, change);
			return change;
		}

		// all or nothing. what passed() freed just before stays free
		s_change idle() noexcept {
			s_change change;
			if (any(state::recording))
				change.m_status = hosted_status::frame_open;
			else if (any(state::submitted)) // a point that has not passed contradicts the statement
				change.m_status = hosted_status::busy;
			if (change.m_status != hosted_status::ok)
				return change;

			for (uint32_t i = 0; i < m_count; ++i) {
				if (m_slots[i].m_state != state::free)
					release(i, change);
			}
			return change;
		}

		void passed(uint32_t slot) noexcept {
			if (get_state(slot) == state::submitted)
				m_slots[slot] = {};
		}

		// ok, busy, unreported or frame_open
		hosted_status shutdown_status() const noexcept {
			if (any(state::recording))
				return hosted_status::frame_open;

			for (uint32_t i = 0; i < m_count; ++i) {
				const auto& frame = m_slots[i];
				// nothing refers to a frame that reached no list, its missing report is no reason to stay
				if (frame.m_state != state::free && (frame.m_state != state::recorded || frame.m_in_list))
					return blocked();
			}
			return hosted_status::ok;
		}

		state get_state(uint32_t slot) const noexcept { return slot < m_count ? m_slots[slot].m_state : state::free; }

		// issued here, reported or not. lets the caller refuse a foreign ticket before it looks at the device or the fence
		bool owns(c_hosted_ticket ticket) const noexcept { return ticket.m_owner == m_owner; }

		// capacity if it is in no slot
		uint32_t find(c_hosted_ticket ticket) const noexcept {
			if (!owns(ticket))
				return capacity;

			for (uint32_t i = 0; i < m_count; ++i) {
				if (m_slots[i].m_serial == ticket.m_serial)
					return i;
			}
			return capacity;
		}

	private:
		struct s_slot {
			uint64_t m_serial = 0; // 0 while free, so a late ticket finds nothing
			state m_state = state::free;
			bool m_in_list = false; // a host list refers to the frame's memory
		};

		// slot stays capacity if the ticket alone decides the result
		hosted_status locate(c_hosted_ticket ticket, uint32_t& slot) const noexcept {
			if (!ticket)
				return hosted_status::ok;
			if (!owns(ticket))
				return hosted_status::invalid_ticket;

			const uint32_t found = find(ticket);
			if (found == capacity)
				return hosted_status::already_reported;
			if (m_slots[found].m_state == state::recording)
				return hosted_status::frame_open;

			slot = found;
			return hosted_status::ok;
		}

		bool any(state value) const noexcept {
			for (uint32_t i = 0; i < m_count; ++i) {
				if (m_slots[i].m_state == value)
					return true;
			}
			return false;
		}

		// a submitted frame gets free by itself, waiting for any other one is pointless
		hosted_status blocked() const noexcept { return any(state::submitted) ? hosted_status::busy : hosted_status::unreported; }

		void release(uint32_t slot, s_change& change) noexcept {
			change.m_resolved |= 1u << slot;
			m_slots[slot] = {};
		}

		uint64_t m_owner;
		uint64_t m_last_serial = 0;
		uint32_t m_count;
		std::array<s_slot, capacity> m_slots{};
	};
}
