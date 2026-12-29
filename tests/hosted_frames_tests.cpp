#include "test.h"
#include "../flashgui/hosted_frames.h"
#include "../flashgui/dx12_pipeline.h"
#include <array>
#include <cstring>
#include <stdexcept>
#include <type_traits>

using namespace fgui;

namespace {
	using state = c_hosted_frames::state;
	using s_change = c_hosted_frames::s_change;
	constexpr auto capacity = c_hosted_frames::capacity;

	// owns nothing, so no call can allocate
	static_assert(std::is_trivially_copyable_v<c_hosted_frames>);

	// docs/hosted_rendering_design.md, 5.2. empty is recorded without anything in a host list, gone was resolved earlier
	enum phase { recording, empty, recorded, unknown, submitted, gone };
	enum report { point, no_point, complete, discard };
	constexpr phase phases[] = { recording, empty, recorded, unknown, submitted, gone };
	constexpr report reports[] = { point, no_point, complete, discard };

	struct s_cell {
		hosted_status m_status;
		phase m_next;
		bool m_executed = false;
		bool m_resolved = false;
	};

	constexpr auto ok = hosted_status::ok;
	constexpr auto open = hosted_status::frame_open;
	constexpr auto late = hosted_status::already_reported;
	constexpr s_cell table[][4] = {
		// point                          no_point                       complete                    discard
		{ { open, recording },            { open, recording },           { open, recording },        { open, recording } },
		{ { ok, gone, true, true },       { ok, gone, true, true },      { ok, gone, true, true },   { ok, gone, false, true } },
		{ { ok, submitted, true },        { ok, unknown, true },         { ok, gone, true, true },   { ok, gone, false, true } },
		{ { ok, submitted },              { late, unknown },             { ok, gone, false, true },  { late, unknown } },
		{ { ok, submitted },              { ok, unknown },               { late, submitted },        { late, submitted } },
		{ { late, gone },                 { late, gone },                { late, gone },             { late, gone } }
	};

	constexpr state state_of(phase value) {
		switch (value) {
		case recording: return state::recording;
		case empty:
		case recorded: return state::recorded;
		case unknown: return state::unknown;
		case submitted: return state::submitted;
		default: return state::free;
		}
	}

	s_change send(c_hosted_frames& frames, report kind, c_hosted_ticket ticket) {
		switch (kind) {
		case point: return frames.submit(ticket, true);
		case no_point: return frames.submit(ticket, false);
		case complete: return frames.complete(ticket);
		default: return frames.discard(ticket);
		}
	}

	struct s_frame {
		uint32_t m_slot = capacity;
		c_hosted_ticket m_ticket{};
	};

	s_frame begin(c_hosted_frames& frames) {
		s_frame frame;
		FGUI_CHECK(frames.begin(frame.m_slot, frame.m_ticket) == ok);
		FGUI_CHECK(frame.m_ticket && frames.get_state(frame.m_slot) == state::recording && frames.find(frame.m_ticket) == frame.m_slot);
		return frame;
	}

	s_frame reach(c_hosted_frames& frames, phase target) {
		const auto frame = begin(frames);
		if (target == recording)
			return frame;
		frames.end(frame.m_slot, target != empty);
		if (target == unknown || target == submitted)
			FGUI_CHECK(frames.submit(frame.m_ticket, target == submitted).m_status == ok);
		if (target == gone)
			FGUI_CHECK(frames.complete(frame.m_ticket).m_status == ok);
		FGUI_CHECK(frames.get_state(frame.m_slot) == state_of(target));
		return frame;
	}

	bool changes(const s_change& change, hosted_status status, uint32_t executed = 0, uint32_t resolved = 0) {
		return change.m_status == status && change.m_executed == executed && change.m_resolved == resolved;
	}

	// what every begin answers until something else changes, however often it is asked
	void refuse_begin(c_hosted_frames& frames, hosted_status expected) {
		for (int i = 0; i < 100; ++i) {
			s_frame frame;
			FGUI_CHECK(frames.begin(frame.m_slot, frame.m_ticket) == expected);
			FGUI_CHECK(frame.m_slot == capacity && !frame.m_ticket);
		}
	}
}

