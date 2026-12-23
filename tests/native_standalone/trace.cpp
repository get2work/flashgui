#define FGUI_PROBES
#include "seam.h"
#include "trace.h"
#include "module.h"
#include "vtable.h"
#include "owned_process.h"
#if __has_include("dx12_custody.h")
#include "dx12_custody.h"
#endif
#include <d3d12sdklayers.h>
#include <dwrite_2.h>
#include <dxgidebug.h>
#include <intrin.h>
#include <atomic>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <new>
#include <thread>
#include <unordered_map>

// constructed before and destroyed after every other static, the library's included
#pragma warning(disable: 4073)
#pragma init_seg(lib)

using Microsoft::WRL::ComPtr;

namespace fgui::tests::standalone {
	enum class kind { device, queue, chain, allocator, list, fence, heap, root, pso, texture, buffer, upload, query, readback, backbuffer,
		factory, adapter, dwrite, count };
	static constexpr const char* kinds[] = { "device", "queue", "chain", "allocator", "list", "fence", "heap", "root", "pso",
		"texture", "buffer", "upload", "query", "readback", "backbuffer", "factory", "adapter", "dwrite" };
	static_assert(std::size(kinds) == size_t(kind::count));
	static constexpr const char* roles[] = { "any", "upload", "frame", "flush" };
	static constexpr UINT max_queues = 16;
	static constexpr UINT64 small_upload = 1024; // staging for the quad and a 1x1 image is smaller, an instance heap is larger
	static constexpr UINT max_reads = 8; // of one fence in one public call after a failure. a proof takes one or two

	// the test's view of one creating queue. the gate and the proof fence never reach the library
	struct s_queue {
		ID3D12CommandQueue* m_queue = nullptr;
		ID3D12Device* m_device = nullptr;
		ID3D12Fence* m_proof = nullptr;
		ID3D12Fence* m_gate = nullptr;
		UINT64 m_marker = 0, m_gate_value = 0;
		UINT m_id = 0, m_gate_in = 0;
		bool m_closed = false, m_lost = false;
		role m_issue = role::flush; // what the next Signal follows

		// library calls on this queue once a fault was shown on it
		bool m_failed = false;
		UINT m_signals = 0, m_waits = 0, m_registrations = 0, m_executes = 0, m_presents = 0;

		const rgba* m_background = nullptr;
		const rgba* m_image = nullptr;
	};

	struct s_table_slot {
		s_queue* m_queue = nullptr;
		UINT64 m_marker = 0;
		struct s_object* m_resource = nullptr;
	};

	// one owner belongs to the test. it goes only when every queue that could use the object is proven idle, so even an
	// unnoticed early release cannot destroy it in flight
	struct s_object {
		kind m_kind{};
		UINT m_id = 0;
		IUnknown* m_owner = nullptr;
		int m_refs = 0; // library references only
		// last use per queue. identical root signatures are one native object for every context on a device
		UINT64 m_markers[max_queues]{};
		s_queue* m_queue = nullptr; // fence, swapchain and back buffer only

		std::vector<s_object*> m_uses; // list
		std::vector<std::pair<s_object*, UINT>> m_tables;
		bool m_copies = false;
		UINT64 m_address = 0, m_size = 0; // buffers
		UINT64 m_bytes = 0; // as docs/dx12_completion_design.md 3.1 counts them
		BYTE* m_map = nullptr;
		std::vector<BYTE> m_shot;
		SIZE_T m_cpu = 0; // shader-visible heap
		UINT64 m_gpu = 0;
		UINT m_step = 0;
		std::vector<s_table_slot> m_slots;
		UINT64 m_signaled = 0; // fence, last value whose Signal the library saw succeed
		UINT64 m_attempted = 0; // highest value it ever offered
		const s_queue* m_offered = nullptr; // where, also if that Signal failed
		UINT m_reads = 0, m_read_call = 0;
		UINT64 m_shown = 0; // what the library read last
		std::map<UINT64, role> m_points;
		HWND m_hwnd = nullptr; // swapchain
	};

	struct s_event {
		UINT m_id = 0;
		s_object* m_fence = nullptr;
		UINT64 m_value = 0;
		bool m_unknown = false; // nobody can say whether a wake is still coming, so it may never be used again
		bool m_owed = false; // registered, and no wait has returned its wake yet
		bool m_withheld = false; // the test took the wake
	};

	struct s_window {
		UINT m_id = 0;
		bool m_dead = false;
	};

	struct s_state {
		const char* m_name = "";
		const char* m_scope = "none";
		UINT m_calls = 0; // public calls so far
		HANDLE m_log = nullptr;
		HANDLE m_output = nullptr; // an own handle, the C runtime closes its one on the way out
		s_counters m_counters;
		UINT m_ids[size_t(kind::count)]{};
		UINT m_events = 0, m_windows = 0, m_pixels = 0, m_modules = 0, m_pins = 0;
		s_fault m_armed[4]{};
		s_object* m_sentinel = nullptr;
		HRESULT m_reason = S_OK;
		const char* m_forbidden = nullptr;
		quiet m_quiet = quiet::off;
		void (*m_meanwhile)() = nullptr;
		bool m_hold_heaps = false, m_starved = false, m_started = false, m_finished = false, m_module_exit = false, m_exiting = false;
		char* m_capture = nullptr;
		UINT m_destroying = 0, m_early_gate = 0;
		void (*m_chain_release)() = nullptr;
		fault m_last = fault::none;
		bool m_hidden = false, m_wait_again = false;
		DWORD m_deliver_after = 0;
		bool m_deliver = false;
		DWORD m_thread_id = 0;
		std::pair<const BYTE*, size_t> m_modules_seen[4]{};
		ID3D12InfoQueue* m_messages = nullptr;
		IDXGIInfoQueue* m_dxgi = nullptr;

		size_t m_refused = 0;
		UINT m_refused_nth = 0, m_refused_times = 0, m_refused_seen = 0;
		bool m_refused_gated = false;
		const char* m_refused_type = nullptr;
	};

	static s_state state_data;
	static s_state& s = state_data;
	// never destroyed: copy.dll's destructors still call in after this executable's own
	static auto& objects = *new std::deque<s_object>;
	static auto& queues = *new std::deque<s_queue>;
	static auto& live = *new std::unordered_map<void*, s_object*>;
	static auto& events = *new std::unordered_map<HANDLE, s_event>;
	static auto& closed_events = *new std::unordered_map<HANDLE, UINT>;
	static auto& windows = *new std::unordered_map<HWND, s_window>;
	static auto& classes = *new std::map<std::wstring, UINT>;

	static auto& wait_limits = *new std::vector<DWORD>;
	static auto& held_after = *new std::vector<UINT64>;
	static auto& wait_call = *new std::function<void()>;
	static auto& free_call = *new std::function<void()>;
	static auto& pin_call = *new std::function<void()>;
	static auto& message_call = *new std::pair<std::string, std::function<void()>>;

	static thread_local bool observed = false;
	static thread_local int bypass = 0;
	static std::atomic<bool> finished = false, rescued = false;
	static std::atomic<ID3D12Fence*> rescue_gates[max_queues];

	static std::pair<void*, size_t> allocations[65536];
	static size_t allocation_count = 0;
	static bool recording_allocations = false;

	// inside this scope the test's own calls reach the native entry points unobserved
	struct s_raw {
		s_raw() noexcept { ++bypass; }
		~s_raw() { --bypass; }
		s_raw(const s_raw&) = delete;
		s_raw& operator=(const s_raw&) = delete;
	};

	const s_counters& counters() noexcept {
		return s.m_counters;
	}

	// no detach code may run over work that was not proven finished
	[[noreturn]] static void terminate(UINT code) noexcept {
		TerminateProcess(GetCurrentProcess(), code);
		std::abort();
	}

	static void put(HANDLE file, const char* text, size_t size) noexcept {
		DWORD written = 0;
		if (!WriteFile(file, text, DWORD(size), &written, nullptr) || written != size)
			terminate(43);
	}

	// printf's %s %.Ns %u %d %x %08x with l, ll and z. copy.dll's destructors log after the C runtime is gone
	static int print_list(char* out, size_t size, const char* format, va_list values) noexcept {
		size_t length = 0;
		const auto add = [&](char c) {
			if (length + 1 < size)
				out[length] = c;
			++length;
		};
		for (; *format; ++format) {
			if (*format != '%') {
				add(*format);
				continue;
			}
			UINT limit = UINT_MAX, width = 0, wide = 0;
			if (*++format == '.')
				for (limit = 0, ++format; *format >= '0' && *format <= '9'; ++format)
					limit = limit * 10 + (*format - '0');
			for (; *format >= '0' && *format <= '9'; ++format)
				width = width * 10 + (*format - '0');
			for (; *format == 'l' || *format == 'z'; ++format)
				wide += *format == 'z' ? 2 : 1;
			if (*format == 's') {
				const auto* text = va_arg(values, const char*);
				for (UINT i = 0; i < limit && text[i]; ++i)
					add(text[i]);
				continue;
			}
			const UINT base = *format == 'x' ? 16 : 10;
			UINT64 value = wide > 1 ? va_arg(values, UINT64) : va_arg(values, UINT);
			if (*format == 'd' && int(value) < 0) {
				add('-');
				value = UINT64(-INT64(int(value)));
			}
			char digits[24];
			UINT count = 0;
			do
				digits[count++] = "0123456789abcdef"[value % base];
			while (value /= base);
			while (count < width && count < sizeof(digits))
				digits[count++] = '0';
			while (count)
				add(digits[--count]);
		}
		out[(std::min)(length, size - 1)] = 0;
		return int(length);
	}

	static int print(char* out, size_t size, const char* format, ...) noexcept {
		va_list values;
		va_start(values, format);
		const auto length = print_list(out, size, format, values);
		va_end(values);
		return length;
	}

	[[noreturn]] void stop(const char* site) noexcept {
		char line[256];
		const auto size = print(line, sizeof(line), "UNSAFE case=%s site=%s\n", s.m_name, site);
		put(s.m_output ? s.m_output : GetStdHandle(STD_OUTPUT_HANDLE), line, size);
		terminate(43);
	}

	void require(bool ok, const char* site) noexcept {
		if (!ok)
			stop(site);
	}

	static void checked(HRESULT hr, const char* site) noexcept {
		if (hr != S_OK) {
			char line[256];
			print(line, sizeof(line), "%s HRESULT=0x%08lx", site, static_cast<unsigned long>(hr));
			stop(line);
		}
	}

	// the C runtime's streams are gone when copy.dll unwinds, so lines go straight to the file
	static void write(bool both, const char* format, va_list values) noexcept {
		char line[1024];
		const auto size = print_list(line, sizeof(line) - 1, format, values);
		require(s.m_log && size > 0 && size < int(sizeof(line)) - 1, "trace line");
		line[size] = '\n';
		if (s.m_capture) {
			std::memcpy(s.m_capture, line, size + 1);
			s.m_capture += size + 1;
			return;
		}
		put(s.m_log, line, size + 1);
		if (both)
			put(s.m_output, line, size + 1);
	}

	static void log(const char* format, ...) noexcept {
		va_list values;
		va_start(values, format);
		write(false, format, values);
		va_end(values);
	}

	// the few lines the launcher judges, also kept in the call trace
	static void announce(const char* format, ...) noexcept {
		va_list values;
		va_start(values, format);
		write(true, format, values);
		va_end(values);
	}

	c_scope::c_scope(const char* name) noexcept : m_previous(s.m_scope) {
		s.m_scope = name;
		++s.m_calls;
		if (std::string_view(name) == "initialize")
			s.m_refused_seen = 0;
	}

	c_scope::~c_scope() {
		s.m_scope = m_previous;
	}

	struct s_name {
		char m_text[48];
	};

	static s_name name(const char* type, UINT id) noexcept {
		s_name result{};
		print(result.m_text, sizeof(result.m_text), "%s#%u", type, id);
		return result;
	}

	static s_name name(const s_object& o) noexcept {
		return name(kinds[size_t(o.m_kind)], o.m_id);
	}

	// vtable entries are shared by every object of a class, so originals are kept per table and entry. a plain array, because
	// the debug layer still calls them when the C runtime is gone
	struct s_hook {
		void** m_table;
		size_t m_index;
		void* m_original;
	};

	static SRWLOCK hook_lock = SRWLOCK_INIT;
	static s_hook hooks[512];
	static size_t hook_count = 0;

	static void* original(void** table, size_t index) noexcept {
		for (size_t i = 0; i < hook_count; ++i)
			if (hooks[i].m_table == table && hooks[i].m_index == index)
				return hooks[i].m_original;
		return nullptr;
	}

	static void patch(void* object, size_t index, void* hook) noexcept {
		auto** table = *static_cast<void***>(object);
		AcquireSRWLockExclusive(&hook_lock);
		if (table[index] != hook) {
			require(!original(table, index) && hook_count < std::size(hooks), "vtable changed under the hook");
			hooks[hook_count++] = { table, index, table[index] };
			DWORD access = 0;
			require(VirtualProtect(table + index, sizeof(void*), PAGE_READWRITE, &access), "vtable access");
			InterlockedExchangePointer(table + index, hook);
			require(VirtualProtect(table + index, sizeof(void*), access, &access), "vtable access");
		}
		ReleaseSRWLockExclusive(&hook_lock);
	}

	template<typename fn>
	static fn native(fn, void* object, size_t index) noexcept {
		AcquireSRWLockShared(&hook_lock);
		void* found = original(*static_cast<void***>(object), index);
		ReleaseSRWLockShared(&hook_lock);
		require(found, "unhooked vtable");
		return reinterpret_cast<fn>(found);
	}

