#pragma once
// Force-included before every library source, which stays byte-identical. Global names keep `::` calls valid.
#include <Windows.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_6.h>

extern "C" {
	HRESULT probe_create_device(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
		UINT count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept;
	HRESULT probe_create_device_and_chain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software, UINT flags,
		const D3D_FEATURE_LEVEL* levels, UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain,
		ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept;
	HRESULT probe_create_device12(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) noexcept;
	HRESULT probe_create_factory(REFIID iid, void** out) noexcept;
	HRESULT probe_create_factory1(REFIID iid, void** out) noexcept;
	HRESULT probe_create_factory2(UINT flags, REFIID iid, void** out) noexcept;
	HRESULT probe_create_composition(IDXGIDevice* device, REFIID iid, void** out) noexcept;
	HRESULT probe_create_composition2(IUnknown* device, REFIID iid, void** out) noexcept;
	HRESULT probe_create_dwrite(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown** out) noexcept;
	ATOM probe_register_class(const WNDCLASSEXW* type) noexcept;
	HWND probe_create_window(DWORD extended, const wchar_t* type, const wchar_t* title, DWORD style, int x, int y, int width, int height,
		HWND parent, HMENU menu, HINSTANCE instance, void* parameter) noexcept;
	BOOL probe_destroy_window(HWND hwnd) noexcept;
	BOOL probe_show_window(HWND hwnd, int command) noexcept;
	HCURSOR probe_set_cursor(HCURSOR cursor) noexcept;
	LONG_PTR probe_set_window_long(HWND hwnd, int index, LONG_PTR value) noexcept;
	LONG_PTR probe_set_window_long_a(HWND hwnd, int index, LONG_PTR value) noexcept;
	HANDLE probe_create_event(SECURITY_ATTRIBUTES* security, BOOL manual, BOOL signaled, const wchar_t* name) noexcept;
	HANDLE probe_create_thread(SECURITY_ATTRIBUTES* security, SIZE_T stack, LPTHREAD_START_ROUTINE run, void* parameter, DWORD flags, DWORD* id) noexcept;
	DWORD probe_wait(HANDLE handle, DWORD timeout) noexcept;
	void probe_sleep(DWORD ms) noexcept;
	ULONGLONG probe_ticks() noexcept;
	void probe_debug_output(const char* text) noexcept;
	BOOL probe_client_rect(const char* file, HWND hwnd, RECT* rect) noexcept;
	BOOL probe_is_iconic(const char* file, HWND hwnd) noexcept;
	BOOL probe_is_window(const char* file, HWND hwnd) noexcept;
}

#ifndef FGUI_PROBES
#define D3D11CreateDevice probe_create_device
#define D3D11CreateDeviceAndSwapChain probe_create_device_and_chain
#define D3D12CreateDevice probe_create_device12
#define CreateDXGIFactory probe_create_factory
#define CreateDXGIFactory1 probe_create_factory1
#define CreateDXGIFactory2 probe_create_factory2
#define DCompositionCreateDevice probe_create_composition
#define DCompositionCreateDevice2 probe_create_composition2
#define DWriteCreateFactory probe_create_dwrite
#define RegisterClassExW probe_register_class
#define CreateWindowExW probe_create_window
#define DestroyWindow probe_destroy_window
#define ShowWindow probe_show_window
#define SetCursor probe_set_cursor
#define SetWindowLongPtrW probe_set_window_long
#define SetWindowLongPtrA probe_set_window_long_a
#define CreateEventW probe_create_event
#define CreateThread probe_create_thread
#define WaitForSingleObject probe_wait
#define Sleep probe_sleep
#define GetTickCount64 probe_ticks
#define OutputDebugStringA probe_debug_output
// logged for the DX11 sources only, the others are not part of the comparison
#define GetClientRect(...) probe_client_rect(__FILE__, __VA_ARGS__)
#define IsIconic(...) probe_is_iconic(__FILE__, __VA_ARGS__)
#define IsWindow(...) probe_is_window(__FILE__, __VA_ARGS__)
#endif
