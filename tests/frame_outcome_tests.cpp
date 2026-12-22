#include "test.h"
#include <initializer_list>

namespace {
	// synthetic oracle for a single resource, not a simulation of either native queue
	enum outcome { idle, ready, skipped, abandoned, submitted, completion_unknown, reclaimable, lost };
	enum event {
		begin_ready, begin_skipped, close_skipped, discard, repeat_begin, pre_execute_failure,
		execute, signal_failed, wait_failed, covering_completion, confirmed_removal,
		present_ok, present_failed, release_requested, resize_requested, shutdown_requested,
		next_recording, submit_upload, older_completed, upload_completed, recycle
	};
	enum pin { recording = 1, in_flight = 2, older = 4, upload = 8 };

	struct s_model {
		outcome m_outcome = idle;
		bool m_executed = false;
		unsigned m_pins = 0;

		bool reusable() const {
			return !m_pins && (m_outcome == idle || m_outcome == abandoned || m_outcome == reclaimable);
		}

		bool apply(event action) {
			if (m_outcome == lost)
				return false;
			const bool pending = m_outcome == submitted || m_outcome == completion_unknown;
			switch (action) {
			case begin_ready:
			case begin_skipped:
				if (m_outcome != idle)
					return false;
				m_outcome = action == begin_ready ? ready : skipped;
				if (m_outcome == ready)
					m_pins |= recording;
				break;
			case close_skipped:
				if (m_outcome != skipped)
					return false;
				m_outcome = idle;
				break;
			case discard:
			case repeat_begin:
			case pre_execute_failure:
				if (m_outcome != ready)
					return false;
				m_outcome = abandoned;
				m_pins &= ~recording;
				break;
			case execute:
				if (m_outcome != ready)
					return false;
				m_executed = true;
				m_outcome = submitted;
				m_pins = (m_pins & ~recording) | in_flight;
				break;
			case signal_failed:
			case wait_failed:
				if (!pending)
					return false;
				m_outcome = completion_unknown;
				break;
			case covering_completion:
				if (!pending)
					return false;
				m_outcome = reclaimable;
				m_pins &= ~in_flight;
				break;
			case confirmed_removal:
				// terminal teardown is not a successful fence or permission to reuse
				m_outcome = lost;
				m_pins &= ~recording;
				break;
			case present_ok:
			case present_failed:
			case release_requested:
			case resize_requested:
			case shutdown_requested:
				return pending;
			case next_recording:
				// a different frame slot references the same resource
				if (m_outcome != submitted || (m_pins & older))
					return false;
				m_pins = (m_pins & ~in_flight) | older | recording;
				m_outcome = ready;
				m_executed = false;
				break;
			case submit_upload:
				if (m_outcome != ready || (m_pins & upload))
					return false;
				m_pins |= upload;
				break;
			case older_completed:
			case upload_completed: {
				const auto completed = action == older_completed ? older : upload;
				if (!(m_pins & completed))
					return false;
				m_pins &= ~completed;
				break;
			}
			case recycle:
				if (!reusable())
					return false;
				*this = {};
				break;
			}
			return true;
		}
	};

	struct s_step {
		event m_event;
		bool m_accepted;
		outcome m_outcome;
		bool m_executed;
		bool m_reusable;
		unsigned m_pins;
	};

	void trace(std::initializer_list<s_step> steps) {
		s_model model;
		for (const auto& step : steps) {
			FGUI_CHECK(model.apply(step.m_event) == step.m_accepted);
			FGUI_CHECK(model.m_outcome == step.m_outcome);
			FGUI_CHECK(model.m_executed == step.m_executed);
			FGUI_CHECK(model.reusable() == step.m_reusable);
			FGUI_CHECK(model.m_pins == step.m_pins);
		}
	}
}

FGUI_TEST(frame_outcomes) {
	trace({
		{ execute, false, idle, false, true, 0 },
		{ begin_skipped, true, skipped, false, false, 0 },
		{ execute, false, skipped, false, false, 0 },
		{ close_skipped, true, idle, false, true, 0 },
		{ begin_ready, true, ready, false, false, recording },
		{ signal_failed, false, ready, false, false, recording },
		{ recycle, false, ready, false, false, recording },
		{ execute, true, submitted, true, false, in_flight },
		{ execute, false, submitted, true, false, in_flight },
		{ discard, false, submitted, true, false, in_flight },
		{ repeat_begin, false, submitted, true, false, in_flight },
		{ recycle, false, submitted, true, false, in_flight },
		{ covering_completion, true, reclaimable, true, true, 0 },
		{ discard, false, reclaimable, true, true, 0 },
		{ recycle, true, idle, false, true, 0 }
	});

	for (const auto failure : { signal_failed, wait_failed }) {
		trace({
			{ begin_ready, true, ready, false, false, recording },
			{ execute, true, submitted, true, false, in_flight },
			{ present_ok, true, submitted, true, false, in_flight },
			{ present_failed, true, submitted, true, false, in_flight },
			{ release_requested, true, submitted, true, false, in_flight },
			{ resize_requested, true, submitted, true, false, in_flight },
			{ shutdown_requested, true, submitted, true, false, in_flight },
			{ failure, true, completion_unknown, true, false, in_flight },
			{ discard, false, completion_unknown, true, false, in_flight },
			{ execute, false, completion_unknown, true, false, in_flight },
			{ present_ok, true, completion_unknown, true, false, in_flight },
			{ present_failed, true, completion_unknown, true, false, in_flight },
			{ release_requested, true, completion_unknown, true, false, in_flight },
			{ resize_requested, true, completion_unknown, true, false, in_flight },
			{ shutdown_requested, true, completion_unknown, true, false, in_flight },
			{ recycle, false, completion_unknown, true, false, in_flight },
			{ covering_completion, true, reclaimable, true, true, 0 }
		});
	}

	for (const auto cancel : { discard, repeat_begin, pre_execute_failure }) {
		trace({
			{ begin_ready, true, ready, false, false, recording },
			{ cancel, true, abandoned, false, true, 0 },
			{ execute, false, abandoned, false, true, 0 },
			{ recycle, true, idle, false, true, 0 },
			{ begin_ready, true, ready, false, false, recording },
			{ execute, true, submitted, true, false, in_flight },
			{ next_recording, true, ready, false, false, older | recording },
			{ submit_upload, true, ready, false, false, older | recording | upload },
			{ cancel, true, abandoned, false, false, older | upload },
			{ recycle, false, abandoned, false, false, older | upload },
			{ older_completed, true, abandoned, false, false, upload },
			{ recycle, false, abandoned, false, false, upload },
			{ upload_completed, true, abandoned, false, true, 0 }
		});
	}

	trace({
		{ begin_ready, true, ready, false, false, recording },
		{ execute, true, submitted, true, false, in_flight },
		{ next_recording, true, ready, false, false, older | recording },
		{ execute, true, submitted, true, false, older | in_flight },
		{ signal_failed, true, completion_unknown, true, false, older | in_flight },
		{ older_completed, true, completion_unknown, true, false, in_flight },
		{ confirmed_removal, true, lost, true, false, in_flight },
		{ covering_completion, false, lost, true, false, in_flight },
		{ recycle, false, lost, true, false, in_flight },
		{ begin_ready, false, lost, true, false, in_flight }
	});
}