	void watch_module(HMODULE module) noexcept {
		const auto base = reinterpret_cast<const BYTE*>(module);
		const auto size = reinterpret_cast<const IMAGE_NT_HEADERS*>(base +
			reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
		for (auto& entry : s.m_modules_seen)
			if (!entry.first || entry.first == base) {
				entry = { base, size };
				return;
			}
		stop("module count");
	}

	void observe() noexcept {
		observed = true;
	}

	void pretend_thread(DWORD id) noexcept {
		s.m_thread_id = id;
	}

	static bool ours() noexcept {
		return s.m_started && !bypass && observed;
	}

	// written before the C runtime went away. nothing may call the library's API after that, so they stay true
	static char late_state[1024], late_proof[1024];

	static void put_both(const char* text) noexcept {
		put(s.m_log, text, std::strlen(text));
		put(s.m_output, text, std::strlen(text));
	}

	// no containers here: at process exit the runtime's locks are gone and other threads were ended
	[[noreturn]] static void late_call(const char* what) noexcept {
		char line[256];
		print(line, sizeof(line), "FINDING case=%s action=exit_call object=%s queue=0 scope=exit native=not_called gate=open work=none\n",
			s.m_name, what);
		put_both(line);
		put_both(late_proof);
		print(line, sizeof(line), "VERDICT case=%s result=red debug=clean\n", s.m_name);
		put_both(line);
		terminate(42);
	}

	static bool library_call(const char* what) noexcept {
		if (ours() && s.m_exiting)
			late_call(what);
		return ours();
	}

	// native code also calls the hooked entries. only calls returning into the library's modules are its own
	static bool library_call(const char* what, const void* caller) noexcept {
		if (!ours())
			return false;
		const auto at = static_cast<const BYTE*>(caller);
		for (const auto& [base, size] : s.m_modules_seen)
			if (base && at >= base && at < base + size)
				return library_call(what);
		return false;
	}

#define FROM_LIBRARY() library_call(__func__, _ReturnAddress())

	static s_object* find(void* object) noexcept {
		const auto entry = live.find(object);
		return entry == live.end() ? nullptr : entry->second;
	}

	static UINT64 done(const s_queue& q) noexcept {
		s_raw raw;
		// everything was proven finished before the removal, the fence value no longer counts
		if (q.m_lost)
			return q.m_marker;
		const auto value = q.m_proof->GetCompletedValue();
		require(value <= q.m_marker && q.m_device->GetDeviceRemovedReason() == S_OK, "proof fence or device");
		return value;
	}

	static bool pending(const s_queue* q, UINT64 marker) noexcept {
		return q && done(*q) < marker;
	}

	static bool pending(const s_queue* q) noexcept {
		return q && pending(q, q->m_marker);
	}

	// the queue that still has to finish with the object
	static const s_queue* busy(const s_object& o) noexcept {
		for (size_t i = 0; i < queues.size(); ++i)
			if (o.m_markers[i] && pending(&queues[i], o.m_markers[i]))
				return &queues[i];
		return nullptr;
	}

	static void drain(const s_queue& q) noexcept {
		const auto start = GetTickCount64();
		while (done(q) < q.m_marker) {
			require(GetTickCount64() - start < 10000, "proof timeout");
			Sleep(1);
		}
	}

	// a later value on the same queue covers everything issued so far. an open queue is drained at once, so every
	// ungated fence read is the same in each run
	static void mark(s_queue& q) noexcept {
		if (q.m_lost)
			return;
		s_raw raw;
		checked(q.m_queue->Signal(q.m_proof, ++q.m_marker), "proof Signal");
		if (!q.m_closed)
			drain(q);
	}

	static void use(s_object& o, s_queue& q) noexcept {
		for (size_t i = 0; i < queues.size(); ++i)
			if (&queues[i] == &q)
				o.m_markers[i] = q.m_marker;
		if (o.m_kind == kind::fence)
			o.m_queue = &q;
	}

	static bool idle(const s_object& o) noexcept {
		// nothing proves an end on a removed device, forget_lost decides
		const auto free = [](const s_queue& q) { return !(q.m_lost && q.m_queue) && !pending(&q); };
		return o.m_queue ? free(*o.m_queue) : std::all_of(queues.begin(), queues.end(), free);
	}

	static void drop(s_object& o) noexcept {
		std::erase_if(live, [&o](const auto& entry) { return entry.second == &o; });
		s_raw raw;
		std::exchange(o.m_owner, nullptr)->Release();
	}

	// objects the library let go while something was still queued
	static void sweep() noexcept {
		for (auto& o : objects)
			if (o.m_owner && !o.m_refs && idle(o))
				drop(o);
	}

	static void open_queue(s_queue& q) noexcept {
		if (!q.m_closed)
			return;
		s_raw raw;
		if (!q.m_lost)
			checked(q.m_gate->Signal(q.m_gate_value), "gate Signal");
		q.m_closed = false;
		log("test: gate opened queue#%u", q.m_id);
	}

	static void close_queue(s_queue& q) noexcept {
		require(!q.m_closed && !pending(&q), "gate already closed");
		s_raw raw;
		checked(q.m_queue->Wait(q.m_gate, ++q.m_gate_value), "gate Wait");
		q.m_closed = true;
		log("test: gate closed queue#%u", q.m_id);
	}

	static bool allowed(int id) noexcept {
		for (const auto& q : queues)
			if (q.m_lost && id >= D3D12_MESSAGE_ID_DEVICE_REMOVAL_PROCESS_AT_FAULT && id <= D3D12_MESSAGE_ID_DEVICE_REMOVAL_PROCESS_NOT_AT_FAULT)
				return true;
		return false;
	}

	static void debug_messages() noexcept {
		s_raw raw;
		bool clean = true;
		std::vector<BYTE> bytes;
		const auto count = s.m_messages ? s.m_messages->GetNumStoredMessages() : 0;
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			s.m_messages->GetMessage(i, nullptr, &size);
			bytes.resize(size);
			const auto message = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
			checked(s.m_messages->GetMessage(i, message, &size), "D3D message");
			if (message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING && !allowed(message->ID)) {
				announce("D3D #%d: %.800s", int(message->ID), message->pDescription);
				clean = false;
			}
		}
		for (UINT64 i = 0; i < s.m_dxgi->GetNumStoredMessages(DXGI_DEBUG_ALL); ++i) {
			SIZE_T size = 0;
			s.m_dxgi->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &size);
			bytes.resize(size);
			const auto message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(bytes.data());
			checked(s.m_dxgi->GetMessage(DXGI_DEBUG_ALL, i, message, &size), "DXGI message");
			if (message->Severity <= DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING) {
				announce("DXGI #%d: %.800s", message->ID, message->pDescription);
				clean = false;
			}
		}
		require(clean && !s.m_dxgi->GetNumMessagesDiscardedByMessageCountLimit(DXGI_DEBUG_ALL) &&
			(!s.m_messages || !s.m_messages->GetNumMessagesDiscardedByMessageCountLimit()), "debug layer message");
	}

	// every owner is still held here
	static void prove() noexcept {
		for (auto& q : queues) {
			if (q.m_lost) {
				announce("DRAINED queue#%u device=removed", q.m_id);
				continue;
			}
			open_queue(q);
			mark(q);
			const auto value = done(q);
			require(value == q.m_marker, "final proof");
			announce("DRAINED queue#%u marker=%llu device=S_OK", q.m_id, value);
		}
		debug_messages();
	}

	[[noreturn]] static void conclude(const char* result, UINT code) noexcept {
		for (auto& o : objects)
			if (!o.m_shot.empty() && o.m_map)
				std::memcpy(o.m_map, o.m_shot.data(), o.m_shot.size());
		prove();
		require(!rescued, "watchdog opened the gate");
		finished = true;
		announce("VERDICT case=%s result=%s debug=clean", s.m_name, result);
		terminate(code);
	}

	// called before the forbidden native action, which never happens
	[[noreturn]] static void finding(const char* action, const char* object, const s_queue* q) noexcept {
		announce("FINDING case=%s action=%s object=%s queue=%u scope=%s native=not_called gate=%s work=%s", s.m_name, action, object,
			q ? q->m_id : 0, s.m_scope, q && q->m_closed ? "closed" : "open", pending(q) ? "pending" : "none");
		conclude("red", 42);
	}

	static s_queue* closed_queue() noexcept {
		for (auto& q : queues)
			if (q.m_closed)
				return &q;
		return nullptr;
	}

	void violate(const char* rule) noexcept {
		finding("public_result", rule, closed_queue());
	}

	void unreached() noexcept {
		for (const auto& entry : s.m_armed)
			if (entry.m_site != fault::none && !entry.m_optional) {
				announce("UNREACHED case=%s fault=%d", s.m_name, int(entry.m_site));
				conclude("unreached", 44);
			}
		stop("no armed fault");
	}

	enum class call { read, issue, wait, window, resize, chain, glyph, other };

	static void enter(call type, const char* what, const char* object = "none", const s_queue* q = nullptr) noexcept {
		require(!rescued, "watchdog opened the gate");
		const bool held = type == call::issue || type == call::wait || type == call::window;
		const bool stopped = type == call::resize || type == call::glyph;
		if (s.m_quiet == quiet::all || (s.m_quiet >= quiet::transfer && held) || (s.m_quiet >= quiet::stopped && stopped) ||
			(s.m_quiet >= quiet::untouched && type == call::chain))
			finding(what, object, q);
		// CPU writes to a heap a closed queue still has to read
		for (auto& o : objects) {
			if (o.m_shot.empty())
				continue;
			const auto* user = busy(o);
			if (!user)
				o.m_shot.clear();
			else if (std::memcmp(o.m_map, o.m_shot.data(), o.m_shot.size()))
				finding("mapped_write", name(o).m_text, user);
		}
	}

	static const s_fault* take(fault site, role r = role::any, UINT queue = 0) noexcept {
		for (auto& entry : s.m_armed) {
			if (entry.m_site != site || !entry.m_times || (entry.m_role != role::any && entry.m_role != r) ||
				(entry.m_queue && entry.m_queue != queue))
				continue;
			if (entry.m_nth > 1) {
				--entry.m_nth;
				return nullptr;
			}
			--entry.m_times;
			return &entry;
		}
		return nullptr;
	}

	static void inject(const s_fault* entry, const char* call, const char* target, role r, UINT64 value, const char* shown,
		const char* omitted, s_queue* q) noexcept {
		if (entry && entry->m_silent) {
			log("test: refused %s", call);
			s.m_last = entry->m_site;
			return;
		}
		++s.m_counters.m_faults;
		if (entry)
			s.m_last = entry->m_site;
		if (q)
			q->m_failed = true;
		announce("INJECT case=%s call=%s target=%s role=%s queue=%u scope=%s value=%llu shown=%s native=%s gate=%s work=%s", s.m_name, call,
			target, roles[size_t(r)], q ? q->m_id : 0, s.m_scope, value, shown, omitted, q && q->m_closed ? "closed" : "open",
			pending(q) ? "pending" : "none");
	}

	void arm(const s_fault& entry) noexcept {
		for (auto& slot : s.m_armed)
			if (slot.m_site == fault::none) {
				slot = entry;
				return;
			}
		stop("fault count");
	}

	bool fired() noexcept {
		for (const auto& entry : s.m_armed)
			if (entry.m_site != fault::none && entry.m_times && !entry.m_optional)
				return false;
		return true;
	}

	void disarm() noexcept {
		for (auto& entry : s.m_armed)
			entry = {};
	}

	fault last_fault() noexcept {
		return s.m_last;
	}

	void missing(const char* api) noexcept {
		announce("UNREACHED case=%s api=%s", s.m_name, api);
		conclude("unreached", 44);
	}

	const std::vector<UINT64>& creations() noexcept {
		return held_after;
	}

	const std::vector<DWORD>& limits() noexcept {
		return wait_limits;
	}

	void on_wait(std::function<void()> call, bool again) {
		wait_call = std::move(call);
		s.m_wait_again = again;
	}

	void on_free_library(std::function<void()> call) {
		free_call = std::move(call);
	}

	void on_pin(std::function<void()> call) {
		pin_call = std::move(call);
	}

	void on_message(const char* text, std::function<void()> call) {
		message_call = { text, std::move(call) };
	}

	void hide() noexcept {
		s.m_hidden = true;
	}

	void reveal() noexcept {
		s.m_hidden = false;
	}

	void deliver_in(DWORD time, void (*meanwhile)()) noexcept {
		s.m_meanwhile = meanwhile;
		s.m_deliver_after = time;
		s.m_deliver = true;
	}

	void deliver() noexcept {
		UINT count = 0;
		for (auto& [handle, event] : events)
			if (std::exchange(event.m_withheld, false)) {
				require(SetEvent(handle), "withheld wake");
				log("test: delivered event#%u", event.m_id);
				++count;
			}
		require(count, "no withheld wake");
	}

	static ULONG STDMETHODCALLTYPE hk_add_ref(IUnknown* self) {
		const auto next = native(&hk_add_ref, self, 1);
		if (FROM_LIBRARY())
			if (auto* o = find(self)) {
				enter(call::other, "add_ref", name(*o).m_text);
				++o->m_refs;
			}
		return next(self);
	}

	static ULONG STDMETHODCALLTYPE hk_release(IUnknown* self) {
		const auto next = native(&hk_release, self, 2);
		auto* o = FROM_LIBRARY() ? find(self) : nullptr;
		if (!o)
			return next(self);

		const auto text = name(*o);
		require(o->m_refs > 0, "library reference count");
		enter(call::other, "release", text.m_text, o->m_queue);
		if (o->m_refs == 1) {
			if (s.m_quiet >= quiet::transfer && o->m_kind < kind::factory)
				finding("release", text.m_text, o->m_queue);
			if (const auto* q = busy(*o))
				finding("release", text.m_text, q);
			// its event would never be set, or be set for whoever uses that handle next
			for (const auto& entry : events)
				if (entry.second.m_owed && entry.second.m_fence == o && !o->m_queue->m_lost)
					finding("release", text.m_text, o->m_queue);
			log("Release %s", text.m_text);
		}
		const auto count = next(self);
		if (!--o->m_refs) {
			s.m_counters.m_held -= std::exchange(o->m_bytes, 0);
			const auto type = o->m_kind;
			for (auto& other : objects)
				for (auto& slot : other.m_slots)
					if (slot.m_resource == o)
						slot.m_resource = nullptr;
			o->m_map = nullptr;
			o->m_shot.clear();
			// goes at the same point on an idle queue, so a healthy run destroys in the library's order
			if (idle(*o))
				drop(*o);
			else
				log("test: holds %s", text.m_text);
			if (type == kind::chain && s.m_chain_release)
				std::exchange(s.m_chain_release, nullptr)();
		}
		return count;
	}

	static HRESULT STDMETHODCALLTYPE hk_query(IUnknown* self, REFIID iid, void** out);
	static HRESULT STDMETHODCALLTYPE hk_get_device(ID3D12DeviceChild* self, REFIID iid, void** out);
	static void patch_methods(kind type, void* object) noexcept;

	static void patch_identity(void* object) noexcept {
		patch(object, 0, reinterpret_cast<void*>(&hk_query));
		patch(object, 1, reinterpret_cast<void*>(&hk_add_ref));
		patch(object, 2, reinterpret_cast<void*>(&hk_release));
	}

	static s_object& track(kind type, void* object) noexcept {
		if (auto* known = find(object)) {
			require(known->m_kind == type, "object kind");
			++known->m_refs;
			return *known;
		}
		auto& o = objects.emplace_back();
		o.m_kind = type;
		o.m_id = ++s.m_ids[size_t(type)];
		o.m_owner = static_cast<IUnknown*>(object);
		o.m_refs = 1;
		live[object] = &o;
		patch_identity(object);
		patch_methods(type, object);
		s_raw raw;
		o.m_owner->AddRef();
		return o;
	}

	static HRESULT STDMETHODCALLTYPE hk_query(IUnknown* self, REFIID iid, void** out) {
		const auto next = native(&hk_query, self, 0);
		auto* o = FROM_LIBRARY() ? find(self) : nullptr;
		if (o)
			enter(call::other, "query_interface", name(*o).m_text);
		const auto hr = next(self, iid, out);
		if (o && SUCCEEDED(hr) && out && *out) {
			++o->m_refs;
			if (!find(*out)) {
				live[*out] = o;
				patch_identity(*out);
				if (o->m_kind == kind::chain)
					patch_methods(o->m_kind, *out);
			}
		}
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_get_device(ID3D12DeviceChild* self, REFIID iid, void** out) {
		const auto next = native(&hk_get_device, self, slots.m_get_device);
		const auto hr = next(self, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr) && out)
			if (auto* o = find(*out))
				++o->m_refs;
		return hr;
	}

	static s_queue& queue_of(void* object) noexcept {
		for (auto& q : queues)
			if (q.m_queue == object && !q.m_lost)
				return q;
		for (auto& q : queues)
			if (q.m_queue == object)
				return q;
		stop("unknown queue");
	}

	static void uses(ID3D12GraphicsCommandList* list, s_object* o) noexcept {
		auto* record = find(list);
		if (!o || !record)
			return;
		if (std::find(record->m_uses.begin(), record->m_uses.end(), o) == record->m_uses.end())
			record->m_uses.push_back(o);
	}

	static void uses_address(ID3D12GraphicsCommandList* list, UINT64 address) noexcept {
		for (auto& o : objects)
			if (o.m_owner && o.m_address && address >= o.m_address && address < o.m_address + o.m_size)
				return uses(list, &o);
	}

	static HRESULT STDMETHODCALLTYPE hk_create_queue(ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID iid, void** out) {
		const auto hr = native(&hk_create_queue, self, slots.m_device.m_queue)(self, desc, iid, out);
		if (!FROM_LIBRARY() || FAILED(hr))
			return hr;
		const auto& o = track(kind::queue, *out);
		log("CreateCommandQueue %s", name(o).m_text);
		s_raw raw;
		require(queues.size() < max_queues, "queue count");
		auto& q = queues.emplace_back();
		q.m_id = ++s.m_counters.m_queues;
		q.m_queue = static_cast<ID3D12CommandQueue*>(*out);
		q.m_queue->AddRef();
		q.m_device = self;
		self->AddRef();
		checked(self->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&q.m_proof)), "proof fence");
		checked(self->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&q.m_gate)), "gate fence");
		rescue_gates[queues.size() - 1] = q.m_gate;
		q.m_gate_in = std::exchange(s.m_early_gate, 0);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_allocator(ID3D12Device* self, D3D12_COMMAND_LIST_TYPE type, REFIID iid, void** out) {
		const auto hr = native(&hk_create_allocator, self, slots.m_device.m_allocator)(self, type, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr))
			log("CreateCommandAllocator %s", name(track(kind::allocator, *out)).m_text);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_list(ID3D12Device* self, UINT node, D3D12_COMMAND_LIST_TYPE type,
		ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso, REFIID iid, void** out) {
		const auto hr = native(&hk_create_list, self, slots.m_device.m_list)(self, node, type, allocator, pso, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr)) {
			auto& o = track(kind::list, *out);
			o.m_uses = { find(allocator) };
			log("CreateCommandList %s %s", name(o).m_text, name(*o.m_uses[0]).m_text);
		}
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_fence(ID3D12Device* self, UINT64 value, D3D12_FENCE_FLAGS flags, REFIID iid, void** out) {
		const auto hr = native(&hk_create_fence, self, slots.m_device.m_fence)(self, value, flags, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr))
			log("CreateFence %s", name(track(kind::fence, *out)).m_text);
		return hr;
	}

	// a creation has no queue of its own
	static s_queue* created_for() noexcept {
		auto* q = closed_queue();
		return q ? q : &queues.back();
	}

	static void hold(s_object& o, UINT64 bytes) noexcept {
		s.m_counters.m_held += bytes - o.m_bytes;
		o.m_bytes = bytes;
		held_after.push_back(s.m_counters.m_held);
	}

	static void hold_chain(s_object& o, IDXGISwapChain* chain) noexcept {
		s_raw raw;
		ComPtr<ID3D12Device> device;
		ComPtr<IDXGISwapChain1> newer;
		DXGI_SWAP_CHAIN_DESC1 desc{};
		checked(chain->GetDevice(IID_PPV_ARGS(&device)), "swapchain device");
		checked(chain->QueryInterface(IID_PPV_ARGS(&newer)), "swapchain interface");
		checked(newer->GetDesc1(&desc), "swapchain description");
		const D3D12_RESOURCE_DESC buffer{ D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, desc.Width, desc.Height, 1, 1, desc.Format, desc.SampleDesc,
			D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET };
		hold(o, desc.BufferCount * device->GetResourceAllocationInfo(0, 1, &buffer).SizeInBytes);
	}

	static HRESULT STDMETHODCALLTYPE hk_create_resource(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
		const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES before, const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
		const auto next = native(&hk_create_resource, self, slots.m_device.m_resource);
		if (!FROM_LIBRARY())
			return next(self, heap, flags, desc, before, clear, iid, out);
		const bool buffer = desc->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
		const auto type = heap->Type == D3D12_HEAP_TYPE_UPLOAD ? kind::upload : heap->Type == D3D12_HEAP_TYPE_READBACK ? kind::readback :
			buffer ? kind::buffer : kind::texture;
		const auto site = type == kind::upload ? (desc->Width < small_upload ? fault::staging : fault::growth) :
			type == kind::readback ? fault::readback : buffer ? fault::buffer : fault::texture;
		if (const auto* entry = take(site)) {
			inject(entry, "CreateCommittedResource", kinds[size_t(type)], role::any, desc->Width, "DEVICE_REMOVED", "not_created", created_for());
			return DXGI_ERROR_DEVICE_REMOVED;
		}
		if (type == kind::texture && std::exchange(s.m_starved, false)) {
			log("test: no memory for a texture");
			return E_OUTOFMEMORY;
		}
		const auto hr = next(self, heap, flags, desc, before, clear, iid, out);
		if (FAILED(hr))
			return hr;
		auto& o = track(type, *out);
		hold(o, self->GetResourceAllocationInfo(0, 1, desc).SizeInBytes);
		if (buffer) {
			s_raw raw;
			o.m_address = static_cast<ID3D12Resource*>(*out)->GetGPUVirtualAddress();
			o.m_size = desc->Width;
		}
		++s.m_counters.m_resources;
		log("CreateCommittedResource %s %llux%u", name(o).m_text, desc->Width, desc->Height);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_heap(ID3D12Device* self, const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID iid, void** out) {
		const auto hr = native(&hk_create_heap, self, slots.m_device.m_heap)(self, desc, iid, out);
		if (!FROM_LIBRARY() || FAILED(hr))
			return hr;
		auto& o = track(kind::heap, *out);
		hold(o, UINT64(desc->NumDescriptors) * self->GetDescriptorHandleIncrementSize(desc->Type));
		if (desc->Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) {
			s_raw raw;
			const auto created = static_cast<ID3D12DescriptorHeap*>(*out);
			o.m_cpu = created->GetCPUDescriptorHandleForHeapStart().ptr;
			o.m_gpu = created->GetGPUDescriptorHandleForHeapStart().ptr;
			o.m_step = self->GetDescriptorHandleIncrementSize(desc->Type);
			o.m_slots.resize(desc->NumDescriptors);
		}
		log("CreateDescriptorHeap %s type=%d count=%u", name(o).m_text, int(desc->Type), desc->NumDescriptors);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_root(ID3D12Device* self, UINT node, const void* data, SIZE_T size, REFIID iid, void** out) {
		const auto hr = native(&hk_create_root, self, slots.m_device.m_root)(self, node, data, size, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr))
			log("CreateRootSignature %s", name(track(kind::root, *out)).m_text);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_pso(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
		const auto hr = native(&hk_create_pso, self, slots.m_device.m_pso)(self, desc, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr))
			log("CreateGraphicsPipelineState %s", name(track(kind::pso, *out)).m_text);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_create_queries(ID3D12Device* self, const D3D12_QUERY_HEAP_DESC* desc, REFIID iid, void** out) {
		if (FROM_LIBRARY())
			if (const auto* entry = take(fault::query)) {
				inject(entry, "CreateQueryHeap", "query", role::any, 0, "DEVICE_REMOVED", "not_created", created_for());
				return DXGI_ERROR_DEVICE_REMOVED;
			}
		const auto hr = native(&hk_create_queries, self, slots.m_device.m_queries)(self, desc, iid, out);
		if (FROM_LIBRARY() && SUCCEEDED(hr))
			log("CreateQueryHeap %s", name(track(kind::query, *out)).m_text);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_removed(ID3D12Device* self) {
		const auto hr = native(&hk_removed, self, slots.m_device.m_removed)(self);
		if (!FROM_LIBRARY())
			return hr;
		enter(call::read, "GetDeviceRemovedReason", "device");
		const auto shown = s.m_reason != S_OK ? s.m_reason : hr;
		log("GetDeviceRemovedReason = 0x%08lx", static_cast<unsigned long>(shown));
		return shown;
	}

	static void STDMETHODCALLTYPE hk_create_srv(ID3D12Device* self, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
		D3D12_CPU_DESCRIPTOR_HANDLE cpu) {
		const auto next = native(&hk_create_srv, self, slots.m_device.m_srv);
		if (FROM_LIBRARY()) {
			enter(call::other, "CreateShaderResourceView");
			auto* source = find(resource);
			if (const auto* q = source ? busy(*source) : nullptr)
				finding("srv_publish", name(*source).m_text, q);
			for (auto& o : objects) {
				if (!o.m_owner || !o.m_step || cpu.ptr < o.m_cpu || cpu.ptr >= o.m_cpu + o.m_slots.size() * o.m_step)
					continue;
				const auto index = UINT((cpu.ptr - o.m_cpu) / o.m_step);
				auto& slot = o.m_slots[index];
				if (pending(slot.m_queue, slot.m_marker)) {
					char text[64];
					print(text, sizeof(text), "%s:%u", name(o).m_text, index);
					finding("srv_write", text, slot.m_queue);
				}
				slot.m_resource = source;
				log("CreateShaderResourceView %s:%u %s", name(o).m_text, index, source ? name(*source).m_text : "null");
			}
		}
		next(self, resource, desc, cpu);
	}

	static void STDMETHODCALLTYPE hk_execute(ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
		const auto next = native(&hk_execute, self, slots.m_queue.m_execute);
		if (!FROM_LIBRARY())
			return next(self, count, lists);
		auto& q = queue_of(self);
		enter(call::issue, "execute", name("queue", q.m_id).m_text, &q);
		if (s.m_forbidden)
			finding("execute", s.m_forbidden, &q);
		if (q.m_gate_in && !--q.m_gate_in)
			close_queue(q);
		next(self, count, lists);
		++s.m_counters.m_executes;
		q.m_executes += q.m_failed;
		mark(q);
		use(*find(self), q);
		if (auto* device = find(q.m_device))
			use(*device, q);
		for (UINT i = 0; i < count; ++i) {
			auto* list = find(lists[i]);
			require(list, "unknown list");
			log("ExecuteCommandLists queue#%u %s", q.m_id, name(*list).m_text);
			q.m_issue = list->m_copies ? role::upload : role::frame;
			use(*list, q);
			for (auto* o : list->m_uses)
				use(*o, q);
			for (const auto& [heap, index] : list->m_tables) {
				auto& slot = heap->m_slots[index];
				slot.m_queue = &q;
				slot.m_marker = q.m_marker;
				if (slot.m_resource)
					use(*slot.m_resource, q);
			}
		}
		for (auto& o : objects) {
			if (!o.m_owner || !o.m_map)
				continue;
			if (s.m_hold_heaps && q.m_closed && o.m_kind == kind::upload)
				use(o, q);
			if (o.m_kind == kind::upload && q.m_closed && busy(o) == &q)
				o.m_shot.assign(o.m_map, o.m_map + o.m_size);
		}
	}

	static HRESULT STDMETHODCALLTYPE hk_signal(ID3D12CommandQueue* self, ID3D12Fence* fence, UINT64 value) {
		const auto next = native(&hk_signal, self, slots.m_queue.m_signal);
		if (!FROM_LIBRARY())
			return next(self, fence, value);
		auto& q = queue_of(self);
		auto* o = find(fence);
		require(o, "unknown fence");
		const auto text = name(*o);
		enter(call::issue, "signal", text.m_text, &q);
		q.m_signals += q.m_failed;
		++s.m_counters.m_signals;
		if (value <= o->m_attempted)
			finding("signal_reused", text.m_text, &q);
		o->m_attempted = value;
		o->m_offered = &q;
		const auto follows = std::exchange(q.m_issue, role::flush);
		if (const auto* entry = take(fault::signal, follows, q.m_id)) {
			inject(entry, "Signal", text.m_text, follows, value, "E_FAIL", "not_issued", &q);
			return E_FAIL;
		}
		// not a point: the value was offered and may show at any time, but the library was told that it failed
		if (const auto* entry = take(fault::signal_late, follows, q.m_id)) {
			checked(next(self, fence, value), "late Signal");
			mark(q);
			use(*o, q);
			inject(entry, "Signal", text.m_text, follows, value, "E_FAIL", "issued", &q);
			return E_FAIL;
		}
		if (const auto* entry = take(fault::unlisted, follows, q.m_id)) {
			s.m_reason = E_ACCESSDENIED;
			inject(entry, "Signal", text.m_text, follows, value, "DEVICE_REMOVED", "not_issued", &q);
			return DXGI_ERROR_DEVICE_REMOVED;
		}
		// WARP reports S_OK here, other drivers need not
		if (const auto* entry = q.m_lost ? take(fault::removed, follows, q.m_id) : nullptr) {
			inject(entry, "Signal", text.m_text, follows, value, "DEVICE_REMOVED", "not_issued", &q);
			return DXGI_ERROR_DEVICE_REMOVED;
		}
		const auto hr = next(self, fence, value);
		require(hr == S_OK || q.m_lost, "native Signal");
		log("Signal queue#%u %s value=%llu", q.m_id, text.m_text, value);
		o->m_signaled = value;
		o->m_points[value] = follows;
		mark(q);
		use(*o, q);
		if (const auto* entry = take(fault::signal_removed, follows, q.m_id)) {
			inject(entry, "Signal", text.m_text, follows, value, "S_OK", "issued", &q);
			remove_device();
		}
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_reset_allocator(ID3D12CommandAllocator* self) {
		const auto next = native(&hk_reset_allocator, self, slots.m_allocator_reset);
		if (FROM_LIBRARY()) {
			const auto& o = *find(self);
			enter(call::other, "allocator_reset", name(o).m_text);
			if (const auto* q = busy(o))
				finding("allocator_reset", name(o).m_text, q);
			++s.m_counters.m_resets;
			log("Reset %s", name(o).m_text);
		}
		return next(self);
	}

	static HRESULT STDMETHODCALLTYPE hk_close(ID3D12GraphicsCommandList* self) {
		const auto hr = native(&hk_close, self, slots.m_list.m_close)(self);
		if (FROM_LIBRARY()) {
			patch_methods(kind::list, self);
			const auto& o = *find(self);
			enter(call::other, "close_list", name(o).m_text);
			log("Close %s", name(o).m_text);
			if (!o.m_tables.empty())
				if (const auto* entry = take(fault::close, role::frame)) {
					inject(entry, "Close", name(o).m_text, role::frame, 0, "E_FAIL", "closed", nullptr);
					return E_FAIL;
				}
			if (o.m_copies)
				if (const auto* entry = take(fault::close, role::upload)) {
					inject(entry, "Close", name(o).m_text, role::upload, 0, "E_FAIL", "closed", nullptr);
					return E_FAIL;
				}
		}
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_reset_list(ID3D12GraphicsCommandList* self, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso) {
		const auto hr = native(&hk_reset_list, self, slots.m_list.m_reset)(self, allocator, pso);
		if (FROM_LIBRARY()) {
			patch_methods(kind::list, self);
			auto& o = *find(self);
			o.m_uses.clear();
			o.m_tables.clear();
			o.m_copies = false;
			uses(self, find(allocator));
			uses(self, find(pso));
			log("Reset %s %s", name(o).m_text, name(*find(allocator)).m_text);
		}
		return hr;
	}

	static void STDMETHODCALLTYPE hk_barrier(ID3D12GraphicsCommandList* self, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
		if (FROM_LIBRARY())
			for (UINT i = 0; i < count; ++i)
				if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) {
					auto* o = find(barriers[i].Transition.pResource);
					uses(self, o);
					log("ResourceBarrier %s 0x%x-0x%x", o ? name(*o).m_text : "unknown", UINT(barriers[i].Transition.StateBefore),
						UINT(barriers[i].Transition.StateAfter));
				}
		native(&hk_barrier, self, slots.m_list.m_barrier)(self, count, barriers);
	}

	static void copied(ID3D12GraphicsCommandList* list, const char* call, ID3D12Resource* out, ID3D12Resource* in) noexcept {
		uses(list, find(out));
		uses(list, find(in));
		find(list)->m_copies = true;
		log("%s %s %s", call, name(*find(out)).m_text, name(*find(in)).m_text);
	}

	static void STDMETHODCALLTYPE hk_copy_buffer(ID3D12GraphicsCommandList* self, ID3D12Resource* out, UINT64 to, ID3D12Resource* in,
		UINT64 from, UINT64 size) {
		if (FROM_LIBRARY())
			copied(self, "CopyBufferRegion", out, in);
		native(&hk_copy_buffer, self, slots.m_list.m_copy_buffer)(self, out, to, in, from, size);
	}

	static void STDMETHODCALLTYPE hk_copy_texture(ID3D12GraphicsCommandList* self, const D3D12_TEXTURE_COPY_LOCATION* out, UINT x, UINT y, UINT z,
		const D3D12_TEXTURE_COPY_LOCATION* in, const D3D12_BOX* box) {
		if (FROM_LIBRARY())
			copied(self, "CopyTextureRegion", out->pResource, in->pResource);
		native(&hk_copy_texture, self, slots.m_list.m_copy_texture)(self, out, x, y, z, in, box);
	}

	static void STDMETHODCALLTYPE hk_set_pso(ID3D12GraphicsCommandList* self, ID3D12PipelineState* pso) {
		if (FROM_LIBRARY())
			uses(self, find(pso));
		native(&hk_set_pso, self, slots.m_list.m_pso)(self, pso);
	}

	static void STDMETHODCALLTYPE hk_set_root(ID3D12GraphicsCommandList* self, ID3D12RootSignature* root) {
		if (FROM_LIBRARY())
			uses(self, find(root));
		native(&hk_set_root, self, slots.m_list.m_root)(self, root);
	}

	static void STDMETHODCALLTYPE hk_set_heaps(ID3D12GraphicsCommandList* self, UINT count, ID3D12DescriptorHeap* const* heaps) {
		if (FROM_LIBRARY())
			for (UINT i = 0; i < count; ++i)
				uses(self, find(heaps[i]));
		native(&hk_set_heaps, self, slots.m_list.m_heaps)(self, count, heaps);
	}

	static void STDMETHODCALLTYPE hk_set_table(ID3D12GraphicsCommandList* self, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
		if (FROM_LIBRARY())
			for (auto& o : objects)
				if (o.m_owner && o.m_step && gpu.ptr >= o.m_gpu && gpu.ptr < o.m_gpu + o.m_slots.size() * o.m_step) {
					const auto index = UINT((gpu.ptr - o.m_gpu) / o.m_step);
					find(self)->m_tables.emplace_back(&o, index);
					log("SetGraphicsRootDescriptorTable %s:%u", name(o).m_text, index);
				}
		native(&hk_set_table, self, slots.m_list.m_table)(self, root, gpu);
	}

	static void STDMETHODCALLTYPE hk_set_vertices(ID3D12GraphicsCommandList* self, UINT start, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) {
		if (FROM_LIBRARY())
			for (UINT i = 0; i < count; ++i)
				uses_address(self, views[i].BufferLocation);
		native(&hk_set_vertices, self, slots.m_list.m_vertices)(self, start, count, views);
	}

	static void STDMETHODCALLTYPE hk_set_indices(ID3D12GraphicsCommandList* self, const D3D12_INDEX_BUFFER_VIEW* view) {
		if (FROM_LIBRARY() && view)
			uses_address(self, view->BufferLocation);
		native(&hk_set_indices, self, slots.m_list.m_indices)(self, view);
	}

	static void STDMETHODCALLTYPE hk_draw(ID3D12GraphicsCommandList* self, UINT indices, UINT instances, UINT first, INT base, UINT instance) {
		if (FROM_LIBRARY())
			log("DrawIndexedInstanced %s instances=%u first=%u", name(*find(self)).m_text, instances, instance);
		native(&hk_draw, self, slots.m_list.m_draw)(self, indices, instances, first, base, instance);
	}

	static void STDMETHODCALLTYPE hk_query_end(ID3D12GraphicsCommandList* self, ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) {
		if (FROM_LIBRARY())
			if (auto* o = find(heap)) {
				if (const auto* q = busy(*o))
					finding("query_rebind", name(*o).m_text, q);
				uses(self, o);
				log("EndQuery %s:%u", name(*o).m_text, index);
			}
		native(&hk_query_end, self, slots.m_list.m_query)(self, heap, type, index);
	}

	static void STDMETHODCALLTYPE hk_resolve(ID3D12GraphicsCommandList* self, ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT start,
		UINT count, ID3D12Resource* out, UINT64 offset) {
		if (FROM_LIBRARY()) {
			uses(self, find(heap));
			uses(self, find(out));
			log("ResolveQueryData %s %s", name(*find(heap)).m_text, name(*find(out)).m_text);
		}
		native(&hk_resolve, self, slots.m_list.m_resolve)(self, heap, type, start, count, out, offset);
	}

	static UINT64 STDMETHODCALLTYPE hk_completed(ID3D12Fence* self) {
		const auto value = native(&hk_completed, self, slots.m_fence.m_completed)(self);
		auto* o = FROM_LIBRARY() ? find(self) : nullptr;
		if (!o)
			return value;
		enter(call::read, "completed_value", name(*o).m_text);
		if (std::exchange(o->m_read_call, s.m_calls) != s.m_calls)
			o->m_reads = 0;
		if (o->m_offered && o->m_offered->m_failed && ++o->m_reads > max_reads)
			finding("fence_polled", name(*o).m_text, o->m_offered);
		if (value < o->m_signaled && o->m_queue)
			if (const auto* entry = take(fault::sentinel, o->m_points[o->m_signaled], o->m_queue->m_id)) {
				s.m_sentinel = o;
				inject(entry, "GetCompletedValue", name(*o).m_text, o->m_points[o->m_signaled], o->m_signaled, "UINT64_MAX", "incomplete", o->m_queue);
			}
		if (o->m_queue && o->m_signaled && value >= o->m_signaled)
			if (const auto* entry = take(fault::device_read, o->m_points[o->m_signaled], o->m_queue->m_id)) {
				s.m_reason = DXGI_ERROR_DEVICE_HUNG;
				inject(entry, "GetCompletedValue", name(*o).m_text, o->m_points[o->m_signaled], value, "DEVICE_HUNG", "device_ok", o->m_queue);
			}
		// stays visible for as long as the work is unfinished
		if (s.m_sentinel == o && value < o->m_signaled)
			return UINT64_MAX;
		if (!s.m_hidden)
			o->m_shown = value;
		log("GetCompletedValue %s = %llu", name(*o).m_text, o->m_shown);
		return o->m_shown;
	}

	static HRESULT STDMETHODCALLTYPE hk_register(ID3D12Fence* self, UINT64 value, HANDLE handle) {
		const auto next = native(&hk_register, self, slots.m_fence.m_register);
		if (!FROM_LIBRARY())
			return next(self, value, handle);
		auto* o = find(self);
		const auto entry = events.find(handle);
		require(o && entry != events.end() && o->m_queue, "registration without a tracked event");
		auto& q = *o->m_queue;
		enter(call::wait, "register", name(*o).m_text, &q);
		q.m_registrations += q.m_failed;
		++s.m_counters.m_registrations;
		const auto text = name("event", entry->second.m_id);
		if (entry->second.m_unknown)
			finding("unknown_event_registered", text.m_text, &q);
		// one handle with two wakes under way: the older one would pass for the newer
		if (entry->second.m_owed)
			finding("event_rearmed", text.m_text, &q);
		// its Signal failed or was never sent, so the wait could last forever
		if (!o->m_points.contains(value))
			finding("uncommitted_wait", name(*o).m_text, &q);
		const auto follows = o->m_points[value];
		if (const auto* refused = take(fault::registration, follows, q.m_id)) {
			inject(refused, "SetEventOnCompletion", name(*o).m_text, follows, value, "E_FAIL", "not_armed", &q);
			entry->second.m_unknown = true;
			return E_FAIL;
		}
		if (const auto* refused = take(fault::memory, follows, q.m_id)) {
			inject(refused, "SetEventOnCompletion", name(*o).m_text, follows, value, "E_OUTOFMEMORY", "not_armed", &q);
			return E_OUTOFMEMORY;
		}
		const auto hr = next(self, value, handle);
		require(hr == S_OK || q.m_lost, "native registration");
		entry->second.m_fence = o;
		entry->second.m_value = value;
		entry->second.m_owed = true;
		log("SetEventOnCompletion %s value=%llu event#%u", name(*o).m_text, value, entry->second.m_id);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_map(ID3D12Resource* self, UINT part, const D3D12_RANGE* range, void** data) {
		const auto next = native(&hk_map, self, slots.m_resource.m_map);
		auto* o = FROM_LIBRARY() ? find(self) : nullptr;
		if (o && o->m_kind == kind::upload && o->m_size < small_upload)
			if (const auto* entry = take(fault::map)) {
				inject(entry, "Map", name(*o).m_text, role::any, o->m_size, "DEVICE_REMOVED", "not_mapped", created_for());
				return DXGI_ERROR_DEVICE_REMOVED;
			}
		const auto hr = next(self, part, range, data);
		if (o && SUCCEEDED(hr) && data && o->m_kind == kind::upload) {
			o->m_map = static_cast<BYTE*>(*data);
			log("Map %s", name(*o).m_text);
		}
		return hr;
	}

	static void STDMETHODCALLTYPE hk_unmap(ID3D12Resource* self, UINT part, const D3D12_RANGE* range) {
		const auto next = native(&hk_unmap, self, slots.m_resource.m_unmap);
		auto* o = FROM_LIBRARY() ? find(self) : nullptr;
		if (o) {
			enter(call::other, "unmap", name(*o).m_text);
			if (const auto* q = busy(*o))
				finding("unmap", name(*o).m_text, q);
			o->m_map = nullptr;
			o->m_shot.clear();
			log("Unmap %s", name(*o).m_text);
		}
		next(self, part, range);
	}

	// before Present, so the buffer is still the frame that was just drawn
	static void check_pixels(IDXGISwapChain* swapchain, s_queue& q) noexcept {
		s_raw raw;
		ComPtr<IDXGISwapChain3> chain;
		checked(swapchain->QueryInterface(IID_PPV_ARGS(&chain)), "swapchain");
		ComPtr<ID3D12Resource> buffer, copy;
		checked(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)), "drawn buffer");
		const auto desc = buffer->GetDesc();
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
		D3D12_RESOURCE_DESC target{};
		q.m_device->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &target.Width);
		target.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		target.Height = target.DepthOrArraySize = target.MipLevels = 1;
		target.SampleDesc.Count = 1;
		target.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_READBACK;
		checked(q.m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &target, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
			IID_PPV_ARGS(&copy)), "readback buffer");
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
		checked(q.m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "readback allocator");
		checked(q.m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "readback list");
		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Transition = { buffer.Get(), 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE };
		list->ResourceBarrier(1, &barrier);
		D3D12_TEXTURE_COPY_LOCATION from{ buffer.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
		D3D12_TEXTURE_COPY_LOCATION to{ copy.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
		to.PlacedFootprint = layout;
		list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
		std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
		list->ResourceBarrier(1, &barrier);
		checked(list->Close(), "readback Close");
		ID3D12CommandList* lists[] = { list.Get() };
		q.m_queue->ExecuteCommandLists(1, lists);
		mark(q);

		BYTE* data = nullptr;
		checked(copy->Map(0, nullptr, reinterpret_cast<void**>(&data)), "readback Map");
		for (UINT y = 0; y < desc.Height; ++y)
			for (UINT x = 0; x < desc.Width; ++x) {
				const bool image = q.m_image && x >= 8 && x < 32 && y >= 12 && y < 28;
				const auto& expected = image ? *q.m_image : *q.m_background;
				if (std::memcmp(data + size_t(y) * layout.Footprint.RowPitch + x * 4, expected.data(), 4))
					finding("public_result", "wrong_pixels", &q);
			}
		const D3D12_RANGE none{};
		copy->Unmap(0, &none);
		++s.m_pixels;
		log("test: pixels exact queue#%u %llux%u", q.m_id, desc.Width, desc.Height);
	}

	static HRESULT STDMETHODCALLTYPE hk_present(IDXGISwapChain* self, UINT interval, UINT flags) {
		const auto next = native(&hk_present, self, slots.m_chain.m_present);
		auto* o = FROM_LIBRARY() ? find(self) : nullptr;
		if (!o)
			return next(self, interval, flags);
		auto& q = *o->m_queue;
		enter(call::issue, "present", name(*o).m_text, &q);
		if (s.m_last == fault::signal_removed && q.m_lost)
			finding("present", name(*o).m_text, &q);
		if (s.m_forbidden)
			finding("present", s.m_forbidden, &q);
		if (q.m_background && !q.m_closed && !q.m_lost)
			check_pixels(self, q);
		if (const auto* entry = take(fault::present, role::any, q.m_id)) {
			inject(entry, "Present", name(*o).m_text, role::any, 0, "DEVICE_REMOVED", "not_presented", &q);
			return DXGI_ERROR_DEVICE_REMOVED;
		}
		const auto hr = next(self, interval, flags);
		log("Present %s interval=%u flags=0x%x = 0x%08lx", name(*o).m_text, interval, flags, static_cast<unsigned long>(hr));
		++s.m_counters.m_presents;
		q.m_presents += q.m_failed;
		mark(q);
		use(*o, q);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_get_buffer(IDXGISwapChain* self, UINT index, REFIID iid, void** out) {
		const auto next = native(&hk_get_buffer, self, slots.m_chain.m_buffer);
		const auto* chain = FROM_LIBRARY() ? find(self) : nullptr;
		if (chain) {
			enter(call::chain, "get_buffer", name(*chain).m_text, chain->m_queue);
			if (const auto* entry = take(fault::target)) {
				inject(entry, "GetBuffer", name(*chain).m_text, role::any, index, "DEVICE_REMOVED", "not_referenced", chain->m_queue);
				return DXGI_ERROR_DEVICE_REMOVED;
			}
		}
		const auto hr = next(self, index, iid, out);
		if (chain && SUCCEEDED(hr)) {
			auto& o = track(kind::backbuffer, *out);
			o.m_queue = chain->m_queue;
			log("GetBuffer %u %s", index, name(o).m_text);
		}
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_resize(IDXGISwapChain* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
		const auto next = native(&hk_resize, self, slots.m_chain.m_resize);
		if (auto* o = FROM_LIBRARY() ? find(self) : nullptr) {
			enter(call::resize, "resize_buffers", name(*o).m_text, o->m_queue);
			if (const auto* q = busy(*o))
				finding("resize_buffers", name(*o).m_text, q);
			if (const auto* entry = take(fault::resize)) {
				inject(entry, "ResizeBuffers", name(*o).m_text, role::any, 0, "DEVICE_REMOVED", "not_resized", o->m_queue);
				return DXGI_ERROR_DEVICE_REMOVED;
			}
			sweep();
			++s.m_counters.m_resizes;
			log("ResizeBuffers %s %ux%u count=%u", name(*o).m_text, width, height, count);
			const auto hr = next(self, count, width, height, format, flags);
			if (SUCCEEDED(hr))
				hold_chain(*o, self);
			return hr;
		}
		return next(self, count, width, height, format, flags);
	}

	// these two change nothing, so the trace does not show them
	static HRESULT STDMETHODCALLTYPE hk_get_desc(IDXGISwapChain1* self, DXGI_SWAP_CHAIN_DESC1* desc) {
		const auto next = native(&hk_get_desc, self, slots.m_chain.m_desc);
		if (const auto* o = FROM_LIBRARY() ? find(self) : nullptr) {
			enter(call::chain, "swapchain_desc", name(*o).m_text, o->m_queue);
			if (const auto* entry = take(fault::desc)) {
				inject(entry, "GetDesc1", name(*o).m_text, role::any, 0, "DEVICE_REMOVED", "not_read", o->m_queue);
				return DXGI_ERROR_DEVICE_REMOVED;
			}
		}
		return next(self, desc);
	}

	static UINT STDMETHODCALLTYPE hk_get_index(IDXGISwapChain3* self) {
		const auto next = native(&hk_get_index, self, slots.m_chain.m_index);
		if (const auto* o = FROM_LIBRARY() ? find(self) : nullptr)
			enter(call::chain, "swapchain_index", name(*o).m_text, o->m_queue);
		return next(self);
	}

	static HRESULT STDMETHODCALLTYPE hk_gpu_adapter(IDXGIFactory7* self, UINT index, DXGI_GPU_PREFERENCE preference, REFIID iid, void** out) {
		if (!FROM_LIBRARY())
			return native(&hk_gpu_adapter, self, slots.m_factory.m_gpu_adapter)(self, index, preference, iid, out);
		log("EnumAdapterByGpuPreference shown=WARP");
		const auto hr = self->EnumWarpAdapter(iid, out);
		if (SUCCEEDED(hr))
			track(kind::adapter, *out);
		return hr;
	}

	static HRESULT STDMETHODCALLTYPE hk_hwnd_chain(IDXGIFactory7* self, IUnknown* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
		const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* full, IDXGIOutput* output, IDXGISwapChain1** out) {
		const auto hr = native(&hk_hwnd_chain, self, slots.m_factory.m_hwnd_chain)(self, queue, hwnd, desc, full, output, out);
		// a DX11 device is passed here too and is not tracked
		if (FROM_LIBRARY() && SUCCEEDED(hr) && find(queue)) {
			auto& o = track(kind::chain, *out);
			o.m_hwnd = hwnd;
			o.m_queue = &queue_of(queue);
			hold_chain(o, *out);
			log("CreateSwapChainForHwnd %s queue#%u window#%u %ux%u count=%u", name(o).m_text, o.m_queue->m_id, windows.at(hwnd).m_id,
				desc->Width, desc->Height, desc->BufferCount);
		}
		return hr;
	}

	static void patch_methods(kind type, void* object) noexcept {
		const auto set = [object](size_t index, auto hook) { patch(object, index, reinterpret_cast<void*>(hook)); };
		if (type != kind::device && type != kind::chain && type < kind::factory)
			set(slots.m_get_device, &hk_get_device);
		switch (type) {
		case kind::device:
			set(slots.m_device.m_queue, &hk_create_queue);
			set(slots.m_device.m_allocator, &hk_create_allocator);
			set(slots.m_device.m_list, &hk_create_list);
			set(slots.m_device.m_fence, &hk_create_fence);
			set(slots.m_device.m_resource, &hk_create_resource);
			set(slots.m_device.m_heap, &hk_create_heap);
			set(slots.m_device.m_root, &hk_create_root);
			set(slots.m_device.m_pso, &hk_create_pso);
			set(slots.m_device.m_srv, &hk_create_srv);
			set(slots.m_device.m_queries, &hk_create_queries);
			set(slots.m_device.m_removed, &hk_removed);
			break;
		case kind::queue:
			set(slots.m_queue.m_execute, &hk_execute);
			set(slots.m_queue.m_signal, &hk_signal);
			break;
		case kind::chain:
			set(slots.m_chain.m_present, &hk_present);
			set(slots.m_chain.m_buffer, &hk_get_buffer);
			set(slots.m_chain.m_resize, &hk_resize);
			set(slots.m_chain.m_desc, &hk_get_desc);
			{
				// the older interface it is created with need not have this entry
				s_raw raw;
				ComPtr<IDXGISwapChain3> chain;
				checked(static_cast<IUnknown*>(object)->QueryInterface(IID_PPV_ARGS(&chain)), "IDXGISwapChain3");
				patch(chain.Get(), slots.m_chain.m_index, reinterpret_cast<void*>(&hk_get_index));
			}
			break;
		case kind::allocator:
			set(slots.m_allocator_reset, &hk_reset_allocator);
			break;
		case kind::list:
			set(slots.m_list.m_close, &hk_close);
			set(slots.m_list.m_reset, &hk_reset_list);
			set(slots.m_list.m_barrier, &hk_barrier);
			set(slots.m_list.m_copy_buffer, &hk_copy_buffer);
			set(slots.m_list.m_copy_texture, &hk_copy_texture);
			set(slots.m_list.m_pso, &hk_set_pso);
			set(slots.m_list.m_root, &hk_set_root);
			set(slots.m_list.m_heaps, &hk_set_heaps);
			set(slots.m_list.m_table, &hk_set_table);
			set(slots.m_list.m_vertices, &hk_set_vertices);
			set(slots.m_list.m_indices, &hk_set_indices);
			set(slots.m_list.m_draw, &hk_draw);
			set(slots.m_list.m_query, &hk_query_end);
			set(slots.m_list.m_resolve, &hk_resolve);
			break;
		case kind::fence:
			set(slots.m_fence.m_completed, &hk_completed);
			set(slots.m_fence.m_register, &hk_register);
			break;
		case kind::texture:
		case kind::buffer:
		case kind::upload:
		case kind::readback:
		case kind::backbuffer:
			set(slots.m_resource.m_map, &hk_map);
			set(slots.m_resource.m_unmap, &hk_unmap);
			break;
		default:
			break;
		}
	}

	static s_queue& queue_at(UINT id) noexcept {
		for (auto& q : queues)
			if (q.m_id == id)
				return q;
		stop("queue id");
	}

	void exhaust(UINT queue) noexcept {
		auto& q = queue_at(queue);
		inject(take(fault::counter, role::any, queue), "count_issue", name("queue", q.m_id).m_text, role::any, 0, "exhausted", "not_counted", &q);
	}

	void gate(UINT queue, UINT execute) noexcept {
		if (queue > s.m_counters.m_queues) {
			// the queue of a startup upload does not exist yet
			require(queue == s.m_counters.m_queues + 1 && !s.m_early_gate, "gate request");
			s.m_early_gate = execute;
			return;
		}
		auto& q = queue_at(queue);
		require(execute && !q.m_gate_in, "gate request");
		q.m_gate_in = execute;
	}

	void forgive(UINT queue) noexcept {
		auto& q = queue_at(queue);
		q.m_failed = false;
		q.m_signals = q.m_waits = q.m_registrations = q.m_executes = q.m_presents = 0;
	}

	void withhold() noexcept {
		s_raw raw;
		UINT count = 0;
		for (auto& [handle, event] : events) {
			if (!event.m_owed || event.m_withheld || static_cast<ID3D12Fence*>(event.m_fence->m_owner)->GetCompletedValue() < event.m_value)
				continue;
			require(WaitForSingleObject(handle, 10000) == WAIT_OBJECT_0, "wake to withhold");
			event.m_withheld = true;
			log("test: withholds event#%u", event.m_id);
			++count;
		}
		require(count, "no wake to withhold");
	}

	bool closed(UINT queue) noexcept {
		return queue_at(queue).m_closed;
	}

	void open() noexcept {
		for (auto& q : queues) {
			open_queue(q);
			if (!q.m_lost)
				drain(q);
		}
		sweep();
	}

	void forbid_frames(const char* why) noexcept {
		s.m_forbidden = why;
	}

	void set_quiet(quiet level) noexcept {
		s.m_quiet = level;
	}

	void starve() noexcept {
		s.m_starved = true;
	}

	void hold_heaps() noexcept {
		s.m_hold_heaps = true;
	}

	void on_chain_release(void (*call)()) noexcept {
		s.m_chain_release = call;
	}

	void expect_pixels(UINT queue, const rgba* background, const rgba* image) noexcept {
		auto& q = queue_at(queue);
		q.m_background = background;
		q.m_image = image;
	}

	// WARP still runs a queued list after RemoveDevice, although every fence then reads UINT64_MAX. so nothing may be queued
	void remove_device() noexcept {
		open();
		reveal();
		s_raw raw;
		for (auto& q : queues) {
			if (q.m_lost)
				continue;
			ComPtr<ID3D12Device5> device;
			checked(q.m_device->QueryInterface(IID_PPV_ARGS(&device)), "ID3D12Device5");
			device->RemoveDevice();
			const auto reason = device->GetDeviceRemovedReason();
			log("test: removed the device of queue#%u reason=0x%08lx", q.m_id, static_cast<unsigned long>(reason));
			require(FAILED(reason), "device removal");
			q.m_lost = true;
		}
	}

	void restore_device() noexcept {
		s.m_reason = S_OK;
	}

	void forget_lost() noexcept {
		s_raw raw;
		for (size_t i = 0; i < queues.size(); ++i) {
			auto& q = queues[i];
			if (!q.m_lost || !q.m_queue)
				continue;
			rescue_gates[i] = nullptr;
			std::exchange(q.m_gate, nullptr)->Release();
			std::exchange(q.m_proof, nullptr)->Release();
			std::exchange(q.m_queue, nullptr)->Release();
			std::exchange(q.m_device, nullptr)->Release();
		}
		sweep();
		// the debug queue is an interface of the removed device. its messages were read before
		debug_messages();
		std::exchange(s.m_messages, nullptr)->Release();
	}

	void foreign_destroy(HWND hwnd) noexcept {
		++s.m_destroying;
		require(DestroyWindow(hwnd), "foreign DestroyWindow");
		--s.m_destroying;
		windows.at(hwnd).m_dead = true;
		log("test: destroyed window#%u", windows.at(hwnd).m_id);
	}

	void record_allocations(bool enabled) noexcept {
		if (enabled)
			allocation_count = 0;
		recording_allocations = enabled;
	}

	s_allocation locate(const void* object) noexcept {
		// an earlier temporary may have had the same address
		for (size_t i = allocation_count; i-- > 0;) {
			if (allocations[i].first != object)
				continue;
			s_allocation result{ allocations[i].second, 0 };
			for (size_t k = 0; k <= i; ++k)
				result.m_nth += allocations[k].second == result.m_size;
			return result;
		}
		stop("allocation not recorded");
	}

	void refuse(const s_allocation& entry, const char* type, UINT times, bool gated) noexcept {
		s.m_refused = entry.m_size;
		s.m_refused_nth = entry.m_nth;
		s.m_refused_times = times;
		s.m_refused_type = type;
		s.m_refused_gated = gated;
	}

	static bool should_refuse(size_t size) noexcept {
		if (!ours() || !s.m_refused_times || size != s.m_refused || std::string_view(s.m_scope) != "initialize")
			return false;
		return ++s.m_refused_seen == s.m_refused_nth;
	}

	static void refused() noexcept {
		--s.m_refused_times;
		s_raw raw;
		s_queue* q = nullptr;
		if (std::exchange(s.m_refused_gated, false)) {
			q = &queues.back();
			close_queue(*q);
		}
		inject(nullptr, "operator_new", s.m_refused_type, role::any, 0, "bad_alloc", "not_allocated", q);
	}

	static constexpr BYTE freed_byte = 0xdd;
	static void* watched_block = nullptr;
	static size_t watched_size = 0;
	static bool watched_free = false, watched_reused = false;

	void watch_block(const void* object) noexcept {
		require(!watched_block, "one watched block");
		watched_block = const_cast<void*>(object);
		watched_size = _msize(watched_block);
	}

	bool block_freed() noexcept {
		return watched_free || watched_reused;
	}

	bool block_reused() noexcept {
		return watched_reused;
	}

	bool block_written() noexcept {
		const auto* bytes = static_cast<const BYTE*>(watched_block);
		return watched_free && std::any_of(bytes, bytes + watched_size, [](BYTE b) { return b != freed_byte; });
	}

	static bool keep_block(void* memory) noexcept {
		if (!memory || memory != watched_block || block_freed())
			return false;
		std::memset(memory, freed_byte, watched_size);
		return watched_free = true;
	}

	static void* reuse_block(size_t size) noexcept {
		if (!watched_free || size != watched_size)
			return nullptr;
		watched_free = false;
		watched_reused = true;
		return watched_block;
	}

	static BYTE* page = nullptr;
	static size_t page_request = 0;
	static constexpr size_t page_size = 4096;

	static LONG CALLBACK page_touched(EXCEPTION_POINTERS* info) noexcept {
		const auto& record = *info->ExceptionRecord;
		const auto* at = record.NumberParameters > 1 ? reinterpret_cast<const BYTE*>(record.ExceptionInformation[1]) : nullptr;
		if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && page && at >= page && at < page + page_size)
			finding("public_result", "window_used_after_free", closed_queue());
		return EXCEPTION_CONTINUE_SEARCH;
	}

	void page_block(size_t size) noexcept {
		require(!page && size <= page_size && AddVectoredExceptionHandler(1, page_touched), "one block with a page");
		page_request = size;
	}

	static void* take_page(size_t size) noexcept {
		if (!page_request || size != page_request || !ours())
			return nullptr;
		page_request = 0;
		page = static_cast<BYTE*>(VirtualAlloc(nullptr, page_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		require(page, "page");
		return page;
	}

	static bool keep_page(void* memory) noexcept {
		if (!memory || memory != page)
			return false;
		DWORD access = 0;
		require(VirtualProtect(page, page_size, PAGE_NOACCESS, &access), "page access");
		return true;
	}

	void state(const char* at) noexcept {
		s_raw raw;
		UINT count[size_t(kind::count)]{};
		for (const auto& o : objects)
			count[size_t(o.m_kind)] += o.m_refs > 0;
		char kept[320] = "none", extra[96] = "none";
		int kept_size = 0, extra_size = 0;
		for (size_t i = 0; i < std::size(count); ++i) {
			if (!count[i])
				continue;
			if (i < size_t(kind::factory))
				kept_size += print(kept + kept_size, sizeof(kept) - kept_size, "%s%s:%u", kept_size ? "," : "", kinds[i], count[i]);
			else
				extra_size += print(extra + extra_size, sizeof(extra) - extra_size, "%s%s:%u", extra_size ? "," : "", kinds[i], count[i]);
		}
		UINT alive = 0, visible = 0, registered = 0, signals = 0, waits = 0, registrations = 0, executes = 0, presents = 0;
		for (const auto& [hwnd, window] : windows) {
			const bool exists = !window.m_dead && IsWindow(hwnd);
			alive += exists;
			visible += exists && IsWindowVisible(hwnd);
		}
		for (const auto& entry : classes)
			registered += entry.second;
		for (const auto& q : queues) {
			signals += q.m_signals;
			waits += q.m_waits;
			registrations += q.m_registrations;
			executes += q.m_executes;
			presents += q.m_presents;
		}
		announce("STATE case=%s at=%s kept=%s extra=%s events=%zu windows=%u visible=%u created=%u classes=%u modules=%u pins=%u quits=%u "
			"presents=%u pixels=%u faults=%u blocked=%u after=signals:%u,waits:%u,registrations:%u,executes:%u,presents:%u", s.m_name, at, kept,
			extra, events.size(), alive, visible, s.m_windows, registered, s.m_modules, s.m_pins, s.m_counters.m_quits,
			s.m_counters.m_presents, s.m_pixels, s.m_counters.m_faults, s.m_counters.m_blocked, signals, waits, registrations, executes, presents);
	}

	static s_object& last(kind type) noexcept {
		for (auto o = objects.rbegin(); o != objects.rend(); ++o)
			if (o->m_owner && o->m_kind == type && busy(*o))
				return *o;
		stop("no pending object to misuse");
	}

	// deliberate misuse by the test itself, with the calls the library would make. proves each guard fires first
	void guard(const char* action) noexcept {
		c_scope scope("guard");
		const std::string_view text = action;
		if (text == "allocator_reset") {
			static_cast<ID3D12CommandAllocator*>(last(kind::allocator).m_owner)->Reset();
		} else if (text == "srv_write" || text == "srv_publish") {
			auto& heap = last(kind::heap);
			for (size_t i = 0; i < heap.m_slots.size(); ++i)
				if (pending(heap.m_slots[i].m_queue, heap.m_slots[i].m_marker)) {
					// slot 0 holds the white texture, which no queued list reads
					auto* resource = heap.m_slots[text == "srv_write" ? 0 : i].m_resource;
					heap.m_slots[i].m_queue->m_device->CreateShaderResourceView(static_cast<ID3D12Resource*>(resource->m_owner), nullptr,
						{ heap.m_cpu + i * heap.m_step });
				}
		} else if (text == "mapped_write") {
			last(kind::upload).m_map[0] ^= 1;
			static_cast<ID3D12Fence*>(last(kind::fence).m_owner)->GetCompletedValue();
		} else if (text == "unmap") {
			static_cast<ID3D12Resource*>(last(kind::upload).m_owner)->Unmap(0, nullptr);
		} else if (text == "close_event") {
			const auto event = probe_create_event(nullptr, FALSE, FALSE, nullptr);
			auto& fence = last(kind::fence);
			static_cast<ID3D12Fence*>(fence.m_owner)->SetEventOnCompletion(fence.m_signaled, event);
			probe_close_handle(event);
		} else if (text == "unknown_event") {
			const auto event = probe_create_event(nullptr, FALSE, FALSE, nullptr);
			events.at(event).m_unknown = true;
			probe_close_handle(event);
		} else if (text == "unknown_event_wait") {
			const auto event = probe_create_event(nullptr, FALSE, FALSE, nullptr);
			events.at(event).m_unknown = true;
			probe_wait(event, 0);
		} else if (text == "unbounded_wait" || text == "event_rearmed" || text == "close_withheld" || text == "release_owed") {
			const auto event = probe_create_event(nullptr, FALSE, FALSE, nullptr);
			auto& fence = last(kind::fence);
			auto* native_fence = static_cast<ID3D12Fence*>(fence.m_owner);
			native_fence->SetEventOnCompletion(fence.m_signaled, event);
			if (text == "unbounded_wait") {
				arm({ fault::timeout });
				probe_wait(event, INFINITE);
			} else if (text == "event_rearmed") {
				native_fence->SetEventOnCompletion(fence.m_signaled, event);
			}
			open();
			withhold();
			if (text == "close_withheld")
				probe_close_handle(event);
			while (fence.m_refs > 0)
				native_fence->Release();
		} else if (text == "freed_page") {
			page_block(64);
			auto* const block = static_cast<volatile BYTE*>(::operator new(64));
			::operator delete(const_cast<BYTE*>(block));
			(void)block[8];
		} else if (text == "fence_poll") {
			auto& fence = last(kind::fence);
			fence.m_queue->m_failed = true;
			for (UINT i = 0; i <= max_reads; ++i)
				static_cast<ID3D12Fence*>(fence.m_owner)->GetCompletedValue();
		} else if (text == "sleep") {
			set_quiet(quiet::transfer);
			probe_sleep(0);
		} else if (text == "reused_value") {
			auto& fence = last(kind::fence);
			fence.m_queue->m_queue->Signal(static_cast<ID3D12Fence*>(fence.m_owner), fence.m_signaled);
		} else if (text == "uncommitted_wait") {
			auto& fence = last(kind::fence);
			static_cast<ID3D12Fence*>(fence.m_owner)->SetEventOnCompletion(fence.m_signaled + 1, probe_create_event(nullptr, FALSE, FALSE, nullptr));
		} else if (text == "resize_buffers") {
			static_cast<IDXGISwapChain*>(last(kind::chain).m_owner)->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
		} else if (text == "swapchain_index") {
			ComPtr<IDXGISwapChain3> chain;
			checked(last(kind::chain).m_owner->QueryInterface(IID_PPV_ARGS(&chain)), "IDXGISwapChain3");
			set_quiet(quiet::untouched);
			chain->GetCurrentBackBufferIndex();
		} else if (text == "rasterize") {
			set_quiet(quiet::stopped);
			for (auto& o : objects)
				if (o.m_kind == kind::dwrite && o.m_owner)
					static_cast<IDWriteFactory2*>(o.m_owner)->CreateGlyphRunAnalysis(nullptr, nullptr, {}, {}, {}, {}, 0, 0, nullptr);
		} else if (text == "present") {
			forbid_frames("guard");
			static_cast<IDXGISwapChain*>(last(kind::chain).m_owner)->Present(1, 0);
		} else if (text == "destroy_window") {
			probe_destroy_window(last(kind::chain).m_hwnd);
		} else if (text == "destroy_window_again") {
			const auto hwnd = last(kind::chain).m_hwnd;
			foreign_destroy(hwnd);
			probe_destroy_window(hwnd);
		} else if (text == "window_call") {
			const auto hwnd = last(kind::chain).m_hwnd;
			foreign_destroy(hwnd);
			probe_show_window(hwnd, SW_HIDE);
		} else if (text == "signal") {
			set_quiet(quiet::transfer);
			auto& fence = last(kind::fence);
			fence.m_queue->m_queue->Signal(static_cast<ID3D12Fence*>(fence.m_owner), fence.m_signaled + 1);
		} else if (text == "release") {
			auto& o = last(kind::texture);
			while (o.m_refs > 0)
				o.m_owner->Release();
		} else if (text == "missed_release") {
			// as if the tracker had not known that the queue still needs it. the test's own reference has to save the object
			auto& o = last(kind::texture);
			std::fill(std::begin(o.m_markers), std::end(o.m_markers), 0);
			while (o.m_refs > 0)
				o.m_owner->Release();
			sweep();
			require(o.m_owner, "object destroyed in flight");
			finding("missed_release", name(o).m_text, closed_queue());
		} else if (text == "block") {
			// a native call that cannot return until the watchdog opens the gate
			const auto& fence = last(kind::fence);
			{
				s_raw raw;
				static_cast<ID3D12Fence*>(fence.m_owner)->SetEventOnCompletion(fence.m_signaled, nullptr);
			}
			enter(call::read, "block");
		} else if (text == "hang") {
			Sleep(INFINITE);
		}
		stop("guard did not fire");
	}

	void finish(bool module_exit) noexcept {
		enter(call::read, "finish");
		s.m_module_exit = module_exit;
		s.m_finished = true;
	}

	[[noreturn]] static void verify_exit() noexcept {
		enter(call::read, "exit");
		s.m_quiet = quiet::off;
		state("exit");
		conclude("verified", 0);
	}

	// destroyed after the library's globals and every static context
	static struct s_exit {
		~s_exit() {
			if (!s.m_started)
				return;
			require(s.m_finished, "case ended early");
			if (!s.m_module_exit)
				verify_exit();
			s.m_quiet = quiet::off;
			s.m_capture = late_state;
			state("exit");
			s.m_capture = late_proof;
			prove();
			s.m_capture = nullptr;
			// the watchdog stays asleep until the process ends it. a thread that is just leaving can hold the loader lock, and
			// windows then ends the process without calling the remaining detach code
			s.m_exiting = true;
		}
	} exit_check;

	static bool missing(HRESULT hr) noexcept {
		return hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE || hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
	}

	// a private desktop keeps the library's real window off the user's screen and Present results stable
	[[noreturn]] static void isolate(const char* test) {
		const owned_handle job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
		limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		FGUI_CHECK(job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limit, sizeof(limit)));
		FGUI_CHECK(AssignProcessToJobObject(job.get(), GetCurrentProcess()));
		auto desktop_name = L"flashgui_owned_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
		const auto desktop = CreateDesktopW(desktop_name.c_str(), nullptr, nullptr, 0,
			DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_HOOKCONTROL, nullptr);
		FGUI_CHECK(desktop);
		HANDLE output = nullptr;
		FGUI_CHECK(DuplicateHandle(GetCurrentProcess(), GetStdHandle(STD_OUTPUT_HANDLE), GetCurrentProcess(), &output, 0, TRUE,
			DUPLICATE_SAME_ACCESS));
		const auto child = launch_owned(desktop_name, test, output);
		DWORD code = 43;
		require(WaitForSingleObject(child.get(), 65000) == WAIT_OBJECT_0 && GetExitCodeProcess(child.get(), &code), "child timeout");
		std::_Exit(int(code));
	}

	static void prerequisites() {
		ComPtr<ID3D12Debug> debug;
		ComPtr<IDXGIFactory4> factory;
		ComPtr<IDXGIAdapter1> warp;
		const auto layer = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
		if (missing(layer))
			FGUI_SKIP("D3D12 debug layer unavailable");
		checked(layer, "debug interface");
		debug->EnableDebugLayer();
		const auto queue = DXGIGetDebugInterface1(0, IID_PPV_ARGS(&s.m_dxgi));
		if (missing(queue))
			FGUI_SKIP("DXGI debug layer unavailable");
		checked(queue, "DXGI info queue");
		checked(CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, IID_PPV_ARGS(&factory)), "DXGI debug factory");
		if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))))
			FGUI_SKIP("WARP adapter unavailable");
		DXGI_ADAPTER_DESC1 desc{};
		checked(warp->GetDesc1(&desc), "WARP description");
		require(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE, "WARP adapter");
		std::printf("DX12 standalone %ls D3D layer=1 DXGI layer=1\n", desc.Description);
	}

	// opens every gate if a call never returns, then ends the process. either one makes the case unsafe
	static void watch() noexcept {
		for (int i = 0; i < 500 && !finished; ++i) {
			Sleep(100);
			if (i == 200) {
				rescued = true;
				for (auto& gate : rescue_gates)
					if (auto* fence = gate.load())
						fence->Signal(UINT64_MAX - 1);
			}
		}
		if (!finished)
			stop("watchdog");
	}

	void start(const char* test) {
		s.m_name = test;
		if (std::wstring_view(GetCommandLineW()).substr(0, 15) != L"flashgui_owned_")
			isolate(test);
		require(!std::setvbuf(stdout, nullptr, _IONBF, 0) && !std::setvbuf(stderr, nullptr, _IONBF, 0), "stdout");
		end_crashes();
		observed = true;
		watch_module(GetModuleHandleW(nullptr));
		prerequisites();
		const auto path = std::wstring(test, test + std::strlen(test)) + L".trace";
		s.m_log = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		require(s.m_log != INVALID_HANDLE_VALUE, "new trace file");
		require(DuplicateHandle(GetCurrentProcess(), GetStdHandle(STD_OUTPUT_HANDLE), GetCurrentProcess(), &s.m_output, 0, FALSE,
			DUPLICATE_SAME_ACCESS), "output handle");
		std::thread(watch).detach();
		s.m_started = true;
	}

	// runs after every DLL's detach, when only this thread is left
	static void NTAPI detach(void*, DWORD reason, void*) noexcept {
		if (reason != DLL_PROCESS_DETACH || !s.m_exiting)
			return;
		char line[256];
		print(line, sizeof(line), "VERDICT case=%s result=verified debug=clean\n", s.m_name);
		put_both(late_state);
		put_both(late_proof);
		put_both(line);
	}

	static void check_window(HWND hwnd, const char* what) noexcept {
		if (!library_call(what))
			return;
		const auto entry = windows.find(hwnd);
		if (entry == windows.end())
			return;
		const auto text = name("window", entry->second.m_id);
		enter(call::window, what, text.m_text);
		if (entry->second.m_dead || (!s.m_destroying && (!IsWindow(hwnd) ||
			GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId())))
			finding("window_call", text.m_text, nullptr);
	}
}