FGUI_TEST(hosted_frames_table) {
	for (const auto from : phases) {
		for (const auto kind : reports) {
			c_hosted_frames frames(7, 5);
			const phase others[] = { recorded, unknown, submitted };
			s_frame neighbors[3];
			for (int i = 0; i < 3; ++i)
				neighbors[i] = reach(frames, others[i]);

			const auto frame = reach(frames, from);
			const auto& cell = table[from][kind];
			const uint32_t bit = 1u << frame.m_slot;
			FGUI_CHECK(changes(send(frames, kind, frame.m_ticket), cell.m_status, cell.m_executed ? bit : 0, cell.m_resolved ? bit : 0));
			FGUI_CHECK(frames.get_state(frame.m_slot) == state_of(cell.m_next));
			FGUI_CHECK(frames.find(frame.m_ticket) == (cell.m_next == gone ? capacity : frame.m_slot));
			for (int i = 0; i < 3; ++i) {
				FGUI_CHECK(frames.get_state(neighbors[i].m_slot) == state_of(others[i]));
				FGUI_CHECK(frames.find(neighbors[i].m_ticket) == neighbors[i].m_slot);
			}
		}
	}

	// a passed point only means something for a frame that has one
	for (const auto from : phases) {
		c_hosted_frames frames(7, 2);
		const auto frame = reach(frames, from);
		frames.passed(frame.m_slot);
		FGUI_CHECK(frames.get_state(frame.m_slot) == state_of(from == submitted ? gone : from));
		if (from != submitted)
			continue;
		for (const auto kind : reports)
			FGUI_CHECK(changes(send(frames, kind, frame.m_ticket), late));
	}
}

FGUI_TEST(hosted_frames_idle) {
	for (const auto from : phases) {
		c_hosted_frames frames(7, 2);
		const auto frame = reach(frames, from);
		const auto change = frames.idle();
		if (from == recording || from == submitted) {
			FGUI_CHECK(changes(change, from == recording ? open : hosted_status::busy));
			FGUI_CHECK(frames.get_state(frame.m_slot) == state_of(from));
			continue;
		}
		FGUI_CHECK(changes(change, ok, 0, from == gone ? 0 : 1u << frame.m_slot));
		FGUI_CHECK(frames.get_state(frame.m_slot) == state::free);
		for (const auto kind : reports)
			FGUI_CHECK(changes(send(frames, kind, frame.m_ticket), late));
	}

	// lost tickets in every state at once. one point that has not passed keeps all of them
	c_hosted_frames frames(7, 5);
	const phase held[] = { empty, recorded, unknown, submitted };
	s_frame lost[4];
	uint32_t mask = 0;
	for (int i = 0; i < 4; ++i) {
		lost[i] = reach(frames, held[i]);
		mask |= 1u << lost[i].m_slot;
	}
	FGUI_CHECK(changes(frames.idle(), hosted_status::busy));
	const auto last = begin(frames);
	FGUI_CHECK(changes(frames.idle(), open));
	frames.cancel(last.m_slot);
	for (int i = 0; i < 4; ++i) {
		FGUI_CHECK(frames.get_state(lost[i].m_slot) == state_of(held[i]));
		FGUI_CHECK(frames.find(lost[i].m_ticket) == lost[i].m_slot);
	}

	auto passing = frames;
	passing.passed(lost[3].m_slot);
	FGUI_CHECK(changes(passing.idle(), ok, 0, mask & ~(1u << lost[3].m_slot)));
	FGUI_CHECK(passing.shutdown_status() == ok);

	FGUI_CHECK(changes(frames.submit(lost[3].m_ticket, false), ok));
	FGUI_CHECK(changes(frames.idle(), ok, 0, mask));
	FGUI_CHECK(changes(frames.idle(), ok) && frames.shutdown_status() == ok);
	for (int i = 0; i < 5; ++i)
		reach(frames, recorded);

	// a refused statement frees nothing, the point that passed right before it still does
	c_hosted_frames mixed(7, 5);
	const phase around[] = { submitted, submitted, unknown, recorded, empty };
	s_frame kept[5];
	for (int i = 0; i < 5; ++i)
		kept[i] = reach(mixed, around[i]);
	mixed.passed(kept[0].m_slot);
	FGUI_CHECK(changes(mixed.idle(), hosted_status::busy));
	FGUI_CHECK(mixed.get_state(kept[0].m_slot) == state::free && changes(mixed.discard(kept[0].m_ticket), late));
	for (int i = 1; i < 5; ++i)
		FGUI_CHECK(mixed.get_state(kept[i].m_slot) == state_of(around[i]) && mixed.find(kept[i].m_ticket) == kept[i].m_slot);
	FGUI_CHECK(begin(mixed).m_slot == kept[0].m_slot);
}

