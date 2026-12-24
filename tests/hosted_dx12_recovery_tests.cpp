#include "hosted_dx12_cases.h"
#include "unpaced.h"
#include <thread>

// hosted d3d12: starting over after a device loss, docs/hosted_rendering_design.md 10.3. d3d12 gives an adapter no new device while
// anybody holds the lost one, so what a dropped context left behind has to go by the next hosted setup, although that one fails
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	// the setup of a host that has not noticed the loss yet
	void refuse_lost(const c_dx12_host& host, HRESULT reason = DXGI_ERROR_DEVICE_REMOVED) {
		const c_quiet quiet;
		c_context context;
		const auto result = initialize_hosted(context, host.config());
		FGUI_CHECK(returns(result, hosted_status::device_lost) && !result.m_ticket);
		if (result.m_error != reason)
			std::printf("reason 0x%08x\n", unsigned(result.m_error));
		FGUI_CHECK(result.m_error == reason && !context.get_renderer() && get_render_mode(context) == render_mode::none);
	}

	// one closed and executed frame, which the caller reports
	UINT64 send(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target) {
		const auto image = ui.image(red);
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		ui.draw(image, 0, 0, 96, 64);
		ui.end();
		host.capture(recording, target);
		return host.submit(recording);
	}

	// everything that the host itself holds, a texture keeps its device as well
	void leave(c_dx12_host& host, s_dx12_target& target) {
		{
			const c_host_scope scope;
			target.m_texture.Reset();
		}
		host.drop_messages();
		host.finish();
	}

	// a new device on the adapter, a new context and exact pixels
	void start_over() {
		c_dx12_host host;
		c_dx12_ui ui(host);
		ui.start();
		check_shared_scene(host, ui, host.make_target());
		ui.shutdown();
		finish(host);
	}
}

FGUI_DX12_TEST(hosted_start_over_dx12) {
	enum class left { finished, unreported, unknown, queued, count };
	auto& watch = c_dx12_watch::get();
	for (int which = 0; which < int(left::count); ++which)
		for (const bool destroyed : { false, true }) {
			const auto state = left(which);
			std::printf("left %d, destroyed %d\n", which, destroyed);
			c_dx12_host host;
			auto target = host.make_target();
			auto ui = std::make_unique<c_dx12_ui>(host);
			ui->start();
			host.hold();
			const auto value = send(host, *ui, target);
			if (state == left::unknown)
				ui->unknown(0);
			else if (state != left::unreported)
				ui->submitted(0, value);
			const auto id = ui->watch_id(0);
			if (!destroyed)
				FGUI_CHECK(ui->drop().size() == 1);
			ui.reset();
			watch.check();
			check_custody(1, 1);

			if (state != left::queued) {
				host.open();
				host.wait(value);
			}
			host.check();
			host.remove_device();
			host.release_queue();
			watch.resolve(id);
			refuse_lost(host);
			leave(host, target);
			start_over(); // also shows that no entry and no object is left
		}

	// every entry at once, dropped on other threads
	c_dx12_host host;
	auto target = host.make_target();
	std::vector<UINT> kept;
	for (int i = 0; i < 8; ++i) {
		c_dx12_ui ui(host);
		ui.start();
		(void)send(host, ui, target);
		const c_host_scope scope;
		std::thread([&] { kept.push_back(ui.drop().at(0)); }).join();
	}
	host.finish_work();
	check_custody(8, 8);
	host.remove_device();
	host.release_queue();
	for (const auto id : kept)
		watch.resolve(id);
	refuse_lost(host);
	leave(host, target);
	start_over();
}

