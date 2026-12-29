struct s_case : c_context {
	bool recreate() { return recreate_swapchain_buffers(*this); }
	void release() {
		release_swapchain_buffers(*this);
		check(!dx.targets_ready && !resources && seen.m_signals == 1 && seen.m_proofs == 1 && dx.m_committed_issue == 7, "release");
	}
	bool frame(UINT64 now) {
		seen.m_now = now;
		auto binds = seen.m_binds;
		renderer.begin_frame();
		bool drew = dx.recording != nullptr;
		check(!window.needs_resize() && !dx.m_window_resized && (!renderer.m_skip_frame || !drew), "consumption");
		check(seen.m_binds == binds + drew, "bind-count");
		if (drew) {
			check(dx.targets_ready && dx.frame_index == 1 && dx.back_buffers.size() == 2 && dx.frame_target.Get() == dx.back_buffers[1].Get() &&
				dx.frame_target && dx.frame_target->m_generation == seen.m_generation && dx.frame_target->m_view == seen.m_bound &&
				seen.m_bound == dx.rtv_heap->base + 32 && dx.frame_result().m_recording == frame_recording::recording, "binding");
		}
		renderer.abandon_frame();
		check(!dx.recording && !dx.frame_target && !renderer.m_frame_open && !dx.frame_result().m_issued &&
			(!drew || dx.frame_result().m_recording == frame_recording::discarded), "abandon");
		return drew;
	}
	bool cached(s_input size) const { return window.width == size.w && window.height == size.h; }
	bool held(s_input size) const {
		if (dx.stopped() || !dx.targets_ready || resources != 2 || dx.back_buffers.size() != 2 || !dx.rtv_heap || heaps != 1) return false;
		for (UINT i = 0; i < 2; ++i) {
			const auto* buffer = dx.back_buffers[i].Get();
			if (!buffer || buffer->slot != i || buffer->m_generation != seen.m_generation || buffer->m_view != dx.rtv_heap->base + 32 * i) return false;
		}
		return chain.desc.Width == size.w && chain.desc.Height == size.h &&
			dx.width == size.w && dx.height == size.h && dx.target_desc.Width == size.w && dx.target_desc.Height == size.h &&
			dx.m_bytes == fixed_bytes + size.bytes() && dx.m_target_bytes == size.bytes() && dx.m_descriptor_bytes == descriptors;
	}
	UINT64 left() const { return dx.m_resize_retry.left(seen.m_now); }
	void refused_empty(bool pending_size = true) {
		release();
		if (pending_size) message(window, a);
		else {
			seen.m_client = a;
			window.set_size(a.w, a.h);
		}
		seen.m_fail_get = 1;
		seen.m_pressure = 1;
		check(!recreate() && dx.m_rejections == 1 && dx.m_last_rejection == capacity_limit::retained_bytes && left() == 50, "refusal");
		check(!dx.targets_ready && !dx.width && !dx.height && resources == 0 && seen.m_gets == 1 && !seen.m_writes && !seen.m_resizes, "missing");
		seen.m_pressure = 0;
	}
	void refused() {
		refused_empty();
		check(seen.m_signals == 1, "extra-flush");
		check(!frame(10) && renderer.m_skip_frame && seen.m_gets == 1 && left() == 40, "same-latch");
		check(!frame(49) && seen.m_gets == 1 && left() == 1, "early-reacquire");
		check(frame(50) && seen.m_admits == 1 && held(old), "readmission");
		check(frame(2050) && seen.m_gets == 3 && seen.m_writes == 2 && !seen.m_heaps && !seen.m_resizes && seen.m_signals == 1 &&
			!dx.resize_failing() && !seen.m_fits && cached(a) && dx.m_rejections == 1, "fallback");
	}
	void latch_only() {
		refused_empty();
		check(!frame(10) && renderer.m_skip_frame && seen.m_gets == 1 && left() == 40, "same-latch");
	}
	void deadline_only() {
		refused_empty(false);
		check(!window.needs_resize() && !frame(49) && seen.m_gets == 1 && left() == 1, "early-reacquire");
		check(frame(50) && seen.m_admits == 1 && held(old) && !seen.m_resizes && !dx.resize_failing(), "readmission");
	}
	bool admitted_a(unsigned count) const {
		return seen.m_admits == count && seen.m_ask == a.bytes() - old.bytes() && seen.m_at_admit == fixed_bytes + old.bytes() && !dx.m_rejections;
	}
	bool replaced(UINT64 retired) const {
		return seen.m_active_at_heap && seen.m_heap_total == fixed_bytes + old.bytes() + overlap && seen.m_heap_descriptors == descriptors + overlap &&
			seen.m_retired == retired && seen.m_retire_total == seen.m_heap_total && seen.m_retire_descriptors == seen.m_heap_descriptors &&
			seen.m_resize_total == fixed_bytes + a.bytes() && seen.m_resize_descriptors == descriptors && dx.m_peak_bytes == seen.m_resize_total;
	}
	void failed_growth() {
		dx.m_peak_bytes = prior_peak;
		message(window, a);
		seen.m_fail_get = 2;
		check(!frame(0) && renderer.m_skip_frame && cached(a) && left() == 50 && !dx.stopped(), "growth-skip");
		check(admitted_a(1) && seen.m_signals == 1 && seen.m_resizes == 1 && seen.m_generation == 1 && chain.desc.Width == a.w &&
			chain.desc.Height == a.h && seen.m_gets == 2 && !resources && dx.back_buffers.empty() && !dx.targets_ready &&
			!dx.width && !dx.height && dx.target_desc.Width == old.w && dx.target_desc.Height == old.h, "growth-late");
		check(dx.m_target_bytes == a.bytes() && dx.m_bytes == fixed_bytes + a.bytes() && dx.m_descriptor_bytes == descriptors &&
			seen.m_acquired_total == dx.m_bytes && seen.m_acquired_descriptors == descriptors, "growth-retained");
	}
	void growth_late() {
		failed_growth();
		check(!seen.m_writes && !seen.m_premature, "growth-prefix");
		check(seen.order("asphxrd01") && seen.m_heaps == 1 && heaps == 1 && dx.rtv_heap->base == 8192 && replaced(4096), "inactive-heap");
		seen.m_pressure = 1;
		check(!frame(49) && left() == 1 && seen.order("asphxrd01") && !resources && !dx.targets_ready, "early-growth");
		check(frame(50) && held(a) && seen.m_generation == 2 && seen.m_resizes == 2 && seen.m_gets == 4 && seen.m_writes == 2 &&
			!seen.m_premature && !dx.resize_failing() && seen.m_fits == 1, "growth-retry");
		check(admitted_a(1) && seen.m_heaps == 1 && seen.m_bound == 8192 + 32 && seen.order("asphxrd01sprd01vvbc"), "retry-replacement");
	}
	void refuse_changed(s_input next, capacity_limit limit) {
		failed_growth();
		message(window, next);
		if (limit == capacity_limit::context_bytes)
			dx.m_limit = fixed_bytes + next.bytes() - 1;
		else
			seen.m_pressure = retained_limit; // synthetic retained pressure, not a second live context
		check(!frame(10) && renderer.m_skip_frame && cached(next) && dx.m_rejections == 1 && dx.m_last_rejection == limit, "growth-refusal");
		check(seen.m_admits == 2 && seen.m_ask == next.bytes() - a.bytes() && seen.m_at_admit == fixed_bytes + a.bytes(), "refusal-delta");
		check(seen.m_signals == 1, "refusal-flush");
		check(held(a) && seen.m_generation == 1 && seen.m_heaps == 1 && dx.rtv_heap->base == 8192 && replaced(4096) &&
			seen.order("asphxrd01ad01vv") && !seen.m_premature && !dx.resize_failing() && !seen.m_fits, "refusal-reacquire");
		seen.m_pressure = 0;
		check(frame(11) && frame(50) && frame(2050) && held(a) && cached(next) && seen.m_bound == 8192 + 32 && !dx.resize_failing() &&
			dx.m_rejections == 1 && !seen.m_fits && seen.order("asphxrd01ad01vvbcbcbc"), "growth-rebind");
	}
	void growth_refused() { refuse_changed(c, capacity_limit::retained_bytes); }
#ifdef FGUI_RESIZE_CANDIDATE
	void growth_context() { refuse_changed(wide, capacity_limit::context_bytes); }
#endif
	void pending() {
		release();
		message(window, a);
		seen.m_pressure = 1;
		check(recreate() && held(old) && !dx.resize_failing(), "usable");
		seen.m_pressure = 0;
		check(!frame(10) && renderer.m_skip_frame && seen.m_admits == 1 && seen.m_gets == 2 && !seen.m_resizes, "pending-repeat");
		check(frame(50) && held(old) && cached(a) && seen.m_signals == 1, "pending-cache");
		check(recreate() && held(a) && seen.m_admits == 2, "explicit-reset");
	}
	bool normalized() const {
		return seen.m_raw_calls == 1 && !seen.m_raw.w && !seen.m_raw.h && seen.m_client_reads == 1 &&
			seen.m_ask == a.bytes() - old.bytes() && seen.m_at_admit == fixed_bytes + old.bytes();
	}
	void held_refusal() {
		message(window, a);
		check(window.needs_resize() && cached(a) && held(old), "held-message");
		window.resize_complete();
		seen.m_pressure = retained_limit;
		check(recreate() && held(old) && !dx.resize_failing(), "held-return");
		check(normalized() && seen.order("a") && dx.m_rejections == 1 && dx.m_last_rejection == capacity_limit::retained_bytes,
			"held-admission");
		check(cached(a) && !window.needs_resize(), "refused-cache");
		seen.m_pressure = 0;
		check(frame(49) && frame(50) && frame(2000) && held(old) && seen.m_bound == 4096 + 32 && seen.order("abcbcbc") &&
			cached(a) && !dx.resize_failing() && dx.m_rejections == 1 && !seen.m_fits, "held-retry");
	}
#ifdef FGUI_RESIZE_CANDIDATE
	void changed() {
		refused_empty();
		message(window, c);
		check(!frame(10) && renderer.m_skip_frame && held(c) && seen.m_admits == 2 && !dx.resize_failing(), "new-size");
		check(frame(49) && seen.m_resizes == 1 && dx.m_peak_bytes == dx.m_limit && !seen.m_premature, "exact-fit");
	}
#endif
	void stale() {
		seen.m_client = a;
		seen.m_fail_resize = true;
		check(recreate() && held(old) && cached(old) && !window.needs_resize() && left() == 50, "stretched");
		check(frame(49) && seen.m_resizes == 1 && left() == 1, "early-stale");
		check(frame(50) && seen.m_resizes == 2 && held(a) && !dx.resize_failing() && seen.m_fits == 1, "request-key");
	}
	void nested() {
		seen.m_client = a;
		seen.m_nested = true;
		check(recreate() && held(a) && !dx.resize_failing(), "nested-return");
		check(cached(b) && window.needs_resize(), "nested-cache");
		check(!frame(1) && renderer.m_skip_frame && held(b) && seen.m_resizes == 2 && seen.m_writes == 4, "nested-skip");
		check(frame(2) && held(b) && seen.m_resizes == 2 && !seen.m_premature, "nested-bind");
	}
	void normal() {
		seen.m_client = a;
		check(recreate() && held(a) && cached(a) && !window.needs_resize() && !dx.resize_failing() && frame(1), "refresh");
	}
	void late() {
		message(window, b);
		seen.m_fail_get = 2;
		check(!frame(0) && renderer.m_skip_frame && seen.m_gets == 2 && seen.m_resizes == 1 && left() == 50, "late-injection");
		check(!seen.m_writes && !seen.m_premature, "prefix-write");
		check(!resources && !dx.targets_ready && !dx.width && !dx.height && dx.m_bytes == fixed_bytes + b.bytes() &&
			dx.m_target_bytes == b.bytes() && dx.target_desc.Width == old.w, "failed-stage");
		check(!frame(49) && seen.m_gets == 2 && left() == 1, "early-stage");
		check(frame(50) && held(b) && seen.m_gets == 4 && seen.m_writes == 2 && !seen.m_premature && !seen.m_heaps && !seen.m_admits, "retry-stage");
	}
	void rollback_retry(UINT64 heap, const char* early, const char* due) {
		check(cached(old) && !window.needs_resize() && left() == 50 && !seen.m_generation && !seen.m_fits, "rollback-timer");
		check(frame(49) && held(old) && seen.m_bound == heap + 32 && left() == 1 && seen.order(early), "rollback-usable");
		check(frame(50) && held(a) && seen.m_generation == 1 && admitted_a(2) && !dx.resize_failing() && seen.m_fits == 1, "rollback-retry");
		check(seen.m_heaps == 2 && seen.m_bound == 12288 + 32 && replaced(heap) && !seen.m_premature && seen.order(due), "retry-fresh-heap");
	}
#ifdef FGUI_RESIZE_CANDIDATE
	void heap_failure() {
		dx.m_peak_bytes = prior_peak;
		seen.m_client = a;
		seen.m_fail_heap = true;
		check(recreate() && normalized() && admitted_a(1) && seen.order("asph") && !seen.m_fail_heap && seen.m_active_at_heap &&
			seen.m_heap_total == fixed_bytes + old.bytes() + overlap && seen.m_heap_descriptors == descriptors + overlap, "heap-injection");
		check(dx.m_descriptor_bytes == descriptors, "subtotal-rollback");
		check(held(old) && dx.rtv_heap->base == 4096 && dx.m_peak_bytes == prior_peak, "heap-rollback");
		rollback_retry(4096, "asphbc", "asphbcasphxrd01vvbc");
	}
#endif
	void resize_failure() {
		dx.m_peak_bytes = prior_peak;
		seen.m_client = a;
		seen.m_fail_resize = true;
		check(recreate() && normalized() && admitted_a(1) && seen.m_resizes == 1 && !seen.m_fail_resize && seen.m_resize.w == a.w &&
			seen.m_resize.h == a.h && seen.m_resize_total == fixed_bytes + a.bytes() && seen.m_resize_descriptors == descriptors &&
			dx.m_peak_bytes == fixed_bytes + a.bytes(), "resize-injection");
		check(!seen.m_generation && seen.m_acquired_total == fixed_bytes + old.bytes() && seen.m_acquired_descriptors == descriptors &&
			held(old) && seen.m_gets == 2 && seen.m_writes == 2, "delta-rollback");
		check(!seen.m_premature, "fallback-prefix");
		check(seen.order("asphxrd01vv") && replaced(4096) && dx.rtv_heap->base == 8192, "retained-heap");
		rollback_retry(8192, "asphxrd01vvbc", "asphxrd01vvbcasphxrd01vvbc");
	}
	void backoff() {
		message(window, b);
		UINT64 now = 0;
		for (UINT delay : {50, 100, 200, 400, 800, 1000, 1000}) {
			seen.m_fail_get = seen.m_gets + 1;
			check(!frame(now) && left() == delay && seen.m_fail_get == seen.m_gets, "delay");
			now += delay;
			check(!frame(now - 1) && left() == 1 && seen.m_gets == seen.m_fail_get, "early-backoff");
		}
		check(frame(now) && held(b) && !dx.resize_failing(), "settled");
		seen.m_fail_get = seen.m_gets + 1;
		renderer.create_resources();
		check(left() == 50, "backoff-reset");
	}
#ifdef FGUI_RESIZE_CANDIDATE
	void capped_fallback() {
		refused_empty();
		check(!frame(10) && renderer.m_skip_frame && seen.m_gets == 1 && left() == 40, "consume-a");
		UINT64 due = 50;
		for (UINT delay : {100, 200, 400, 800, 1000, 1000}) {
			const auto prior = seen.m_gets;
			seen.m_fail_get = prior + 2;
			check(!frame(due - 1) && seen.m_gets == prior && left() == 1, "fallback-early");
			check(!frame(due) && seen.m_gets == prior + 2 && !seen.m_writes && !resources && !dx.targets_ready, "fallback-due");
			check(left() == delay, "fallback-cap");
			check(seen.m_admits == 1 && dx.m_rejections == 1 && seen.m_signals == 1 && !seen.m_resizes && !seen.m_heaps &&
				dx.m_bytes == fixed_bytes + old.bytes() && !dx.width && !dx.height, "fallback-work");
			due += delay;
		}
		// coalesced changed sizes leave a real latch for the same key.
		message(window, b);
		message(window, a);
		check(!frame(2560) && renderer.m_skip_frame && seen.m_gets == 13 && left() == 990, "same-capped");
	}
	void capped_success() {
		capped_fallback();
		check(!frame(3549) && seen.m_gets == 13 && left() == 1, "capped-early");
		check(frame(3550) && held(old) && !dx.resize_failing() && cached(a) && seen.m_gets == 15 && seen.m_writes == 2 &&
			!seen.m_premature && seen.m_signals == 1 && !seen.m_heaps && !seen.m_resizes && !seen.m_fits, "capped-return");
		check(frame(5550) && seen.m_admits == 1 && seen.m_gets == 15 && held(old), "capped-stop");
	}
	void change_key(s_input next) {
		capped_fallback();
		message(window, next);
		seen.m_fail_get = 15;
		check(!frame(2570) && renderer.m_skip_frame && seen.m_admits == 2 && seen.m_resizes == 1 && seen.m_heaps == 1 &&
			seen.m_gets == 15 && !resources && !seen.m_writes && dx.m_target_bytes == next.bytes(), "changed-capped");
		check(left() == 50, "changed-reset");
		seen.m_pressure = 1;
		check(!frame(2619) && left() == 1 && seen.m_gets == 15, "changed-early");
		check(frame(2620) && held(next) && cached(next) && !dx.resize_failing() && seen.m_fits == 1 && !seen.m_premature &&
			seen.m_admits == 2 && dx.m_rejections == 1 && seen.m_heaps == 1 && seen.m_gets == 17 && seen.m_writes == 2, "changed-retry");
		check(frame(3550) && held(next) && seen.m_gets == 17, "old-deadline");
	}
	void change_width() { change_key({1025, 768}); }
	void change_height() { change_key({1024, 769}); }
	void zero_threshold() {
		const s_input portrait{600, 800};
		seen.m_pressure = 1;
		dx.m_limit = dx.m_bytes;
		message(window, portrait);
		check(!frame(10) && renderer.m_skip_frame && !seen.m_admits && !dx.m_rejections && held(portrait), "zero-admission");
		check(frame(11) && !seen.m_heaps && seen.m_signals == 1 && seen.m_resizes == 1 && seen.m_gets == 2 && seen.m_writes == 2 &&
			!seen.m_premature && seen.m_bound == 4096 + 32 && dx.m_peak_bytes == dx.m_limit && !dx.resize_failing(), "zero-reuse");
	}
	void heap_boundary(UINT height, UINT64 delta, bool replace) {
		// sub-page growth on both sides of the RTV heap size requires packed allocations
		seen.m_packed = true;
		const s_input start{710, height}, end{709, height + 1};
		dx.m_limit = fixed_bytes + end.bytes();
		message(window, start);
		check(!frame(10) && held(start) && seen.m_heaps == 1 && seen.m_admits == 1 && end.bytes() - start.bytes() == delta, "boundary-setup");
		message(window, end);
		check(!frame(20) && renderer.m_skip_frame && held(end) && seen.m_admits == 2 && seen.m_resizes == 2 && !dx.m_rejections, "boundary-admit");
		check(seen.m_heaps == 1u + replace && heaps == 1, "boundary-heap");
		check(!replace || (seen.m_heap_total == dx.m_limit && seen.m_heap_descriptors == descriptors + overlap), "boundary-overlap");
		check(dx.m_peak_bytes == dx.m_limit && seen.m_resize_total == dx.m_limit && seen.m_resize_descriptors == descriptors &&
			seen.m_signals == 2 && !seen.m_premature && seen.m_writes == 4 && seen.m_gets == 4, "boundary-account");
		check(frame(21) && seen.m_bound == (replace ? 12288u : 8192u) + 32 && !dx.resize_failing(), "boundary-bind");
	}
	void below_heap() { heap_boundary(702, 56, false); }
	void equal_heap() { heap_boundary(701, 64, true); }
#endif
	void liability() {
		seen.m_client = b;
		seen.m_excess = seen.m_invalid_index = true;
		dx.m_limit = dx.m_bytes;
		check(!recreate() && seen.m_gets == 2 && !seen.m_writes && resources == 0 && dx.stopped() && !dx.resize_failing(), "excess-stop");
		check(dx.m_failure == context_failure::counter_exhausted && dx.m_error == E_UNEXPECTED && entry.pinned &&
			dx.m_bytes == fixed_bytes + c.bytes() && dx.m_peak_bytes == dx.m_bytes && dx.m_target_bytes == c.bytes(), "excess-charge");
		check(!frame(2000) && !recreate() && seen.m_resizes == 1 && !seen.m_admits && seen.m_signals == 1, "excess-gate");
	}
};
