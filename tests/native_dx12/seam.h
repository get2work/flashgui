#pragma once
// Force-included before every library source, which stays byte-identical. Global names keep `::` calls valid.
#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_6.h>

extern "C" {
	HRESULT probe_create_device11(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
		UINT count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept;
	HRESULT probe_create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) noexcept;
	HRESULT probe_create_factory(UINT flags, REFIID iid, void** out) noexcept;
	HRESULT probe_create_composition(IDXGIDevice* device, REFIID iid, void** out) noexcept;
	HRESULT probe_create_dwrite(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown** out) noexcept;
	ATOM probe_register_class(const WNDCLASSEXW* type) noexcept;
	BOOL probe_unregister_class(const wchar_t* type, HINSTANCE instance) noexcept;
	HWND probe_create_window(DWORD extended, const wchar_t* type, const wchar_t* title, DWORD style, int x, int y, int width, int height,
		HWND parent, HMENU menu, HINSTANCE instance, void* parameter) noexcept;
	BOOL probe_destroy_window(HWND hwnd) noexcept;
	BOOL probe_show_window(HWND hwnd, int command) noexcept;
	HANDLE probe_create_event(SECURITY_ATTRIBUTES* security, BOOL manual, BOOL signaled, const wchar_t* name) noexcept;
	BOOL probe_close_handle(HANDLE handle) noexcept;
	DWORD probe_wait(HANDLE handle, DWORD timeout) noexcept;
	void probe_sleep(DWORD ms) noexcept;
	ULONGLONG probe_ticks() noexcept;
	void probe_debug_output(const char* text) noexcept;
	BOOL probe_get_module(DWORD flags, const wchar_t* name, HMODULE* out) noexcept;
	BOOL probe_free_library(HMODULE module) noexcept;
	BOOL probe_client_rect(const char* file, HWND hwnd, RECT* rect) noexcept;
	BOOL probe_is_iconic(const char* file, HWND hwnd) noexcept;
	BOOL probe_is_window(const char* file, HWND hwnd) noexcept;
}

#ifndef FGUI_PROBES
#define D3D11CreateDevice probe_create_device11
#define D3D12CreateDevice probe_create_device
#define CreateDXGIFactory2 probe_create_factory
#define DCompositionCreateDevice probe_create_composition
#define DWriteCreateFactory probe_create_dwrite
#define RegisterClassExW probe_register_class
#define UnregisterClassW probe_unregister_class
#define CreateWindowExW probe_create_window
#define DestroyWindow probe_destroy_window
#define ShowWindow probe_show_window
#define CreateEventW probe_create_event
#define CloseHandle probe_close_handle
#define WaitForSingleObject probe_wait
#define Sleep probe_sleep
#define GetTickCount64 probe_ticks
#define OutputDebugStringA probe_debug_output
#define GetModuleHandleExW probe_get_module
#define FreeLibrary probe_free_library
// logged for the DX12 sources only, the others are not part of the comparison
#define GetClientRect(...) probe_client_rect(__FILE__, __VA_ARGS__)
#define IsIconic(...) probe_is_iconic(__FILE__, __VA_ARGS__)
#define IsWindow(...) probe_is_window(__FILE__, __VA_ARGS__)
#endif
