#include "hosted_dx12_cases.h"
#include "unpaced.h"
#include <flashgui_dx11.h>
#include <thread>

// hosted d3d12: completion, uploads, shutdown, custody and device loss, docs/hosted_rendering_design.md 5, 6, 10 and 13.4. the test is
// the host, so it decides when the gpu runs what. c_dx12_ui compares every call with its model, the watch follows every object
namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using ui_state = c_dx12_ui::state;

	UINT64 code(HRESULT hr) { return UINT64(UINT(hr)); }

	// one frame with the background below and a copy of the target behind it, not submitted
	s_recording draw(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target, const std::function<void()>& paint) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		paint();
		ui.end();
		host.capture(recording, target);
		return recording;
	}

	void check_picture(c_dx12_host& host, const s_recording& recording, const pixels& expected, const char* label) {
		compare(label, host.read(recording), expected, 96, 64);
	}

	ULONG references(IUnknown* object) {
		const c_host_scope host;
		object->AddRef();
		return object->Release();
	}

	bool is_texture(void* const* a) { return static_cast<const D3D12_RESOURCE_DESC*>(a[3])->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER; }
}

// 5.2, literally: every state before, every report, and what is left
FGUI_DX12_TEST(hosted_states_dx12) {
	enum class before { recording, nothing, recorded, unknown, in_flight, passed, resolved, count };
	enum class report { point, no_point, completed, discarded, idle, count };
	using s = hosted_status;
	struct s_cell {
		s m_status;
		int m_left; // -1: free
	};
	constexpr int gone = -1, open = int(ui_state::recording), waiting = int(ui_state::recorded), sent = int(ui_state::submitted), vague = int(ui_state::unknown);
	const s_cell table[size_t(before::count)][size_t(report::count)] = {
		{ { s::frame_open, open }, { s::frame_open, open }, { s::frame_open, open }, { s::frame_open, open }, { s::frame_open, open } },
		{ { s::ok, gone }, { s::ok, gone }, { s::ok, gone }, { s::ok, gone }, { s::ok, gone } },
		{ { s::ok, sent }, { s::ok, vague }, { s::ok, gone }, { s::ok, gone }, { s::ok, gone } },
		{ { s::ok, sent }, { s::already_reported, vague }, { s::ok, gone }, { s::already_reported, vague }, { s::ok, gone } },
		{ { s::ok, sent }, { s::ok, vague }, { s::already_reported, sent }, { s::already_reported, sent }, { s::busy, sent } },
		{ { s::already_reported, gone }, { s::already_reported, gone }, { s::already_reported, gone }, { s::already_reported, gone }, { s::ok, gone } },
		{ { s::already_reported, gone }, { s::already_reported, gone }, { s::already_reported, gone }, { s::already_reported, gone }, { s::ok, gone } }
	};
	(void)waiting;
	c_dx12_host host;
	const auto target = host.make_target();
	for (size_t from = 0; from < size_t(before::count); ++from)
		for (size_t to = 0; to < size_t(report::count); ++to) {
			const auto was = before(from);
			const auto what = report(to);
			std::printf("state %zu report %zu\n", from, to);
			c_dx12_ui ui(host, 2);
			ui.start();
			const auto image = ui.image(red);
			auto recording = host.record();
			host.clear(recording, target, background);
			ui.begin(recording, target);
			UINT64 value = 0;
			bool executed = false;
			if (was != before::nothing)
				ui.draw(image, 0, 0, 96, 64);
			else
				ui.abandon();
			if (was != before::recording && was != before::nothing)
				ui.end();
			if (was == before::in_flight)
				host.hold();
			if (was != before::recording && (was >= before::unknown || what <= report::completed)) {
				value = host.submit(recording);
				executed = true;
				if (was != before::in_flight)
					host.wait(value);
			}
			if (was == before::unknown)
				ui.unknown(0);
			else if (was == before::in_flight)
				ui.submitted(0, value);
			else if (was == before::passed || was == before::resolved)
				ui.submitted(0, value);
			if (was == before::resolved)
				FGUI_CHECK(ui.idle() && ui.get_state(0) == ui_state::resolved);

			if (!executed && was != before::recording)
				host.close(recording); // before what it refers to goes

			// a second point is one that has not passed either
			const auto later = host.make_fence();
			s_hosted_result result;
			switch (what) {
			case report::point: result = ui.submitted(0, later.Get(), 5); break;
			case report::no_point: result = ui.unknown(0); break;
			case report::completed: result = ui.completed(0); break;
			case report::discarded: result = ui.discarded(0); break;
			default: result = ui.idle();
			}
			const auto& expected = table[from][to];
			const int left = ui.get_state(0) == ui_state::resolved ? gone : int(ui.get_state(0));
			FGUI_CHECK(returns(result, expected.m_status) && left == expected.m_left && !result.m_error);
			const auto info = get_hosted_info(ui.context());
			FGUI_CHECK(info.m_unknown == UINT(left == vague) && info.m_in_flight == UINT(left == sent) && !info.m_unreported);
			FGUI_CHECK(references(later.Get()) == (left == sent && what == report::point ? 3u : 1u)); // the model has one, and the library only while it matters

			if (was == before::recording) {
				ui.end();
				executed = true;
				value = host.submit(recording);
			}
			host.open();
			if (executed) {
				const c_host_scope scope;
				host.finish_work();
				later->Signal(5);
			}
			if (ui.get_state(0) == ui_state::unknown || ui.get_state(0) == ui_state::recorded)
				ui.completed(0);
			ui.idle();
			ui.shutdown();
			host.check();
		}
	finish(host);
}

// slots are free only after proof, whatever the demand. busy and unreported tell which kind of waiting helps
FGUI_DX12_TEST(hosted_slots_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	for (const UINT slots : { 1u, 2u, 3u, 16u }) {
		c_dx12_ui ui(host, slots);
		ui.start();
		const auto image = ui.image(red);
		const auto spare = host.record();
		std::vector<s_recording> recordings;
		std::vector<UINT64> gates, values;
		for (UINT i = 0; i < slots; ++i)
			recordings.push_back(draw(host, ui, target, [&] {
				ui.draw(image, int(i), 0, 40, 40);
				ui.quad(blue, int(i) * 5, 50, 4, 4);
			}));

		// nothing is reported, so waiting does not help. asking again and again changes nothing
		const auto frames = ui.context().get_input().get_frame();
		const auto created = watch.created();
		watch.reset_calls();
		for (int i = 0; i < 20; ++i) {
			FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::unreported);
			FGUI_CHECK(watch.debug_lines() == 1); // 5.2: written once per context
		}
		FGUI_CHECK(!watch.calls(native::resource, resource_map) && watch.created() == created && ui.context().get_input().get_frame() == frames);

		for (UINT i = 0; i < slots; ++i) {
			gates.push_back(host.hold());
			values.push_back(host.submit(recordings[i]));
		}
		// unknown ones are no reason to wait either
		for (UINT i = 0; i < slots; ++i)
			ui.unknown(i);
		FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::unreported);
		FGUI_CHECK(ui.shutdown().m_status == hosted_status::unreported);

		// reported from the back. one with a point is enough for busy
		for (UINT i = slots; i-- > 0;) {
			ui.submitted(i, values[i]);
			FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::busy);
			FGUI_CHECK(ui.shutdown().m_status == hosted_status::busy);
		}
		// each point frees its own slot and no other
		for (UINT i = 0; i < slots; ++i) {
			host.open(gates[i]);
			host.wait(values[i]);
			FGUI_CHECK(get_hosted_info(ui.context()).m_in_flight == slots); // as of the last call that looked
			auto recording = draw(host, ui, target, [&] { ui.draw(image, 50, int(i), 10, 10); });
			FGUI_CHECK(ui.begin(spare, target).m_status == (slots > 1 ? hosted_status::busy : hosted_status::unreported));
			host.close(recording);
			ui.discarded(ui.frame());
			// taken again, so that the next round starts with a full table
			auto again = host.record();
			ui.begin(again, target);
			ui.quad(green, 0, 0, 4, 4);
			ui.end();
			gates.push_back(host.hold());
			values.push_back(host.submit(again));
			ui.submitted(ui.frame(), values.back());
		}
		host.finish_work();
		for (UINT i = 0; i < slots; ++i)
			check_picture(host, recordings[i], ui.picture(i, background), "slot");
		host.close(spare);
		ui.idle();
		ui.shutdown();
		host.check();
	}
	finish(host);
}

// lists are submitted in another order than recorded, and reported in a third one
FGUI_DX12_TEST(hosted_order_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 4);
	ui.start();
	const auto image = ui.image(red);
	std::vector<s_recording> recordings;
	for (int i = 0; i < 4; ++i)
		recordings.push_back(draw(host, ui, target, [&] { ui.draw(image, i * 20, i * 10, 20, 20); }));
	UINT64 gates[4], values[4];
	for (const UINT i : { 2u, 0u, 3u, 1u }) {
		gates[i] = host.hold();
		values[i] = host.submit(recordings[i]);
	}
	for (const UINT i : { 1u, 3u, 0u, 2u })
		ui.submitted(i, values[i]);
	const auto spare = host.record();
	host.open(gates[2]);
	host.wait(values[2]);
	auto next = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); });
	FGUI_CHECK(ui.get_state(2) == ui_state::resolved && ui.get_state(0) == ui_state::submitted);
	FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::busy);
	host.open();
	const auto value = host.submit(next);
	ui.submitted(ui.frame(), value);
	host.wait(value);
	for (UINT i = 0; i < 4; ++i)
		check_picture(host, recordings[i], ui.picture(i, background), "order");
	check_picture(host, next, ui.picture(ui.frame(), background), "order");
	host.close(spare);
	ui.shutdown();
	finish(host);
}

