#include "test.h"
#include "retention_policy.h"
#include <initializer_list>
#include <iostream>

using namespace fgui::tests::retention;

namespace {
	constexpr const char* operations[] = {
		"publish", "reinitialize", "begin", "write", "reset_allocator", "draw", "draw_failed_signal", "present",
		"upload", "upload_failed_signal", "arm", "timeout", "wait_failed", "wake", "suspect", "recover", "recover_failed_signal",
		"poll", "release", "host_complete", "resize", "recreate", "shutdown", "detach", "dispose", "acknowledge",
		"unload", "handoff", "free_slot", "replace"
	};
	constexpr const char* phases[] = { "constructing", "active", "frozen", "recovering", "cleared", "released", "resized", "lost", "disposed", "acknowledged" };
	constexpr const char* events[] = { "unarmed", "registered", "consumed", "ambiguous" };
	constexpr const char* results[] = { "deny", "accept", "failed", "pending", "complete", "terminal" };
	constexpr const char* fences[] = { "slot", "copy", "recovery" };
	constexpr const char* reasons[] = { "healthy", "inconclusive", "foreign_loss", "confirmed_loss" };

	struct s_script {
		c_authority& m_authority;
		s_ticket m_ticket;
		unsigned m_owner;

		const s_entry& entry() const {
			const auto* e = m_authority.inspect(m_ticket.m_target);
			FGUI_CHECK(e);
			return *e;
		}

		void trace(const char* op, decision actual, unsigned actor, s_point p = {}, s_grant g = {},
			value bytes = 0, value handles = 0) const {
			const auto* live = m_authority.inspect(m_ticket.m_target);
			const s_entry empty{};
			const auto& e = live ? *live : empty;
			const auto purpose = g.m_buffer == resize ? "resize" : g.m_buffer == shutdown ? "shutdown" : "none";
			std::cout << "RETENTION op=" << op << " target=" << m_ticket.m_target << " ticket=" << m_ticket.m_generation
				<< " request=" << bytes << ':' << handles << " actor=" << actor << " owner=" << e.m_owner << " generation=" << e.m_ticket.m_generation
				<< " queue=" << e.m_queue << " input=" << p.m_queue << ':' << p.m_direct << ':' << fences[p.m_fence]
				<< ':' << p.m_generation << ':' << p.m_issue << ':' << p.m_target << ':' << p.m_observed << ':' << reasons[p.m_reason]
				<< " grant=" << g.m_epoch << ':' << g.m_attempt << ':' << g.m_buffer << " purpose=" << purpose << " decision=" << results[actual]
				<< " state=" << (live ? phases[e.m_phase] : "absent") << " epoch=" << e.m_epoch << " issue=" << e.m_issued
				<< " prefix=" << e.m_prefix << " covered=" << e.m_covered << " fence=" << e.m_reserved << ':' << e.m_committed
				<< " marker=" << e.m_marker << ':' << e.m_point << " tries=" << e.m_tries << " pins=" << e.m_staging << ':' << e.m_destination
				<< " event=" << events[e.m_event] << " arms=" << e.m_arms << " deliveries=" << e.m_deliveries
				<< " recording=" << e.m_recording << " discards=" << e.m_discards << " present=" << e.m_present
				<< " texture=" << e.m_texture << ':' << e.m_requested << ':' << e.m_destroy << ':' << e.m_free
				<< " cursor=" << e.m_cursor << " credits=" << e.m_credits << " terminal=" << e.m_terminal
				<< " transfer=" << e.m_transfers << " host=" << e.m_host << " detach=" << e.m_detached
				<< " disposal=" << e.m_disposals << " ack=" << e.m_acks << " bytes=" << e.m_bytes << " handles=" << e.m_handles
				<< " entries=" << m_authority.count() << " returns=" << m_authority.returns() << '\n';
		}

		void step(action op, decision expected, s_point p = {}, s_grant g = {}) const {
			const auto actual = m_authority.apply(m_ticket, m_owner, op, p, g);
			trace(operations[op], actual, m_owner, p, g);
			FGUI_CHECK(actual == expected);
		}

		void grant(action op, decision expected, s_grant g) const {
			step(op, expected, {}, g);
		}

		void blocked() const {
			for (auto op : { reinitialize, begin, write, reset_allocator, draw, upload, arm, recreate })
				step(op, deny);
			grant(present, deny, { 1, 1, 1 });
			grant(resize, deny, { 1, 1, resize });
		}

		void custody(unsigned transfers, unsigned disposals, unsigned acks, unsigned bytes, unsigned handles) const {
			const auto& e = entry();
			FGUI_CHECK(e.m_transfers == transfers && e.m_disposals == disposals && e.m_acks == acks);
			FGUI_CHECK(e.m_bytes == bytes && e.m_handles == handles);
		}
	};

