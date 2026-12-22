#pragma once
#include <Windows.h>
#include <d3d12.h>
#include <cstdint>

namespace fgui::tests::dx12 {
	// a public library call. native calls are observed only inside of one, and only if they return into this executable
	class c_scope {
	public:
		explicit c_scope(const char* name) noexcept;
		~c_scope();
		c_scope(const c_scope&) = delete;
		c_scope& operator=(const c_scope&) = delete;
	private:
		const char* m_name;
	};

	void start(const char* name);
	void finish(bool retained = false) noexcept; // retained: a stopped context may keep what it could not prove
	[[noreturn]] void stop(const char* site) noexcept;
	void require(bool ok, const char* site) noexcept;
	void checked(HRESULT hr, const char* site) noexcept;
	void note(const char* format, ...) noexcept; // one line of the trace

	// names what the test owns. the library's own references to it are counted like all others
	void name_host(const char* name, IUnknown* object, const IID& iid) noexcept;
	template <typename t>
	void name_host(const char* name, t* object) noexcept {
		name_host(name, object, __uuidof(t));
	}
	void name_host(const char* name, HWND hwnd) noexcept;
	void forget_host(IUnknown* object) noexcept; // before its release, the address can come back as something else

	// the nth library call of that method from now returns hr without reaching the runtime. nullptr counts every call
	// start: counting begins with this call, not with what an earlier context left to collect
	void arm(const char* method, UINT nth, HRESULT hr, const char* start = nullptr) noexcept;
	bool fired() noexcept; // and disarms

	// everything the library queues is finished before it goes on, so what it reads never depends on the machine.
	// the next reads of a finished fence can still see it one value behind, which leads to a wait
	void hold_fences(UINT reads) noexcept;
	void drain(ID3D12CommandQueue* queue) noexcept;
	void advance_clock(ULONGLONG ms) noexcept;
	int held() noexcept; // references the library has not released

	size_t pixels(ID3D12CommandQueue* queue, ID3D12Resource* target) noexcept; // logs a digest, returns the number of different colors
	size_t last_colors() noexcept; // of the last owned Present
	void messages(IUnknown* device) noexcept; // ends the case if the debug layer complained
}
