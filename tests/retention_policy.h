#pragma once
#include <cstdint>

namespace fgui::tests::retention {
	using value = std::uint64_t;
	enum phase { constructing, active, frozen, recovering, cleared, released, resized, lost, disposed, acknowledged };
	enum delivery { unarmed, registered, consumed, ambiguous };
	enum decision { deny, accept, failed, pending, complete, terminal };
	enum reason { healthy, inconclusive, foreign_loss, confirmed_loss };
	enum fence { slot, copy, recovery };
	enum action : unsigned {
		publish, reinitialize, begin, write, reset_allocator, draw, draw_failed_signal, present,
		upload, upload_failed_signal, arm, timeout, wait_failed, wake, suspect, recover, recover_failed_signal,
		poll, release, host_complete, resize, recreate, shutdown, detach, dispose, acknowledge,
		unload, handoff, free_slot, replace
	};

	struct s_ticket {
		unsigned m_target = 0;
		value m_generation = 0;
	};

	// queues 5 and 6 share a device; the private fence identity includes the lease generation
	struct s_point {
		unsigned m_queue = 0;
		fence m_fence = slot;
		value m_generation = 0;
		value m_issue = 0;
		value m_target = 0;
		value m_observed = 0;
		reason m_reason = healthy;
		bool m_direct = true;
	};

	struct s_grant {
		value m_epoch = 0;
		value m_attempt = 0;
		unsigned m_buffer = 0; // buffer for Present, purpose (resize or shutdown) for host proofs
	};

	struct s_entry {
		s_ticket m_ticket;
		unsigned m_owner = 0, m_queue = 0;
		unsigned m_bytes = 0, m_handles = 0;
		phase m_phase = constructing;
		delivery m_event = unarmed;
		bool m_published = false, m_recording = false, m_staging = false, m_destination = false;
		value m_host_attempt = 0;
		bool m_present = false, m_host = false, m_detached = false, m_terminal = false;
		value m_epoch = 1, m_issued = 0, m_prefix = 0, m_covered = 0;
		value m_reserved = 0, m_committed = 0, m_marker = 0, m_point = 0;
		unsigned m_tries = 0, m_arms = 0, m_deliveries = 0, m_discards = 0;
		unsigned m_transfers = 0, m_disposals = 0, m_acks = 0;
		value m_texture = 1;
		bool m_requested = false, m_destroy = false, m_free = false;
		value m_cursor = 0, m_credits = 0;
	};

	// one simulated resident authority; two peak reservations, one copy and one private event per lease
	class c_authority {
		s_entry m_entries[2]{};
		value m_generation;
		value m_returns = 0;
		bool m_removed[3]{};

		static unsigned device(unsigned queue) noexcept {
			if (queue == 5 || queue == 6)
				return 1;
			return queue == 7 ? 2 : 0;
		}

		static bool settled(const s_entry& e) noexcept {
			return e.m_event == unarmed || e.m_event == consumed;
		}

		// invalidate even undelivered proofs; saturate at an unusable attempt on exhaustion
		static void revoke(s_entry& e) noexcept {
			e.m_host = false;
			e.m_detached = false;
			if (e.m_host_attempt != UINT64_MAX)
				++e.m_host_attempt;
		}

		static bool matches(const s_entry& e, const s_grant& grant) noexcept {
			return grant.m_epoch == e.m_epoch && grant.m_buffer == (e.m_transfers ? shutdown : resize) &&
				e.m_host_attempt != UINT64_MAX && grant.m_attempt == e.m_host_attempt;
		}

		static void stop(s_entry& e) noexcept {
			e.m_present = false;
			if (e.m_transfers != 0)
				revoke(e);
			else
				e.m_host = false;
			if (e.m_recording) {
				e.m_recording = false;
				++e.m_discards;
			}
			if (e.m_phase != frozen && e.m_phase != recovering && !e.m_terminal) {
				e.m_phase = frozen;
				e.m_prefix = e.m_issued;
				e.m_point = 0;
				e.m_tries = 0;
			}
		}

		static bool originating_loss(const s_entry& e, const s_point& p) noexcept {
			return p.m_reason == confirmed_loss && p.m_generation == e.m_ticket.m_generation &&
				device(p.m_queue) == device(e.m_queue);
		}

		decision lose(const s_entry& origin) noexcept {
			const auto id = device(origin.m_queue);
			m_removed[id] = true;
			for (auto& e : m_entries) {
				if (device(e.m_queue) != id || e.m_disposals || e.m_terminal)
					continue;
				stop(e);
				e.m_terminal = true;
				e.m_phase = lost;
			}
			return terminal;
		}