// 5.3: points that fail, move or lie, and arguments that cannot be a point
FGUI_DX12_TEST(hosted_points_dx12) {
	c_dx12_host host, other(c_dx12_host::kind::independent);
	const auto target = host.make_target();
	c_dx12_ui ui(host, 1);
	ui.start();
	const auto image = ui.image(red);
	const auto spare = host.record();
	const auto far_fence = other.make_fence(50);
	const auto submit = [&] {
		auto recording = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); });
		host.wait(host.submit(recording));
		return recording;
	};
	const auto refused = [&](hosted_status status) { FGUI_CHECK(ui.begin(spare, target).m_status == status); };

	// wrong arguments leave the frame as it is, before its report, in flight and withdrawn
	submit();
	const auto passed = host.make_fence(9);
	for (int round = 0; round < 3; ++round) {
		const auto check_same = [&](const s_hosted_result& result, hosted_status status) {
			FGUI_CHECK(returns(result, status));
			refused(round == 1 ? hosted_status::busy : hosted_status::unreported);
			FGUI_CHECK(references(passed.Get()) == 1 && references(far_fence.Get()) == 1);
		};
		check_same(ui.submitted(0, passed.Get(), 0), hosted_status::invalid_argument);
		check_same(ui.submitted(0, passed.Get(), UINT64_MAX), hosted_status::invalid_argument);
		check_same(ui.submitted(0, nullptr, 9), hosted_status::invalid_argument);
		check_same(report_submitted(ui.context(), ui.ticket(0), far_fence.Get(), 9), hosted_status::device_mismatch);
		if (round == 0)
			ui.submitted(0, host.make_fence().Get(), 3);
		else if (round == 1)
			ui.unknown(0);
	}

	// a point is added to an unknown frame, then replaced, then withdrawn and stated instead
	const auto first = host.make_fence(), second = host.make_fence();
	ui.submitted(0, first.Get(), 4);
	refused(hosted_status::busy);
	ui.submitted(0, second.Get(), 2);
	FGUI_CHECK(references(first.Get()) == 1 && references(second.Get()) == 3);
	const auto advance = [](ID3D12Fence* fence, UINT64 value) {
		const c_host_scope scope;
		FGUI_CHECK(fence->Signal(value) == S_OK);
	};
	advance(first.Get(), 4); // no longer the point
	refused(hosted_status::busy);
	ui.idle();
	advance(second.Get(), 1);
	refused(hosted_status::busy);
	ui.unknown(0);
	advance(second.Get(), 2);
	refused(hosted_status::unreported);
	FGUI_CHECK(references(second.Get()) == 1);
	FGUI_CHECK(ui.completed(0));

	// a failed Signal: reported without a point, the point comes later. the value is lower than what the fence once had
	submit();
	ui.unknown(1);
	ui.submitted(1, second.Get(), 3);
	refused(hosted_status::busy);
	advance(second.Get(), 1); // rewound
	refused(hosted_status::busy);
	advance(second.Get(), 3);
	submit();
	FGUI_CHECK(ui.get_state(1) == ui_state::resolved && references(second.Get()) == 1); // given back with the slot
	FGUI_CHECK(ui.submitted(1, second.Get(), 9).m_status == hosted_status::already_reported);

	// UINT64_MAX on a healthy device proves nothing
	const auto unreadable = host.make_fence();
	ui.submitted(2, unreadable.Get(), 1);
	advance(unreadable.Get(), 1);
	{
		ui.ignore_fence(unreadable.Get());
		const c_dx12_fault sentinel(native::fence, fence_value, 1, UINT64_MAX, true, [&](void* const* a) { return a[0] == unreadable.Get(); });
		refused(hosted_status::busy);
		FGUI_CHECK(ui.idle().m_status == hosted_status::busy && ui.shutdown().m_status == hosted_status::busy && !is_device_lost(ui.context()));
		FGUI_CHECK(sentinel.calls() >= 3);
	}
	ui.ignore_fence(nullptr);
	auto last = submit();
	check_picture(host, last, ui.picture(3, background), "after a sentinel");
	ui.completed(3);

	// a minimized host has no size, and still gets its memory back
	const auto brief = ui.image(blue);
	auto small_one = draw(host, ui, target, [&] { ui.draw(brief, 0, 0, 9, 9); });
	host.hold();
	const auto small_value = host.submit(small_one);
	ui.submitted(4, small_value);
	ui.unload(brief);
	host.open();
	host.wait(small_value);
	auto minimized = target;
	minimized.m_height = 0;
	FGUI_CHECK(ui.begin(spare, minimized, hosted_pass::none, hosted_status::skipped).m_status == hosted_status::skipped);
	FGUI_CHECK(ui.get_state(4) == ui_state::resolved && !get_hosted_info(ui.context()).m_in_flight && c_dx12_watch::get().live(made::texture) == 1);

	// a value that never passes: withdrawn, or signaled by the host from its queue
	submit();
	const auto forgotten = host.make_fence();
	ui.submitted(5, forgotten.Get(), 8);
	FGUI_CHECK(ui.idle().m_status == hosted_status::busy);
	{
		const c_host_scope scope;
		FGUI_CHECK(host.queue()->Signal(forgotten.Get(), 8) == S_OK);
	}
	host.finish_work();
	FGUI_CHECK(ui.idle());
	host.close(spare);
	ui.shutdown();
	finish(host);
	other.finish();
}

// 5.3: the host runs the same lists again and moves the point forward on the same fence
FGUI_DX12_TEST(hosted_later_value_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const auto fence = host.make_fence();
	c_dx12_ui ui(host, 1);
	ui.start();
	const auto image = ui.image(red);
	show(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); });
	auto recording = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); });
	const auto frame = ui.frame();
	host.wait(host.submit(recording));
	ui.submitted(frame, fence.Get(), 5);
	host.hold();
	host.execute({ &recording }, true);
	const auto again = host.signal();
	ui.submitted(frame, fence.Get(), 9);
	const auto pass = [&](UINT64 value) {
		const c_host_scope scope;
		FGUI_CHECK(fence->Signal(value) == S_OK);
	};
	pass(5); // only the first run
	const auto spare = host.record();
	FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::busy);
	host.close(spare);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::busy);
	ui.unload(image);
	FGUI_CHECK(get_hosted_info(ui.context()).m_retiring_textures == 1);
	host.open();
	host.wait(again);
	check_picture(host, recording, ui.picture(frame, background), "second run");
	pass(8);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::busy);
	// too far, and corrected on the same fence
	ui.submitted(frame, fence.Get(), 20);
	pass(9);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::busy);
	ui.submitted(frame, fence.Get(), 9);
	FGUI_CHECK(ui.shutdown());
	finish(host);
}

// all sixteen slots count: each alone holds an image, a copy of one, and in the end the whole context
FGUI_DX12_TEST(hosted_every_slot_dx12) {
	constexpr UINT slots = 16;
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host, slots);
	ui.start();
	for (const bool resident : { true, false }) {
		std::vector<UINT> images;
		for (UINT i = 0; i < slots; ++i)
			images.push_back(ui.image({ uint8_t(15 * i), uint8_t(255 - 15 * i), uint8_t(i % 2 * 255), 255 }));
		if (resident) {
			show(host, ui, target, [&] {
				for (UINT i = 0; i < slots; ++i)
					ui.draw(images[i], int(i) * 6, 0, 6, 64);
			});
			ui.idle();
		}
		std::vector<s_recording> recordings;
		for (const auto image : images)
			recordings.push_back(draw(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); }));
		const auto first = ui.frame() + 1 - slots;
		for (const auto image : images)
			ui.unload(image);
		FGUI_CHECK(get_hosted_info(ui.context()).m_retiring_textures == slots && watch.live(made::texture) >= slots);
		for (UINT i = 0; i < slots; ++i) {
			const UINT k = (i * 7 + 3) % slots;
			if (k % 4 == 1) {
				host.close(recordings[k]);
				ui.discarded(first + k);
				continue;
			}
			const auto value = host.submit(recordings[k]);
			host.wait(value);
			check_picture(host, recordings[k], ui.picture(first + k, background), "slot");
			ui.submitted(first + k, value);
		}
		ui.idle();
		FGUI_CHECK(!watch.live(made::texture) && !watch.live_staging());
	}

	// only the last slot is left when the context goes
	const auto image = ui.image(red);
	std::vector<s_recording> recordings;
	for (UINT i = 0; i < slots; ++i)
		recordings.push_back(draw(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); }));
	const auto first = ui.frame() + 1 - slots;
	for (UINT i = 0; i + 1 < slots; ++i) {
		host.close(recordings[i]);
		ui.discarded(first + i);
	}
	host.hold();
	const auto value = host.submit(recordings.back());
	ui.submitted(ui.frame(), value);
	const auto kept = ui.drop();
	FGUI_CHECK(kept.size() == 1);
	check_custody(1, 1);
	host.open();
	host.wait(value);
	FGUI_CHECK(host.read(recordings.back()) == pixels(96 * 64, red));
	watch.resolve(kept.front());
	ui.start(); // collects it
	ui.shutdown();
	finish(host);
}

// 5.2: identity is judged before device loss, loss before the arguments, and those before the table
FGUI_DX12_TEST(hosted_tickets_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host), neighbor(host);
	ui.start();
	c_hosted_ticket stale;
	{
		const auto recording = host.record();
		ui.begin(recording, target);
		ui.quad(red, 0, 0, 5, 5);
		ui.end();
		stale = ui.ticket(0);
		host.close(recording);
		ui.discarded(0);
		ui.shutdown();
		ui.start();
	}
	neighbor.start();
	std::vector<s_recording> recordings;
	for (int i = 0; i < 2; ++i) {
		recordings.push_back(draw(host, ui, target, [&] { ui.quad(red, 0, 0, 5, 5); }));
		recordings.push_back(draw(host, neighbor, target, [&] { neighbor.quad(red, 0, 0, 5, 5); }));
	}
	for (const auto& recording : recordings)
		host.close(recording);
	ui.discarded(0);
	auto& context = ui.context();
	const auto own = ui.ticket(1), resolved = ui.ticket(0), foreign = neighbor.ticket(1);
	const auto check_foreign = [&](const c_hosted_ticket& ticket) {
		// also with arguments that are wrong themselves
		FGUI_RESULT(report_submitted(context, ticket, host.fence(), 1), invalid_ticket);
		FGUI_RESULT(report_submitted(context, ticket, nullptr, 0), invalid_ticket);
		FGUI_RESULT(report_submitted(context, ticket, nullptr, 3), invalid_ticket);
		FGUI_RESULT(report_completed(context, ticket), invalid_ticket);
		FGUI_RESULT(report_discarded(context, ticket), invalid_ticket);
	};
	const auto check_empty = [&] {
		FGUI_RESULT(report_submitted(context, {}, nullptr, 3), ok);
		FGUI_RESULT(report_completed(context, {}), ok);
		FGUI_RESULT(report_discarded(context, {}), ok);
	};
	const auto info = get_hosted_info(context);
	c_dx12_watch::get().reset_calls();
	check_foreign(foreign);
	check_foreign(stale);
	check_empty();
	FGUI_CHECK(!c_dx12_watch::get().calls(native::fence, fence_value) && !c_dx12_watch::get().calls(native::device, removed_reason));
	FGUI_CHECK(get_hosted_info(context).m_unreported == info.m_unreported);
	FGUI_RESULT(report_completed(context, resolved), already_reported);
	FGUI_CHECK(neighbor.get_state(1) == ui_state::recorded);
	{
		const c_quiet quiet;
		const c_dx12_fault lost(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_REMOVED), true);
		check_foreign(foreign);
		check_empty();
		FGUI_CHECK(!is_device_lost(context));
		for (const auto& ticket : { resolved, own }) {
			FGUI_RESULT(report_submitted(context, ticket, host.fence(), 1), device_lost);
			FGUI_RESULT(report_submitted(context, ticket, nullptr, 3), device_lost);
			FGUI_RESULT(report_completed(context, ticket), device_lost);
			const auto result = report_discarded(context, ticket);
			FGUI_CHECK(returns(result, hosted_status::device_lost) && result.m_error == DXGI_ERROR_DEVICE_REMOVED);
		}
		check_foreign(foreign);
		check_empty();
		FGUI_CHECK(is_device_lost(context));
		c_dx12_watch::get().resolve(ui.watch_id(1));
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
	ui.forget();
	neighbor.discarded(0);
	neighbor.discarded(1);
	neighbor.shutdown();
	finish(host);
}

