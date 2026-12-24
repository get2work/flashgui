#pragma once
#include <Windows.h>
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace fgui::tests::standalone {
	using rgba = std::array<uint8_t, 4>;

	// what the library sees. memory is E_OUTOFMEMORY from the registration, lost removes the device inside the wait,
	// unlisted is a removal error with a reason outside the documented five, removed one from a device that really is.
	// device_read and device_wake let the fence pass and report a removed device right after that read or wake.
	// everything from growth to query makes one call report removal while the device stays healthy: a large or a small upload
	// heap, a buffer, a texture, a timestamp readback or query heap, Present, ResizeBuffers, GetBuffer, GetDesc1,
	// mapping a small upload heap. counter is the library's own issue counter at its limit, which exhaust reports.
	// timeout lets a wait run out at once with the gate still closed. late finishes the work and lets the wait run out all the
	// same, its wake is withheld until deliver. signal_late sends the Signal and reports E_FAIL. signal_removed lets it arrive
	// and then removes the device. settle fails a zero-time wait
	enum class fault { none, signal, registration, memory, wait, early, sentinel, lost, unlisted, removed, device_read, device_wake, growth,
		staging, buffer, texture, readback, query, present, resize, target, desc, map, close, window, user_data, module, pin, destroy, counter,
		timeout, late, signal_late, signal_removed, settle };
	// what a Signal follows: a copy, a draw, or nothing issued since the last one. waits and reads take the role of their value
	enum class role { any, upload, frame, flush };
	// transfer allows no issue, wait, window call or inventory release, stopped also no ResizeBuffers and no rasterized
	// glyph, untouched also no other swapchain call. all allows no native call
	enum class quiet { off, transfer, stopped, untouched, all };

	struct s_fault {
		fault m_site = fault::none;
		role m_role = role::any;
		UINT m_queue = 0; // in creation order, 0 for calls without one
		UINT m_nth = 1;
		UINT m_times = 1;
		bool m_optional = false; // for a call that a library need not make
		bool m_silent = false; // only logged
	};

	struct s_counters {
		UINT m_queues = 0;
		UINT m_executes = 0;
		UINT m_presents = 0;
		UINT m_blocked = 0; // library waits that really blocked on a closed gate
		UINT m_devices = 0;
		UINT m_quits = 0;
		UINT m_faults = 0;
		UINT m_glyphs = 0; // rasterized by the library
		UINT m_resets = 0; // of command allocators
		UINT m_signals = 0;
		UINT m_waits = 0; // with a limit above 0
		UINT m_registrations = 0;
		UINT m_resources = 0; // created
		UINT m_resizes = 0;
		UINT m_messages = 0; // lines the library wrote to the debug output
		UINT64 m_held = 0; // bytes of the buffers, textures, descriptors and swapchains that the library has now
	};

	// names the public call that is running, for every INJECT and FINDING line
	class c_scope {
	public:
		explicit c_scope(const char* name) noexcept;
		~c_scope();
		c_scope(const c_scope&) = delete;
		c_scope& operator=(const c_scope&) = delete;
	private:
		const char* m_previous;
	};

	void start(const char* name);
	const s_counters& counters() noexcept;
	[[noreturn]] void stop(const char* site) noexcept;
	void require(bool ok, const char* site) noexcept;
	// library calls of a test thread are observed only after this. only one such thread runs at a time
	void observe() noexcept;
	void pretend_thread(DWORD id) noexcept;
	void watch_module(HMODULE module) noexcept;

	// closes the queue just before its nth library Execute from now. only the test's fence can open it
	void gate(UINT queue, UINT execute = 1) noexcept;
	bool closed(UINT queue) noexcept;
	void open() noexcept;

	void arm(const s_fault& entry) noexcept;
	bool fired() noexcept;
	fault last_fault() noexcept;
	void disarm() noexcept; // makes room for the next faults
	// the context works again, so its calls are no longer those after a failure
	void forgive(UINT queue) noexcept;
	// ends the case: the library does not have this public call yet
	[[noreturn]] void missing(const char* api) noexcept;

	// what the library held after each creation, in order
	const std::vector<UINT64>& creations() noexcept;

	// what the library allowed each of its waits, in order
	const std::vector<DWORD>& limits() noexcept;
	// runs inside the next wait that has to block, once its gate is open. again closes the gate before that wait returns
	void on_wait(std::function<void()> call, bool again = false); // without a call: a late wait only closes it again
	// after the library gave back its module reference, which it does last
	void on_free_library(std::function<void()> call);
	// just before the library pins its module for good
	void on_pin(std::function<void()> call);
	void starve() noexcept; // the next texture of the library does not fit into real memory, the device stays
	// right after the library wrote its next line with that text, inside its call
	void on_message(const char* text, std::function<void()> call);
	// every wake that is still owed, although its fence has passed, stays away until deliver
	void withhold() noexcept;
	void deliver() noexcept;
	void deliver_in(DWORD time, void (*meanwhile)() = nullptr) noexcept; // during the next wait for it
	// fences go on showing what the library saw last, until reveal or remove_device
	void hide() noexcept;
	void reveal() noexcept;
	// the test brought the counter to its limit: from here on nothing on that queue can be signaled any more
	void exhaust(UINT queue) noexcept;
	// ends the case: the library never made the call that was to fail
	[[noreturn]] void unreached() noexcept;

	void record_allocations(bool enabled) noexcept;
	// the place in the library that allocated it, which may not have allocated anything else. a size would not do, that changes
	// with every member and can be shared
	const void* locate(const void* object) noexcept;
	// throws bad_alloc there in each of the next `times` initialize calls
	void refuse(const void* site, const char* type, UINT times, bool gated) noexcept;

	// keeps that block when the library frees it, filled with a pattern, and hands it out again for the next request of its
	// size. a real heap gives the same address back only now and then
	void watch_block(const void* object) noexcept;
	bool block_freed() noexcept;
	bool block_reused() noexcept;
	bool block_written() noexcept; // after it was freed

	// the next object of that size gets a page of its own. once the library has freed it, reading it is a finding too
	void page_block(size_t size) noexcept;

	void forbid_frames(const char* why) noexcept; // Execute and Present, null to allow
	void set_quiet(quiet level) noexcept;
	void hold_heaps() noexcept; // every mapped upload heap alive at Execute counts as in use
	void on_chain_release(void (*call)()) noexcept;
	void remove_device() noexcept;
	void restore_device() noexcept; // ends a simulated removal
	void forget_lost() noexcept; // drops the test's own references to a removed device
	void foreign_destroy(HWND hwnd) noexcept;

	// every pixel is checked before Present while that queue's gate is open
	void expect_pixels(UINT queue, const rgba* background, const rgba* image) noexcept;

	// one line with everything the library still holds, for the launcher to judge
	void state(const char* at) noexcept;
	[[noreturn]] void violate(const char* rule) noexcept;
	void guard(const char* action) noexcept;
	// the last checks run after the library's static destructors, with the gates still as the case left them.
	// true also covers copy.dll, whose destructors run under the loader lock
	void finish(bool module_exit = false) noexcept;
}