#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:standalone_detach")
#pragma const_seg(".CRT$XLF")
extern "C" const PIMAGE_TLS_CALLBACK standalone_detach = fgui::tests::standalone::detach;
#pragma const_seg()

#pragma comment(linker, "/EXPORT:probe_create_factory /EXPORT:probe_create_device /EXPORT:probe_create_device11")
#pragma comment(linker, "/EXPORT:probe_create_dwrite /EXPORT:probe_create_event /EXPORT:probe_close_handle /EXPORT:probe_wait")
#pragma comment(linker, "/EXPORT:probe_register_class /EXPORT:probe_unregister_class /EXPORT:probe_create_window")
#pragma comment(linker, "/EXPORT:probe_destroy_window /EXPORT:probe_show_window /EXPORT:probe_set_window_long")
#pragma comment(linker, "/EXPORT:probe_get_window_long /EXPORT:probe_post_quit /EXPORT:probe_thread_id /EXPORT:probe_get_module")
#pragma comment(linker, "/EXPORT:probe_free_library /EXPORT:probe_lock /EXPORT:probe_lock_shared /EXPORT:probe_sleep")
#pragma comment(linker, "/EXPORT:probe_debug_string")

using namespace fgui::tests::standalone;

HRESULT probe_create_factory(UINT flags, REFIID iid, void** out) noexcept {
	const auto hr = CreateDXGIFactory2(flags | DXGI_CREATE_FACTORY_DEBUG, iid, out);
	if (library_call(__func__) && SUCCEEDED(hr)) {
		log("CreateDXGIFactory2");
		track(kind::factory, *out);
		patch(*out, slots.m_factory.m_gpu_adapter, reinterpret_cast<void*>(&hk_gpu_adapter));
		patch(*out, slots.m_factory.m_hwnd_chain, reinterpret_cast<void*>(&hk_hwnd_chain));
	}
	return hr;
}

