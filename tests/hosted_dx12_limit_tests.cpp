#include "hosted_dx12_cases.h"
#include "../flashgui/dx12_backend.h"
#include "../flashgui/dx12_hosted_backend.h"
#include "../flashgui/resources.h"
#include "unpaced.h"
#include <flashgui_dx11.h>
#include <memory>

using namespace fgui;
using namespace fgui::tests;

namespace {
	s_context_status status(c_dx12_ui& ui) {
		auto& watch = c_dx12_watch::get();
		const auto asked = watch.all_calls(native::device) + watch.all_calls(native::fence);
		const auto result = get_context_status(ui.context());
		FGUI_CHECK(watch.all_calls(native::device) + watch.all_calls(native::fence) == asked);
		return result;
	}

	void check_refusals(c_dx12_ui& ui, uint64_t count, capacity_limit last) {
		const auto s = status(ui);
		if (s.m_rejections != count || s.m_last_rejection != last)
			std::printf("%llu refusals, last %d instead of %llu, %d\n", static_cast<unsigned long long>(s.m_rejections), int(s.m_last_rejection), static_cast<unsigned long long>(count), int(last));
		FGUI_CHECK(s.m_rejections == count && s.m_last_rejection == last && s.m_state == context_state::healthy && !s.m_uploads_stopped);
	}

	s_context_config limited(uint64_t bytes) {
		s_context_config config;
		config.m_memory_limit = bytes;
		return config;
	}

	image_handle load(c_dx12_ui& ui, UINT size = 4) {
		const pixels texels(size_t(size) * size, red);
		return ui.renderer().load_image(texels.front().data(), size, size);
	}

	// a refused one says so on stderr
	bool font(c_dx12_ui& ui, int size) {
		const c_quiet quiet;
		return ui.renderer().measure_text("H", L"Verdana", size).x > 0;
	}

	c_dx12_hosted_backend& backend_of(c_dx12_ui& ui) {
		return dynamic_cast<c_dx12_hosted_backend&>(*s_backend_access::get(ui.context().get_renderer()));
	}

	// its limit cannot be known before the images are there. the inventory is a private base
	s_byte_account& account_of(c_dx12_ui& ui) { return (s_byte_account&)backend_of(ui); }

	// windows made on this thread, also those that are gone again
	class c_window_watch {
	public:
		c_window_watch() : m_hook(SetWindowsHookExW(WH_CBT, seen, nullptr, GetCurrentThreadId())) {
			m_made = 0;
			FGUI_CHECK(m_hook);
		}
		~c_window_watch() { UnhookWindowsHookEx(m_hook); }
		c_window_watch(const c_window_watch&) = delete;
		c_window_watch& operator=(const c_window_watch&) = delete;
		static UINT made() { return m_made; }
	private:
		static LRESULT CALLBACK seen(int code, WPARAM w, LPARAM l) {
			m_made += code == HCBT_CREATEWND;
			return CallNextHookEx(nullptr, code, w, l);
		}

		static inline UINT m_made = 0;
		HHOOK m_hook;
	};

	// the bytes of a context with nothing loaded, and what one small image adds until its copy is done
	struct s_costs { uint64_t m_setup, m_image, m_resident; };
	s_costs measure(c_dx12_host& host, const s_dx12_target& target) {
		c_dx12_ui ui(host);
		ui.start();
		ui.loose();
		s_costs costs{ status(ui).m_bytes };
		const auto image = load(ui);
		costs.m_image = status(ui).m_bytes - costs.m_setup;
		show(host, ui, target, [&] { ui.renderer().draw_image(image, { 0, 0 }, { 8, 8 }); });
		ui.idle();
		costs.m_resident = status(ui).m_bytes - costs.m_setup;
		ui.shutdown();
		FGUI_CHECK(costs.m_setup && costs.m_resident && costs.m_image > costs.m_resident);
		return costs;
	}
}