FGUI_TEST(hosted_frames_tickets) {
	FGUI_CHECK(!c_hosted_ticket{} && c_hosted_ticket{} == c_hosted_ticket{});

	// its tickets would all be empty, and every report on them ok without an effect
	bool refused = false;
	try {
		c_hosted_frames nobody(0, 1);
	} catch (const std::invalid_argument&) {
		refused = true;
	}
	FGUI_CHECK(refused);

	// the slot and serial match in both, only the context or its earlier initialization differs
	c_hosted_frames frames(7, 1), other(8, 1);
	const auto own = reach(frames, recorded);
	const auto foreign = reach(other, recorded);
	FGUI_CHECK(own.m_slot == foreign.m_slot && own.m_ticket != foreign.m_ticket);
	FGUI_CHECK(frames.find(foreign.m_ticket) == capacity && frames.find({}) == capacity);
	FGUI_CHECK(frames.owns(own.m_ticket) && !frames.owns(foreign.m_ticket) && !frames.owns({}));
	for (const auto kind : reports) {
		FGUI_CHECK(changes(send(frames, kind, foreign.m_ticket), hosted_status::invalid_ticket));
		FGUI_CHECK(changes(send(frames, kind, {}), ok));
	}
	FGUI_CHECK(frames.get_state(own.m_slot) == state::recorded && other.get_state(foreign.m_slot) == state::recorded);

	// one slot throughout, so every late report aims at a slot that is in use again
	c_hosted_ticket previous = own.m_ticket;
	FGUI_CHECK(frames.complete(previous).m_status == ok);
	FGUI_CHECK(frames.owns(previous) && frames.find(previous) == capacity);
	for (int i = 0; i < 1000; ++i) {
		const auto frame = begin(frames);
		FGUI_CHECK(frame.m_slot == own.m_slot && frame.m_ticket != previous && frame.m_ticket != own.m_ticket);
		for (const auto target : { recording, recorded, submitted }) {
			if (target == recorded)
				frames.end(frame.m_slot, true);
			if (target == submitted)
				FGUI_CHECK(frames.submit(frame.m_ticket, true).m_status == ok);
			for (const auto kind : reports) {
				FGUI_CHECK(changes(send(frames, kind, previous), late));
				FGUI_CHECK(changes(send(frames, kind, own.m_ticket), late));
			}
			FGUI_CHECK(frames.get_state(frame.m_slot) == state_of(target) && frames.find(frame.m_ticket) == frame.m_slot);
		}
		frames.passed(frame.m_slot);
		previous = frame.m_ticket;
	}

	// a cancelled begin owes no report and does not give its serial back
	const auto cancelled = begin(frames);
	frames.cancel(cancelled.m_slot);
	FGUI_CHECK(frames.get_state(cancelled.m_slot) == state::free && frames.shutdown_status() == ok);
	const auto next = begin(frames);
	FGUI_CHECK(next.m_ticket != cancelled.m_ticket);
	FGUI_CHECK(changes(frames.discard(cancelled.m_ticket), late) && frames.get_state(next.m_slot) == state::recording);

	// only the open frame can end or be cancelled
	frames.end(next.m_slot, true);
	frames.cancel(next.m_slot);
	frames.end(next.m_slot, false);
	FGUI_CHECK(frames.get_state(next.m_slot) == state::recorded && frames.shutdown_status() == hosted_status::unreported);
}