// lost tickets: everything at once, or nothing while a point contradicts it
FGUI_DX12_TEST(hosted_idle_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 5);
	ui.start();
	FGUI_CHECK(ui.idle());
	const auto image = ui.image(red);
	const auto dropped = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
	auto finished = draw(host, ui, target, [&] { ui.draw(image, 9, 0, 9, 9); });
	auto vague = draw(host, ui, target, [&] { ui.draw(image, 18, 0, 9, 9); });
	auto quick = draw(host, ui, target, [&] { ui.draw(image, 27, 0, 9, 9); });
	auto slow = draw(host, ui, target, [&] { ui.draw(image, 36, 0, 9, 9); });
	host.close(dropped);
	host.submit(finished);
	host.submit(vague);
	const auto value = host.submit(quick);
	host.wait(value);
	host.hold();
	const auto late = host.submit(slow);
	ui.unknown(2);
	ui.submitted(3, value);
	ui.submitted(4, late);
	for (int i = 0; i < 3; ++i) {
		// the passed one is freed on the way, nothing else is
		FGUI_CHECK(ui.idle().m_status == hosted_status::busy);
		FGUI_CHECK(ui.get_state(0) == ui_state::recorded && ui.get_state(1) == ui_state::recorded && ui.get_state(2) == ui_state::unknown &&
			ui.get_state(3) == ui_state::resolved && ui.get_state(4) == ui_state::submitted);
	}
	host.open();
	host.wait(late);
	FGUI_CHECK(ui.idle() && !ui.blocking());
	FGUI_CHECK(c_dx12_watch::get().live(made::texture) == 1);
	auto next = show(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); });
	check_picture(host, next, ui.picture(ui.frame(), background), "after idle");

	// uploads that may never have run are recorded again
	const auto fresh = ui.image(blue);
	host.close(draw(host, ui, target, [&] { ui.draw(fresh, 0, 0, 96, 64); }));
	ui.idle();
	FGUI_CHECK(ui.pending(fresh));
	next = show(host, ui, target, [&] { ui.draw(fresh, 0, 0, 96, 64); });
	check_picture(host, next, pixels(96 * 64, blue), "after an idle upload");
	FGUI_CHECK(!ui.pending(fresh));
	ui.shutdown();
	finish(host);
}

// 6.2: no frame depends on another unreported one, whatever the host does with them
FGUI_DX12_TEST(hosted_uploads_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	enum class fate { both, reversed, first_discarded, second_discarded, both_discarded, first_completed, count };
	for (int i = 0; i < int(fate::count); ++i) {
		std::printf("fate %d\n", i);
		c_dx12_ui ui(host);
		ui.start();
		const auto shared = ui.image(red), only_first = ui.image(blue), undrawn = ui.image(green);
		FGUI_CHECK(ui.pending(shared) && ui.pending(only_first) && ui.pending(undrawn));
		auto first = draw(host, ui, target, [&] {
			ui.draw(shared, 0, 0, 40, 40);
			ui.draw(only_first, 40, 0, 40, 40);
		});
		// the second brings its own copy of what it draws, and only of that
		auto second = host.record();
		host.clear(second, target, background);
		ui.begin(second, target);
		ui.draw(shared, 10, 10, 40, 40);
		FGUI_CHECK(ui.end().m_uploads == 1);
		host.capture(second, target);
		FGUI_CHECK(watch.live(made::texture) == 4 && watch.live_staging() == 3);
		FGUI_CHECK(ui.pending(shared) && ui.pending(only_first));

		const auto send = [&](UINT frame, s_recording& recording) {
			const auto value = host.submit(recording);
			ui.submitted(frame, value);
			host.wait(value);
			check_picture(host, recording, ui.picture(frame, background), "upload");
		};
		switch (fate(i)) {
		case fate::both: send(0, first); send(1, second); break;
		case fate::reversed: send(1, second); FGUI_CHECK(!ui.pending(shared) && ui.pending(only_first)); send(0, first); break;
		case fate::first_discarded: host.close(first); ui.discarded(0); send(1, second); break;
		case fate::second_discarded: host.close(second); ui.discarded(1); send(0, first); break;
		case fate::both_discarded: host.close(first); host.close(second); ui.discarded(1); ui.discarded(0); break;
		default:
			host.wait(host.submit(first));
			check_picture(host, first, ui.picture(0, background), "upload");
			ui.completed(0);
			send(1, second);
		}
		host.finish_work();
		// two more: whatever is still missing comes, then nothing does
		auto third = show(host, ui, target, [&] {
			ui.draw(only_first, 0, 0, 48, 64);
			ui.draw(undrawn, 48, 0, 24, 64);
			ui.draw(shared, 72, 0, 24, 64);
		});
		check_picture(host, third, ui.picture(ui.frame(), background), "third");
		auto fourth = host.record();
		ui.begin(fourth, target);
		ui.draw(undrawn, 0, 0, 5, 5);
		FGUI_CHECK(!ui.end().m_uploads);
		host.close(fourth);
		ui.discarded(ui.frame());
		// one resident texture each, no staging memory and no second destination
		FGUI_CHECK(watch.live(made::texture) == 3 && !watch.live_staging());
		FGUI_CHECK(!ui.pending(shared) && !ui.pending(only_first) && !ui.pending(undrawn));
		ui.shutdown();
		host.check();
	}

	// the bound: with 16 frames recorded ahead there are 16 destinations and one staging buffer, not more
	c_dx12_ui ui(host, 16);
	ui.start();
	const auto image = ui.image(red);
	std::vector<s_recording> recordings;
	for (int i = 0; i < 16; ++i)
		recordings.push_back(draw(host, ui, target, [&] { ui.draw(image, i, i, 30, 30); }));
	FGUI_CHECK(watch.live(made::texture) == 16 && watch.live_staging() == 1);
	for (int i = 15; i >= 0; --i)
		ui.submitted(UINT(i), host.submit(recordings[i]));
	host.finish_work();
	ui.idle();
	FGUI_CHECK(watch.live(made::texture) == 1 && !watch.live_staging());
	for (UINT i = 0; i < 16; ++i)
		check_picture(host, recordings[i], ui.picture(i, background), "ahead");

	// repeatedly discarded frames do not pile anything up
	const auto other = ui.image(blue);
	for (int i = 0; i < 40; ++i) {
		host.close(draw(host, ui, target, [&] { ui.draw(other, 0, 0, 9, 9); }));
		ui.discarded(ui.frame());
		FGUI_CHECK(watch.live(made::texture) <= 2 && watch.live_staging() <= 1 && ui.pending(other));
	}
	check_picture(host, show(host, ui, target, [&] { ui.draw(other, 0, 0, 96, 64); }), pixels(96 * 64, blue), "after discards");
	ui.shutdown();
	finish(host);
}

// uploads that reach a list in other ways than an ordinary end
FGUI_DX12_TEST(hosted_abandoned_uploads_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	for (const bool abandoned : { false, true })
		for (const bool sent : { false, true }) {
			c_dx12_ui ui(host, 2);
			ui.start();
			const auto image = ui.image(red);
			auto recording = host.record();
			ui.begin(recording, target, hosted_pass::native);
			FGUI_CHECK(ui.uploads(recording).m_uploads == 1);
			if (abandoned) {
				ui.draw(image, 0, 0, 9, 9);
				ui.abandon();
			} else {
				host.begin_pass(recording, target);
				FGUI_CHECK(ui.end().m_uploads == 1); // the total of the frame
				host.end_pass(recording);
			}
			// only the copies are in the list, and they need their memory
			const auto live = watch.live_total();
			FGUI_CHECK(ui.shutdown().m_status == hosted_status::unreported && watch.live_total() == live && watch.live_staging() == 1);
			if (sent) {
				host.hold();
				const auto value = host.submit(recording);
				ui.submitted(0, value);
				FGUI_CHECK(!ui.pending(image) && ui.shutdown().m_status == hosted_status::busy);
				auto next = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); });
				host.open();
				const auto last = host.submit(next);
				ui.submitted(1, last);
				host.wait(last);
				check_picture(host, next, pixels(96 * 64, red), "resident from an upload alone");
			} else {
				host.close(recording);
				ui.discarded(0);
				check_picture(host, show(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); }), pixels(96 * 64, red), "copied again");
			}
			ui.shutdown();
			host.check();
		}
	finish(host);
}

// 13.4: unload and reload while something still draws with it
FGUI_DX12_TEST(hosted_unload_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host, 4);
	ui.start();

	// before any upload it goes at once
	const auto unused = ui.image(green);
	ui.unload(unused);
	FGUI_CHECK(!watch.live(made::texture) && !ui.pending(unused));

	const auto old = ui.image(red);
	check_picture(host, show(host, ui, target, [&] { ui.draw(old, 0, 0, 96, 64); }), pixels(96 * 64, red), "resident");
	auto recorded = draw(host, ui, target, [&] { ui.draw(old, 0, 0, 96, 64); });
	auto vague = draw(host, ui, target, [&] { ui.draw(old, 0, 0, 90, 64); });
	auto sent = draw(host, ui, target, [&] { ui.draw(old, 0, 0, 80, 64); });
	host.hold();
	host.submit(vague);
	const auto value = host.submit(sent);
	ui.unknown(2);
	ui.submitted(3, value);
	ui.unload(old);
	const auto next = ui.image(blue);
	FGUI_CHECK(ui.handle(next) != ui.handle(old) && !ui.renderer().is_valid(ui.handle(old)) && watch.live(made::texture) == 2);
	auto fresh = draw(host, ui, target, [&] {
		ui.draw(next, 0, 0, 96, 64);
		ui.renderer().draw_image(ui.handle(old), { 0, 0 }, { 96, 64 }); // stale, draws nothing
	});
	host.submit(recorded);
	const auto last = host.submit(fresh);
	ui.submitted(1, last);
	ui.submitted(4, last);
	FGUI_CHECK(get_hosted_info(ui.context()).m_retiring_textures == 1);
	host.open();
	host.wait(last);
	check_picture(host, recorded, ui.picture(1, background), "recorded before the unload");
	check_picture(host, vague, ui.picture(2, background), "unknown before the unload");
	check_picture(host, sent, ui.picture(3, background), "sent before the unload");
	check_picture(host, fresh, pixels(96 * 64, blue), "reloaded");
	// the unknown one still holds it
	const auto spare = host.record();
	ui.begin(spare, target);
	ui.abandon();
	ui.discarded(ui.frame());
	FGUI_CHECK(watch.live(made::texture) == 2 && get_hosted_info(ui.context()).m_retiring_textures == 1);
	ui.completed(2);
	FGUI_CHECK(watch.live(made::texture) == 1 && !get_hosted_info(ui.context()).m_retiring_textures);

	// unloaded in the frame that draws and uploads it, then discarded: it does not come back
	const auto brief = ui.image(green);
	auto recording = host.record();
	ui.begin(recording, target);
	ui.draw(brief, 0, 0, 9, 9);
	ui.unload(brief);
	FGUI_CHECK(ui.end().m_uploads == 1);
	FGUI_CHECK(watch.live(made::texture) == 2);
	host.close(recording);
	ui.discarded(ui.frame());
	FGUI_CHECK(watch.live(made::texture) == 1 && !watch.live_staging());

	// the same for fonts
	const auto font = ui.font(20);
	FGUI_CHECK(ui.pending(font));
	recording = draw(host, ui, target, [&] { ui.text(font, 4, 4); });
	FGUI_CHECK(ui.pending(font));
	ui.unload(font);
	const auto again = ui.font(20);
	FGUI_CHECK(!ui.pending(font) && ui.pending(again));
	auto second = draw(host, ui, target, [&] { ui.text(again, 4, 4); });
	const auto end = (host.submit(recording), host.submit(second));
	ui.submitted(ui.frame() - 1, end);
	ui.submitted(ui.frame(), end);
	host.wait(end);
	FGUI_CHECK(host.read(recording) == host.read(second) && host.read(second) != pixels(96 * 64, background));
	ui.idle();
	FGUI_CHECK(watch.live(made::texture) == 2);
	host.close(spare);
	ui.shutdown();
	finish(host);
}