		static decision issue(s_entry& e, bool uploading, bool signal_ok) noexcept {
			if (e.m_reserved >= UINT64_MAX - 1 || e.m_issued >= UINT64_MAX - 1)
				return deny;
			++e.m_reserved;
			if (uploading) {
				e.m_staging = true;
				e.m_destination = true;
			} else {
				e.m_recording = false;
			}
			++e.m_issued;
			if (!signal_ok) {
				stop(e);
				return failed;
			}
			e.m_committed = e.m_reserved;
			e.m_present = !uploading && !e.m_requested;
			return accept;
		}

		static decision marker(s_entry& e, const s_point& p, bool signal_ok) noexcept {
			if (e.m_phase != frozen || !p.m_direct || p.m_queue != e.m_queue)
				return deny;
			if (!settled(e) && e.m_covered == e.m_prefix)
				return deny;
			if (e.m_tries >= 3 || e.m_marker >= UINT64_MAX - 1)
				return deny;
			++e.m_tries;
			++e.m_marker;
			if (!signal_ok) {
				stop(e);
				return failed;
			}
			e.m_point = e.m_marker;
			e.m_phase = recovering;
			return accept;
		}

		decision observe(s_entry& e, const s_point& p) noexcept {
			if (e.m_phase != recovering || !p.m_direct || p.m_queue != e.m_queue || p.m_fence != recovery)
				return deny;
			if (p.m_generation != e.m_ticket.m_generation || p.m_issue != e.m_prefix || p.m_target != e.m_point)
				return deny;
			if (p.m_reason == confirmed_loss)
				return lose(e);
			if (p.m_reason != healthy || p.m_observed == UINT64_MAX) {
				stop(e);
				return failed;
			}
			if (p.m_observed < e.m_point)
				return pending;
			e.m_covered = e.m_prefix;
			e.m_phase = cleared;
			return complete;
		}

		decision deliver(s_entry& e, const s_point& p) noexcept {
			if (e.m_event != registered)
				return deny;
			if (!p.m_direct || p.m_queue != e.m_queue || p.m_generation != e.m_ticket.m_generation ||
				p.m_fence != copy || p.m_issue != e.m_issued || p.m_target != e.m_committed ||
				p.m_observed < e.m_committed || (p.m_reason != confirmed_loss &&
					(p.m_observed == UINT64_MAX || p.m_reason != healthy))) {
				e.m_event = ambiguous;
				if (originating_loss(e, p))
					return lose(e);
				stop(e);
				return failed;
			}
			e.m_event = consumed;
			++e.m_deliveries;
			if (p.m_reason == confirmed_loss)
				return lose(e);
			if (e.m_phase == active || e.m_phase == constructing)
				stop(e);
			return accept;
		}

	public:
		explicit c_authority(value generation = 0) noexcept : m_generation(generation) {}
		c_authority(const c_authority&) = delete;
		c_authority& operator=(const c_authority&) = delete;

		s_ticket reserve(unsigned target, unsigned owner, unsigned queue, value bytes = 8, value handles = 2,
			value previous = 0, value previous_marker = 0) noexcept {
			if (!target || !owner || !device(queue) || m_removed[device(queue)] || m_generation == UINT64_MAX)
				return {};
			if (bytes < 8 || bytes > 12 || handles < 2 || handles > 3)
				return {};
			s_entry* available = nullptr;
			for (auto& e : m_entries) {
				if (!e.m_ticket.m_generation || e.m_acks)
					available = &e;
				else if (e.m_ticket.m_target == target)
					return {};
			}
			if (!available)
				return {};
			auto& e = *available;
			e = {};
			e.m_ticket = { target, ++m_generation };
			e.m_owner = owner;
			e.m_queue = queue;
			e.m_bytes = static_cast<unsigned>(bytes);
			e.m_handles = static_cast<unsigned>(handles);
			e.m_reserved = previous;
			e.m_marker = previous_marker;
			return e.m_ticket;
		}

		const s_entry* inspect(unsigned target) const noexcept {
			const s_entry* latest = nullptr;
			for (const auto& e : m_entries)
				if (e.m_ticket.m_target == target && e.m_ticket.m_generation &&
					(!latest || latest->m_ticket.m_generation < e.m_ticket.m_generation))
					latest = &e;
			return latest;
		}

		value returns() const noexcept { return m_returns; }

		unsigned count() const noexcept {
			unsigned n = 0;
			for (const auto& e : m_entries)
				if (e.m_ticket.m_generation && !e.m_acks)
					++n;
			return n;
		}

		decision apply(s_ticket ticket, unsigned owner, action op, s_point p = {}, s_grant grant = {}) noexcept {
			for (auto& e : m_entries) {
				if (!ticket.m_generation || ticket.m_generation != e.m_ticket.m_generation || ticket.m_target != e.m_ticket.m_target)
					continue;
				if (owner != e.m_owner || e.m_acks || (e.m_disposals && op != acknowledge))
					return deny;
				return step(e, op, p, grant);
			}
			return deny;
		}