FGUI_TEST(hosted_frames_slots) {
	for (const uint32_t count : { 1u, 3u, capacity }) {
		c_hosted_frames frames(7, count);
		std::array<s_frame, capacity> held{};
		uint32_t used = 0;
		for (uint32_t i = 0; i < count; ++i) {
			held[i] = reach(frames, i % 2 ? unknown : recorded);
			FGUI_CHECK(held[i].m_slot < count && !(used & (1u << held[i].m_slot)));
			used |= 1u << held[i].m_slot;
		}

		// nothing here will free itself, waiting cannot help
		refuse_begin(frames, hosted_status::unreported);
		FGUI_CHECK(frames.shutdown_status() == hosted_status::unreported);
		for (uint32_t i = 0; i < count; ++i)
			FGUI_CHECK(frames.get_state(held[i].m_slot) == (i % 2 ? state::unknown : state::recorded));

		const auto& frame = held[count / 2];
		FGUI_CHECK(frames.submit(frame.m_ticket, true).m_status == ok);
		refuse_begin(frames, hosted_status::busy);
		FGUI_CHECK(frames.shutdown_status() == hosted_status::busy);
		frames.passed(frame.m_slot);
		FGUI_CHECK(begin(frames).m_slot == frame.m_slot);
		FGUI_CHECK(frames.shutdown_status() == open);
	}

	// frames without anything in a list still need their reports, but never hold up a shutdown
	c_hosted_frames frames(7, 2);
	const auto first = reach(frames, empty);
	const auto second = reach(frames, empty);
	refuse_begin(frames, hosted_status::unreported);
	FGUI_CHECK(frames.shutdown_status() == ok);
	FGUI_CHECK(frames.discard(first.m_ticket).m_status == ok);
	const auto third = reach(frames, recorded);
	FGUI_CHECK(frames.shutdown_status() == hosted_status::unreported);
	FGUI_CHECK(frames.submit(third.m_ticket, true).m_status == ok);
	FGUI_CHECK(frames.shutdown_status() == hosted_status::busy);
	frames.passed(third.m_slot);
	FGUI_CHECK(frames.shutdown_status() == ok && frames.find(second.m_ticket) == second.m_slot);

	// one open frame at a time, whether slots are left, or another frame is in flight, or none is left
	c_hosted_frames nested(7, 3);
	const auto flying = reach(nested, submitted);
	for (const bool full : { false, true }) {
		const auto outer = begin(nested);
		refuse_begin(nested, open);
		FGUI_CHECK(nested.get_state(outer.m_slot) == state::recording && nested.find(outer.m_ticket) == outer.m_slot);
		FGUI_CHECK(nested.get_state(flying.m_slot) == state::submitted);
		FGUI_CHECK(nested.get_state(3 - outer.m_slot - flying.m_slot) == (full ? state::recorded : state::free));
		nested.end(outer.m_slot, true);
	}
	refuse_begin(nested, hosted_status::busy);

	// a slot count over the limit is refused by the caller, but may not write past the table
	c_hosted_frames most(7, capacity + 1);
	for (uint32_t i = 0; i < capacity; ++i)
		reach(most, recorded);
	refuse_begin(most, hosted_status::unreported);
	most.passed(capacity);
	FGUI_CHECK(most.get_state(capacity) == state::free);
}

namespace {
	struct s_fence {
		uint64_t m_completed = 0;
	};

	// stands in for the dx12 backend: its order of checks and fence_proven, on numbers instead of an ID3D12Fence.
	// that c_hosted_frames keeps a slot until passed() is real, that the backend proves a point like this is not tested here
	struct s_backend {
		c_hosted_frames m_frames;
		struct {
			const s_fence* m_fence = nullptr;
			uint64_t m_value = 0;
		} m_points[capacity];
		uint32_t m_uploads[capacity] = {};
		bool m_lost = false;

		static bool proven(const s_fence& fence, uint64_t value) {
			return value && value <= fence.m_completed && fence.m_completed != UINT64_MAX;
		}

		void poll() {
			for (uint32_t i = 0; i < capacity; ++i) {
				if (!m_lost && m_frames.get_state(i) == state::submitted && proven(*m_points[i].m_fence, m_points[i].m_value))
					m_frames.passed(i);
			}
		}

		hosted_status submit(const s_frame& frame, const s_fence* fence, uint64_t value) {
			poll();
			if (!frame.m_ticket)
				return ok;
			if (!m_frames.owns(frame.m_ticket))
				return hosted_status::invalid_ticket;
			if (m_frames.get_state(m_frames.find(frame.m_ticket)) == state::recording)
				return open;
			if (m_lost)
				return hosted_status::device_lost;
			if (fence ? !value || value == UINT64_MAX : value != 0)
				return hosted_status::invalid_argument;
			const auto status = m_frames.submit(frame.m_ticket, fence != nullptr).m_status;
			if (status == ok)
				m_points[frame.m_slot] = { fence, value };
			return status;
		}

		s_change idle() {
			poll();
			return m_frames.idle();
		}

		s_frame begin_frame() {
			poll();
			const auto frame = begin(m_frames);
			m_uploads[frame.m_slot] = 0;
			return frame;
		}

		s_hosted_result record_uploads(const s_frame& frame, uint32_t copies) {
			s_hosted_result result;
			result.m_status = ok;
			result.m_ticket = frame.m_ticket;
			result.m_uploads = m_uploads[frame.m_slot] += copies;
			return result;
		}

		s_hosted_result end_frame(const s_frame& frame, uint32_t copies, bool draws) {
			const auto result = record_uploads(frame, copies);
			m_frames.end(frame.m_slot, result.m_uploads || draws);
			return result;
		}

		bool holds(const s_frame& frame) {
			poll();
			return m_frames.find(frame.m_ticket) == frame.m_slot;
		}
	};
}