	s_script reserve(c_authority& authority, value generation, unsigned target = 10, unsigned owner = 7,
		unsigned queue = 5, value bytes = 8, value handles = 2, value previous = 0, value marker = 0) {
		const auto ticket = authority.reserve(target, owner, queue, bytes, handles, previous, marker);
		const s_script script{ authority, { target, ticket.m_generation }, owner };
		script.trace("reserve", ticket.m_generation ? accept : deny, owner, { queue }, {}, bytes, handles);
		FGUI_CHECK(ticket.m_generation == generation && ticket.m_target == (generation ? target : 0));
		return script;
	}

	class c_context {
		c_authority& m_authority;
		s_ticket m_ticket;
		unsigned m_owner;
		decision& m_result;

	public:
		c_context(const s_script& script, decision& result) : m_authority(script.m_authority),
			m_ticket(script.m_ticket), m_owner(script.m_owner), m_result(result) {}
		c_context(const c_context&) = delete;
		c_context& operator=(const c_context&) = delete;

		~c_context() {
			m_result = m_authority.apply(m_ticket, m_owner, shutdown);
		}
	};
}

FGUI_TEST(retention_setup) {
	c_authority authority;
	const auto pre = reserve(authority, 1);
	pre.step(shutdown, accept);
	FGUI_CHECK(pre.entry().m_phase == cleared && pre.entry().m_issued == 0 && pre.entry().m_marker == 0);
	pre.grant(host_complete, accept, { 1, 1, shutdown });
	pre.step(detach, accept);
	pre.step(dispose, accept);
	pre.step(acknowledge, accept);
	pre.custody(1, 1, 1, 0, 0);

	const auto post = reserve(authority, 2);
	decision result = deny;
	{
		c_context context(post, result);
		post.step(upload_failed_signal, failed);
		post.step(publish, deny);
		const auto& e = post.entry();
		FGUI_CHECK(e.m_phase == frozen && e.m_issued == 1 && e.m_prefix == 1 && e.m_covered == 0);
		FGUI_CHECK(e.m_staging && e.m_destination && e.m_reserved == 1 && e.m_committed == 0);
		post.custody(0, 0, 0, 8, 2);
	}
	post.trace("context_destructor", result, 7);
	FGUI_CHECK(result == accept);
	post.step(shutdown, deny);
	post.blocked();
	post.step(dispose, deny);
	reserve(authority, 0);
	const auto& retained = post.entry();
	FGUI_CHECK(retained.m_phase == frozen && retained.m_staging && retained.m_destination);
	FGUI_CHECK(retained.m_prefix == 1 && retained.m_covered == 0 && retained.m_marker == 0);
	post.custody(1, 0, 0, 8, 2);
	post.step(recover, accept, { 5 });
	post.step(poll, complete, { 5, recovery, 2, 1, 1, 1 });
	post.step(publish, deny);
	post.step(release, deny);
	post.step(detach, accept);
	post.step(dispose, deny);
	post.grant(host_complete, accept, { 1, 1, shutdown });
	post.step(dispose, accept);
	FGUI_CHECK(!retained.m_staging && !retained.m_destination);
	post.step(acknowledge, accept);
	post.custody(1, 1, 1, 0, 0);
	FGUI_CHECK(authority.count() == 0 && authority.returns() == 2);
}