// 5.2: with every texture slot taken, a load looks at the fences, and only then
FGUI_DX12_TEST(hosted_full_table_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host, 2);
	ui.start();
	std::vector<UINT> images;
	watch.reset_calls();
	images.push_back(ui.image(green));
	const auto early = host.record();
	ui.begin(early, target);
	ui.draw(images.front(), 0, 0, 1, 1);
	ui.end();
	host.hold();
	const auto early_value = host.submit(early);
	ui.submitted(0, early_value);
	host.open();
	host.wait(early_value);
	// its point has passed, and there is room without looking. the model expects the same of every load and unload
	watch.reset_calls();
	const auto brief = ui.image(red), letters = ui.font(16);
	ui.unload(images.front());
	ui.unload(brief);
	ui.unload(letters);
	FGUI_CHECK(!watch.calls(native::fence, fence_value) && watch.live(made::texture) == 1 && get_hosted_info(ui.context()).m_retiring_textures == 1);
	ui.idle();
	FGUI_CHECK(!watch.live(made::texture));

	images.clear();
	watch.reset_calls();
	for (UINT i = 0; i < texture_capacity; ++i)
		images.push_back(ui.image({ uint8_t(i), 100, 0, 255 }));
	FGUI_CHECK(!watch.calls(native::fence, fence_value));
	auto recording = draw(host, ui, target, [&] {
		for (UINT i = 0; i < texture_capacity; ++i)
			ui.draw(images[i], int(i % 96), int(i / 96), 1, 1);
	});
	host.hold();
	const auto value = host.submit(recording);
	ui.submitted(1, value);
	for (const auto image : images)
		ui.unload(image);
	const auto refused = [&] {
		const c_quiet quiet;
		FGUI_CHECK(!ui.renderer().load_image(red.data(), 1, 1) && !ui.renderer().get_font(L"Verdana", 15));
		watch.check();
	};
	refused();
	refused();
	FGUI_CHECK(watch.live(made::texture) == texture_capacity);
	host.open();
	host.wait(value);
	const auto fresh = ui.image(red); // no begin or report in between
	FGUI_CHECK(watch.calls(native::fence, fence_value));
	check_picture(host, recording, ui.picture(1, background), "full table");
	const auto font = ui.font(15); // what failed for want of a slot is tried again
	auto next = show(host, ui, target, [&] {
		ui.draw(fresh, 0, 0, 96, 32);
		ui.text(font, 4, 36);
	});
	const auto picture = host.read(next);
	FGUI_CHECK(std::count(picture.begin(), picture.end(), red) == 96 * 32 && std::count(picture.begin(), picture.end(), white) >= 8);
	FGUI_CHECK(watch.live(made::texture) == 2);
	ui.shutdown();
	finish(host);
}

// 5.3: again only if the frame has no uploads. m_uploads says so for every kind of frame
FGUI_DX12_TEST(hosted_twice_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 1);
	ui.start();
	const auto image = ui.image(red);
	const auto font = ui.font(18);
	const auto paint = [&] {
		ui.draw(image, 0, 0, 40, 40);
		ui.text(font, 50, 10);
	};
	auto first = host.record();
	host.clear(first, target, background);
	ui.begin(first, target);
	paint();
	FGUI_CHECK(ui.end().m_uploads == 2);
	host.capture(first, target);
	const auto value = host.submit(first);
	host.wait(value);
	FGUI_CHECK(ui.pending(image) && ui.pending(font));
	ui.submitted(0, value);
	FGUI_CHECK(!ui.pending(image) && !ui.pending(font));
	const auto expected = host.read(first);

	const auto spare = host.record();
	auto again = host.record();
	host.clear(again, target, background);
	ui.begin(again, target);
	paint();
	FGUI_CHECK(!ui.end().m_uploads);
	host.capture(again, target);
	host.wait(host.submit(again));
	compare("first run", host.read(again), expected, 96, 64);
	FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::unreported); // not reported yet, so nothing of it is touched
	host.hold();
	host.execute({ &again }, true);
	const auto last = host.signal();
	ui.submitted(1, last);
	FGUI_CHECK(ui.begin(spare, target).m_status == hosted_status::busy);
	host.open();
	host.wait(last);
	compare("second run", host.read(again), expected, 96, 64);
	host.close(spare);
	ui.shutdown();
	finish(host);
}

// 6.3: a predicate skips the copy but not its barrier. that shows in the pixels only, as long as the test can see it
FGUI_DX12_TEST(hosted_predicate_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	ComPtr<ID3D12Resource> zero;
	{
		const c_host_scope scope;
		const D3D12_HEAP_PROPERTIES upload{ D3D12_HEAP_TYPE_UPLOAD };
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = 256;
		desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		FGUI_CHECK(host.device()->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&zero)) == S_OK);
	}
	const auto predicate = [&](const s_recording& recording, bool active) {
		const c_host_scope scope;
		recording.list()->SetPredication(active ? zero.Get() : nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
	};
	for (const bool documented : { true, false }) {
		c_dx12_ui ui(host);
		ui.start();
		const auto image = ui.image(red);
		auto recording = host.record();
		host.clear(recording, target, background);
		predicate(recording, true);
		ui.begin(recording, target, hosted_pass::native);
		ui.draw(image, 0, 0, 96, 64);
		if (documented)
			predicate(recording, false);
		ui.uploads(recording);
		predicate(recording, false);
		host.begin_pass(recording, target);
		ui.end();
		host.end_pass(recording);
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		ui.submitted(0, value);
		const auto picture = host.read(recording);
		FGUI_CHECK((picture == pixels(96 * 64, red)) == documented);
		ui.shutdown();
	}
	{
		const c_host_scope scope;
		zero.Reset();
	}
	finish(host);
}

// 5.3: all lists of a frame or none. dropping only the uploads is an error of the host and has to be visible here
FGUI_DX12_TEST(hosted_dropped_list_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	for (const bool all : { true, false }) {
		c_dx12_ui ui(host);
		ui.start();
		const auto image = ui.image(red);
		const auto early = host.record();
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target, hosted_pass::native);
		ui.draw(image, 0, 0, 96, 64);
		ui.uploads(early);
		host.begin_pass(recording, target);
		ui.end();
		host.end_pass(recording);
		host.capture(recording, target);
		host.close(early);
		if (all) {
			bool refused = false; // by the fixture, which holds every case to the host's own rule
			try {
				ui.discarded(0);
			} catch (...) {
				refused = true;
			}
			FGUI_CHECK(refused);
			host.close(recording);
			ui.discarded(0);
			check_picture(host, show(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); }), pixels(96 * 64, red), "recorded again");
		} else {
			const auto value = host.submit(recording);
			host.wait(value);
			ui.submitted(0, value);
			FGUI_CHECK(host.read(recording) != pixels(96 * 64, red));
			host.drop_messages();
		}
		ui.shutdown();
	}
	finish(host);
}

// 9: another format does not touch the pipeline of a frame in flight
FGUI_DX12_TEST(hosted_format_change_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	c_dx12_ui ui(host);
	ui.start();
	const auto image = ui.image(red);
	const auto plain = host.make_target(), swapped = host.make_target(96, 64, DXGI_FORMAT_B8G8R8A8_UNORM), smooth = host.make_target(96, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
	host.hold();
	std::vector<s_recording> recordings;
	UINT64 value = 0;
	for (const auto* target : { &plain, &swapped, &smooth }) {
		recordings.push_back(draw(host, ui, *target, [&] { ui.draw(image, 0, 0, 50, 50); }));
		value = host.submit(recordings.back());
		ui.submitted(ui.frame(), value);
	}
	FGUI_CHECK(watch.live(made::pipeline) == 3);
	host.open();
	host.wait(value);
	for (UINT i = 0; i < 3; ++i)
		check_picture(host, recordings[i], ui.picture(i, background), "format change");
	watch.reset_calls();
	for (const auto* target : { &smooth, &plain, &swapped })
		check_picture(host, show(host, ui, *target, [&] { ui.draw(image, 0, 0, 50, 50); }), ui.picture(0, background), "earlier format");
	FGUI_CHECK(!watch.calls(native::device, create_pipeline) && watch.live(made::pipeline) == 3);
	ui.shutdown();
	finish(host);
}

// 10.1: the checked shutdown in every state. refused, it changes nothing, and the context goes on
FGUI_DX12_TEST(hosted_shutdown_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 3);
	ui.start();
	const auto image = ui.image(red);
	auto recording = host.record();
	host.clear(recording, target, background);
	ui.begin(recording, target);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::frame_open);
	ui.draw(image, 0, 0, 96, 64);
	ui.end();
	host.capture(recording, target);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::unreported);
	host.hold();
	const auto value = host.submit(recording);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::unreported);
	ui.unknown(0);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::unreported);
	ui.submitted(0, value);
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::busy);
	const auto unsent = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 5, 5); });
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::busy);
	host.open();
	host.wait(value);
	check_picture(host, recording, pixels(96 * 64, red), "refused shutdowns");
	FGUI_CHECK(ui.shutdown().m_status == hosted_status::unreported); // the point has passed, the other frame is left
	check_picture(host, show(host, ui, target, [&] { ui.draw(image, 0, 0, 96, 64); }), pixels(96 * 64, red), "still usable");
	host.close(unsent);
	ui.discarded(1);
	FGUI_CHECK(ui.shutdown());
	for (int i = 0; i < 3; ++i)
		FGUI_RESULT(shutdown_hosted(ui.context()), ok);
	finish(host);
}