// decision 7: another reason proves nothing, so the entry stays until its point or a confirmed reason says more
FGUI_DX12_TEST(hosted_unconfirmed_entry_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto claim = [](HRESULT reason) {
		return std::make_unique<c_dx12_fault>(native::device, removed_reason, 1, UINT64(UINT(reason)), true);
	};
	std::vector<UINT> forever;
	for (const HRESULT reason : { E_FAIL, DXGI_ERROR_ACCESS_LOST, DXGI_ERROR_NOT_FOUND })
		for (const bool reported : { true, false }) {
			std::printf("reason 0x%08x, reported %d\n", unsigned(reason), reported);
			UINT id = 0;
			UINT64 value = 0;
			{
				c_dx12_ui ui(host);
				ui.start();
				host.hold();
				value = send(host, ui, target);
				if (reported)
					ui.submitted(0, value);
				id = ui.drop().at(0);
			}
			const auto count = uint32_t(forever.size()) + 1;
			const auto live = watch.live_total();
			for (const bool passed : { false, true }) {
				if (passed) {
					host.open();
					host.wait(value);
				}
				const auto fault = claim(reason);
				for (int i = 0; i < 2; ++i)
					refuse_lost(host, reason);
				check_custody(count, count);
				FGUI_CHECK(watch.live_total() == live);
				host.check();
			}
			if (!reported) {
				forever.push_back(id);
				continue;
			}
			// the device answers normally again, and the point has passed
			watch.resolve(id);
			c_dx12_ui next(host);
			next.start();
			check_custody(count, count - 1);
			next.shutdown();
		}

	// a confirmed reason settles those that nobody can report any more
	for (const auto id : forever)
		watch.resolve(id);
	{
		const auto fault = claim(DXGI_ERROR_DEVICE_HUNG);
		refuse_lost(host, DXGI_ERROR_DEVICE_HUNG);
	}
	check_custody(0, 0);
	c_dx12_ui ui(host);
	ui.start();
	check_shared_scene(host, ui, target);
	ui.shutdown();
	finish(host);
}

// each entry is judged by its own device, not by the one that the setup brought
FGUI_DX12_TEST(hosted_healthy_entry_dx12) {
	c_dx12_host host, other(c_dx12_host::kind::independent);
	auto& watch = c_dx12_watch::get();
	auto target = host.make_target();
	const auto far_target = other.make_target();
	c_dx12_ui active(other);
	active.start();

	auto recording = other.record();
	UINT healthy = 0, lost = 0;
	UINT64 value = 0;
	{
		c_dx12_ui ui(other), gone(host);
		ui.start();
		gone.start();
		const auto image = ui.image(blue);
		other.clear(recording, far_target, background);
		ui.begin(recording, far_target);
		ui.draw(image, 0, 0, 96, 64);
		ui.end();
		other.capture(recording, far_target);
		other.hold();
		value = other.submit(recording);
		ui.submitted(0, value);
		(void)send(host, gone, target);
		healthy = ui.drop().at(0);
		lost = gone.drop().at(0);
	}
	check_custody(3, 2);
	host.finish_work();
	host.remove_device();
	host.release_queue();
	watch.resolve(lost);
	refuse_lost(host);
	refuse_lost(host);
	watch.check(); // the healthy frame is unresolved, so any release of its objects is noted
	check_custody(2, 1);
	leave(host, target);
	{
		// the adapter gives a new device while the other one is still kept
		c_dx12_host next;
		c_dx12_ui ui(next);
		ui.start();
		check_custody(3, 1);
		check_shared_scene(next, ui, next.make_target());
		ui.shutdown();
		next.finish();
	}
	check_custody(2, 1);
	other.open();
	other.wait(value);
	compare("healthy", other.read(recording), pixels(96 * 64, blue), 96, 64);
	other.check();
	check_shared_scene(other, active, far_target);
	active.shutdown();
	watch.resolve(healthy);
	active.start(); // its point has passed
	check_custody(1, 0);
	active.shutdown();
	finish(other);
}