// a setup that does not fit leaves nothing, exactly enough is enough
FGUI_DX12_TEST(hosted_limit_setup_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const auto costs = measure(host, target);
	auto& watch = c_dx12_watch::get();
	uint64_t refused = 0;

	// the bytes of everything a setup creates, before it exists. nothing goes again before the setup ends
	uint64_t created = 0;
	const auto device = host.device();
	const c_dx12_fault resources(native::device, create_resource, 1, 0, true, [&](void* const* a) {
		const c_host_scope scope;
		created += device->GetResourceAllocationInfo(0, 1, static_cast<const D3D12_RESOURCE_DESC*>(a[3])).SizeInBytes;
		return false;
	});
	const c_dx12_fault heaps(native::device, create_descriptors, 1, 0, true, [&](void* const* a) {
		const c_host_scope scope;
		const auto& desc = *static_cast<const D3D12_DESCRIPTOR_HEAP_DESC*>(a[1]);
		created += UINT64(desc.NumDescriptors) * device->GetDescriptorHandleIncrementSize(desc.Type);
		return false;
	});
	for (const uint64_t bytes : { uint64_t(1), uint64_t(64 * 1024), costs.m_setup / 2, costs.m_setup - 1 }) {
		for (int i = 0; i < 9; ++i) {
			c_context context(limited(bytes));
			created = 0;
			FGUI_RESULT(initialize_hosted(context, host.config()), limit_reached);
			FGUI_CHECK(created <= bytes);
			FGUI_CHECK(!context.get_renderer() && get_context_status(context).m_state == context_state::inactive);
			++refused;
		}
		FGUI_CHECK(!watch.live_total() && get_retention_stats().m_rejections == refused && get_retention_stats().m_last_rejection == capacity_limit::context_bytes);
		check_custody(0, 0);
	}
	c_dx12_ui ui(host, 3, DXGI_FORMAT_R8G8B8A8_UNORM, 1, limited(costs.m_setup));
	created = 0;
	ui.start();
	FGUI_CHECK(created == costs.m_setup);
	show(host, ui, target, [&] { ui.quad(red, 0, 0, 9, 9); });
	check_refusals(ui, 0, capacity_limit::none);
	ui.shutdown();
	finish(host);
}

// images, fonts, second copies and heaps are refused. begin, end, reports and shutdown go on as if nothing had happened
FGUI_DX12_TEST(hosted_limit_dx12) {
	c_dx12_host host;
	const auto target = host.make_target(129, 129);
	const auto costs = measure(host, target);
	auto& watch = c_dx12_watch::get();
	c_dx12_ui ui(host, 3, DXGI_FORMAT_R8G8B8A8_UNORM, 1, limited(costs.m_setup + costs.m_image));
	ui.start();
	ui.loose();
	const auto image = load(ui);
	FGUI_CHECK(image);
	const auto created = watch.created();
	FGUI_CHECK(!load(ui) && !font(ui, 19) && watch.created() == created);
	check_refusals(ui, 2, capacity_limit::context_bytes);

	// the first frame takes the only copy, the second needs its own as long as nobody has reported the first
	const auto draw_image = [&] { ui.renderer().draw_image(image, { 0, 0 }, { 8, 8 }); };
	const auto frame = [&](const std::function<void()>& draw, uint32_t missing) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		draw();
		const auto result = ui.end(c_dx12_ui::s_expected{ hosted_status::ok, missing ? 0u : 1u, missing });
		FGUI_CHECK(!result.m_dropped_instances);
		host.capture(recording, target);
		return recording;
	};
	const auto first = frame(draw_image, 0);
	// a clip of its own makes it another command, each of them is missing
	const auto second = frame([&] {
		draw_image();
		ui.renderer().push_clip_rect({ 0, 0 }, { 4, 4 });
		draw_image();
		ui.renderer().pop_clip_rect();
	}, 2);
	FGUI_CHECK(watch.created() == created);
	check_refusals(ui, 3, capacity_limit::context_bytes);
	ui.submitted(0, host.submit(first));
	const auto value = host.submit(second);
	ui.submitted(1, value);
	host.wait(value);
	FGUI_CHECK(host.read(first).front() == red && host.read(second).front() == background);
	ui.idle();

	// the prefix, frame after frame, and no line for each of them
	const auto many = [&] {
		for (int i = 0; i < 128 * 128; ++i)
			ui.renderer().draw_quad({ i % 128, i / 128 }, { 1, 1 }, opaque);
	};
	UINT lines = 0;
	const auto before = watch.created();
	for (int i = 0; i < 6; ++i) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		many();
		const auto result = ui.end();
		host.capture(recording, target);
		const auto done = host.submit(recording);
		host.wait(done);
		ui.submitted(ui.frame(), done);
		const auto picture = host.read(recording);
		const auto drawn = size_t(std::count_if(picture.begin(), picture.end(), [](const rgba& pixel) { return pixel != background; }));
		FGUI_CHECK(result.m_dropped_instances && drawn && drawn + result.m_dropped_instances == 128 * 128);
		if (!i)
			lines = watch.debug_lines();
	}
	FGUI_CHECK(watch.debug_lines() == lines && watch.created() == before);
	check_refusals(ui, 9, capacity_limit::context_bytes);
	ui.shutdown();
	finish(host);
}