FGUI_TEST(hosted_frames_points) {
	s_fence fence, second;
	s_backend backend{ { 7, 3 } };
	auto& frames = backend.m_frames;

	// neither a refused point nor a removal value or an idle fence completes anything
	auto a = reach(frames, recorded);
	for (const uint64_t value : { uint64_t(0), UINT64_MAX })
		FGUI_CHECK(backend.submit(a, &fence, value) == hosted_status::invalid_argument);
	FGUI_CHECK(backend.submit(a, nullptr, 5) == hosted_status::invalid_argument);
	FGUI_CHECK(frames.get_state(a.m_slot) == state::recorded);
	FGUI_CHECK(backend.submit(a, &fence, 5) == ok);
	FGUI_CHECK(backend.submit(a, &fence, 0) == hosted_status::invalid_argument && frames.get_state(a.m_slot) == state::submitted);
	for (const uint64_t completed : { uint64_t(0), uint64_t(4), UINT64_MAX }) {
		fence.m_completed = completed;
		FGUI_CHECK(backend.holds(a) && frames.idle().m_status == hosted_status::busy);
		FGUI_CHECK(frames.shutdown_status() == hosted_status::busy);
	}
	fence.m_completed = 5;
	FGUI_CHECK(!backend.holds(a) && frames.shutdown_status() == ok);
	FGUI_CHECK(backend.submit(a, &fence, 6) == late && backend.submit(a, nullptr, 0) == late);

	// recorded ahead, then reported and completed in other orders
	a = reach(frames, recorded);
	auto b = reach(frames, recorded);
	auto c = reach(frames, recorded);
	FGUI_CHECK(backend.submit(c, &fence, 8) == ok && backend.submit(a, &fence, 7) == ok && backend.submit(b, &second, 1) == ok);
	second.m_completed = 1;
	FGUI_CHECK(backend.holds(a) && !backend.holds(b) && backend.holds(c));
	fence.m_completed = 7;
	FGUI_CHECK(!backend.holds(a) && backend.holds(c));
	fence.m_completed = 9;
	FGUI_CHECK(!backend.holds(c) && frames.shutdown_status() == ok);

	// a failed Signal or a rewound fence: the old point counts for nothing once it is replaced
	a = reach(frames, recorded);
	FGUI_CHECK(backend.submit(a, &fence, 12) == ok);
	fence.m_completed = 0;
	FGUI_CHECK(backend.submit(a, &second, 2) == ok);
	fence.m_completed = 12;
	FGUI_CHECK(backend.holds(a));
	second.m_completed = 2;
	FGUI_CHECK(!backend.holds(a));

	// repeated or moved as often as the host likes until it passes, only then is the frame reported for good
	a = reach(frames, recorded);
	for (const uint64_t value : { uint64_t(30), uint64_t(30), uint64_t(40), uint64_t(13) })
		FGUI_CHECK(backend.submit(a, &fence, value) == ok && backend.holds(a));
	fence.m_completed = 13;
	FGUI_CHECK(backend.submit(a, &fence, 50) == late && backend.submit(a, nullptr, 0) == late && !backend.holds(a));

	// every call looks at the points first, also one that is then refused
	a = reach(frames, recorded);
	b = reach(frames, recorded);
	c = reach(frames, recorded);
	FGUI_CHECK(backend.submit(a, &fence, 14) == ok && backend.submit(b, &fence, 15) == ok);
	fence.m_completed = 14;
	FGUI_CHECK(changes(backend.idle(), hosted_status::busy) && frames.get_state(a.m_slot) == state::free);
	FGUI_CHECK(frames.get_state(b.m_slot) == state::submitted && frames.get_state(c.m_slot) == state::recorded);
	fence.m_completed = 15;
	FGUI_CHECK(changes(backend.idle(), ok, 0, 1u << c.m_slot) && frames.get_state(b.m_slot) == state::free);

	// withdrawn, then either stated complete or given a new point
	for (const bool stated : { true, false }) {
		fence.m_completed = 12;
		a = reach(frames, recorded);
		FGUI_CHECK(backend.submit(a, &fence, 13) == ok && frames.complete(a.m_ticket).m_status == late);
		FGUI_CHECK(backend.submit(a, nullptr, 0) == ok && backend.submit(a, nullptr, 0) == late);
		fence.m_completed = 13;
		FGUI_CHECK(backend.holds(a) && frames.shutdown_status() == hosted_status::unreported);
		FGUI_CHECK(frames.discard(a.m_ticket).m_status == late);
		if (stated) {
			FGUI_CHECK(frames.complete(a.m_ticket).m_status == ok);
		} else {
			FGUI_CHECK(backend.submit(a, &fence, 14) == ok && backend.holds(a));
			fence.m_completed = 14;
		}
		FGUI_CHECK(!backend.holds(a));
	}

	// a list executed twice is reported once, after the last execution. until then no fence can free it
	a = reach(frames, recorded);
	fence.m_completed = 20;
	FGUI_CHECK(backend.holds(a) && backend.submit(a, &fence, 21) == ok && backend.holds(a));

	// its ticket is lost and the value never signaled: only that value on that fence helps
	FGUI_CHECK(frames.idle().m_status == hosted_status::busy);
	fence.m_completed = 21;
	backend.poll();
	FGUI_CHECK(changes(frames.idle(), ok) && frames.shutdown_status() == ok);

	// 5.2, order of checks: every call here is wrong in more than one way, the first one in that order is the answer
	c_hosted_frames other(8, 1);
	const auto foreign = reach(other, recorded);
	a = reach(frames, recorded);
	b = begin(frames);
	for (const bool lost : { false, true }) {
		backend.m_lost = lost;
		const auto arguments = lost ? hosted_status::device_lost : hosted_status::invalid_argument;
		FGUI_CHECK(backend.submit({}, &fence, 0) == ok);
		FGUI_CHECK(backend.submit(foreign, &fence, 0) == hosted_status::invalid_ticket);
		FGUI_CHECK(backend.submit(b, &fence, 0) == open);
		FGUI_CHECK(backend.submit(a, &fence, 0) == arguments && backend.submit(c, &fence, 0) == arguments);
		FGUI_CHECK(frames.get_state(a.m_slot) == state::recorded && frames.get_state(b.m_slot) == state::recording);
	}
}