FGUI_TEST(retention_recovery) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	const auto b = reserve(authority, 2, 11, 8, 6);
	const s_script foreign{ authority, a.m_ticket, 8 };
	const s_script crossed{ authority, { 11, 1 }, 8 };
	a.step(publish, accept);
	a.step(reinitialize, accept);
	a.step(write, accept);
	a.step(reset_allocator, accept);
	a.step(begin, accept);
	a.step(draw, accept);
	a.grant(present, deny, { 1, 1, 2 });
	a.grant(present, deny, { 1, 2, 1 });
	a.grant(present, accept, { 1, 1, 1 });
	a.grant(present, deny, { 1, 1, 1 });
	a.step(begin, accept);
	a.step(draw_failed_signal, failed);
	a.grant(present, deny, { 1, 2, 1 });
	a.blocked();
	a.step(release, deny);
	const auto& e = a.entry();
	FGUI_CHECK(e.m_phase == frozen && e.m_prefix == 2 && e.m_issued == 2 && e.m_covered == 0);
	FGUI_CHECK(e.m_reserved == 2 && e.m_committed == 1 && !e.m_present && e.m_discards == 0);
	b.step(publish, accept);
	crossed.step(shutdown, deny);
	foreign.step(recover, deny, { 5 });
	a.step(recover, deny, { 6 });
	a.step(recover, deny, { 5, recovery, 1, 2, 1, 1, healthy, false });
	FGUI_CHECK(e.m_marker == 0 && e.m_tries == 0);
	a.step(recover_failed_signal, failed, { 5 });
	a.step(poll, deny, { 5, recovery, 1, 2, 1, 1 });
	FGUI_CHECK(e.m_marker == 1 && e.m_point == 0 && e.m_phase == frozen);
	a.step(recover, accept, { 5 });
	a.step(poll, pending, { 5, recovery, 1, 2, 2, 0 });
	a.step(poll, pending, { 5, recovery, 1, 2, 2, 1 });
	a.step(recover, deny, { 5 });
	a.step(recover_failed_signal, deny, { 5 });
	a.blocked();
	FGUI_CHECK(e.m_phase == recovering && e.m_marker == 2 && e.m_point == 2 && e.m_tries == 2);
	FGUI_CHECK(e.m_arms == 0 && e.m_event == unarmed && e.m_covered == 0);
	foreign.step(poll, deny, { 5, recovery, 1, 2, 2, 2 });
	a.step(poll, deny, { 5, slot, 1, 1, 1, 2 });
	a.step(poll, deny, { 5, slot, 1, 2, 2, 2 });
	a.step(poll, deny, { 5, recovery, 2, 2, 2, 2 });
	a.step(poll, deny, { 5, recovery, 1, 1, 2, 2 });
	a.step(poll, deny, { 5, recovery, 1, 2, 1, 2 });
	a.step(poll, deny, { 6, recovery, 1, 2, 2, 2 });
	a.step(release, deny);
	FGUI_CHECK(e.m_phase == recovering && e.m_covered == 0 && e.m_prefix == 2 && e.m_issued == 2);
	a.step(poll, complete, { 5, recovery, 1, 2, 2, 2 });
	a.blocked();
	a.step(dispose, deny);
	a.step(recover, deny, { 5 });
	a.step(detach, deny);
	a.grant(host_complete, deny, { 1, 1, resize });
	FGUI_CHECK(e.m_phase == cleared && e.m_covered == 2 && e.m_issued == 2 && e.m_committed == 1);
	a.step(release, accept);
	a.grant(resize, deny, { 1, 1, resize });
	a.grant(host_complete, deny, { 2, 1, resize });
	a.grant(host_complete, accept, { 1, 1, resize });
	a.grant(resize, deny, { 2, 1, resize });
	a.grant(resize, accept, { 1, 1, resize });
	a.grant(resize, deny, { 1, 1, resize });
	a.step(begin, deny);
	a.step(recreate, accept);
	a.step(begin, accept);
	a.step(draw, accept);
	a.grant(present, deny, { 1, 3, 1 });
	FGUI_CHECK(e.m_epoch == 2 && e.m_present && e.m_reserved == 3 && e.m_committed == 3);
	a.step(suspect, failed);
	a.grant(present, deny, { 2, 3, 1 });
	a.step(recover, accept, { 5 });
	a.step(poll, deny, { 5, recovery, 1, 2, 2, 2 });
	FGUI_CHECK(!e.m_present && e.m_covered == 2 && e.m_prefix == 3 && e.m_point == 3);
	a.step(poll, complete, { 5, recovery, 1, 3, 3, 3 });
	b.step(begin, accept);
	FGUI_CHECK(b.entry().m_phase == active && b.entry().m_recording && !b.entry().m_issued);
}

FGUI_TEST(retention_loss) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	a.step(publish, accept);
	a.step(begin, accept);
	a.step(upload_failed_signal, failed);
	a.step(suspect, failed, { 5, copy, 1, 1, 1, UINT64_MAX });
	const auto& e = a.entry();
	FGUI_CHECK(e.m_phase == frozen && !e.m_terminal && e.m_discards == 1 && e.m_staging && e.m_destination);
	a.step(recover, accept, { 5 });
	a.step(poll, failed, { 5, recovery, 1, 1, 1, UINT64_MAX });
	a.step(poll, failed, { 5, recovery, 1, 1, 1, 1, inconclusive });
	a.step(poll, failed, { 5, recovery, 1, 1, 1, 1, foreign_loss });
	FGUI_CHECK(!e.m_terminal && e.m_phase == recovering && e.m_covered == 0 && e.m_issued == 1);
	a.step(shutdown, accept);
	a.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(detach, deny);
	a.step(dispose, deny);
	a.custody(1, 0, 0, 8, 2);
	a.step(poll, terminal, { 5, recovery, 1, 1, 1, UINT64_MAX, confirmed_loss });
	a.step(poll, deny, { 5, recovery, 1, 1, 1, 1 });
	a.step(recover, deny, { 5 });
	a.step(release, deny);
	a.blocked();
	FGUI_CHECK(e.m_terminal && e.m_phase == lost && e.m_covered == 0 && e.m_marker == 1);
	a.step(dispose, deny);
	a.step(detach, accept);
	a.step(dispose, deny);
	a.grant(host_complete, deny, { 1, 1, shutdown });
	a.grant(host_complete, accept, { 1, 2, shutdown });
	a.step(dispose, accept);
	a.step(acknowledge, accept);
	a.custody(1, 1, 1, 0, 0);
	FGUI_CHECK(e.m_terminal && e.m_discards == 1 && e.m_covered == 0);
}