// only the last two indices exceed the slot. a mixed list has no drawable prefix
FGUI_DX12_TEST(hosted_indexed_limit_dx12) {
	constexpr size_t heap = 1024 * 1024;
	constexpr int columns = 253, rows = 74;
	constexpr size_t tile = 4 * sizeof(s_pointf) + 6 * sizeof(uint32_t);
	constexpr size_t bytes = 2 * sizeof(s_shape_instance) + columns * rows * tile;
	static_assert(bytes == heap + 8 && bytes - tile == heap - 48);

	c_dx12_host host;
	const auto target = host.make_target(256, 80);
	c_dx12_ui ui(host, 1, target.m_format, 1, limited(2 * heap));
	ui.start();
	ui.loose();
	ui.renderer().set_frame_stats(true);
	auto& watch = c_dx12_watch::get();
	const auto setup = status(ui);
	const auto created = watch.created();
	const auto resources = watch.calls(native::device, create_resource);
	const auto lines = watch.debug_lines();
	FGUI_CHECK(setup.m_memory_limit == 2 * heap && setup.m_bytes > heap && setup.m_bytes == watch.live_bytes());
	check_refusals(ui, 0, capacity_limit::none);

	const auto frame = [&](bool retry) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		ui.quad(red, 0, 0, 8, 8);
		// each row fits local 16-bit indices. joined, the rows share one paint and need 32-bit indices
		s_path_mesh row;
		for (int y = 0; y < rows; ++y) {
			const int count = columns - (retry && y == rows - 1);
			const float top = float(y + 2);
			row.m_bounds = s_rectf::from_edges(2, top, float(count + 2), top + 1);
			row.m_vertices.clear();
			row.m_indices.clear();
			for (int x = 0; x < count; ++x) {
				const float left = float(x + 2);
				row.m_vertices.insert(row.m_vertices.end(), { { left, top }, { left + 1, top }, { left + 1, top + 1 }, { left, top + 1 } });
				for (const int corner : { 0, 1, 2, 0, 2, 3 })
					row.m_indices.push_back(static_cast<uint16_t>(4 * x + corner));
			}
			FGUI_CHECK(ui.renderer().draw_path(row, { 0, 0, 1 }));
		}
		const auto result = ui.end(c_dx12_ui::s_expected{});
		FGUI_CHECK(!result.m_error && result.m_dropped_instances == (retry ? 0u : 2u));
		FGUI_CHECK(backend_of(ui).frame_result().m_slot == 0);
		check_refusals(ui, 1, capacity_limit::context_bytes);
		const auto now = status(ui);
		FGUI_CHECK(!now.m_recording_failed && now.m_failure == context_failure::none && !now.m_error);
		FGUI_CHECK(now.m_bytes == setup.m_bytes && now.m_peak_bytes == setup.m_peak_bytes && watch.live_bytes() == setup.m_bytes);
		FGUI_CHECK(watch.created() == created && watch.calls(native::device, create_resource) == resources);
		FGUI_CHECK(watch.debug_lines() == lines + 1);

		s_frame_stats stats{};
		FGUI_CHECK(ui.renderer().get_frame_stats(stats) && stats.m_frame_id == (retry ? 2u : 1u));
		FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_abandoned && !stats.m_presented);
		FGUI_CHECK(!stats.m_gpu_valid && stats.m_gpu_missing == stats.m_frame_id && !stats.m_gpu_wait_ns && !stats.m_present_ns);
		FGUI_CHECK(stats.m_instances == 2 && stats.m_commands == 2 && stats.m_dropped_instances == result.m_dropped_instances);
		FGUI_CHECK(!stats.m_buffer_growths && stats.m_upload_bytes == (retry ? bytes - tile : 0));
		FGUI_CHECK(stats.m_draw_calls == (retry ? 2u : 0u) && stats.m_drawn_instances == stats.m_draw_calls);
		const auto binds = retry ? 1u : 0u;
		FGUI_CHECK(stats.m_pipeline_binds == binds && stats.m_texture_binds == binds && stats.m_scissor_sets == binds);
		FGUI_CHECK(!watch.list_calls(list_draw) && watch.list_calls(list_draw_indexed) == stats.m_draw_calls);
		FGUI_CHECK(watch.recorded(ui.watch_id(ui.frame())) == retry);

		host.capture(recording, target);
		host.check();
		const auto value = submit_checked(host, recording);
		FGUI_RESULT(ui.submitted(ui.frame(), value), ok);
		FGUI_RESULT(ui.idle(), ok);
		host.check();
		FGUI_CHECK(!host.lost());
		return host.read(recording);
	};

	pixels expected(target.m_width * target.m_height, background);
	compare("indexed refusal", frame(false), expected, target.m_width, target.m_height);
	for (int y = 0; y < 8; ++y)
		std::fill_n(expected.begin() + y * target.m_width, 8, red);
	for (int y = 2; y < 76; ++y)
		std::fill_n(expected.begin() + y * target.m_width + 2, 253, blue);
	expected[75 * target.m_width + 254] = background;
	compare("indexed retry", frame(true), expected, target.m_width, target.m_height);
	FGUI_RESULT(ui.shutdown(), ok);
	const auto retained = get_retention_stats();
	FGUI_CHECK(retained.m_rejections == 1 && retained.m_last_rejection == capacity_limit::context_bytes);
	FGUI_CHECK(!retained.m_retained_bytes && !retained.m_retained_resources && !retained.m_retained_events);
	finish_checked(host);
	std::puts("indexed dx12 limit retry ok");
}