// the count is the stand-in's, the backend's own comes with slice E. real is that such a frame does not count as empty
FGUI_TEST(hosted_frames_uploads) {
	s_backend backend{ { 7, 2 } };
	auto& frames = backend.m_frames;
	FGUI_CHECK(s_hosted_result{}.m_uploads == 0);

	// native pass: one list takes the uploads and then the draws, end itself copies nothing
	for (const bool draws : { true, false }) {
		const auto frame = backend.begin_frame();
		FGUI_CHECK(backend.record_uploads(frame, 2).m_uploads == 2 && backend.record_uploads(frame, 1).m_uploads == 3);
		FGUI_CHECK(backend.end_frame(frame, 0, draws).m_uploads == 3);
		FGUI_CHECK(frames.shutdown_status() == hosted_status::unreported);
		FGUI_CHECK(backend.submit(frame, nullptr, 0) == ok && backend.holds(frame));
		FGUI_CHECK(frames.complete(frame.m_ticket).m_status == ok);
	}

	// the slot is used again, its earlier uploads do not count
	const auto plain = backend.begin_frame();
	FGUI_CHECK(backend.end_frame(plain, 0, true).m_uploads == 0 && frames.shutdown_status() == hosted_status::unreported);
	const auto nothing = backend.begin_frame();
	FGUI_CHECK(backend.end_frame(nothing, 0, false).m_uploads == 0 && frames.discard(plain.m_ticket).m_status == ok);
	FGUI_CHECK(frames.shutdown_status() == ok && frames.find(nothing.m_ticket) == nothing.m_slot);
}