FGUI_TEST(retention_events) {
	for (auto failure : { timeout, wait_failed, wake }) {
		for (bool removal : { false, true }) {
			c_authority authority;
			const auto a = reserve(authority, 1);
			a.step(upload, accept);
			a.step(arm, accept);
			a.step(arm, deny);
			a.step(failure, failed, { 5, copy, 1, 1, 1, 0 });
			a.step(shutdown, accept);
			a.grant(host_complete, accept, { 1, 1, shutdown });
			const auto& e = a.entry();
			FGUI_CHECK(e.m_phase == frozen && e.m_staging && e.m_destination && e.m_arms == 1);
			FGUI_CHECK(e.m_event == (failure == timeout ? registered : ambiguous));
			if (removal) {
				a.step(suspect, terminal, { 5, copy, 1, 1, 1, UINT64_MAX, confirmed_loss });
				FGUI_CHECK(e.m_phase == lost && e.m_terminal && e.m_covered == 0);
				a.grant(host_complete, deny, { 1, 1, shutdown });
				a.grant(host_complete, accept, { 1, 2, shutdown });
			} else {
				a.step(recover, accept, { 5 });
				a.step(poll, complete, { 5, recovery, 1, 1, 1, 1 });
				FGUI_CHECK(e.m_phase == cleared && e.m_covered == 1 && !e.m_terminal);
			}
			a.step(detach, accept);
			a.step(dispose, deny);
			a.step(acknowledge, deny);
			a.step(arm, deny);
			a.step(timeout, deny);
			a.step(recover, deny, { 5 });
			a.custody(1, 0, 0, 8, 2);
			FGUI_CHECK(e.m_host && e.m_detached && e.m_staging && e.m_destination && e.m_deliveries == 0);
			if (failure == timeout) {
				FGUI_CHECK(e.m_event == registered);
				if (removal)
					a.step(wake, terminal, { 5, copy, 1, 1, 1, UINT64_MAX, confirmed_loss });
				else
					a.step(wake, accept, { 5, copy, 1, 1, 1, 1 });
				a.step(wake, deny, { 5, copy, 1, 1, 1, 1 });
				a.step(arm, deny);
				FGUI_CHECK(e.m_event == consumed && e.m_arms == 1 && e.m_deliveries == 1);
				a.step(dispose, accept);
				a.step(acknowledge, accept);
				a.custody(1, 1, 1, 0, 0);
			} else {
				a.step(wake, deny, { 5, copy, 1, 1, 1, 1 });
				a.step(dispose, deny);
				reserve(authority, 0);
				FGUI_CHECK(e.m_event == ambiguous && e.m_arms == 1 && e.m_deliveries == 0);
				FGUI_CHECK(authority.count() == 1 && authority.returns() == 0);
				a.custody(1, 0, 0, 8, 2);
			}
		}
	}

	for (auto late : { wait_failed, wake }) {
		c_authority authority;
		const auto a = reserve(authority, 1);
		a.step(upload, accept);
		a.step(arm, accept);
		a.step(timeout, failed);
		a.step(recover, accept, { 5 });
		a.step(poll, complete, { 5, recovery, 1, 1, 1, 1 });
		a.step(release, deny);
		a.step(late, failed, { 6, copy, 1, 1, 1, 1 });
		a.step(wake, deny, { 5, copy, 1, 1, 1, 1 });
		a.step(release, deny);
		a.step(recover, deny, { 5 });
		FGUI_CHECK(a.entry().m_phase == frozen && a.entry().m_marker == 1);
		FGUI_CHECK(a.entry().m_event == ambiguous && a.entry().m_deliveries == 0 && a.entry().m_covered == 1);
	}
}

