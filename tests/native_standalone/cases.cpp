#include "trace.h"
#include "module.h"
#include "backend.h"
#include "resources.h"
#include "test.h"
#include <flashgui.h>
#include <flashgui_dx11.h>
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

	// drives one binding through public calls only: the legacy globals or a context
	class c_app {
	public:
		explicit c_app(c_context* context = nullptr) : m_context(context) {}

		bool open() {
			c_scope scope("initialize");
			m_queue = counters().m_queues + 1;
			return m_context ? initialize(*m_context, buffers) : initialize(buffers);
		}

		UINT queue() const { return m_queue; }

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

		void run(std::function<void()> task) {
			std::unique_lock lock(m_mutex);
			m_task = std::move(task);
			m_wake.notify_all();
			m_wake.wait(lock, [this] { return !m_task; });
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

	static void injected() {
		if (!fired())
			unreached();
	}

	// only a removal reason from the device itself means a lost device
	static void stopped(const c_app& app) {
		if (app.lost())
			violate("device_lost_reported");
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

	static void fresh() {
		draw_fresh();
		state("fresh");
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
		s_allocation found;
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

	static void startup(UINT ordinal, bool unwind) {
		gate(1, ordinal);
		arm({ fault::signal, role::upload, 1, ordinal });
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

	static void two_contexts() {
		c_context failing, working;
		c_app a(&failing), b(&working);
		const auto image_a = begin(a);
		auto image_b = begin(b);
		gate(a.queue());
		arm({ fault::signal, role::frame, a.queue() });
		a.frame(image_a);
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
	static void thread_reset_latched() {
		c_app app;
		const auto image = begin(app);
		gate(app.queue());
		arm({ fault::signal, role::frame, app.queue() });
		app.frame(image);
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
			if (!initialize(inner_window, buffers))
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
			if (!initialize(inner_release, buffers))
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
			require(initialize_dx11(buffers), "DX11 startup");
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
