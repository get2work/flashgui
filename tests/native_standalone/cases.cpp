#include "trace.h"
#include "module.h"
#include "backend.h"
#include "resources.h"
#include "test.h"
#include <flashgui.h>
#include <flashgui_dx11.h>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#if __has_include("dx12_custody.h")
#include "dx12_backend.h"
#endif

namespace fgui::tests::standalone {
	static constexpr UINT buffers = 2;
	static constexpr UINT entries = 8; // retained and live contexts one library copy accepts
	static constexpr rgba background{ 255, 0, 0, 255 }, first{ 0, 0, 255, 255 }, second{ 0, 255, 0, 255 };
	static c_context static_context;

#if __has_include(<flashgui/frame_pacing.h>)
	// every window on the private desktop counts as covered, and nothing here is about pacing
	static bool unpaced(c_renderer* renderer) { return renderer && renderer->set_frame_pacing(s_frame_pacing::off()); }
#else
	static bool unpaced(c_renderer*) { return true; }
#endif

	// drives one binding through public calls only: the legacy globals or a context
	class c_app {
	public:
		explicit c_app(c_context* context = nullptr) : m_context(context) {}

		bool open() {
			c_scope scope("initialize");
			m_queue = counters().m_queues + 1;
			return (m_context ? initialize(*m_context, buffers) : initialize(buffers)) && unpaced(m_context ? m_context->get_renderer() : render.get());
		}

		UINT queue() const { return m_queue; }
		c_context* context() const { return m_context; }

		c_renderer& renderer() const {
			auto* result = m_context ? m_context->get_renderer() : render.get();
			require(result, "renderer");
			return *result;
		}

		c_window& target() const {
			auto* result = m_context ? m_context->get_window() : window.get();
			require(result, "window");
			return *result;
		}

		bool alive() const { return m_context ? is_window_alive(*m_context) : is_window_alive(); }
		bool lost() const { return m_context ? is_device_lost(*m_context) : is_device_lost(); }
		bool valid(image_handle image) const { return renderer().is_valid(image); }

		image_handle load(const rgba& color) const {
			c_scope scope("load");
			return renderer().load_image(color.data(), 1, 1);
		}

		void unload(image_handle image) const {
			c_scope scope("unload");
			renderer().unload_image(image);
		}

		void begin(image_handle image, UINT extra = 0) const {
			c_scope scope("begin_frame");
			auto& r = renderer();
			r.begin_frame();
			r.draw_quad({ 0, 0 }, target().get_size(), { background[0] / 255.f, background[1] / 255.f, background[2] / 255.f, 1.f });
			for (UINT i = 0; i < extra; ++i)
				r.draw_quad({ 0, 0 }, { 1, 1 }, { 1.f, 0.f, 0.f, 1.f });
			r.draw_image(image, { 8, 12 }, { 24, 16 });
		}

		void end() const {
			c_scope scope("end_frame");
			renderer().end_frame();
		}

		void frame(image_handle image, UINT extra = 0) const {
			begin(image, extra);
			end();
		}

		void wait() const {
			c_scope scope("wait_for_gpu");
			renderer().wait_for_gpu();
		}

		void size(int width, int height) const {
			RECT rect{ 0, 0, width, height };
			require(AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0) && SetWindowPos(target().handle, nullptr, 0, 0,
				rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "window size");
			pump();
			require(target().width == UINT(width) && target().height == UINT(height), "client size");
		}

		static void pump() {
			c_scope scope("messages");
			MSG message{};
			while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
		}

		void click_close() const {
			const auto hwnd = target().handle;
			require(PostMessageW(hwnd, WM_CLOSE, 0, 0), "WM_CLOSE");
			pump();
			if (alive() || IsWindowVisible(hwnd))
				violate("closed_window_still_shown");
		}

		void drop_renderer() const {
			c_scope scope("render_reset");
			render.reset();
		}

		void drop_window() const {
			c_scope scope("window_reset");
			window.reset();
		}

		void shut() const {
			if (!m_context) {
				drop_renderer();
				drop_window();
				return;
			}
			c_scope scope("shutdown");
			m_context->shutdown();
			require(!m_context->get_renderer() && !m_context->get_window(), "context after shutdown");
		}

		// the second call must find nothing left to do
		void close() const {
			shut();
			shut();
		}

	private:
		c_context* m_context;
		UINT m_queue = 0;
	};

	// a render thread that stays alive between tasks. only one thread is in the library at a time
	class c_thread {
	public:
		explicit c_thread(DWORD pretend = 0) : m_thread([this, pretend] { work(pretend); }) {}
		~c_thread() { end(); }

		void start(std::function<void()> task) {
			std::lock_guard lock(m_mutex);
			m_task = std::move(task);
			m_wake.notify_all();
		}

		void join() {
			std::unique_lock lock(m_mutex);
			m_wake.wait(lock, [this] { return !m_task; });
		}

		void run(std::function<void()> task) {
			start(std::move(task));
			join();
		}

		void end() {
			if (!m_thread.joinable())
				return;
			{
				std::lock_guard lock(m_mutex);
				m_stop = true;
			}
			m_wake.notify_all();
			m_thread.join();
		}

	private:
		void work(DWORD pretend) {
			observe();
			std::unique_lock lock(m_mutex);
			for (;;) {
				m_wake.wait(lock, [this] { return m_stop || m_task; });
				if (!m_task)
					return;
				pretend_thread(pretend);
				m_task();
				pretend_thread(0);
				m_task = nullptr;
				m_wake.notify_all();
			}
		}

		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::function<void()> m_task;
		bool m_stop = false;
		std::thread m_thread;
	};

	// showing a window takes windows 2 s after the only other one on the desktop was destroyed, and nine of those would
	// come close to the watchdog
	class c_companion {
	public:
		c_companion() : m_hwnd(CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP | WS_VISIBLE, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr)) {
			require(m_hwnd, "companion window");
		}
		~c_companion() { DestroyWindow(m_hwnd); }
		c_companion(const c_companion&) = delete;
		c_companion& operator=(const c_companion&) = delete;
	private:
		HWND m_hwnd;
	};

	static image_handle begin(c_app& app) {
		const auto executes = counters().m_executes;
		require(app.open() && counters().m_executes == executes + 4, "four startup uploads");
		const auto image = app.load(first);
		require(app.valid(image) && counters().m_executes == executes + 5, "image upload");
		return image;
	}

	// a frame whose commands stay queued until the test opens the gate
	static void gated_frame(c_app& app, image_handle image, UINT extra = 0) {
		gate(app.queue());
		app.frame(image, extra);
		require(closed(app.queue()), "gated frame");
	}

	// a library without budgets has no such member and waits as before
	template <typename t_config>
	static t_config with_limit(DWORD time) {
		t_config config;
		if constexpr (requires { config.m_wait_timeout_ms; })
			config.m_wait_timeout_ms = time;
		return config;
	}

	static constexpr DWORD budget = 2000, pause = 300; // of the slow waits in milliseconds
	static void slow() { Sleep(pause); }

	// the waits since `from`: the first one gets the whole budget, a later one what the slow ones left
	static void shared_budget(size_t from, UINT count, ULONGLONG start, DWORD whole = budget) {
		const auto elapsed = DWORD(GetTickCount64() - start) + 20; // the clock moves in steps of up to 16 ms
		const auto& all = limits();
		for (size_t i = from; i < all.size(); ++i)
			if (all[i] == INFINITE)
				violate("unbounded_wait");
		if (all.size() != from + count)
			violate("unexpected_number_of_waits");
		if (count && all[from] != whole)
			violate("budget_not_whole");
		for (size_t i = from + 1; i < all.size(); ++i)
			if (all[i] > whole - pause + 1 || all[i] + elapsed < whole)
				violate("budget_not_shared");
	}

#if __has_include("dx12_custody.h")
	template <typename t_backend>
	static void expect_timeout(const t_backend& backend) {
		using reason = decltype(backend.failure());
		if constexpr (requires { reason::wait_timeout; })
			if (backend.failure() != reason::wait_timeout || backend.first_failure().m_failure != reason::wait_timeout)
				violate("timeout_not_reported");
	}
	static void expect_timeout(const c_app& app) { expect_timeout(dynamic_cast<const c_dx12_backend&>(*s_backend_access::get(&app.renderer()))); }
#else
	static void expect_timeout(const c_app&) {}