FGUI_TEST(retention_quota) {
	c_authority authority;
	reserve(authority, 0, 10, 7, 5, 13, 2);
	reserve(authority, 0, 10, 7, 5, 8, 4);
	reserve(authority, 0, 10, 7, 5, UINT64_MAX, 2);
	reserve(authority, 0, 10, 7, 5, 8, UINT64_MAX);
	FGUI_CHECK(authority.count() == 0 && !authority.inspect(10));
	const auto a = reserve(authority, 1, 10, 7, 5, 12, 3);
	reserve(authority, 0, 10, 8, 6);
	const auto b = reserve(authority, 2, 11, 8, 6);
	a.step(upload_failed_signal, failed);
	a.step(shutdown, accept);
	b.step(publish, accept);
	b.step(begin, accept);
	b.step(draw, accept);
	decision result = deny;
	{
		c_context context(b, result);
	}
	b.trace("context_destructor", result, 8);
	FGUI_CHECK(result == accept && !b.entry().m_present && b.entry().m_phase == frozen);
	reserve(authority, 0, 12);
	FGUI_CHECK(authority.count() == 2 && !authority.inspect(12));
	a.custody(1, 0, 0, 12, 3);
	b.custody(1, 0, 0, 8, 2);
	a.step(recover, accept, { 5 });
	a.step(poll, complete, { 5, recovery, 1, 1, 1, 1 });
	a.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(dispose, deny);
	a.step(detach, accept);
	a.step(acknowledge, deny);
	a.step(dispose, accept);
	a.step(dispose, deny);
	a.step(shutdown, deny);
	reserve(authority, 0, 12);
	reserve(authority, 0, 10);
	a.custody(1, 1, 0, 12, 3);
	FGUI_CHECK(authority.count() == 2 && authority.returns() == 0);
	a.step(acknowledge, accept);
	a.step(acknowledge, deny);
	a.custody(1, 1, 1, 0, 0);
	FGUI_CHECK(authority.count() == 1 && authority.returns() == 1);
	const auto fresh = reserve(authority, 3);
	a.step(acknowledge, deny);
	a.step(shutdown, deny);
	reserve(authority, 0, 12);
	FGUI_CHECK(authority.count() == 2 && authority.returns() == 1 && !authority.inspect(12));
	fresh.custody(0, 0, 0, 8, 2);
	fresh.step(upload_failed_signal, failed);
	fresh.step(recover, accept, { 5 });
	fresh.step(poll, deny, { 5, recovery, 1, 1, 1, 1 });
	FGUI_CHECK(fresh.entry().m_ticket.m_generation == 3 && fresh.entry().m_covered == 0);
	fresh.step(poll, complete, { 5, recovery, 3, 1, 1, 1 });
	fresh.step(shutdown, accept);
	fresh.grant(host_complete, accept, { 1, 1, shutdown });
	fresh.step(detach, accept);
	fresh.step(dispose, accept);
	a.step(acknowledge, deny);
	reserve(authority, 0, 12);
	fresh.custody(1, 1, 0, 8, 2);
	FGUI_CHECK(authority.count() == 2 && authority.returns() == 1);
	FGUI_CHECK(b.entry().m_ticket.m_generation == 2 && b.entry().m_prefix == 1 && b.entry().m_covered == 0);
	b.custody(1, 0, 0, 8, 2);
}

FGUI_TEST(retention_limits) {
	c_authority authority(UINT64_MAX - 1);
	const auto a = reserve(authority, UINT64_MAX, 10, 7, 5, 8, 2, UINT64_MAX - 2, UINT64_MAX - 2);
	reserve(authority, 0, 11);
	a.step(publish, accept);
	a.step(begin, accept);
	a.step(draw, accept);
	a.grant(present, accept, { 1, 1, 1 });
	a.step(upload, deny);
	a.step(shutdown, accept);
	a.step(recover_failed_signal, failed, { 5 });
	a.step(recover, deny, { 5 });
	const auto& e = a.entry();
	FGUI_CHECK(e.m_issued == 1 && e.m_reserved == UINT64_MAX - 1 && !e.m_staging && !e.m_destination);
	FGUI_CHECK(e.m_marker == UINT64_MAX - 1 && e.m_point == 0 && e.m_phase == frozen);
	FGUI_CHECK(authority.count() == 1);

	c_authority retry;
	const auto b = reserve(retry, 1);
	b.step(upload_failed_signal, failed);
	b.step(shutdown, accept);
	for (int i = 0; i < 3; ++i)
		b.step(recover_failed_signal, failed, { 5 });
	b.step(recover, deny, { 5 });
	FGUI_CHECK(b.entry().m_marker == 3 && b.entry().m_tries == 3 && b.entry().m_point == 0);
	FGUI_CHECK(b.entry().m_phase == frozen && b.entry().m_staging && b.entry().m_destination);
	b.custody(1, 0, 0, 8, 2);
}

