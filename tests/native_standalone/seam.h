#pragma once
// Force-included before every library source, which stays byte-identical. Global names keep `::` calls valid.
// The worker exports these, so a second linked copy in copy.dll reaches the same probes.
#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dwrite.h>
#include <dxgi1_6.h>

extern "C" {
	HRESULT probe_create_factory(UINT flags, REFIID iid, void** out) noexcept;
	HRESULT probe_create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) noexcept;
	HRESULT probe_create_device11(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
		UINT count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept;
	HRESULT probe_create_dwrite(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown** out) noexcept;
	HANDLE probe_create_event(SECURITY_ATTRIBUTES* security, BOOL manual, BOOL signaled, const wchar_t* name) noexcept;
	BOOL probe_close_handle(HANDLE handle) noexcept;
	DWORD probe_wait(HANDLE handle, DWORD timeout) noexcept;
	ATOM probe_register_class(const WNDCLASSEXW* type) noexcept;
	BOOL probe_unregister_class(const wchar_t* type, HINSTANCE instance) noexcept;
	HWND probe_create_window(DWORD extended, const wchar_t* type, const wchar_t* title, DWORD style, int x, int y, int width, int height,
		HWND parent, HMENU menu, HINSTANCE instance, void* parameter) noexcept;
	BOOL probe_destroy_window(HWND hwnd) noexcept;
	BOOL probe_show_window(HWND hwnd, int command) noexcept;
	LONG_PTR probe_set_window_long(HWND hwnd, int index, LONG_PTR value) noexcept;
	LONG_PTR probe_get_window_long(HWND hwnd, int index) noexcept;
	void probe_post_quit(int code) noexcept;
	DWORD probe_thread_id() noexcept;
	BOOL probe_get_module(DWORD flags, const wchar_t* name, HMODULE* out) noexcept;
	BOOL probe_free_library(HMODULE module) noexcept;
	void probe_lock(SRWLOCK* lock) noexcept;
	void probe_lock_shared(SRWLOCK* lock) noexcept;
	void probe_sleep(DWORD time) noexcept;
	void probe_debug_string(const char* text) noexcept;
}

#ifndef FGUI_PROBES
#define CreateDXGIFactory2 probe_create_factory
#define D3D12CreateDevice probe_create_device
#define D3D11CreateDevice probe_create_device11
#define DWriteCreateFactory probe_create_dwrite
#define CreateEventW probe_create_event
#define CloseHandle probe_close_handle
#define WaitForSingleObject probe_wait
#define RegisterClassExW probe_register_class
#define UnregisterClassW probe_unregister_class
#define CreateWindowExW probe_create_window
#define DestroyWindow probe_destroy_window
#define ShowWindow probe_show_window
#define SetWindowLongPtrW probe_set_window_long
#define GetWindowLongPtrW probe_get_window_long
#define PostQuitMessage probe_post_quit
#define GetCurrentThreadId probe_thread_id
#define GetModuleHandleExW probe_get_module
#define FreeLibrary probe_free_library
#define AcquireSRWLockExclusive probe_lock
#define AcquireSRWLockShared probe_lock_shared
#define Sleep probe_sleep
#undef OutputDebugStringA
#define OutputDebugStringA probe_debug_string
#endif