// 10.1, 10.2: an unchecked destruction keeps what the gpu may still use, and collects it once that is proven
FGUI_DX12_TEST(hosted_custody_dx12) {
	enum class left { nothing, unreached, recording, recording_uploads, recorded, unknown, withdrawn, in_flight, passed, mixed, count };
	const c_warp_windows warp;
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto counts = host.references();
	const auto collect = [&](bool by_window) {
		// any setup looks at what was kept
		c_context probe;
		if (by_window) {
			const c_host_scope scope;
			FGUI_CHECK(initialize_unpaced(probe, 2));
			probe.shutdown();
			return;
		}
		// from a thread that never had a context
		bool done = false;
		{
			const c_host_scope scope; // of this thread, the calls on the other one are watched
			std::thread([&] { done = initialize_hosted(probe, host.config(1)) && shutdown_hosted(probe); }).join();
		}
		FGUI_CHECK(done);
	};
	uint32_t forever = 0;
	for (int which = 0; which < int(left::count); ++which)
		for (const bool elsewhere : { false, true }) {
			const auto state = left(which);
			// each of these takes one of the eight entries for good
			if ((state == left::recording_uploads || state == left::recorded || state == left::unknown || state == left::withdrawn || state == left::mixed) && elsewhere != (which % 2 != 0))
				continue;
			std::printf("left %d, other thread %d\n", which, elsewhere);
			const auto fence = host.make_fence();
			const auto live = watch.live_total();
			std::vector<UINT> kept;
			auto recording = host.record();
			s_recording second;
			UINT64 value = 0;
			{
				auto owned = std::make_unique<c_dx12_ui>(host);
				auto& ui = *owned;
				ui.start();
				const auto image = ui.image(red);
				const auto font = ui.font(20);
				host.clear(recording, target, background);
				if (state != left::nothing) {
					ui.begin(recording, target, state == left::recording_uploads ? hosted_pass::native : hosted_pass::none);
					if (state == left::recording_uploads)
						ui.uploads(recording);
					if (state != left::unreached) {
						ui.draw(image, 0, 0, 96, 40);
						ui.text(font, 4, 40);
					} else {
						ui.abandon();
					}
				}
				if (state >= left::recorded)
					ui.end();
				host.capture(recording, target);
				host.hold();
				value = host.submit(recording);
				if (state == left::unknown)
					ui.unknown(0);
				if (state >= left::withdrawn) {
					ui.submitted(0, value);
					ui.unload(image);
				}
				if (state == left::withdrawn)
					ui.unknown(0); // the value passes later, and must not count any more
				if (state == left::mixed) {
					second = draw(host, ui, target, [&] { ui.quad(blue, 0, 0, 9, 9); });
					host.close(second);
				}
				if (state == left::passed) {
					host.open();
					host.wait(value);
				}
				if (elsewhere) {
					const c_host_scope scope;
					std::exception_ptr failure;
					std::thread([&] {
						try {
							kept = ui.drop();
						} catch (...) {
							failure = std::current_exception();
						}
					}).join();
					if (failure)
						std::rethrow_exception(failure);
					// an entry with nothing left in it is free, whichever thread shut down
					check_custody(forever + !kept.empty(), forever + !kept.empty());
				} else {
					kept = ui.drop();
				}
				// the same object starts again, in the same mode
				ui.start();
				ui.shutdown();
			}
			const bool retained = state == left::recording_uploads || (state >= left::recorded && state != left::passed);
			FGUI_CHECK(kept.empty() != retained);
			check_custody(forever + retained, forever + retained);
			FGUI_CHECK((get_retention_stats().m_retained_bytes != 0) == (forever + retained != 0));
			if (!retained) {
				FGUI_CHECK(watch.live_total() == live);
			} else {
				FGUI_CHECK(watch.live_total() > live);
				collect(false);
				check_custody(forever + 1, forever + 1); // not proven yet
			}
			host.open();
			host.wait(value);
			if (state >= left::recorded) {
				auto picture = host.read(recording);
				FGUI_CHECK(std::count(picture.begin(), picture.begin() + 96 * 40, red) == 96 * 40);
			}
			watch.verify();
			watch.check();
			if (state == left::in_flight) {
				for (const auto id : kept)
					watch.resolve(id);
				collect(elsewhere);
				check_custody(forever, forever);
				FGUI_CHECK(watch.live_total() == live);
			} else if (retained) {
				// nobody can report them any more
				collect(elsewhere);
				++forever;
				check_custody(forever, forever);
			}
			host.check();
		}
	// the frames that will never be reported keep the device, and only that of the host's objects
	const auto after = host.references();
	FGUI_CHECK(forever && after.front() > counts.front() && std::equal(counts.begin() + 1, counts.end(), after.begin() + 1));
	host.finish();
}

namespace {
	// a context of its own window whose queue refuses to signal, so nothing proves its work any more
	void retain_window(int count) {
		for (int i = 0; i < count; ++i) {
			const c_host_scope scope;
			c_context context;
			FGUI_CHECK(initialize_unpaced(context, 2));
			ComPtr<ID3D12Device> device;
			ComPtr<ID3D12CommandQueue> queue;
			// every queue shares the table, the host submits nothing meanwhile
			ComPtr<IDXGIFactory4> factory;
			ComPtr<IDXGIAdapter1> adapter;
			FGUI_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)) == S_OK && factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)) == S_OK);
			FGUI_CHECK(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)) == S_OK);
			const D3D12_COMMAND_QUEUE_DESC direct{ D3D12_COMMAND_LIST_TYPE_DIRECT };
			FGUI_CHECK(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue)) == S_OK);
			UINT calls = 0;
			const c_dx11_hook failing(queue.Get(), { queue_signal }, c_dx11_hook::refuse(1, E_FAIL, calls, true));
			auto& renderer = *context.get_renderer();
			renderer.begin_frame();
			renderer.draw_quad({ 0, 0 }, { 8, 8 }, opaque);
			renderer.end_frame();
			context.shutdown();
			FGUI_CHECK(calls);
		}
	}
}

// 13.4: all modes share eight entries. checked shutdown gives them back, a forgotten frame does not
FGUI_DX12_TEST(hosted_exhaustion_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	const auto eleven_host = make_dx11_host();
	auto& other = *eleven_host;
	const auto target = host.make_target();
	const auto far_target = other.make_target(96, 64);
	c_context eleven;
	FGUI_RESULT(initialize_hosted(eleven, other.config()), ok);
	const auto check_full = [&] {
		c_context hosted, window_context;
		{
			const c_quiet quiet;
			FGUI_CHECK(returns(initialize_hosted(hosted, host.config()), hosted_status::limit_reached) && !hosted.get_renderer());
			const c_host_scope scope;
			FGUI_CHECK(!initialize(window_context, 2) && !window_context.get_renderer());
		}
		c_dx12_watch::get().check();
		other.clear(far_target, background);
		FGUI_RESULT(begin_frame_hosted(eleven, far_target.frame()), ok);
		shared_scene(*eleven.get_renderer());
		FGUI_RESULT(end_frame_hosted(eleven), ok);
		check_scene(other.read(far_target), background);
	};
	const auto check_room = [&] {
		c_dx12_ui hosted(host);
		hosted.start();
		check_shared_scene(host, hosted, target);
		hosted.shutdown();
		const c_host_scope scope;
		c_context window_context;
		FGUI_CHECK(initialize_unpaced(window_context, 2));
		window_context.shutdown();
	};
	const auto forget_ticket = [&](c_dx12_ui& ui) {
		ui.start();
		host.submit(draw(host, ui, target, [&] { ui.quad(red, 0, 0, 9, 9); }));
	};

	// eight with lost tickets, settled in time
	{
		std::vector<std::unique_ptr<c_dx12_ui>> uis;
		for (int i = 0; i < 8; ++i) {
			uis.push_back(std::make_unique<c_dx12_ui>(host));
			forget_ticket(*uis.back());
		}
		check_custody(8, 0);
		check_full();
		host.finish_work();
		for (auto& ui : uis) {
			FGUI_CHECK(ui->shutdown().m_status == hosted_status::unreported);
			ui->idle();
			ui->shutdown();
		}
	}
	check_custody(0, 0);
	FGUI_CHECK(!c_dx12_watch::get().live_total());
	check_room();

	// four of each kind: the windows are retained for good, the hosted ones come back
	retain_window(4);
	check_custody(4, 4);
	// from here on every hosted setup also shows that it leaves the kept windows alone
	{
		std::vector<std::unique_ptr<c_dx12_ui>> uis;
		for (int i = 0; i < 4; ++i) {
			uis.push_back(std::make_unique<c_dx12_ui>(host));
			forget_ticket(*uis.back());
		}
		check_full();
		host.finish_work();
		for (auto& ui : uis) {
			ui->idle();
			ui->shutdown();
		}
	}
	check_custody(4, 4);
	check_room();

	// destroyed without a report they stay until the process ends
	for (int i = 0; i < 4; ++i) {
		c_dx12_ui ui(host);
		forget_ticket(ui);
		FGUI_CHECK(ui.drop().size() == 1);
	}
	host.finish_work();
	check_custody(8, 8);
	check_full();
	check_full();
	FGUI_RESULT(shutdown_hosted(eleven), ok);
	finish(other);
	host.check();
}