FGUI_TEST(hosted_frames_indexed_upload) {
	constexpr size_t cursor = 35, start = 48; // first 16-byte boundary
	constexpr size_t instances = 3 * sizeof(s_shape_instance);
	constexpr size_t vertices = 3 * sizeof(s_pointf);
	constexpr size_t indices = 3 * sizeof(uint32_t);
	constexpr size_t bytes = instances + vertices + indices;
	std::array<UINT8, start + bytes + 16> storage;
	storage.fill(0xa5);
	auto expected = storage;
	s_instance_heap heap;
	heap.upload_ptr = storage.data();
	heap.upload_gpu_base = 0x100010000ull;
	heap.upload_cursor = cursor;
	heap.upload_size = start + bytes;
	s_frame_stats stats{};
	s_draw_list plain;
	s_dx12_draw_upload nothing(plain);
	FGUI_CHECK(nothing.m_count == 0 && nothing.m_bytes == 0 && !nothing.push(heap, &stats));
	FGUI_CHECK(heap.upload_cursor == cursor && stats.m_upload_bytes == 0 && storage == expected);

	const s_rect clip{ 0, 0, 32, 32 };
	plain.push({ { 5, 2 }, { 4, 4 }, { 1, 0, 0, 1 } }, 0, clip);
	plain.push({ { 9, 2 }, { 4, 4 }, { 0, 1, 0, 1 } }, 0, clip);
	auto mixed = plain;
	mixed.instances.push_back({ {}, { 1, 1 }, { 0, 0, 1, 1 }, 0, 0, 9 });
	mixed.vertices = { { 1.f, 2.f }, { 7.f, 3.f }, { 4.f, 8.f } };
	mixed.indices = { 2, 0, 1 };
	mixed.cmds.push_back({ 0, clip, 2, 1, 0, 3 });
	FGUI_CHECK(mixed.valid_indices(mixed.cmds.back()));

	--heap.upload_size;
	s_dx12_draw_upload dropped(mixed);
	dropped.truncate(heap.remaining(s_dx12_draw_upload::alignment));
	FGUI_CHECK(dropped.m_count == 0 && dropped.m_bytes == 0 && !dropped.push(heap, &stats));
	FGUI_CHECK(heap.upload_cursor == cursor && stats.m_upload_bytes == 0 && storage == expected);

	heap.upload_size = start + 2 * sizeof(s_shape_instance) - 1;
	s_dx12_draw_upload prefix(plain);
	prefix.truncate(heap.remaining(s_dx12_draw_upload::alignment));
	FGUI_CHECK(prefix.m_count == 1 && prefix.m_bytes == sizeof(s_shape_instance) && prefix.push(heap, &stats));
	const auto base = heap.upload_gpu_base + start;
	FGUI_CHECK(prefix.m_instances.BufferLocation == base && prefix.m_instances.SizeInBytes == sizeof(s_shape_instance));
	FGUI_CHECK(stats.m_upload_bytes == sizeof(s_shape_instance));
	std::memcpy(expected.data() + start, plain.instances.data(), sizeof(s_shape_instance));
	FGUI_CHECK(heap.upload_cursor == start + sizeof(s_shape_instance) && storage == expected);

	storage.fill(0xa5);
	heap.upload_cursor = cursor;
	heap.upload_size = start + bytes;
	s_dx12_draw_upload upload(mixed);
	FGUI_CHECK(upload.m_count == 3 && upload.m_bytes == bytes && upload.push(heap, &stats));
	FGUI_CHECK(upload.m_instances.BufferLocation == base && upload.m_instances.SizeInBytes == instances);
	FGUI_CHECK(upload.m_vertices.BufferLocation == base + instances && upload.m_vertices.SizeInBytes == vertices);
	FGUI_CHECK(upload.m_indices.BufferLocation == base + instances + vertices && upload.m_indices.SizeInBytes == indices);
	FGUI_CHECK(upload.m_instances.StrideInBytes == sizeof(s_shape_instance) && upload.m_vertices.StrideInBytes == sizeof(s_pointf));
	FGUI_CHECK(upload.m_indices.Format == DXGI_FORMAT_R32_UINT);
	std::memcpy(expected.data() + start, mixed.instances.data(), instances);
	std::memcpy(expected.data() + start + instances, mixed.vertices.data(), vertices);
	std::memcpy(expected.data() + start + instances + vertices, mixed.indices.data(), indices);
	FGUI_CHECK(storage == expected && heap.upload_cursor == start + bytes);
	FGUI_CHECK(stats.m_upload_bytes == sizeof(s_shape_instance) + bytes);
}

namespace {
	constexpr int depth = 12; // 1.85 million sequences
	constexpr uint32_t slots = 2;

	struct s_model_frame : s_frame {
		phase m_phase = gone;
	};

	// follows the table instead of the code. frames stay in it after they are gone, so every old ticket is tried again
	struct s_run {
		c_hosted_frames m_frames{ 7, slots };
		std::array<s_model_frame, depth> m_issued{};
		int m_count = 0;
	};

	struct s_explorer {
		s_frame m_foreign;
		unsigned m_cells[6][4] = {};
		unsigned m_idles[3] = {};

		static bool any(const s_run& run, phase value) {
			for (int i = 0; i < run.m_count; ++i) {
				if (run.m_issued[i].m_phase == value)
					return true;
			}
			return false;
		}

		static hosted_status blocked(const s_run& run) {
			return any(run, submitted) ? hosted_status::busy : hosted_status::unreported;
		}

		static void verify(const s_run& run) {
			std::array<state, slots> expected{};
			for (int i = 0; i < run.m_count; ++i) {
				const auto& frame = run.m_issued[i];
				FGUI_CHECK(run.m_frames.find(frame.m_ticket) == (frame.m_phase == gone ? capacity : frame.m_slot));
				if (frame.m_phase != gone)
					expected[frame.m_slot] = state_of(frame.m_phase);
			}
			for (uint32_t i = 0; i < slots; ++i)
				FGUI_CHECK(run.m_frames.get_state(i) == expected[i]);

			const bool held = any(run, recorded) || any(run, unknown) || any(run, submitted);
			FGUI_CHECK(run.m_frames.shutdown_status() == (any(run, recording) ? open : held ? blocked(run) : ok));
		}