	private:
		decision step(s_entry& e, action op, const s_point& p, const s_grant& grant) noexcept {
			const bool open = e.m_phase == active && !e.m_transfers && !e.m_staging;
			const bool idle = open && !e.m_recording && !e.m_present;
			const bool cleanup = e.m_phase == cleared && settled(e);
			switch (op) {
			case publish:
				if (e.m_phase != constructing || e.m_staging)
					return deny;
				e.m_published = true;
				e.m_phase = active;
				return accept;
			case reinitialize:
			case write:
				return idle ? accept : deny;
			case reset_allocator:
				return idle && e.m_covered == e.m_issued ? accept : deny;
			case begin:
				if (!idle || e.m_requested || e.m_destroy || e.m_free)
					return deny;
				e.m_recording = true;
				return accept;
			case draw:
			case draw_failed_signal:
				return open && e.m_recording ? issue(e, false, op == draw) : deny;
			case present:
				if (!open || !e.m_present || grant.m_epoch != e.m_epoch || grant.m_attempt != e.m_issued || grant.m_buffer != 1)
					return deny;
				e.m_present = false;
				return accept;
			case upload:
			case upload_failed_signal:
				if ((!open && e.m_phase != constructing) || e.m_staging || e.m_present || e.m_event != unarmed)
					return deny;
				return issue(e, true, op == upload);
			case arm:
				if ((e.m_phase != constructing && e.m_phase != active) || !e.m_staging || e.m_event != unarmed)
					return deny;
				e.m_event = registered;
				++e.m_arms;
				return accept;
			case timeout:
			case wait_failed:
				if (e.m_event != registered || (op == timeout && e.m_phase != constructing && e.m_phase != active))
					return deny;
				if (op == wait_failed)
					e.m_event = ambiguous;
				stop(e);
				return failed;
			case wake:
				return deliver(e, p);
			case suspect:
				if (e.m_terminal)
					return deny;
				if (originating_loss(e, p))
					return lose(e);
				stop(e);
				return failed;
			case recover:
			case recover_failed_signal:
				return marker(e, p, op == recover);
			case poll:
				return observe(e, p);
			case release:
				if (!cleanup || e.m_transfers || !e.m_published || e.m_host_attempt >= UINT64_MAX - 1)
					return deny;
				revoke(e);
				e.m_phase = released;
				return accept;
			case host_complete:
				if (e.m_host || !matches(e, grant) || (!e.m_transfers && e.m_phase != released))
					return deny;
				e.m_host = true;
				return accept;
			case resize:
				if (e.m_phase != released || !e.m_host || e.m_transfers || !matches(e, grant))
					return deny;
				e.m_phase = resized;
				e.m_host = false;
				return accept;
			case recreate:
				if (e.m_phase != resized || e.m_transfers || e.m_epoch == UINT64_MAX || e.m_reserved >= UINT64_MAX - 1)
					return deny;
				++e.m_epoch;
				e.m_staging = e.m_destination = false;
				e.m_phase = active;
				return accept;
			case shutdown:
				if (e.m_transfers)
					return deny;
				if ((e.m_phase == constructing && !e.m_issued) || e.m_phase == released || e.m_phase == resized)
					e.m_phase = cleared;
				else if (e.m_phase == active || e.m_phase == constructing)
					stop(e);
				revoke(e);
				++e.m_transfers;
				return accept;
			case detach:
				if (!e.m_transfers || e.m_detached || (e.m_phase != cleared && !e.m_terminal))
					return deny;
				e.m_detached = true;
				return accept;
			case dispose:
				if (!e.m_transfers || !e.m_host || !e.m_detached || !settled(e))
					return deny;
				if (e.m_requested || (e.m_destroy && !e.m_terminal))
					return deny;
				e.m_staging = e.m_destination = false;
				e.m_phase = disposed;
				++e.m_disposals;
				return accept;
			case acknowledge:
				if (!e.m_disposals)
					return deny;
				e.m_phase = acknowledged;
				e.m_bytes = e.m_handles = 0;
				++e.m_acks;
				++m_returns;
				return accept;
			case unload:
				if (!open || e.m_requested || e.m_destroy || e.m_free || grant.m_attempt != e.m_texture)
					return deny;
				e.m_requested = true;
				return accept;
			case handoff:
				if (!e.m_requested || e.m_recording || grant.m_attempt != e.m_texture)
					return deny;
				e.m_destroy = true;
				e.m_requested = false;
				++e.m_cursor;
				return accept;
			case free_slot:
				if (!e.m_destroy || !cleanup || grant.m_attempt != e.m_texture)
					return deny;
				e.m_destroy = false;
				e.m_free = true;
				++e.m_credits;
				return accept;
			case replace:
				if (!idle || !e.m_free || e.m_texture == UINT64_MAX)
					return deny;
				e.m_free = false;
				++e.m_texture;
				return accept;
			}
			return deny;
		}
	};
}