// the new heap has to fit beside the old one, which goes only afterwards
FGUI_DX12_TEST(hosted_limit_growth_dx12) {
	c_dx12_host host;
	const auto target = host.make_target(129, 129);
	uint64_t top = UINT64_MAX;
	for (const uint64_t less : { uint64_t(0), uint64_t(0), uint64_t(1) }) {
		c_dx12_ui ui(host, 3, DXGI_FORMAT_R8G8B8A8_UNORM, 1, limited(top - less));
		ui.start();
		ui.loose();
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		for (int i = 0; i < 128 * 128; ++i)
			ui.renderer().draw_quad({ i % 128, i / 128 }, { 1, 1 }, opaque);
		const auto result = ui.end();
		host.capture(recording, target);
		const auto done = host.submit(recording);
		host.wait(done);
		ui.submitted(ui.frame(), done);
		FGUI_CHECK(!result.m_dropped_instances == !less);
		check_refusals(ui, less, less ? capacity_limit::context_bytes : capacity_limit::none);
		if (top == UINT64_MAX)
			top = status(ui).m_peak_bytes;
		ui.shutdown();
	}
	finish(host);
}

// a font that did not fit is built again when there is more room than there was, not in every frame. each attempt writes a line
FGUI_DX12_TEST(hosted_limit_font_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const auto costs = measure(host, target);
	auto& watch = c_dx12_watch::get();
	// it lacks 64 KiB, and the upload buffer of the image gives 256 back
	constexpr uint64_t kibibyte = 1024;
	uint64_t need = 0, image_bytes = 0;
	{
		c_dx12_ui measured(host);
		measured.start();
		measured.loose();
		FGUI_CHECK(load(measured, 256));
		image_bytes = status(measured).m_bytes - costs.m_setup;
		FGUI_CHECK(font(measured, 120));
		need = status(measured).m_bytes - costs.m_setup - image_bytes;
		measured.shutdown();
	}
	c_dx12_ui ui(host, 3, DXGI_FORMAT_R8G8B8A8_UNORM, 1, limited(costs.m_setup + image_bytes + need - 64 * kibibyte));
	ui.start();
	ui.loose();
	const auto large = load(ui, 256);
	FGUI_CHECK(large && !font(ui, 120));
	const auto lines = watch.debug_lines();
	const auto rejections = status(ui).m_rejections;
	// a small image that fits says nothing about the font, and neither does a huge one that never will
	FGUI_CHECK(load(ui));
	for (int i = 0; i < 100; ++i)
		FGUI_CHECK(!font(ui, 120) && (i % 2 || !load(ui, 2048)));
	FGUI_CHECK(watch.debug_lines() == lines && status(ui).m_rejections == rejections + 50);
	// the copies are done with this frame, and their upload buffers go without any unload
	show(host, ui, target, [&] { ui.renderer().draw_image(large, { 0, 0 }, { 8, 8 }); });
	ui.idle();
	FGUI_CHECK(font(ui, 120) && watch.debug_lines() == lines);
	ui.shutdown();
	finish(host);
}