HRESULT probe_create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) noexcept {
	const auto hr = D3D12CreateDevice(adapter, level, iid, out);
	if (!library_call(__func__) || FAILED(hr) || !out)
		return hr;
	const bool shared = find(*out) != nullptr;
	const auto& o = track(kind::device, *out);
	log("D3D12CreateDevice %s%s", name(o).m_text, shared ? " shared" : "");
	s_raw raw;
	if (!shared)
		++s.m_counters.m_devices;
	if (!s.m_messages)
		checked(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&s.m_messages)), "D3D info queue");
	return hr;
}

HRESULT probe_create_device11(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, UINT sdk,
	ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept {
	return D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, count, sdk, device, level, context);
}

// DirectWrite has no C declarations to name the entry. an object made of functions that return their own index has it
template<size_t index>
static HRESULT STDMETHODCALLTYPE own_index() {
	return HRESULT(index);
}

template<size_t count>
static void fill_own(void** entries) noexcept {
	if constexpr (count > 0) {
		HRESULT (STDMETHODCALLTYPE* const entry)() = &own_index<count - 1>;
		entries[count - 1] = reinterpret_cast<void*>(entry);
		fill_own<count - 1>(entries);
	}
}

static size_t glyph_slot() noexcept {
	static size_t found = 0;
	if (!found) {
		void* entries[40];
		fill_own<std::size(entries)>(entries);
		void* object = entries;
		found = size_t(reinterpret_cast<IDWriteFactory2*>(&object)->CreateGlyphRunAnalysis(nullptr, nullptr, {}, {}, {}, {}, 0, 0, nullptr));
		require(found > 2 && found < std::size(entries), "DirectWrite entry");
	}
	return found;
}