// a window belongs to its thread and to the window modes. a hosted setup leaves it alone, also when its device is lost
FGUI_DX12_TEST(hosted_lost_beside_window_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	auto target = host.make_target();
	{
		// its queue refuses to signal, so nothing proves its work. the test makes sure that it is done
		const c_host_scope scope;
		ComPtr<ID3D12CommandQueue> queue;
		{
			c_context context;
			FGUI_CHECK(initialize_unpaced(context, 2));
			const c_dx11_hook failing(host.queue(), { queue_signal }, [&](const std::function<HRESULT()>&, void* const* a) {
				queue = static_cast<ID3D12CommandQueue*>(a[0]);
				return E_FAIL;
			});
			auto& renderer = *context.get_renderer();
			renderer.begin_frame();
			renderer.draw_quad({ 0, 0 }, { 8, 8 }, opaque);
			renderer.end_frame();
			context.shutdown();
		}
		const auto fence = host.make_fence();
		FGUI_CHECK(queue && queue->Signal(fence.Get(), 1) == S_OK && fence->SetEventOnCompletion(1, nullptr) == S_OK);
	}
	check_custody(1, 1);
	const auto kept_windows = count_windows();
	UINT id = 0;
	{
		c_dx12_ui ui(host);
		ui.start();
		(void)send(host, ui, target);
		id = ui.drop().at(0);
	}
	check_custody(2, 2);
	host.finish_work();
	host.remove_device();
	host.release_queue();
	watch.resolve(id);
	refuse_lost(host);
	watch.check(); // no call that touches a window
	check_custody(1, 1);
	// d3d12 has one object for equal root signatures, so the window holds that one too
	const auto roots = watch.live(made::root);
	if (watch.live_total() != roots || count_windows() != kept_windows)
		std::printf("%u objects with %u root signatures, %u windows instead of %u\n", watch.live_total(), roots, count_windows(), kept_windows);
	FGUI_CHECK(roots <= 1 && watch.live_total() == roots && kept_windows == 1 && count_windows() == 1);
	leave(host, target);
	{
		// the next window on this thread collects the older one
		const c_host_scope scope;
		c_context context;
		FGUI_CHECK(initialize_unpaced(context, 2));
		check_custody(1, 0);
		context.shutdown();
	}
	FGUI_CHECK(!count_windows() && !watch.live_total());
	start_over();
}

// 10.2: the windows that standalone contexts left belong to their thread. hosted setups leave them alone while their work is
// unproven, once it is proven, and when they fill the table
FGUI_DX12_TEST(hosted_beside_window_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto gate = host.make_fence(), passed = host.make_fence();
	std::vector<ComPtr<ID3D12CommandQueue>> queues;
	const auto leave_window = [&](UINT64 value) {
		const c_host_scope scope;
		ComPtr<ID3D12CommandQueue> queue;
		c_context context;
		{
			const c_dx11_hook spy(host.queue(), { queue_signal }, [&](const std::function<HRESULT()>& native, void* const* a) {
				queue = static_cast<ID3D12CommandQueue*>(a[0]);
				return native();
			});
			FGUI_CHECK(initialize_unpaced(context, 2));
			context.get_renderer()->begin_frame();
			context.get_renderer()->draw_quad({ 0, 0 }, { 8, 8 }, opaque);
			context.get_renderer()->end_frame();
		}
		FGUI_CHECK(queue && queue->Wait(gate.Get(), value) == S_OK);
		// it signals its last point and cannot wait for it, so the point passes later
		UINT calls = 0;
		const c_dx11_hook failing(host.fence(), { fence_event }, c_dx11_hook::refuse(1, E_OUTOFMEMORY, calls, true));
		context.shutdown();
		FGUI_CHECK(calls);
		queues.push_back(queue);
	};
	const auto pass = [&](UINT64 value) {
		const c_host_scope scope;
		FGUI_CHECK(gate->Signal(value) == S_OK && queues.back()->Signal(passed.Get(), value) == S_OK && passed->SetEventOnCompletion(value, nullptr) == S_OK);
	};
	const auto check_untouched = [&](UINT windows, bool proven) {
		const auto bytes = get_retention_stats().m_retained_bytes;
		check_custody(windows, windows);
		if (windows < 8) {
			c_dx12_ui ui(host);
			ui.start();
			check_custody(windows + 1, windows);
			check_shared_scene(host, ui, target);
			ui.shutdown();
		} else {
			const c_quiet quiet;
			c_context context;
			for (int i = 0; i < 2; ++i)
				FGUI_CHECK(returns(initialize_hosted(context, host.config()), hosted_status::limit_reached) && !context.get_renderer());
		}
		watch.check();
		if (proven) {
			// one that is refused for a lost device collects as well, but no window
			const c_quiet quiet;
			c_context context;
			const c_dx12_fault claim(native::device, removed_reason, 1, UINT64(UINT(DXGI_ERROR_DEVICE_HUNG)), true);
			FGUI_RESULT(initialize_hosted(context, host.config()), device_lost);
		}
		watch.check(); // no window and no wait call
		check_custody(windows, windows);
		FGUI_CHECK(count_windows() == windows && get_retention_stats().m_retained_bytes == bytes && bytes);
	};
	leave_window(1);
	check_untouched(1, false);
	pass(1);
	check_untouched(1, true);
	// a standalone setup collects that one, so these stay unproven until all eight are there
	for (UINT i = 1; i <= 8; ++i)
		leave_window(2);
	check_untouched(8, false);
	pass(2);
	for (const auto& queue : queues) {
		const c_host_scope scope;
		const auto done = host.make_fence();
		FGUI_CHECK(queue->Signal(done.Get(), 1) == S_OK && done->SetEventOnCompletion(1, nullptr) == S_OK);
	}
	check_untouched(8, true);

	// the next window on this thread finds them all proven
	{
		const c_host_scope scope;
		queues.clear();
		c_context context;
		FGUI_CHECK(initialize_unpaced(context, 2));
		check_custody(1, 0);
		FGUI_CHECK(count_windows() == 1);
		context.shutdown();
	}
	FGUI_CHECK(!count_windows());
	finish(host);
}