FGUI_TEST(retention_destroy) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	a.step(publish, accept);
	a.step(begin, accept);
	a.grant(unload, accept, { 0, 1 });
	a.grant(handoff, deny, { 0, 1 });
	const auto& e = a.entry();
	FGUI_CHECK(e.m_requested && !e.m_destroy && e.m_cursor == 0 && e.m_recording);
	a.step(upload_failed_signal, failed);
	a.grant(free_slot, deny, { 0, 1 });
	a.grant(handoff, accept, { 0, 1 });
	a.grant(handoff, deny, { 0, 1 });
	a.grant(free_slot, deny, { 0, 1 });
	a.step(replace, deny);
	FGUI_CHECK(!e.m_requested && e.m_destroy && e.m_cursor == 1 && !e.m_free && e.m_credits == 0);
	FGUI_CHECK(!e.m_recording && e.m_discards == 1 && e.m_issued == 1 && e.m_staging && e.m_destination);
	a.step(recover, accept, { 5 });
	a.step(poll, complete, { 5, recovery, 1, 1, 1, 1 });
	a.grant(free_slot, accept, { 0, 1 });
	a.grant(free_slot, deny, { 0, 1 });
	a.step(replace, deny);
	FGUI_CHECK(e.m_credits == 1 && e.m_free && !e.m_destroy);
	a.step(release, accept);
	a.grant(host_complete, accept, { 1, 1, resize });
	a.grant(resize, accept, { 1, 1, resize });
	a.step(recreate, accept);
	a.step(replace, accept);
	a.grant(unload, deny, { 0, 1 });
	a.grant(unload, accept, { 0, 2 });
	a.grant(handoff, deny, { 0, 1 });
	FGUI_CHECK(e.m_requested && e.m_texture == 2 && e.m_cursor == 1 && !e.m_free);
	a.grant(handoff, accept, { 0, 2 });
	a.step(shutdown, accept);
	a.step(recover, accept, { 5 });
	a.step(poll, complete, { 5, recovery, 1, 1, 2, 2 });
	a.grant(free_slot, deny, { 0, 1 });
	FGUI_CHECK(e.m_destroy && e.m_credits == 1 && e.m_cursor == 2 && !e.m_free);
	a.grant(free_slot, accept, { 0, 2 });
	FGUI_CHECK(e.m_credits == 2 && !e.m_destroy && e.m_free);
}

FGUI_TEST(retention_unpublished) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	a.step(upload_failed_signal, failed);
	a.step(recover, accept, { 5 });
	a.step(poll, complete, { 5, recovery, 1, 1, 1, 1 });
	a.step(release, deny);
	a.grant(host_complete, deny, { 1, 1, resize });
	a.grant(resize, deny, { 1, 1, resize });
	a.step(recreate, deny);
	a.step(publish, deny);
	a.step(begin, deny);
	a.step(draw, deny);
	const auto& e = a.entry();
	FGUI_CHECK(e.m_phase == cleared && e.m_issued == 1 && e.m_staging && e.m_destination && !e.m_host);
	a.custody(0, 0, 0, 8, 2);
	a.step(shutdown, accept);
	a.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(detach, accept);
	a.step(dispose, accept);
	a.step(acknowledge, accept);
	a.custody(1, 1, 1, 0, 0);
}

namespace {
	void covered_draw(const s_script& a) {
		a.step(publish, accept);
		a.step(begin, accept);
		a.step(draw_failed_signal, failed);
		a.step(recover, accept, { 5 });
		a.step(poll, complete, { 5, recovery, 1, 1, 1, 1 });
	}

	void check_revoked(const s_script& a) {
		const auto& e = a.entry();
		FGUI_CHECK(e.m_phase == frozen && !e.m_host && !e.m_detached && !e.m_present);
		FGUI_CHECK(e.m_marker == 1 && !e.m_point && e.m_issued == 1 && e.m_epoch == 1);
		a.step(begin, deny);
		a.step(release, deny);
		a.step(recover, accept, { 5 });
		a.step(poll, deny, { 5, recovery, 1, 1, 1, 1 });
		a.step(poll, pending, { 5, recovery, 1, 1, 2, 1 });
		a.step(poll, complete, { 5, recovery, 1, 1, 2, 2 });
		FGUI_CHECK(e.m_phase == cleared && !e.m_host && !e.m_detached && e.m_point == 2);
	}
}

FGUI_TEST(retention_revoke_cleared) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	covered_draw(a);
	a.step(suspect, failed, { 5, recovery, 1, 1, 1, 1, inconclusive });
	a.step(release, deny);
	check_revoked(a);
	a.step(release, accept);
}