static HRESULT STDMETHODCALLTYPE hk_glyph(IDWriteFactory2* self, const DWRITE_GLYPH_RUN* run, const DWRITE_MATRIX* transform,
	DWRITE_RENDERING_MODE mode, DWRITE_MEASURING_MODE measuring, DWRITE_GRID_FIT_MODE fit, DWRITE_TEXT_ANTIALIAS_MODE antialias, FLOAT x, FLOAT y,
	IDWriteGlyphRunAnalysis** out) {
	const auto next = native(&hk_glyph, self, glyph_slot());
	if (FROM_LIBRARY()) {
		enter(call::glyph, "rasterize", "font");
		++s.m_counters.m_glyphs;
	}
	return next(self, run, transform, mode, measuring, fit, antialias, x, y, out);
}

HRESULT probe_create_dwrite(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown** out) noexcept {
	const auto hr = DWriteCreateFactory(type, iid, out);
	if (library_call(__func__) && SUCCEEDED(hr)) {
		track(kind::dwrite, *out);
		require(iid == __uuidof(IDWriteFactory2), "DirectWrite interface");
		patch(*out, glyph_slot(), reinterpret_cast<void*>(&hk_glyph));
	}
	return hr;
}

HANDLE probe_create_event(SECURITY_ATTRIBUTES* security, BOOL manual, BOOL signaled, const wchar_t* text) noexcept {
	const auto handle = CreateEventW(security, manual, signaled, text);
	if (library_call(__func__) && handle) {
		const auto id = ++s.m_events;
		events[handle] = { id };
		closed_events.erase(handle);
		log("CreateEvent event#%u", id);
	}
	return handle;
}