// 10.3: every call that asks for the reason, once as the first one to notice. the device only claims to be lost here. for
// shutdowns see hosted_loss_at_shutdown_dx12
FGUI_DX12_TEST(hosted_loss_points_dx12) {
	enum class notice { begin, end, empty_end, after_replay, submitted, unknown, completed, discarded, idle, count };
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	for (int which = 0; which < int(notice::count); ++which) {
		const auto when = notice(which);
		std::printf("noticed by %d\n", which);
		const bool ending = when == notice::end || when == notice::empty_end || when == notice::after_replay;
		c_dx12_ui ui(host, 4), healthy(host);
		ui.start();
		healthy.start();
		auto& context = ui.context();
		ui.renderer().set_frame_stats(true);
		const auto image = ui.image(red);
		const auto unsent = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
		auto sent = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
		auto vague = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
		host.submit(vague);
		host.submit(sent);
		host.finish_work(); // the library never learns that
		const auto never = host.make_fence();
		const UINT64 value = 1;
		ui.unknown(2);
		ui.submitted(1, never.Get(), value);
		auto open = host.record();
		host.clear(open, target, background);
		s_hosted_result begun;
		if (ending) {
			begun = begin_frame_hosted(context, c_dx12_host::frame(open, target));
			FGUI_CHECK(begun);
			watch.open(300000 + which, open.list(), target.m_view);
			if (when != notice::empty_end)
				ui.renderer().draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		}
		const auto before = get_hosted_info(context);

		bool gone = when != notice::after_replay;
		const c_quiet quiet;
		c_dx12_fault reason(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_HUNG), true, [&](void* const*) { return gone; });
		bool armed = !gone;
		const auto lose = [&](void* const*) {
			gone = gone || std::exchange(armed, false);
			return false;
		};
		const c_dx12_fault trigger(native::list, list_draw_indexed, UINT_MAX, 0, false, lose), trigger_plain(native::list, list_draw, UINT_MAX, 0, false, lose);
		{
			// 5.2: a value that is reached proves nothing on a device that does not work
			const c_host_scope scope;
			FGUI_CHECK(never->Signal(value) == S_OK);
		}
		watch.reset_calls();
		s_hosted_result result;
		switch (when) {
		case notice::begin: result = begin_frame_hosted(context, c_dx12_host::frame(open, target)); break;
		case notice::end:
		case notice::empty_end:
		case notice::after_replay:
			watch.set_phase(phase::end);
			result = end_frame_hosted(context);
			watch.set_phase(phase::other);
			FGUI_CHECK(result.m_ticket == begun.m_ticket && !result.m_dropped_instances && !result.m_missing_draws); // 4.1
			if (when != notice::after_replay)
				FGUI_CHECK(!watch.all_calls(native::list));
			else
				FGUI_CHECK(watch.list_calls(list_draw_indexed) + watch.list_calls(list_draw) == 1);
			break;
		case notice::submitted: result = report_submitted(context, ui.ticket(0), host.fence(), value); break;
		case notice::unknown: result = report_submitted(context, ui.ticket(1), nullptr, 0); break;
		case notice::completed: result = report_completed(context, ui.ticket(2)); break;
		case notice::discarded: result = report_discarded(context, ui.ticket(0)); break;
		default: result = report_idle(context);
		}
		const auto lost = [&](const s_hosted_result& each) { return returns(each, hosted_status::device_lost) && each.m_error == DXGI_ERROR_DEVICE_HUNG; };
		FGUI_CHECK(lost(result));
		if (ending) {
			// 4.4: skipped, and the counters show what was drawn before the loss
			s_frame_stats stats{};
			FGUI_CHECK(ui.renderer().get_frame_stats(stats) && stats.m_skipped && !stats.m_submitted && !stats.m_abandoned);
			FGUI_CHECK(stats.m_draw_calls == UINT(when == notice::after_replay) && stats.m_drawn_instances == UINT(when == notice::after_replay));
		}
		FGUI_CHECK(is_device_lost(context));
		// for good, in every call, and before anything else is looked at
		FGUI_CHECK(lost(begin_frame_hosted(context, c_dx12_host::frame(open, target))) && lost(begin_frame_hosted(context, s_hosted_dx12_frame{})));
		for (UINT i = 0; i < 3; ++i)
			FGUI_CHECK(lost(report_submitted(context, ui.ticket(i), host.fence(), value)) && lost(report_submitted(context, ui.ticket(i), nullptr, 0)) &&
				lost(report_completed(context, ui.ticket(i))) && lost(report_discarded(context, ui.ticket(i))));
		FGUI_CHECK(lost(report_idle(context)));
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		gone = false; // it stays that way, even if the device looks fine again
		FGUI_CHECK(lost(begin_frame_hosted(context, c_dx12_host::frame(open, target))) && lost(report_completed(context, ui.ticket(2))) && lost(report_idle(context)));
		FGUI_CHECK(is_device_lost(context) && !ui.renderer().load_image(red.data(), 1, 1));
		gone = true;
		const auto calls = watch.all_calls(native::list);
		ui.renderer().draw_quad({ 0, 0 }, { 9, 9 }, opaque);
		ui.renderer().begin_frame();
		ui.renderer().draw_quad({ 0, 0 }, { 9, 9 }, opaque);
		ui.renderer().end_frame();
		FGUI_CHECK(watch.all_calls(native::list) == calls);
		const auto info = get_hosted_info(context);
		FGUI_CHECK(info.m_unreported == before.m_unreported + (ending ? 1 : 0) && info.m_in_flight == before.m_in_flight && info.m_unknown == before.m_unknown);
		watch.check();
		// a confirmed reason releases everything, reported or not. the lists are closed before that
		host.close(unsent);
		host.close(open);
		host.check();
		for (UINT i = 0; i < 3; ++i)
			watch.resolve(ui.watch_id(i));
		watch.resolve(300000 + which);
		FGUI_CHECK(!is_device_lost(healthy.context()));
		if (which % 2) {
			context.shutdown();
			FGUI_CHECK(!context.get_renderer());
		} else {
			FGUI_RESULT(shutdown_hosted(context), ok);
		}
		watch.check();
		check_custody(1, 0);
		gone = false;
		ui.forget();
		check_shared_scene(host, healthy, target);
		healthy.shutdown();
		ui.start();
		check_shared_scene(host, ui, target);
		ui.shutdown();
	}
	finish(host);
}

// 10.3, the table: a shutdown that nobody told about the loss, with every reason and with everything that can be left
FGUI_DX12_TEST(hosted_loss_at_shutdown_dx12) {
	enum class way { checked, plain, destroyed, count };
	enum class left { nothing, empty, recorded, unknown, sent, count };
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto never = host.make_fence();
	for (const auto& [reason, confirmed] : { std::pair<HRESULT, bool>{ DXGI_ERROR_DEVICE_REMOVED, true }, { DXGI_ERROR_INVALID_CALL, true }, { E_FAIL, false } })
		for (int h = 0; h < int(way::count); ++h)
			for (int w = 0; w < int(left::count); ++w) {
				std::printf("reason 0x%08x, way %d, left %d\n", unsigned(reason), h, w);
				const auto what = left(w);
				auto context = std::make_unique<c_context>();
				FGUI_RESULT(initialize_hosted(*context, host.config()), ok);
				const UINT id = 500000 + w;
				const auto recording = host.record();
				if (what != left::nothing) {
					const auto begun = begin_frame_hosted(*context, c_dx12_host::frame(recording, target));
					FGUI_CHECK(begun);
					watch.open(id, recording.list(), target.m_view);
					if (what != left::empty)
						context->get_renderer()->draw_quad({ 0, 0 }, { 9, 9 }, opaque);
					watch.set_phase(phase::end);
					FGUI_RESULT(end_frame_hosted(*context), ok);
					watch.set_phase(phase::other);
					host.submit(recording);
					host.finish_work(); // the library never learns that
					if (what == left::unknown)
						FGUI_RESULT(report_submitted(*context, begun.m_ticket, nullptr, 0), ok);
					else if (what == left::sent)
						FGUI_RESULT(report_submitted(*context, begun.m_ticket, never.Get(), 1), ok);
				} else {
					host.close(recording);
				}
				const bool unresolved = what > left::empty; // a frame that reached no list holds nothing up
				const bool released = confirmed || !unresolved;
				const auto live = watch.live_total();
				if (released)
					watch.resolve(id);
				{
					const c_quiet quiet;
					const c_dx12_fault claim(native::device, removed_reason, 1, code(reason), true);
					if (way(h) == way::checked) {
						const auto result = shutdown_hosted(*context);
						FGUI_CHECK(returns(result, released ? hosted_status::ok : hosted_status::device_lost));
						FGUI_CHECK(result.m_error == (released ? S_OK : reason) && !context->get_renderer() == released);
						if (!released) {
							FGUI_CHECK(watch.live_total() == live && is_device_lost(*context) && get_hosted_info(*context).m_frame_slots == 3);
							check_custody(1, 0);
						}
					}
					if (way(h) == way::destroyed)
						context.reset();
					else
						context->shutdown();
				}
				watch.check();
				FGUI_CHECK(watch.live_total() == (released ? 0 : live));
				check_custody(!released, !released);
				if (!released) {
					// for the next round: a confirmed reason frees it
					watch.resolve(id);
					const c_quiet quiet;
					const c_dx12_fault claim(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_HUNG), true);
					c_context next;
					FGUI_RESULT(initialize_hosted(next, host.config()), device_lost);
				}
				check_custody(0, 0);
				host.check();
			}
	finish(host);
}

// 10.3 with decision 7: only five reasons prove that nothing runs any more
FGUI_DX12_TEST(hosted_loss_reasons_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	uint32_t forever = 0;
	const std::pair<HRESULT, bool> reasons[] = { { DXGI_ERROR_DEVICE_HUNG, true }, { DXGI_ERROR_DEVICE_REMOVED, true }, { DXGI_ERROR_DEVICE_RESET, true },
		{ DXGI_ERROR_DRIVER_INTERNAL_ERROR, true }, { DXGI_ERROR_INVALID_CALL, true }, { E_FAIL, false }, { DXGI_ERROR_ACCESS_LOST, false } };
	for (const auto& [hr, confirmed] : reasons)
		for (const bool unresolved : { false, true }) {
			std::printf("reason 0x%08x, unresolved %d\n", unsigned(hr), unresolved);
			c_dx12_ui ui(host);
			ui.start();
			const auto image = ui.image(red);
			show(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); }); // resident from here on
			ui.idle();
			const auto recording = host.record();
			ui.begin(recording, target);
			ui.draw(image, 0, 0, 9, 9);
			ui.end();
			host.close(recording);
			if (!unresolved)
				ui.discarded(1);
			const auto id = ui.watch_id(1);
			const auto live = watch.live_total();
			{
				const c_quiet quiet;
				const c_dx12_fault reason(native::device, removed_reason, 1, code(hr), true);
				const auto result = report_idle(ui.context());
				FGUI_CHECK(returns(result, hosted_status::device_lost) && result.m_error == hr);
				if (confirmed)
					watch.resolve(id);
				const bool stays = unresolved && !confirmed;
				if (stays) {
					// the frame still uses it, and nothing can settle that any more
					ui.renderer().unload_image(ui.handle(image));
					watch.check();
					FGUI_CHECK(watch.live_total() == live);
				}
				const auto ended = shutdown_hosted(ui.context());
				FGUI_CHECK(returns(ended, stays ? hosted_status::device_lost : hosted_status::ok));
				if (stays) {
					FGUI_CHECK(ended.m_error == hr && ui.context().get_renderer() && watch.live_total() == live);
					ui.context().shutdown();
					++forever;
					FGUI_CHECK(watch.live_total() > 0);
				}
			}
			FGUI_CHECK(!ui.context().get_renderer());
			check_custody(forever, forever);
			watch.check();
			ui.forget();
		}
	FGUI_CHECK(forever == 2);
	c_dx12_ui ui(host);
	ui.start();
	check_shared_scene(host, ui, target);
	ui.shutdown();
	check_custody(forever, forever); // an unreported frame is never proven, even if the device is fine again
	host.finish();
}