FGUI_TEST(retention_revoke_release) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	covered_draw(a);
	a.step(release, accept);
	a.grant(host_complete, accept, { 1, 1, resize });
	a.step(suspect, failed, { 5, recovery, 1, 1, 1, 1, inconclusive });
	a.grant(resize, deny, { 1, 1, resize });
	check_revoked(a);
	a.step(release, accept);
	a.grant(host_complete, deny, { 1, 1, resize });
	a.grant(host_complete, deny, { 1, 2, shutdown });
	a.grant(host_complete, accept, { 1, 2, resize });
	a.grant(resize, deny, { 1, 1, resize });
	a.grant(resize, deny, { 1, 2, shutdown });
	a.grant(resize, accept, { 1, 2, resize });
	a.step(recreate, accept);
	FGUI_CHECK(a.entry().m_epoch == 2 && !a.entry().m_host && a.entry().m_phase == active);
}

FGUI_TEST(retention_revoke_resize) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	covered_draw(a);
	a.step(release, accept);
	a.grant(host_complete, accept, { 1, 1, resize });
	a.grant(resize, accept, { 1, 1, resize });
	a.step(suspect, failed, { 5, recovery, 1, 1, 1, 1, inconclusive });
	a.step(recreate, deny);
	check_revoked(a);
	a.step(recreate, deny);
	a.grant(resize, deny, { 1, 1, resize });
}

FGUI_TEST(retention_revoke_detach) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	covered_draw(a);
	a.step(shutdown, accept);
	a.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(detach, accept);
	a.step(suspect, failed, { 5, recovery, 1, 1, 1, 1, inconclusive });
	a.step(dispose, deny);
	a.step(detach, deny);
	check_revoked(a);
	a.grant(host_complete, deny, { 1, 1, shutdown });
	a.grant(host_complete, accept, { 1, 2, shutdown });
	a.step(dispose, deny);
	a.custody(1, 0, 0, 8, 2);
	a.step(detach, accept);
	a.step(dispose, accept);
	a.step(acknowledge, accept);
	a.custody(1, 1, 1, 0, 0);
}

FGUI_TEST(retention_host_replay) {
	for (bool consumed_resize : { true, false }) {
		c_authority authority;
		const auto a = reserve(authority, 1);
		covered_draw(a);
		a.step(release, accept);
		a.grant(host_complete, accept, { 1, 1, resize });
		if (consumed_resize)
			a.grant(resize, accept, { 1, 1, resize });
		a.step(shutdown, accept);
		a.grant(host_complete, deny, { 1, 1, resize });
		a.grant(host_complete, deny, { 1, 2, resize });
		a.grant(host_complete, deny, { 1, 1, shutdown });
		a.grant(host_complete, deny, { 1 });
		a.step(detach, accept);
		a.step(dispose, deny);
		a.step(acknowledge, deny);
		FGUI_CHECK(!a.entry().m_host && a.entry().m_epoch == 1 && authority.returns() == 0);
		a.custody(1, 0, 0, 8, 2);
		a.grant(host_complete, accept, { 1, 2, shutdown });
		a.grant(host_complete, deny, { 1, 2, shutdown });
		a.step(dispose, accept);
		a.step(acknowledge, accept);
		FGUI_CHECK(authority.count() == 0 && authority.returns() == 1);
	}

	c_authority authority;
	const auto a = reserve(authority, 1);
	a.step(upload_failed_signal, failed);
	a.step(shutdown, accept);
	a.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(recover_failed_signal, failed, { 5 });
	a.grant(host_complete, deny, { 1, 1, shutdown });
	FGUI_CHECK(!a.entry().m_host && a.entry().m_phase == frozen && a.entry().m_tries == 1);
	a.step(recover, accept, { 5 });
	a.grant(host_complete, accept, { 1, 2, shutdown });
	a.step(poll, failed, { 5, recovery, 1, 1, 2, UINT64_MAX });
	a.grant(host_complete, deny, { 1, 2, shutdown });
	FGUI_CHECK(!a.entry().m_host && a.entry().m_phase == recovering && a.entry().m_tries == 2);
	a.step(poll, complete, { 5, recovery, 1, 1, 2, 2 });
	a.grant(host_complete, accept, { 1, 3, shutdown });
}