// more room than at the refusal is not enough, the font has to fit. it does as soon as exactly its bytes are left
FGUI_DX12_TEST(hosted_limit_font_size_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const auto costs = measure(host, target);
	uint64_t need = 0, image_bytes = 0;
	{
		c_dx12_ui measured(host);
		measured.start();
		measured.loose();
		FGUI_CHECK(load(measured, 256));
		image_bytes = status(measured).m_bytes - costs.m_setup;
		FGUI_CHECK(font(measured, 120));
		need = status(measured).m_bytes - costs.m_setup - image_bytes;
		measured.shutdown();
	}
	constexpr uint64_t upload = 256 * 1024;
	for (const uint64_t lacks : { upload + 64 * 1024, upload }) {
		c_dx12_ui ui(host, 3, DXGI_FORMAT_R8G8B8A8_UNORM, 1, limited(costs.m_setup + image_bytes + need - lacks));
		ui.start();
		ui.loose();
		const auto large = load(ui, 256);
		FGUI_CHECK(large && !font(ui, 120));
		const auto rejections = status(ui).m_rejections;
		const auto bytes = status(ui).m_bytes;
		// the image's upload buffer goes without an unload
		show(host, ui, target, [&] { ui.renderer().draw_image(large, { 0, 0 }, { 8, 8 }); });
		ui.idle();
		FGUI_CHECK(status(ui).m_bytes == bytes - upload);
		for (int i = 0; i < 3; ++i)
			FGUI_CHECK(font(ui, 120) == (lacks == upload));
		FGUI_CHECK(status(ui).m_rejections == rejections); // every attempt that does not fit is one
		if (lacks != upload) {
			ui.renderer().unload_image(large);
			ui.idle();
			FGUI_CHECK(font(ui, 120) && status(ui).m_rejections == rejections);
		}
		ui.shutdown();
	}
	finish(host);
}

// a refused font beside an image that is replaced in every frame. those freed textures say nothing about it
FGUI_DX12_TEST(hosted_limit_font_replaced_dx12) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	auto shown = load(ui);
	const auto replace = [&] {
		const auto next = load(ui);
		FGUI_CHECK(next);
		ui.renderer().unload_image(std::exchange(shown, next));
	};
	// without a refusal every freed texture counts, as ever
	const auto counts = [&] {
		const auto freed = backend_of(ui).texture_free_count();
		for (uint32_t i = 1; i <= 5; ++i) {
			replace();
			FGUI_CHECK(backend_of(ui).texture_free_count() == freed + i);
		}
	};
	counts();
	auto& account = account_of(ui);
	const auto limit = std::exchange(account.m_limit, account.m_bytes + 256 * 1024);
	FGUI_CHECK(!font(ui, 120));
	const auto rejections = status(ui).m_rejections;
	for (int i = 0; i < 50; ++i) {
		replace();
		FGUI_CHECK(!font(ui, 120));
	}
	FGUI_CHECK(status(ui).m_rejections == rejections); // every attempt that does not fit is one
	account.m_limit = limit;
	FGUI_CHECK(font(ui, 120) && status(ui).m_rejections == rejections);
	counts();
	ui.shutdown();
	finish(host);
}