// a real removal in every state. afterwards the adapter gives a new device, which it refuses while anybody holds the old one
FGUI_DX12_TEST(hosted_removed_dx12) {
	auto& watch = c_dx12_watch::get();
	for (int which = 0; which < 8; ++which) {
		std::printf("removed %d\n", which);
		c_dx12_host host;
		const auto target = host.make_target();
		c_dx12_ui ui(host);
		ui.start();
		const auto image = ui.image(red);
		const auto never = host.make_fence();
		auto recording = host.record();
		host.clear(recording, target, background);
		UINT64 value = 0;
		if (which) {
			ui.begin(recording, target);
			ui.draw(image, 0, 0, 96, 64);
			if (which > 1)
				ui.end();
		}
		if (which != 1)
			host.close(recording);
		if (which == 7) {
			// still queued. warp goes on with it after RemoveDevice, until the queue is gone
			host.hold();
			host.execute({ &recording }, true);
			value = host.signal();
			ui.submitted(0, value);
		} else if (which > 2) {
			// it ran, and nobody was told
			host.execute({ &recording }, true);
			host.finish_work();
			value = 1;
			if (which == 3)
				ui.unknown(0);
			else
				ui.submitted(0, never.Get(), value);
		}
		host.remove_device();
		if (which)
			watch.resolve(ui.watch_id(0));
		{
			const c_quiet quiet;
			auto& context = ui.context();
			if (which == 1)
				FGUI_RESULT(end_frame_hosted(context), device_lost);
			if (which == 1) {
				const c_host_scope scope;
				(void)recording.m_list->Close(); // whatever a removed device says
			}
			host.release_queue(); // the last reference, before the library releases
			if (which == 5)
				FGUI_RESULT(report_submitted(context, ui.ticket(0), never.Get(), value), device_lost);
			if (which == 6) {
				// not noticed by any call before the end
				context.shutdown();
			} else {
				const auto next = begin_frame_hosted(context, c_dx12_host::frame(recording, target));
				FGUI_CHECK(returns(next, hosted_status::device_lost) && FAILED(next.m_error) && is_device_lost(context));
				FGUI_CHECK(!ui.renderer().load_image(red.data(), 1, 1));
				FGUI_RESULT(shutdown_hosted(context), ok);
			}
			watch.take_violations(); // a removed device answers Map as it likes
			FGUI_CHECK(!context.get_renderer() && !watch.live_total());
			check_custody(0, 0);
		}
		ui.forget();
		host.drop_messages();
		host.finish();
	}
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	check_shared_scene(host, ui, host.make_target());
	ui.shutdown();
	finish(host);
}

// each allocation after the setup fails once
FGUI_DX12_TEST(hosted_frame_faults_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target(), smooth = host.make_target(96, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
	c_dx12_ui ui(host, 2);
	ui.start();
	auto& context = ui.context();

	// loading: destination, staging memory and its mapping
	for (const HRESULT hr : { E_OUTOFMEMORY, E_FAIL })
		for (const auto& [table, slot] : { std::pair<native, UINT>{ native::device, create_resource }, { native::resource, resource_map } })
			for (UINT nth = 1;; ++nth) {
				FGUI_CHECK(nth < 10);
				const auto live = watch.live_total();
				image_handle image;
				UINT calls = 0;
				{
					const c_quiet quiet;
					const c_dx12_fault fault(table, slot, nth, code(hr));
					image = ui.renderer().load_image(red.data(), 1, 1);
					calls = fault.calls();
				}
				watch.check();
				if (calls < nth) {
					FGUI_CHECK(image);
					ui.renderer().unload_image(image);
					break;
				}
				FGUI_CHECK(!image && watch.live_total() == live && !is_device_lost(context));
			}
	{
		// a font is tried again once a texture is freed
		const c_quiet quiet;
		const auto image = ui.renderer().load_image(red.data(), 1, 1);
		{
			const c_dx12_fault fault(native::device, create_resource, 1, code(E_OUTOFMEMORY));
			FGUI_CHECK(image && !ui.renderer().get_font(L"Verdana", 33));
		}
		FGUI_CHECK(!ui.renderer().get_font(L"Verdana", 33));
		ui.renderer().unload_image(image);
		const auto font = ui.renderer().get_font(L"Verdana", 33);
		FGUI_CHECK(font);
		ui.renderer().unload_font(font);
	}

	// begin: the pipeline of a new pair. no frame, no report, and the slot is free again
	for (int i = 0; i < 4; ++i) {
		const auto recording = host.record();
		auto request = c_dx12_host::frame(recording, smooth);
		request.m_sample_count = 4;
		const c_quiet quiet;
		const c_dx12_fault fault(native::device, create_pipeline, 1, code(E_OUTOFMEMORY));
		const auto result = begin_frame_hosted(context, request);
		FGUI_CHECK(returns(result, hosted_status::failed) && result.m_error == E_OUTOFMEMORY && !result.m_ticket && fault.calls() == 1);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		host.close(recording);
	}
	{
		// the same because the device went: that is what begin says, and nothing is owed either
		c_context lost;
		FGUI_RESULT(initialize_hosted(lost, host.config(1)), ok);
		const auto recording = host.record();
		auto request = c_dx12_host::frame(recording, smooth);
		request.m_sample_count = 4;
		bool gone = false;
		const c_quiet quiet;
		const c_dx12_fault reason(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_RESET), true, [&](void* const*) { return gone; });
		const c_dx12_fault fault(native::device, create_pipeline, 1, code(DXGI_ERROR_DEVICE_REMOVED), true, [&](void* const*) { return gone = true; });
		const auto result = begin_frame_hosted(lost, request);
		FGUI_CHECK(returns(result, hosted_status::device_lost) && result.m_error == DXGI_ERROR_DEVICE_RESET && !result.m_ticket);
		FGUI_CHECK(!get_hosted_info(lost).m_unreported && is_device_lost(lost));
		FGUI_RESULT(end_frame_hosted(lost), no_frame);
		FGUI_RESULT(shutdown_hosted(lost), ok);
		host.close(recording);
	}
	const auto image = ui.image(red);
	check_picture(host, show(host, ui, smooth, [&] { ui.draw(image, 0, 0, 96, 64); }), pixels(96 * 64, red), "pipeline made later");

	// end: the second destination of a texture. transparent in that frame, counted, and exact in the next one
	const auto late = ui.image(blue);
	const auto first = draw(host, ui, target, [&] { ui.draw(late, 0, 0, 40, 40); });
	auto second = host.record();
	host.clear(second, target, background);
	ui.begin(second, target);
	ui.draw(image, 50, 0, 40, 40);
	ui.draw(late, 0, 0, 40, 40);
	{
		const c_quiet quiet;
		const c_dx12_fault fault(native::device, create_resource, 1, code(E_OUTOFMEMORY), true, is_texture);
		ui.end({ { hosted_status::ok, 0, 1 } });
		FGUI_CHECK(fault.calls());
	}
	host.capture(second, target);
	const auto value = host.submit(second);
	ui.submitted(ui.frame(), value);
	host.wait(value);
	check_picture(host, second, ui.picture(ui.frame(), background), "no second destination");
	host.close(first);
	ui.discarded(ui.frame() - 1);
	check_picture(host, show(host, ui, target, [&] { ui.draw(late, 0, 0, 96, 64); }), pixels(96 * 64, blue), "next frame");

	// the same in record_uploads_hosted
	const auto last = ui.image(green);
	host.close(draw(host, ui, target, [&] { ui.draw(last, 0, 0, 9, 9); }));
	auto native_one = host.record();
	host.clear(native_one, target, background);
	ui.begin(native_one, target, hosted_pass::native);
	ui.draw(last, 0, 0, 40, 40);
	{
		const c_quiet quiet;
		const c_dx12_fault fault(native::device, create_resource, 1, code(E_OUTOFMEMORY), true, is_texture);
		watch.set_phase(phase::uploads);
		const auto result = record_uploads_hosted(context, native_one.list());
		watch.set_phase(phase::other);
		// 6.2: the draw is missing, and end counts it
		FGUI_CHECK(returns(result, hosted_status::ok) && !result.m_uploads && fault.calls());
	}
	host.begin_pass(native_one, target);
	FGUI_CHECK(ui.end().m_missing_draws == 1);
	host.end_pass(native_one);
	host.close(native_one);
	ui.idle();
	ui.shutdown();

	// each native allocation of one end that needs them all: a larger instance buffer with its mapping and two more destinations
	const auto wide = host.make_target(129, 129);
	UINT refused = 0;
	for (const bool mapping : { false, true })
		for (UINT nth = 1;; ++nth) {
			FGUI_CHECK(nth < 10);
			ui.start();
			const UINT pair[] = { ui.image(blue), ui.image(green) };
			host.close(draw(host, ui, target, [&] {
				ui.draw(pair[0], 0, 0, 9, 9);
				ui.draw(pair[1], 9, 0, 9, 9);
			}));
			auto recording = host.record();
			host.clear(recording, wide, background);
			ui.begin(recording, wide);
			ui.draw(pair[0], 0, 128, 60, 1);
			ui.draw(pair[1], 60, 128, 60, 1);
			constexpr int count = 128 * 128;
			for (int i = 0; i < count; ++i)
				ui.renderer().draw_quad({ i % 128, i / 128 }, { 1, 1 }, { 1, 0, 0, 1 });
			bool texture = false;
			UINT calls = 0;
			s_hosted_result result;
			{
				const c_quiet quiet;
				const c_dx12_fault fault(mapping ? native::resource : native::device, mapping ? resource_map : create_resource, nth, code(E_OUTOFMEMORY), false, [&](void* const* a) {
					if (++calls == nth)
						texture = !mapping && is_texture(a);
					return true;
				});
				watch.set_phase(phase::end);
				result = end_frame_hosted(ui.context());
				watch.set_phase(phase::other);
			}
			watch.check();
			host.capture(recording, wide);
			const auto id = ui.watch_id(1);
			watch.seal(id);
			const auto done = host.submit(recording);
			host.wait(done);
			const auto picture = host.read(recording);
			const auto drawn = std::count(picture.begin(), picture.end(), red);
			const auto images = std::count(picture.begin(), picture.end(), blue) + std::count(picture.begin(), picture.end(), green);
			const bool hit = calls >= nth;
			std::printf("%s %u: missing %u, dropped %llu\n", mapping ? "Map" : "creation", nth, result.m_missing_draws, static_cast<unsigned long long>(result.m_dropped_instances));
			// 6.2, 7.1: one draw is missing or the end of the instances is, never both, and the frame is ok
			FGUI_CHECK(returns(result, hosted_status::ok) && result.m_missing_draws == UINT(hit && texture) && result.m_uploads == 2 - UINT(hit && texture));
			FGUI_CHECK((result.m_dropped_instances != 0) == (hit && !texture) && images == 120 - 60 * (hit && texture));
			FGUI_CHECK(uint64_t(drawn) + result.m_dropped_instances == count);
			watch.resolve(id);
			watch.resolve(ui.watch_id(0));
			FGUI_RESULT(report_submitted(ui.context(), result.m_ticket, host.fence(), done), ok);
			FGUI_RESULT(report_discarded(ui.context(), ui.ticket(0)), ok);
			FGUI_RESULT(shutdown_hosted(ui.context()), ok);
			ui.forget();
			FGUI_CHECK(!watch.live_total());
			host.check();
			if (!hit)
				break;
			++refused;
		}
	FGUI_CHECK(refused == 4); // buffer, two textures, the mapping
	finish(host);
}