FGUI_TEST(retention_device_loss) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	const auto b = reserve(authority, 2, 11, 8, 6);
	a.step(upload_failed_signal, failed);
	b.step(publish, accept);
	a.step(recover, accept, { 5 });
	a.step(poll, terminal, { 5, recovery, 1, 1, 1, UINT64_MAX, confirmed_loss });
	b.step(begin, deny);
	b.step(draw, deny);
	b.step(upload, deny);
	b.step(recover, deny, { 6 });
	FGUI_CHECK(b.entry().m_terminal && b.entry().m_phase == lost && !b.entry().m_issued && !b.entry().m_marker);
	b.step(shutdown, accept);
	b.grant(host_complete, accept, { 1, 1, shutdown });
	b.step(detach, accept);
	b.step(dispose, accept);
	b.step(acknowledge, accept);
	reserve(authority, 0, 11, 8, 6);
	const auto other = reserve(authority, 3, 11, 8, 7);
	other.step(publish, accept);
	other.step(begin, accept);
	other.step(draw, accept);
	FGUI_CHECK(!other.entry().m_terminal && other.entry().m_issued == 1 && other.entry().m_present);
	FGUI_CHECK(a.entry().m_terminal && a.entry().m_staging && a.entry().m_destination);
}

FGUI_TEST(retention_device_reservation) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	a.step(suspect, terminal, { 5, slot, 1, 0, 0, UINT64_MAX, confirmed_loss });
	a.step(shutdown, accept);
	a.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(detach, accept);
	a.step(dispose, accept);
	a.step(acknowledge, accept);
	reserve(authority, 0, 10, 7, 6);
	reserve(authority, 0, 10, 7, 5);
	reserve(authority, 0, 10, 7, 99);
	FGUI_CHECK(authority.count() == 0 && authority.returns() == 1);
	const auto fresh = reserve(authority, 2, 10, 7, 7);
	fresh.step(publish, accept);
	fresh.step(begin, accept);
	fresh.step(draw, accept);
}

FGUI_TEST(retention_device_events) {
	c_authority authority;
	const auto a = reserve(authority, 1);
	const auto b = reserve(authority, 2, 11, 8, 6);
	b.step(upload, accept);
	b.step(arm, accept);
	b.step(wait_failed, failed);
	b.step(shutdown, accept);
	b.grant(host_complete, accept, { 1, 1, shutdown });
	a.step(upload, accept);
	a.step(arm, accept);
	a.step(wake, terminal, { 5, copy, 1, 1, 1, UINT64_MAX, confirmed_loss });
	b.step(recover, deny, { 6 });
	b.step(wake, deny, { 6, copy, 2, 1, 1, UINT64_MAX, confirmed_loss });
	b.grant(host_complete, deny, { 1, 1, shutdown });
	b.grant(host_complete, accept, { 1, 2, shutdown });
	b.step(detach, accept);
	b.step(dispose, deny);
	FGUI_CHECK(b.entry().m_phase == lost && b.entry().m_event == ambiguous && b.entry().m_deliveries == 0);
	FGUI_CHECK(b.entry().m_staging && b.entry().m_destination && b.entry().m_marker == 0);
	b.custody(1, 0, 0, 8, 2);
}

FGUI_TEST(retention_device_scope) {
	for (auto queue : { 6u, 7u }) {
		c_authority authority;
		const auto a = reserve(authority, 1);
		const auto b = reserve(authority, 2, 11, 8, queue);
		b.step(publish, accept);
		b.step(begin, accept);
		a.step(suspect, terminal, { 5, slot, 1, 0, 0, UINT64_MAX, confirmed_loss });
		if (queue == 6) {
			b.step(draw, deny);
			FGUI_CHECK(b.entry().m_terminal && b.entry().m_discards == 1 && !b.entry().m_issued);
		} else {
			b.step(draw, accept);
			FGUI_CHECK(!b.entry().m_terminal && b.entry().m_discards == 0 && b.entry().m_present);
		}
	}

	c_authority authority;
	const auto a = reserve(authority, 1);
	const auto b = reserve(authority, 2, 11, 8, 6);
	b.step(shutdown, accept);
	b.grant(host_complete, accept, { 1, 1, shutdown });
	b.step(detach, accept);
	b.step(dispose, accept);
	a.step(suspect, failed, { 7, slot, 1, 0, 0, UINT64_MAX, confirmed_loss });
	a.step(suspect, failed, { 5, slot, 2, 0, 0, UINT64_MAX, confirmed_loss });
	FGUI_CHECK(!a.entry().m_terminal && a.entry().m_phase == frozen);
	a.step(suspect, terminal, { 5, slot, 1, 0, 0, UINT64_MAX, confirmed_loss });
	FGUI_CHECK(b.entry().m_phase == disposed && !b.entry().m_terminal && b.entry().m_detached);
	b.step(dispose, deny);
	b.step(acknowledge, accept);
	b.custody(1, 1, 1, 0, 0);
}