// one font waits for memory and a smaller one for a slot. each gets what it waits for
FGUI_DX12_TEST(hosted_limit_font_slots_dx12) {
	constexpr uint64_t texture = 64 * 1024;
	c_dx12_host host;
	const auto target = host.make_target();
	uint64_t needs[2]{};
	{
		c_dx12_ui measured(host);
		measured.start();
		measured.loose();
		for (const int size : { 120, 12 }) {
			const auto before = status(measured).m_bytes;
			FGUI_CHECK(font(measured, size));
			needs[size == 12] = status(measured).m_bytes - before;
		}
		measured.shutdown();
	}
	FGUI_CHECK(needs[0] > needs[1] + 3 * texture);
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	std::vector<image_handle> images;
	const auto fill = [&](size_t count) {
		while (images.size() < count) {
			images.push_back(load(ui));
			FGUI_CHECK(images.back());
		}
		// their upload buffers go
		show(host, ui, target, [&] { ui.renderer().draw_image(images[0], { 0, 0 }, { 8, 8 }); });
		ui.idle();
	};
	fill(texture_capacity - 1);
	auto& account = account_of(ui);
	const auto limit = std::exchange(account.m_limit, account.m_bytes + needs[1] + 2 * texture);
	FGUI_CHECK(!font(ui, 120));
	const auto rejections = status(ui).m_rejections;
	fill(texture_capacity);
	account.m_limit = account.m_bytes + needs[1];
	// the image's handle is free at once, its texture only after the frame
	show(host, ui, target, [&] {
		ui.renderer().draw_image(images[0], { 0, 0 }, { 8, 8 });
		ui.renderer().unload_image(images[1]);
		ui.renderer().unload_image(images[3]); // so the small font does not take the last slot from the large one
		FGUI_CHECK(!font(ui, 12));
	});
	ui.idle();
	FGUI_CHECK(status(ui).m_rejections == rejections);
	FGUI_CHECK(font(ui, 12) && !font(ui, 120));
	// the large one may have been tried once more with it, and not again when nobody waits for a slot
	const auto tried = status(ui).m_rejections;
	FGUI_CHECK(tried <= rejections + 1);
	ui.renderer().unload_image(images[2]);
	ui.idle();
	for (int i = 0; i < 3; ++i)
		FGUI_CHECK(!font(ui, 120) && status(ui).m_rejections == tried);
	account.m_limit = limit;
	FGUI_CHECK(font(ui, 120) && font(ui, 12));
	ui.shutdown();
	finish(host);
}

// a huge image was refused for good, and then real memory ran out for a font. the next freed texture helps it
FGUI_DX12_TEST(hosted_limit_font_starved_dx12) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	const auto other = load(ui);
	FGUI_CHECK(other && !load(ui, 8192));
	{
		const c_dx12_fault fault(native::device, create_resource, 1, UINT64(UINT(E_OUTOFMEMORY)));
		FGUI_CHECK(!font(ui, 120));
	}
	const auto creations = c_dx12_watch::get().created();
	for (int i = 0; i < 3; ++i)
		FGUI_CHECK(!font(ui, 120) && c_dx12_watch::get().created() == creations);
	ui.renderer().unload_image(other);
	ui.idle();
	FGUI_CHECK(font(ui, 120) && !is_device_lost(ui.context()));
	ui.shutdown();
	finish(host);
}

// too much is retained: nothing new, also for a window, until the fence of the retained frame passes
FGUI_DX12_TEST(hosted_retained_limit_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui live(host);
	live.start();
	live.loose();
	const auto image = load(live);
	host.hold();
	std::vector<UINT> kept;
	UINT64 value = 0;
	uint64_t bytes = 0;
	{
		c_dx12_ui gone(host);
		gone.start();
		const auto texture = gone.image(red);
		auto recording = host.record();
		host.clear(recording, target, background);
		gone.begin(recording, target);
		gone.draw(texture, 0, 0, 8, 8);
		gone.end();
		value = host.submit(recording);
		gone.submitted(0, value);
		const auto s = status(gone);
		bytes = s.m_bytes;
		FGUI_CHECK(!s.m_events && s.m_native_resources);
		kept = gone.drop();
		FGUI_CHECK(kept.size() == 1);
		const auto stats = get_retention_stats();
		FGUI_CHECK(stats.m_entries == 2 && stats.m_retained_entries == 1 && !stats.m_retained_events && stats.m_retained_resources == s.m_native_resources);
		FGUI_CHECK(stats.m_retained_bytes == bytes && stats.m_peak_retained_bytes == bytes && stats.m_last_failure == context_failure::none);
	}
	const auto refused = [&] {
		const c_quiet quiet;
		c_context hosted, window_context;
		const auto created = c_dx12_watch::get().created();
		FGUI_RESULT(initialize_hosted(hosted, host.config()), limit_reached);
		const c_host_scope scope;
		const c_window_watch windows;
		// asked before the window exists
		return !initialize(window_context, 2) && !windows.made() && c_dx12_watch::get().created() == created;
	};
	FGUI_CHECK(set_retention_limit(bytes) && refused() && !load(live));
	check_refusals(live, 1, capacity_limit::retained_bytes);
	FGUI_CHECK(get_retention_stats().m_rejections == 3 && get_retention_stats().m_last_rejection == capacity_limit::retained_bytes);
	FGUI_CHECK(set_retention_limit(bytes + 1) && load(live));
	{
		c_context hosted;
		FGUI_RESULT(initialize_hosted(hosted, host.config()), ok);
		FGUI_RESULT(shutdown_hosted(hosted), ok);
	}
	FGUI_CHECK(set_retention_limit(bytes) && refused());
	host.open();
	host.wait(value);
	const auto shown = show(host, live, target, [&] { live.renderer().draw_image(image, { 0, 0 }, { 8, 8 }); });
	FGUI_CHECK(host.read(shown).front() == red);
	for (const auto id : kept)
		c_dx12_watch::get().resolve(id);
	{
		c_context hosted;
		FGUI_RESULT(initialize_hosted(hosted, host.config()), ok);
		FGUI_CHECK(get_retention_stats().m_entries == 2 && !get_retention_stats().m_retained_bytes);
		FGUI_RESULT(shutdown_hosted(hosted), ok);
	}
	live.idle();
	live.shutdown();
	finish(host);
}