BOOL probe_close_handle(HANDLE handle) noexcept {
	if (!library_call(__func__))
		return CloseHandle(handle);
	const auto entry = events.find(handle);
	enter(call::other, "close_handle", entry == events.end() ? "handle" : name("event", entry->second.m_id).m_text);
	if (entry != events.end()) {
		const auto& event = entry->second;
		const auto text = name("event", event.m_id);
		if (event.m_fence && event.m_fence->m_owner && event.m_fence->m_queue && !event.m_fence->m_queue->m_lost) {
			s_raw raw;
			if (static_cast<ID3D12Fence*>(event.m_fence->m_owner)->GetCompletedValue() < event.m_value)
				finding("close_event", text.m_text, event.m_fence->m_queue);
		}
		if (event.m_unknown)
			finding("unknown_event_closed", text.m_text, event.m_fence ? event.m_fence->m_queue : nullptr);
		// the fence has passed or its device is gone, the wake can still come
		if (event.m_owed)
			finding("close_event", text.m_text, event.m_fence->m_queue);
		log("CloseHandle %s", text.m_text);
		closed_events[handle] = event.m_id;
		events.erase(entry);
	} else if (closed_events.contains(handle)) {
		finding("close_event_again", name("event", closed_events[handle]).m_text, nullptr);
	}
	return CloseHandle(handle);
}