// 10.2: what a dropped context keeps is counted in bytes, by the rules of docs/dx12_completion_design.md 3.1. the watch adds up
// the same objects, whatever came and went before
FGUI_DX12_TEST(hosted_bytes_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto check_bytes = [&](const char* when) {
		const auto stats = get_retention_stats();
		if (stats.m_retained_bytes != watch.live_bytes())
			std::printf("%s: %llu bytes instead of %llu\n", when, static_cast<unsigned long long>(stats.m_retained_bytes), static_cast<unsigned long long>(watch.live_bytes()));
		FGUI_CHECK(stats.m_retained_bytes == watch.live_bytes());
	};
	const std::pair<const char*, std::function<void(c_dx12_ui&)>> histories[] = {
		{ "nothing", [](c_dx12_ui&) {} },
		{ "loads and unloads", [](c_dx12_ui& ui) {
			for (int i = 0; i < 20; ++i)
				ui.unload(ui.image(blue));
			ui.unload(ui.font(30));
		} },
		{ "discarded frames", [&](c_dx12_ui& ui) {
			const auto image = ui.image(blue);
			for (int i = 0; i < 5; ++i) {
				// two frames, so that the second has a destination of its own
				host.close(draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); }));
				host.close(draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); }));
				ui.discarded(ui.frame() - i % 2);
				ui.idle();
			}
			ui.unload(image);
		} },
		{ "sent frames and an unload behind them", [&](c_dx12_ui& ui) {
			const auto image = ui.image(blue);
			auto first = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
			auto second = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
			host.submit(first);
			const auto value = host.submit(second);
			ui.submitted(ui.frame(), value);
			ui.submitted(ui.frame() - 1, value);
			ui.unload(image);
			host.wait(value);
			ui.idle();
		} },
		{ "a larger instance buffer", [&](c_dx12_ui& ui) {
			host.close(draw(host, ui, target, [&] {
				for (int i = 0; i < 20000; ++i)
					ui.renderer().draw_quad({ 0, 0 }, { 1, 1 }, opaque);
				ui.quad(red, 0, 0, 1, 1);
			}));
			ui.discarded(ui.frame());
		} },
		{ "refused loads", [&](c_dx12_ui& ui) {
			const c_quiet quiet;
			for (UINT nth = 1; nth < 4; ++nth) {
				const c_dx12_fault fault(nth < 3 ? native::device : native::resource, nth < 3 ? create_resource : resource_map, nth < 3 ? nth : 1, code(E_OUTOFMEMORY));
				FGUI_CHECK(!ui.renderer().load_image(red.data(), 1, 1) && fault.calls());
			}
		} },
		{ "an image that stays", [&](c_dx12_ui& ui) {
			const auto image = ui.image(green);
			show(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
			ui.idle();
		} }
	};
	std::vector<UINT> kept;
	for (const auto& [name, live_through] : histories) {
		{
			c_dx12_ui ui(host);
			ui.start();
			live_through(ui);
			const auto image = ui.image(red);
			auto recording = draw(host, ui, target, [&] { ui.draw(image, 0, 0, 9, 9); });
			host.hold();
			ui.submitted(ui.frame(), host.submit(recording));
			kept = ui.drop();
		}
		FGUI_CHECK(kept.size() == 1);
		check_custody(1, 1);
		FGUI_CHECK(watch.live_bytes() > 3 * 1024 * 1024); // three instance buffers alone
		check_bytes(name);
		host.finish_work();
		watch.resolve(kept.front());
		c_dx12_ui next(host);
		next.start();
		FGUI_CHECK(!get_retention_stats().m_retained_bytes);
		next.shutdown();
	}
	finish(host);
}

// a host that does anything it may, in an order nobody thought of. repeatable: the numbers come from a fixed seed
FGUI_DX12_TEST(hosted_sequences_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	uint32_t seed = 20261222;
	const auto roll = [&](uint32_t sides) {
		seed = seed * 1664525 + 1013904223;
		return (seed >> 16) % sides;
	};
	struct s_job {
		UINT m_frame;
		s_recording m_early, m_recording;
		pixels m_expected;
		UINT64 m_gate = 0, m_value = 0;
		bool m_sent = false, m_finished = false, m_checked = false;
	};
	constexpr rgba colors[] = { red, green, blue, yellow, white, { 255, 0, 255, 255 }, { 0, 255, 255, 255 }, { 120, 60, 30, 255 } };
	UINT counts[8]{};
	const auto targets = [&] {
		std::vector<s_dx12_target> made;
		for (int i = 0; i < 4; ++i)
			made.push_back(host.make_target());
		return made;
	}();
	for (int run = 0; run < 48; ++run) {
		c_dx12_ui ui(host, 1 + run % 5);
		ui.start();
		std::vector<UINT> images;
		std::vector<s_job> jobs;
		const auto finished = [&](s_job& job) {
			job.m_finished = true;
			if (!job.m_checked)
				compare("sequence", host.read(job.m_recording), job.m_expected, 96, 64);
			job.m_checked = true;
			++counts[6];
		};
		const auto pick = [&](const std::function<bool(const s_job&)>& fits) -> s_job* {
			std::vector<s_job*> found;
			for (auto& job : jobs)
				if (fits(job))
					found.push_back(&job);
			return found.empty() ? nullptr : found[roll(UINT(found.size()))];
		};
		const auto open_next = [&] {
			s_job* next = nullptr;
			for (auto& job : jobs)
				if (job.m_sent && !job.m_finished && (!next || job.m_gate < next->m_gate))
					next = &job;
			if (next) {
				host.open(next->m_gate);
				host.wait(next->m_value);
				finished(*next);
			}
			return next != nullptr;
		};
		const auto drop_unsent = [&] {
			for (auto& job : jobs)
				if (!job.m_sent) {
					host.close(job.m_early);
					host.close(job.m_recording);
					job.m_sent = job.m_finished = true;
				}
		};
		for (int step = 0; step < 70; ++step) {
			switch (roll(12)) {
			case 0:
			case 1:
				if (images.size() < 5)
					images.push_back(ui.image(colors[roll(UINT(std::size(colors)))]));
				break;
			case 2:
				if (!images.empty()) {
					const auto at = roll(UINT(images.size()));
					ui.unload(images[at]);
					images.erase(images.begin() + at);
				}
				break;
			case 3:
			case 4:
			case 5:
			case 6: {
				s_job job;
				job.m_early = host.record();
				job.m_recording = host.record();
				const auto& target = targets[roll(4)];
				host.clear(job.m_recording, target, background);
				const bool native_pass = roll(3) == 0;
				auto named = target;
				if (native_pass)
					named.m_view = {}; // 4.2: ignored there
				if (!ui.begin(job.m_recording, named, native_pass ? hosted_pass::native : hosted_pass::none)) {
					host.close(job.m_early);
					host.close(job.m_recording);
					++counts[0];
					break;
				}
				const auto paint = [&] {
					for (auto left = roll(4); left > 0; --left) {
						const int x = int(roll(60)), y = int(roll(40));
						if (images.empty() || roll(4) == 0)
							ui.quad(colors[roll(UINT(std::size(colors)))], x, y, 1 + int(roll(36)), 1 + int(roll(24)));
						else
							ui.draw(images[roll(UINT(images.size()))], x, y, 1 + int(roll(36)), 1 + int(roll(24)));
					}
				};
				paint();
				if (native_pass && roll(4)) {
					ui.uploads(roll(2) ? job.m_early : job.m_recording);
					paint();
					if (roll(3) == 0)
						ui.uploads(job.m_recording);
				}
				if (native_pass)
					host.begin_pass(job.m_recording, target);
				const bool abandoned = roll(7) == 0;
				if (abandoned)
					ui.abandon();
				else
					ui.end();
				if (native_pass)
					host.end_pass(job.m_recording);
				host.capture(job.m_recording, target);
				job.m_frame = ui.frame();
				job.m_expected = abandoned ? pixels(96 * 64, background) : ui.picture(job.m_frame, background);
				jobs.push_back(std::move(job));
				++counts[1];
				break;
			}
			case 7:
			case 8:
				if (auto* job = pick([](const s_job& each) { return !each.m_sent; })) {
					job->m_gate = host.hold();
					host.execute({ &job->m_early, &job->m_recording });
					job->m_value = host.signal();
					job->m_sent = true;
					const auto say = roll(6);
					if (say == 0)
						ui.unknown(job->m_frame);
					else if (say < 5)
						ui.submitted(job->m_frame, job->m_value);
					++counts[2];
				}
				break;
			case 9:
				if (auto* job = pick([](const s_job& each) { return !each.m_sent; }); job && roll(2)) {
					host.close(job->m_early);
					host.close(job->m_recording);
					job->m_sent = job->m_finished = true;
					ui.discarded(job->m_frame);
					++counts[3];
				} else {
					open_next();
				}
				break;
			case 10:
				// reports that come late, twice or not at all fit in
				if (auto* job = pick([](const s_job& each) { return each.m_checked || (each.m_sent && !each.m_finished); })) {
					if (job->m_finished && roll(2))
						ui.completed(job->m_frame);
					else if (roll(3))
						ui.submitted(job->m_frame, job->m_value);
					else
						ui.unknown(job->m_frame);
				}
				break;
			default:
				switch (roll(5)) {
				case 0:
					ui.shutdown(); // refused, or a new lifetime
					if (!ui.context().get_renderer()) {
						drop_unsent();
						while (open_next()) {}
						jobs.clear();
						images.clear();
						ui.start();
						++counts[4];
					}
					break;
				case 1:
					drop_unsent();
					while (open_next()) {}
					ui.idle();
					++counts[5];
					break;
				default:
					open_next();
				}
			}
			FGUI_CHECK(watch.live(made::texture) <= (5 + 5) * 6);
		}
		drop_unsent();
		while (open_next()) {}
		host.finish_work();
		ui.idle();
		if (ui.blocking()) { // an unknown fence value is still there
			host.finish_work();
			ui.idle();
		}
		// everything has settled: what is resident is there once, nothing else is
		UINT resident = 0;
		for (const auto image : images)
			resident += !ui.pending(image);
		FGUI_CHECK(watch.live(made::texture) >= resident && watch.live(made::texture) <= images.size());
		ui.shutdown();
		FGUI_CHECK(!watch.live_total());
		host.check();
	}
	std::printf("refused %u, frames %u, sent %u, discarded %u, lifetimes %u, idle %u, compared %u\n", counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], counts[6]);
	FGUI_CHECK(counts[0] > 40 && counts[1] > 400 && counts[2] > 200 && counts[3] > 20 && counts[4] > 5 && counts[5] > 20 && counts[6] > 200);
	finish(host);
}

// contexts that are still there when the process ends, in the states that nothing can settle any more
FGUI_DX12_TEST(hosted_exit_dx12) {
	static c_context forgotten[4]; // destroyed after main
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto never = host.make_fence();
	for (int i = 0; i < 4; ++i) {
		FGUI_RESULT(initialize_hosted(forgotten[i], host.config()), ok);
		auto recording = host.record();
		const auto begun = begin_frame_hosted(forgotten[i], c_dx12_host::frame(recording, target));
		FGUI_CHECK(begun);
		watch.open(400000 + i, recording.list(), target.m_view);
		shared_scene(*forgotten[i].get_renderer());
		if (i == 0) {
			host.close(recording);
			continue; // still open
		}
		watch.set_phase(phase::end);
		FGUI_RESULT(end_frame_hosted(forgotten[i]), ok);
		watch.set_phase(phase::other);
		host.wait(host.submit(recording));
		if (i == 2)
			FGUI_RESULT(report_submitted(forgotten[i], begun.m_ticket, nullptr, 0), ok);
		if (i == 3)
			FGUI_RESULT(report_submitted(forgotten[i], begun.m_ticket, never.Get(), 1), ok);
	}
	check_custody(4, 0);
	host.finish_work();
	host.check();
}