// what a window left is done, but only a setup with a window on its thread may take it away
FGUI_DX12_TEST(hosted_retained_window_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	uint64_t bytes = 0;
	{
		const c_host_scope scope;
		c_context gone;
		FGUI_CHECK(initialize_unpaced(gone, 2));
		auto& renderer = *gone.get_renderer();
		auto& backend = dynamic_cast<c_dx12_backend&>(*s_backend_access::get(&renderer));
		ComPtr<ID3D12Fence> gate;
		FGUI_CHECK(backend.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)) == S_OK && backend.cmd_queue->Wait(gate.Get(), 1) == S_OK);
		renderer.begin_frame();
		renderer.draw_quad({ 0, 0 }, { 8, 8 }, opaque);
		renderer.end_frame();
		UINT calls = 0;
		{
			// the wait at shutdown cannot be prepared
			const c_dx11_hook failing(gate.Get(), { fence_event }, c_dx11_hook::refuse(1, E_OUTOFMEMORY, calls, true));
			gone.shutdown();
		}
		gate->Signal(1);
		FGUI_CHECK(calls);
		check_custody(1, 1);
		const auto& left = *custody_entry(1)->m_inventory;
		for (int i = 0; i < 400 && left.upload_fence->GetCompletedValue() < left.m_committed_value; ++i)
			Sleep(5);
		bytes = get_retention_stats().m_retained_bytes;
	}
	FGUI_CHECK(bytes && set_retention_limit(bytes));
	for (int i = 0; i < 2; ++i) {
		const c_quiet quiet;
		c_context hosted;
		FGUI_RESULT(initialize_hosted(hosted, host.config()), limit_reached);
	}
	check_custody(1, 1);
	{
		const c_host_scope scope;
		c_context next;
		FGUI_CHECK(initialize_unpaced(next, 2));
		check_custody(1, 0);
		next.shutdown();
	}
	c_context hosted;
	FGUI_RESULT(initialize_hosted(hosted, host.config()), ok);
	FGUI_RESULT(shutdown_hosted(hosted), ok);
	finish(host);
}