DWORD probe_wait(HANDLE handle, DWORD timeout) noexcept {
	const auto entry = events.find(handle);
	if (!library_call(__func__) || entry == events.end())
		return WaitForSingleObject(handle, timeout);
	auto& event = entry->second;
	const auto text = name("event", event.m_id);
	if (event.m_unknown)
		finding("unknown_event_waited", text.m_text, event.m_fence ? event.m_fence->m_queue : nullptr);
	if (!event.m_fence) {
		// a settle check may ask an event that was never registered
		require(!timeout, "wait without a registration");
		return WaitForSingleObject(handle, 0);
	}
	auto& q = *event.m_fence->m_queue;
	if (timeout) {
		enter(call::wait, "wait", text.m_text, &q);
		q.m_waits += q.m_failed;
		++s.m_counters.m_waits;
		wait_limits.push_back(timeout);
		log("test: wait limit=%u", UINT(timeout));
	}
	const auto follows = event.m_fence->m_points[event.m_value];
	const auto shown = [&](fault site, const char* result, DWORD code) {
		const bool here = site == fault::settle ? !timeout && event.m_owed : timeout != 0;
		const auto* refused = here ? take(site, follows, q.m_id) : nullptr;
		if (!refused)
			return false;
		inject(refused, "WaitForSingleObject", text.m_text, follows, event.m_value, result, "not_waited", &q);
		event.m_unknown = true;
		if (site == fault::lost) {
			remove_device();
			// the wake itself never reaches the library
			ResetEvent(handle);
		}
		if (code == WAIT_FAILED)
			SetLastError(ERROR_INVALID_HANDLE);
		return true;
	};
	if (shown(fault::wait, "WAIT_FAILED", WAIT_FAILED) || shown(fault::lost, "WAIT_FAILED", WAIT_FAILED) ||
		shown(fault::settle, "WAIT_FAILED", WAIT_FAILED))
		return WAIT_FAILED;
	if (shown(fault::early, "WAIT_OBJECT_0", WAIT_OBJECT_0))
		return WAIT_OBJECT_0;

	const auto expired = [&](const s_fault* entry, const char* omitted) {
		inject(entry, "WaitForSingleObject", text.m_text, follows, event.m_value, "WAIT_TIMEOUT", omitted, &q);
		if (timeout == INFINITE)
			finding("unbounded_wait", text.m_text, &q);
		return WAIT_TIMEOUT;
	};
	if (event.m_withheld) {
		const DWORD after = s.m_deliver_after;
		const bool comes = s.m_deliver && after <= timeout;
		if (!comes && !timeout) {
			log("test: %s is withheld", text.m_text);
			return WAIT_TIMEOUT;
		}
		if (!comes) {
			// the call is noted before the test changes anything
			const auto out = expired(nullptr, "withheld");
			if (const auto inside = std::exchange(wait_call, nullptr))
				inside();
			return out;
		}
		s.m_deliver = false;
		if (const auto meanwhile = std::exchange(s.m_meanwhile, nullptr)) {
			// a little after the limit, as an ordinary late wake. 50 ms after it the wait would count as held by a debugger
			const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(after + 5);
			meanwhile();
			Sleep(after - 100);
			while (std::chrono::steady_clock::now() < end)
				YieldProcessor();
		} else
			Sleep(after);
		event.m_withheld = event.m_owed = false;
		log("test: late %s", text.m_text);
		return WAIT_OBJECT_0;
	}
	if (const auto* entry = timeout ? take(fault::timeout, follows, q.m_id) : nullptr)
		return expired(entry, "not_waited");
	if (const auto* entry = timeout ? take(fault::late, follows, q.m_id) : nullptr) {
		expired(entry, "withheld");
		open_queue(q);
		drain(q);
		require(WaitForSingleObject(handle, 10000) == WAIT_OBJECT_0, "wake to withhold");
		event.m_withheld = true;
		if (!wait_call && std::exchange(s.m_wait_again, false))
			close_queue(q);
		return WAIT_TIMEOUT;
	}

	auto result = WaitForSingleObject(handle, 0);
	if (result == WAIT_TIMEOUT && timeout) {
		if (q.m_closed) {
			++s.m_counters.m_blocked;
			log("test: blocked %s", text.m_text);
			// the only way on for an INFINITE wait. the call itself stays counted
			open_queue(q);
		}
		if (const auto inside = std::exchange(wait_call, nullptr))
			inside();
		// a finite wait gets the same time here, only a fault lets one run out
		result = WaitForSingleObject(handle, 10000);
		require(result == WAIT_OBJECT_0, "bounded library wait");
	}
	if (result == WAIT_OBJECT_0)
		event.m_owed = false;
	// the library's value can pass a moment before the test's own later one
	if (result == WAIT_OBJECT_0 && !q.m_closed && !q.m_lost)
		drain(q);
	if (timeout && result == WAIT_OBJECT_0 && !wait_call && std::exchange(s.m_wait_again, false))
		close_queue(q);
	if (const auto* entry = timeout && result == WAIT_OBJECT_0 ? take(fault::device_wake, follows, q.m_id) : nullptr) {
		s.m_reason = DXGI_ERROR_DEVICE_HUNG;
		inject(entry, "WaitForSingleObject", text.m_text, follows, event.m_value, "DEVICE_HUNG", "device_ok", &q);
	}
	log("WaitForSingleObject %s = 0x%lx", text.m_text, result);
	return result;
}

