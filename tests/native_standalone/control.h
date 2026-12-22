#pragma once
// A test-only stand-in for slice 1a, compiled into a private copy by control.py. It keeps the whole backend object instead
// of moving an inventory, has no locks and ignores every mode but the standalone one. Not a proposal and not reviewed as one.
//
// CONTROL_STEP 1 or 2 follows the design. CONTROL_MUTANT breaks one rule that the harness has to notice.
#include <Windows.h>
#include <cstdint>
#include <cwchar>
#include <memory>

#define MUTANT_WRONG 1 // after any fault: keep everything, never draw again, leave windows alone
#define MUTANT_DRAIN 2 // shutdown after a known failure still signals and waits
#define MUTANT_EXIT 3 // a static destructor releases what was kept
#define MUTANT_THREAD 4 // thread IDs instead of identities
#define MUTANT_SHOWN 5 // the window of a kept context stays visible
#define MUTANT_UNKNOWN 6 // an unknown event does not stop collection
#define MUTANT_NESTED 7 // WM_CLOSE goes on with a c_window that a nested call destroyed
#define MUTANT_FOREIGN 8 // a healthy context is kept when another thread destroys it
#define MUTANT_LOST 9 // a lost device is kept when its last Signal fails
#define MUTANT_SKIPPED 10 // a failed or early wait counts as settled as soon as the fence passes
#define MUTANT_REUSED 11 // a value whose Signal failed is offered again
#define MUTANT_DEVICE 12 // a passed fence is taken as proof without asking the device
#define MUTANT_ANSWERS 13 // a stopped context still signals in wait_for_gpu and still accepts initialize
// the ones without a number are text edits, see broken in control.py

namespace fgui {
	class c_window;
	class c_dx12_backend;

	namespace control {
		struct s_entry {
			bool m_used = false;
			bool m_retained = false;
			bool m_disposing = false;
			c_window* m_window = nullptr;
			HWND m_hwnd = nullptr;
			c_dx12_backend* m_kept = nullptr;
			HANDLE m_event = nullptr; // unsettled after device loss
			uint64_t m_owner = 0;
			HMODULE m_module = nullptr;
			bool m_module_kept = false; // pinning it was refused
		};

		inline s_entry entries[8];
		inline s_entry* pending = nullptr; // between the reservation and the window
		inline bool poisoned = false;
		inline bool in_dll = false;

		// defined where the backend is complete
		bool collectable(c_dx12_backend& kept) noexcept;
		void dispose(c_dx12_backend* kept) noexcept;

		inline uint64_t identity() noexcept {
#if CONTROL_MUTANT == MUTANT_THREAD
			return GetCurrentThreadId();
#else
			static thread_local uint64_t value = 0;
			LUID id{};
			if (!value && AllocateLocallyUniqueId(&id))
				value = (uint64_t(uint32_t(id.HighPart)) << 32) | id.LowPart;
			return value;
#endif
		}

		inline HMODULE self() noexcept {
			HMODULE result = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<const wchar_t*>(&entries), &result);
			return result;
		}

		inline const wchar_t* class_name() noexcept {
			static wchar_t name[48];
			if (!*name)
				swprintf_s(name, L"FlashGUIWindowClass_%p", static_cast<void*>(self()));
			return name;
		}

		inline s_entry* find(LONG_PTR data) noexcept {
			for (auto& entry : entries)
				if (reinterpret_cast<LONG_PTR>(&entry) == data)
					return &entry;
			return nullptr;
		}

		inline bool dll_exit() noexcept {
			using exit_fn = BOOLEAN (NTAPI*)();
			static const auto exiting = reinterpret_cast<exit_fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
			return in_dll && exiting();
		}

		inline void finish(s_entry& entry) noexcept {
			if (entry.m_kept || entry.m_hwnd || entry.m_event) {
				entry.m_retained = true;
				entry.m_disposing = false;
				return;
			}
			UnregisterClassW(class_name(), GetModuleHandleW(nullptr));
			const auto module = entry.m_module_kept ? nullptr : entry.m_module;
			entry = {};
			if (module)
				FreeLibrary(module);
		}

		inline void release_window(s_entry& entry) noexcept {
#if CONTROL_MUTANT == MUTANT_WRONG
			if (poisoned) {
				entry.m_retained = true;
				return;
			}
#endif
			if (entry.m_hwnd && !entry.m_kept)
				DestroyWindow(entry.m_hwnd);
#if CONTROL_MUTANT != MUTANT_SHOWN
			if (entry.m_hwnd)
				ShowWindow(entry.m_hwnd, SW_HIDE);
#endif
			finish(entry);
		}

		inline void collect() noexcept {
			if (poisoned)
				return;
			for (auto& entry : entries) {
				if (!entry.m_used || !entry.m_retained || entry.m_disposing || entry.m_owner != identity())
					continue;
				if (entry.m_kept && !collectable(*entry.m_kept))
					continue;
				entry.m_disposing = true;
				if (entry.m_kept) {
					dispose(entry.m_kept);
					entry.m_kept = nullptr;
				}
				release_window(entry);
			}
		}

		inline bool reserve() noexcept {
			dll_exit();
			for (auto& entry : entries) {
				if (entry.m_used)
					continue;
				HMODULE module = nullptr;
				if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<const wchar_t*>(&entries), &module))
					return false;
				in_dll = module != GetModuleHandleW(nullptr);
				entry = {};
				entry.m_used = true;
				entry.m_owner = identity();
				entry.m_module = module;
				pending = &entry;
				return true;
			}
			return false;
		}

		// a reservation that never got a window
		inline void unreserve() noexcept {
			if (pending)
				finish(*std::exchange(pending, nullptr));
		}

#if CONTROL_MUTANT == MUTANT_EXIT
		inline struct s_cleanup {
			s_cleanup() {} // MSVC drops an inline variable whose constructor is trivial, destructor included
			~s_cleanup() {
				for (auto& entry : entries)
					if (entry.m_kept)
						dispose(entry.m_kept);
			}
		} cleanup;
#endif
	}
}