		void send_one(s_run& run, int index, report kind) {
			auto& frame = run.m_issued[index];
			const auto& cell = table[frame.m_phase][kind];
			const uint32_t bit = 1u << frame.m_slot;
			++m_cells[frame.m_phase][kind];
			FGUI_CHECK(changes(send(run.m_frames, kind, frame.m_ticket), cell.m_status, cell.m_executed ? bit : 0, cell.m_resolved ? bit : 0));
			frame.m_phase = cell.m_next;
		}

		void idle(s_run& run) {
			const auto status = any(run, recording) ? open : any(run, submitted) ? hosted_status::busy : ok;
			++m_idles[status == ok ? 0 : status == open ? 1 : 2];
			uint32_t resolved = 0;
			for (int i = 0; status == ok && i < run.m_count; ++i) {
				auto& frame = run.m_issued[i];
				if (frame.m_phase != gone)
					resolved |= 1u << frame.m_slot;
				frame.m_phase = gone;
			}
			FGUI_CHECK(changes(run.m_frames.idle(), status, 0, resolved));
		}

		// calls that change nothing all run on the same object, so a hidden change shows up in what follows
		void unchanged(s_run& run) {
			uint32_t live = 0;
			for (int i = 0; i < run.m_count; ++i) {
				const auto& frame = run.m_issued[i];
				live += frame.m_phase != gone;
				for (const auto kind : reports) {
					if (table[frame.m_phase][kind].m_next == frame.m_phase)
						send_one(run, i, kind);
				}
				if (frame.m_phase != gone && frame.m_phase != submitted)
					run.m_frames.passed(frame.m_slot);
			}
			for (const auto kind : reports) {
				FGUI_CHECK(changes(send(run.m_frames, kind, m_foreign.m_ticket), hosted_status::invalid_ticket));
				FGUI_CHECK(changes(send(run.m_frames, kind, {}), ok));
			}
			if (!live || any(run, recording) || any(run, submitted))
				idle(run);
			if (live == slots || any(run, recording)) {
				s_frame frame;
				FGUI_CHECK(run.m_frames.begin(frame.m_slot, frame.m_ticket) == (any(run, recording) ? open : blocked(run)));
				FGUI_CHECK(frame.m_slot == capacity && !frame.m_ticket);
			}
		}

		void explore(s_run run, int left) {
			verify(run);
			unchanged(run);
			verify(run);
			if (!left)
				return;

			uint32_t used = 0;
			for (int i = 0; i < run.m_count; ++i) {
				const auto& frame = run.m_issued[i];
				if (frame.m_phase == gone)
					continue;
				used |= 1u << frame.m_slot;

				for (const auto kind : reports) {
					if (table[frame.m_phase][kind].m_next == frame.m_phase)
						continue;
					auto next = run;
					send_one(next, i, kind);
					explore(next, left - 1);
				}
				if (frame.m_phase == submitted) {
					auto next = run;
					next.m_frames.passed(frame.m_slot);
					next.m_issued[i].m_phase = gone;
					explore(next, left - 1);
				}
				if (frame.m_phase == recording) {
					for (const auto target : { recorded, empty, gone }) {
						auto next = run;
						if (target == gone)
							next.m_frames.cancel(frame.m_slot);
						else
							next.m_frames.end(frame.m_slot, target == recorded);
						next.m_issued[i].m_phase = target;
						explore(next, left - 1);
					}
				}
			}

			if (any(run, recording))
				return;
			if (used && !any(run, submitted)) {
				auto next = run;
				idle(next);
				explore(next, left - 1);
			}
			if (used == (1u << slots) - 1)
				return;

			auto next = run;
			const auto frame = begin(next.m_frames);
			FGUI_CHECK(frame.m_slot < slots && !(used & (1u << frame.m_slot)));
			for (int i = 0; i < next.m_count; ++i)
				FGUI_CHECK(next.m_issued[i].m_ticket != frame.m_ticket);
			auto& issued = next.m_issued[next.m_count++];
			issued.m_slot = frame.m_slot;
			issued.m_ticket = frame.m_ticket;
			issued.m_phase = recording;
			explore(next, left - 1);
		}
	};
}

FGUI_TEST(hosted_frames_sequences) {
	c_hosted_frames other(8, 1);
	s_explorer explorer{ reach(other, recorded) };
	explorer.explore({}, depth);
	for (const auto& row : explorer.m_cells) {
		for (const auto count : row)
			FGUI_CHECK(count);
	}
	for (const auto count : explorer.m_idles)
		FGUI_CHECK(count);
}