ATOM probe_register_class(const WNDCLASSEXW* type) noexcept {
	if (library_call(__func__))
		enter(call::window, "register_class");
	const auto atom = RegisterClassExW(type);
	if (library_call(__func__) && atom) {
		++classes[type->lpszClassName];
		log("RegisterClassEx");
	}
	return atom;
}

BOOL probe_unregister_class(const wchar_t* type, HINSTANCE instance) noexcept {
	if (library_call(__func__))
		enter(call::window, "unregister_class");
	const auto result = UnregisterClassW(type, instance);
	if (library_call(__func__) && result) {
		--classes[type];
		log("UnregisterClass");
	}
	return result;
}

HWND probe_create_window(DWORD extended, const wchar_t* type, const wchar_t* title, DWORD style, int x, int y, int width, int height,
	HWND parent, HMENU menu, HINSTANCE instance, void* parameter) noexcept {
	if (library_call(__func__)) {
		enter(call::window, "create_window");
		if (const auto* entry = take(fault::window)) {
			inject(entry, "CreateWindowEx", "window", role::any, 0, "NULL", "not_created", nullptr);
			SetLastError(ERROR_NOT_ENOUGH_MEMORY);
			return nullptr;
		}
		++s.m_destroying; // a refused WM_NCCREATE destroys the window inside this call
	}
	const auto hwnd = CreateWindowExW(extended, type, title, style, x, y, width, height, parent, menu, instance, parameter);
	if (library_call(__func__))
		--s.m_destroying;
	if (library_call(__func__) && hwnd) {
		windows[hwnd] = { ++s.m_windows };
		log("CreateWindowEx window#%u", s.m_windows);
	}
	return hwnd;
}

BOOL probe_destroy_window(HWND hwnd) noexcept {
	const auto entry = windows.find(hwnd);
	if (!library_call(__func__) || entry == windows.end())
		return DestroyWindow(hwnd);
	const auto text = name("window", entry->second.m_id);
	if (entry->second.m_dead)
		finding("destroy_window_again", text.m_text, nullptr);
	check_window(hwnd, "destroy_window");
	for (const auto& o : objects)
		if (o.m_kind == kind::chain && o.m_owner && o.m_hwnd == hwnd && pending(o.m_queue))
			finding("destroy_window", text.m_text, o.m_queue);
	if (const auto* refused = take(fault::destroy)) {
		inject(refused, "DestroyWindow", text.m_text, role::any, 0, "FALSE", "not_destroyed", nullptr);
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}
	++s.m_destroying;
	const auto result = DestroyWindow(hwnd);
	--s.m_destroying;
	log("DestroyWindow %s = %d", text.m_text, result);
	if (result)
		windows.at(hwnd).m_dead = true;
	return result;
}

BOOL probe_show_window(HWND hwnd, int command) noexcept {
	check_window(hwnd, "show_window");
	if (library_call(__func__))
		log("ShowWindow %d", command);
	return ShowWindow(hwnd, command);
}

LONG_PTR probe_set_window_long(HWND hwnd, int index, LONG_PTR value) noexcept {
	check_window(hwnd, "set_window_long");
	if (library_call(__func__) && index == GWLP_USERDATA)
		if (const auto* refused = take(fault::user_data)) {
			inject(refused, "SetWindowLongPtr", "window", role::any, 0, "0", "not_set", nullptr);
			SetLastError(ERROR_ACCESS_DENIED);
			return 0;
		}
	return SetWindowLongPtrW(hwnd, index, value);
}

LONG_PTR probe_get_window_long(HWND hwnd, int index) noexcept {
	check_window(hwnd, "get_window_long");
	return GetWindowLongPtrW(hwnd, index);
}

void probe_post_quit(int code) noexcept {
	if (library_call(__func__)) {
		enter(call::window, "post_quit");
		log("PostQuitMessage");
		++s.m_counters.m_quits;
	}
	PostQuitMessage(code);
}

DWORD probe_thread_id() noexcept {
	return ours() && s.m_thread_id ? s.m_thread_id : GetCurrentThreadId();
}

BOOL probe_get_module(DWORD flags, const wchar_t* text, HMODULE* out) noexcept {
	const bool counted = library_call(__func__) && !(flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT);
	const bool pin = flags & GET_MODULE_HANDLE_EX_FLAG_PIN;
	if (counted) {
		enter(call::other, "get_module");
		if (pin)
			if (const auto call = std::exchange(pin_call, nullptr))
				call();
		if (const auto* refused = take(pin ? fault::pin : fault::module)) {
			inject(refused, "GetModuleHandleEx", pin ? "pin" : "module", role::any, 0, "FALSE", "not_referenced", nullptr);
			SetLastError(ERROR_NOT_ENOUGH_MEMORY);
			return FALSE;
		}
	}
	const auto result = GetModuleHandleExW(flags, text, out);
	if (counted && result) {
		log(pin ? "GetModuleHandleEx pin" : "GetModuleHandleEx");
		++(pin ? s.m_pins : s.m_modules);
	}
	return result;
}

BOOL probe_free_library(HMODULE module) noexcept {
	if (library_call(__func__)) {
		enter(call::other, "free_library");
		log("FreeLibrary");
		require(s.m_modules, "module reference count");
		--s.m_modules;
	}
	const auto result = FreeLibrary(module);
	if (library_call(__func__))
		if (const auto call = std::exchange(free_call, nullptr))
			call();
	return result;
}

// written right after an entry was detached. from then on the thread of its window can finish it, so nothing may be left to do
static void check_handover() noexcept {
#if __has_include("dx12_custody.h")
	if (std::string_view(s.m_scope) == "initialize")
		return; // that scope outlives what it unwinds
	const auto check = [](const auto& entry) {
		if constexpr (requires { entry.m_budget; })
			if (entry.m_phase == fgui::custody_phase::detached && entry.m_budget)
				finding("handover_inside_a_wait_scope", "entry", nullptr);
	};
	for (size_t slot = 1; slot <= fgui::custody_capacity; ++slot)
		check(*fgui::custody_entry(slot));
#endif
}

void probe_debug_string(const char* text) noexcept {
	if (ours())
		++s.m_counters.m_messages;
	if (ours() && std::strstr(text, "unproven at shutdown, retaining"))
		check_handover();
	OutputDebugStringA(text);
	if (ours() && message_call.second && std::strstr(text, message_call.first.c_str()))
		std::exchange(message_call.second, nullptr)();
}

void probe_lock(SRWLOCK* lock) noexcept {
	if (library_call(__func__) && s.m_quiet == quiet::all)
		enter(call::other, "lock");
	AcquireSRWLockExclusive(lock);
}

void probe_lock_shared(SRWLOCK* lock) noexcept {
	if (library_call(__func__) && s.m_quiet == quiet::all)
		enter(call::other, "lock");
	AcquireSRWLockShared(lock);
}

// a frame that draws nothing may be throttled. teardown after a failure may not wait for the queue this way
void probe_sleep(DWORD time) noexcept {
	if (library_call(__func__)) {
		enter(call::wait, "sleep");
		const std::string_view scope = s.m_scope;
		if (scope == "shutdown" || scope == "render_reset" || scope == "window_reset")
			for (const auto& q : queues)
				if (q.m_failed)
					finding("sleep", "none", &q);
	}
	Sleep(time);
}

// replaces the allocator for the whole executable, so a constructor can fail without touching its source
void* operator new(size_t size) {
	if (should_refuse(size)) {
		refused();
		throw std::bad_alloc();
	}
	if (void* memory = reuse_block(size))
		return memory;
	if (void* memory = take_page(size))
		return memory;
	for (;;) {
		if (void* memory = std::malloc(size ? size : 1)) {
			if (recording_allocations && ours() && allocation_count < std::size(allocations))
				allocations[allocation_count++] = { memory, size };
			return memory;
		}
		const auto handler = std::get_new_handler();
		if (!handler)
			throw std::bad_alloc();
		handler();
	}
}

void operator delete(void* memory) noexcept {
	if (!keep_block(memory) && !keep_page(memory))
		std::free(memory);
}

void operator delete(void* memory, size_t) noexcept {
	if (!keep_block(memory) && !keep_page(memory))
		std::free(memory);
}