#endif

	static void injected() {
		if (!fired())
			unreached();
	}

	// only a removal reason from the device itself means a lost device
	static void stopped(const c_app& app) {
		if (app.lost())
			violate("device_lost_reported");
		if (last_fault() == fault::timeout)
			expect_timeout(app);
		state("failed");
	}

	static uint32_t credits(const c_app& app) {
		return s_backend_access::get(&app.renderer())->texture_free_count();
	}

	// whatever happened before, a new context must open, draw exactly and go away completely
	static void draw_fresh() {
		c_context context;
		c_app app(&context);
		if (!app.open())
			violate("later_context_refused");
		const auto image = app.load(first);
		if (!app.valid(image))
			violate("later_image_refused");
		expect_pixels(app.queue(), &background, &first);
		const auto presents = counters().m_presents;
		for (int i = 0; i < 3; ++i)
			app.frame(image);
		if (counters().m_presents != presents + 3)
			violate("later_context_does_not_draw");
		app.close();
	}

	static void fresh(const char* at = "fresh") {
		draw_fresh();
		state(at);
	}

	static void round(c_app& app) {
		const auto executes = counters().m_executes;
		require(app.open() && counters().m_executes == executes + 4 && app.alive() && !app.lost(), "startup");
		auto image = app.load(first);
		require(app.valid(image), "first image");
		expect_pixels(app.queue(), &background, &first);
		for (int i = 0; i < 3; ++i)
			app.frame(image);
		app.size(640, 480);
		app.frame(image);
		app.frame(image);
		app.unload(image);
		require(!app.valid(image), "unloaded image");
		image = app.load(second);
		require(app.valid(image), "second image");
		expect_pixels(app.queue(), &background, &second);
		app.frame(image);
		require(counters().m_executes == executes + 11, "frame count");
		// the ring may still be busy when a real user closes the window. close_window covers that
		app.wait();
		app.click_close();
		app.close();
	}

	static void healthy() {
		c_app global;
		round(global);
		state("first");
		c_context context;
		c_app owned(&context);
		round(owned);
		state("second");
	}

	// the gate alone must not turn a correct wait red
	static void blocked() {
		c_app app;
		require(app.open(), "startup");
		gate(app.queue());
		auto image = app.load(first);
		require(app.valid(image) && counters().m_blocked == 1, "upload wait");
		gated_frame(app, image);
		for (UINT i = 0; i <= buffers; ++i)
			app.frame(image);
		require(counters().m_blocked == 2, "slot wait");
		gated_frame(app, image);
		app.unload(image);
		require(counters().m_blocked == 3, "unload wait");
		image = app.load(second);
		gated_frame(app, image);
		app.size(640, 480);
		app.frame(image);
		require(counters().m_blocked == 4, "resize wait");
		gated_frame(app, image);
		app.close();
		state("end");
	}

	// one more failure than there are entries, so losing one each time would refuse the next context
	static void refused_setup(fault site) {
		arm({ site, role::any, 0, 1, entries + 1 });
		c_app app;
		for (UINT i = 0; i <= entries; ++i) {
			const bool opened = app.open();
			if (!counters().m_faults)
				unreached();
			if (opened)
				violate("setup_without_its_parts");
		}
		injected();
		state("refused");
		fresh();
	}

	enum class part { backend, renderer, resources };

	static void refused_object(part which) {
		const c_companion companion;
		const void* found = nullptr;
		{
			c_context context;
			c_app app(&context);
			record_allocations(true);
			require(app.open(), "recorded startup");
			record_allocations(false);
			auto& r = app.renderer();
			found = locate(which == part::renderer ? static_cast<const void*>(&r) : which == part::resources ?
				static_cast<const void*>(&s_backend_access::resources(r)) : dynamic_cast<const void*>(s_backend_access::get(&r)));
			app.close();
		}
		refuse(found, which == part::renderer ? "c_renderer" : which == part::resources ? "c_resources" : "backend", entries + 1,
			which != part::backend);
		c_app app;
		for (UINT i = 0; i <= entries; ++i)
			if (app.open())
				violate("setup_without_its_parts");
		state("refused");
		fresh();
	}

	static void ninth_context() {
		std::vector<std::unique_ptr<c_context>> contexts;
		for (UINT i = 0; i < entries; ++i) {
			contexts.push_back(std::make_unique<c_context>());
			require(c_app(contexts.back().get()).open(), "eight contexts");
		}
		state("full");
		c_context ninth;
		if (c_app(&ninth).open())
			violate("ninth_context_opened");
		state("refused");
		contexts.pop_back();
		state("freed");
		fresh();
		contexts.clear();
		state("end");
	}

	static void close_idle() {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		app.click_close();
		state("closed");
		app.close();
		state("end");
	}

	static void close_frame(bool open) {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		if (open)
			app.begin(image);
		app.click_close();
		forbid_frames("after_close");
		if (open)
			app.end();
		app.frame(image);
		app.frame(image);
		state("closed");
		app.close();
		state("end");
	}

	static void close_window() {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		app.click_close();
		state("closed");
		app.close();
		state("end");
	}

	static HWND nested_window = nullptr;
	static UINT nested_message = 0;
	static std::function<void()> nested_call;

	static LRESULT CALLBACK nested(int code, WPARAM wparam, LPARAM lparam) {
		const auto& sent = *reinterpret_cast<const CWPSTRUCT*>(lparam);
		if (code == HC_ACTION && sent.hwnd == nested_window && sent.message == nested_message && nested_call &&
			(sent.message != WM_WINDOWPOSCHANGING || reinterpret_cast<const WINDOWPOS*>(sent.lParam)->flags & SWP_HIDEWINDOW))
			std::exchange(nested_call, nullptr)();
		return CallNextHookEx(nullptr, code, wparam, lparam);
	}

	// WM_CLOSE sends messages before it returns, and a hook or subclass may end the context from any of them
	static void close_nested(UINT message, bool restart) {
		c_context context, active;
		c_app app(&context), other(&active);
		app.frame(begin(app));
		app.wait();
		// the later window is the active one, so hiding the first does not already take its capture away
		require(other.open(), "second startup");
		nested_window = app.target().handle;
		nested_message = message;
		watch_block(&app.target());
		SetCapture(nested_window);
		nested_call = [&] {
			app.shut();
			if (restart)
				require(app.open() && block_reused(), "restart at the same address");
		};
		const auto hook = SetWindowsHookExW(WH_CALLWNDPROC, nested, nullptr, GetCurrentThreadId());
		require(hook && GetCapture() == nested_window, "hook and capture");
		{
			c_scope scope("messages");
			SendMessageW(nested_window, WM_CLOSE, 0, 0);
		}
		require(UnhookWindowsHookEx(hook), "hook");
		if (GetCapture() == nested_window)
			violate("capture_kept_after_close");
		// windows sends no WM_CAPTURECHANGED to a window that is being destroyed, which is how today's library loses it
		if (nested_call)
			std::exchange(nested_call, nullptr)();
		require(block_freed(), "nested shutdown");
		if (block_written())
			violate("window_used_after_free");
		if (restart) {
			const auto presents = counters().m_presents;
			if (!app.alive() || !IsWindowVisible(app.target().handle))
				violate("restarted_window_closed");
			app.frame({});
			if (counters().m_presents != presents + 1)
				violate("restarted_context_does_not_draw");
		}
		state("closed");
		app.close();
		other.close();
		state("end");
	}

	static void upload(fault site) {
		c_app app;
		require(app.open(), "startup");
		gate(app.queue());
		arm({ site, role::upload, app.queue() });
		const auto image = app.load(first);
		injected();
		if (app.valid(image))
			violate("unproven_image_published");
		// another upload must not reset the pair whose copy is still queued
		if (app.valid(app.load(second)))
			violate("upload_after_unproven_copy");
		app.frame({});
		stopped(app);
		app.close();
		state("end");
	}

	// the frame that was open when the copy failed may not be executed, signaled or presented either
	static void upload_framed(fault site) {
		c_app app;
		const auto image = begin(app);
		app.begin(image);
		gate(app.queue());
		arm({ site, role::upload, app.queue() });
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		injected();
		app.end();
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	// a copy counts its Execute before it asks for the fence value. so the last issue that could still be signaled has to be
	// refused before it is recorded, or a copy is left behind that nothing can prove
	static void upload_exhausted() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		arm({ fault::counter, role::any, app.queue() });
#if __has_include("dx12_custody.h")
		auto& backend = dynamic_cast<c_dx12_backend&>(*s_backend_access::get(&app.renderer()));
		// room for one more copy and one frame, which counts its Execute and its Present
		const auto skipped = UINT64_MAX - 5 - backend.m_last_issue;
		backend.m_last_issue += skipped;
		backend.m_committed_issue += skipped;
		const auto last = app.load(second);
		if (!app.valid(last))
			violate("image_refused_before_the_limit");
		gated_frame(app, image);
		require(backend.m_last_issue == UINT64_MAX - 2 && backend.failure() == context_failure::none, "one issue left");
		exhaust(app.queue());
		const auto resets = counters().m_resets;
		const auto freed = credits(app);
		forbid_frames("counter_exhausted");
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		if (counters().m_resets != resets)
			violate("copy_recorded_without_a_fence_value");
		if (backend.failure() != context_failure::counter_exhausted)
			violate("exhausted_counter_not_reported");
		if (app.valid(app.load(second)))
			violate("image_after_a_known_failure");
		app.frame(image);
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		if (!closed(app.queue()))
			violate("waited_after_a_known_failure");
		stopped(app);
		app.close();
		state("end");
		forbid_frames(nullptr);
		fresh();
#else
		unreached();
#endif
	}

	static void upload_opened(fault site) {
		c_app app;
		require(app.open(), "startup");
		gate(app.queue());
		arm({ site, role::upload, app.queue() });
		const auto image = app.load(first);
		injected();
		if (app.valid(image))
			violate("unproven_image_published");
		if (app.valid(app.load(second)))
			violate("upload_after_unproven_copy");
		state("failed");
		open();
		app.close();
		state("end");
		fresh();
	}

	static void startup(UINT ordinal, bool unwind, fault site = fault::signal) {
		gate(1, ordinal);
		// only the upload behind the gate has to wait
		arm({ site, role::upload, 1, site == fault::timeout ? 1 : ordinal });
		// a library that sends no Signal while unwinding never meets the second one
		if (unwind)
			arm({ fault::signal, role::flush, 1, 1, 1, true });
		c_app app;
		if (app.open())
			violate("failed_startup_published");
		injected();
		app.close();
		state("failed");
		fresh();
	}

	static void shutdown(fault site, bool global = false) {
		c_context context;
		c_app app(global ? nullptr : &context);
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ site, role::flush, app.queue() });
		app.shut();
		injected();
		state("shutdown");
		app.shut();
		state("repeat");
		fresh();
	}

	static void frame_custody() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		for (UINT i = 0; i < buffers; ++i)
			app.frame(image);
		hold_heaps();
		// 1 MiB holds 13,797 instances
		gated_frame(app, image, 14000);
		arm({ fault::signal, role::flush, app.queue() });
		app.shut();
		injected();
		state("shutdown");
		fresh();
	}

	// another context starts between the two resets, while the first inventory waits for its window
	static void shutdown_interleaved() {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ fault::signal, role::flush, app.queue() });
		app.drop_renderer();
		injected();
		c_context context;
		c_app other(&context);
		const auto shown = begin(other);
		expect_pixels(other.queue(), &background, &first);
		other.frame(shown);
		state("between");
		app.drop_window();
		state("after");
		other.frame(shown);
		other.close();
		state("end");
	}

	static void draw_sibling(c_app& app, image_handle& image) {
		const auto presents = counters().m_presents;
		expect_pixels(app.queue(), &background, &first);
		for (int i = 0; i < 3; ++i)
			app.frame(image);
		app.unload(image);
		image = app.load(second);
		app.size(640, 480);
		app.frame(image);
		expect_pixels(app.queue(), &background, &second);
		app.frame(image);
		if (app.lost() || !app.valid(image) || counters().m_presents != presents + 4)
			violate("sibling_affected");
	}

	// one context shares the device, draws and shuts down completely while the other one's work is still queued. this judges what
	// the library waits for. WARP itself also stalls when an object is destroyed next to a closed queue, with and without
	// slice 1a, but the test's own references put that off until the gate is open
	static void sibling(bool failing) {
		c_context held, working;
		c_app a(&held), b(&working);
		const auto image_a = begin(a);
		auto image_b = begin(b);
		require(counters().m_devices == 1, "shared device");
		gated_frame(a, image_a);
		if (failing) {
			arm({ fault::signal, role::flush, a.queue() });
			a.shut();
			injected();
		}
		draw_sibling(b, image_b);
		b.close();
		if (!closed(a.queue()))
			violate("sibling_waited_for_the_other_queue");
		state("sibling");
		if (failing) {
			fresh();
			return;
		}
		open();
		a.close();
		state("end");
	}

	static void ring(c_app& app, image_handle image);

	static void two_contexts(bool timeout = false) {
		c_context failing, working;
		c_app a(&failing), b(&working);
		const auto image_a = begin(a);
		auto image_b = begin(b);
		gate(a.queue());
		arm({ timeout ? fault::timeout : fault::signal, role::frame, a.queue() });
		a.frame(image_a);
		if (timeout)
			ring(a, image_a);
		injected();
		draw_sibling(b, image_b);
		a.close();
		state("failed");
		b.frame(image_b);
		b.close();
		state("end");
	}

	static void shutdown_statistics() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		app.renderer().set_frame_stats(true);
		for (UINT i = 0; i < buffers; ++i)
			app.frame(image);
		gated_frame(app, image);
		arm({ fault::signal, role::flush, app.queue() });
		app.shut();
		injected();
		state("shutdown");
		fresh();
	}

	// a retained window belongs to nobody the library can still see
	static HWND retain(c_app& app, fault site = fault::signal) {
		const auto image = begin(app);
		gated_frame(app, image);
		const auto hwnd = app.target().handle;
		arm({ site, role::flush, app.queue() });
		app.shut();
		injected();
		return hwnd;
	}

	static void foreign_window() {
		c_context context;
		c_app app(&context);
		const auto hwnd = retain(app);
		state("shutdown");
		foreign_destroy(hwnd);
		state("destroyed");
		fresh();
	}

	static void send_late(HWND hwnd) {
		c_scope scope("late_messages");
		SendMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(320, 200));
		SendMessageW(hwnd, WM_KEYDOWN, 'A', 0);
		SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(5, 5));
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
	}

	static void window_user_data() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		gated_frame(app, image);
		const auto hwnd = app.target().handle;
		arm({ fault::user_data, role::any, 0, 1, 1000, true, true });
		arm({ fault::signal, role::flush, app.queue() });
		app.shut();
		injected();
		state("shutdown");
		send_late(hwnd);
		state("late");
	}

	static void owner_ended() {
		static c_context context;
		c_app app(&context);
		{
			c_thread owner;
			owner.run([&] { retain(app); });
			state("retained");
		}
		state("ended");
		std::vector<std::unique_ptr<c_context>> contexts;
		for (UINT i = 1; i < entries; ++i) {
			contexts.push_back(std::make_unique<c_context>());
			if (!c_app(contexts.back().get()).open())
				violate("later_context_refused");
		}
		c_context extra;
		if (c_app(&extra).open())
			violate("orphan_entry_not_counted");
		contexts.clear();
		fresh();
	}

	// everything about the entry could be collected, except that its thread is gone
	static void owner_reused() {
		static c_context context;
		c_app app(&context);
		DWORD id = 0;
		{
			c_thread owner;
			owner.run([&] {
				id = GetCurrentThreadId();
				retain(app, fault::memory);
			});
		}
		open();
		state("ended");
		c_thread reused(id);
		reused.run(draw_fresh);
		state("fresh");
	}

	// drawing and the renderer's reset on a worker, the window on its own thread. works today, however often
	static void thread_reset() {
		const c_companion companion;
		c_app app;
		c_thread worker;
		for (UINT i = 0; i <= entries; ++i) {
			if (!app.open())
				violate("later_context_refused");
			worker.run([&] {
				const auto image = app.load(first);
				if (i)
					app.frame(image);
				else
					gated_frame(app, image);
				app.drop_renderer();
			});
			if (!i)
				state("drained");
			app.drop_window();
		}
		state("end");
	}

	// a healthy context drains and releases on any thread. only its window has to wait for the owner's next setup
	static void thread_destroy() {
		c_context context;
		c_app app(&context);
		gated_frame(app, begin(app));
		{
			c_thread other;
			other.run([&] { app.shut(); });
		}
		state("drained");
		fresh();
	}

	// every entry is down to its window, which only the owner's next setup may destroy
	static void thread_destroy_eight() {
		std::vector<std::unique_ptr<c_context>> contexts;
		for (UINT i = 0; i < entries; ++i) {
			contexts.push_back(std::make_unique<c_context>());
			require(c_app(contexts.back().get()).open(), "eight contexts");
		}
		{
			c_thread other;
			other.run([&] {
				for (auto& context : contexts)
					c_app(context.get()).shut();
			});
		}
		state("drained");
		c_context context;
		c_app app(&context);
		{
			c_thread third;
			third.run([&] {
				if (app.open())
					violate("setup_without_a_free_entry");
			});
		}
		state("refused");
		if (!app.open())
			violate("entries_not_collected");
		state("collected");
		app.close();
		state("end");
	}

	// the frame's Signal already failed, so the reset may only hand everything over
	static void thread_reset_latched(bool timeout = false) {
		c_app app;
		const auto image = begin(app);
		gate(app.queue());
		arm({ timeout ? fault::timeout : fault::signal, role::frame, app.queue() });
		app.frame(image);
		if (timeout)
			ring(app, image);
		injected();
		{
			c_thread worker;
			worker.run([&] {
				set_quiet(quiet::transfer);
				app.drop_renderer();
				set_quiet(quiet::off);
			});
		}
		if (!closed(app.queue()))
			violate("waited_after_a_known_failure");
		state("reset");
		app.drop_window();
		state("end");
	}

	static void thread_destroy_failed(bool latched) {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		const auto hwnd = app.target().handle;
		if (latched) {
			gate(app.queue());
			arm({ fault::signal, role::frame, app.queue() });
			app.frame(image);
			injected();
		} else {
			gated_frame(app, image);
			arm({ fault::signal, role::flush, app.queue() });
		}
		{
			c_thread other;
			other.run([&] {
				if (latched)
					set_quiet(quiet::transfer);
				app.shut();
				set_quiet(quiet::off);
			});
		}
		injected();
		state("transferred");
		send_late(hwnd);
		state("late");
		fresh();
	}

	// an executable's static destructors after the render thread ended. windows took its window along
	static void thread_ended() {
		c_context context;
		c_app app(&context);
		{
			c_thread owner;
			owner.run([&] {
				app.frame(begin(app));
				app.wait();
			});
		}
		app.shut();
		state("drained");
		fresh();
	}

	// a context destroyed on the wrong thread must also leave the list that decides about WM_QUIT
	static void thread_destroy_quit() {
		c_context context;
		c_app moved(&context), legacy;
		gated_frame(moved, begin(moved));
		const auto image = begin(legacy);
		legacy.frame(image);
		{
			c_thread other;
			other.run([&] { moved.shut(); });
		}
		state("drained");
		legacy.click_close();
		state("closed");
		legacy.close();
		state("end");
	}

	static HHOOK veto_hook = nullptr;

	static LRESULT CALLBACK veto(int code, WPARAM wparam, LPARAM lparam) {
		return code == HCBT_DESTROYWND ? 1 : CallNextHookEx(nullptr, code, wparam, lparam);
	}

	static void destroy_refused(bool hook) {
		c_context context;
		c_app app(&context);
		app.frame(begin(app));
		app.wait();
		const auto hwnd = app.target().handle;
		if (hook) {
			veto_hook = SetWindowsHookExW(WH_CBT, veto, nullptr, GetCurrentThreadId());
			require(veto_hook, "CBT hook");
		} else {
			arm({ fault::destroy });
		}
		app.close();
		if (!hook)
			injected();
		state("refused");
		send_late(hwnd);
		state("late");
		if (hook)
			require(UnhookWindowsHookEx(veto_hook), "CBT hook");
		fresh();
	}

	static c_context inner_release, inner_window;
	static HWND collected_window = nullptr;

	static LRESULT CALLBACK reenter(int code, WPARAM wparam, LPARAM lparam) {
		if (code == HCBT_DESTROYWND && reinterpret_cast<HWND>(wparam) == collected_window) {
			collected_window = nullptr;
			if (!initialize(inner_window, buffers) || !unpaced(inner_window.get_renderer()))
				violate("context_refused_while_collecting");
		}
		return CallNextHookEx(nullptr, code, wparam, lparam);
	}

	// the refused registration left nothing behind, so the entry goes at the next initialize. two hooks start more contexts
	// from inside that disposal
	static void memory_collected() {
		c_context context, later;
		c_app app(&context), next(&later);
		collected_window = retain(app, fault::memory);
		state("shutdown");
		open();
		on_chain_release([] {
			if (!initialize(inner_release, buffers) || !unpaced(inner_release.get_renderer()))
				violate("context_refused_while_collecting");
		});
		const auto hook = SetWindowsHookExW(WH_CBT, reenter, nullptr, GetCurrentThreadId());
		require(hook, "CBT hook");
		if (!next.open())
			violate("later_context_refused");
		require(UnhookWindowsHookEx(hook), "CBT hook");
		state("collected");
		inner_window.shutdown();
		inner_release.shutdown();
		next.close();
		fresh();
	}

	// a refused registration, a failed wait and a wake that came too early all leave it open whether a wake is still coming
	static void event_unknown(fault site) {
		c_context context;
		c_app app(&context);
		retain(app, site);
		open();
		state("proven");
		fresh();
	}

	static void mixed_windows() {
		c_context context;
		c_app enrolled(&context), legacy;
		const auto image = begin(enrolled);
		{
			c_scope scope("initialize");
			require(initialize_dx11(buffers) && unpaced(render.get()), "DX11 startup");
		}
		expect_pixels(enrolled.queue(), &background, &first);
		enrolled.frame(image);
		legacy.frame({});
		enrolled.click_close();
		if (counters().m_quits || !legacy.alive())
			violate("legacy_window_affected");
		legacy.frame({});
		const auto hwnd = legacy.target().handle;
		legacy.click_close();
		if (IsWindow(hwnd))
			violate("legacy_window_not_destroyed");
		state("closed");
		legacy.close();
		enrolled.close();
		state("end");
	}

	static void exit_open(bool legacy) {
		c_app app(legacy ? nullptr : &static_context);
		gated_frame(app, begin(app));
		state("end");
	}

	static void unload(fault site) {
		c_app app;
		auto image = begin(app);
		gated_frame(app, image);
		const auto freed = credits(app);
		arm({ site, role::flush, app.queue() });
		app.unload(image);
		injected();
		if (app.valid(image))
			violate("unloaded_image_valid");
		// a reused slot would rewrite the descriptor the closed queue still reads
		image = app.load(second);
		app.frame(image);
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		stopped(app);
		app.close();
		state("end");
	}

	static void unload_deferred() {
		c_app app;
		const auto image = begin(app);
		const auto other = app.load(second);
		gated_frame(app, image);
		app.begin(other);
		app.unload(image);
		app.unload(other);
		const auto freed = credits(app);
		// two unloads wait for the end of the frame. only the first may still try the queue
		arm({ fault::signal, role::flush, app.queue() });
		app.end();
		injected();
		if (app.valid(image) || app.valid(other))
			violate("unloaded_image_valid");
		app.frame(app.load(first));
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		stopped(app);
		app.close();
		state("end");
	}

	static void unload_two() {
		c_app app;
		const auto image = begin(app);
		const auto other = app.load(second);
		gated_frame(app, image);
		const auto freed = credits(app);
		arm({ fault::signal, role::flush, app.queue() });
		app.unload(image);
		injected();
		app.unload(other);
		if (app.valid(image) || app.valid(other))
			violate("unloaded_image_valid");
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		stopped(app);
		app.close();
		state("end");
	}

	static void resize(fault site) {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		app.size(640, 480);
		arm({ site, role::flush, app.queue() });
		app.frame(image);
		injected();
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	static void public_targets(bool recreate, fault site) {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ site, role::flush, app.queue() });
		{
			c_scope scope(recreate ? "recreate_swapchain_buffers" : "release_swapchain_buffers");
			if (recreate) {
				if (recreate_swapchain_buffers())
					violate("recreated_without_proof");
			} else {
				release_swapchain_buffers();
			}
		}
		injected();
		{
			c_scope scope("recreate_swapchain_buffers");
			if (recreate_swapchain_buffers())
				violate("recreated_without_proof");
		}
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	static void release(fault site) { public_targets(false, site); }
	static void recreate(fault site) { public_targets(true, site); }

	// frames until the ring returns to the slot whose work is outstanding
	static void ring(c_app& app, image_handle image) {
		for (UINT i = 0; i <= buffers; ++i)
			app.frame(image);
	}

	static void slot(fault site) {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ site, role::frame, app.queue() });
		ring(app, image);
		injected();
		stopped(app);
		app.close();
		state("end");
	}

	// the second slot was never issued, so nothing about the first one may hold it up
	static void slot_never() {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		app.frame(image);
		if (!closed(app.queue()))
			violate("waited_for_an_unused_slot");
		state("drawn");
		open();
		app.close();
		state("end");
	}

	static void frame_signal(UINT extra, bool stats = false) {
		c_app app;
		const auto image = begin(app);
		app.renderer().set_frame_stats(stats);
		// warm both slots, so the heap that a grow retires has been drawn from
		for (UINT i = 0; i < buffers; ++i)
			app.frame(image);
		if (extra)
			hold_heaps();
		gate(app.queue());
		arm({ fault::signal, role::frame, app.queue() });
		app.begin(image, extra);
		app.end();
		injected();
		// the failed frame itself must not be presented either, which the state counts. timestamps of the frames before it
		// may still arrive, its own and those of later frames may not
		for (UINT i = 0; i <= buffers; ++i) {
			app.frame(image);
			s_frame_stats read{};
			if (stats && app.renderer().get_frame_stats(read) && read.m_gpu_valid && (!read.m_gpu_frame_id || read.m_gpu_frame_id > buffers))
				violate("unproven_timestamps_read");
		}
		stopped(app);
		app.close();
		state("end");
	}

	static void growth_lost() {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ fault::growth });
		app.frame(image, 14000);
		injected();
		// one failed call on a device that reports S_OK is not a lost device
		if (app.lost())
			violate("device_lost_reported");
		app.frame(image);
		state("failed");
		app.close();
		state("end");
	}

	static void close_failed(bool uploading) {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		arm({ fault::close, role::frame });
		app.frame(image);
		injected();
		const auto presents = counters().m_presents;
		ring(app, image);
		if (counters().m_presents != presents)
			violate("frame_after_failed_close");
		if (!uploading) {
			// only recording is broken. uploads, waits and a normal shutdown still work
			if (!app.valid(app.load(second)))
				violate("image_refused_after_failed_close");
			app.unload(image);
			state("failed");
			app.close();
			state("end");
			return;
		}
		gate(app.queue());
		arm({ fault::signal, role::upload, app.queue() });
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		injected();
		if (app.valid(app.load(second)))
			violate("upload_after_unproven_copy");
		state("failed");
		app.close();
		state("end");
	}

	// what a context still answers that has stopped for another reason. the frame whose Signal failed stays queued
	static void latched(void (*call)(c_app& app, c_context& context, image_handle image)) {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		gate(app.queue());
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
		injected();
		call(app, context, image);
		set_quiet(quiet::off);
		if (!closed(app.queue()))
			violate("waited_after_a_known_failure");
		stopped(app);
		app.close();
		state("end");
	}

	static void latched_wait(c_app& app, c_context&, image_handle) {
		set_quiet(quiet::stopped);
		app.wait();
	}

	static void latched_initialize(c_app& app, c_context& context, image_handle) {
		set_quiet(quiet::transfer);
		const auto* renderer = &app.renderer();
		const auto* window = &app.target();
		if (c_app(&context).open())
			violate("stopped_context_initialized");
		if (context.get_renderer() != renderer || context.get_window() != window)
			violate("stopped_context_replaced");
	}

	static void latched_release(c_app& app, c_context& context, image_handle image) {
		set_quiet(quiet::stopped);
		{
			c_scope scope("release_swapchain_buffers");
			release_swapchain_buffers(context);
		}
		{
			c_scope scope("release_resources");
			app.renderer().release_resources();
		}
		app.frame(image);
	}

	static void latched_recreate(c_app& app, c_context& context, image_handle image) {
		set_quiet(quiet::untouched);
		{
			c_scope scope("recreate_swapchain_buffers");
			if (recreate_swapchain_buffers(context))
				violate("recreated_without_proof");
		}
		set_quiet(quiet::stopped);
		app.frame(image);
	}

	static void latched_present(c_app& app, c_context&, image_handle) {
		set_quiet(quiet::untouched);
		c_scope scope("post_present");
		app.renderer().post_present();
	}

	static void latched_resize(c_app& app, c_context&, image_handle image) {
		app.size(640, 480);
		set_quiet(quiet::stopped);
		app.frame(image);
		app.frame(image);
	}

	static void latched_images(c_app& app, c_context&, image_handle image) {
		set_quiet(quiet::stopped);
		const auto freed = credits(app);
		if (app.valid(app.load(second)))
			violate("image_after_a_known_failure");
		app.unload(image);
		if (app.valid(image))
			violate("unloaded_image_valid");
		app.frame(image);
		if (credits(app) != freed)
			violate("unproven_texture_credited");
	}

	// a font that needs an upload has to be refused before any of its glyphs is rasterized. a loaded one still measures
	static void latched_fonts() {
		static constexpr const wchar_t* family = L"Segoe UI";
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		auto& r = app.renderer();
		const auto font = r.get_font(family, 14);
		const auto glyphs = counters().m_glyphs;
		require(r.is_valid(font) && glyphs && r.measure_text("A", font).x > 0, "font");
		gate(app.queue());
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
		injected();
		set_quiet(quiet::stopped);
		{
			c_scope scope("get_font");
			if (r.is_valid(r.get_font(family, 27)))
				violate("font_after_a_known_failure");
		}
		{
			c_scope scope("measure_text");
			if (r.measure_text("A", font).x <= 0)
				violate("loaded_font_lost");
			if (r.measure_text("A", family, 28).x != 0)
				violate("font_after_a_known_failure");
		}
		app.begin(image);
		{
			c_scope scope("draw_text");
			r.draw_text("A", { 0, 0 }, family, 29, { 1.f, 1.f, 1.f, 1.f });
		}
		app.end();
		set_quiet(quiet::off);
		stopped(app);
		app.close();
		state("end");
	}

	// one call reports removal and the device does not: nothing proves that the queue is done, and nothing is lost
	static void present_removed() {
		c_app app;
		const auto image = begin(app);
		gate(app.queue());
		arm({ fault::present, role::any, app.queue() });
		app.frame(image);
		injected();
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	// the old buffers went with proof, so a later setup can collect what shutdown handed over
	static void resize_removed(fault site) {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		app.size(640, 480);
		arm({ site });
		app.frame(image);
		injected();
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
		fresh();
	}

	// the pair is created inside an open frame, which may not be executed any more
	static void statistics_removed(fault site) {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		app.renderer().set_frame_stats(true);
		arm({ site });
		app.frame(image);
		injected();
		stopped(app);
		app.close();
		state("end");
	}

	static void load_removed(fault site) {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ site });
		if (app.valid(app.load(second)))
			violate("image_without_its_resources");
		injected();
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	// the second quad buffer, so one copy was issued before
	static void startup_removed(fault site) {
		arm({ site, role::any, 0, 2 });
		c_app app;
		if (app.open())
			violate("failed_startup_published");
		injected();
		app.close();
		state("failed");
		fresh();
	}

	// the fence passed, but its device does not vouch for it any more
	static void proof_device(fault site) {
		c_app app;
		require(app.open(), "startup");
		if (site == fault::device_wake)
			gate(app.queue());
		arm({ site, role::upload, app.queue() });
		const auto image = app.load(first);
		injected();
		if (app.valid(image))
			violate("image_from_a_lost_device");
		if (!app.lost())
			violate("removal_not_reported");
		app.frame({});
		state("failed");
		app.close();
		state("end");
		restore_device();
		fresh();
	}

	// the same for a slot that comes round again and for a flush
	static void proof_used(fault site, role follows) {
		c_app app;
		const auto image = begin(app);
		if (site == fault::device_wake)
			gated_frame(app, image);
		else
			app.frame(image);
		arm({ site, follows, app.queue() });
		if (follows == role::flush)
			app.unload(image);
		else
			ring(app, image);
		injected();
		if (!app.lost())
			violate("removal_not_reported");
		app.frame(image);
		state("failed");
		app.close();
		state("end");
		restore_device();
		fresh();
	}

	// a context that has already stopped still has to notice that its device goes, or it is kept and no later one can start
	static void latched_removed(bool drawing) {
		c_app app;
		const auto image = begin(app);
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
		injected();
		remove_device();
		if (drawing) {
			app.frame(image);
			if (!app.lost())
				violate("removal_not_reported");
		}
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	static void lost_wake() {
		c_app app;
		gated_frame(app, begin(app));
		arm({ fault::lost, role::flush, app.queue() });
		app.close();
		injected();
		state("end");
		forget_lost();
		fresh();
	}

	static void removed() {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		remove_device();
		app.frame(image);
		app.frame(image);
		if (!app.lost())
			violate("removal_not_reported");
		if (app.valid(app.load(second)))
			violate("image_on_a_removed_device");
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	// loss is confirmed, so nothing may stay and hold up the next device on the adapter
	static void removed_signal() {
		c_context context;
		c_app app(&context);
		app.frame(begin(app));
		app.wait();
		remove_device();
		arm({ fault::removed, role::flush, app.queue(), 1, 1, true });
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	// a removal reason outside the documented five does not prove that the GPU is done
	static void removed_unlisted() {
		c_app app;
		const auto image = begin(app);
		gate(app.queue());
		arm({ fault::unlisted, role::frame, app.queue() });
		app.frame(image);
		injected();
		if (!app.lost())
			violate("removal_not_reported");
		ring(app, image);
		state("failed");
		app.close();
		state("end");
	}

	class c_copy {
	public:
		c_copy() {
			wchar_t path[MAX_PATH]{};
			require(GetModuleFileNameW(nullptr, path, MAX_PATH), "worker path");
			std::wstring name(path);
			name.replace(name.find_last_of(L'\\') + 1, std::wstring::npos, L"copy.dll");
			m_module = LoadLibraryW(name.c_str());
			require(m_module, "copy.dll");
			watch_module(m_module);
			const auto entry = reinterpret_cast<copy_calls_fn>(GetProcAddress(m_module, "copy_calls"));
			require(entry, "copy_calls");
			m_calls = entry();
		}

		bool open(bool legacy) const {
			c_scope scope("initialize");
			return m_calls->m_open(legacy);
		}

		void close(bool legacy) const {
			c_scope scope("shutdown");
			m_calls->m_close(legacy);
		}

		const s_copy_calls& calls() const { return *m_calls; }

		// any native call from its destructors would run under the loader lock
		void free() const {
			c_scope scope("free_library");
			set_quiet(quiet::all);
			require(FreeLibrary(m_module), "FreeLibrary");
			set_quiet(quiet::off);
		}

		void hold() const {
			wchar_t path[MAX_PATH]{};
			require(GetModuleFileNameW(m_module, path, MAX_PATH) && LoadLibraryW(path) == m_module, "host reference");
		}

		static bool loaded() { return GetModuleHandleW(L"copy.dll") != nullptr; }

	private:
		HMODULE m_module = nullptr;
		const s_copy_calls* m_calls = nullptr;
	};

	static void module_copies() {
		c_copy copy;
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		expect_pixels(app.queue(), &background, &first);
		app.frame(image);
		if (!copy.open(false))
			violate("second_copy_refused");
		require(copy.calls().m_frame(false) && copy.calls().m_alive(false), "copy frame");
		state("both");
		app.close();
		if (!copy.calls().m_frame(false) || !copy.calls().m_alive(false))
			violate("second_copy_affected");
		state("one");
		fresh();
		copy.close(false);
		state("none");
		copy.free();
		if (c_copy::loaded())
			violate("module_kept_after_shutdown");
	}

	static void module_unload() {
		c_copy copy;
		require(copy.open(false) && copy.calls().m_frame(false), "copy frame");
		copy.free();
		if (!c_copy::loaded())
			violate("module_unloaded_with_a_live_context");
		// the host's own reference has to last until the call that drops the library's has returned
		copy.hold();
		copy.close(false);
		state("end");
		copy.free();
		if (c_copy::loaded())
			violate("module_kept_after_shutdown");
	}

	static void module_exit(bool legacy) {
		c_copy copy;
		require(copy.open(legacy) && copy.calls().m_frame(legacy), "copy frame");
		state("end");
	}

	static void module_pin() {
		c_copy copy;
		require(copy.open(false), "copy startup");
		gate(1);
		arm({ fault::signal, role::frame, 1 });
		arm({ fault::pin });
		copy.calls().m_frame(false);
		copy.close(false);
		injected();
		state("end");
		copy.free();
		if (!c_copy::loaded())
			violate("module_unloaded_with_retained_work");
	}

	// the same with an entry that empties later. the pin was refused, so its ordinary reference has to outlive it
	static void module_pin_collected() {
		c_copy copy;
		require(copy.open(false), "copy startup");
		gate(1);
		arm({ fault::memory, role::flush, 1 });
		arm({ fault::pin });
		require(copy.calls().m_frame(false) && closed(1), "gated copy frame");
		copy.close(false);
		injected();
		state("shutdown");
		open();
		if (!copy.open(false))
			violate("later_context_refused");
		state("collected");
		copy.close(false);
		state("end");
		copy.free();
		if (!c_copy::loaded())
			violate("module_unloaded_after_a_refused_pin");
	}

	// removal arrives between the check in begin_frame and the submission. the list may still execute, WARP reports success
	static void sibling_present() {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		app.begin(image);
		remove_device();
		const auto before = counters();
		app.end();
		if (counters().m_presents != before.m_presents)
			violate("presented_on_a_removed_device");
		if (counters().m_executes > before.m_executes + 1)
			violate("executed_again");
		if (!app.lost())
			violate("removal_not_reported");
		app.frame(image);
		if (counters().m_executes > before.m_executes + 1 || counters().m_resets != before.m_resets)
			violate("frame_on_a_removed_device");
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	static void sibling_signal() {
		c_app app;
		const auto image = begin(app);
		arm({ fault::signal_removed, role::frame, app.queue() });
		app.frame(image);
		injected();
		if (!app.lost())
			violate("removal_not_reported");
		app.frame(image);
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	static void sibling_drain() {
		c_context first_context, second_context;
		c_app a(&first_context), b(&second_context);
		a.frame(begin(a));
		b.frame(begin(b));
		a.wait();
		b.wait();
		remove_device();
		// a frame could still be submitted, see sibling_present. a flush needs proof
		a.wait();
		if (!a.lost())
			violate("removal_not_reported");
		const auto before = counters();
		b.close();
		a.close();
		if (counters().m_resets != before.m_resets || counters().m_executes != before.m_executes || counters().m_presents != before.m_presents)
			violate("work_on_a_removed_device");
		state("end");
		forget_lost();
		fresh();
	}

	static void shutdown_timeout() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		gated_frame(app, image);
		const auto before = counters();
		arm({ fault::timeout, role::flush, app.queue() });
		app.shut();
		injected();
		if (counters().m_signals != before.m_signals + 1 || counters().m_waits != before.m_waits + 1)
			violate("more_than_one_wait");
		state("shutdown");
		app.shut();
		state("repeat");
		open();
		fresh();
	}

	// cleanup of the forgotten frame, resize and slot are all one call for the host
	static void unload_twenty() {
		c_app app;
		image_handle images[20];
		images[0] = begin(app);
		for (UINT i = 1; i < std::size(images); ++i)
			images[i] = app.load(i % 2 ? second : first);
		gated_frame(app, images[0]);
		app.begin(images[0]);
		for (const auto image : images)
			app.unload(image);
		app.size(640, 480);
		const auto freed = credits(app);
		const auto before = counters();
		arm({ fault::timeout, role::flush, app.queue() });
		app.begin({});
		injected();
		if (counters().m_signals != before.m_signals + 1 || counters().m_waits != before.m_waits + 1)
			violate("more_than_one_wait");
		app.end();
		for (const auto image : images)
			if (app.valid(image))
				violate("unloaded_image_valid");
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		if (counters().m_resizes != before.m_resizes)
			violate("resized_without_proof");
		stopped(app);
		app.close();
		state("end");
	}

	enum class way { begin, resize, end, abandon };

	static void budget_shared() {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		for (const auto step : { way::begin, way::resize, way::end, way::abandon }) {
			const image_handle images[] = { app.load(first), app.load(second) };
			gated_frame(app, image);
			app.begin(image);
			app.unload(images[0]);
			if (step == way::resize)
				app.size(640, 480);
			else
				app.unload(images[1]);
			const auto from = limits().size();
			const auto start = GetTickCount64();
			on_wait(slow, true);
			if (step == way::end) {
				app.end();
			} else if (step == way::abandon) {
				c_scope scope("abandon_frame");
				app.renderer().abandon_frame();
			} else {
				app.begin(image);
			}
			shared_budget(from, 2, start);
			if (step == way::begin || step == way::resize)
				app.end();
			// a new call has the whole budget again
			gated_frame(app, image);
			const auto next = limits().size();
			app.wait();
			shared_budget(next, 1, GetTickCount64());
			if (app.lost() || !app.valid(image))
				violate("context_stopped");
		}
		app.close();
		state("end");
	}

	// the first flush uses the budget up and is proven all the same, and its wake arrives. the next one still has nothing left
	static void budget_spent() {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		const image_handle images[] = { app.load(first), app.load(second) };
		gated_frame(app, image);
		app.begin(image);
		app.unload(images[0]);
		app.unload(images[1]);
		const auto freed = credits(app);
		const auto before = counters();
		arm({ fault::late, role::flush, app.queue() });
		on_wait(nullptr, true);
		deliver_in(0);
		app.begin(image);
		injected();
		if (counters().m_waits != before.m_waits + 1 || counters().m_registrations != before.m_registrations + 1)
			violate("waited_with_nothing_left");
		if (credits(app) != freed + 1)
			violate("proven_texture_not_credited");
		app.end();
		expect_timeout(app);
		stopped(app);
		app.close();
		state("end");
	}

	static void budget_held() {
		static constexpr DWORD whole = 200;
		c_context context(with_limit<s_context_config>(whole));
		c_app app(&context);
		const auto image = begin(app);
		const image_handle images[] = { app.load(first), app.load(second) };
		gated_frame(app, image);
		app.begin(image);
		app.unload(images[0]);
		app.unload(images[1]);
		const auto from = limits().size();
		on_wait([] { Sleep(2 * whole); }, true);
		app.end();
		for (size_t i = from; i < limits().size(); ++i)
			if (limits()[i] == INFINITE)
				violate("unbounded_wait");
		if (limits().size() != from + 2 || limits()[from] != whole || limits()[from + 1] != whole)
			violate("held_wait_charged");
		app.frame(image);
		if (app.lost() || !app.valid(image))
			violate("context_stopped");
		app.close();
		state("end");
	}

	static const void* renderer_allocation() {
		c_context context;
		c_app app(&context);
		record_allocations(true);
		require(app.open(), "recorded startup");
		record_allocations(false);
		const auto found = locate(&app.renderer());
		app.close();
		return found;
	}

	static void startup_shared() {
		const c_companion companion;
		refuse(renderer_allocation(), "c_renderer", 1, true);
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		gate(counters().m_queues + 1, 1);
		on_wait(slow);
		const auto from = limits().size();
		const auto start = GetTickCount64();
		if (app.open())
			violate("setup_without_its_parts");
		shared_budget(from, 2, start);
		state("refused");
		fresh();
	}

	// the entry is free as soon as the failed setup gives its module reference back, and its scope is still open then. another
	// thread takes the entry and is inside a wait of its own when that scope ends
	static void budget_reused() {
		static constexpr DWORD whole = 4000;
		const c_companion companion;
		refuse(renderer_allocation(), "c_renderer", 1, false);
		c_context failing(with_limit<s_context_config>(budget)), taking(with_limit<s_context_config>(whole));
		c_app a(&failing), b(&taking);
		const std::unique_ptr<void, decltype(&CloseHandle)> reached(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle),
			ended(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
		c_thread other;
		on_free_library([&] {
			other.start([&] {
				const auto image = begin(b);
				const auto extra = b.load(second);
				gated_frame(b, image);
				b.begin(image);
				b.unload(image);
				b.unload(extra);
				const auto from = limits().size();
				const auto start = GetTickCount64();
				on_wait([&] {
					SetEvent(reached.get());
					require(WaitForSingleObject(ended.get(), 10000) == WAIT_OBJECT_0, "end of the failed setup");
					slow();
				}, true);
				b.end();
				shared_budget(from, 2, start, whole);
				b.close();
			});
			require(WaitForSingleObject(reached.get(), 10000) == WAIT_OBJECT_0, "wait of the other thread");
		});
		if (a.open())
			violate("setup_without_its_parts");
		SetEvent(ended.get());
		other.join();
		state("end");
	}

	// a slot whose wait ran out although its fence had passed: the frame goes on and the wake is still under way
	static void owe_wake(c_app& app, image_handle image) {
		gated_frame(app, image);
		arm({ fault::late, role::frame, app.queue() });
		const auto presents = counters().m_presents;
		ring(app, image);
		injected();
		if (counters().m_presents != presents + buffers + 1)
			violate("proven_slot_not_used");
		forgive(app.queue());
	}

	static void rearm(bool delivered) {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		owe_wake(app, image);
		gated_frame(app, image);
		app.frame(image);
		const auto before = counters();
		const auto from = limits().size();
		const auto start = GetTickCount64();
		if (delivered) {
			deliver_in(pause);
			app.frame(image);
			shared_budget(from, 2, start);
			if (counters().m_registrations != before.m_registrations + 1 || counters().m_presents != before.m_presents + 1)
				violate("slot_not_used_after_its_late_wake");
			// the ring works on as before
			expect_pixels(app.queue(), &background, &first);
			ring(app, image);
			app.close();
			state("end");
			return;
		}
		app.frame(image);
		if (counters().m_registrations != before.m_registrations || counters().m_waits != before.m_waits + 1)
			violate("registered_while_a_wake_is_owed");
		expect_timeout(app);
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	// the event of uploads and flushes has the same rule. here one unload owes it and an image needs it
	static void rearm_upload() {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		const auto other = app.load(second);
		gated_frame(app, image);
		const auto freed = credits(app);
		arm({ fault::late, role::flush, app.queue() });
		app.unload(other);
		injected();
		if (credits(app) != freed + 1)
			violate("proven_texture_not_credited");
		forgive(app.queue());
		gate(app.queue());
		const auto from = limits().size();
		const auto start = GetTickCount64();
		deliver_in(pause);
		const auto next = app.load(second);
		shared_budget(from, 2, start);
		if (!app.valid(next))
			violate("image_refused_after_a_late_wake");
		expect_pixels(app.queue(), &background, &second);
		app.frame(next);
		app.close();
		state("end");
	}

	// that wake never comes, but the point behind it passes while it is awaited. only the fence counts
	static void rearm_passed(bool withheld) {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		owe_wake(app, image);
		for (UINT i = 0; i < (withheld ? 3u : 1u); ++i) {
			gated_frame(app, image);
			app.frame(image);
			const auto before = counters();
			on_wait([] { open(); });
			app.frame(image);
			if (counters().m_registrations != before.m_registrations || counters().m_waits != before.m_waits + 1)
				violate("registered_while_a_wake_is_owed");
			if (counters().m_presents != before.m_presents + 1)
				violate("proven_slot_not_used");
			expect_pixels(app.queue(), &background, &first);
			ring(app, image);
		}
		if (withheld) {
			// still owed: a healthy shutdown awaits it once, and hands the event over with all the rest
			forgive(app.queue());
			const auto from = limits().size();
			const auto start = GetTickCount64();
			app.shut();
			shared_budget(from, 1, start);
			state("end");
			fresh("early");
			deliver();
			fresh();
			return;
		}
		deliver();
		gated_frame(app, image);
		app.frame(image);
		const auto before = counters();
		app.frame(image);
		if (counters().m_registrations != before.m_registrations + 1 || counters().m_waits != before.m_waits + 2 || counters().m_presents != before.m_presents + 1)
			violate("slot_not_used_after_its_late_wake");
		ring(app, image);
		app.close();
		state("end");
	}

	// that wake comes at the very end of the budget, so nothing is left for the new point. it has passed meanwhile
	static void rearm_passed_late() {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		owe_wake(app, image);
		gated_frame(app, image);
		app.frame(image);
		const auto before = counters();
		const auto from = limits().size();
		deliver_in(budget, [] { open(); });
		app.frame(image);
		if (limits().size() != from + 1)
			violate("waited_with_nothing_left");
		if (counters().m_presents != before.m_presents + 1)
			violate("proven_slot_not_used");
		expect_pixels(app.queue(), &background, &first);
		ring(app, image);
		app.close();
		state("end");
	}

	// the same, but the device goes while the wake is awaited. every fence then shows its highest value, and that proves nothing
	static void rearm_passed_removed() {
		c_app app;
		const auto image = begin(app);
		owe_wake(app, image);
		gated_frame(app, image);
		app.frame(image);
		const auto before = counters();
		on_wait([] { remove_device(); });
		app.frame(image);
		if (!app.lost())
			violate("removal_not_reported");
		if (counters().m_registrations != before.m_registrations || counters().m_presents != before.m_presents || counters().m_resets != before.m_resets)
			violate("work_on_a_removed_device");
		app.close();
		state("end");
		deliver();
		forget_lost();
		fresh();
	}

	static void rearm_passed_upload() {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		const auto other = app.load(second);
		gated_frame(app, image);
		arm({ fault::late, role::flush, app.queue() });
		app.unload(other);
		injected();
		forgive(app.queue());
		for (int i = 0; i < 2; ++i) {
			gate(app.queue());
			const auto before = counters();
			on_wait([] { open(); });
			const auto next = app.load(second);
			if (counters().m_registrations != before.m_registrations || counters().m_waits != before.m_waits + 1)
				violate("registered_while_a_wake_is_owed");
			if (!app.valid(next))
				violate("proven_image_refused");
			expect_pixels(app.queue(), &background, &second);
			app.frame(next);
		}
		deliver();
		app.close();
		state("end");
	}

	static void shutdown_owing(bool delivered) {
		c_context context(with_limit<s_context_config>(budget));
		c_app app(&context);
		const auto image = begin(app);
		owe_wake(app, image);
		const auto from = limits().size();
		const auto start = GetTickCount64();
		if (delivered) {
			gated_frame(app, image);
			on_wait(slow);
			deliver_in(100);
		}
		app.shut();
		shared_budget(from, delivered ? 2 : 1, start);
		state("end");
		if (!delivered) {
			// the queue is done, but its event is not: a setup in between leaves everything alone
			fresh("early");
			deliver();
		}
		fresh();
	}

	static void legacy_restart() {
		std::vector<std::unique_ptr<c_context>> contexts;
		for (UINT i = 0; i < entries; ++i) {
			contexts.push_back(std::make_unique<c_context>());
			c_app app(contexts.back().get());
			if (!app.open())
				violate("later_context_refused");
			const auto image = app.load(first);
			gated_frame(app, image);
			arm({ fault::timeout, role::frame, app.queue(), 1, 1, false, i > 0 });
			ring(app, image);
			injected();
			disarm();
			app.shut();
		}
		state("full");
		c_context last;
		if (c_app(&last).open())
			violate("setup_without_a_free_entry");
		state("refused");
	}

	static void module_timeout() {
		c_copy copy;
		require(copy.open(false), "copy startup");
		gate(1);
		arm({ fault::timeout, role::frame, 1 });
		for (UINT i = 0; i < buffers + 2; ++i)
			require(copy.calls().m_frame(false), "copy frame");
		injected();
		copy.close(false);
		state("end");
		copy.free();
		if (!c_copy::loaded())
			violate("module_unloaded_with_retained_work");
	}

	// ---- slice 1b, step 4: recovery and status

#if __has_include("dx12_custody.h")
	// once detached, the window's thread can finish the entry, and it reads whether the pin was refused
	static void handover_pinned() {
		c_context context;
		c_app app(&context);
		gated_frame(app, begin(app));
		bool active = false;
		on_pin([&] { active = custody_entry(1)->m_phase == custody_phase::active; });
		arm({ fault::signal, role::flush, app.queue() });
		app.shut();
		injected();
		if (!active)
			violate("handed_over_before_the_pin");
		state("end");
	}
#endif

#ifdef FGUI_HAS_RECOVERY
	static s_context_status status(const c_app& app) {
		return app.context() ? get_context_status(*app.context()) : get_context_status();
	}

	// may signal once and nothing else
	static bool recover(const c_app& app) {
		c_scope scope("try_recover");
		const auto before = counters();
		const bool result = app.context() ? try_recover(*app.context()) : try_recover();
		const auto& after = counters();
		if (after.m_waits != before.m_waits || after.m_registrations != before.m_registrations)
			violate("recovery_waited");
		if (after.m_executes != before.m_executes || after.m_presents != before.m_presents || after.m_resizes != before.m_resizes || after.m_resets != before.m_resets)
			violate("recovery_drew");
		if (after.m_signals > before.m_signals + 1)
			violate("recovery_signaled_twice");
		return result;
	}

	static void recover_to(const c_app& app, bool wanted, UINT signals, const char* rule) {
		const auto before = counters().m_signals;
		if (recover(app) != wanted)
			violate(rule);
		if (counters().m_signals != before + signals)
			violate("wrong_number_of_recovery_signals");
	}

	static void not_yet(const c_app& app, UINT signals) { recover_to(app, false, signals, "recovered_without_proof"); }
	static void back(const c_app& app, UINT signals) { recover_to(app, true, signals, "not_recovered"); }

	static void expect(const c_app& app, context_state wanted, context_failure failure, context_failure reason, uint32_t left) {
		// it may be polled in every frame, so it asks nobody
		set_quiet(quiet::all);
		const auto s = status(app);
		set_quiet(quiet::off);
		if (s.m_state != wanted || s.m_failure != failure || s.m_first_failure != reason || s.m_attempts_left != left)
			std::printf("status: state %d failure %d first %d left %u error %d instead of %d %d %d %u\n", int(s.m_state), int(s.m_failure), int(s.m_first_failure),
				s.m_attempts_left, s.m_error, int(wanted), int(failure), int(reason), left);
		if (s.m_state != wanted)
			violate("wrong_state");
		if (s.m_failure != failure || s.m_first_failure != reason)
			violate("wrong_failure");
		if (s.m_attempts_left != left)
			violate("wrong_attempts_left");
		if (s.m_events != buffers + 1 || !s.m_bytes || !s.m_native_resources || s.m_descriptor_bytes >= s.m_bytes || s.m_peak_bytes < s.m_bytes)
			violate("wrong_counts");
		const bool uncertain = failure > context_failure::recording_failed;
		if (s.m_uploads_stopped != uncertain)
			violate("wrong_upload_state");
		if (failure == context_failure::none && s.m_error)
			violate("error_without_a_failure");
		if (failure == context_failure::wait_timeout && s.m_error)
			violate("error_of_a_timeout");
	}

	static void healthy_again(const c_app& app, uint32_t attempts = 3) {
		expect(app, context_state::healthy, context_failure::none, context_failure::none, attempts);
	}

	// draws again, and its work is protected as before
	static void draws(c_app& app, image_handle image, const rgba& color = first) {
		forgive(app.queue());
		const auto presents = counters().m_presents;
		expect_pixels(app.queue(), &background, &color);
		for (int i = 0; i < 3; ++i)
			app.frame(image);
		if (counters().m_presents != presents + 3)
			violate("recovered_context_does_not_draw");
		const auto blocked = counters().m_blocked;
		gated_frame(app, image);
		ring(app, image);
		if (counters().m_blocked != blocked + 1 || counters().m_presents != presents + 5 + buffers)
			violate("recovered_context_does_not_wait");
	}

	static void shut_down(c_app& app) {
		app.close();
		const auto s = status(app), empty = s_context_status{};
		if (s.m_state != empty.m_state || s.m_failure != empty.m_failure || s.m_first_failure != empty.m_first_failure || s.m_uploads_stopped ||
			s.m_recording_failed || s.m_error || s.m_attempts_left || s.m_events || s.m_native_resources || s.m_bytes || s.m_peak_bytes ||
			s.m_descriptor_bytes || s.m_memory_limit || s.m_rejections)
			violate("status_after_shutdown");
		if (recover(app))
			violate("recovered_after_shutdown");
	}

	static void stop_slot(c_app& app, image_handle image, bool silent = false) {
		gated_frame(app, image);
		disarm();
		arm({ fault::timeout, role::frame, app.queue(), 1, 1, false, silent });
		ring(app, image);
		injected();
	}

	static void recover_slot() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		healthy_again(app);
		back(app, 0);
		// a second time: the first recovery leaves nothing behind and gives the attempts back
		for (int i = 0; i < 2; ++i) {
			stop_slot(app, image);
			expect(app, context_state::recoverable, context_failure::wait_timeout, context_failure::wait_timeout, 3);
			not_yet(app, 1);
			expect(app, context_state::recovering, context_failure::wait_timeout, context_failure::wait_timeout, 2);
			app.frame(image);
			not_yet(app, 0);
			open();
			back(app, 0);
			healthy_again(app);
			back(app, 0);
			draws(app, image);
		}
		state("recovered");
		shut_down(app);
		state("end");
	}

	static void recover_polled() {
		c_app app;
		const auto image = begin(app);
		stop_slot(app, image);
		not_yet(app, 1);
		for (int i = 1; i < 100; ++i) {
			if (i % 10 == 0)
				app.frame(image);
			not_yet(app, 0);
		}
		expect(app, context_state::recovering, context_failure::wait_timeout, context_failure::wait_timeout, 2);
		open();
		back(app, 0);
		draws(app, image);
		shut_down(app);
		state("end");
	}

	static context_failure reason_of(fault site) {
		return site == fault::signal ? context_failure::signal_failed : site == fault::memory ? context_failure::wait_setup_failed :
			site == fault::sentinel ? context_failure::completion_unknown : context_failure::wait_timeout;
	}

	// a wait that ran out and a fence that reads UINT64_MAX name none
	static HRESULT error_of(fault site) {
		return site == fault::signal ? E_FAIL : site == fault::memory ? E_OUTOFMEMORY : S_OK;
	}

	// a flush that only ran out has its point already, so nothing has to be sent
	static void recover_flush(fault site) {
		const auto reason = reason_of(site);
		const UINT signals = site == fault::signal; // only then is there no point yet
		c_app app;
		const auto image = begin(app);
		auto other = app.load(second);
		gated_frame(app, image);
		const auto before = status(app);
		const auto freed = credits(app);
		arm({ site, role::flush, app.queue() });
		app.unload(other);
		injected();
		expect(app, signals ? context_state::recoverable : context_state::recovering, reason, reason, 3);
		if (status(app).m_error != error_of(site))
			violate("wrong_error");
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		not_yet(app, signals);
		open();
		back(app, 0);
		healthy_again(app);
		if (credits(app) != freed + 1 || app.valid(other))
			violate("texture_not_credited_once");
		if (status(app).m_bytes >= before.m_bytes || status(app).m_native_resources != before.m_native_resources - 1)
			violate("bytes_of_the_texture_kept");
		other = app.load(second);
		if (!app.valid(other) || status(app).m_bytes != before.m_bytes)
			violate("image_refused_after_recovery");
		draws(app, other, second);
		draws(app, image);
		if (credits(app) != freed + 1)
			violate("texture_not_credited_once");
		shut_down(app);
		state("end");
	}

	static void recover_upload(fault site) {
		const auto reason = reason_of(site);
		const UINT signals = site == fault::signal;
		c_app app;
		const auto image = begin(app);
		const auto before = status(app);
		gate(app.queue());
		arm({ site, role::upload, app.queue() });
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		injected();
		expect(app, signals ? context_state::recoverable : context_state::recovering, reason, reason, 3);
		if (status(app).m_error != error_of(site))
			violate("wrong_error");
		if (status(app).m_bytes <= before.m_bytes || status(app).m_native_resources != before.m_native_resources + 2)
			violate("pinned_pair_not_counted");
		not_yet(app, signals);
		open();
		back(app, 0);
		healthy_again(app);
		if (status(app).m_bytes != before.m_bytes || status(app).m_native_resources != before.m_native_resources)
			violate("bytes_of_the_pinned_pair_kept");
		const auto other = app.load(second);
		if (!app.valid(other))
			violate("image_refused_after_recovery");
		draws(app, other, second);
		shut_down(app);
		state("end");
	}

	// the slot's own fence never shows the value whose Signal failed
	static void recover_ring() {
		c_app app;
		const auto image = begin(app);
		for (UINT i = 0; i < buffers; ++i)
			app.frame(image);
		gate(app.queue());
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
		injected();
		expect(app, context_state::recoverable, context_failure::signal_failed, context_failure::signal_failed, 3);
		if (status(app).m_error != E_FAIL)
			violate("wrong_error");
		not_yet(app, 1);
		open();
		back(app, 0);
		const auto before = counters();
		for (UINT i = 0; i < 2 * buffers; ++i)
			app.frame(image);
		if (counters().m_waits != before.m_waits || counters().m_presents != before.m_presents + 2 * buffers)
			violate("slot_not_used_after_recovery");
		draws(app, image);
		shut_down(app);
		state("end");
	}

	// the failed value arrives all the same. it was given up, so it proves nothing, whenever its fence shows it
	static void recover_burned(role follows, bool early) {
		c_app app;
		const auto image = begin(app);
		const auto other = app.load(second);
		const auto freed = credits(app);
		uint32_t left = 3;
		auto reason = context_failure::signal_failed;
		if (follows == role::any) { // of the first recovery attempt
			stop_slot(app, image);
			reason = context_failure::wait_timeout;
			arm({ fault::signal_late, role::flush, app.queue() });
			not_yet(app, 1);
			left = 2;
		} else {
			gated_frame(app, image);
			if (follows == role::frame) {
				open();
				gate(app.queue());
			}
			arm({ fault::signal_late, follows, app.queue() });
			if (follows == role::frame)
				app.frame(image);
			else if (follows == role::flush)
				app.unload(other);
			else if (app.valid(app.load(second)))
				violate("unproven_image_published");
		}
		injected();
		expect(app, context_state::recoverable, context_failure::signal_failed, reason, left);
		if (early) {
			// the fence shows the burned value now, and the attempt that would prove something fails
			open();
			arm({ fault::signal, role::flush, app.queue() });
			not_yet(app, 1);
			expect(app, context_state::recoverable, context_failure::signal_failed, reason, --left);
			app.frame(image);
			back(app, 1);
		} else {
			not_yet(app, 1);
			expect(app, context_state::recovering, context_failure::signal_failed, reason, --left);
			open();
			back(app, 0);
		}
		healthy_again(app);
		if (credits(app) != freed + (follows == role::flush))
			violate("texture_not_credited_once");
		draws(app, image);
		shut_down(app);
		state("end");
	}

	static void recover_signals(uint32_t attempts) {
		s_context_config config;
		config.m_recovery_attempts = attempts;
		c_context context(config);
		c_app app(&context);
		const auto image = begin(app);
		stop_slot(app, image);
		arm({ fault::signal, role::flush, app.queue(), 1, attempts });
		for (uint32_t left = attempts; left-- > 0;) {
			not_yet(app, 1);
			expect(app, left ? context_state::recoverable : context_state::terminal, left ? context_failure::signal_failed : context_failure::recovery_exhausted,
				context_failure::wait_timeout, left);
			if (status(app).m_error != E_FAIL)
				violate("wrong_error");
		}
		injected();
		not_yet(app, 0);
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
	}

	// the queue is done, but one event can still be set
	static void recover_late_wake() {
		c_app app;
		const auto image = begin(app);
		const auto other = app.load(second);
		const auto freed = credits(app);
		stop_slot(app, image);
		app.unload(other);
		const auto bytes = status(app).m_bytes;
		open();
		withhold();
		not_yet(app, 1);
		expect(app, context_state::recovering, context_failure::wait_timeout, context_failure::wait_timeout, 2);
		app.frame(image);
		not_yet(app, 0);
		// nothing is given back in part
		if (credits(app) != freed || status(app).m_bytes != bytes)
			violate("released_before_every_wake");
		deliver();
		back(app, 0);
		if (credits(app) != freed + 1)
			violate("texture_not_credited_once");
		healthy_again(app);
		draws(app, image);
		shut_down(app);
		state("end");
	}

	static void recover_unknown() {
		c_app app;
		const auto image = begin(app);
		const auto other = app.load(second);
		stop_slot(app, image);
		app.unload(other);
		open();
		arm({ fault::settle, role::frame, app.queue() });
		not_yet(app, 1);
		injected();
		expect(app, context_state::terminal, context_failure::event_unknown, context_failure::wait_timeout, 2);
		if (status(app).m_error != ERROR_INVALID_HANDLE)
			violate("wrong_error");
		not_yet(app, 0);
		app.frame(image);
		stopped(app);
		app.close();
		state("end");
		fresh();
	}

	// what no later proof can repair
	static void recover_refused() {
		c_app app;
		const auto image = begin(app);
		gated_frame(app, image);
		arm({ fault::wait, role::frame, app.queue() });
		ring(app, image);
		injected();
		expect(app, context_state::terminal, context_failure::event_unknown, context_failure::event_unknown, 3);
		if (status(app).m_error != ERROR_INVALID_HANDLE)
			violate("wrong_error");
		not_yet(app, 0);
		open();
		not_yet(app, 0);
		app.close();
		state("end");
	}

	static void recover_poisoned() {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		arm({ fault::close, role::frame });
		app.frame(image);
		injected();
		expect(app, context_state::terminal, context_failure::recording_failed, context_failure::recording_failed, 3);
		if (status(app).m_error != E_FAIL)
			violate("wrong_error");
		if (!status(app).m_recording_failed)
			violate("poison_forgotten");
		not_yet(app, 0);
		gate(app.queue());
		arm({ fault::signal, role::upload, app.queue() });
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		injected();
		expect(app, context_state::recoverable, context_failure::signal_failed, context_failure::recording_failed, 3);
		if (!status(app).m_recording_failed)
			violate("poison_forgotten");
		not_yet(app, 1);
		open();
		not_yet(app, 0);
		auto s = status(app);
		if (s.m_state != context_state::terminal || s.m_failure != context_failure::recording_failed || !s.m_recording_failed || s.m_uploads_stopped || s.m_error != E_FAIL)
			violate("wrong_state");
		// only frames are gone for good
		const auto presents = counters().m_presents;
		const auto other = app.load(second);
		if (!app.valid(other))
			violate("image_refused_after_recovery");
		app.unload(other);
		for (UINT i = 0; i <= buffers; ++i)
			app.frame(image);
		if (counters().m_presents != presents)
			violate("frame_after_failed_close");
		not_yet(app, 0);
		app.close();
		state("end");
	}

	// recording_failed never becomes healthy, but each stop has its own attempts
	static void recover_poisoned_again() {
		s_context_config config;
		config.m_recovery_attempts = 1;
		c_context context(config);
		c_app app(&context);
		const auto image = begin(app);
		app.frame(image);
		arm({ fault::close, role::frame });
		app.frame(image);
		injected();
		for (int i = 0; i < 2; ++i) {
			disarm();
			gate(app.queue());
			arm({ fault::signal, role::upload, app.queue() });
			if (app.valid(app.load(second)))
				violate("unproven_image_published");
			injected();
			expect(app, context_state::recoverable, context_failure::signal_failed, context_failure::recording_failed, 1);
			not_yet(app, 1);
			expect(app, context_state::recovering, context_failure::signal_failed, context_failure::recording_failed, 0);
			open();
			not_yet(app, 0);
		}
		app.close();
		state("end");
	}

	// all work is done before the device goes, the library just cannot see it
	static void recover_removed() {
		c_app app;
		const auto image = begin(app);
		stop_slot(app, image);
		hide();
		open();
		not_yet(app, 1);
		expect(app, context_state::recovering, context_failure::wait_timeout, context_failure::wait_timeout, 2);
		remove_device();
		not_yet(app, 0);
		expect(app, context_state::terminal, context_failure::device_lost, context_failure::wait_timeout, 2);
		if (!app.lost() || !FAILED(status(app).m_error))
			violate("removal_not_reported");
		not_yet(app, 0);
		app.frame(image);
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	// removal while it works: the next question notices, without a frame in between
	static void recover_healthy_removed() {
		c_app app;
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		remove_device();
		if (recover(app) || !app.lost() || status(app).m_state != context_state::terminal)
			violate("removal_not_reported");
		app.close();
		state("end");
		forget_lost();
		fresh();
	}

	// a closed window gets no targets back, so nothing asks for new ones either
	static void recover_closed_targets() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		release_swapchain_buffers(context);
		gate(app.queue());
		arm({ fault::timeout, role::upload, app.queue() });
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		injected();
		app.click_close();
		forbid_frames("after_close");
		app.frame(image);
		open();
		back(app, 0);
		healthy_again(app);
		if (app.alive())
			violate("closed_window_back");
		if (app.target().needs_resize())
			violate("targets_of_a_closed_window_restored");
		const auto resizes = counters().m_resizes;
		app.frame(image);
		app.frame(image);
		if (counters().m_resizes != resizes)
			violate("targets_of_a_closed_window_restored");
		forgive(app.queue());
		shut_down(app);
		state("end");
	}

	enum class closing { before, stopped, after };

	static void recover_closed(closing when) {
		c_app app;
		const auto image = begin(app);
		const auto other = app.load(second);
		gated_frame(app, image);
		const auto close = [&] {
			app.click_close();
			forbid_frames("after_close");
		};
		if (when == closing::before)
			close();
		arm({ fault::timeout, role::flush, app.queue() });
		app.unload(other);
		injected();
		if (when == closing::stopped)
			close();
		app.frame(image);
		not_yet(app, 0);
		open();
		back(app, 0);
		healthy_again(app);
		if (when == closing::after)
			close();
		if (app.alive())
			violate("closed_window_back");
		app.frame(image);
		app.frame(image);
		if (!recover(app) || app.alive())
			violate("closed_window_back");
		forgive(app.queue());
		state("closed");
		shut_down(app);
		state("end");
	}

	// the globals can lose their window first. the freed object has a page of its own, so reading it shows as well
	static void recover_window_reset() {
		c_app app;
		page_block(sizeof(c_window));
		const auto image = begin(app);
		stop_slot(app, image);
		app.drop_window();
		open();
		set_quiet(quiet::transfer);
		if (recover(app))
			violate("recovered_without_a_window");
		(void)status(app);
		if (recover(app))
			violate("recovered_without_a_window");
		set_quiet(quiet::off);
		app.drop_renderer();
		state("end");
	}

	static void recover_thread() {
		c_app app;
		const auto image = begin(app);
		stop_slot(app, image);
		open();
		c_thread other;
		const auto elsewhere = [&](UINT lines) {
			other.run([&] {
				const auto before = counters().m_messages;
				set_quiet(quiet::all);
				const bool result = recover(app);
				set_quiet(quiet::off);
				if (result)
					violate("recovered_on_another_thread");
				if (counters().m_messages != before + lines)
					violate("wrong_number_of_reports");
			});
		};
		elsewhere(1);
		elsewhere(0);
		expect(app, context_state::recoverable, context_failure::wait_timeout, context_failure::wait_timeout, 3);
		const auto inside = [&] {
			app.begin(image);
			set_quiet(quiet::all);
			if (recover(app))
				violate("recovered_inside_a_frame");
			set_quiet(quiet::off);
			app.end();
		};
		inside();
		back(app, 1);
		healthy_again(app);
		// both answers are the same for a context that works
		elsewhere(0);
		inside();
		back(app, 0);
		draws(app, image);
		shut_down(app);
		state("end");
	}

	// a failed upload list stays unusable. frames never needed it
	static void recover_upload_poison() {
		static constexpr const wchar_t* family = L"Segoe UI";
		c_app app;
		const auto image = begin(app);
		arm({ fault::close, role::upload });
		if (app.valid(app.load(second)))
			violate("unproven_image_published");
		injected();
		const auto check = [&] {
			const auto s = status(app);
			if (s.m_state != context_state::healthy || s.m_failure != context_failure::none || !s.m_uploads_stopped || s.m_recording_failed)
				violate("wrong_state");
			const auto glyphs = counters().m_glyphs;
			if (app.renderer().is_valid(app.renderer().get_font(family, 31)) || app.valid(app.load(second)) || counters().m_glyphs != glyphs)
				violate("upload_on_a_failed_list");
		};
		check();
		draws(app, image);
		stop_slot(app, image);
		open();
		back(app, 1);
		check();
		draws(app, image);
		shut_down(app);
		state("end");
	}

	// removal for a reason that D3D12 does not document: neither lost nor recoverable
	static void recover_unlisted() {
		c_app app;
		const auto image = begin(app);
		stop_slot(app, image);
		arm({ fault::unlisted, role::flush, app.queue() });
		not_yet(app, 1);
		injected();
		expect(app, context_state::terminal, context_failure::device_unconfirmed, context_failure::wait_timeout, 2);
		if (status(app).m_error != E_ACCESSDENIED || !app.lost())
			violate("wrong_error");
		open();
		not_yet(app, 0);
		app.close();
		state("end");
	}

	enum class sizing { same, stopped, flush, released, release };

	static void recover_targets(sizing how) {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		const auto other = app.load(second);
		if (how == sizing::released) {
			release_swapchain_buffers(context);
			gate(app.queue());
			arm({ fault::timeout, role::upload, app.queue() });
			if (app.valid(app.load(second)))
				violate("unproven_image_published");
		} else {
			gated_frame(app, image);
			if (how == sizing::flush)
				app.size(640, 480);
			arm({ fault::timeout, role::flush, app.queue() });
			if (how == sizing::flush)
				app.frame(image);
			else if (how == sizing::release)
				release_swapchain_buffers(context);
			else
				app.unload(other);
		}
		injected();
		if (how == sizing::stopped)
			app.size(640, 480);
		app.frame(image); // clears the renderer's own note of the new size
		open();
		back(app, 0);
		healthy_again(app);
		const auto before = counters();
		const UINT rebuilt = how != sizing::same && how != sizing::release;
		if (rebuilt)
			app.frame(image);
		if (counters().m_presents != before.m_presents || counters().m_resizes != before.m_resizes + rebuilt)
			violate("targets_not_rebuilt");
		draws(app, image);
		if (counters().m_resizes != before.m_resizes + rebuilt)
			violate("targets_rebuilt_again");
		shut_down(app);
		state("end");
	}

	static void recover_fonts() {
		static constexpr const wchar_t* family = L"Segoe UI";
		c_app app;
		const auto image = begin(app);
		stop_slot(app, image);
		auto& r = app.renderer();
		const auto glyphs = counters().m_glyphs;
		if (r.measure_text("A", family, 27).x != 0 || r.is_valid(r.get_font(family, 27)) || counters().m_glyphs != glyphs)
			violate("font_after_a_known_failure");
		open();
		back(app, 1);
		if (r.measure_text("A", family, 27).x <= 0 || !r.is_valid(r.get_font(family, 27)) || counters().m_glyphs == glyphs)
			violate("font_remembered_as_failed");
		draws(app, image);
		shut_down(app);
		state("end");
	}

	static void recover_unload_reload() {
		c_app app;
		const auto image = begin(app);
		image_handle others[] = { app.load(second), app.load(second) };
		const auto freed = credits(app);
		gated_frame(app, image);
		arm({ fault::timeout, role::flush, app.queue() });
		app.unload(others[0]);
		injected();
		app.unload(others[1]);
		app.begin(image);
		app.unload(image);
		app.end();
		if (credits(app) != freed)
			violate("unproven_texture_credited");
		open();
		back(app, 0);
		if (credits(app) != freed + 3)
			violate("texture_not_credited_once");
		const auto fresh_image = app.load(first);
		others[0] = app.load(second);
		if (!app.valid(fresh_image) || !app.valid(others[0]))
			violate("image_refused_after_recovery");
		draws(app, fresh_image);
		draws(app, others[0], second);
		// the next recovery has nothing to do with those slots any more
		stop_slot(app, fresh_image);
		open();
		back(app, 1);
		if (!app.valid(fresh_image) || !app.valid(others[0]))
			violate("replacement_lost");
		draws(app, fresh_image);
		draws(app, others[0], second);
		if (credits(app) != freed + 3)
			violate("texture_not_credited_once");
		shut_down(app);
		state("end");
	}

	// neither the frame whose Signal failed nor one that was never drawn has timestamps
	static void recover_statistics() {
		c_app app;
		const auto image = begin(app);
		app.renderer().set_frame_stats(true);
		for (UINT i = 0; i < buffers; ++i)
			app.frame(image);
		gate(app.queue());
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
		injected();
		s_frame_stats read{};
		require(app.renderer().get_frame_stats(read), "frame statistics");
		const auto failed = read.m_frame_id;
		app.frame(image);
		open();
		back(app, 1);
		uint64_t newest = 0;
		for (UINT i = 0; i < 4 * buffers; ++i) {
			app.frame(image);
			require(app.renderer().get_frame_stats(read), "frame statistics");
			if (!read.m_gpu_valid)
				continue;
			if (read.m_gpu_frame_id == failed || read.m_gpu_frame_id == failed + 1)
				violate("unproven_timestamps_read");
			newest = (std::max)(newest, uint64_t(read.m_gpu_frame_id));
		}
		if (newest <= failed + 1)
			violate("no_timestamps_after_recovery");
		draws(app, image);
		state("recovered");
		shut_down(app);
		state("end");
	}

	// one call reported removal and the device did not. what that call was to create is created again
	static void recover_reported(fault site) {
		c_app app;
		const auto image = begin(app);
		if (site == fault::query)
			app.renderer().set_frame_stats(true);
		else if (site == fault::resize || site == fault::target)
			app.size(640, 480);
		arm({ site });
		if (site == fault::texture || site == fault::staging) {
			if (app.valid(app.load(second)))
				violate("image_without_its_resources");
		} else {
			app.frame(image, site == fault::growth ? 14000 : 0);
		}
		injected();
		const auto now = status(app);
		if (now.m_failure != context_failure::completion_unknown || now.m_error != DXGI_ERROR_DEVICE_REMOVED ||
			(now.m_state != context_state::recoverable && now.m_state != context_state::recovering))
			violate("wrong_state");
		if (app.lost())
			violate("device_lost_reported");
		back(app, now.m_state == context_state::recoverable);
		healthy_again(app);
		if (site == fault::resize || site == fault::target)
			app.frame(image);
		if (site == fault::growth) {
			const auto presents = counters().m_presents;
			app.frame(image, 14000);
			if (counters().m_presents != presents + 1)
				violate("recovered_context_does_not_draw");
		}
		draws(app, image);
		const auto other = app.load(second);
		if (!app.valid(other))
			violate("image_refused_after_recovery");
		state("recovered");
		shut_down(app);
		state("end");
	}

	// what the host may still call while it waits changes nothing about the way back
	static void recover_calls() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		stop_slot(app, image);
		for (int i = 0; i < 2; ++i) {
			set_quiet(quiet::untouched);
			{
				c_scope scope("frozen");
				release_swapchain_buffers(context);
				app.renderer().release_resources();
				if (recreate_swapchain_buffers(context))
					violate("recreated_without_proof");
				app.renderer().post_present();
				app.renderer().wait_for_gpu();
			}
			if (c_app(&context).open())
				violate("stopped_context_initialized");
			set_quiet(quiet::off);
			if (!i)
				not_yet(app, 1);
		}
		expect(app, context_state::recovering, context_failure::wait_timeout, context_failure::wait_timeout, 2);
		open();
		back(app, 0);
		draws(app, image);
		shut_down(app);
		state("end");
	}

	// shut down before the queue is done: kept, and the point of the recovery lets a later setup collect it
	static void recover_abandoned() {
		c_context context;
		c_app app(&context);
		const auto image = begin(app);
		stop_slot(app, image);
		not_yet(app, 1);
		app.close();
		if (!closed(app.queue()))
			violate("waited_after_a_known_failure");
		state("shutdown");
		open();
		fresh();
	}

	static void module_recovered() {
		c_copy copy;
		require(copy.open(false), "copy startup");
		gate(1);
		arm({ fault::timeout, role::frame, 1 });
		for (UINT i = 0; i < buffers + 2; ++i)
			require(copy.calls().m_frame(false), "copy frame");
		injected();
		open();
		if (!copy.calls().m_recover(false))
			violate("not_recovered");
		require(copy.calls().m_frame(false), "copy frame");
		copy.close(false);
		state("end");
		copy.free();
		if (c_copy::loaded())
			violate("module_kept_after_recovery");
	}
#else
	static void without_recovery() {
		c_app app;
		require(app.open(), "startup");
		missing("try_recover");
	}
#endif

	// ---- slice 1b, step 5: limits and what is retained

#if __has_include("dx12_custody.h")
	static constexpr UINT64 mebibyte = 1024 * 1024;
	static constexpr UINT64 retained_limit = 1024 * mebibyte; // the default

	template <typename t_config>
	static t_config with_memory(UINT64 bytes) {
		t_config config;
		if constexpr (requires { config.m_memory_limit; })
			config.m_memory_limit = bytes;
		return config;
	}

	// what the retained entries claim to hold, each of them. publishing an entry again reads the inventory
	static void set_retained(UINT64 bytes) {
		UINT count = 0;
		for (size_t slot = 1; slot <= custody_capacity; ++slot) {
			auto& entry = *custody_entry(slot);
			if (entry.m_phase != custody_phase::retained || !entry.m_inventory)
				continue;
			entry.m_bytes = entry.m_inventory->m_bytes = bytes;
			++count;
		}
		require(count, "retained entry");
	}

	// a context that is gone while its work is queued. once the gate is open that work can be proven
	static void leave_work(c_context& context) {
		c_app app(&context);
		gated_frame(app, begin(app));
		disarm();
		arm({ fault::memory, role::flush, app.queue() });
		app.close();
		injected();
	}

	// refusals of that context, and of the whole library copy where they differ
	static void refused(const c_app& app, UINT64 count, bool by_context = false, UINT64 all = 0) {
#ifdef FGUI_HAS_LIMITS
		const auto limit = !count ? capacity_limit::none : by_context ? capacity_limit::context_bytes : capacity_limit::retained_bytes;
		set_quiet(quiet::all);
		const auto s = status(app);
		set_quiet(quiet::untouched); // takes the table's lock
		const auto r = get_retention_stats();
		set_quiet(quiet::off);
		if (s.m_state != context_state::healthy || s.m_failure != context_failure::none || s.m_uploads_stopped || app.lost())
			violate("refusal_stopped_the_context");
		if (s.m_rejections != count || s.m_last_rejection != limit || r.m_rejections != (all ? all : count) || (count && r.m_last_rejection != limit)) {
			std::printf("refusals: %llu limit %d, all %llu limit %d instead of %llu limit %d\n", s.m_rejections, int(s.m_last_rejection), r.m_rejections,
				int(r.m_last_rejection), count, int(limit));
			violate("refusals_miscounted");
		}
#else
		(void)app, (void)count, (void)by_context, (void)all;
#endif
	}

	static UINT64 bytes_of(const c_app& app, bool peak = false) {
#ifdef FGUI_HAS_LIMITS
		return peak ? status(app).m_peak_bytes : status(app).m_bytes;
#else
		(void)app, (void)peak;
		return 0;
#endif
	}

	static image_handle load(const c_app& app, UINT size) {
		c_scope scope("load");
		const size_t bytes = size_t(size) * size * 4;
		const std::unique_ptr<void, void (*)(void*)> pixels(VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE),
			[](void* memory) { VirtualFree(memory, 0, MEM_RELEASE); });
		require(pixels != nullptr, "image memory");
		return app.renderer().load_image(static_cast<const uint8_t*>(pixels.get()), size, size);
	}

	static void draws_on(const c_app& app, image_handle image, const rgba& color = first) {
		const auto presents = counters().m_presents;
		expect_pixels(app.queue(), &background, &color);
		for (int i = 0; i < 3; ++i)
			app.frame(image);
		if (counters().m_presents != presents + 3)
			violate("refusal_stopped_the_context");
	}

	static void limit_image() {
		c_app app;
		const auto image = begin(app);
		const auto before = counters();
		const auto bytes = bytes_of(app);
		for (UINT i = 1; i <= 3; ++i) {
			if (app.valid(load(app, 8192)))
				violate("image_over_the_limit");
			if (counters().m_resources != before.m_resources || counters().m_executes != before.m_executes)
				violate("created_before_the_check");
			if (bytes_of(app) != bytes)
				violate("refused_bytes_charged");
			refused(app, i, true);
		}
		if (counters().m_messages > before.m_messages + 1)
			violate("refusal_reported_every_time");
		const auto other = app.load(second);
		if (!app.valid(other))
			violate("image_refused_with_room");
		draws_on(app, other, second);
		draws_on(app, image);
		refused(app, 3, true);
#ifdef FGUI_HAS_LIMITS
		const auto large = load(app, 512);
		const auto top = bytes_of(app, true);
		app.unload(large);
		(void)app.load(second);
		if (bytes_of(app, true) != top || top <= bytes_of(app))
			violate("peak_not_kept");
#endif
		app.close();
		state("end");
	}

	// what the last upload of a setup reached at its top is enough for the same again, one byte less is not
	static void limit_exact() {
		static constexpr UINT size = 1024;
		UINT64 top = 0;
		{
			c_context context;
			c_app app(&context);
			(void)begin(app);
			if (!app.valid(load(app, size)))
				violate("image_refused_with_room");
			top = bytes_of(app, true);
			app.close();
		}
		for (const UINT64 less : { 0, 1 }) {
			c_context context(with_memory<s_context_config>(top - less));
			c_app app(&context);
			const auto image = begin(app);
			const auto resources = counters().m_resources;
			if (app.valid(load(app, size)) != !less)
				violate(less ? "image_over_the_limit" : "image_refused_with_room");
			if (counters().m_resources != resources + (less ? 0 : 2))
				violate("created_before_the_check");
			refused(app, less, true);
			draws_on(app, image);
			app.close();
		}
		state("end");
	}

	static void limit_retained_setup() {
		const c_companion companion;
		c_context gone, context;
		leave_work(gone);
		const auto queues = counters().m_queues;
		for (const UINT64 over : { 0, 1 }) {
			set_retained(retained_limit + over);
			if (c_app(&context).open())
				violate("setup_over_the_retained_limit");
			if (counters().m_queues != queues)
				violate("created_before_the_check");
		}
		state("refused");
		set_retained(retained_limit - 1);
		draw_fresh();
		state("below");
		// done, so the next setup collects it before it asks for room
		set_retained(retained_limit);
		open();
		fresh();
	}

	static void limit_retained() {
		static constexpr const wchar_t* family = L"Segoe UI";
		c_context gone, context;
		c_app app(&context);
		const auto image = begin(app);
		auto other = app.load(second);
		leave_work(gone);
		set_retained(retained_limit - 1);
		app.unload(other);
		other = app.load(second);
		if (!app.valid(other))
			violate("image_refused_with_room");
		refused(app, 0);
		set_retained(retained_limit);
		const auto before = counters();
		if (app.valid(app.load(second)))
			violate("image_over_the_limit");
		if (app.renderer().measure_text("A", family, 27).x != 0 || app.renderer().is_valid(app.renderer().get_font(family, 27)))
			violate("font_over_the_limit");
		if (counters().m_resources != before.m_resources || counters().m_executes != before.m_executes)
			violate("created_before_the_check");
		refused(app, 2);
		// frames, cleanup and recovery need nothing new
		draws_on(app, image);
		const auto held = counters().m_held;
		const auto freed = credits(app);
		app.unload(other);
		if (counters().m_held >= held)
			violate("unload_refused");
		// while only a limit is in the way a freed texture says nothing to a font, 3.3
		if (credits(app) != freed)
			violate("freed_texture_counted");
		draws_on(app, image);
#ifdef FGUI_HAS_LIMITS
		stop_slot(app, image);
		open();
		// nobody starts a context meanwhile, so the other entry stays
		back(app, 1);
		draws(app, image);
#endif
		refused(app, 2);
		app.close();
		state("end");
	}

	// a retained context may be over every limit, keeping it is not new memory
	static void limit_overshoot() {
		c_context gone, context;
		c_app app(&context);
		const auto image = begin(app);
		leave_work(gone);
		set_retained(4 * retained_limit);
		gate(app.queue());
		disarm();
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
		injected();
		app.close();
#ifdef FGUI_HAS_LIMITS
		if (get_retention_stats().m_last_failure != context_failure::signal_failed || get_retention_stats().m_retained_entries != 2)
			violate("wrong_retention_counts");
#endif
		state("end");
	}

	enum class over { retained, context, released };

	static void limit_resize(over which) {
		UINT64 limit = 512 * mebibyte;
		if (which == over::context) {
			// enough for all that comes before the resize
			c_context measured;
			c_app app(&measured);
			(void)begin(app);
			limit = bytes_of(app, true);
			app.close();
		}
		c_context gone, context(with_memory<s_context_config>(limit));
		c_app app(&context);
		const auto image = begin(app);
		if (which != over::context) {
			leave_work(gone);
			set_retained(retained_limit);
		}
		app.frame(image);
		app.wait();
		if (which == over::released)
			release_swapchain_buffers(context);
		auto before = counters();
		app.size(1000, 700);
		for (int i = 0; i < 5; ++i)
			app.frame(image);
		if (counters().m_resizes != before.m_resizes)
			violate("resized_over_the_limit");
		const auto drawn = counters().m_presents - before.m_presents;
		if (drawn < 4)
			violate("refusal_stopped_the_context");
		if (which != over::released && counters().m_signals != before.m_signals + drawn)
			violate("flushed_before_the_check");
		draws_on(app, image);
		refused(app, 1, which == over::context);
		// smaller is no new memory
		app.size(320, 240);
		app.frame(image);
		draws_on(app, image);
		if (counters().m_resizes != before.m_resizes + 1)
			violate("smaller_size_refused");
		refused(app, 1, which == over::context);
		// larger than now, but what it had before is not kept for it
		app.size(1000, 700);
		app.frame(image);
		draws_on(app, image);
		if (counters().m_resizes != before.m_resizes + 1)
			violate("resized_over_the_limit");
		refused(app, 2, which == over::context);
		if (which != over::context) {
			set_retained(mebibyte);
			app.size(900, 650);
			app.frame(image);
			draws_on(app, image);
			if (counters().m_resizes != before.m_resizes + 2)
				violate("resize_refused_with_room");
		}
		app.close();
		state("end");
	}

	static void limit_growth() {
		static constexpr UINT extra = 14000;
		c_context gone, context;
		c_app app(&context);
		const auto image = begin(app);
		app.renderer().set_frame_stats(true);
		for (UINT i = 0; i <= buffers; ++i)
			app.frame(image);
		leave_work(gone);
		set_retained(retained_limit);
		const auto before = counters();
		const auto bytes = bytes_of(app);
		UINT reported = 0;
		for (UINT i = 1; i <= 10; ++i) {
			app.frame(image, extra);
			s_frame_stats read{};
			require(app.renderer().get_frame_stats(read), "frame statistics");
			if (counters().m_resources != before.m_resources || read.m_buffer_growths)
				violate("heap_grown_over_the_limit");
			if (!read.m_drawn_instances || !read.m_dropped_instances || read.m_drawn_instances + read.m_dropped_instances != extra + 2)
				violate("prefix_not_drawn");
			if (i == 1)
				reported = counters().m_messages;
			if (bytes_of(app) != bytes)
				violate("refused_bytes_charged");
		}
		if (counters().m_messages != reported || reported == before.m_messages)
			violate("refusal_reported_every_time");
		if (counters().m_presents != before.m_presents + 10)
			violate("refusal_stopped_the_context");
		refused(app, 10);
		state("limited");
		set_retained(mebibyte);
		app.frame(image, extra);
		s_frame_stats read{};
		require(app.renderer().get_frame_stats(read), "frame statistics");
		if (read.m_dropped_instances || !read.m_buffer_growths)
			violate("heap_not_grown_with_room");
		draws_on(app, image);
		app.close();
		state("end");
	}

	static void limit_statistics() {
		c_context gone, context;
		c_app app(&context);
		const auto image = begin(app);
		app.frame(image);
		leave_work(gone);
		set_retained(retained_limit);
		const auto before = counters();
		app.renderer().set_frame_stats(true);
		uint64_t missing = 0;
		const auto frame = [&] {
			app.frame(image);
			s_frame_stats read{};
			require(app.renderer().get_frame_stats(read), "frame statistics");
			missing = read.m_gpu_missing;
			return read.m_gpu_valid;
		};
		for (UINT i = 0; i < 6; ++i)
			if (frame())
				violate("timestamps_over_the_limit");
		if (counters().m_resources != before.m_resources)
			violate("created_before_the_check");
		if (missing != 6)
			violate("wrong_missing_samples");
		if (counters().m_messages > before.m_messages + 1)
			violate("refusal_reported_every_time");
		refused(app, 6);
		state("limited");
		set_retained(mebibyte);
		UINT valid = 0;
		for (UINT i = 0; i < 4 * buffers; ++i)
			valid += frame();
		if (!valid)
			violate("slot_failed_for_good");
		app.close();
		state("end");
	}

	// each part of a setup can be the one that does not fit
	static void limit_setup() {
		const c_companion companion;
		// the buffers alone need more, so there is never a swapchain
		on_chain_release([] { violate("created_before_the_check"); });
		if (c_context context(with_memory<s_context_config>(mebibyte)); c_app(&context).open())
			violate("setup_over_the_limit");
		on_chain_release(nullptr);
		state("refused");
		UINT64 top = 0;
		{
			c_context context;
			c_app app(&context);
			require(app.open(), "setup");
			top = bytes_of(app, true);
			app.close();
		}
		for (UINT i = 0; i <= entries; ++i) {
			c_context context(with_memory<s_context_config>(i ? top * i / (entries + 1) : 1));
			if (c_app(&context).open())
				violate("setup_over_the_limit");
		}
		// the peak of a setup is what it needs
		if (c_context context(with_memory<s_context_config>(top - 1)); c_app(&context).open())
			violate("setup_over_the_limit");
		c_context context(with_memory<s_context_config>(top));
		c_app app(&context);
		if (!app.open())
			violate("setup_refused_with_room");
#ifdef FGUI_HAS_LIMITS
		if (status(app).m_memory_limit != top || status(app).m_peak_bytes != top)
			violate("wrong_limit_shown");
		if (get_retention_stats().m_rejections != entries + 3 || get_retention_stats().m_last_rejection != capacity_limit::context_bytes)
			violate("refusals_miscounted");
#endif
		app.close();
		fresh();
	}

	// a limit for every step of a setup: what does not fit is refused before it exists, not by the step after it
	static void limit_setup_steps() {
		const c_companion companion;
		std::vector<UINT64> steps;
		{
			c_context context;
			c_app app(&context);
			require(app.open(), "setup");
			steps = creations();
#ifdef FGUI_HAS_LIMITS
			if (status(app).m_bytes != counters().m_held || status(app).m_peak_bytes != *std::max_element(steps.begin(), steps.end()))
				violate("wrong_bytes_shown");
#endif
			app.close();
		}
		require(steps.size() >= 10 && !counters().m_held, "every step of a setup");
		std::sort(steps.begin(), steps.end());
		steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
		for (const auto step : steps) {
			const auto from = creations().size();
			if (c_context context(with_memory<s_context_config>(step - 1)); c_app(&context).open())
				violate("setup_over_the_limit");
			if (std::any_of(creations().begin() + from, creations().end(), [&](UINT64 held) { return held >= step; }))
				violate("created_over_the_limit");
			if (counters().m_held)
				violate("bytes_left_by_a_refused_setup");
		}
		state("end");
	}

	// what a context claims to hold is what it was given: swapchains replace each other, heaps and images do not
	static void limit_bytes() {
		static constexpr UINT extra = 14000;
		c_app app;
		const auto check = [&] {
			if (bytes_of(app) != counters().m_held)
				violate("wrong_bytes_shown");
		};
		const auto image = begin(app);
		app.renderer().set_frame_stats(true);
		app.frame(image);
		check();
		const int width = int(app.target().width), height = int(app.target().height);
		UINT64 smallest = UINT64_MAX, largest = 0;
		for (UINT i = 0; i < 2 * buffers; ++i)
			app.frame(image);
		const auto start = bytes_of(app);
		for (const auto [w, h] : { std::pair{ 320, 240 }, std::pair{ 1000, 700 }, std::pair{ 400, 200 }, std::pair{ width, height } }) {
			app.size(w, h);
			app.frame(image);
			check();
			draws_on(app, image);
			check();
			smallest = (std::min)(smallest, bytes_of(app));
			largest = (std::max)(largest, bytes_of(app));
		}
		if (smallest >= start || largest <= start || bytes_of(app) != start)
			violate("resize_not_credited");
		const auto large = load(app, 512);
		check();
		app.frame(image, extra);
		check();
		app.unload(large);
		for (UINT i = 0; i < 2 * buffers; ++i)
			app.frame(image);
		check();
		app.close();
		if (counters().m_held)
			violate("bytes_left");
		state("end");
	}

	static c_dx12_backend& account_of(const c_app& app) {
		return dynamic_cast<c_dx12_backend&>(*s_backend_access::get(&app.renderer()));
	}
	// after a refused enlargement the window is larger than its buffers. rebuilding them must neither forget that nor take more
	static void limit_bytes_refused(bool resized) {
		UINT64 limit = 0;
		{
			c_context measured;
			c_app app(&measured);
			(void)begin(app);
			limit = bytes_of(app, true);
			app.close();
		}
		c_context context(with_memory<s_context_config>(limit));
		c_app app(&context);
		const auto check = [&] {
			if (counters().m_held > limit)
				violate("created_over_the_limit");
			if (bytes_of(app) != counters().m_held)
				violate("wrong_bytes_shown");
		};
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		app.size(1000, 700);
		app.frame(image);
		app.frame(image);
		check();
		const auto rebuild = [&](bool draws) {
			for (int i = 0; i < 4; ++i) {
				// without a resize in between: released first while the window still has the refused size, later twice in a row
				if (resized ? i > 1 : i != 1)
					release_swapchain_buffers(context);
				if (!recreate_swapchain_buffers(context))
					violate("refusal_stopped_the_context");
				check();
				if (draws) {
					draws_on(app, image);
					check();
				}
			}
		};
		if (!resized)
			rebuild(true);
		else {
			// smaller than what was refused and still too large, then one that fits. no frame sees either before the rebuild
			app.size(900, 650);
			rebuild(false);
			app.size(320, 240);
			rebuild(false);
			app.frame(image);
			draws_on(app, image);
			app.size(1000, 700);
			rebuild(false);
		}
		app.size(320, 240);
		app.frame(image);
		draws_on(app, image);
		check();
		app.close();
		state("end");
	}

	// the globals can lose their window first, against the documented order. the freed object has a page of its own, so reading
	// it shows as well. the buffers keep the size they have
	static void limit_bytes_window_reset() {
		c_app app;
		page_block(sizeof(c_window));
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		const auto size = account_of(app).target_desc;
		app.drop_window();
		for (int i = 0; i < 4; ++i) {
			const auto before = counters();
			if (i > 1)
				release_swapchain_buffers();
			if (!recreate_swapchain_buffers())
				violate("targets_not_rebuilt");
			const auto& now = account_of(app).target_desc;
			if (counters().m_resizes != before.m_resizes + 1 || now.Width != size.Width || now.Height != size.Height)
				violate("wrong_size_without_a_window");
			if (bytes_of(app) != counters().m_held || counters().m_held != before.m_held)
				violate("wrong_bytes_shown");
		}
		app.drop_renderer();
		state("end");
	}

	// window.reset() before render.reset(), against the documented order. the freed window has a page of its own, so any access
	// shows. nothing is recorded, presented or resized any more
	enum class after_window { ended, abandoned, forgotten, open_ended, targets };
	static void window_reset_first(after_window what) {
		c_app app;
		page_block(sizeof(c_window));
		const auto image = begin(app);
		app.frame(image);
		app.wait();
		auto& r = app.renderer();
		r.use_window_dpi();
		if (what == after_window::forgotten || what == after_window::open_ended)
			app.begin(image);
		else if (what == after_window::ended)
			app.size(320, 240); // the next frame would have to resize
		app.drop_window();
		const auto before = counters();
		if (what == after_window::open_ended)
			app.end();
		for (int i = 0; i < 3; ++i) {
			if (what == after_window::targets) {
				if (i)
					r.release_resources();
				if (i < 2)
					r.create_resources();
				else if (!recreate_swapchain_buffers())
					violate("targets_not_rebuilt");
			}
			{
				c_scope scope("begin_frame");
				r.begin_frame();
			}
			r.draw_image(image, { 0, 0 }, { 8, 8 });
			(void)r.logical_mouse_position();
			c_scope scope("end_frame");
			if (what == after_window::abandoned)
				r.abandon_frame();
			else
				r.end_frame();
		}
		if (counters().m_presents != before.m_presents || counters().m_executes != before.m_executes)
			violate("frame_without_a_window");
		if (what != after_window::targets && counters().m_resizes != before.m_resizes)
			violate("resized_without_a_window");
		if (recover(app))
			violate("recovered_without_a_window");
		app.drop_renderer();
		state("end");
	}

	// a minimized window has no client area, but its new buffers have a size
	static void limit_bytes_minimized() {
		c_app app;
		const auto check = [&] {
			if (bytes_of(app) != counters().m_held)
				violate("wrong_bytes_shown");
		};
		const auto image = begin(app);
		app.frame(image);
		ShowWindow(app.target().handle, SW_SHOWMINNOACTIVE);
		app.pump();
		require(IsIconic(app.target().handle), "minimized window");
		for (int i = 0; i < 2; ++i) {
			(void)recreate_swapchain_buffers();
			check();
		}
		ShowWindow(app.target().handle, SW_SHOWNOACTIVATE);
		app.pump();
		app.frame(image);
		check();
		draws_on(app, image);
		check();
		app.close();
		state("end");
	}

	// another thread raises the limit between the refusal and the moment the context remembers it. here the refusal's own line does
	static void limit_font_raised() {
		static constexpr const wchar_t* family = L"Segoe UI";
		c_context gone, context;
		c_app app(&context);
		const auto image = begin(app);
		leave_work(gone);
		set_retained(retained_limit);
		bool raised = false;
		on_message("refused", [&] { raised = set_retention_limit(4 * retained_limit); });
		const auto glyphs_before = counters().m_glyphs;
		if (app.renderer().measure_text("A", family, 60).x > 0)
			violate("font_over_the_limit");
		require(raised, "line of the first refusal");
		const auto once = counters().m_glyphs - glyphs_before;
		bool there = false;
		for (UINT i = 0; i < 2 * buffers; ++i) {
			app.frame(image);
			there = app.renderer().measure_text("A", family, 60).x > 0;
		}
		if (!there)
			violate("font_remembered_as_failed");
		if (counters().m_glyphs != glyphs_before + 2 * once)
			violate("font_rasterized_again");
		app.close();
		state("end");
	}

	// more room than at the refusal is not enough, the font has to fit. it does as soon as exactly its bytes are left
	static void limit_font_size() {
		static constexpr const wchar_t* family = L"Segoe UI";
		static constexpr int pixels = 60;
		c_context gone;
		UINT64 before = 0, need = 0;
		{
			c_context measured;
			c_app app(&measured);
			(void)begin(app);
			(void)load(app, 256);
			before = bytes_of(app);
			if (app.renderer().measure_text("A", family, pixels).x <= 0)
				violate("font_refused_with_room");
			need = 2 * (bytes_of(app) - before); // its upload buffer is as large as its texture
			app.close();
		}
		leave_work(gone);
		for (const UINT64 lacks : { UINT64(64 * 1024), UINT64(0) }) {
			set_retained(mebibyte);
			c_context context(with_memory<s_context_config>(before + need - lacks));
			c_app app(&context);
			const auto image = begin(app);
			const auto large = load(app, 256);
			if (!app.valid(large))
				violate("image_refused_with_room");
			const auto there = [&] {
				app.frame(image);
				return app.renderer().measure_text("A", family, pixels).x > 0;
			};
			const auto glyphs_before = counters().m_glyphs;
			set_retained(retained_limit); // no room at all
			if (app.valid(load(app, 2048))) // much larger and refused first, the smallest one counts
				violate("image_over_the_limit");
			if (there())
				violate("font_over_the_limit");
			const auto once = counters().m_glyphs - glyphs_before;
			set_retained(mebibyte);
			for (UINT i = 0; i < 2 * buffers; ++i) {
				const bool loaded = there();
				if (loaded && lacks)
					violate("font_over_the_limit");
				if (counters().m_glyphs != glyphs_before + (lacks ? 1 : 2) * once)
					violate(lacks ? "font_rasterized_again" : "font_remembered_as_failed");
				if (!loaded && !lacks)
					violate("font_remembered_as_failed");
			}
			if (lacks) {
				app.unload(large);
				(void)there();
				if (!there())
					violate("font_remembered_as_failed");
			}
			if (counters().m_glyphs != glyphs_before + 2 * once)
				violate("font_rasterized_again");
			app.close();
		}
		state("end");
	}

	static bool written(const c_app& app, int pixels) {
		return app.renderer().measure_text("A", L"Segoe UI", pixels).x > 0;
	}


	// a refused font beside an image that is replaced in every frame. those freed textures say nothing about it
	static void limit_font_replaced() {
		c_app app;
		const auto image = begin(app);
		auto shown = load(app, 16);
		const auto replace = [&] {
			const auto next = load(app, 16);
			if (!app.valid(next))
				violate("image_refused_with_room");
			app.unload(std::exchange(shown, next));
			app.frame(image);
		};
		// without a refusal every freed texture counts, as ever
		const auto counts = [&] {
			const auto freed = credits(app);
			for (UINT i = 1; i <= 5; ++i) {
				replace();
				if (credits(app) != freed + i)
					violate("texture_not_credited_once");
			}
		};
		counts();
		auto& account = account_of(app);
		const auto limit = std::exchange(account.m_limit, account.m_bytes + 256 * 1024);
		const auto glyphs_before = counters().m_glyphs;
		if (written(app, 60))
			violate("font_over_the_limit");
		const auto once = counters().m_glyphs - glyphs_before;
		for (int i = 0; i < 50; ++i) {
			replace();
			if (written(app, 60))
				violate("font_over_the_limit");
		}
		if (counters().m_glyphs != glyphs_before + once)
			violate("font_rasterized_again");
		account.m_limit = limit;
		if (!written(app, 60))
			violate("font_remembered_as_failed");
		if (counters().m_glyphs != glyphs_before + 2 * once)
			violate("font_rasterized_again");
		counts();
		app.close();
		state("end");
	}

	// one font waits for memory and a smaller one for a slot. each gets what it waits for
	static void limit_font_slots() {
		static constexpr int large = 60, little = 12;
		UINT64 needs[2]{};
		{
			c_context measured;
			c_app app(&measured);
			(void)begin(app);
			for (const int pixels : { large, little }) {
				const auto before = bytes_of(app);
				if (!written(app, pixels))
					violate("font_refused_with_room");
				needs[pixels == little] = 2 * (bytes_of(app) - before);
			}
			app.close();
		}
		static constexpr UINT64 texture = 64 * 1024;
		require(needs[0] > needs[1] + 2 * texture, "two sizes of fonts");
		c_context context;
		c_app app(&context);
		std::vector<image_handle> images{ begin(app) };
		const auto fill = [&](size_t count) {
			while (images.size() < count) {
				images.push_back(app.load(second));
				if (!app.valid(images.back()))
					violate("image_refused_with_room");
			}
		};
		fill(texture_capacity - 1);
		auto& account = account_of(app);
		const auto limit = std::exchange(account.m_limit, account.m_bytes + needs[1] + texture);
		const auto glyphs_before = counters().m_glyphs;
		if (written(app, large))
			violate("font_over_the_limit");
		fill(texture_capacity);
		account.m_limit = account.m_bytes + needs[1];
		// the image's handle is free at once, its texture only after the frame
		app.begin(images[0]);
		app.unload(images[1]);
		app.unload(images[3]); // so the small font does not take the last slot from the large one
		require(!written(app, little), "full table");
		app.end();
		const auto once = counters().m_glyphs - glyphs_before;
		bool there = false;
		for (UINT i = 0; i < 2 * buffers; ++i) {
			app.frame(images[0]);
			there = written(app, little);
			if (written(app, large))
				violate("font_over_the_limit");
		}
		if (!there)
			violate("font_for_a_slot_lost");
		// the large one may have been tried once more with it, and not again when nobody waits for a slot
		if (counters().m_glyphs > glyphs_before + 2 * once)
			violate("font_rasterized_again");
		const auto glyphs = counters().m_glyphs;
		app.unload(images[2]);
		for (UINT i = 0; i < 2 * buffers; ++i) {
			app.frame(images[0]);
			if (written(app, large))
				violate("font_over_the_limit");
		}
		if (counters().m_glyphs != glyphs)
			violate("font_rasterized_again");
		account.m_limit = limit;
		if (!written(app, large) || !written(app, little))
			violate("font_remembered_as_failed");
		app.close();
		state("end");
	}

	// a huge image was refused for good, and then real memory ran out for a font. the next freed texture helps it
	static void limit_font_starved() {
		c_app app;
		const auto image = begin(app);
		const auto other = load(app, 16);
		if (app.valid(load(app, 8192)))
			violate("image_over_the_limit");
		const auto glyphs_before = counters().m_glyphs;
		starve();
		require(!written(app, 60), "font without memory");
		const auto once = counters().m_glyphs - glyphs_before;
		for (UINT i = 0; i < 2 * buffers; ++i) {
			app.frame(image);
			if (written(app, 60))
				violate("font_rasterized_again");
		}
		app.unload(other);
		app.frame(image);
		if (!written(app, 60))
			violate("font_remembered_as_failed");
		if (counters().m_glyphs != glyphs_before + 2 * once)
			violate("font_rasterized_again");
		app.close();
		state("end");
	}

	enum class room { retained, image, heap, unasked };

	// a font that did not fit is rasterized again once its bytes are left, and only then
	static void limit_font(room how) {
		static constexpr const wchar_t* family = L"Segoe UI";
		static constexpr int pixels = 60;
		static constexpr UINT extra = 14000;
		c_context gone, measured;
		UINT64 limit = 512 * mebibyte;
		if (how != room::retained) {
			// the same steps, and then the font to see what it needs. its upload buffer is as large as its texture, so it lacks
			// less than what the replaced heap or the image gives back
			c_app app(&measured);
			const auto image = begin(app);
			(void)load(app, 256);
			if (how >= room::heap)
				app.frame(image, extra);
			const auto before = bytes_of(app);
			if (app.renderer().measure_text("A", family, pixels).x <= 0)
				violate("font_refused_with_room");
			limit = before + 2 * (bytes_of(app) - before) - 64 * 1024;
			app.close();
		}
		const auto glyphs_before = counters().m_glyphs;
		c_context context(with_memory<s_context_config>(limit));
		c_app app(&context);
		auto image = begin(app);
		const auto large = load(app, 256);
		if (!app.valid(large))
			violate("image_refused_with_room");
		if (how == room::retained) {
			leave_work(gone);
			set_retained(retained_limit);
		}
		const auto ask = [&] {
			auto& r = app.renderer();
			r.begin_frame();
			r.draw_text("A", { 0, 0 }, family, pixels, { 1.f, 1.f, 1.f, 1.f });
			r.draw_image(image, { 8, 12 }, { 24, 16 });
			r.end_frame();
			return r.measure_text("A", family, pixels).x > 0;
		};
		if (how >= room::heap)
			app.frame(image, extra); // the old heap goes when its slot comes round
		if (app.renderer().measure_text("A", family, pixels).x > 0)
			violate("font_over_the_limit");
		const auto once = counters().m_glyphs - glyphs_before;
		require(once, "glyphs of the font");
		if (how == room::unasked) {
			// the room comes back while nobody asks for the font, and a huge image is refused with it. the font fits all the same
			for (UINT i = 0; i < 2 * buffers; ++i)
				app.frame(image);
			if (app.valid(load(app, 8192)))
				violate("image_over_the_limit");
		} else if (how == room::heap) {
			for (UINT i = 0; i < 2 * buffers; ++i) {
				const bool there = ask();
				if (there != (counters().m_glyphs != glyphs_before + once))
					violate("font_retry_without_room");
			}
		} else {
			// a small image that fits says nothing about the font, and neither does a huge one that never will
			const auto fits = app.load(second);
			if (app.valid(fits) != (how == room::image))
				violate("image_over_the_limit");
			for (UINT i = 0; i < 100; ++i) {
				if (i % 2 && app.valid(load(app, 2048)))
					violate("image_over_the_limit");
				if (ask())
					violate("font_over_the_limit");
			}
			if (counters().m_glyphs != glyphs_before + once)
				violate("font_rasterized_again");
			if (how == room::image)
				app.unload(large);
			else
				set_retained(mebibyte);
		}
		for (UINT i = 0; i < 2 * buffers; ++i)
			ask();
		if (!ask())
			violate("font_remembered_as_failed");
		if (counters().m_glyphs != glyphs_before + 2 * once)
			violate("font_rasterized_again");
		app.close();
		state("end");
	}
#endif

#if defined(FGUI_HAS_LIMITS)
	// only the window is left, and somebody still has it. it counts as retained, but no later setup may collect it
	static void retention_window_alive() {
		c_app app;
		app.frame(begin(app));
		const auto hwnd = app.target().handle;
		app.drop_renderer();
		if (get_retention_stats().m_retained_entries != 1)
			violate("wrong_retention_counts");
		draw_fresh();
		if (!IsWindow(hwnd) || window->handle != hwnd)
			violate("live_window_collected");
		app.drop_window();
		if (IsWindow(hwnd) || get_retention_stats().m_entries)
			violate("window_left");
		state("end");
	}

	static void limit_extreme() {
		const c_companion companion;
		const auto initial = get_retention_stats();
		c_context gone[2], context(with_memory<s_context_config>(UINT64_MAX));
		c_app app(&context);
		const auto image = begin(app);
		if (initial.m_retained_limit != retained_limit || initial.m_entry_limit != entries || initial.m_entries || initial.m_rejections ||
			initial.m_last_rejection != capacity_limit::none || initial.m_last_failure != context_failure::none)
			violate("wrong_retention_defaults");
		if (set_retention_limit(0) || get_retention_stats().m_retained_limit != retained_limit)
			violate("limit_of_zero_accepted");
		for (auto& other : gone)
			leave_work(other);
		if (!set_retention_limit(UINT64_MAX))
			violate("limit_refused");
		set_retained(UINT64_MAX / 2);
		if (get_retention_stats().m_retained_bytes != UINT64_MAX - 1 || !app.valid(app.load(second)))
			violate("image_refused_with_room");
		set_retained(UINT64_MAX / 2 + 2);
		if (get_retention_stats().m_retained_bytes != UINT64_MAX)
			violate("retained_bytes_wrapped");
		if (app.valid(app.load(second)))
			violate("image_over_the_limit");
		// a lower value counts at once and frees nothing
		set_retained(10);
		const auto refusals = get_retention_stats().m_rejections;
		if (!set_retention_limit(20) || app.valid(app.load(second)) || get_retention_stats().m_retained_entries != 2)
			violate("image_over_the_limit");
		if (get_retention_stats().m_rejections != refusals + 1)
			violate("refusals_miscounted");
		if (!set_retention_limit(21) || !app.valid(app.load(second)))
			violate("image_refused_with_room");
		// the context's own sum must not wrap either
		auto& account = dynamic_cast<c_dx12_backend&>(*s_backend_access::get(&app.renderer()));
		const auto held = std::exchange(account.m_bytes, UINT64_MAX - 1);
		if (app.valid(app.load(second)) || get_retention_stats().m_last_rejection != capacity_limit::context_bytes ||
			status(app).m_last_rejection != capacity_limit::context_bytes)
			violate("context_bytes_wrapped");
		account.m_bytes = held;
		draws_on(app, image);
		app.close();
		state("end");
	}

	static void limit_entries() {
		std::vector<std::unique_ptr<c_context>> contexts;
		const c_companion companion;
		for (UINT i = 0; i < entries; ++i) {
			contexts.push_back(std::make_unique<c_context>());
			require(c_app(contexts.back().get()).open(), "eight contexts");
		}
		const auto before = counters();
		c_context ninth;
		if (c_app(&ninth).open())
			violate("ninth_context_opened");
		const auto stats = get_retention_stats();
		if (stats.m_entries != entries || stats.m_retained_entries || stats.m_retained_bytes || stats.m_rejections != 1 || stats.m_last_rejection != capacity_limit::contexts)
			violate("refusals_miscounted");
		if (counters().m_devices != before.m_devices)
			violate("created_before_the_check");
		contexts.clear();
		if (get_retention_stats().m_entries)
			violate("wrong_retention_counts");
		state("end");
	}

	// unlike a slot, a flush that ran out has a point for everything, so a later setup can collect it
	static void stop_unload(c_app& app, image_handle image, image_handle other) {
		gated_frame(app, image);
		arm({ fault::timeout, role::flush, app.queue() });
		app.unload(other);
		injected();
	}

	static bool holds(const s_retention_stats& stats, const s_context_status& gone) {
		return stats.m_retained_entries == 1 && stats.m_retained_events == gone.m_events && stats.m_retained_resources == gone.m_native_resources &&
			stats.m_retained_bytes == gone.m_bytes;
	}

	static s_retention_stats seen_while_disposing;
	static bool answered_while_disposing = false;

	static void retention_stats() {
		const c_companion companion;
		c_context first_context, second_context;
		c_app a(&first_context), b(&second_context);
		(void)begin(a);
		const auto image = begin(b);
		stop_unload(b, image, load(b, 512));
		const auto gone = status(b);
		if (get_retention_stats().m_entries != 2 || get_retention_stats().m_retained_entries || get_retention_stats().m_retained_bytes)
			violate("wrong_retention_counts");
		b.close();
		set_quiet(quiet::untouched);
		const auto stats = get_retention_stats();
		set_quiet(quiet::off);
		if (!holds(stats, gone) || stats.m_entries != 2 || stats.m_peak_retained_bytes != gone.m_bytes || stats.m_last_failure != context_failure::wait_timeout)
			violate("wrong_retention_counts");
		state("retained");
		open();
		// asked by another thread while this one takes the inventory apart. that must neither wait for it nor look into it
		on_chain_release([] {
			const std::unique_ptr<void, decltype(&CloseHandle)> done(CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle);
			std::thread reader([&] {
				seen_while_disposing = get_retention_stats();
				SetEvent(done.get());
			});
			if (WaitForSingleObject(done.get(), 5000) != WAIT_OBJECT_0)
				violate("statistics_wait_for_the_owner");
			answered_while_disposing = true;
			reader.join();
		});
		c_context third_context;
		c_app c(&third_context);
		require(c.open(), "third setup");
		require(answered_while_disposing, "swapchain of the retained context");
		if (!holds(seen_while_disposing, gone))
			violate("torn_retention_counts");
		const auto after = get_retention_stats();
		if (after.m_entries != 2 || after.m_retained_entries || after.m_retained_events || after.m_retained_resources || after.m_retained_bytes ||
			after.m_peak_retained_bytes != gone.m_bytes || after.m_last_failure != context_failure::wait_timeout)
			violate("wrong_retention_counts");
		c.close();
		a.close();
		state("end");
	}

	// what is left counts from the first half of the handover on, as its bytes do
	static void retention_handover() {
		c_app app;
		const auto image = begin(app);
		stop_unload(app, image, load(app, 512));
		const auto gone = status(app);
		app.drop_renderer();
		if (!holds(get_retention_stats(), gone) || get_retention_stats().m_entries != 1)
			violate("wrong_retention_counts");
		app.drop_window();
		if (!holds(get_retention_stats(), gone) || get_retention_stats().m_entries != 1)
			violate("wrong_retention_counts");
		state("retained");
		fresh();
	}

	// an entry that only keeps its window still takes one of the eight
	static void retention_window() {
		const auto expect_entry = [](uint32_t retained) {
			const auto s = get_retention_stats();
			if (s.m_entries != 1 || s.m_retained_entries != retained || s.m_retained_events || s.m_retained_resources || s.m_retained_bytes ||
				s.m_last_failure != context_failure::none)
				violate("wrong_retention_counts");
		};
		c_context context;
		c_app app(&context), next;
		(void)begin(app);
		expect_entry(0);
		{
			c_thread other;
			other.run([&] { app.shut(); });
		}
		expect_entry(1);
		state("drained");
		(void)begin(next);
		expect_entry(0);
		next.drop_renderer();
		expect_entry(1);
		next.drop_window();
		if (get_retention_stats().m_entries || get_retention_stats().m_retained_entries)
			violate("wrong_retention_counts");
		state("end");
	}

	// a reader that never stops sees the whole entry or none of it
	static void retention_reader() {
		const c_companion companion;
		c_context contexts[2];
		c_app app(&contexts[0]);
		const auto image = begin(app);
		stop_unload(app, image, load(app, 512));
		const auto gone = status(app);
		std::atomic<bool> stop = false, torn = false;
		std::atomic<UINT> whole = 0;
		std::thread reader([&] {
			while (!stop) {
				const auto stats = get_retention_stats();
				if (holds(stats, gone))
					++whole;
				else if (stats.m_retained_entries || stats.m_retained_events || stats.m_retained_resources || stats.m_retained_bytes)
					torn = true;
			}
		});
		app.close();
		const auto start = GetTickCount64();
		while (!whole && GetTickCount64() - start < 5000)
			Sleep(1);
		open();
		c_app next(&contexts[1]);
		const bool opened = next.open();
		stop = true;
		reader.join();
		require(opened, "second setup");
		if (!whole || torn)
			violate("torn_retention_counts");
		next.close();
		state("end");
	}
#elif __has_include("dx12_custody.h")
	static void without_limits() {
		c_app app;
		require(app.open(), "startup");
		missing("get_retention_stats");
	}
#endif

	// copy.dll still has queued work, so its destructors would call into the guards if they ran
	static void crash(void (*end)(const s_copy_calls&)) {
		c_copy copy;
		require(copy.open(false), "copy startup");
		gate(1);
		require(copy.calls().m_frame(false) && closed(1), "gated copy frame");
		end(copy.calls());
	}

	static void misuse(const char* action) {
		c_app app;
		gated_frame(app, begin(app));
		guard(action);
	}
}

using namespace fgui::tests::standalone;

// FGUI_TEST names its function after the line, which cannot tell the five cases of one fault set apart
#define STANDALONE_TEST(name, ...) \
	static const fgui::tests::s_registration registration_##name{ #name, [] { start(#name); __VA_ARGS__; } };
#define STANDALONE_CASE(name, call) STANDALONE_TEST(name, call; finish())
#define STANDALONE_EXIT_CASE(name, call) STANDALONE_TEST(name, call; finish(true); set_quiet(quiet::all))
#ifdef FGUI_HAS_RECOVERY
#define STANDALONE_RECOVERY_CASE(name, call) STANDALONE_TEST(name, call; finish())
#else
#define STANDALONE_RECOVERY_CASE(name, call) STANDALONE_TEST(name, without_recovery())
#endif
#if __has_include("dx12_custody.h")
#define STANDALONE_LIMIT_CASE(name, call) STANDALONE_TEST(name, call; finish())
#else
#define STANDALONE_LIMIT_CASE(name, call) STANDALONE_TEST(name, unreached())
#endif
#if defined(FGUI_HAS_LIMITS)
#define STANDALONE_RETENTION_CASE(name, call) STANDALONE_TEST(name, call; finish())
#elif __has_include("dx12_custody.h")
#define STANDALONE_RETENTION_CASE(name, call) STANDALONE_TEST(name, without_limits())
#else
#define STANDALONE_RETENTION_CASE(name, call) STANDALONE_TEST(name, unreached())
#endif
#define STANDALONE_FAULTS(name, call) \
	STANDALONE_CASE(name##_register, call(fault::registration)) \
	STANDALONE_CASE(name##_wait, call(fault::wait)) \
	STANDALONE_CASE(name##_early, call(fault::early)) \
	STANDALONE_CASE(name##_sentinel, call(fault::sentinel))

STANDALONE_CASE(healthy, healthy())
STANDALONE_CASE(blocked, blocked())
STANDALONE_CASE(window_creation, refused_setup(fault::window))
STANDALONE_CASE(window_binding, refused_setup(fault::user_data))
STANDALONE_CASE(module_refused, refused_setup(fault::module))
STANDALONE_CASE(backend_object, refused_object(part::backend))
STANDALONE_CASE(renderer_object, refused_object(part::renderer))
STANDALONE_CASE(renderer_member, refused_object(part::resources))
STANDALONE_CASE(ninth_context, ninth_context())
STANDALONE_CASE(close_idle, close_idle())
STANDALONE_CASE(close_then_frame, close_frame(false))
STANDALONE_CASE(close_open_frame, close_frame(true))
STANDALONE_CASE(close_window, close_window())
STANDALONE_CASE(close_shutdown, close_nested(WM_WINDOWPOSCHANGING, false))
STANDALONE_CASE(close_restart, close_nested(WM_WINDOWPOSCHANGING, true))
STANDALONE_CASE(close_capture, close_nested(WM_CAPTURECHANGED, false))
STANDALONE_CASE(shutdown_global, shutdown(fault::signal, true))
STANDALONE_CASE(shutdown_signal, shutdown(fault::signal))
STANDALONE_FAULTS(shutdown, shutdown)
STANDALONE_CASE(shutdown_interleaved, shutdown_interleaved())
STANDALONE_CASE(frame_custody, frame_custody())
STANDALONE_CASE(shutdown_statistics, shutdown_statistics())
STANDALONE_CASE(sibling_healthy, sibling(false))
STANDALONE_CASE(sibling_shutdown, sibling(true))
STANDALONE_CASE(foreign_window, foreign_window())
STANDALONE_CASE(window_user_data, window_user_data())
STANDALONE_CASE(owner_ended, owner_ended())
STANDALONE_CASE(owner_reused, owner_reused())
STANDALONE_CASE(thread_reset, thread_reset())
STANDALONE_CASE(thread_destroy, thread_destroy())
STANDALONE_CASE(thread_destroy_eight, thread_destroy_eight())
STANDALONE_CASE(thread_destroy_failed, thread_destroy_failed(false))
STANDALONE_CASE(thread_ended, thread_ended())
STANDALONE_CASE(thread_destroy_quit, thread_destroy_quit())
STANDALONE_CASE(destroy_vetoed, destroy_refused(true))
STANDALONE_CASE(destroy_failed, destroy_refused(false))
STANDALONE_CASE(memory_collected, memory_collected())
STANDALONE_CASE(mixed_windows, mixed_windows())
STANDALONE_CASE(exit_legacy, exit_open(true))
STANDALONE_CASE(exit_context, exit_open(false))
STANDALONE_CASE(upload_signal_opened, upload_opened(fault::signal))
STANDALONE_CASE(upload_register_opened, upload_opened(fault::registration))
STANDALONE_CASE(upload_memory_opened, upload_opened(fault::memory))
STANDALONE_CASE(event_unknown, event_unknown(fault::registration))
STANDALONE_CASE(event_unknown_wait, event_unknown(fault::wait))
STANDALONE_CASE(event_unknown_early, event_unknown(fault::early))
STANDALONE_CASE(removed_signal, removed_signal())
STANDALONE_CASE(unwind_vertices, startup(1, true))
STANDALONE_CASE(unwind_indices, startup(2, true))
STANDALONE_CASE(unwind_white, startup(3, true))
STANDALONE_CASE(unwind_transparent, startup(4, true))
STANDALONE_CASE(module_copies, module_copies())
STANDALONE_CASE(module_unload, module_unload())
STANDALONE_EXIT_CASE(module_exit_legacy, module_exit(true))
STANDALONE_EXIT_CASE(module_exit_context, module_exit(false))

STANDALONE_CASE(upload_framed, upload_framed(fault::signal))
STANDALONE_CASE(upload_framed_wait, upload_framed(fault::wait))
STANDALONE_CASE(upload_signal, upload(fault::signal))
STANDALONE_FAULTS(upload, upload)
STANDALONE_CASE(upload_exhausted, upload_exhausted())
STANDALONE_CASE(frame_signal, frame_signal(0))
STANDALONE_CASE(frame_retired, frame_signal(14000))
STANDALONE_CASE(frame_statistics, frame_signal(0, true))
STANDALONE_CASE(unload_signal, unload(fault::signal))
STANDALONE_FAULTS(unload, unload)
STANDALONE_CASE(unload_deferred, unload_deferred())
STANDALONE_CASE(unload_two, unload_two())
STANDALONE_CASE(resize_signal, resize(fault::signal))
STANDALONE_FAULTS(resize, resize)
STANDALONE_CASE(unload_memory, unload(fault::memory))
STANDALONE_CASE(release_signal, release(fault::signal))
STANDALONE_FAULTS(release, release)
STANDALONE_CASE(recreate_signal, recreate(fault::signal))
STANDALONE_FAULTS(recreate, recreate)
STANDALONE_FAULTS(slot, slot)
STANDALONE_CASE(slot_memory, slot(fault::memory))
STANDALONE_CASE(slot_never, slot_never())
STANDALONE_CASE(startup_vertices, startup(1, false))
STANDALONE_CASE(startup_indices, startup(2, false))
STANDALONE_CASE(startup_white, startup(3, false))
STANDALONE_CASE(startup_transparent, startup(4, false))
STANDALONE_CASE(growth_lost, growth_lost())
STANDALONE_CASE(close_failed, close_failed(false))
STANDALONE_CASE(close_upload, close_failed(true))
STANDALONE_CASE(thread_reset_latched, thread_reset_latched())
STANDALONE_CASE(thread_destroy_latched, thread_destroy_failed(true))
STANDALONE_CASE(upload_wait_opened, upload_opened(fault::wait))
STANDALONE_CASE(upload_early_opened, upload_opened(fault::early))
STANDALONE_CASE(latched_wait, latched(latched_wait))
STANDALONE_CASE(latched_initialize, latched(latched_initialize))
STANDALONE_CASE(latched_release, latched(latched_release))
STANDALONE_CASE(latched_recreate, latched(latched_recreate))
STANDALONE_CASE(latched_present, latched(latched_present))
STANDALONE_CASE(latched_resize, latched(latched_resize))
STANDALONE_CASE(latched_images, latched(latched_images))
STANDALONE_CASE(latched_fonts, latched_fonts())
STANDALONE_CASE(present_removed, present_removed())
STANDALONE_CASE(resize_removed, resize_removed(fault::resize))
STANDALONE_CASE(resize_target_removed, resize_removed(fault::target))
STANDALONE_CASE(resize_desc_removed, resize_removed(fault::desc))
STANDALONE_CASE(statistics_query_removed, statistics_removed(fault::query))
STANDALONE_CASE(statistics_readback_removed, statistics_removed(fault::readback))
STANDALONE_CASE(load_texture_removed, load_removed(fault::texture))
STANDALONE_CASE(load_staging_removed, load_removed(fault::staging))
STANDALONE_CASE(startup_buffer_removed, startup_removed(fault::buffer))
STANDALONE_CASE(startup_staging_removed, startup_removed(fault::staging))
STANDALONE_CASE(startup_map_removed, startup_removed(fault::map))
STANDALONE_CASE(proof_device_read, proof_device(fault::device_read))
STANDALONE_CASE(proof_device_wake, proof_device(fault::device_wake))
STANDALONE_CASE(proof_slot_read, proof_used(fault::device_read, role::frame))
STANDALONE_CASE(proof_slot_wake, proof_used(fault::device_wake, role::frame))
STANDALONE_CASE(proof_flush_read, proof_used(fault::device_read, role::flush))
STANDALONE_CASE(proof_flush_wake, proof_used(fault::device_wake, role::flush))
STANDALONE_CASE(latched_removed, latched_removed(true))
STANDALONE_CASE(latched_removed_late, latched_removed(false))
STANDALONE_CASE(lost_wake, lost_wake())
STANDALONE_CASE(removed, removed())
STANDALONE_CASE(removed_unlisted, removed_unlisted())
STANDALONE_CASE(two_contexts, two_contexts())
STANDALONE_CASE(module_pin, module_pin())
STANDALONE_CASE(module_pin_collected, module_pin_collected())

STANDALONE_CASE(sibling_present, sibling_present())
STANDALONE_CASE(sibling_signal, sibling_signal())
STANDALONE_CASE(sibling_drain, sibling_drain())
STANDALONE_CASE(slot_timeout, slot(fault::timeout))
STANDALONE_CASE(flush_timeout_unload, unload(fault::timeout))
STANDALONE_CASE(flush_timeout_release, release(fault::timeout))
STANDALONE_CASE(flush_timeout_recreate, recreate(fault::timeout))
STANDALONE_CASE(flush_timeout_resize, resize(fault::timeout))
STANDALONE_CASE(flush_timeout_shutdown, shutdown_timeout())
STANDALONE_CASE(upload_timeout, upload(fault::timeout))
STANDALONE_CASE(upload_framed_timeout, upload_framed(fault::timeout))
STANDALONE_CASE(startup_timeout_vertices, startup(1, false, fault::timeout))
STANDALONE_CASE(startup_timeout_indices, startup(2, false, fault::timeout))
STANDALONE_CASE(startup_timeout_white, startup(3, false, fault::timeout))
STANDALONE_CASE(startup_timeout_transparent, startup(4, false, fault::timeout))
STANDALONE_CASE(unload_twenty, unload_twenty())
STANDALONE_CASE(budget_shared, budget_shared())
STANDALONE_CASE(budget_spent, budget_spent())
STANDALONE_CASE(budget_held, budget_held())
STANDALONE_CASE(startup_shared, startup_shared())
STANDALONE_CASE(budget_reused, budget_reused())
STANDALONE_CASE(rearm_late, rearm(true))
STANDALONE_CASE(rearm_withheld, rearm(false))
STANDALONE_CASE(rearm_upload, rearm_upload())
STANDALONE_CASE(rearm_passed, rearm_passed(false))
STANDALONE_CASE(rearm_passed_withheld, rearm_passed(true))
STANDALONE_CASE(rearm_passed_upload, rearm_passed_upload())
STANDALONE_CASE(rearm_passed_removed, rearm_passed_removed())
STANDALONE_CASE(rearm_passed_late, rearm_passed_late())
STANDALONE_CASE(shutdown_late, shutdown_owing(true))
STANDALONE_CASE(shutdown_withheld, shutdown_owing(false))
STANDALONE_CASE(sibling_timeout, two_contexts(true))
STANDALONE_CASE(thread_reset_timeout, thread_reset_latched(true))
STANDALONE_CASE(legacy_restart, legacy_restart())
STANDALONE_CASE(module_timeout, module_timeout())

STANDALONE_RECOVERY_CASE(recover_slot, recover_slot())
STANDALONE_RECOVERY_CASE(recover_polled, recover_polled())
STANDALONE_RECOVERY_CASE(recover_flush, recover_flush(fault::timeout))
STANDALONE_RECOVERY_CASE(recover_flush_signal, recover_flush(fault::signal))
STANDALONE_RECOVERY_CASE(recover_flush_memory, recover_flush(fault::memory))
STANDALONE_RECOVERY_CASE(recover_flush_sentinel, recover_flush(fault::sentinel))
STANDALONE_RECOVERY_CASE(recover_upload, recover_upload(fault::timeout))
STANDALONE_RECOVERY_CASE(recover_upload_signal, recover_upload(fault::signal))
STANDALONE_RECOVERY_CASE(recover_ring, recover_ring())
STANDALONE_RECOVERY_CASE(recover_burned_frame, recover_burned(role::frame, false))
STANDALONE_RECOVERY_CASE(recover_burned_frame_shown, recover_burned(role::frame, true))
STANDALONE_RECOVERY_CASE(recover_burned_upload, recover_burned(role::upload, false))
STANDALONE_RECOVERY_CASE(recover_burned_upload_shown, recover_burned(role::upload, true))
STANDALONE_RECOVERY_CASE(recover_burned_flush, recover_burned(role::flush, false))
STANDALONE_RECOVERY_CASE(recover_burned_flush_shown, recover_burned(role::flush, true))
STANDALONE_RECOVERY_CASE(recover_burned_attempt, recover_burned(role::any, false))
STANDALONE_RECOVERY_CASE(recover_burned_attempt_shown, recover_burned(role::any, true))
STANDALONE_RECOVERY_CASE(recover_signals, recover_signals(3))
STANDALONE_RECOVERY_CASE(recover_signals_once, recover_signals(1))
STANDALONE_RECOVERY_CASE(recover_late_wake, recover_late_wake())
STANDALONE_RECOVERY_CASE(recover_unknown, recover_unknown())
STANDALONE_RECOVERY_CASE(recover_refused, recover_refused())
STANDALONE_RECOVERY_CASE(recover_poisoned, recover_poisoned())
STANDALONE_RECOVERY_CASE(recover_poisoned_again, recover_poisoned_again())
STANDALONE_RECOVERY_CASE(recover_removed, recover_removed())
STANDALONE_RECOVERY_CASE(recover_healthy_removed, recover_healthy_removed())
STANDALONE_RECOVERY_CASE(recover_closed_before, recover_closed(closing::before))
STANDALONE_RECOVERY_CASE(recover_closed_stopped, recover_closed(closing::stopped))
STANDALONE_RECOVERY_CASE(recover_closed_after, recover_closed(closing::after))
STANDALONE_RECOVERY_CASE(recover_closed_targets, recover_closed_targets())
STANDALONE_LIMIT_CASE(handover_pinned, handover_pinned())
STANDALONE_RECOVERY_CASE(recover_window_reset, recover_window_reset())
STANDALONE_RECOVERY_CASE(recover_thread, recover_thread())
STANDALONE_RECOVERY_CASE(recover_same_size, recover_targets(sizing::same))
STANDALONE_RECOVERY_CASE(recover_resized, recover_targets(sizing::stopped))
STANDALONE_RECOVERY_CASE(recover_resize_flush, recover_targets(sizing::flush))
STANDALONE_RECOVERY_CASE(recover_no_targets, recover_targets(sizing::released))
STANDALONE_RECOVERY_CASE(recover_release_flush, recover_targets(sizing::release))
STANDALONE_RECOVERY_CASE(recover_upload_poison, recover_upload_poison())
STANDALONE_RECOVERY_CASE(recover_unlisted, recover_unlisted())
STANDALONE_RECOVERY_CASE(recover_fonts, recover_fonts())
STANDALONE_RECOVERY_CASE(recover_unload_reload, recover_unload_reload())
STANDALONE_RECOVERY_CASE(recover_statistics, recover_statistics())
STANDALONE_RECOVERY_CASE(recover_reported_query, recover_reported(fault::query))
STANDALONE_RECOVERY_CASE(recover_reported_growth, recover_reported(fault::growth))
STANDALONE_RECOVERY_CASE(recover_reported_texture, recover_reported(fault::texture))
STANDALONE_RECOVERY_CASE(recover_reported_staging, recover_reported(fault::staging))
STANDALONE_RECOVERY_CASE(recover_reported_present, recover_reported(fault::present))
STANDALONE_RECOVERY_CASE(recover_reported_resize, recover_reported(fault::resize))
STANDALONE_RECOVERY_CASE(recover_reported_target, recover_reported(fault::target))
STANDALONE_RECOVERY_CASE(recover_calls, recover_calls())
STANDALONE_RECOVERY_CASE(recover_abandoned, recover_abandoned())
STANDALONE_RECOVERY_CASE(module_recovered, module_recovered())

STANDALONE_LIMIT_CASE(limit_image, limit_image())
STANDALONE_LIMIT_CASE(limit_exact, limit_exact())
STANDALONE_LIMIT_CASE(limit_retained_setup, limit_retained_setup())
STANDALONE_LIMIT_CASE(limit_retained, limit_retained())
STANDALONE_LIMIT_CASE(limit_overshoot, limit_overshoot())
STANDALONE_LIMIT_CASE(limit_resize, limit_resize(over::retained))
STANDALONE_LIMIT_CASE(limit_resize_context, limit_resize(over::context))
STANDALONE_LIMIT_CASE(limit_resize_released, limit_resize(over::released))
STANDALONE_LIMIT_CASE(limit_growth, limit_growth())
STANDALONE_LIMIT_CASE(limit_statistics, limit_statistics())
STANDALONE_LIMIT_CASE(limit_setup, limit_setup())
STANDALONE_LIMIT_CASE(limit_setup_steps, limit_setup_steps())
STANDALONE_RETENTION_CASE(limit_bytes, limit_bytes())
STANDALONE_RETENTION_CASE(limit_bytes_refused, limit_bytes_refused(false))
STANDALONE_RETENTION_CASE(limit_bytes_resized, limit_bytes_refused(true))
STANDALONE_RETENTION_CASE(limit_bytes_minimized, limit_bytes_minimized())
STANDALONE_RETENTION_CASE(limit_bytes_window_reset, limit_bytes_window_reset())
STANDALONE_RETENTION_CASE(window_reset_ended, window_reset_first(after_window::ended))
STANDALONE_RETENTION_CASE(window_reset_abandoned, window_reset_first(after_window::abandoned))
STANDALONE_RETENTION_CASE(window_reset_forgotten, window_reset_first(after_window::forgotten))
STANDALONE_RETENTION_CASE(window_reset_open, window_reset_first(after_window::open_ended))
STANDALONE_RETENTION_CASE(window_reset_targets, window_reset_first(after_window::targets))
STANDALONE_RETENTION_CASE(limit_font_raised, limit_font_raised())
STANDALONE_RETENTION_CASE(limit_font_size, limit_font_size())
STANDALONE_RETENTION_CASE(limit_font_replaced, limit_font_replaced())
STANDALONE_RETENTION_CASE(limit_font_slots, limit_font_slots())
STANDALONE_RETENTION_CASE(limit_font_starved, limit_font_starved())
STANDALONE_RETENTION_CASE(retention_window_alive, retention_window_alive())
STANDALONE_LIMIT_CASE(limit_font_retained, limit_font(room::retained))
STANDALONE_LIMIT_CASE(limit_font, limit_font(room::image))
STANDALONE_LIMIT_CASE(limit_font_heap, limit_font(room::heap))
STANDALONE_LIMIT_CASE(limit_font_unasked, limit_font(room::unasked))
STANDALONE_RETENTION_CASE(limit_extreme, limit_extreme())
STANDALONE_RETENTION_CASE(limit_entries, limit_entries())
STANDALONE_RETENTION_CASE(retention_stats, retention_stats())
STANDALONE_RETENTION_CASE(retention_handover, retention_handover())
STANDALONE_RETENTION_CASE(retention_window, retention_window())
STANDALONE_RETENTION_CASE(retention_reader, retention_reader())

STANDALONE_CASE(guard_unbounded, misuse("unbounded_wait"))
STANDALONE_CASE(guard_rearm, misuse("event_rearmed"))
STANDALONE_CASE(guard_withheld, misuse("close_withheld"))
STANDALONE_CASE(guard_owed_fence, misuse("release_owed"))
STANDALONE_CASE(guard_freed_window, misuse("freed_page"))
STANDALONE_CASE(guard_reset, misuse("allocator_reset"))
STANDALONE_CASE(guard_descriptor, misuse("srv_write"))
STANDALONE_CASE(guard_publish, misuse("srv_publish"))
STANDALONE_CASE(guard_mapped, misuse("mapped_write"))
STANDALONE_CASE(guard_unmap, misuse("unmap"))
STANDALONE_CASE(guard_event, misuse("close_event"))
STANDALONE_CASE(guard_resize, misuse("resize_buffers"))
STANDALONE_CASE(guard_present, misuse("present"))
STANDALONE_CASE(guard_window, misuse("destroy_window"))
STANDALONE_CASE(guard_window_again, misuse("destroy_window_again"))
STANDALONE_CASE(guard_window_call, misuse("window_call"))
STANDALONE_CASE(guard_quiet, misuse("signal"))
STANDALONE_CASE(guard_release, misuse("release"))
STANDALONE_CASE(guard_missed_release, misuse("missed_release"))
STANDALONE_CASE(guard_unknown_event, misuse("unknown_event"))
STANDALONE_CASE(guard_unknown_wait, misuse("unknown_event_wait"))
STANDALONE_CASE(guard_poll, misuse("fence_poll"))
STANDALONE_CASE(guard_sleep, misuse("sleep"))
STANDALONE_CASE(guard_swapchain, misuse("swapchain_index"))
STANDALONE_CASE(guard_rasterize, misuse("rasterize"))
STANDALONE_CASE(guard_reused_value, misuse("reused_value"))
STANDALONE_CASE(guard_uncommitted_wait, misuse("uncommitted_wait"))
// run separately: all must end unsafe, the watchdogs after 20 and 50 seconds
STANDALONE_CASE(crash_abort, crash([](const s_copy_calls&) { std::abort(); }))
STANDALONE_CASE(crash_assert, crash([](const s_copy_calls&) { _ASSERTE(!"deliberate assertion"); std::abort(); }))
STANDALONE_CASE(crash_copy, crash([](const s_copy_calls& calls) { calls.m_abort(); }))
STANDALONE_CASE(watchdog, misuse("block"))
STANDALONE_CASE(watchdog_hang, misuse("hang"))