// 10.1: who collects what a dropped context left. only a hosted or standalone setup that gets as far as its own entry
FGUI_DX12_TEST(hosted_collectors_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto eleven_host = make_dx11_host(true);
	auto chain = host.make_swapchain(96, 64);
	c_dx12_ui other(host);
	other.start();
	const auto image = other.image(blue);
	for (const bool by_window : { false, true }) {
		UINT id = 0;
		{
			c_dx12_ui ui(host);
			ui.start();
			const auto value = send(host, ui, target);
			ui.submitted(0, value);
			host.hold();
			auto recording = host.record();
			ui.begin(recording, target);
			ui.quad(red, 0, 0, 9, 9);
			ui.end();
			ui.submitted(1, host.submit(recording));
			id = ui.drop().at(0);
		}
		host.finish_work(); // proven from here on
		const auto stays = [&](const char* what) {
			std::puts(what);
			watch.check();
			check_custody(2, 1);
		};
		stays("nothing");

		c_context empty, tiny(s_context_config{ 0 });
		{
			const c_quiet quiet;
			FGUI_RESULT(initialize_hosted(empty, s_hosted_dx12_config{}), invalid_argument);
			FGUI_RESULT(initialize_hosted(empty, host.config(0)), invalid_argument);
			FGUI_RESULT(initialize_hosted(empty, host.config(3, DXGI_FORMAT_UNKNOWN)), invalid_argument);
			FGUI_RESULT(initialize_hosted(tiny, host.config()), invalid_argument);
			FGUI_RESULT(initialize_hosted(empty, host.config(3, DXGI_FORMAT_R8_UNORM)), unsupported_format);
			FGUI_RESULT(initialize_hosted(empty, host.config(3, DXGI_FORMAT_R8G8B8A8_UNORM, 3)), unsupported_format);
			FGUI_RESULT(initialize_hosted(other.context(), host.config()), already_initialized);
			const c_dx12_fault older(native::device, check_feature, 1, UINT64(UINT(E_INVALIDARG)), true);
			FGUI_RESULT(initialize_hosted(empty, host.config()), unsupported_device);
		}
		stays("refused setups");
		show(host, other, target, [&] { other.draw(image, 0, 0, 9, 9); });
		other.idle();
		stays("frames and reports of another context");
		other.shutdown();
		watch.check();
		check_custody(1, 1);
		{
			const c_host_scope scope;
			FGUI_CHECK(initialize(empty, 2, chain.Get(), host.queue()));
			empty.get_renderer()->wait_for_gpu();
			empty.shutdown();
			FGUI_CHECK(initialize_dx11(empty, 2, eleven_host->swapchain()));
			empty.shutdown();
			FGUI_RESULT(initialize_hosted(empty, eleven_host->config()), ok);
			FGUI_RESULT(shutdown_hosted(empty), ok);
		}
		watch.check();
		check_custody(1, 1);

		watch.resolve(id);
		if (by_window) {
			const c_host_scope scope;
			FGUI_CHECK(initialize_unpaced(empty, 2));
			empty.shutdown();
		} else {
			FGUI_CHECK(initialize_hosted(empty, host.config()) && shutdown_hosted(empty));
		}
		check_custody(0, 0);
		FGUI_CHECK(!watch.live_total());
		other.start();
		(void)other.image(blue);
	}
	other.shutdown();
	{
		const c_host_scope scope;
		chain.Reset();
	}
	finish(*eleven_host);
	finish(host);
}