// design 7, the hosted rows
FGUI_DX12_TEST(hosted_status_dx12) {
	enum class ending { shutdown, removed, unlisted };
	for (const auto how : { ending::shutdown, ending::unlisted, ending::removed }) {
		c_dx12_host host;
		const auto target = host.make_target();
		c_dx12_ui ui(host);
		FGUI_CHECK(status(ui).m_state == context_state::inactive && !try_recover(ui.context()));
		ui.start();
		ui.loose();
		const auto image = load(ui);
		show(host, ui, target, [&] { ui.renderer().draw_image(image, { 0, 0 }, { 8, 8 }); });
		auto& watch = c_dx12_watch::get();
		const auto check = [&] {
			const auto s = status(ui);
			const auto resources = watch.live(made::texture) + watch.live(made::upload) + watch.live(made::buffer);
			if (s.m_bytes != watch.live_bytes() || s.m_native_resources != resources)
				std::printf("%llu bytes and %u resources instead of %llu and %u\n", static_cast<unsigned long long>(s.m_bytes), s.m_native_resources,
					static_cast<unsigned long long>(watch.live_bytes()), resources);
			FGUI_CHECK(s.m_bytes == watch.live_bytes() && s.m_native_resources == resources && s.m_peak_bytes >= s.m_bytes);
			FGUI_CHECK(!s.m_events && !s.m_attempts_left && s.m_descriptor_bytes && s.m_descriptor_bytes < s.m_bytes && s.m_memory_limit == 512ull * 1024 * 1024);
			FGUI_CHECK(!s.m_uploads_stopped && !s.m_recording_failed && !s.m_rejections);
			return s;
		};
		auto s = check();
		FGUI_CHECK(s.m_state == context_state::healthy && s.m_failure == context_failure::none && !s.m_error && try_recover(ui.context()));
		ui.idle();
		check();
		{
			// both frames are unreported, so the second has a copy of its own
			const auto other = load(ui);
			const auto record = [&] {
				auto recording = host.record();
				host.clear(recording, target, background);
				ui.begin(recording, target);
				ui.renderer().draw_image(other, { 0, 0 }, { 8, 8 });
				ui.end(c_dx12_ui::s_expected{ hosted_status::ok, 1u, 0u });
				host.capture(recording, target);
				return recording;
			};
			const auto one = record();
			const auto two = record();
			check();
			ui.submitted(ui.frame() - 1, host.submit(one));
			const auto done = host.submit(two);
			ui.submitted(ui.frame(), done);
			host.wait(done);
			ui.idle();
			check();
		}
		if (how == ending::shutdown) {
			auto recording = host.record();
			ui.begin(recording, target);
			FGUI_CHECK(!try_recover(ui.context()) && status(ui).m_state == context_state::healthy);
			ui.abandon();
			ui.discarded(ui.frame());
			host.close(recording);
			ui.shutdown();
			FGUI_CHECK(status(ui).m_state == context_state::inactive && !status(ui).m_bytes);
			finish(host);
			continue;
		}
		{
			// try_recover is the first to ask
			std::optional<c_dx12_fault> reason;
			if (how == ending::unlisted)
				reason.emplace(native::device, removed_reason, 1, UINT64(uint32_t(E_ACCESSDENIED)), true);
			else
				host.remove_device();
			FGUI_CHECK(status(ui).m_state == context_state::healthy && !is_device_lost(ui.context()));
			FGUI_CHECK(!try_recover(ui.context()) && is_device_lost(ui.context()));
		}
		s = status(ui);
		const auto expected = how == ending::unlisted ? context_failure::device_unconfirmed : context_failure::device_lost;
		if (s.m_failure != expected)
			std::printf("failure %d, error %08lX\n", int(s.m_failure), static_cast<unsigned long>(s.m_error));
		FGUI_CHECK(s.m_state == context_state::terminal && s.m_failure == expected && s.m_first_failure == expected && s.m_native_resources);
		FGUI_CHECK(how == ending::unlisted ? s.m_error == E_ACCESSDENIED : s.m_error == host.device()->GetDeviceRemovedReason());
		FGUI_CHECK(!try_recover(ui.context()));
		if (how == ending::removed)
			host.release_queue();
		ui.context().shutdown();
		FGUI_CHECK(status(ui).m_state == context_state::inactive && !watch.live_total());
		check_custody(0, 0);
		if (how == ending::unlisted)
			host.finish();
	}
	// d3d11 has the same rows without counts
	const auto eleven = make_dx11_host();
	c_context context;
	FGUI_RESULT(initialize_hosted(context, eleven->config()), ok);
	auto s = get_context_status(context);
	FGUI_CHECK(s.m_state == context_state::healthy && !s.m_bytes && !s.m_native_resources && !s.m_memory_limit && !s.m_attempts_left && try_recover(context));
	{
		UINT calls = 0;
		const c_dx11_hook removed(eleven->device(), { get_device_removed_reason }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_HUNG, calls, true));
		FGUI_CHECK(get_context_status(context).m_state == context_state::healthy && !calls && !try_recover(context) && calls);
	}
	s = get_context_status(context);
	FGUI_CHECK(s.m_state == context_state::terminal && s.m_failure == context_failure::device_lost && s.m_first_failure == context_failure::device_lost &&
		s.m_error == DXGI_ERROR_DEVICE_HUNG && !try_recover(context));
	context.shutdown();
	FGUI_CHECK(get_context_status(context).m_state == context_state::inactive);
	finish(*eleven);
}
